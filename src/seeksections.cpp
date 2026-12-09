#include "seeksections.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <tuple>
#include <utility>

#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"

#include "nfo.hpp"
#include "options.hpp"
#include "mediasaid.hpp"
#include "said.hpp"

// The parts of the pane of an item that seek it at the sources (`WorkSeeking`): what to search for
// (`SeekSection`), what was found (`ResultsSection`) and the details of the result under the cursor
// (`DetailSection`).
namespace twa {

namespace {

// The first year of `one`, as text, or "—".
std::string year_of(const Candidate& one) { return one.years.empty() ? std::string{"—"} : std::to_string(one.years.front()); }

// The letter of the source `id` in the column of the sources: T for TMDB, V for TVmaze, W for
// Wikidata, A for AniList, I for IMDb; else its first letter, capital.
std::string source_letter(std::string_view id) {
    if (id == "tvmaze") return "V";

    if (id.empty()) return {};

    return std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(id.front()))));
}

// The sources that know `one`, by their letters, its own first: "T W".
std::string letters_of(const Candidate& one) {
    std::string made = source_letter(one.source);

    for (const std::string& other : one.also_at) made += " " + source_letter(other);

    return made;
}

// Whether `id` is written as a number ("4780", "tt0074554", "Q123"), not as a name.
bool numeral(std::string_view id) {
    const std::size_t from = id.starts_with("tt") ? 2 : id.starts_with("Q") ? 1 : 0;

    return id.size() > from && std::all_of(id.begin() + static_cast<std::ptrdiff_t>(from), id.end(), [](char one) { return one >= '0' && one <= '9'; });
}

// The code of the season `season` and the episode `number`: "S02E05".
std::string code_of(int season, int number) {
    const auto two = [](int value) { return (value < 10 ? "0" : "") + std::to_string(value); };

    return "S" + two(season) + "E" + two(number);
}

// The table of the results, as high as its rows and its titles, none without rows: it lies in a
// view that scrolls (`ItemPane`), which keeps its current row in sight.
class ResultTable : public tal::Table {
public:
    explicit ResultTable(std::shared_ptr<tal::Model> model) : Table(std::move(model), {}) {}

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override {
        const std::size_t rows = extent();

        return tal::Size{room.least.wide, std::max(room.least.high, rows == 0 ? 0 : static_cast<int>(rows) + above())};
    }
};

}

// What to search the sources for, in the class "seek": the heading "Szukaj", then the title and
// the year (fields) and the kind sought (film, series or both: three labels of the class "kind",
// the one sought "kind lit", a click turns it); under them what the file says, and how each source
// answered. What is typed goes to the seeking bound (`bind`), which asks once the typing rests;
// Enter in a field asks at once, Ctrl+F turns the kind.
SeekSection::SeekSection() {
    add_class("seek");
    heading(said::search::seek());

    tal::Row& asking = children().add<tal::Row>(1);

    (void)asking.children().add<tal::Label>(said::search::title_field()).add_class("hint");
    title_ = &asking.children().add<tal::Field>();
    title_->share(tal::Share{4, 20});
    (void)asking.children().add<tal::Label>(said::search::year_field()).add_class("hint");
    year_ = &asking.children().add<tal::Field>();
    year_->share(tal::Share{1, 6});
    year_->hint = "—";

    for (const Seeking one : {Seeking::films, Seeking::series, Seeking::all}) {
        tal::Label& chip = asking.children().add<tal::Label>();

        chips_.push_back(&chip);
        heard_.add(chip.on<tal::MouseEvent>([this, one](tal::MouseEvent& what) {
            if (what.press != tal::Press::click || what.button != tal::MouseButton::left || seeking_ == nullptr) return;

            what.take();
            seeking_->seek(one);
        }));
    }

    clues_ = &children().add<tal::Label>();
    clues_->add_class("hint");
    clues_->elide = tal::Elide::end;
    sources_ = &children().add<tal::Label>();
    sources_->elide = tal::Elide::end;

    for (tal::Field* one : {title_, year_}) {
        heard_.add(one->on<tal::Changed>([this, one](tal::Changed& what) {
            if (what.of(one->text) && !filling_ && seeking_ != nullptr) seeking_->typed(*title_->text, *year_->text);
        }));
        heard_.add(one->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (seeking_ == nullptr) return;

            if (what.key == tal::Key{tal::Code::enter}) {
                what.take();
                seeking_->typed(*title_->text, *year_->text);
                seeking_->search();
            } else if (what.key == *tal::Key::from_string("Ctrl+F")) {
                what.take();

                const Seeking now = seeking_->seeking();

                seeking_->seek(now == Seeking::films ? Seeking::series : now == Seeking::series ? Seeking::all : Seeking::films);
            }
        }));
    }
}

// Shows the seeking `seeking` (none: nothing bound).
void SeekSection::bind(WorkSeeking* seeking) {
    seeking_ = seeking;
    shown();
}

// The fields as the seeking has them (set without asking anew), the kind sought lit, what the file
// says and how the sources answered.
void SeekSection::shown() {
    if (seeking_ == nullptr) return;

    filling_ = true;

    if (*title_->text != seeking_->title()) title_->text = seeking_->title();

    if (*year_->text != seeking_->year()) year_->text = seeking_->year();

    filling_ = false;

    const std::vector<std::string> kinds{said::search::films(), said::search::series(), said::search::all()};

    for (std::size_t at = 0; at < chips_.size(); ++at) {
        chips_[at]->text = " " + kinds[at] + " ";
        chips_[at]->classes(static_cast<std::size_t>(seeking_->seeking()) == at ? std::vector<std::string>{"label", "kind", "lit"} : std::vector<std::string>{"label", "kind"});
    }

    clued();
    sourced();
}

// The line under the fields: what the file says, or, with a link typed, what the address gives (its
// site and number, or the title and the year it spells with the sources that do not know its
// number), or that the address is one twa does not know.
void SeekSection::clued() {
    const WorkSeeking& seeking = *seeking_;
    const std::optional<Link>& link = seeking.link();
    std::string said = seeking.file_said();
    std::vector<tal::Mark> marks;

    if (seeking.unrecognized()) {
        said = said::search::unrecognized();
        marks.push_back(tal::Mark{0, said.size(), "bad", {}});
    } else if (link && seeking.link_named()) {
        said = link->year ? said::search::from_link_title_year(link->site, link->title, std::to_string(*link->year)) : said::search::from_link_title(link->site, link->title);

        std::string unknown;

        for (const std::string& one : seeking.unknown_to()) unknown += (unknown.empty() ? "" : ", ") + one;

        if (!unknown.empty()) said += " · " + said::search::link_unknown(seeking.unknown_to().size(), unknown);
    } else if (link) {
        const std::string& id = link->number.id;

        if (!numeral(id) && !link->title.empty()) said = said::search::from_link_named(link->site, link->title);
        else if (link->form == twa::Form::film) said = said::search::from_link_film(link->site, id);
        else if (link->form == twa::Form::series) said = said::search::from_link_series(link->site, id);
        else said = said::search::from_link(link->site, id);

        if (link->episode) said += " · " + code_of(*link->season, *link->episode);
    }

    if (*clues_->text != said) clues_->text = said;

    if (*clues_->marks != marks) clues_->marks = marks;
}

// The line of the sources, each as it stands: "✓ TMDB 6" with how many results it gave, "⠸
// TVmaze…" while it is asked, "✗ Wikidata", and its name alone, faint, for one not asked (the
// search ended before it, being certain). A work asked by the number of a link shows the sources
// asked only, "by the address" after them; an address twa does not know, none.
void SeekSection::sourced() {
    const WorkSeeking& seeking = *seeking_;
    const std::vector<std::shared_ptr<Source>>& all = seeking.inquiry()->sources();
    std::string made;
    std::vector<tal::Mark> marks;

    for (std::size_t at = 0; at < all.size() && at < seeking.heard().size(); ++at) {
        if (seeking.by_link() && seeking.heard()[at] == WorkSeeking::Heard::waiting) continue;

        const std::string named = source_named(all[at]->id());
        std::string piece;
        std::string part;
        bool whole = false;

        switch (seeking.heard()[at]) {
            case WorkSeeking::Heard::answered:
                piece = said::search::answered(named, std::to_string(seeking.counted()[at]));
                part = "ok";
                break;
            case WorkSeeking::Heard::asking:
                piece = said::search::asking(named);
                part = "busy";
                break;
            case WorkSeeking::Heard::silent:
                piece = said::search::silent(named);
                part = "bad";
                break;
            case WorkSeeking::Heard::waiting:
                piece = named;
                part = "faint";
                whole = true;
                break;
        }

        if (!made.empty()) made += "   ";

        const std::size_t from = made.size();
        const std::size_t sign = piece.find(' ');

        made += piece;
        marks.push_back(tal::Mark{from, whole || sign == std::string::npos ? made.size() : from + sign, part, {}});
    }

    if (seeking.by_link() && !made.empty()) {
        made += " · ";
        marks.push_back(tal::Mark{made.size(), made.size() + said::search::by_link().size(), "faint", {}});
        made += said::search::by_link();
    }

    if (seeking.unrecognized()) {
        made.clear();
        marks.clear();
    }

    sources_->text = made;
    sources_->marks = marks;
}

// The lines of the results as the table shows them.
class ResultsSection::Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const std::vector<tal::Entry>& one = rows_.at(row);

        return column < one.size() ? one[column] : tal::Entry{};
    }

    // Holds `made` in place of the rows there were.
    void set(std::vector<std::vector<tal::Entry>> made) {
        if (made == rows_) return;

        rows_ = std::move(made);
        told(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// What the sources found, in the class "results": the heading "Wyniki", the table of the results
// (in the class "results") and a line under it while they are asked, when they found nothing or
// before they were asked; without such a line, none takes its room.
ResultsSection::ResultsSection() : rows_(std::make_shared<Rows>()) {
    add_class("results");
    heading(said::search::results());
    results_ = &children().add<ResultTable>(rows_);
    results_->add_class("results");
    note_ = &children().add<tal::Label>();
    note_->elide = tal::Elide::end;
    heard_.add(results_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        if (const std::optional<std::size_t> one = candidate()) {
            ResultPicked picked{*one, false};

            notified(picked);
        }
    }));
    heard_.add(results_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const char32_t letter = what.key.letter();

        if (what.key == *tal::Key::from_string("Ctrl+Enter")) {
            what.take();

            if (const std::optional<std::size_t> one = candidate()) {
                ResultPicked picked{*one, true};

                notified(picked);
            }
        } else if (letter >= U'1' && letter <= U'9' && what.key.mods() == tal::Mods{} && seeking_ != nullptr) {
            what.take();

            const auto place = static_cast<std::size_t>(letter - U'1');

            if (place >= seeking_->order().size()) return;

            results_->current = place;

            ResultPicked picked{seeking_->order()[place], false};

            notified(picked);
        }
    }));
}

// The candidate under the cursor, or none.
std::optional<std::size_t> ResultsSection::candidate() const {
    if (seeking_ == nullptr || *results_->current >= seeking_->order().size()) return std::nullopt;

    return seeking_->order()[*results_->current];
}

// Shows the results of `seeking` (none: nothing bound), the cursor on the first.
void ResultsSection::bind(WorkSeeking* seeking) {
    seeking_ = seeking;
    results_->current = 0;
}

// The results as the seeking has them, in the columns of the kind sought (the count of episodes in
// place of the runtime and no kind for series): the fit in dots, the digit that chooses it (✔ for
// the one `chosen`), its title with the original faint, the year, the runtime or the episodes, the
// kind, the sources by letter. Under them "⠸ pytam pozostałe źródła" while the sources are asked,
// "⠸ pytam źródła…" before anything came, that nothing was found, or, before the sources were ever
// asked, that Enter in the title asks; for an address twa does not know, nothing.
void ResultsSection::shown(const std::optional<Identity>& chosen) {
    if (seeking_ == nullptr) return;

    const WorkSeeking& seeking = *seeking_;
    const bool series_only = seeking.seeking() == Seeking::series;
    std::vector<tal::Heading> columns{{said::search::column_fit(), tal::Share{0, 5}, tal::Edge::start},
                                      {std::string{}, tal::Share{0, 1}, tal::Edge::start},
                                      {said::search::column_title(), tal::Share{1, 20}, tal::Edge::start},
                                      {said::search::column_year(), tal::Share{0, 5}, tal::Edge::start},
                                      {series_only ? said::search::column_episodes() : said::search::column_runtime(), tal::Share{0, series_only ? 6 : 8}, tal::Edge::start}};

    if (!series_only) columns.push_back({said::search::column_form(), tal::Share{0, 7}, tal::Edge::start});

    columns.push_back({said::search::column_source(), tal::Share{0, 7}, tal::Edge::start});

    if (*results_->columns != columns) results_->columns = columns;

    const std::size_t width = columns.size();
    const Consulted& found = seeking.found();
    std::vector<std::vector<tal::Entry>> made;

    for (std::size_t place = 0; place < seeking.order().size(); ++place) {
        const std::size_t at = seeking.order()[place];
        const Candidate& one = found.candidates[at];
        const double share = at < found.judged.certainties.size() ? found.judged.certainties[at] : 0.0;
        const bool apart = !one.original.empty() && one.original != one.title;
        const bool picked = chosen && chosen->kind == one.source && chosen->id == one.id;
        tal::Entry title{one.title + (apart ? " " + one.original : std::string{}), {}, {}, tal::Elide::end, false};
        std::vector<tal::Entry> row(width);

        if (apart) title.marks.push_back(tal::Mark{one.title.size() + 1, title.text.size(), "original", {}});

        row[0] = tal::Entry{fit_said(share), "fit", {}, tal::Elide::end, false};
        row[1] = picked ? tal::Entry{"✔", "ok", {}, tal::Elide::none, false} : tal::Entry{place < 9 ? std::to_string(place + 1) : std::string{}, "original", {}, tal::Elide::none, false};
        row[2] = title;
        row[3] = tal::Entry{year_of(one), {}, {}, tal::Elide::end, false};

        if (series_only) row[4].text = one.episodes ? std::to_string(*one.episodes) : std::string{"—"};
        else row[4].text = one.runtime ? said::search::minutes(std::to_string(one.runtime->count())) : std::string{"—"};

        if (!series_only) row[5].text = one.form == twa::Form::series ? said::search::form_series() : said::search::form_film();

        row[width - 1].text = letters_of(one);
        made.push_back(std::move(row));
    }

    rows_->set(std::move(made));

    std::string note;
    std::string kind;

    if (seeking.unrecognized()) note.clear();
    else if (seeking.searching()) note = seeking.order().empty() ? "⠸ " + said::search::asking_all() : "⠸ " + said::search::asking_rest();
    else if (seeking.order().empty()) note = seeking.answered() ? said::search::none() : said::search::unasked();

    if (seeking.searching()) kind = "busy";
    else if (seeking.order().empty() && !seeking.answered()) kind = "faint";

    if (note.empty() && note_->parent() == this) note_held_ = children().remove(*note_);
    else if (!note.empty() && note_->parent() != this) (void)children().add(std::move(note_held_));

    note_->text = note;
    note_->marks = kind.empty() ? std::vector<tal::Mark>{} : std::vector<tal::Mark>{tal::Mark{0, kind == "busy" ? std::string_view{"⠸"}.size() : note.size(), kind, {}}};
}

// The details of the candidate `candidate` of `seeking` (at `place` among the results), in the class
// "detail": the heading "Wynik N · Title (Year)"; who directed it with its genres faint, and two lines
// of what it is about, once its details came, "⠸ wczytuję opis" while they are asked; then what
// speaks for it in one line, ✓ for what fits, ✗ for what does not, · for the rest. Nothing without
// a candidate.
void DetailSection::shown(const WorkSeeking& seeking, std::optional<std::size_t> candidate, std::size_t place) {
    add_class("detail");
    cleared();
    facts_.clear();
    about_.clear();
    evidence_.clear();

    if (!candidate || *candidate >= seeking.found().candidates.size()) return;

    const Candidate& one = seeking.found().candidates[*candidate];
    const std::optional<Details>* told = seeking.details(*candidate);

    heading(said::search::result(std::to_string(place + 1), one.title + " (" + year_of(one) + ")"));

    if (told == nullptr) {
        line("⠸ " + said::search::loading()).marks = std::vector<tal::Mark>{tal::Mark{0, std::string_view{"⠸"}.size(), "busy", {}}};
    } else if (told->has_value()) {
        const Details& details = **told;
        std::string genres;

        for (const std::string& genre : details.genres) genres += (genres.empty() ? "" : " · ") + genre;

        const std::string directed = details.directors.empty() ? std::string{} : said::search::directed(joined(details.directors));

        facts_ = directed + (directed.empty() || genres.empty() ? "" : " · ") + genres;

        if (!facts_.empty()) line(facts_).marks = std::vector<tal::Mark>{tal::Mark{directed.size(), facts_.size(), "faint", {}}};

        about_ = details.plot;

        if (!about_.empty()) {
            tal::Label& plot = children().add<tal::Label>(about_);

            plot.wrap = true;
            plot.most_lines = 2;
            noted(about_);
        }
    }

    const std::string why = seeking.evidence(*candidate);

    if (why.empty()) return;

    std::string text = said::search::evidence() + " ";
    std::vector<tal::Mark> signs{tal::Mark{0, text.size() - 1, "faint", {}}};
    const std::string_view apart = " · ";

    for (std::size_t from = 0; from <= why.size();) {
        const std::size_t upto = std::min(why.find(apart, from), why.size());
        std::string part = why.substr(from, upto - from);
        std::string sign = "·";
        std::string look = "faint";

        for (const auto& [said, glyph, kind] : {std::tuple{std::string{" ✔"}, std::string{"✓"}, std::string{"ok"}}, std::tuple{std::string{" ✘"}, std::string{"✗"}, std::string{"bad"}}})
            if (part.ends_with(said)) {
                part.resize(part.size() - said.size());
                sign = glyph;
                look = kind;
            }

        if (from > 0) text += "  ";

        signs.push_back(tal::Mark{text.size(), text.size() + sign.size(), look, {}});
        text += sign + " " + part;
        from = upto + apart.size();
    }

    evidence_ = text;
    line(text).marks = signs;
}

// The rows of the episodes: each file with its box, name, the season and the number it is given
// (in the part "warn" when another file has that number too), the title of its episode and its
// length.
class EpisodesSection::Rows : public tal::Model {
public:
    // A file a row.
    [[nodiscard]] std::size_t rows() const override { return pairing_ != nullptr ? pairing_->files().size() : 0; }

    // The columns of the row of the file `row`.
    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const EpisodesPairing& pairing = *pairing_;
        const EpisodeFile& file = pairing.files()[row];
        const EpisodesPairing::Pair& pair = pairing.pairs()[row];
        const Telecast* episode = pairing.listed_of(row);
        const auto plain = [](std::string text, std::string part = {}) { return tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}; };

        switch (column) {
            case 0: return plain(pair.on ? "■" : "□", pair.on ? "on" : "original");
            case 1: return plain(file.name);
            case 2: return plain(pair.number ? std::to_string(pairing.season()) : std::string{"—"}, "code");
            case 3: return plain(pair.number ? std::to_string(*pair.number) : std::string{}, pairing.doubled(row) ? "warn" : "code");
            case 4: return episode != nullptr ? plain(episode->title) : plain("—", "original");
            default:
                if (episode != nullptr && episode->runtime) return plain(said::episodes::minutes(std::to_string(episode->runtime->count())), "original");

                return plain(file.length ? clock_of(*file.length) : std::string{}, "original");
        }
    }

    // Shows the files of `pairing` (none: nothing).
    void bind(const EpisodesPairing* pairing) { pairing_ = pairing; }

    // The rows changed.
    void retold() { told(tal::Changes{tal::Changes::Kind::reset}); }

private:
    const EpisodesPairing* pairing_ = nullptr;
};

// The files of a batch given the episodes of a series (`EpisodesPairing`), in the class "episodes":
// the heading "Odcinki · TMDB" ("· ręcznie" without a list), the line of the season shown ("Sezon ‹
// 1 ›" with how many episodes it has and those the library holds, or that the numbers are typed),
// "⠸ wczytuję odcinki" while they are asked; a row a file (`Rows`); under them what is given and
// whether a number stands twice, and the episodes of the season no file has. ← and → give the
// file under the cursor the episode before or after, digits type its number, Alt+← → turn the
// season, Space leaves it out or takes it back, Alt+N numbers it and those under it one after
// another.
EpisodesSection::EpisodesSection() : rows_(std::make_shared<Rows>()) {
    add_class("episodes");
    named_ = &heading(said::episodes::heading(std::string{}));
    season_ = &children().add<tal::Label>();
    season_->elide = tal::Elide::end;
    files_ = &children().add<ResultTable>(rows_);
    files_->add_class("results");
    files_->columns = std::vector<tal::Heading>{{std::string{}, tal::Share{0, 1}, tal::Edge::start},          {said::episodes::column_file(), tal::Share{3, 16}, tal::Edge::start},
                                                {said::episodes::column_season(), tal::Share{0, 5}, tal::Edge::start}, {said::episodes::column_number(), tal::Share{0, 5}, tal::Edge::start},
                                                {said::episodes::column_title(), tal::Share{2, 10, 1}, tal::Edge::start}, {said::episodes::column_length(), tal::Share{0, 8, 2}, tal::Edge::end}};
    summary_ = &children().add<tal::Label>();
    summary_->elide = tal::Elide::end;
    heard_.add(files_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(files_->current)) typing_.reset();
    }));
    heard_.add(files_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (pairing_ == nullptr) return;

        const tal::Mods mods = what.key.mods();
        const tal::Code code = what.key.code();
        const char32_t letter = what.key.letter();
        const int by = code == tal::Code::left ? -1 : code == tal::Code::right ? 1 : 0;
        const std::size_t file = *files_->current;

        if (letter >= U'0' && letter <= U'9' && mods == tal::Mods{}) {
            what.take();
            typed(static_cast<int>(letter - U'0'));

            return;
        }

        typing_.reset();

        if (by != 0 && mods == tal::Mods{}) pairing_->step(file, by);
        else if (by != 0 && mods == tal::Mods{.alt = true}) pairing_->turn(by);
        else if (letter == U' ' && mods == tal::Mods{}) pairing_->toggle(file);
        else if (what.key == *tal::Key::from_string("Alt+N")) pairing_->numbered(file);
        else return;

        what.take();
    }));
}

// The digit `digit` typed on the file under the cursor: its number, or, right after another digit
// on it, the number with the digit after it.
void EpisodesSection::typed(int digit) {
    const std::size_t file = *files_->current;

    if (file >= pairing_->pairs().size()) return;

    const std::optional<int> was = pairing_->pairs()[file].number;
    const int made = typing_ == file && was ? *was * 10 + digit : digit;

    typing_ = file;

    if (made < 1000) pairing_->number(file, made);
}

// Shows the files of `pairing` (none: nothing), the cursor on the first.
void EpisodesSection::bind(EpisodesPairing* pairing) {
    pairing_ = pairing;
    rows_->bind(pairing);
    files_->current = 0;
    typing_.reset();
}

// The section as the pairing stands.
void EpisodesSection::shown() {
    if (pairing_ == nullptr) return;

    const EpisodesPairing& pairing = *pairing_;

    rows_->retold();
    named_->text = "── " + said::episodes::heading(pairing.asking() || pairing.listed() ? pairing.source() : said::episodes::by_hand()) + " ";

    if (pairing.asking()) {
        const std::string text = "⠸ " + said::episodes::asking();

        season_->text = text;
        season_->marks = std::vector<tal::Mark>{tal::Mark{0, std::string_view{"⠸"}.size(), "busy", {}}};
        summary_->text = std::string{};

        return;
    }

    const std::string season = said::episodes::season(std::to_string(pairing.season()));
    std::string line = season;

    if (pairing.listed()) {
        std::size_t aired = 0;
        std::vector<std::pair<int, int>> there;

        for (const Telecast& one : pairing.telecasts()) {
            if (one.season != pairing.season()) continue;

            ++aired;

            if (pairing.present().contains({one.season, one.number})) there.emplace_back(one.season, one.number);
        }

        line += " · " + said::episodes::counted(aired, std::to_string(aired)) + " · " + (there.empty() ? said::episodes::none_present() : said::episodes::present(runs_said(there)));
    } else {
        line += " · " + said::episodes::unlisted();
    }

    season_->text = line;
    season_->marks = std::vector<tal::Mark>{tal::Mark{season.size(), line.size(), "faint", {}}};

    const std::vector<std::pair<int, int>> given = pairing.given();
    const std::vector<std::pair<int, int>> twice = pairing.twice();
    const std::vector<std::pair<int, int>> rest = pairing.unfiled();
    std::string said = pairing.listed() ? (given.empty() ? said::episodes::nothing() : said::episodes::summary(given.size(), std::to_string(given.size()), runs_said(given)))
                                        : said::episodes::numbered(std::to_string(given.size()), std::to_string(pairing.files().size()));

    said += " · " + (twice.empty() ? said::episodes::once() : said::episodes::twice(runs_said(twice)));

    if (!rest.empty()) said += " · " + said::episodes::rest(runs_said(rest));

    summary_->text = said;
    summary_->marks = twice.empty() ? std::vector<tal::Mark>{} : std::vector<tal::Mark>{tal::Mark{0, said.size(), "warn", {}}};
}

}
