#include "searching.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <string_view>
#include <tuple>
#include <utility>

#include "tal/clock.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "forms.hpp"
#include "itemforms.hpp"
#include "nfo.hpp"
#include "options.hpp"
#include "mediasaid.hpp"
#include "said.hpp"
#include "tidying.hpp"
#include "web.hpp"

namespace twa {

namespace {

using namespace std::chrono_literals;

// How long the typing rests before the sources are asked.
constexpr auto typing_rest = 400ms;

// How long the cursor rests on a result before its details are asked.
constexpr auto pointing_rest = 250ms;

// A click on the column of titles of a row of the results, `x` columns into it.
struct TitleClicked : tal::Event {
    TitleClicked(std::size_t at, int across) : row(at), x(across) {}

    std::size_t row;
    int x;
};

// The table of the results: a click in the column of titles (the second) tells `TitleClicked`
// with where it fell in it, for the marks of the series and seasons that open and close.
class Results : public tal::Table {
public:
    explicit Results(std::shared_ptr<tal::Model> model) : Table(std::move(model), {}) {}

protected:
    void clicked(std::size_t row, int x) override {
        const tal::Sides in = inset();
        const tal::Area title = cell(row, 1, area().size.wide - in.left - in.right);

        if (x < title.at.x || x >= title.at.x + title.size.wide) return;

        TitleClicked told{row, x - title.at.x};

        notified(told);
    }
};

// The year typed in `text`, or none when it is no year.
std::optional<int> year_typed(const std::string& text) {
    int made = 0;
    const auto [end, fault] = std::from_chars(text.data(), text.data() + text.size(), made);

    if (text.empty() || fault != std::errc{} || end != text.data() + text.size() || made < 1800 || made > 3000) return std::nullopt;

    return made;
}

// The first year of `one`, as text, or "—".
std::string year_of(const Candidate& one) { return one.years.empty() ? std::string{"—"} : std::to_string(one.years.front()); }

// The code of the episode `one`: "S02E05".
std::string episode_code(const Telecast& one) {
    const auto two = [](int number) { return (number < 10 ? "0" : "") + std::to_string(number); };

    return "S" + two(one.season) + "E" + two(one.number);
}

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

// The numbers of `one` at the sources: its own, then those its source knows elsewhere.
std::vector<Identity> numbers_of(const Candidate& one) {
    std::vector<Identity> made{Identity{one.source, one.id}};

    for (const Identity& number : one.numbers)
        if (std::find(made.begin(), made.end(), number) == made.end()) made.push_back(number);

    return made;
}

// Whether `id` is written as a number ("4780", "tt0074554", "Q123"), not as a name.
bool numeral(std::string_view id) {
    const std::size_t from = id.starts_with("tt") ? 2 : id.starts_with("Q") ? 1 : 0;

    return id.size() > from && std::all_of(id.begin() + static_cast<std::ptrdiff_t>(from), id.end(), [](char one) { return one >= '0' && one <= '9'; });
}

}

// `said` with its candidate `candidate` chosen by hand: certain, with its own share.
Consulted chosen_of(Consulted said, std::size_t candidate) {
    said.judged.best = candidate;
    said.judged.verdict = Verdict::certain;
    said.judged.certainty = candidate < said.judged.certainties.size() ? said.judged.certainties[candidate] : 0.0;

    return said;
}

// The candidates of `said`, the one the most speaks for first (`Judged::certainties`).
std::vector<std::size_t> ordered(const Consulted& said) {
    std::vector<std::size_t> made;

    for (std::size_t at = 0; at < said.candidates.size(); ++at) made.push_back(at);

    const auto share = [&said](std::size_t at) { return at < said.judged.certainties.size() ? said.judged.certainties[at] : 0.0; };

    std::stable_sort(made.begin(), made.end(), [&share](std::size_t one, std::size_t other) { return share(one) > share(other); });

    return made;
}

// How much a share `certainty` speaks for a candidate, in three dots: "●●○".
std::string fit_said(double certainty) {
    const int full = std::clamp(static_cast<int>(std::lround(certainty * 3.0)), 0, 3);
    std::string made;

    for (int at = 0; at < 3; ++at) made += at < full ? "●" : "○";

    return made;
}

// The lines of the results as the table shows them, a row of entries each, in the columns of the
// kind sought (`SearchForm::laid`).
class SearchForm::Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const std::vector<tal::Entry>& one = rows_.at(row);

        return column < one.size() ? one[column] : tal::Entry{};
    }

    // Holds `made` in place of the rows there were.
    void set(std::vector<std::vector<tal::Entry>> made) {
        rows_ = std::move(made);
        told(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// The window that searches the sources for the item `name` (in the class "search"), recognized as
// `known`, its name once chosen laid out for `server` (and shown, when the choice is `renaming`
// it), asked through `inquiry`. At the top the title and the year from its name and the kind sought
// (film, series or both: three chips, a click or Ctrl+F turns it); under them what the file says
// (the size of its picture, its length, what went from its name: `Named::tail`, `Named::dated`) and
// how each source answered, as it answers. The results come in order of what speaks for them
// (`Judged::certainties`), their sources by letters; a series opens (→) on its seasons and a season
// on its episodes (`Inquiry::telecasts`, asked as the series first opens), the season and the
// episode the file names opened and marked; beside them the details of the one under the cursor
// (asked in the background once the cursor rests): its poster, title, director, genres and three
// lines of what it is about, what speaks for it and the name it gives. The sources are asked one
// after another once the typing rests for 400 ms, or at once on Enter in a field; a search under
// way is not asked again before it ends, but once more after it with what is typed then. What the
// sources said already of `known` is shown at once, unasked; else they are asked at once. "Choose"
// (Enter in the results) tells `Identified` (of an episode, the item named by it; of a series or a
// season, by the episode its name says), "Choose and next" (Ctrl+Enter) the same with the next item
// wanted; Alt+R asks for the name by hand (`ManualAsked`, with the title and the year typed). Found
// nothing, the window says so in the middle, with "Search again", "Type it…" (the default) and
// "Leave unrecognized" at the foot. The keys it takes now go out as `KeysTold`.
SearchForm::SearchForm(std::string name, Recognized known, Server server, std::shared_ptr<Inquiry> inquiry, bool renaming)
    : Form(said::search::title(name)),
      name_(std::move(name)),
      known_(std::move(known)),
      server_(server),
      renaming_(renaming),
      inquiry_(std::move(inquiry)),
      seeking_(known_.form() == twa::Form::series ? Seeking::series : Seeking::films),
      heard_from_(inquiry_->sources().size(), Heard::waiting),
      counted_(inquiry_->sources().size(), 0),
      rows_(std::make_shared<Rows>()) {
    add_class("search");

    const Clues clues = known_.clues();
    tal::Row& asking = body().children().add<tal::Row>(1);

    (void)asking.children().add<tal::Label>(said::search::title_field()).add_class("hint");
    title_ = &asking.children().add<tal::Field>();
    title_->share(tal::Share{30, 20});
    title_->text = clues.title;
    (void)asking.children().add<tal::Label>(said::search::year_field()).add_class("hint");
    year_ = &asking.children().add<tal::Field>();
    year_->share(tal::Share{1, 8});
    year_->hint = "—";
    year_->text = clues.year ? std::to_string(*clues.year) : std::string{};

    for (const Seeking one : {Seeking::films, Seeking::series, Seeking::all}) {
        tal::Label& chip = asking.children().add<tal::Label>();

        chips_.push_back(&chip);
        heard_.add(chip.on<tal::MouseEvent>([this, one](tal::MouseEvent& what) {
            if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

            what.take();
            seek(one);
        }));
    }

    std::vector<std::string> from;

    if (!clues.picture.empty()) from.push_back(clues.picture);

    if (clues.length) from.push_back(clock_of(*clues.length));

    if (!known_.name.tail.empty())
        from.push_back(known_.name.dated ? said::search::without_both(known_.name.tail) : said::search::without_tail(known_.name.tail));
    else if (known_.name.dated)
        from.push_back(said::search::without_date());

    std::string file_said;

    for (const std::string& one : from) file_said += (file_said.empty() ? "" : " · ") + one;

    file_said_ = file_said.empty() ? std::string{} : said::search::from_file(file_said);
    clues_ = &body().children().add<tal::Label>(file_said_);
    clues_->add_class("hint");
    clues_->elide = tal::Elide::end;
    sources_ = &body().children().add<tal::Label>();
    sources_->elide = tal::Elide::end;
    middle_ = &body().children().add<tal::Column>();
    middle_->share(tal::Share{1, 0});

    auto sides = std::make_shared<tal::Row>(1);

    sides->share(tal::Share{1, 0});

    tal::Column& listing = sides->children().add<tal::Column>();

    listing.share(tal::Share{3, 30});
    (void)listing.children().add<tal::Rule>();
    results_ = &listing.children().add<Results>(rows_);
    results_->share(tal::Share{1, 0});
    (void)sides->children().add<tal::Rule>(tal::Axis::vertical);

    tal::Column& side = sides->children().add<tal::Column>();
    tal::Row& top = side.children().add<tal::Row>(1);

    side.share(tal::Share{2, 24});
    picture_ = &top.children().add<PosterPicture>();

    tal::Column& words = top.children().add<tal::Column>();

    words.share(tal::Share{1, 0});
    heading_ = &words.children().add<tal::Label>();
    heading_->add_class("heading");
    heading_->wrap = true;
    facts_ = &words.children().add<tal::Label>();
    facts_->wrap = true;
    about_ = &side.children().add<tal::Label>();
    about_->wrap = true;
    about_->most_lines = 3;
    more_ = &side.children().add<tal::Label>();
    more_->add_class("hint");
    (void)side.children().add<tal::Rule>();
    evidence_ = &side.children().add<tal::Label>();
    evidence_->wrap = true;
    target_ = &side.children().add<tal::Label>();
    target_->wrap = true;
    turning_ = &side.children().add<tal::Label>();
    turning_->add_class("hint");
    turning_->wrap = true;
    sides_ = sides;

    auto nothing = std::make_shared<tal::Align>(tal::Axis::vertical, tal::Edge::middle);
    tal::Column& saying = nothing->children().add<tal::Column>();

    nothing->share(tal::Share{1, 0});

    tal::Label& none = saying.children().add<tal::Label>(said::search::none());
    tal::Label& none_hint = saying.children().add<tal::Label>(said::search::none_hint());

    none.justify = tal::Edge::middle;
    none_hint.justify = tal::Edge::middle;
    none_hint.add_class("hint");
    nothing_ = nothing;
    (void)body().children().add<tal::Rule>();
    foot_ = &body().children().add<tal::Row>(1);

    pick_ = std::make_shared<tal::Action>(said::search::pick());
    pick_next_ = std::make_shared<tal::Action>(said::search::pick_next(), std::nullopt, *tal::Key::from_string("Ctrl+Enter"));
    manual_ = std::make_shared<tal::Action>(said::search::manual(), std::nullopt, *tal::Key::from_string("Alt+R"));
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    again_ = std::make_shared<tal::Action>(said::search::again());
    leave_ = std::make_shared<tal::Action>(said::search::leave());

    for (const std::shared_ptr<tal::Action>& one : {pick_, pick_next_, cancel_, manual_}) bind(one);

    heard_.add(pick_->on<tal::Run>([this](tal::Run&) { choose(false); }));
    heard_.add(pick_next_->on<tal::Run>([this](tal::Run&) { choose(true); }));
    heard_.add(manual_->on<tal::Run>([this](tal::Run&) {
        ManualAsked asked{*title_->text + (year_->text->empty() ? std::string{} : " (" + *year_->text + ")")};

        notified(asked);
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(leave_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(again_->on<tal::Run>([this](tal::Run&) { search(); }));
    heard_.add(on<tal::Arranged>([this](tal::Arranged&) {
        retired_.clear();
        told();
    }));
    heard_.add(about_->on<tal::Arranged>([this](tal::Arranged&) {
        const int wide = about_->area().size.wide;
        const bool cut = wide > 0 && tal::text::wrapped(*about_->text, wide, rendering()).size() > static_cast<std::size_t>(*about_->most_lines);
        const std::string wanted = cut ? said::search::more() : std::string{};

        if (*more_->text != wanted) more_->text = wanted;
    }));

    for (tal::Field* one : {title_, year_}) {
        heard_.add(one->on<tal::Changed>([this, one](tal::Changed& what) {
            if (what.of(one->text) && !filling_) typed();
        }));
        heard_.add(one->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key != tal::Key{tal::Code::enter}) return;

            what.take();
            search();
        }));
    }

    heard_.add(results_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key == *tal::Key::from_string("Ctrl+Enter")) {
            what.take();
            choose(true);
        } else if (what.key == tal::Key{tal::Code::right} || what.key == tal::Key{tal::Code::left}) {
            what.take();
            open(*results_->current, what.key == tal::Key{tal::Code::right});
        }
    }));
    heard_.add(results_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        choose(false);
    }));
    heard_.add(results_->on<TitleClicked>([this](TitleClicked& what) { marked(what.row, what.x); }));
    heard_.add(results_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(results_->current)) pointed();
    }));
    heard_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != *tal::Key::from_string("Ctrl+F")) return;

        what.take();
        seek(seeking_ == Seeking::films ? Seeking::series : seeking_ == Seeking::series ? Seeking::all : Seeking::films);
    }));

    if (known_.consulted && !known_.consulted->candidates.empty()) {
        found_ = *known_.consulted;

        for (std::size_t at = 0; at < heard_from_.size(); ++at) {
            const std::string id{inquiry_->sources()[at]->id()};
            const auto said_by = [&id](const std::vector<std::string>& ids) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };

            heard_from_[at] = said_by(found_.answered) ? Heard::answered : said_by(found_.silent) ? Heard::silent : Heard::waiting;
            counted_[at] = static_cast<std::size_t>(std::count_if(found_.candidates.begin(), found_.candidates.end(),
                                                                  [&id, &said_by](const Candidate& one) { return one.source == id || said_by(one.also_at); }));
        }

        shown();
    } else {
        shown();
        search();
    }
}

// The focus goes to the results when there are any, else to the title, once the window is shown.
void SearchForm::focused() { standing_ = order_.empty() ? standing(*this, *title_) : standing(*this, *results_); }

// Most of the room: nine tenths across, all but four rows down.
tal::Size SearchForm::measure(tal::Limits room) const {
    const int wide = std::max(72, room.most.wide * 9 / 10);
    const int high = std::max(16, room.most.high - 4);

    return tal::Size{std::clamp(wide, room.least.wide, std::max(room.most.wide, room.least.wide)), std::clamp(high, room.least.high, std::max(room.most.high, room.least.high))};
}

// Seeks the kind `how` from now on, the sources asked again when it changed.
void SearchForm::seek(Seeking how) {
    if (how == seeking_) return;

    seeking_ = how;
    shown();
    search();
}

// What is typed, as the clues of a search: the title and the year typed, the rest of the file. With
// a link typed in place of the title, the file's own title (the work is asked by its number), or
// the title the address spells when it is searched by its name (`link_named_`).
Clues SearchForm::clues_now() const {
    Clues made = known_.clues();
    const std::optional<int> year = year_typed(*year_->text);

    if (!link_) {
        made.title = *title_->text;
        made.year = year;
    } else if (link_named_) {
        made.title = link_->title;
        made.year = year ? year : link_->year;
    } else if (year) {
        made.year = year;
    }

    return made;
}

// The item as it stands once the candidate `candidate` is chosen: named by the title and the year
// typed where the candidate bears them out, else by the candidate's (`settled`), and by the
// episode `episode` when one is chosen, its name laid out for the server.
Recognized SearchForm::chosen(std::size_t candidate, const Telecast* episode) const {
    Recognized base = known_;
    const Clues typed = clues_now();

    base.name.title = typed.title;
    base.name.year = typed.year;
    base.described_year.reset();

    if (episode != nullptr) {
        base.name.season = episode->season;
        base.name.episode = episode->number;
        base.name.episode_title = episode->title;
    }

    return settled(std::move(base), chosen_of(found_, candidate), server_);
}

// Says over the foot that `many` files of the batch of this title (the one searched for among
// them) do not say their episodes' numbers, so that choosing the series gives them their episodes;
// nothing for none.
void SearchForm::unnumbered(std::size_t many) {
    if (many == 0) return;

    if (unnumbered_ == nullptr) {
        unnumbered_ = &body().children().add<tal::Label>();
        unnumbered_->add_class("offer");
        unnumbered_->elide = tal::Elide::end;
    }

    unnumbered_->text = said::search::unnumbered(many, std::to_string(many), known_.name.title);
}

// The typing changed: the sources are asked once it rests (`paused`).
void SearchForm::typed() {
    typed_ = true;
    pauses_.cancel();
    pauses_.run(paused());
}

// Asks the sources once the typing rested for a while.
tal::Task<void> SearchForm::paused() {
    co_await tal::after(typing_rest);

    search();
}

// Asks the sources at once (`sought`), unless a search is under way: that one is asked once more
// after it ends. Nothing without a title; an address twa does not know (`address_like`, or one of
// music) is said to be such, and nothing is asked.
void SearchForm::search() {
    pauses_.cancel();

    if (title_->text->empty()) return;

    const std::optional<Link> parsed = link_of(*title_->text);

    unrecognized_ = parsed ? parsed->music : address_like(*title_->text);

    if (unrecognized_) {
        searches_.cancel();
        searching_ = false;
        wanted_ = false;
        link_.reset();
        link_named_ = false;
        found_ = Consulted{};
        details_.clear();
        telecasts_.clear();
        opened_.clear();
        seasons_.clear();
        heard_from_.assign(heard_from_.size(), Heard::waiting);
        shown();

        return;
    }

    if (searching_) {
        wanted_ = true;

        return;
    }

    searching_ = true;
    wanted_ = false;
    shown();
    searches_.run(sought());
}

// The title typed set to `typed` and searched at once (`search`).
void SearchForm::search_for(std::string typed) {
    filling_ = true;
    title_->text = std::move(typed);
    filling_ = false;
    search();
}

// Asks the sources what is typed (`asked`), again while more was typed meanwhile; then keeps the
// answers in the library and shows the results, the focus going to them after the first search when
// nothing was typed before it, and after a work found by a link (its episode opened, when the
// address names one). A link typed asks for its work by its number (`linked_asked`), the kind
// sought following what the address tells; when no source knows the number, or the address gives no
// number, the title and the year it spells are searched (the year set in its field when none is
// typed).
tal::Task<void> SearchForm::sought() {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    Consulted made;

    do {
        wanted_ = false;
        link_ = link_of(*title_->text);
        link_named_ = false;
        unknown_to_.clear();

        if (link_ && link_->form) seeking_ = *link_->form == twa::Form::film ? Seeking::films : Seeking::series;

        clued();

        try {
            if (link_ && !link_->number.kind.empty()) {
                tal::Task<Consulted> asking_link = linked_asked(*link_, seeking_);

                made = co_await std::move(asking_link);
            }

            if (link_ && made.candidates.empty() && !link_->title.empty()) {
                link_named_ = true;

                if (link_->year && year_->text->empty()) {
                    filling_ = true;
                    year_->text = std::to_string(*link_->year);
                    filling_ = false;
                }

                clued();
            }

            if (!link_ || link_named_) {
                tal::Task<Consulted> asking_now = asked(clues_now(), seeking_);

                made = co_await std::move(asking_now);
            }
        } catch (const tal::Trouble&) {
            made = Consulted{};
        }
    } while (wanted_);

    try {
        tal::Task<void> keeping = asking->kept();

        co_await std::move(keeping);
    } catch (const tal::Trouble&) {
    }

    found_ = std::move(made);
    details_.clear();
    telecasts_.clear();
    opened_.clear();
    seasons_.clear();
    searching_ = false;
    ++searches_made_;
    shown();

    if (order_.empty()) co_return;

    results_->current = 0;

    if (!typed_ && searches_made_ == 1) results_->focus();

    if (link_ && !link_named_) {
        results_->focus();
        standing_ = standing(*this, *results_);
    }

    if (link_ && !link_named_ && link_->episode && found_.candidates[order_.front()].form == twa::Form::series) open(0, true);
}

// What the sources say of `clues` for the kind `how`: each source asked in turn
// (`Inquiry::heard`), its answer joined to those before (`Inquiry::joined`) and the line of the
// sources shown anew as it comes; once one is certain the sources after are not asked. Films or
// series as asked, or both, the candidates of both together (a film and a series are never the
// same) and weighed together.
tal::Task<Consulted> SearchForm::asked(Clues clues, Seeking how) {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    const std::size_t many = asking->sources().size();
    std::vector<twa::Form> forms;
    Consulted made;

    if (how != Seeking::series) forms.push_back(twa::Form::film);

    if (how != Seeking::films) forms.push_back(twa::Form::series);

    heard_from_.assign(many, Heard::waiting);
    counted_.assign(many, 0);

    for (const twa::Form form : forms) {
        Consulted one;

        for (std::size_t at = 0; at < many; ++at) {
            const Heard before = heard_from_[at];

            heard_from_[at] = Heard::asking;
            sourced();

            try {
                tal::Task<std::vector<Candidate>> hearing = asking->heard(at, clues, form, false);
                const std::vector<Candidate> found = co_await std::move(hearing);

                asking->joined(one, at, found, clues);
                heard_from_[at] = Heard::answered;
                counted_[at] += found.size();
            } catch (const tal::Trouble&) {
                one.silent.push_back(std::string{asking->sources()[at]->id()});
                heard_from_[at] = before == Heard::answered ? Heard::answered : Heard::silent;
            }

            sourced();

            if (one.judged.verdict == Verdict::certain) break;
        }

        made.candidates.insert(made.candidates.end(), one.candidates.begin(), one.candidates.end());

        for (const std::string& id : one.answered)
            if (std::find(made.answered.begin(), made.answered.end(), id) == made.answered.end()) made.answered.push_back(id);

        for (const std::string& id : one.silent)
            if (std::find(made.silent.begin(), made.silent.end(), id) == made.silent.end()) made.silent.push_back(id);
    }

    made.judged = judged(clues, made.candidates, this_year(tal::Port<tal::Clock>{}));
    made.identified = false;

    co_return made;
}

// What the sources say of the work `link` names by its number, for the kind `how` (or the form the
// address tells): the sources that know numbers of its kind (`Source::knows`) asked in turn
// (`Inquiry::identified`) until one finds it, the line of the sources shown anew as they answer.
// What a source of less precedence found by the number of another site (Wikidata by that of
// Filmweb) is asked again of the sources before it by the numbers it gives (TMDB by its own first,
// then by that of IMDb), the two joined. The work found is certain, weighed against what the file
// says; nothing found, the sources asked are those that do not know the number (`unknown_to_`).
tal::Task<Consulted> SearchForm::linked_asked(Link link, Seeking how) {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    const std::vector<std::shared_ptr<Source>>& all = asking->sources();
    std::vector<twa::Form> forms;
    std::optional<std::size_t> first;
    Candidate found;
    Consulted made;

    if (link.form) forms.push_back(*link.form);
    else if (how != Seeking::series) forms.push_back(twa::Form::film);

    if (!link.form && how != Seeking::films) forms.push_back(twa::Form::series);

    heard_from_.assign(all.size(), Heard::waiting);
    counted_.assign(all.size(), 0);

    for (const twa::Form form : forms) {
        for (std::size_t at = 0; at < all.size() && !first; ++at) {
            if (!all[at]->knows(link.number.kind)) continue;

            tal::Task<std::vector<Candidate>> hearing = number_asked(at, form, link.number, made);
            const std::vector<Candidate> got = co_await std::move(hearing);

            if (got.empty()) continue;

            found = got.front();
            first = at;
        }

        if (first) break;
    }

    if (!first) {
        for (std::size_t at = 0; at < all.size(); ++at)
            if (heard_from_[at] == Heard::answered) unknown_to_.push_back(source_named(all[at]->id()));

        co_return made;
    }

    bool joined = false;

    for (std::size_t at = 0; at < *first && !joined; ++at) {
        std::vector<Identity> elsewhere = found.numbers;

        std::stable_partition(elsewhere.begin(), elsewhere.end(), [&all, at](const Identity& number) { return number.kind == all[at]->id(); });

        for (const Identity& number : elsewhere) {
            if (!all[at]->knows(number.kind)) continue;

            tal::Task<std::vector<Candidate>> hearing = number_asked(at, found.form, number, made);
            const std::vector<Candidate> got = co_await std::move(hearing);

            if (got.empty()) continue;

            found = merged(got.front(), found);
            joined = true;

            break;
        }
    }

    const tal::Port<tal::Clock> clock{};

    made.candidates = {found};
    made.judged = Judged{0, 1.0, {1.0}, {weighed(known_.clues(), found, this_year(clock))}, Verdict::certain};
    made.identified = true;

    co_return made;
}

// What the source at `at` finds by `number` for the form `form` (`Inquiry::identified`), the line
// of the sources shown as it is asked and as it answers, and `made` told whether it answered.
tal::Task<std::vector<Candidate>> SearchForm::number_asked(std::size_t at, twa::Form form, Identity number, Consulted& made) {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    const std::string id{asking->sources()[at]->id()};
    const Heard before = heard_from_[at];
    std::vector<Candidate> got;

    heard_from_[at] = Heard::asking;
    sourced();

    try {
        tal::Task<std::vector<Candidate>> hearing = asking->identified(at, form, std::move(number), false);

        got = co_await std::move(hearing);
        heard_from_[at] = Heard::answered;
        counted_[at] += got.size();

        if (std::find(made.answered.begin(), made.answered.end(), id) == made.answered.end()) made.answered.push_back(id);
    } catch (const tal::Trouble&) {
        heard_from_[at] = before == Heard::answered ? Heard::answered : Heard::silent;

        made.silent.push_back(id);
    }

    sourced();

    co_return got;
}

// The season and the episode the item is wanted as: those of the link typed, else those its name
// says.
std::pair<std::optional<int>, std::optional<int>> SearchForm::episode_wanted() const {
    if (link_ && link_->episode) return {link_->season, link_->episode};

    return {known_.name.season, known_.name.episode};
}

// Shows the window as it stands: the chip of the kind sought lit, how the sources answered, the
// results in order, and, found nothing, why and what to do then.
void SearchForm::shown() {
    const std::vector<std::string> kinds{said::search::films(), said::search::series(), said::search::all()};

    for (std::size_t at = 0; at < chips_.size(); ++at) {
        chips_[at]->text = " " + kinds[at] + " ";
        chips_[at]->classes(static_cast<std::size_t>(seeking_) == at ? std::vector<std::string>{"label", "chip", "lit"} : std::vector<std::string>{"label", "chip"});
    }

    sourced();
    clued();
    order_ = ordered(found_);
    laid();
    answered(order_.empty() && !searching_ && searches_made_ > 0 && !unrecognized_);
    pick_->enable(!order_.empty());
    pick_next_->enable(!order_.empty());
    pointed();
}

// The line of the sources, each as it stands (`heard_from_`): "✓ TMDB 6" with how many results it
// gave, "⠸ TVmaze…" while it is asked, "✗ Wikidata without an answer", and, faint, one not asked
// (the search ended before it, being certain). A work asked by the number of a link shows the
// sources asked only, "by the address" after them; an address twa does not know, none.
void SearchForm::sourced() {
    const std::vector<std::shared_ptr<Source>>& all = inquiry_->sources();
    std::string made;
    std::vector<tal::Mark> marks;

    const bool by_link = link_ && !link_named_;

    for (std::size_t at = 0; at < all.size() && at < heard_from_.size(); ++at) {
        if (by_link && heard_from_[at] == Heard::waiting) continue;

        const std::string named = source_named(all[at]->id());
        std::string piece;
        std::string part;
        bool whole = false;

        switch (heard_from_[at]) {
            case Heard::answered:
                piece = said::search::answered(named, std::to_string(counted_[at]));
                part = "ok";
                break;
            case Heard::asking:
                piece = said::search::asking(named);
                part = "busy";
                break;
            case Heard::silent:
                piece = said::search::silent(named);
                part = "bad";
                break;
            case Heard::waiting:
                piece = said::search::unasked(named);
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

    if (by_link && !made.empty()) {
        made += " · ";
        marks.push_back(tal::Mark{made.size(), made.size() + said::search::by_link().size(), "faint", {}});
        made += said::search::by_link();
    }

    if (unrecognized_) {
        made.clear();
        marks.clear();
    }

    sources_->text = made;
    sources_->marks = marks;
}

// The line under the title: what the file says, or, with a link typed, what the address gives (its
// site and number, or the title and the year it spells with the sources that do not know its
// number), or that the address is one twa does not know.
void SearchForm::clued() {
    std::string said = file_said_;
    std::vector<tal::Mark> marks;

    if (unrecognized_) {
        said = said::search::unrecognized();
        marks.push_back(tal::Mark{0, said.size(), "bad", {}});
    } else if (link_ && link_named_) {
        said = link_->year ? said::search::from_link_title_year(link_->site, link_->title, std::to_string(*link_->year)) : said::search::from_link_title(link_->site, link_->title);

        std::string unknown;

        for (const std::string& one : unknown_to_) unknown += (unknown.empty() ? "" : ", ") + one;

        if (!unknown.empty()) said += " · " + said::search::link_unknown(unknown_to_.size(), unknown);
    } else if (link_) {
        const std::string& id = link_->number.id;

        if (!numeral(id) && !link_->title.empty()) said = said::search::from_link_named(link_->site, link_->title);
        else if (link_->form == twa::Form::film) said = said::search::from_link_film(link_->site, id);
        else if (link_->form == twa::Form::series) said = said::search::from_link_series(link_->site, id);
        else said = said::search::from_link(link_->site, id);

        if (link_->episode) said += " · " + episode_code(Telecast{*link_->season, *link_->episode, {}, {}});
    }

    if (*clues_->text != said) clues_->text = said;

    if (*clues_->marks != marks) clues_->marks = marks;
}

// The lines of the results, in the columns of the kind sought (the count of episodes in place of
// the runtime and no kind for series): each result in order, its original title faint and its
// sources by letter; the seasons of a series opened under it and the episodes of a season opened
// under that, each episode across the row, the one the file names marked; a season whose episodes
// the source did not give says so. The rows of the table told anew.
void SearchForm::laid() {
    const bool series_only = seeking_ == Seeking::series;
    std::vector<tal::Heading> columns{{said::search::column_fit(), tal::Share{0, 5}, tal::Edge::start},
                                      {said::search::column_title(), tal::Share{1, 20}, tal::Edge::start},
                                      {said::search::column_year(), tal::Share{0, 5}, tal::Edge::start},
                                      {series_only ? said::search::column_episodes() : said::search::column_runtime(), tal::Share{0, series_only ? 6 : 8}, tal::Edge::start}};

    if (!series_only) columns.push_back({said::search::column_form(), tal::Share{0, 7}, tal::Edge::start});

    columns.push_back({said::search::column_source(), tal::Share{0, 7}, tal::Edge::start});

    if (*results_->columns != columns) results_->columns = columns;

    const std::size_t width = columns.size();
    const std::pair<std::optional<int>, std::optional<int>> wanted = episode_wanted();
    std::vector<std::vector<tal::Entry>> made;

    lines_.clear();

    for (const std::size_t at : order_) {
        const Candidate& one = found_.candidates[at];
        const bool series = one.form == twa::Form::series;
        const bool open = opened_.contains(at);
        const double share = at < found_.judged.certainties.size() ? found_.judged.certainties[at] : 0.0;
        const std::string mark = series ? (open ? "▾ " : "▸ ") : "  ";
        const std::string titled = mark + one.title;
        const bool apart = !one.original.empty() && one.original != one.title;
        tal::Entry title{titled + (apart ? " " + one.original : std::string{}), {}, {}, tal::Elide::end, false};
        std::vector<tal::Entry> row(width);

        if (apart) title.marks.push_back(tal::Mark{titled.size() + 1, title.text.size(), "original", {}});

        row[0] = tal::Entry{fit_said(share), "fit", {}, tal::Elide::end, false};
        row[1] = title;
        row[2] = tal::Entry{year_of(one), {}, {}, tal::Elide::end, false};

        if (series_only) row[3].text = one.episodes ? std::to_string(*one.episodes) : std::string{"—"};
        else row[3].text = one.runtime ? said::search::minutes(std::to_string(one.runtime->count())) : std::string{"—"};

        if (!series_only) row[4].text = series ? said::search::form_series() : said::search::form_film();

        row[width - 1].text = letters_of(one);
        lines_.push_back(Line{at});
        made.push_back(std::move(row));

        const auto held = telecasts_.find(at);

        if (!open) continue;

        if (held == telecasts_.end() || !held->second || held->second->empty()) {
            std::vector<tal::Entry> note(width);

            note[1] = tal::Entry{"    " + (held != telecasts_.end() && held->second ? said::search::episodes_none() : said::search::episodes_asking()), "original", {}, tal::Elide::end, true};
            lines_.push_back(Line{at, std::nullopt, std::nullopt, true});
            made.push_back(std::move(note));

            continue;
        }

        const std::vector<Telecast>& episodes = *held->second;
        std::vector<int> seasons;

        for (const Telecast& each : episodes)
            if (std::find(seasons.begin(), seasons.end(), each.season) == seasons.end()) seasons.push_back(each.season);

        for (const int season : seasons) {
            const bool season_open = seasons_.contains({at, season});
            const auto many = std::count_if(episodes.begin(), episodes.end(), [season](const Telecast& each) { return each.season == season && each.number > 0; });
            const bool unlisted = std::any_of(episodes.begin(), episodes.end(), [season](const Telecast& each) { return each.season == season && each.number == 0; });
            std::vector<tal::Entry> season_row(width);

            season_row[1].text = "    " + std::string{season_open ? "▾ " : "▸ "} + said::search::season(std::to_string(season));
            season_row[3].text = unlisted ? said::search::episodes_unknown() : said::search::episodes(std::to_string(many));
            lines_.push_back(Line{at, season});
            made.push_back(std::move(season_row));

            if (!season_open) continue;

            for (std::size_t number = 0; number < episodes.size(); ++number) {
                const Telecast& each = episodes[number];

                if (each.season != season || each.number == 0) continue;

                const bool named = wanted.first == each.season && wanted.second == each.number;
                std::vector<tal::Entry> episode_row(width);
                tal::Entry& said = episode_row[1];

                said.text = "        " + std::to_string(each.number) + "  " + each.title;
                said.spans = true;
                said.elide = tal::Elide::end;

                if (named) {
                    said.text += "  ";
                    said.marks.push_back(tal::Mark{said.text.size(), said.text.size() + said::search::from_name().size(), "named", {}});
                    said.text += said::search::from_name();
                }

                lines_.push_back(Line{at, season, number});
                made.push_back(std::move(episode_row));
            }
        }
    }

    rows_->set(std::move(made));
}

// Opens (`on`) or closes the line `row`: a series on its seasons, its episodes asked first when
// they are not known (`telecasts_asked`), a season on its episodes; ← on an episode, or on a
// closed season, goes to the line above it. Nothing for a film.
void SearchForm::open(std::size_t row, bool on) {
    if (row >= lines_.size()) return;

    const Line line = lines_[row];

    if (line.note) return;

    if (line.episode || (!on && line.season && !seasons_.contains({line.candidate, *line.season}))) {
        if (on) return;

        for (std::size_t up = row; up-- > 0;)
            if (lines_[up].candidate == line.candidate && (line.episode ? lines_[up].season && !lines_[up].episode : !lines_[up].season)) {
                results_->current = up;

                return;
            }

        return;
    }

    if (line.season) {
        if (on) seasons_.insert({line.candidate, *line.season});
        else seasons_.erase({line.candidate, *line.season});

        laid();
        results_->current = row;

        return;
    }

    if (found_.candidates[line.candidate].form != twa::Form::series) return;

    if (!on) {
        opened_.erase(line.candidate);
        laid();
        results_->current = row;

        return;
    }

    opened_.insert(line.candidate);

    if (!telecasts_.contains(line.candidate)) {
        telecasts_[line.candidate] = std::nullopt;
        telecasts_asks_.run(telecasts_asked(line.candidate));
    }

    laid();
    results_->current = row;
}

// A click `x` columns into the title of the line `row`: on the mark of a series or of a season
// ("▸" or "▾", or the space after it), the line opens or closes as → and ← do.
void SearchForm::marked(std::size_t row, int x) {
    if (row >= lines_.size() || lines_[row].note || lines_[row].episode) return;

    const Line& line = lines_[row];
    const int mark = line.season ? 4 : 0;

    if (x < mark || x > mark + 1) return;

    if (line.season) open(row, !seasons_.contains({line.candidate, *line.season}));
    else open(row, !opened_.contains(line.candidate));
}

// The episodes of the series `candidate` asked of the sources (none when they fail); its season
// the file names opened, the cursor on its episode when the series is still the line under it.
tal::Task<void> SearchForm::telecasts_asked(std::size_t candidate) {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    const Candidate one = found_.candidates[candidate];
    const Consulted was = found_;
    std::vector<Telecast> got;

    try {
        tal::Task<std::vector<Telecast>> asking_episodes = asking->telecasts(numbers_of(one));

        got = co_await std::move(asking_episodes);
    } catch (const tal::Trouble&) {
    }

    if (!(found_ == was)) co_return;

    const std::size_t row = *results_->current;
    const bool under = row < lines_.size() && lines_[row].candidate == candidate && !lines_[row].season;
    const std::pair<std::optional<int>, std::optional<int>> wanted = episode_wanted();
    std::optional<std::size_t> named;

    for (std::size_t at = 0; at < got.size(); ++at)
        if (got[at].number > 0 && wanted.first == got[at].season && wanted.second == got[at].number) named = at;

    if (named) seasons_.insert({candidate, got[*named].season});

    telecasts_[candidate] = std::move(got);
    laid();

    if (!under) co_return;

    for (std::size_t at = 0; at < lines_.size(); ++at)
        if (lines_[at].candidate == candidate && !lines_[at].note && (named ? lines_[at].episode == named : !lines_[at].season)) results_->current = at;
}

// Found nothing (`empty`) or not: the middle of the window says so, or shows the results and the
// details; the foot holds "Search again", "Type it…" (the default) and "Leave unrecognized", or
// "Choose" (the default), "Choose and next" and "Cancel" with "Type it…" (Alt+R) at the right. The focus leaves the results before they go.
void SearchForm::answered(bool empty) {
    if (empty == empty_shown_ && !foot_->children().empty()) return;

    empty_shown_ = empty;

    if (empty && results_->states().has(tal::State::focus)) title_->focus();

    retired(*middle_);
    (void)middle_->children().insert(0, empty ? nothing_ : sides_);
    retired(*foot_);

    if (empty) {
        (void)foot_->children().add<tal::Button>(again_);
        foot_->children().add<tal::Button>(manual_).primary = true;
        (void)foot_->children().add<tal::Button>(leave_);

        return;
    }

    foot_->children().add<tal::Button>(pick_).primary = true;
    (void)foot_->children().add<tal::Button>(pick_next_);
    (void)foot_->children().add<tal::Button>(cancel_);
    foot_->children().add<tal::Label>().share(tal::Share{1, 0});
    (void)foot_->children().add<tal::Button>(manual_);
}

// Takes the children of `holder` away, kept until the window is laid out again (a button may be
// taking the click that took it away).
void SearchForm::retired(tal::Node& holder) {
    while (!holder.children().empty()) retired_.push_back(holder.children().remove(*holder.children().begin()));
}

// The details of the result under the cursor: its poster, its title and year (with the code of an
// episode), its original title faint or the episode's title, who directed it and its genres faint
// (once asked, `detailed`), three lines of what it is about, what speaks for it a line each (✓ for
// what fits, ✗ for what does not, · for the rest) and the name it gives, and for a series or a
// season how → and ← go; nothing without one. The keys go out anew (`told`).
void SearchForm::pointed() {
    const std::size_t row = *results_->current;

    if (row >= lines_.size()) {
        for (tal::Label* one : {heading_, facts_, about_, evidence_, target_, turning_}) {
            one->text = std::string{};
            one->marks = std::vector<tal::Mark>{};
        }

        picture_->clear();
        showing_.clear();
        told();

        return;
    }

    const std::size_t at = lines_[row].candidate;
    const Candidate& one = found_.candidates[at];
    const Judged& judged = found_.judged;
    const Telecast* episode = nullptr;

    if (lines_[row].episode)
        if (const auto held = telecasts_.find(at); held != telecasts_.end() && held->second) episode = &held->second->at(*lines_[row].episode);

    heading_->text = one.title + " (" + year_of(one) + ")" + (episode == nullptr ? std::string{} : " · " + episode_code(*episode));

    std::string facts;
    std::vector<tal::Mark> faint;
    const auto line = [&facts, &faint](const std::string& said, bool dim) {
        if (said.empty()) return;

        if (!facts.empty()) facts += "\n";

        if (dim) faint.push_back(tal::Mark{facts.size(), facts.size() + said.size(), "faint", {}});

        facts += said;
    };

    if (episode != nullptr) line(episode->title, false);
    else if (!one.original.empty() && one.original != one.title) line(one.original, true);

    std::string about;

    if (const auto held = details_.find(at); held != details_.end() && held->second) {
        const Details& told = *held->second;
        std::string genres;

        for (const std::string& genre : told.genres) genres += (genres.empty() ? "" : " · ") + genre;

        if (!told.directors.empty()) line(said::search::directed(joined(told.directors)), false);

        line(genres, true);
        about = told.plot;
    }

    facts_->text = facts;
    facts_->marks = faint;
    about_->text = about;

    std::string why = at < judged.weighings.size() ? evidence_said(link_ && !link_named_ ? known_.clues() : clues_now(), one, judged.weighings[at]) : std::string{};

    if (link_ && !link_named_) why = said::search::link_evidence(link_->site, link_->number.id) + " ✔" + (why.empty() ? std::string{} : " · " + why);
    std::string evidence;
    std::vector<tal::Mark> signs;

    if (!why.empty()) {
        evidence = said::search::evidence();
        signs.push_back(tal::Mark{0, evidence.size(), "faint", {}});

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

            evidence += "\n";
            signs.push_back(tal::Mark{evidence.size(), evidence.size() + sign.size(), look, {}});
            evidence += sign + " " + part;
            from = upto + apart.size();
        }
    }

    evidence_->text = evidence;
    evidence_->marks = signs;

    if (renaming_) {
        const std::string label = said::search::target();

        target_->text = label + " " + chosen(at, episode).target;
        target_->marks = std::vector<tal::Mark>{tal::Mark{0, label.size(), "faint", {}}};
    } else {
        target_->text = std::string{};
    }

    turning_->text = one.form == twa::Form::series && !lines_[row].episode ? said::search::turning() : std::string{};

    if (one.thumbnail != showing_) {
        showing_ = one.thumbnail;

        const auto held = thumbnails_.find(showing_);

        if (showing_.empty() || held == thumbnails_.end() || held->second.empty()) picture_->clear();
        else picture_->hold(held->second);

        if (!showing_.empty() && held == thumbnails_.end()) {
            thumbnails_.emplace(showing_, tal::Bytes{});
            fetches_.run(thumbnail_fetched(showing_));
        }
    }

    detailed();
    told();
}

// Tells the keys the window takes now (`KeysTold`), when they changed and the window is shown:
// found nothing, how to search again or name it by hand; on a series or a season, how → and ← go
// as well; else how to choose.
void SearchForm::told() {
    if (document() == nullptr) return;

    const std::size_t row = *results_->current;
    const bool turning = row < lines_.size() && !lines_[row].episode && found_.candidates[lines_[row].candidate].form == twa::Form::series;
    const std::string said = empty_shown_ ? said::search::keys_none() : turning ? said::search::keys_series() : said::search::keys();

    if (said == keys_) return;

    keys_ = said;

    KeysTold made{keys_};

    notified(made);
}

// The details of the result under the cursor are asked once the cursor rests on it, unless they
// are known or asked already.
void SearchForm::detailed() {
    details_pauses_.cancel();

    const std::size_t row = *results_->current;

    if (row >= lines_.size() || details_.contains(lines_[row].candidate) || detailing_) return;

    details_pauses_.run(details_paused());
}

// Asks the details of the result under the cursor once it rested there (`details_asked`).
tal::Task<void> SearchForm::details_paused() {
    co_await tal::after(pointing_rest);

    const std::size_t row = *results_->current;

    if (row >= lines_.size() || details_.contains(lines_[row].candidate) || detailing_) co_return;

    detailing_ = lines_[row].candidate;
    details_asks_.run(details_asked(lines_[row].candidate));
}

// What the sources say in detail of the candidate `candidate` (by its number at its source), kept
// for it; none when they fail; nothing kept when the results changed meanwhile. Then the details
// of the result under the cursor, which may have moved meanwhile.
tal::Task<void> SearchForm::details_asked(std::size_t candidate) {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    const Candidate one = found_.candidates[candidate];
    const Consulted was = found_;
    std::optional<Details> got;

    try {
        tal::Task<std::optional<Details>> asking_details = asking->details(one.form, numbers_of(one));

        got = co_await std::move(asking_details);
    } catch (const tal::Trouble&) {
    }

    detailing_.reset();

    if (!(found_ == was)) {
        detailed();

        co_return;
    }

    details_[candidate] = std::move(got);
    pointed();
}

// The thumbnail at `address` fetched and kept; shown when its result is still under the cursor.
// One that fails stays blank.
tal::Task<void> SearchForm::thumbnail_fetched(std::string address) {
    tal::Bytes picture;

    try {
        picture = co_await picture_from(tal::Port<Web>{}, address);
    } catch (const tal::Trouble&) {
        co_return;
    }

    thumbnails_[address] = picture;

    if (address == showing_) picture_->hold(std::move(picture));
}

// Chooses the result under the cursor (`Identified`), an episode with its series, the next item
// wanted when `next`; nothing without one. The window closes.
void SearchForm::choose(bool next) {
    const std::size_t row = *results_->current;

    if (row >= lines_.size()) return;

    const Line line = lines_[row];
    const Telecast* episode = nullptr;

    if (line.episode)
        if (const auto held = telecasts_.find(line.candidate); held != telecasts_.end() && held->second) episode = &held->second->at(*line.episode);

    Identified made{chosen(line.candidate, episode), next};
    const std::shared_ptr<tal::Node> kept = shared_from_this();

    notified(made);
    close();
}

// The releases of an album as the table shows them: the fit, the album with its artist, the year,
// the tracks, the country and the medium, the source.
class AlbumSearchForm::Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const std::vector<std::string>& one = rows_.at(row);

        return column < one.size() ? tal::Entry{one[column], column == 0 ? "fit" : std::string{}, {}, tal::Elide::end, false} : tal::Entry{};
    }

    // Holds `made` in place of the rows there were.
    void set(std::vector<std::vector<std::string>> made) {
        rows_ = std::move(made);
        told(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<std::string>> rows_;
};

// The window that searches the sources of music for the album `name` (in the class "search"), what
// its tracks say of it in `clues`, asked through `inquiry` (`Inquiry::releases`): the artist and
// the album at the top, the releases in order of what speaks for them (`albums_judged`, by the
// tracks), beside them the tracks of the one under the cursor. Asked at once, once the typing
// rests for 400 ms and on Enter in a field, as `SearchForm` is; "Choose" (Enter in the results)
// tells `AlbumIdentified`, Ctrl+Enter the same with the next item wanted, Alt+R asks for the name
// by hand (`ManualAsked`); found nothing, the window says so, with the ways on.
AlbumSearchForm::AlbumSearchForm(std::string name, AlbumClues clues, std::shared_ptr<Inquiry> inquiry)
    : Form(said::search::title(name)), name_(std::move(name)), clues_(std::move(clues)), inquiry_(std::move(inquiry)), rows_(std::make_shared<Rows>()) {
    add_class("search");

    tal::Row& asking = body().children().add<tal::Row>(1);

    (void)asking.children().add<tal::Label>(said::search::artist_field()).add_class("hint");
    artist_ = &asking.children().add<tal::Field>();
    artist_->share(tal::Share{1, 16});
    artist_->text = clues_.artist;
    (void)asking.children().add<tal::Label>(said::search::album_field()).add_class("hint");
    album_ = &asking.children().add<tal::Field>();
    album_->share(tal::Share{1, 20});
    album_->text = clues_.album;
    sources_ = &body().children().add<tal::Label>();
    sources_->elide = tal::Elide::end;

    tal::Row& sides = body().children().add<tal::Row>(2);

    sides.share(tal::Share{1, 0});
    results_ = &sides.children().add<tal::Table>(rows_, std::vector<tal::Heading>{{said::search::column_fit(), tal::Share{0, 5}, tal::Edge::start},
                                                                                  {said::search::column_album(), tal::Share{1, 20}, tal::Edge::start},
                                                                                  {said::search::column_year(), tal::Share{0, 5}, tal::Edge::start},
                                                                                  {said::search::column_tracks(), tal::Share{0, 7}, tal::Edge::start},
                                                                                  {said::search::column_release(), tal::Share{0, 10}, tal::Edge::start},
                                                                                  {said::search::column_source(), tal::Share{0, 11}, tal::Edge::start}});
    results_->share(tal::Share{3, 30});
    about_ = &sides.children().add<tal::Label>();
    about_->wrap = true;
    about_->share(tal::Share{2, 24});
    empty_ = &body().children().add<tal::Label>();
    empty_->wrap = true;
    ways_ = &body().children().add<tal::Row>(2);
    (void)body().children().add<tal::Label>(said::search::album_hint()).add_class("hint");

    pick_ = std::make_shared<tal::Action>(said::search::pick());
    pick_next_ = std::make_shared<tal::Action>(said::search::pick_next(), std::nullopt, *tal::Key::from_string("Ctrl+Enter"));
    manual_ = std::make_shared<tal::Action>(said::search::manual(), std::nullopt, *tal::Key::from_string("Alt+R"));
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    again_ = std::make_shared<tal::Action>(said::search::again());
    leave_ = std::make_shared<tal::Action>(said::search::leave());
    back_ = std::make_shared<tal::Action>(said::search::back());
    answer(pick_);
    answer(pick_next_);
    answer(cancel_);
    answer(manual_);

    heard_.add(pick_->on<tal::Run>([this](tal::Run&) { choose(false); }));
    heard_.add(pick_next_->on<tal::Run>([this](tal::Run&) { choose(true); }));
    heard_.add(manual_->on<tal::Run>([this](tal::Run&) {
        ManualAsked asked;

        notified(asked);
    }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(leave_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(again_->on<tal::Run>([this](tal::Run&) { search(); }));
    heard_.add(back_->on<tal::Run>([this](tal::Run&) {
        answered(false);
        focused();
    }));
    heard_.add(on<tal::Arranged>([this](tal::Arranged&) { retired_.clear(); }));

    for (tal::Field* one : {artist_, album_}) {
        heard_.add(one->on<tal::Changed>([this, one](tal::Changed& what) {
            if (what.of(one->text) && !filling_) typed();
        }));
        heard_.add(one->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
            if (what.key != tal::Key{tal::Code::enter}) return;

            what.take();
            search();
        }));
    }

    heard_.add(results_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != *tal::Key::from_string("Ctrl+Enter")) return;

        what.take();
        choose(true);
    }));
    heard_.add(results_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        choose(false);
    }));
    heard_.add(results_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(results_->current)) pointed();
    }));

    shown();
    search();
}

// The focus goes to the results when there are any, else to the album, once the window is shown.
void AlbumSearchForm::focused() { standing_ = order_.empty() ? standing(*this, *album_) : standing(*this, *results_); }

// Most of the room: nine tenths across, all but four rows down.
tal::Size AlbumSearchForm::measure(tal::Limits room) const {
    const int wide = std::max(72, room.most.wide * 9 / 10);
    const int high = std::max(16, room.most.high - 4);

    return tal::Size{std::clamp(wide, room.least.wide, std::max(room.most.wide, room.least.wide)), std::clamp(high, room.least.high, std::max(room.most.high, room.least.high))};
}

// What is typed, as the clues of the album: the artist and the album typed, the rest of its tracks;
// with an address typed in place of the album, the album its tracks say.
AlbumClues AlbumSearchForm::clues_now() const {
    AlbumClues made = clues_;

    if (!address_like(*album_->text)) made.album = *album_->text;

    made.artist = *artist_->text;

    return made;
}

// The typing changed: the sources are asked once it rests (`paused`).
void AlbumSearchForm::typed() {
    typed_ = true;
    pauses_.cancel();
    pauses_.run(paused());
}

// Asks the sources once the typing rested for a while.
tal::Task<void> AlbumSearchForm::paused() {
    co_await tal::after(typing_rest);

    search();
}

// Asks the sources at once (`sought`), unless a search is under way: that one is asked once more
// after it ends. Nothing without an album.
void AlbumSearchForm::search() {
    pauses_.cancel();

    if (album_->text->empty()) return;

    if (searching_) {
        wanted_ = true;

        return;
    }

    searching_ = true;
    wanted_ = false;
    shown();
    searches_.run(sought());
}

// The album typed set to `typed` and searched at once (`search`).
void AlbumSearchForm::search_for(std::string typed) {
    filling_ = true;
    album_->text = std::move(typed);
    filling_ = false;
    search();
}

// Asks the sources the releases of what is typed, again while more was typed meanwhile, weighed by
// the tracks: of the artist and the album, or of the address typed in place of the album (a release
// or a group of releases of MusicBrainz, or a page of another site MusicBrainz links to one, said
// over the results); then keeps the answers in the library and shows them, the focus going to them
// after the first search when nothing was typed before it.
tal::Task<void> AlbumSearchForm::sought() {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    std::vector<AlbumRelease> made;
    AlbumClues clues;

    do {
        wanted_ = false;
        clues = clues_now();

        const std::string typed = *album_->text;
        const std::optional<Link> link = link_of(typed);
        AlbumAsked asked{clues.artist, clues.album};

        linked_.clear();

        if (link && link->number.kind == "musicbrainz") {
            asked = AlbumAsked{};
            asked.releases.push_back(link->number.id);
            linked_ = said::search::from_link_release(link->site);
        } else if (link && link->number.kind == "musicbrainz-group") {
            asked = AlbumAsked{};
            asked.groups.push_back(link->number.id);
            linked_ = said::search::from_link_group(link->site);
        } else if (address_like(typed)) {
            asked = AlbumAsked{};
            asked.addresses.push_back(std::string{tal::text::trimmed(typed)});
            linked_ = said::search::from_link_page(site_of(typed));
        }

        try {
            tal::Task<std::vector<AlbumRelease>> asking_now = asking->releases(std::move(asked));

            made = co_await std::move(asking_now);
        } catch (const tal::Trouble&) {
            made.clear();
        }
    } while (wanted_);

    try {
        tal::Task<void> keeping = asking->kept();

        co_await std::move(keeping);
    } catch (const tal::Trouble&) {
    }

    found_ = std::move(made);
    judged_ = albums_judged(clues, found_);
    searching_ = false;
    ++searches_made_;
    shown();

    if (order_.empty()) co_return;

    results_->current = 0;

    if (!typed_ && searches_made_ == 1) results_->focus();
}

// Shows the window as it stands: whether the sources are asked, the releases in order of what
// speaks for them, and, found nothing, why and what to do then.
void AlbumSearchForm::shown() {
    std::vector<std::vector<std::string>> made;

    order_.clear();

    for (std::size_t at = 0; at < found_.size(); ++at) order_.push_back(at);

    const auto share = [this](std::size_t at) { return at < judged_.certainties.size() ? judged_.certainties[at] : 0.0; };

    std::stable_sort(order_.begin(), order_.end(), [&share](std::size_t one, std::size_t other) { return share(one) > share(other); });

    for (const std::size_t at : order_) {
        const AlbumRelease& one = found_[at];
        const std::string year = one.year ? std::to_string(*one.year) : std::string{"—"};
        const std::string release = one.country + (one.country.empty() || one.medium.empty() ? "" : " · ") + one.medium;

        made.push_back({fit_said(share(at)), one.title + " · " + one.artist, year, std::to_string(one.tracks.size()), release, source_named(one.source)});
    }

    rows_->set(std::move(made));
    sources_->text = searching_ ? said::search::searching() : linked_;
    answered(order_.empty() && !searching_ && searches_made_ > 0);
    pick_->enable(!order_.empty());
    pick_next_->enable(!order_.empty());
    pointed();
}

// Found nothing (`empty`): the window says so, with the ways on; else neither shows.
void AlbumSearchForm::answered(bool empty) {
    while (!ways_->children().empty()) retired_.push_back(ways_->children().remove(*ways_->children().begin()));

    empty_->drop_class("warning");
    empty_->text = empty ? said::search::none() + "\n" + said::search::none_hint() : std::string{};

    if (!empty) return;

    (void)ways_->children().add<tal::Button>(again_);
    (void)ways_->children().add<tal::Button>(manual_);
    (void)ways_->children().add<tal::Button>(leave_);
}

// The tracks of the release under the cursor, one under another; nothing without one.
void AlbumSearchForm::pointed() {
    const std::size_t row = *results_->current;

    if (row >= order_.size()) {
        about_->text = std::string{};

        return;
    }

    const AlbumRelease& one = found_[order_[row]];
    std::string made = one.title + " · " + one.artist;

    for (const Released& track : one.tracks) made += "\n" + std::to_string(track.number) + ". " + track.title + (track.length ? "  " + clocked(*track.length) : std::string{});

    about_->text = made;
}

// Chooses the release under the cursor (`AlbumIdentified`), the next item wanted when `next`;
// nothing without one. Whoever takes it closes the window, or says why it cannot (`refused`).
void AlbumSearchForm::choose(bool next) {
    const std::size_t row = *results_->current;

    if (row >= order_.size()) return;

    AlbumIdentified made{found_[order_[row]], next};
    const std::shared_ptr<tal::Node> kept = shared_from_this();

    notified(made);
}

// Says why the release chosen cannot be taken (`why`), with the ways on: typing the name by hand,
// or back to the results; the window stays open.
void AlbumSearchForm::refused(std::string why) {
    answered(false);
    empty_->text = std::move(why);
    empty_->add_class("warning");
    tal::Button& manual = ways_->children().add<tal::Button>(manual_);

    (void)ways_->children().add<tal::Button>(back_);
    standing_ = standing(*this, manual);
}

}
