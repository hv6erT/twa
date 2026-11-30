#include "searching.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <utility>

#include "tal/clock.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/trouble.hpp"

#include "forms.hpp"
#include "itemforms.hpp"
#include "nfo.hpp"
#include "options.hpp"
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

// The lines `said` holds between " · ", one under another.
std::string lined(const std::string& said) {
    std::string made = said;

    for (std::size_t at = made.find(" · "); at != std::string::npos; at = made.find(" · ", at + 1)) made.replace(at, 3, "\n");

    return made;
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

// The lines of the results as the table shows them, a row of texts each, their columns the fit,
// the title, the year, the runtime, the kind and the source.
class SearchForm::Rows : public tal::Model {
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

// The window that searches the sources for the item `name` (in the class "search"), recognized as
// `known`, its name once chosen laid out for `server` (and shown, when the choice is `renaming`
// it), asked through `inquiry`. At the top the
// title and the year from its name, and the kind sought (film, series or both, Ctrl+F turns it);
// under them what the file says and how the sources answered. The results come in order of what
// speaks for them (`Judged::certainties`); a series opens (→) on its seasons and a season on its
// episodes (`Inquiry::telecasts`, asked as the series first opens), the season and the episode the
// file names opened and marked; beside them the details of the one under the cursor
// (asked in the background once the cursor rests), what speaks for it and the name it gives. The
// sources are asked once the typing rests for 400 ms, or at once on Enter in a field; a search
// under way is not asked again before it ends, but once more after it with what is typed then.
// What the sources said already of `known` is shown at once, unasked; else they are asked at once.
// "Choose" (Enter in the results) tells `Identified` (of an episode, the item named by it; of a
// series or a season, by the episode its name says), "Choose and next" (Ctrl+Enter) the same
// with the next item wanted; Alt+R asks for the name by hand (`ManualAsked`). Found nothing, the
// window says so, with "Search again", "Type it…" and "Leave unrecognized".
SearchForm::SearchForm(std::string name, Recognized known, Server server, std::shared_ptr<Inquiry> inquiry, bool renaming)
    : Form(said::search::title(name)),
      name_(std::move(name)),
      known_(std::move(known)),
      server_(server),
      renaming_(renaming),
      inquiry_(std::move(inquiry)),
      seeking_(known_.form() == twa::Form::series ? Seeking::series : Seeking::films),
      rows_(std::make_shared<Rows>()) {
    add_class("search");

    const Clues clues = known_.clues();
    tal::Row& asking = body().children().add<tal::Row>(1);

    (void)asking.children().add<tal::Label>(said::search::title_field()).add_class("hint");
    title_ = &asking.children().add<tal::Field>();
    title_->share(tal::Share{1, 20});
    title_->text = clues.title;
    (void)asking.children().add<tal::Label>(said::search::year_field()).add_class("hint");
    year_ = &asking.children().add<tal::Field>();
    year_->share(tal::Share{0, 6});
    year_->text = clues.year ? std::to_string(*clues.year) : std::string{};

    for (const Seeking one : {Seeking::films, Seeking::series, Seeking::all}) {
        kinds_.push_back(std::make_shared<tal::Action>(std::string{}));
        (void)asking.children().add<tal::Button>(kinds_.back());
        heard_.add(kinds_.back()->on<tal::Run>([this, one](tal::Run&) { seek(one); }));
    }

    clues_ = &body().children().add<tal::Label>(clues.length ? said::search::from_file(clock_of(*clues.length)) : std::string{});
    clues_->add_class("hint");
    sources_ = &body().children().add<tal::Label>();
    sources_->elide = tal::Elide::end;

    tal::Row& sides = body().children().add<tal::Row>(2);

    sides.share(tal::Share{1, 0});
    results_ = &sides.children().add<tal::Table>(rows_, std::vector<tal::Heading>{{said::search::column_fit(), tal::Share{0, 5}, tal::Edge::start},
                                                                                  {said::search::column_title(), tal::Share{1, 20}, tal::Edge::start},
                                                                                  {said::search::column_year(), tal::Share{0, 5}, tal::Edge::start},
                                                                                  {said::search::column_runtime(), tal::Share{0, 8}, tal::Edge::start},
                                                                                  {said::search::column_form(), tal::Share{0, 7}, tal::Edge::start},
                                                                                  {said::search::column_source(), tal::Share{0, 9}, tal::Edge::start}});
    results_->share(tal::Share{3, 30});

    tal::Column& side = sides.children().add<tal::Column>();

    side.share(tal::Share{2, 24});
    picture_ = &side.children().add<PosterPicture>();
    heading_ = &side.children().add<tal::Label>();
    heading_->wrap = true;
    about_ = &side.children().add<tal::Label>();
    about_->wrap = true;
    evidence_ = &side.children().add<tal::Label>();
    evidence_->wrap = true;
    target_ = &side.children().add<tal::Label>();
    target_->wrap = true;
    empty_ = &body().children().add<tal::Label>();
    empty_->wrap = true;
    ways_ = &body().children().add<tal::Row>(2);
    (void)body().children().add<tal::Label>(said::search::hint()).add_class("hint");

    pick_ = std::make_shared<tal::Action>(said::search::pick());
    pick_next_ = std::make_shared<tal::Action>(said::search::pick_next(), std::nullopt, *tal::Key::from_string("Ctrl+Enter"));
    manual_ = std::make_shared<tal::Action>(said::search::manual(), std::nullopt, *tal::Key::from_string("Alt+R"));
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    again_ = std::make_shared<tal::Action>(said::search::again());
    leave_ = std::make_shared<tal::Action>(said::search::leave());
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
    heard_.add(on<tal::Arranged>([this](tal::Arranged&) { retired_.clear(); }));

    for (tal::Field* one : {title_, year_}) {
        heard_.add(one->on<tal::Changed>([this, one](tal::Changed& what) {
            if (what.of(one->text)) typed();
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

// What is typed, as the clues of a search: the title and the year typed, the rest of the file.
Clues SearchForm::clues_now() const {
    Clues made = known_.clues();

    made.title = *title_->text;
    made.year = year_typed(*year_->text);

    return made;
}

// The item as it stands once the candidate `candidate` is chosen: named by the title and the year
// typed where the candidate bears them out, else by the candidate's (`settled`), and by the
// episode `episode` when one is chosen, its name laid out for the server.
Recognized SearchForm::chosen(std::size_t candidate, const Telecast* episode) const {
    Recognized base = known_;

    base.name.title = *title_->text;
    base.name.year = year_typed(*year_->text);
    base.described_year.reset();

    if (episode != nullptr) {
        base.name.season = episode->season;
        base.name.episode = episode->number;
        base.name.episode_title = episode->title;
    }

    return settled(std::move(base), chosen_of(found_, candidate), server_);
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
// after it ends. Nothing without a title.
void SearchForm::search() {
    pauses_.cancel();

    if (title_->text->empty()) return;

    if (searching_) {
        wanted_ = true;

        return;
    }

    searching_ = true;
    wanted_ = false;
    shown();
    searches_.run(sought());
}

// Asks the sources what is typed (`asked`), again while more was typed meanwhile; then keeps the
// answers in the library and shows the results, the focus going to them after the first search
// when nothing was typed before it.
tal::Task<void> SearchForm::sought() {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    Consulted made;

    do {
        wanted_ = false;

        try {
            tal::Task<Consulted> asking_now = asked(clues_now(), seeking_);

            made = co_await std::move(asking_now);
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
}

// What the sources say of `clues` for the kind `how`: films or series as asked, or both, the
// candidates of both together (a film and a series are never the same) and weighed together.
tal::Task<Consulted> SearchForm::asked(Clues clues, Seeking how) const {
    const std::shared_ptr<Inquiry> asking = inquiry_;

    if (how != Seeking::all) {
        tal::Task<Consulted> alone = asking->consulted(clues, how == Seeking::series ? twa::Form::series : twa::Form::film, {}, false);

        co_return co_await std::move(alone);
    }

    tal::Task<Consulted> films = asking->consulted(clues, twa::Form::film, {}, false);
    Consulted made = co_await std::move(films);
    tal::Task<Consulted> asking_series = asking->consulted(clues, twa::Form::series, {}, false);
    const Consulted series = co_await std::move(asking_series);

    made.candidates.insert(made.candidates.end(), series.candidates.begin(), series.candidates.end());

    for (const std::string& one : series.answered)
        if (std::find(made.answered.begin(), made.answered.end(), one) == made.answered.end()) made.answered.push_back(one);

    for (const std::string& one : series.silent)
        if (std::find(made.silent.begin(), made.silent.end(), one) == made.silent.end()) made.silent.push_back(one);

    made.judged = judged(clues, made.candidates, this_year(tal::Port<tal::Clock>{}));
    made.identified = false;

    co_return made;
}

// Shows the window as it stands: the kinds with the one sought marked, how the sources answered
// (or that they are asked), the results in order, and, found nothing, why and what to do then.
void SearchForm::shown() {
    const std::vector<std::string> kinds{said::search::films(), said::search::series(), said::search::all()};

    for (std::size_t at = 0; at < kinds_.size(); ++at) kinds_[at]->text((static_cast<std::size_t>(seeking_) == at ? "● " : "○ ") + kinds[at]);

    std::string said_now;

    for (const std::string& one : found_.answered) said_now += (said_now.empty() ? "" : "   ") + said::search::answered(source_named(one));

    for (const std::string& one : found_.silent) said_now += (said_now.empty() ? "" : "   ") + said::search::silent(source_named(one));

    sources_->text = searching_ ? said::search::searching() : said_now;
    order_ = ordered(found_);
    laid();
    answered(order_.empty() && !searching_ && searches_made_ > 0);
    pick_->enable(!order_.empty());
    pick_next_->enable(!order_.empty());
    pointed();
}

// The lines of the results: each in order, the seasons of a series opened under it and the
// episodes of a season opened under that, the episode the file names marked; the rows of the
// table told anew.
void SearchForm::laid() {
    std::vector<std::vector<std::string>> made;

    lines_.clear();

    for (const std::size_t at : order_) {
        const Candidate& one = found_.candidates[at];
        const bool series = one.form == twa::Form::series;
        const bool open = opened_.contains(at);
        const double share = at < found_.judged.certainties.size() ? found_.judged.certainties[at] : 0.0;
        const std::string original = one.original.empty() || one.original == one.title ? std::string{} : " · " + one.original;
        const std::string runtime = one.runtime ? said::search::minutes(std::to_string(one.runtime->count())) : std::string{"—"};
        const std::string form = series ? said::search::form_series() : said::search::form_film();
        const std::string mark = series ? (open ? "▾ " : "▸ ") : "  ";

        lines_.push_back(Line{at});
        made.push_back({fit_said(share), mark + one.title + original, year_of(one), runtime, form, source_named(one.source)});

        const auto held = telecasts_.find(at);

        if (!open || held == telecasts_.end() || !held->second) continue;

        const std::vector<Telecast>& episodes = *held->second;
        std::vector<int> seasons;

        for (const Telecast& each : episodes)
            if (std::find(seasons.begin(), seasons.end(), each.season) == seasons.end()) seasons.push_back(each.season);

        for (const int season : seasons) {
            const bool season_open = seasons_.contains({at, season});
            const auto many = std::count_if(episodes.begin(), episodes.end(), [season](const Telecast& each) { return each.season == season; });

            lines_.push_back(Line{at, season});
            made.push_back({std::string{}, "    " + std::string{season_open ? "▾ " : "▸ "} + said::search::season(std::to_string(season)), std::string{},
                            said::search::episodes(std::to_string(many)), std::string{}, std::string{}});

            if (!season_open) continue;

            for (std::size_t number = 0; number < episodes.size(); ++number) {
                const Telecast& each = episodes[number];

                if (each.season != season) continue;

                const bool named = known_.name.season == each.season && known_.name.episode == each.number;

                lines_.push_back(Line{at, season, number});
                made.push_back({std::string{}, "        " + std::to_string(each.number) + "  " + each.title + (named ? "  " + said::search::from_name() : std::string{}),
                                std::string{}, std::string{}, std::string{}, std::string{}});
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

// The episodes of the series `candidate` asked of the sources (none when they fail); its season
// the file names opened, the cursor on its episode when the series is still the line under it.
tal::Task<void> SearchForm::telecasts_asked(std::size_t candidate) {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    const Candidate one = found_.candidates[candidate];
    const Consulted was = found_;
    std::vector<Telecast> got;

    try {
        tal::Task<std::vector<Telecast>> asking_episodes = asking->telecasts({Identity{one.source, one.id}});

        got = co_await std::move(asking_episodes);
    } catch (const tal::Trouble&) {
    }

    if (!(found_ == was)) co_return;

    const std::size_t row = *results_->current;
    const bool under = row < lines_.size() && lines_[row].candidate == candidate && !lines_[row].season;
    std::optional<std::size_t> named;

    for (std::size_t at = 0; at < got.size(); ++at)
        if (known_.name.season == got[at].season && known_.name.episode == got[at].number) named = at;

    if (named) seasons_.insert({candidate, got[*named].season});

    telecasts_[candidate] = std::move(got);
    laid();

    if (!under) co_return;

    for (std::size_t at = 0; at < lines_.size(); ++at)
        if (lines_[at].candidate == candidate && (named ? lines_[at].episode == named : !lines_[at].season)) results_->current = at;
}

// Found nothing (`empty`): the window says so, with the ways on; else neither shows.
void SearchForm::answered(bool empty) {
    while (!ways_->children().empty()) retired_.push_back(ways_->children().remove(*ways_->children().begin()));

    empty_->text = empty ? said::search::none() + "\n" + said::search::none_hint() : std::string{};

    if (!empty) return;

    (void)ways_->children().add<tal::Button>(again_);
    (void)ways_->children().add<tal::Button>(manual_);
    (void)ways_->children().add<tal::Button>(leave_);
}

// The details of the result under the cursor: its title and year, what the sources say of it in
// detail (once asked, `detailed`), what speaks for it and the name it gives; nothing without one.
void SearchForm::pointed() {
    const std::size_t row = *results_->current;

    if (row >= lines_.size()) {
        heading_->text = std::string{};
        about_->text = std::string{};
        evidence_->text = std::string{};
        target_->text = std::string{};
        picture_->clear();
        showing_.clear();

        return;
    }

    const std::size_t at = lines_[row].candidate;
    const Candidate& one = found_.candidates[at];
    const Judged& judged = found_.judged;
    const std::string original = one.original.empty() || one.original == one.title ? std::string{} : "\n" + one.original;
    const Telecast* episode = nullptr;

    if (lines_[row].episode)
        if (const auto held = telecasts_.find(at); held != telecasts_.end() && held->second) episode = &held->second->at(*lines_[row].episode);

    heading_->text = one.title + " (" + year_of(one) + ")" + original + (episode == nullptr ? std::string{} : "\n" + said::search::episode(episode_code(*episode), episode->title));

    std::string about;

    if (const auto held = details_.find(at); held != details_.end() && held->second) {
        const Details& told = *held->second;

        if (!told.directors.empty()) about += said::search::directed(joined(told.directors)) + "\n";

        if (!told.genres.empty()) about += joined(told.genres) + "\n";

        about += told.plot;
    }

    about_->text = about;

    const std::string why = at < judged.weighings.size() ? evidence_said(clues_now(), one, judged.weighings[at]) : std::string{};

    evidence_->text = why.empty() ? std::string{} : said::search::evidence() + "\n" + lined(why);
    target_->text = renaming_ ? said::search::target(chosen(at, episode).target) : std::string{};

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
        tal::Task<std::optional<Details>> asking_details = asking->details(one.form, {Identity{one.source, one.id}});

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
    heard_.add(on<tal::Arranged>([this](tal::Arranged&) { retired_.clear(); }));

    for (tal::Field* one : {artist_, album_}) {
        heard_.add(one->on<tal::Changed>([this, one](tal::Changed& what) {
            if (what.of(one->text)) typed();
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

// What is typed, as the clues of the album: the artist and the album typed, the rest of its tracks.
AlbumClues AlbumSearchForm::clues_now() const {
    AlbumClues made = clues_;

    made.artist = *artist_->text;
    made.album = *album_->text;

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

// Asks the sources the releases of what is typed, again while more was typed meanwhile, weighed by
// the tracks; then keeps the answers in the library and shows them, the focus going to them after
// the first search when nothing was typed before it.
tal::Task<void> AlbumSearchForm::sought() {
    const std::shared_ptr<Inquiry> asking = inquiry_;
    std::vector<AlbumRelease> made;
    AlbumClues clues;

    do {
        wanted_ = false;
        clues = clues_now();

        try {
            tal::Task<std::vector<AlbumRelease>> asking_now = asking->releases(AlbumAsked{clues.artist, clues.album}, false);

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
    sources_->text = searching_ ? said::search::searching() : std::string{};
    answered(order_.empty() && !searching_ && searches_made_ > 0);
    pick_->enable(!order_.empty());
    pick_next_->enable(!order_.empty());
    pointed();
}

// Found nothing (`empty`): the window says so, with the ways on; else neither shows.
void AlbumSearchForm::answered(bool empty) {
    while (!ways_->children().empty()) retired_.push_back(ways_->children().remove(*ways_->children().begin()));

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

    for (const Released& track : one.tracks) made += "\n" + std::to_string(track.number) + ". " + track.title + (track.length ? "  " + clock_of(*track.length) : std::string{});

    about_->text = made;
}

// Chooses the release under the cursor (`AlbumIdentified`), the next item wanted when `next`;
// nothing without one. The window closes.
void AlbumSearchForm::choose(bool next) {
    const std::size_t row = *results_->current;

    if (row >= order_.size()) return;

    AlbumIdentified made{found_[order_[row]], next};
    const std::shared_ptr<tal::Node> kept = shared_from_this();

    notified(made);
    close();
}

}
