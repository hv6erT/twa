#include "episodesform.hpp"

#include <algorithm>

#include "tal/key.hpp"
#include "tal/model.hpp"
#include "tal/text.hpp"

#include "forms.hpp"
#include "said.hpp"
#include "shelving.hpp"

namespace twa {

namespace {

// The number `value` in at least two digits.
std::string two_digits(int value) { return (value >= 0 && value < 10 ? "0" : "") + std::to_string(value); }

// The telecasts of `telecasts` with a number (a season whose episodes are unknown has none), in
// order of their seasons and numbers.
std::vector<Telecast> numbered(std::vector<Telecast> telecasts) {
    std::erase_if(telecasts, [](const Telecast& one) { return one.number <= 0; });
    std::stable_sort(telecasts.begin(), telecasts.end(), [](const Telecast& one, const Telecast& other) {
        return one.season != other.season ? one.season < other.season : one.number < other.number;
    });

    return telecasts;
}

// The places in `telecasts` of the episodes of `season` (whose numbers are known), in order.
std::vector<std::size_t> places_in(const std::vector<Telecast>& telecasts, int season) {
    std::vector<std::size_t> made;

    for (std::size_t at = 0; at < telecasts.size(); ++at)
        if (telecasts[at].season == season && telecasts[at].number > 0) made.push_back(at);

    std::sort(made.begin(), made.end(), [&telecasts](std::size_t one, std::size_t other) { return telecasts[one].number < telecasts[other].number; });

    return made;
}

}

// The seasons of `telecasts` whose episodes are known, in order; the specials (0) last.
std::vector<int> seasons_of(const std::vector<Telecast>& telecasts) {
    std::vector<int> made;

    for (const Telecast& one : telecasts)
        if (one.number > 0 && std::find(made.begin(), made.end(), one.season) == made.end()) made.push_back(one.season);

    std::sort(made.begin(), made.end(), [](int one, int other) { return (one == 0) != (other == 0) ? other == 0 : one < other; });

    return made;
}

// The season the files `files` are paired in at first: the one a file's name says, when the series
// has it; else the first season with as many episodes not in the library (`present`) as there are
// files; else the one with the most of them (the first of those); 1 for a series without seasons.
int first_season(const std::vector<EpisodeFile>& files, const std::vector<Telecast>& telecasts, const Aired& present) {
    const std::vector<int> seasons = seasons_of(telecasts);

    if (seasons.empty()) return 1;

    for (const EpisodeFile& one : files)
        if (one.season && std::find(seasons.begin(), seasons.end(), *one.season) != seasons.end()) return *one.season;

    std::size_t most = 0;
    int best = seasons.front();

    for (const int season : seasons) {
        std::size_t free = 0;

        for (const std::size_t at : places_in(telecasts, season))
            if (!present.contains({season, telecasts[at].number})) ++free;

        if (free >= files.size() && season != 0) return season;

        if (free > most) {
            most = free;
            best = season;
        }
    }

    return best;
}

// The episode of `telecasts` (its place) each of `files` is paired with in `season`: a file whose
// name says its number takes that episode (when the season has it); the others, in their order,
// the next episodes of the season, from the first, that no file took and the library (`present`)
// does not hold; none where the season has no more.
std::vector<std::optional<std::size_t>> paired(const std::vector<EpisodeFile>& files, const std::vector<Telecast>& telecasts, int season, const Aired& present) {
    std::vector<std::optional<std::size_t>> made(files.size());
    const std::vector<std::size_t> places = places_in(telecasts, season);
    std::vector<bool> taken(telecasts.size(), false);

    for (std::size_t file = 0; file < files.size(); ++file) {
        if (!files[file].episode || (files[file].season && *files[file].season != season)) continue;

        for (const std::size_t at : places)
            if (telecasts[at].number == *files[file].episode) {
                made[file] = at;
                taken[at] = true;
            }
    }

    std::size_t next = 0;

    for (std::size_t file = 0; file < files.size(); ++file) {
        if (made[file]) continue;

        while (next < places.size() && (taken[places[next]] || present.contains({season, telecasts[places[next]].number}))) ++next;

        if (next == places.size()) break;

        made[file] = places[next];
        taken[places[next]] = true;
    }

    return made;
}

// "S01E05" for the episode `number` of `season`.
std::string episode_code(int season, int number) { return "S" + two_digits(season) + "E" + two_digits(number); }

// The episodes `episodes` (season, number) in order, runs of one season shown by their ends:
// "S01E04–S01E09, S02E01".
std::string runs_said(std::vector<std::pair<int, int>> episodes) {
    std::sort(episodes.begin(), episodes.end());
    episodes.erase(std::unique(episodes.begin(), episodes.end()), episodes.end());

    std::string made;

    for (std::size_t at = 0; at < episodes.size();) {
        std::size_t end = at;

        while (end + 1 < episodes.size() && episodes[end + 1].first == episodes[at].first && episodes[end + 1].second == episodes[end].second + 1) ++end;

        made += (made.empty() ? "" : ", ") + episode_code(episodes[at].first, episodes[at].second);

        if (end > at) made += "–" + episode_code(episodes[end].first, episodes[end].second);

        at = end + 1;
    }

    return made;
}

// The rows of the window: each file with its box, name, length, and the episode it is paired with
// (its code, in the part "warn" when another file has it too, its title and length).
class EpisodesForm::Rows : public tal::Model {
public:
    explicit Rows(const EpisodesForm& owner) : owner_(owner) {}

    // A file a row.
    [[nodiscard]] std::size_t rows() const override { return owner_.files_.size(); }

    // The columns of the row of the file `row`.
    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const EpisodeFile& file = owner_.files_[row];
        const std::optional<std::size_t> pair = owner_.pairs_[row];
        const Telecast* episode = pair ? &owner_.telecasts_[*pair] : nullptr;
        const auto plain = [](std::string text, std::string part = {}) { return tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}; };

        switch (column) {
            case 0: return plain(owner_.on_[row] ? "■" : "□", owner_.on_[row] ? "on" : "hint");
            case 1: return plain(file.name);
            case 2: return plain(file.length ? clock_of(*file.length) : std::string{}, "hint");
            case 3: return plain("→", "hint");
            case 4: return plain(episode != nullptr ? episode_code(episode->season, episode->number) : "—", owner_.doubled(row) ? "warn" : "code");
            case 5: return plain(episode != nullptr ? episode->title : std::string{});
            default: return plain(episode != nullptr && episode->runtime ? said::episodes::minutes(std::to_string(episode->runtime->count())) : std::string{}, "hint");
        }
    }

    // The rows changed.
    void retold() { told(tal::Changes{tal::Changes::Kind::reset}); }

private:
    const EpisodesForm& owner_;
};

// The window that gives the files `files` of a batch, whose names do not say their episodes, the
// episodes of the series `series` (named by `source`) as `telecasts` has them, in the class
// "episodes": what it is for, the season shown ("‹ 1 ›") with how many episodes it has and those
// the library holds already (`present`), then a row a file (`Rows`), paired at first in the season
// `first_season` chooses as `paired` says; under them what is paired and whether an episode stands
// twice, and the episodes of the season no file has. ← and → give the file under the cursor the
// episode before or after, Ctrl with them moves it and every file under it so, Space takes it out
// or back, Alt with them turns the season, pairing anew. "Assign N" (Enter, in the list too) tells
// `EpisodesAssigned` with the files taken and their episodes and closes, unless an episode stands
// twice; "Cancel" closes. The keys go out as `KeysTold`.
EpisodesForm::EpisodesForm(const std::string& series, const std::string& source, std::vector<EpisodeFile> files, std::vector<Telecast> telecasts, Aired present)
    : Form(said::episodes::title(series, source)), files_(std::move(files)), telecasts_(numbered(std::move(telecasts))), present_(std::move(present)), rows_(std::make_shared<Rows>(*this)) {
    add_class("episodes");

    season_ = first_season(files_, telecasts_, present_);
    pairs_ = paired(files_, telecasts_, season_, present_);

    for (const std::optional<std::size_t>& one : pairs_) on_.push_back(one.has_value());

    tal::Label& intro = body().children().add<tal::Label>(said::episodes::intro());

    intro.wrap = true;
    season_line_ = &body().children().add<tal::Label>();
    season_line_->add_class("hint");
    list_ = &body().children().add<tal::Table>(rows_, std::vector<tal::Heading>{
                                                          tal::Heading{{}, tal::Share{0, 1}, tal::Edge::start},
                                                          tal::Heading{said::episodes::file(), tal::Share{3, 16}, tal::Edge::start},
                                                          tal::Heading{said::episodes::length(), tal::Share{0, 8, 2}, tal::Edge::end},
                                                          tal::Heading{{}, tal::Share{0, 1, 3}, tal::Edge::start},
                                                          tal::Heading{said::episodes::episode(), tal::Share{0, 6}, tal::Edge::start},
                                                          tal::Heading{{}, tal::Share{2, 10, 1}, tal::Edge::start},
                                                          tal::Heading{said::episodes::length(), tal::Share{0, 8, 2}, tal::Edge::end},
                                                      });
    list_->share(tal::Share{1, 3});
    summary_ = &body().children().add<tal::Label>();
    summary_->elide = tal::Elide::end;
    rest_ = &body().children().add<tal::Label>();
    rest_->add_class("hint");
    rest_->elide = tal::Elide::end;
    go_ = std::make_shared<tal::Action>(said::episodes::go(std::string{}), std::nullopt, tal::Key{tal::Code::enter});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());
    answer(go_);
    answer(cancel_);

    heard_.add(go_->on<tal::Run>([this](tal::Run&) { assign(); }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(list_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const tal::Mods mods = what.key.mods();
        const tal::Code code = what.key.code();
        const int by = code == tal::Code::left ? -1 : code == tal::Code::right ? 1 : 0;

        if (by != 0 && mods == tal::Mods{}) step(by);
        else if (by != 0 && mods == tal::Mods{.ctrl = true}) shift(by);
        else if (by != 0 && mods == tal::Mods{.alt = true}) turn(by);
        else if (what.key.letter() == U' ' && mods == tal::Mods{}) toggle();
        else return;

        what.take();
    }));
    heard_.add(list_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        assign();
    }));
    heard_.add(on<tal::Arranged>([this](tal::Arranged&) { keyed(); }));

    told();
}

// Whether another file taken has the episode of the file `file`, taken too.
bool EpisodesForm::doubled(std::size_t file) const {
    if (file >= files_.size() || !on_[file] || !pairs_[file]) return false;

    for (std::size_t other = 0; other < files_.size(); ++other)
        if (other != file && on_[other] && pairs_[other] == pairs_[file]) return true;

    return false;
}

// The places of the episodes of `season`, in order.
std::vector<std::size_t> EpisodesForm::aired_in(int season) const { return places_in(telecasts_, season); }

// The file under the cursor takes the episode `by` places after its own in the season (before, for
// a negative one), not past its ends; one without an episode takes the first (or the last), and is
// taken.
void EpisodesForm::step(int by) {
    const std::size_t file = *list_->current;
    const std::vector<std::size_t> aired = aired_in(season_);

    if (file >= files_.size() || aired.empty()) return;

    if (!pairs_[file]) {
        pairs_[file] = by > 0 ? aired.front() : aired.back();
    } else {
        const auto at = static_cast<long long>(std::find(aired.begin(), aired.end(), *pairs_[file]) - aired.begin());
        const long long to = std::clamp(at + by, 0LL, static_cast<long long>(aired.size()) - 1);

        pairs_[file] = aired[static_cast<std::size_t>(to)];
    }

    on_[file] = true;
    told();
}

// The file under the cursor and every file taken under it take the episode `by` places after
// their own; nothing when one of them has none, or would leave the season.
void EpisodesForm::shift(int by) {
    const std::size_t first = *list_->current;
    const std::vector<std::size_t> aired = aired_in(season_);
    std::vector<std::pair<std::size_t, std::size_t>> moved;

    for (std::size_t file = first; file < files_.size(); ++file) {
        if (file != first && !on_[file]) continue;

        if (!pairs_[file]) return;

        const auto at = static_cast<long long>(std::find(aired.begin(), aired.end(), *pairs_[file]) - aired.begin());

        if (at + by < 0 || at + by >= static_cast<long long>(aired.size())) return;

        moved.emplace_back(file, aired[static_cast<std::size_t>(at + by)]);
    }

    for (const auto& [file, place] : moved) pairs_[file] = place;

    if (first < files_.size()) on_[first] = true;

    told();
}

// The file under the cursor out of the series, or back in.
void EpisodesForm::toggle() {
    const std::size_t file = *list_->current;

    if (file >= files_.size()) return;

    on_[file] = !on_[file];
    told();
}

// The season `by` seasons after the one shown (before, for a negative one), the files paired in it
// anew; nothing past the first or the last.
void EpisodesForm::turn(int by) {
    const std::vector<int> seasons = seasons_of(telecasts_);
    const auto at = static_cast<long long>(std::find(seasons.begin(), seasons.end(), season_) - seasons.begin());

    if (seasons.empty() || at + by < 0 || at + by >= static_cast<long long>(seasons.size())) return;

    season_ = seasons[static_cast<std::size_t>(at + by)];
    pairs_ = paired(files_, telecasts_, season_, present_);

    for (std::size_t file = 0; file < files_.size(); ++file) on_[file] = pairs_[file].has_value();

    told();
}

// Tells the files taken with their episodes (`EpisodesAssigned`) and closes; nothing while an
// episode stands twice or no file is taken.
void EpisodesForm::assign() {
    std::vector<std::pair<std::size_t, Telecast>> made;

    for (std::size_t file = 0; file < files_.size(); ++file) {
        if (doubled(file)) return;

        if (on_[file] && pairs_[file]) made.emplace_back(files_[file].item, telecasts_[*pairs_[file]]);
    }

    if (made.empty()) return;

    EpisodesAssigned told_on{std::move(made)};

    notified(told_on);
    close();
}

// The focus goes to the list once the window is shown.
void EpisodesForm::focused() { standing_ = twa::standing(*this, *list_); }

// Most of the room across, as high as the files want and the rest of the window.
tal::Size EpisodesForm::measure(tal::Limits room) const {
    const int wide = std::max(72, room.most.wide * 8 / 10);
    const int high = std::max(14, static_cast<int>(files_.size()) + 13);

    return tal::Size{std::clamp(wide, room.least.wide, std::max(room.most.wide, room.least.wide)), std::clamp(high, room.least.high, std::max(room.most.high, room.least.high))};
}

// The window as the pairs stand: the rows, the line of the season, what is paired (or which
// episode stands twice), the episodes of the season no file has, and "Assign N" (off while an
// episode stands twice or no file is taken).
void EpisodesForm::told() {
    rows_->retold();

    const std::vector<std::size_t> aired = aired_in(season_);
    std::vector<std::pair<int, int>> there;
    std::vector<std::pair<int, int>> given;
    std::vector<std::pair<int, int>> twice;
    std::vector<std::pair<int, int>> free;

    for (const std::size_t at : aired)
        if (present_.contains({season_, telecasts_[at].number})) there.emplace_back(season_, telecasts_[at].number);

    for (std::size_t file = 0; file < files_.size(); ++file) {
        if (!on_[file] || !pairs_[file]) continue;

        const Telecast& one = telecasts_[*pairs_[file]];

        given.emplace_back(one.season, one.number);

        if (doubled(file)) twice.emplace_back(one.season, one.number);
    }

    for (const std::size_t at : aired) {
        const std::pair<int, int> one{season_, telecasts_[at].number};

        if (std::find(given.begin(), given.end(), one) == given.end() && !present_.contains(one)) free.push_back(one);
    }

    season_line_->text = said::episodes::season(std::to_string(season_)) + " · " + said::episodes::counted(aired.size(), std::to_string(aired.size())) + " · " +
                         (there.empty() ? said::episodes::none_present() : said::episodes::present(runs_said(there)));
    summary_->text = given.empty() ? said::episodes::nothing()
                                   : said::episodes::summary(given.size(), std::to_string(given.size()), runs_said(given)) + " · " +
                                         (twice.empty() ? said::episodes::once() : said::episodes::twice(runs_said(twice)));
    if (twice.empty()) summary_->drop_class("warn");
    else summary_->add_class("warn");
    rest_->text = free.empty() ? std::string{} : said::episodes::rest(runs_said(free));
    go_->text(said::episodes::go(std::to_string(given.size())));
    go_->enable(!given.empty() && twice.empty());
}

// Tells the keys of the window (`KeysTold`), once it is in a document.
void EpisodesForm::keyed() {
    if (document() == nullptr || !keys_.empty()) return;

    keys_ = said::episodes::keys();

    KeysTold made{keys_};

    notified(made);
}

}
