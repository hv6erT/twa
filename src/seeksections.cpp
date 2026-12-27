#include "seeksections.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <tuple>
#include <utility>

#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"

#include "albumsaid.hpp"
#include "countrynames.hpp"
#include "nfo.hpp"
#include "options.hpp"
#include "mediasaid.hpp"
#include "said.hpp"
#include "spinner.hpp"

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
// view that scrolls (`ItemPane`), which keeps its current row in sight. One that only shows
// (`focusing` false) takes no focus.
class ResultTable : public tal::Table {
public:
    explicit ResultTable(std::shared_ptr<tal::Model> model, bool focusing = true) : Table(std::move(model), {}) { set_focusable(focusing); }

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
    start_section(said::search::seek());

    tal::Row& asking = children().add<tal::Row>(1);

    (void)asking.children().add<tal::Label>(said::search::title_field()).add_class("hint");
    title_ = &asking.children().add<tal::Field>();
    title_->set_share(tal::Share{4, 20});
    (void)asking.children().add<tal::Label>(said::search::year_field()).add_class("hint");
    year_ = &asking.children().add<tal::Field>();
    year_->set_share(tal::Share{1, 6});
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
            if (what.of(one->text) && !filling_ && seeking_ != nullptr) seeking_->take_typed(*title_->text, *year_->text);
        }));
        heard_.add(one->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (seeking_ == nullptr) return;

            if (what.key == tal::Key{tal::Code::enter}) {
                what.take();
                seeking_->take_typed(*title_->text, *year_->text);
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
    show();
}

// The fields as the seeking has them (set without asking anew), the kind sought lit, what the file
// says and how the sources answered.
void SeekSection::show() {
    if (seeking_ == nullptr) return;

    filling_ = true;

    if (*title_->text != seeking_->title()) title_->text = seeking_->title();

    if (*year_->text != seeking_->year()) year_->text = seeking_->year();

    filling_ = false;

    const std::vector<std::string> kinds{said::search::films(), said::search::series(), said::search::all()};

    for (std::size_t at = 0; at < chips_.size(); ++at) {
        chips_[at]->text = " " + kinds[at] + " ";
        chips_[at]->set_classes(static_cast<std::size_t>(seeking_->seeking()) == at ? std::vector<std::string>{"label", "kind", "lit"} : std::vector<std::string>{"label", "kind"});
    }

    show_clue();
    show_sources();
}

// The line under the fields: what the file says, or, with a link typed, what the address gives (its
// site and number, or the title and the year it spells with the sources that do not know its
// number), or that the address is one twa does not know.
void SeekSection::show_clue() {
    const WorkSeeking& seeking = *seeking_;
    const std::optional<Link>& link = seeking.link();
    std::string said = seeking.file_said();
    std::vector<tal::Mark> marks;

    if (seeking.unrecognized()) {
        said = said::search::unrecognized();
        marks.push_back(tal::Mark{0, said.size(), "bad", {}});
    } else if (link && seeking.link_named()) {
        said = link->year ? said::search::from_link_title_year(site_genitive(link->site), link->title, std::to_string(*link->year)) : said::search::from_link_title(site_genitive(link->site), link->title);

        std::string unknown;

        for (const std::string& one : seeking.unknown_to()) unknown += (unknown.empty() ? "" : ", ") + one;

        if (!unknown.empty()) said += " · " + said::search::link_unknown(seeking.unknown_to().size(), unknown);
    } else if (link) {
        const std::string& id = link->number.id;

        if (!numeral(id) && !link->title.empty()) said = said::search::from_link_named(site_genitive(link->site), link->title);
        else if (link->form == twa::Form::film) said = said::search::from_link_film(site_genitive(link->site), id);
        else if (link->form == twa::Form::series) said = said::search::from_link_series(site_genitive(link->site), id);
        else said = said::search::from_link(site_genitive(link->site), id);

        if (link->episode) said += " · " + code_of(*link->season, *link->episode);
    }

    if (*clues_->text != said) clues_->text = said;

    if (*clues_->marks != marks) clues_->marks = marks;
}

// The line of the sources, each as it stands: "✓ TMDB 6" with how many results it gave, "⠸
// TVmaze…" while it is asked, "✗ Wikidata", and its name alone, faint, for one not asked (the
// search ended before it, being certain). A work asked by the number of a link shows the sources
// asked only, "by the address" after them; an address twa does not know, none.
void SeekSection::show_sources() {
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
                piece = std::string{spinner_now(*this)} + " " + said::search::asking(named);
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
class ResultList::Rows : public tal::Model {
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
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// A list of what the sources found, in the class "results": the heading `name`, the table of what
// was found (in the class "results") and a line under it only while there is something to say.
// Enter chooses the one under the cursor (`ResultPicked`), Ctrl+Enter chooses it and goes on, a
// digit chooses one by its place at once.
ResultList::ResultList(const std::string& name) : rows_(std::make_shared<Rows>()) {
    add_class("results");
    start_section(name);
    results_ = &children().add<ResultTable>(rows_);
    results_->add_class("results");
    note_ = &children().add<tal::Label>();
    note_->elide = tal::Elide::end;
    heard_.add(results_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        if (const std::optional<std::size_t> one = candidate()) {
            ResultPicked picked{*one, false};

            notify(picked);
        }
    }));
    heard_.add(results_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const char32_t letter = what.key.letter();

        if (what.key == *tal::Key::from_string("Ctrl+Enter")) {
            what.take();

            if (const std::optional<std::size_t> one = candidate()) {
                ResultPicked picked{*one, true};

                notify(picked);
            }
        } else if (letter >= U'1' && letter <= U'9' && what.key.mods() == tal::Mods{} && order_ != nullptr) {
            what.take();

            const auto place = static_cast<std::size_t>(letter - U'1');

            if (place >= order_->size()) return;

            results_->current = place;

            ResultPicked picked{(*order_)[place], false};

            notify(picked);
        }
    }));
}

// What is found under the cursor, by its place in what was found, or none.
std::optional<std::size_t> ResultList::candidate() const {
    if (order_ == nullptr || *results_->current >= order_->size()) return std::nullopt;

    return (*order_)[*results_->current];
}

// What was found in `order` (none: nothing), the cursor on the first.
void ResultList::show_found(const std::vector<std::size_t>* order) {
    order_ = order;
    results_->current = 0;
}

// The table in the columns `columns` with the rows `rows`.
void ResultList::lay_out(std::vector<tal::Heading> columns, std::vector<std::vector<tal::Entry>> rows) {
    if (*results_->columns != columns) results_->columns = std::move(columns);

    rows_->set(std::move(rows));
}

// The line under the table set to `text`, its sign or all of it in the part `kind` (a busy sign, or
// faint, or a warning); none taking room when `text` is empty.
void ResultList::set_note(std::string text, std::string kind) {
    if (text.empty() && note_->parent() == this) note_held_ = children().remove(*note_);
    else if (!text.empty() && note_->parent() != this) (void)children().add(std::move(note_held_));

    const std::size_t upto = kind == "busy" ? spinner_frame(0).size() : text.size();

    note_->marks = kind.empty() ? std::vector<tal::Mark>{} : std::vector<tal::Mark>{tal::Mark{0, upto, kind, {}}};
    note_->text = std::move(text);
}

// What the sources found of a film or a series: the heading "Wyniki".
ResultsSection::ResultsSection() : ResultList(said::search::results()) {}

// Shows the results of `seeking` (none: nothing bound), the cursor on the first.
void ResultsSection::bind(WorkSeeking* seeking) {
    seeking_ = seeking;
    show_found(seeking != nullptr ? &seeking->order() : nullptr);
}

// The results as the seeking has them, in the columns of the kind sought (the count of episodes in
// place of the runtime and no kind for series): the fit in dots, the digit that chooses it (✔ for
// the one `chosen`), its title with the original faint, the year, the runtime or the episodes, the
// kind, the sources by letter. Under them "⠸ pytam pozostałe źródła" while the sources are asked,
// "⠸ pytam źródła…" before anything came, that nothing was found, or, before the sources were ever
// asked, that Enter in the title asks; for an address twa does not know, nothing.
void ResultsSection::show(const std::optional<Identity>& chosen) {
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

    lay_out(std::move(columns), std::move(made));

    std::string note;
    std::string kind;

    if (seeking.unrecognized()) note.clear();
    else if (seeking.searching()) note = std::string{spinner_now(*this)} + " " + (seeking.order().empty() ? said::search::asking_all() : said::search::asking_rest());
    else if (seeking.order().empty()) note = seeking.answered() ? said::search::none() : said::search::unasked();

    if (seeking.searching()) kind = "busy";
    else if (seeking.order().empty() && !seeking.answered()) kind = "faint";

    set_note(std::move(note), std::move(kind));
}

// What the sources of music found of an album: the heading "Wydania".
ReleasesSection::ReleasesSection() : ResultList(said::search::releases()) {}

// Shows the releases of `seeking` (none: nothing bound), the cursor on the first.
void ReleasesSection::bind(AlbumSeeking* seeking) {
    seeking_ = seeking;
    refusal_.clear();
    show_found(seeking != nullptr ? &seeking->order() : nullptr);
}

// The releases as the seeking has them: the fit in dots, the digit that chooses one (✔ for the one
// `chosen`), the album with its artist, the year, the count of tracks, the medium with the country,
// the source (MusicBrainz as "MB"). Under them "⠸ pytam źródła…" while they are asked (`asking`:
// the album is still recognized), why the release chosen was not taken (`say_refused`), that nothing
// was found, or, before the sources were ever asked, that Enter in the album asks.
void ReleasesSection::show(const std::optional<Identity>& chosen, bool asking) {
    if (seeking_ == nullptr) return;

    const AlbumSeeking& seeking = *seeking_;
    const AlbumJudged& judged = seeking.judged();
    std::vector<std::vector<tal::Entry>> made;

    for (std::size_t place = 0; place < seeking.order().size(); ++place) {
        const std::size_t at = seeking.order()[place];
        const AlbumRelease& one = seeking.found()[at];
        const double share = at < judged.certainties.size() ? judged.certainties[at] : 0.0;
        const bool picked = chosen && chosen->kind == one.source && chosen->id == one.id;
        const auto plain = [](std::string text) { return tal::Entry{std::move(text), {}, {}, tal::Elide::end, false}; };

        made.push_back({tal::Entry{fit_said(share), "fit", {}, tal::Elide::end, false},
                        picked ? tal::Entry{"✔", "ok", {}, tal::Elide::none, false} : tal::Entry{place < 9 ? std::to_string(place + 1) : std::string{}, "original", {}, tal::Elide::none, false},
                        plain(one.title + " · " + one.artist), plain(one.year ? std::to_string(*one.year) : std::string{"—"}), plain(std::to_string(one.tracks.size())),
                        plain(one.medium + (one.medium.empty() || one.country.empty() ? "" : " · ") + (one.country.empty() ? std::string{} : country_named(one.country))), plain(one.source == "musicbrainz" ? "MB" : source_named(one.source))});
    }

    lay_out({{said::search::column_fit(), tal::Share{0, 5}, tal::Edge::start},
          {std::string{}, tal::Share{0, 1}, tal::Edge::start},
          {said::search::column_album(), tal::Share{1, 20}, tal::Edge::start},
          {said::search::column_year(), tal::Share{0, 5}, tal::Edge::start},
          {said::search::column_tracks(), tal::Share{0, 7}, tal::Edge::start},
          {said::search::column_release(), tal::Share{0, 10}, tal::Edge::start},
          {said::search::column_source(), tal::Share{0, 7}, tal::Edge::start}},
         std::move(made));

    if (seeking.searching() || (asking && seeking.order().empty())) set_note(std::string{spinner_now(*this)} + " " + said::search::asking_all(), "busy");
    else if (!refusal_.empty()) set_note(refusal_, "warn");
    else if (seeking.order().empty()) set_note(seeking.answered() ? said::search::none() : said::search::unasked_album(), seeking.answered() ? std::string{} : std::string{"faint"});
    else set_note({}, {});
}

// Says under the releases why the one chosen was not taken (`why`; empty: nothing), until another
// is bound or this is said again.
void ReleasesSection::say_refused(std::string why) { refusal_ = std::move(why); }

// What to search the sources of music for, in the class "seek": the heading "Szukaj", the artist
// and the album (fields); under them how MusicBrainz answered, with what an address typed in place
// of the album gives. What is typed goes to the seeking bound, which asks once the typing rests;
// Enter in a field asks at once.
AlbumSeekSection::AlbumSeekSection() {
    add_class("seek");
    start_section(said::search::seek());

    tal::Row& asking = children().add<tal::Row>(1);

    (void)asking.children().add<tal::Label>(said::search::artist_field()).add_class("hint");
    artist_ = &asking.children().add<tal::Field>();
    artist_->set_share(tal::Share{1, 16});
    (void)asking.children().add<tal::Label>(said::search::album_field()).add_class("hint");
    album_ = &asking.children().add<tal::Field>();
    album_->set_share(tal::Share{1, 16});
    sources_ = &children().add<tal::Label>();
    sources_->elide = tal::Elide::end;

    for (tal::Field* one : {artist_, album_}) {
        heard_.add(one->on<tal::Changed>([this, one](tal::Changed& what) {
            if (what.of(one->text) && !filling_ && seeking_ != nullptr) seeking_->take_typed(*artist_->text, *album_->text);
        }));
        heard_.add(one->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (seeking_ == nullptr || what.key != tal::Key{tal::Code::enter}) return;

            what.take();
            seeking_->take_typed(*artist_->text, *album_->text);
            seeking_->search();
        }));
    }
}

// Shows the seeking `seeking` (none: nothing bound).
void AlbumSeekSection::bind(AlbumSeeking* seeking) {
    seeking_ = seeking;
    show();
}

// The fields as the seeking has them (set without asking anew), and the line of MusicBrainz: "⠸
// MusicBrainz…" while it is asked, "✓ MusicBrainz 2" with how many releases it gave, its name faint
// before it was asked; then what the address typed gives.
void AlbumSeekSection::show() {
    if (seeking_ == nullptr) return;

    const AlbumSeeking& seeking = *seeking_;

    filling_ = true;

    if (*artist_->text != seeking.artist()) artist_->text = seeking.artist();

    if (*album_->text != seeking.album()) album_->text = seeking.album();

    filling_ = false;

    const std::string named = source_named("musicbrainz");
    std::string made;
    std::vector<tal::Mark> marks;

    if (seeking.searching()) {
        made = std::string{spinner_now(*this)} + " " + said::search::asking(named);
        marks.push_back(tal::Mark{0, made.find(' '), "busy", {}});
    } else if (seeking.answered()) {
        made = said::search::answered(named, std::to_string(seeking.found().size()));
        marks.push_back(tal::Mark{0, made.find(' '), "ok", {}});
    } else {
        made = named;
        marks.push_back(tal::Mark{0, made.size(), "faint", {}});
    }

    if (!seeking.linked().empty()) {
        made += " · ";
        marks.push_back(tal::Mark{made.size(), made.size() + seeking.linked().size(), "faint", {}});
        made += seeking.linked();
    }

    sources_->text = made;
    sources_->marks = marks;
}

// What the sources of books found of a book: the heading "Wydania".
EditionsSection::EditionsSection() : ResultList(said::search::releases()) {}

// Shows the editions of `seeking` (none: nothing bound), the cursor on the first.
void EditionsSection::bind(BookSeeking* seeking) {
    seeking_ = seeking;
    show_found(seeking != nullptr ? &seeking->order() : nullptr);
}

// The editions as the seeking has them: the fit in dots, the digit that chooses one (✔ for the one
// `chosen`), the title (with its author, when he is another than the one sought), of a recording
// who reads it and how long, of an e-book its publisher, the year of the edition (of a work that of
// its first one), the source in two letters. Under them "⠸ pytam źródła…" while they are asked
// (`asking`: the book is still asked of), that no source answers, that nothing was found, or,
// before the sources were ever asked, that Enter in the title asks.
void EditionsSection::show(const std::optional<Identity>& chosen, bool asking) {
    if (seeking_ == nullptr) return;

    const BookSeeking& seeking = *seeking_;
    const bool recorded = seeking.clues().holding == Holding::audiobooks;
    const std::string author = author_key(seeking.clues().author);
    std::vector<tal::Heading> columns{{said::search::column_fit(), tal::Share{0, 5}, tal::Edge::start}, {std::string{}, tal::Share{0, 1}, tal::Edge::start},
                                      {said::search::column_book(), tal::Share{1, 12}, tal::Edge::start}, {recorded ? said::search::column_narrator() : said::search::column_publisher(), tal::Share{1, 12, 1}, tal::Edge::start}};
    std::vector<std::vector<tal::Entry>> made;

    if (recorded) columns.push_back({said::search::column_length(), tal::Share{0, 6}, tal::Edge::end});

    columns.push_back({said::search::column_year(), tal::Share{0, 5}, tal::Edge::start});
    columns.push_back({said::search::column_source(), tal::Share{0, 7, 2}, tal::Edge::start});

    for (std::size_t place = 0; place < seeking.order().size(); ++place) {
        const std::size_t at = seeking.order()[place];
        const BookEdition& one = seeking.found()[at];
        const bool picked = chosen && chosen->kind == one.source && chosen->id == one.id;
        const std::optional<int> year = one.year ? one.year : one.first_year;
        const auto plain = [](std::string text) { return tal::Entry{std::move(text), {}, {}, tal::Elide::end, false}; };
        std::string readers;

        for (const std::string& reader : one.readers) readers += (readers.empty() ? "" : ", ") + reader;

        std::vector<tal::Entry> row;

        row.push_back(tal::Entry{fit_said(seeking.judged().certainties[at]), "fit", {}, tal::Elide::end, false});
        row.push_back(picked ? tal::Entry{"✔", "ok", {}, tal::Elide::none, false} : tal::Entry{place < 9 ? std::to_string(place + 1) : std::string{}, "original", {}, tal::Elide::none, false});
        row.push_back(plain(one.title + (one.author.empty() || author_key(one.author) == author ? std::string{} : " · " + one.author)));
        row.push_back(plain(recorded ? (readers.empty() ? "—" : readers) : (one.publisher.empty() ? "—" : one.publisher)));

        if (recorded) row.push_back(plain(one.length ? clock_of(*one.length) : "—"));

        row.push_back(plain(year ? std::to_string(*year) : "—"));
        row.push_back(plain(one.source == "bn" ? "BN" : one.source == "openlibrary" ? "OL" : source_named(one.source)));
        made.push_back(std::move(row));
    }

    lay_out(std::move(columns), std::move(made));

    if (seeking.searching() || (asking && seeking.order().empty())) set_note(std::string{spinner_now(*this)} + " " + said::search::asking_all(), "busy");
    else if (seeking.order().empty() && seeking.answered() && seeking.heard().answered.empty() && !seeking.heard().silent.empty()) set_note(said::search::silent_all(), "warn");
    else if (seeking.order().empty()) set_note(seeking.answered() ? said::search::none() : said::search::unasked_book(), seeking.answered() ? std::string{} : std::string{"faint"});
    else set_note({}, {});
}

// What to search the sources of books for, in the class "seek": the heading "Szukaj", the author,
// the title and, of a recording, the narrator (fields); under them how the sources answered. What
// is typed goes to the seeking bound, which asks once the typing rests; Enter in a field asks at
// once.
BookSeekSection::BookSeekSection() {
    add_class("seek");
    start_section(said::search::seek());
    asking_ = &children().add<tal::Row>(1);
    read_by_ = std::make_shared<tal::Row>(1);

    const auto add_field = [](tal::Row& row, const std::string& name) {
        (void)row.children().add<tal::Label>(name).add_class("hint");

        tal::Field& made = row.children().add<tal::Field>();

        made.set_share(tal::Share{1, 12});

        return &made;
    };

    author_ = add_field(*asking_, said::search::manual_author());
    title_ = add_field(*asking_, said::search::manual_title());
    narrator_ = add_field(*read_by_, said::search::manual_narrator());
    sources_ = &children().add<tal::Label>();
    sources_->elide = tal::Elide::end;

    for (tal::Field* one : {author_, title_, narrator_}) {
        heard_.add(one->on<tal::Changed>([this, one](tal::Changed& what) {
            if (what.of(one->text) && !filling_) take_fields();
        }));
        heard_.add(one->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (seeking_ == nullptr || what.key != tal::Key{tal::Code::enter}) return;

            what.take();
            take_fields();
            seeking_->search();
        }));
    }
}

// The fields there are: the narrator only of a recording.
std::vector<tal::Field*> BookSeekSection::fields() const {
    std::vector<tal::Field*> made{author_, title_};

    if (read_by_->parent() == this) made.push_back(narrator_);

    return made;
}

// What is typed given to the seeking bound.
void BookSeekSection::take_fields() {
    if (seeking_ != nullptr) seeking_->take_typed(*author_->text, *title_->text, *narrator_->text);
}

// Shows the seeking `seeking` (none: nothing bound).
void BookSeekSection::bind(BookSeeking* seeking) {
    seeking_ = seeking;

    const bool recorded = seeking != nullptr && seeking->clues().holding == Holding::audiobooks;

    if (recorded && read_by_->parent() != this) {
        std::size_t at = 0;

        for (const tal::Node& one : children()) {
            ++at;

            if (&one == asking_) break;
        }

        (void)children().insert(at, read_by_);
    } else if (!recorded && read_by_->parent() == this) {
        (void)children().remove(*read_by_);
    }

    show();
}

// The fields as the seeking has them (set without asking anew), and the line of the sources: "⠸
// pytam źródła…" while they are asked; then each with how many editions it gave ("✓ Biblioteka
// Narodowa 5"), or that it is silent; the names of the sources faint before they were asked.
void BookSeekSection::show() {
    if (seeking_ == nullptr) return;

    const BookSeeking& seeking = *seeking_;

    filling_ = true;

    if (*author_->text != seeking.clues().author) author_->text = seeking.clues().author;

    if (*title_->text != seeking.clues().title) title_->text = seeking.clues().title;

    if (*narrator_->text != seeking.clues().narrator) narrator_->text = seeking.clues().narrator;

    filling_ = false;

    std::string made;
    std::vector<tal::Mark> marks;
    const auto add = [&made, &marks](const std::string& text, const char* part) {
        if (!made.empty()) made += "   ";

        marks.push_back(tal::Mark{made.size(), made.size() + std::min(text.find(' '), text.size()), part, {}});
        made += text;
    };

    if (seeking.searching()) {
        add(std::string{spinner_now(*this)} + " " + said::search::asking_all(), "busy");
    } else if (seeking.answered()) {
        for (const auto& [source, many] : seeking.heard().answered) add(said::search::answered(source_named(source), std::to_string(many)), "ok");

        for (const std::string& source : seeking.heard().silent) add(said::search::silent(source_named(source)), "warn");
    } else {
        made = source_named("bn") + ", " + source_named("openlibrary");
        marks.push_back(tal::Mark{0, made.size(), "faint", {}});
    }

    sources_->text = made;
    sources_->marks = marks;
}

// What the sources of comics found of a series: the heading "Wydania".
SeriesSection::SeriesSection() : ResultList(said::search::releases()) {}

// Shows the series of `seeking` (none: nothing bound), the cursor on the first.
void SeriesSection::bind(ComicSeeking* seeking) {
    seeking_ = seeking;
    show_found(seeking != nullptr ? &seeking->order() : nullptr);
}

// The series as the seeking has them: the fit in dots, the digit that chooses one (✔ for the one
// `chosen`), the name, who made it, the publisher (of a manga without one its country), the year it
// began, up to which volume the source knows it, the source in two letters. Under them the same as
// under the editions of a book (`EditionsSection`).
void SeriesSection::show(const std::optional<Identity>& chosen, bool asking) {
    if (seeking_ == nullptr) return;

    const ComicSeeking& seeking = *seeking_;
    std::vector<tal::Heading> columns{{said::search::column_fit(), tal::Share{0, 5}, tal::Edge::start},
                                      {std::string{}, tal::Share{0, 1}, tal::Edge::start},
                                      {said::comics::column_series(), tal::Share{1, 12}, tal::Edge::start},
                                      {said::comics::column_authors(), tal::Share{1, 10, 2}, tal::Edge::start},
                                      {said::search::column_publisher(), tal::Share{1, 8, 3}, tal::Edge::start},
                                      {said::search::column_year(), tal::Share{0, 5, 1}, tal::Edge::start},
                                      {said::comics::column_last(), tal::Share{0, 8}, tal::Edge::start},
                                      {said::search::column_source(), tal::Share{0, 7}, tal::Edge::start}};
    std::vector<std::vector<tal::Entry>> made;

    for (std::size_t place = 0; place < seeking.order().size(); ++place) {
        const std::size_t at = seeking.order()[place];
        const ComicEdition& one = seeking.found()[at];
        const bool picked = chosen && chosen->kind == one.source && chosen->id == one.id;
        const std::optional<int> last = last_volume(one);
        const auto plain = [](std::string text) { return tal::Entry{text.empty() ? std::string{"—"} : std::move(text), {}, {}, tal::Elide::end, false}; };
        std::vector<std::string> people = one.people.writers;

        for (const std::vector<std::string>* others : {&one.people.artists, &one.people.authors})
            for (const std::string& name : *others)
                if (std::find(people.begin(), people.end(), name) == people.end()) people.push_back(name);

        std::vector<tal::Entry> row;

        row.push_back(tal::Entry{fit_said(seeking.judged().certainties[at]), "fit", {}, tal::Elide::end, false});
        row.push_back(picked ? tal::Entry{"✔", "ok", {}, tal::Elide::none, false} : tal::Entry{place < 9 ? std::to_string(place + 1) : std::string{}, "original", {}, tal::Elide::none, false});
        row.push_back(plain(one.title));
        row.push_back(plain(people_joined(people)));
        row.push_back(plain(!one.publisher.empty() ? one.publisher : one.country.empty() ? std::string{} : country_named(one.country)));
        row.push_back(plain(one.began ? std::to_string(*one.began) : std::string{}));
        row.push_back(plain(last ? std::to_string(*last) : std::string{}));
        row.push_back(plain(one.source == "bn-comics" ? "BN" : one.source == "anilist-manga" ? "AL" : one.source == "comicvine" ? "CV" : one.source));
        made.push_back(std::move(row));
    }

    lay_out(std::move(columns), std::move(made));

    if (seeking.searching() || (asking && seeking.order().empty())) set_note(std::string{spinner_now(*this)} + " " + said::search::asking_all(), "busy");
    else if (seeking.order().empty() && seeking.answered() && seeking.heard().answered.empty() && !seeking.heard().silent.empty()) set_note(said::search::silent_all(), "warn");
    else if (seeking.order().empty()) set_note(seeking.answered() ? said::search::none() : said::comics::unasked(), seeking.answered() ? std::string{} : std::string{"faint"});
    else set_note({}, {});
}

// What to search the sources of comics for, in the class "seek": the heading "Szukaj", the series
// and the year it began (fields); under them how the sources answered. What is typed goes to the
// seeking bound, which asks once the typing rests; Enter in a field asks at once.
ComicSeekSection::ComicSeekSection() {
    add_class("seek");
    start_section(said::search::seek());

    tal::Row& asking = children().add<tal::Row>(1);
    const auto add_field = [&asking](const std::string& name, tal::Share share) {
        (void)asking.children().add<tal::Label>(name).add_class("hint");

        tal::Field& made = asking.children().add<tal::Field>();

        made.set_share(share);

        return &made;
    };

    series_ = add_field(said::comics::series_field(), tal::Share{8, 12});
    began_ = add_field(said::comics::began_field(), tal::Share{1, 6});
    sources_ = &children().add<tal::Label>();
    sources_->elide = tal::Elide::end;

    for (tal::Field* one : {series_, began_}) {
        heard_.add(one->on<tal::Changed>([this, one](tal::Changed& what) {
            if (what.of(one->text) && !filling_) take_fields();
        }));
        heard_.add(one->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (seeking_ == nullptr || what.key != tal::Key{tal::Code::enter}) return;

            what.take();
            take_fields();
            seeking_->search();
        }));
    }
}

// What is typed given to the seeking bound; a year of other than four digits is none yet.
void ComicSeekSection::take_fields() {
    if (seeking_ == nullptr) return;

    const std::string year = *began_->text;
    const bool whole = year.size() == 4 && std::all_of(year.begin(), year.end(), [](char digit) { return digit >= '0' && digit <= '9'; });

    seeking_->take_typed(*series_->text, whole ? std::optional<int>{std::stoi(year)} : std::nullopt);
}

// Shows the seeking `seeking` (none: nothing bound).
void ComicSeekSection::bind(ComicSeeking* seeking) {
    seeking_ = seeking;

    if (seeking == nullptr) return;

    filling_ = true;
    began_->text = seeking->clues().began ? std::to_string(*seeking->clues().began) : std::string{};
    filling_ = false;
    show();
}

// The series as the seeking has it (set without asking anew), and the line of the sources, as that
// of the search of a book (`BookSeekSection::show`).
void ComicSeekSection::show() {
    if (seeking_ == nullptr) return;

    const ComicSeeking& seeking = *seeking_;

    filling_ = true;

    if (*series_->text != seeking.clues().series) series_->text = seeking.clues().series;

    filling_ = false;

    std::string made;
    std::vector<tal::Mark> marks;
    const auto add = [&made, &marks](const std::string& text, const char* part) {
        if (!made.empty()) made += "   ";

        marks.push_back(tal::Mark{made.size(), made.size() + std::min(text.find(' '), text.size()), part, {}});
        made += text;
    };

    if (seeking.searching()) {
        add(std::string{spinner_now(*this)} + " " + said::search::asking_all(), "busy");
    } else if (seeking.answered()) {
        for (const auto& [source, many] : seeking.heard().answered) add(said::search::answered(source_named(source), std::to_string(many)), "ok");

        for (const std::string& source : seeking.heard().silent) add(said::search::silent(source_named(source)), "warn");
    } else {
        for (const std::shared_ptr<Source>& source : seeking.inquiry()->sources()) made += (made.empty() ? "" : ", ") + source_named(source->id());

        marks.push_back(tal::Mark{0, made.size(), "faint", {}});
    }

    sources_->text = made;
    sources_->marks = marks;
}

// The tracks of the release under the cursor, in the class "tracks": a table of the files, each
// paired with a track of the release (✓) or not (?), with the number, the title and the length of
// that track; it takes no focus. Under it what speaks for the release in one line.
TracksSection::TracksSection() : rows_(std::make_shared<ResultList::Rows>()) {
    add_class("tracks");
    named_ = &start_section(said::search::tracks(std::string{}));
    tracks_ = &children().add<ResultTable>(rows_, false);
    tracks_->add_class("results");
    tracks_->columns = std::vector<tal::Heading>{{std::string{}, tal::Share{0, 1}, tal::Edge::start},
                                                 {said::search::column_file(), tal::Share{1, 12}, tal::Edge::start},
                                                 {said::search::column_number(), tal::Share{0, 3}, tal::Edge::start},
                                                 {said::search::column_track(), tal::Share{2, 16}, tal::Edge::start},
                                                 {said::search::column_length(), tal::Share{0, 6}, tal::Edge::start}};
    evidenced_ = &children().add<tal::Label>();
    evidenced_->elide = tal::Elide::end;
}

// The files of `seeking` paired with the tracks of its release `release` (at `place` among the
// releases), with the heading "Utwory · wydanie N", and what speaks for it: ✓ for what fits, ✗ for
// what does not, · for the rest. No rows without a release.
void TracksSection::show(const AlbumSeeking& seeking, std::optional<std::size_t> release, std::size_t place) {
    evidence_.clear();

    if (!release || *release >= seeking.found().size()) {
        rows_->set({});
        evidenced_->text = std::string{};

        return;
    }

    const AlbumRelease& one = seeking.found()[*release];
    const AlbumClues clues = seeking.clues();
    const std::vector<std::optional<std::size_t>> pairs = paired(clues.tracks, one);
    const auto plain = [](std::string text, std::string part = {}) { return tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}; };
    std::vector<std::vector<tal::Entry>> made;

    named_->text = "── " + said::search::tracks(std::to_string(place + 1)) + " ";

    for (std::size_t at = 0; at < clues.tracks.size(); ++at) {
        const std::optional<std::size_t> to = at < pairs.size() ? pairs[at] : std::nullopt;
        const Released* track = to && *to < one.tracks.size() ? &one.tracks[*to] : nullptr;

        made.push_back({track != nullptr ? plain("✓", "ok") : plain("?", "warn"), plain(std::string{clues.tracks[at].where.name()}), plain(track != nullptr ? std::to_string(track->number) : std::string{}),
                        plain(track != nullptr ? track->title : std::string{}), plain(track != nullptr && track->length ? clocked(*track->length) : std::string{})});
    }

    rows_->set(std::move(made));

    const std::vector<Evidence> pieces = album_evidence(clues, one, *release < seeking.judged().weighings.size() ? seeking.judged().weighings[*release] : AlbumWeighing{});
    std::string text = said::search::evidence();
    std::vector<tal::Mark> signs{tal::Mark{0, text.size(), "faint", {}}};

    for (const Evidence& piece : pieces) {
        const std::string sign = piece.weight > 0 ? "✓" : piece.weight < 0 ? "✗" : "·";

        text += "  ";
        signs.push_back(tal::Mark{text.size(), text.size() + sign.size(), piece.weight > 0 ? "ok" : piece.weight < 0 ? "bad" : "faint", {}});
        text += sign + " " + piece.what;
    }

    evidence_ = pieces.empty() ? std::string{} : text;
    evidenced_->text = evidence_;
    evidenced_->marks = pieces.empty() ? std::vector<tal::Mark>{} : signs;
}

// The name of an item given by hand, in the class "seek", in place of what to search for: the
// heading "Nazwa ręcznie", the field of the title and year (of an album: the artist and the album),
// or of a book or a comic a field for each part of its name (`show_book`, `show_comic`), under it
// an example of what it wants, or why what was typed was refused.
ManualSection::ManualSection() {
    add_class("seek");
    start_section(said::search::manual_heading());

    asking_ = std::make_shared<tal::Row>(1);
    (void)children().insert(children().size(), asking_);
    named_ = &asking_->children().add<tal::Label>();
    named_->add_class("hint");
    field_ = &asking_->children().add<tal::Field>();
    field_->set_share(tal::Share{1, 30});
    note_ = &children().add<tal::Label>();
    note_->add_class("hint");
    note_->elide = tal::Elide::end;

    const auto asked = [](std::vector<tal::Field*>& fields, tal::Row& row, const std::string& name, tal::Share share) {
        tal::Label& word = row.children().add<tal::Label>();
        tal::Field& made = row.children().add<tal::Field>();

        word.add_class("hint");
        word.text = name;
        made.set_share(share);
        fields.push_back(&made);
    };

    for (int row = 0; row < 3; ++row) book_rows_.push_back(std::make_shared<tal::Row>(1));

    asked(book_fields_, *book_rows_[0], said::search::manual_author(), tal::Share{1, 16});
    asked(book_fields_, *book_rows_[1], said::search::manual_title(), tal::Share{8, 16});
    asked(book_fields_, *book_rows_[1], said::search::manual_year(), tal::Share{1, 6});
    asked(book_fields_, *book_rows_[2], said::search::manual_series(), tal::Share{8, 10});
    asked(book_fields_, *book_rows_[2], said::search::manual_volume(), tal::Share{1, 5});
    asked(book_fields_, *book_rows_[2], said::search::manual_narrator(), tal::Share{8, 10});

    for (int row = 0; row < 2; ++row) comic_rows_.push_back(std::make_shared<tal::Row>(1));

    asked(comic_fields_, *comic_rows_[0], said::comics::series_field(), tal::Share{1, 16});
    asked(comic_fields_, *comic_rows_[1], said::comics::number_field(), tal::Share{1, 7});
    asked(comic_fields_, *comic_rows_[1], said::comics::title_field(), tal::Share{8, 12});
    asked(comic_fields_, *comic_rows_[1], said::comics::year_field(), tal::Share{1, 6});
}

// Every field of the section, those of a book and of a comic among them, shown or not.
std::vector<tal::Field*> ManualSection::fields() const {
    std::vector<tal::Field*> made = book_fields_;

    made.insert(made.end(), comic_fields_.begin(), comic_fields_.end());
    made.push_back(field_);

    return made;
}

// The field after `one` of those of a book or a comic (before it when `back`), the first after the
// last; none where the section asks for one name.
tal::Field* ManualSection::after(const tal::Node& one, bool back) const {
    const auto found = std::find(asked_.begin(), asked_.end(), &one);

    if (found == asked_.end()) return nullptr;

    const std::size_t at = static_cast<std::size_t>(found - asked_.begin());

    return asked_[(at + (back ? asked_.size() - 1 : 1)) % asked_.size()];
}

// The rows that ask for what `shape` wants: of several comics only the one of their series.
std::vector<std::shared_ptr<tal::Row>> ManualSection::rows_of(Shape shape) const {
    switch (shape) {
        case Shape::book: return book_rows_;
        case Shape::comic: return comic_rows_;
        case Shape::comics: return {comic_rows_.front()};
        case Shape::name: break;
    }

    return {asking_};
}

// The rows of `shape` in place of those shown.
void ManualSection::turn_to(Shape shape) {
    if (shape == shape_) return;

    for (const std::shared_ptr<tal::Row>& row : rows_of(shape_)) (void)children().remove(*row);

    // The note under the fields stays the last.
    for (const std::shared_ptr<tal::Row>& row : rows_of(shape)) (void)children().insert(children().size() - 1, row);

    shape_ = shape;
    asked_ = shape == Shape::book ? book_fields_ : shape == Shape::comic ? comic_fields_ : shape == Shape::comics ? std::vector<tal::Field*>{comic_fields_.front()} : std::vector<tal::Field*>{};
}

// The fields of a book holding what is known of `one`: the author, the title and the year, the
// series and its volume, the narrator.
void ManualSection::show_book(const Book& one) {
    const std::array<std::string, 6> known{one.author, one.title, one.year ? std::to_string(*one.year) : std::string{}, one.series, one.volume, one.narrator};

    turn_to(Shape::book);

    for (std::size_t at = 0; at < known.size(); ++at) book_fields_[at]->text = known[at];

    note_->text = said::search::manual_example_book();
    note_->marks = std::vector<tal::Mark>{};
}

// The fields of a comic holding what is known of `one`: its series, its number ("3", "#12",
// "SP1"), its title and its year; of `several` of a series only the series, which goes for all.
void ManualSection::show_comic(const Comic& one, bool several) {
    turn_to(several ? Shape::comics : Shape::comic);
    comic_fields_[0]->text = one.series + (one.began ? " {" + std::to_string(*one.began) + "}" : std::string{});
    comic_fields_[1]->text = number_said(one);
    comic_fields_[2]->text = one.title;
    comic_fields_[3]->text = one.year ? std::to_string(*one.year) : std::string{};
    note_->text = several ? said::comics::manual_example_several() : said::comics::manual_example();
    note_->marks = std::vector<tal::Mark>{};
}

// What is typed: the name in the field, or of a book or a comic all its fields as one name
// (`book_written`, `comic_written`); empty where it is not enough for one: a book without an author
// or a title, a comic without a series, a year of other than four digits, a volume or a number that
// is none.
std::string ManualSection::typed() const {
    const auto year_in = [](const std::string& text) {
        const bool digits = text.size() == 4 && std::all_of(text.begin(), text.end(), [](char digit) { return digit >= '0' && digit <= '9'; });

        return digits ? std::optional<int>{std::stoi(text)} : std::nullopt;
    };

    if (shape_ == Shape::name) return *field_->text;

    if (shape_ == Shape::comics) return comic_fields_[0]->text->empty() ? std::string{} : *comic_fields_[0]->text + " |";

    if (shape_ == Shape::comic) {
        const std::string number = *comic_fields_[1]->text;
        const std::string made_year = *comic_fields_[3]->text;
        Comic made;

        made.series = *comic_fields_[0]->text;
        made.title = *comic_fields_[2]->text;
        made.year = year_in(made_year);

        if (made.series.empty() || (!made_year.empty() && !made.year) || !take_number(made, number)) return {};

        return comic_written(made);
    }

    const std::string year = *book_fields_[2]->text;
    const std::string volume = *book_fields_[4]->text;
    Book made{*book_fields_[0]->text, *book_fields_[1]->text, std::nullopt, *book_fields_[3]->text, volume_tidied(volume), *book_fields_[5]->text};

    if (made.author.empty() || made.title.empty() || (made.volume.empty() && !volume.empty())) return {};

    if (!year.empty()) {
        made.year = year_in(year);

        if (!made.year) return {};
    }

    return book_written(made);
}

// The field holding `typed`, named for an album when `music`, the example under it.
void ManualSection::show(std::string typed, bool music) {
    turn_to(Shape::name);
    music_ = music;
    named_->text = music ? said::search::manual_field_music() : said::search::manual_field();
    field_->text = std::move(typed);
    note_->text = music ? said::search::manual_example_music() : said::search::manual_example();
    note_->marks = std::vector<tal::Mark>{};
}

// Says under the field why what was typed was refused (`why`), in the part "warn".
void ManualSection::say_refused(std::string why) {
    note_->marks = std::vector<tal::Mark>{tal::Mark{0, why.size(), "warn", {}}};
    note_->text = std::move(why);
}

// The details of the candidate `candidate` of `seeking` (at `place` among the results), in the class
// "detail": the heading "Wynik N · Title (Year)"; who directed it with its genres faint, and two lines
// of what it is about, once its details came, "⠸ wczytuję opis" while they are asked; then what
// speaks for it in one line, ✓ for what fits, ✗ for what does not, · for the rest. Nothing without
// a candidate.
void DetailSection::show(const WorkSeeking& seeking, std::optional<std::size_t> candidate, std::size_t place) {
    add_class("detail");
    clear();
    facts_.clear();
    about_.clear();
    evidence_.clear();

    if (!candidate || *candidate >= seeking.found().candidates.size()) return;

    const Candidate& one = seeking.found().candidates[*candidate];
    const std::optional<Details>* told = seeking.details(*candidate);

    start_section(said::search::result(std::to_string(place + 1), one.title + " (" + year_of(one) + ")"));

    if (told == nullptr) {
        line(std::string{spinner_now(*this)} + " " + said::search::loading()).marks = std::vector<tal::Mark>{tal::Mark{0, spinner_frame(0).size(), "busy", {}}};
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
            keep_words(about_);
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
// (both in the part "field", as fields to type in; "field-warn" when another file has that number
// too), the title of its episode and its length.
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
            case 2: return plain(" " + std::to_string(pairing.season()), "field");
            case 3: return plain(" " + (pair.number ? std::to_string(*pair.number) : std::string{}), pairing.doubled(row) ? "field-warn" : "field");
            case 4: return episode != nullptr ? plain(episode->title) : plain("—", "original");
            default:
                if (episode != nullptr && episode->runtime) return plain(said::episodes::minutes(std::to_string(episode->runtime->count())), "original");

                return plain(file.length ? clock_of(*file.length) : std::string{}, "original");
        }
    }

    // Shows the files of `pairing` (none: nothing).
    void bind(const EpisodesPairing* pairing) { pairing_ = pairing; }

    // The rows changed.
    void tell_reset() { tell(tal::Changes{tal::Changes::Kind::reset}); }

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
// The table of the files of the episodes, as high as its rows: with the focus, the caret stands in
// the number of the file under the cursor while one is typed there (`typing`, after its digits)
// or while it has none (at its start), as in a field.
class EpisodesSection::Files : public ResultTable {
public:
    explicit Files(std::shared_ptr<tal::Model> model) : ResultTable(std::move(model)) {}

    // Shows the files of `pairing` (none: nothing).
    void bind(const EpisodesPairing* pairing) {
        pairing_ = pairing;
        typing_.reset();
    }

    // The file whose number is typed now (none: no number typed).
    [[nodiscard]] std::optional<std::size_t> typing() const { return typing_; }

    // The number of the file `file` typed now (none: no number typed).
    void set_typing(std::optional<std::size_t> file) { typing_ = file; }

    // Where the caret stands, inside the box: in the cell of the number of the current row.
    [[nodiscard]] std::optional<tal::Caret> caret() const override {
        const std::size_t row = shown();

        if (pairing_ == nullptr || row >= pairing_->pairs().size() || row < top() || row >= top() + window()) return std::nullopt;

        const std::optional<int> number = pairing_->pairs()[row].number;

        if (number && typing_ != row) return std::nullopt;

        const tal::Sides in = inset();
        const tal::Area at = cell(row, 3, area().size.wide - in.left - in.right);
        const int digits = number ? static_cast<int>(std::to_string(*number).size()) : 0;

        return tal::Caret{{at.at.x + 1 + digits, above() + static_cast<int>(row - top())}};
    }

private:
    const EpisodesPairing* pairing_ = nullptr;
    std::optional<std::size_t> typing_;
};

EpisodesSection::EpisodesSection() : rows_(std::make_shared<Rows>()) {
    add_class("episodes");
    named_ = &start_section(said::episodes::heading(std::string{}));
    season_ = &children().add<tal::Label>();
    season_->elide = tal::Elide::end;
    files_ = &children().add<Files>(rows_);
    files_->add_class("results");
    files_->columns = std::vector<tal::Heading>{{std::string{}, tal::Share{0, 1}, tal::Edge::start},          {said::episodes::column_file(), tal::Share{3, 16}, tal::Edge::start},
                                                {said::episodes::column_season(), tal::Share{0, 4}, tal::Edge::start}, {said::episodes::column_number(), tal::Share{0, 4}, tal::Edge::start},
                                                {said::episodes::column_title(), tal::Share{2, 10, 1}, tal::Edge::start}, {said::episodes::column_length(), tal::Share{0, 8, 2}, tal::Edge::end}};
    summary_ = &children().add<tal::Label>();
    summary_->elide = tal::Elide::end;
    heard_.add(files_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(files_->current)) files_->set_typing(std::nullopt);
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
            take_digit(static_cast<int>(letter - U'0'));

            return;
        }

        files_->set_typing(std::nullopt);

        if (by != 0 && mods == tal::Mods{}) pairing_->step(file, by);
        else if (by != 0 && mods == tal::Mods{.alt = true}) pairing_->turn(by);
        else if (letter == U' ' && mods == tal::Mods{}) pairing_->toggle(file);
        else if (what.key == *tal::Key::from_string("Alt+N")) pairing_->number_from(file);
        else return;

        what.take();
    }));
}

// The tracks of an album another album holds the same, a row each: the box (■ marked to go into
// the library's trash), the track, where the other is, its q there and the size of this one.
class DoublesSection::Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const DoubledRow& one = rows_[row];
        const bool marked = std::find(marked_.begin(), marked_.end(), one.place) != marked_.end();
        const auto plain = [](std::string text, std::string part = {}) { return tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}; };

        switch (column) {
            case 0: return plain(marked ? "■" : "□", marked ? "on" : "original");
            case 1: return plain(one.track);
            case 2: return plain(one.there, "original");
            case 3: return plain(one.q, "original");
            default: return plain(one.size, "original");
        }
    }

    // Shows `rows`, those of `marked` marked.
    void bind(std::vector<DoubledRow> rows, std::vector<std::string> marked) {
        rows_ = std::move(rows);
        marked_ = std::move(marked);
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<DoubledRow> rows_;
    std::vector<std::string> marked_;
};

// The tracks of an album some of whose tracks other albums hold (`DoubledRow`), in the class
// "doubles": the heading, then a row a track; Space marks the one under the cursor to go into the
// library's trash with the album put right, or takes it back (`Intake::mark_doubles`).
DoublesSection::DoublesSection() : rows_(std::make_shared<Rows>()) {
    add_class("doubles");
    start_section(said::review::doubles_heading());
    tracks_ = &children().add<ResultTable>(rows_);
    tracks_->add_class("results");
    tracks_->columns = std::vector<tal::Heading>{{std::string{}, tal::Share{0, 1}, tal::Edge::start},
                                                 {said::review::doubles_track(), tal::Share{3, 14}, tal::Edge::start},
                                                 {said::review::doubles_there(), tal::Share{3, 14}, tal::Edge::start},
                                                 {said::review::doubles_q(), tal::Share{0, 6}, tal::Edge::end},
                                                 {said::review::doubles_size(), tal::Share{0, 8}, tal::Edge::end}};
    heard_.add(tracks_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != *tal::Key::from_string("Space") || intake_ == nullptr || !item_ || *item_ >= intake_->items().size()) return;

        what.take();

        const std::size_t row = *tracks_->current;

        if (row >= listed_.size()) return;

        const std::vector<std::string>& marked = intake_->items()[*item_].doubled;
        const std::string& place = listed_[row].place;

        intake_->mark_doubles(*item_, {place}, std::find(marked.begin(), marked.end(), place) == marked.end());
    }));
}

// The table of the tracks.
tal::Table& DoublesSection::tracks() const { return *tracks_; }

// Shows `rows` of the album `item` of `intake`, those it marks marked; the cursor stays where it
// was while the album is the same.
void DoublesSection::bind(std::shared_ptr<Intake> intake, std::optional<std::size_t> item, std::vector<DoubledRow> rows) {
    const bool same = item == item_ && intake == intake_;
    std::vector<std::string> marked = intake != nullptr && item && *item < intake->items().size() ? intake->items()[*item].doubled : std::vector<std::string>{};

    intake_ = std::move(intake);
    item_ = item;
    listed_ = rows;
    rows_->bind(std::move(rows), std::move(marked));

    if (!same || *tracks_->current >= listed_.size()) tracks_->current = 0;
}

// The digit `digit` typed on the file under the cursor: its number, or, right after another digit
// on it, the number with the digit after it.
void EpisodesSection::take_digit(int digit) {
    const std::size_t file = *files_->current;

    if (file >= pairing_->pairs().size()) return;

    const std::optional<int> was = pairing_->pairs()[file].number;
    const int made = files_->typing() == file && was ? *was * 10 + digit : digit;

    files_->set_typing(file);

    if (made < 1000) pairing_->number(file, made);
}

// Shows the files of `pairing` (none: nothing), the cursor on the first.
void EpisodesSection::bind(EpisodesPairing* pairing) {
    pairing_ = pairing;
    rows_->bind(pairing);
    files_->bind(pairing);
    files_->current = 0;
}

// The table of the files.
tal::Table& EpisodesSection::files() const { return *files_; }

// The section as the pairing stands.
void EpisodesSection::show() {
    if (pairing_ == nullptr) return;

    const EpisodesPairing& pairing = *pairing_;

    rows_->tell_reset();
    named_->text = "── " + said::episodes::heading(pairing.asking() || pairing.listed() ? pairing.source() : said::episodes::by_hand()) + " ";

    if (pairing.asking()) {
        const std::string text = std::string{spinner_now(*this)} + " " + said::episodes::asking();

        season_->text = text;
        season_->marks = std::vector<tal::Mark>{tal::Mark{0, spinner_frame(0).size(), "busy", {}}};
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
