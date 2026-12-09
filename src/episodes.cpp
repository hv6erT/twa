#include "episodes.hpp"

#include <algorithm>

#include "tal/clock.hpp"
#include "tal/trouble.hpp"

#include "evidence.hpp"
#include "intake.hpp"
#include "item.hpp"
#include "options.hpp"

// The episodes of a series given to the files of a batch whose names do not say them: what pairs
// them at first (`first_season`, `paired`), how they are said (`episode_code`, `runs_said`), and the
// pairing of the files of an intake with the episodes of the series chosen for them, without a view
// (`EpisodesPairing`).
namespace twa {

namespace {

// The number `value` in at least two digits.
std::string two_digits(int value) { return (value >= 0 && value < 10 ? "0" : "") + std::to_string(value); }

// The telecasts of `telecasts` with a number (a season whose episodes are unknown has none), in
// order of their seasons and numbers.
std::vector<Telecast> with_numbers(std::vector<Telecast> telecasts) {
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

// The pairing of the files of `intake` like the item `item` (an episode whose name does not say its
// number, `Intake::unnumbered`, the batch kept as it is now) with the episodes of the series
// `series` chosen for it. Its episodes are asked of the sources (`Inquiry::telecasts`) and those the
// library holds of it read (`asked`, `asking` till then); the files are paired then in the season
// `first_season` chooses, as `paired` says; without a list, by hand, a file whose name says its
// number keeping it. Every change gives each file its episode at once (`applied`).
EpisodesPairing::EpisodesPairing(std::shared_ptr<Intake> intake, std::size_t item, Recognized series) : intake_(intake), series_(std::move(series)), server_(intake->library().server) {
    const Candidate* best = series_.consulted ? series_.consulted->best() : nullptr;

    source_ = best != nullptr ? source_named(best->source) : std::string{};

    for (const std::size_t at : intake->unnumbered(item)) {
        const Intake::Item& one = intake->items()[at];

        files_.push_back(EpisodeFile{at, one.name, one.release ? one.release->length : one.known.duration, one.found.name.season, one.found.name.episode});
    }

    pairs_.assign(files_.size(), Pair{});
    given_.assign(files_.size(), std::nullopt);
    asks_.run(asked());
}

// The place among the files of the item `item`, or none.
std::optional<std::size_t> EpisodesPairing::place_of(std::size_t item) const {
    for (std::size_t at = 0; at < files_.size(); ++at)
        if (files_[at].item == item) return at;

    return std::nullopt;
}

// The episode of the list the file `file` is paired with, or none (by hand, or without a number).
const Telecast* EpisodesPairing::listed_of(std::size_t file) const {
    if (file >= pairs_.size() || !pairs_[file].number) return nullptr;

    for (const Telecast& one : telecasts_)
        if (one.season == season_ && one.number == *pairs_[file].number) return &one;

    return nullptr;
}

// The episode the file `file` is given: of the list (its title and length), or by hand (its season
// and number alone); none for a file left out, without a number, or whose episode another has too.
std::optional<Telecast> EpisodesPairing::episode(std::size_t file) const {
    if (file >= pairs_.size() || !pairs_[file].on || !pairs_[file].number || doubled(file)) return std::nullopt;

    if (const Telecast* one = listed_of(file)) return *one;

    if (listed()) return std::nullopt;

    return Telecast{season_, *pairs_[file].number, {}, std::nullopt};
}

// Whether another file taken has the number of the file `file`, taken too.
bool EpisodesPairing::doubled(std::size_t file) const {
    if (file >= pairs_.size() || !pairs_[file].on || !pairs_[file].number) return false;

    for (std::size_t other = 0; other < pairs_.size(); ++other)
        if (other != file && pairs_[other].on && pairs_[other].number == pairs_[file].number) return true;

    return false;
}

// The episodes (season, number) the files taken have, each once.
std::vector<std::pair<int, int>> EpisodesPairing::given() const {
    std::vector<std::pair<int, int>> made;

    for (const Pair& one : pairs_)
        if (one.on && one.number) made.emplace_back(season_, *one.number);

    return made;
}

// The episodes two files taken have.
std::vector<std::pair<int, int>> EpisodesPairing::twice() const {
    std::vector<std::pair<int, int>> made;

    for (std::size_t file = 0; file < pairs_.size(); ++file)
        if (doubled(file)) made.emplace_back(season_, *pairs_[file].number);

    return made;
}

// The episodes of the season of the list that no file has and the library does not hold.
std::vector<std::pair<int, int>> EpisodesPairing::unfiled() const {
    const std::vector<std::pair<int, int>> taken = given();
    std::vector<std::pair<int, int>> made;

    for (const int number : aired_in(season_))
        if (std::find(taken.begin(), taken.end(), std::pair{season_, number}) == taken.end() && !present_.contains({season_, number})) made.emplace_back(season_, number);

    return made;
}

// The numbers of the episodes of the list in `season`, in order.
std::vector<int> EpisodesPairing::aired_in(int season) const {
    std::vector<int> made;

    for (const std::size_t at : places_in(telecasts_, season)) made.push_back(telecasts_[at].number);

    return made;
}

// The file `file` takes the episode `by` after its own (before, for a negative one): of the list,
// not past its ends; by hand, not under 1. One without a number takes the first (or the last of
// the list), and is taken.
void EpisodesPairing::step(std::size_t file, int by) {
    if (file >= pairs_.size() || asking_) return;

    Pair& one = pairs_[file];
    const std::vector<int> aired = aired_in(season_);

    if (listed()) {
        if (aired.empty()) return;

        const auto at = one.number ? std::find(aired.begin(), aired.end(), *one.number) - aired.begin() : static_cast<std::ptrdiff_t>(-1);

        if (at < 0) one.number = by > 0 ? aired.front() : aired.back();
        else one.number = aired[static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(at + by, 0, static_cast<std::ptrdiff_t>(aired.size()) - 1))];
    } else {
        one.number = std::max(one.number.value_or(by > 0 ? 0 : 2) + by, 1);
    }

    one.on = true;
    applied();
}

// The file `file` takes the number `value` (none under 1), and is taken.
void EpisodesPairing::number(std::size_t file, int value) {
    if (file >= pairs_.size() || asking_) return;

    pairs_[file].number = value > 0 ? std::optional<int>{value} : std::nullopt;
    pairs_[file].on = true;
    applied();
}

// The files from `from` on, those taken, numbered one after another from the number of `from` (1
// without one): of the list, its next episodes in order, none past its end.
void EpisodesPairing::numbered(std::size_t from) {
    if (from >= pairs_.size() || asking_) return;

    const std::vector<int> aired = aired_in(season_);
    int next = pairs_[from].number.value_or(listed() && !aired.empty() ? aired.front() : 1);
    auto at = std::find(aired.begin(), aired.end(), next);

    pairs_[from].on = true;

    for (std::size_t file = from; file < pairs_.size(); ++file) {
        if (!pairs_[file].on) continue;

        if (!listed()) {
            pairs_[file].number = next++;

            continue;
        }

        pairs_[file].number = at != aired.end() ? std::optional<int>{*at} : std::nullopt;

        if (at != aired.end()) ++at;
    }

    applied();
}

// The file `file` left out, or taken back.
void EpisodesPairing::toggle(std::size_t file) {
    if (file >= pairs_.size() || asking_) return;

    pairs_[file].on = !pairs_[file].on;
    applied();
}

// The season `by` after the one shown (before, for a negative one), the files paired in it anew:
// of the list, among its seasons; by hand, from 1 on, the numbers kept.
void EpisodesPairing::turn(int by) {
    if (asking_) return;

    if (!listed()) {
        season_ = std::max(season_ + by, 1);
        applied();

        return;
    }

    const std::vector<int> seasons = seasons_of(telecasts_);
    const auto at = std::find(seasons.begin(), seasons.end(), season_) - seasons.begin();

    if (at + by < 0 || at + by >= static_cast<std::ptrdiff_t>(seasons.size())) return;

    season_ = seasons[static_cast<std::size_t>(at + by)];
    paired_anew();
    applied();
}

// The files paired in the season shown, as `paired` says, each taken; one without an episode waits
// for its number.
void EpisodesPairing::paired_anew() {
    const std::vector<std::optional<std::size_t>> made = paired(files_, telecasts_, season_, present_);

    for (std::size_t file = 0; file < files_.size(); ++file) pairs_[file] = Pair{made[file] ? std::optional<int>{telecasts_[*made[file]].number} : std::nullopt, true};
}

// The episodes of the series asked of the sources and those the library holds of it read; then
// the files paired (`paired_anew`), or, without a list, each whose name says its number given it.
tal::Task<void> EpisodesPairing::asked() {
    const std::shared_ptr<Intake> owner = intake_.lock();
    const Recognition* recognition = owner != nullptr ? owner->recognition().get() : nullptr;
    const std::shared_ptr<Inquiry> inquiry = recognition != nullptr ? recognition->inquiry() : nullptr;
    const Candidate* best = series_.consulted ? series_.consulted->best() : nullptr;
    std::vector<Telecast> got;

    if (inquiry != nullptr && best != nullptr) {
        try {
            tal::Task<std::vector<Telecast>> asking = inquiry->telecasts(std::vector<Identity>{Identity{best->source, best->id}});

            got = co_await std::move(asking);
        } catch (const tal::Trouble&) {
        }
    }

    Named first = series_.name;

    first.season = 1;
    first.episode = 1;
    first.episodic = false;

    const std::string place = placed(first, server_, {});

    if (owner != nullptr && !place.empty()) {
        try {
            tal::Task<std::vector<DiskEpisode>> reading = episodes_of(owner->files(), owner->root() / place.substr(0, place.find('/')), this_year(tal::Port<tal::Clock>{}));
            const std::vector<DiskEpisode> held = co_await std::move(reading);

            for (const DiskEpisode& one : held) present_.insert({one.season, one.number});
        } catch (const tal::Trouble&) {
        }
    }

    telecasts_ = with_numbers(std::move(got));
    asking_ = false;

    if (listed()) {
        season_ = first_season(files_, telecasts_, present_);
        paired_anew();
    } else {
        season_ = 1;

        for (const EpisodeFile& file : files_)
            if (file.season) season_ = *file.season;

        for (std::size_t file = 0; file < files_.size(); ++file) pairs_[file] = Pair{files_[file].episode, true};
    }

    applied();
}

// Each file given its episode (`episode_named`, `Intake::identify`) when it changed, one that has
// none any more taken back to what was found of it (`Intake::restore`); then the change told.
void EpisodesPairing::applied() {
    const std::shared_ptr<Intake> owner = intake_.lock();

    for (std::size_t file = 0; file < files_.size() && owner != nullptr; ++file) {
        const std::optional<Telecast> wanted = episode(file);

        if (wanted == given_[file]) continue;

        const std::size_t at = files_[file].item;
        const bool had = given_[file].has_value();

        given_[file] = wanted;

        if (at >= owner->items().size()) continue;

        if (wanted) owner->identify(at, episode_named(series_, owner->items()[at].found, *wanted, server_));
        else if (had) owner->restore(at);
    }

    PairingChanged told;

    bell_.ring(told);
}

}
