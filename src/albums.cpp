#include "albums.hpp"

#include <cmath>
#include <algorithm>
#include <string_view>

namespace twa {

namespace {

// Every weight lies within [1/most_weight, most_weight], as the weights of films do.
constexpr double most_weight = 50.0;

// The tracks: the same number as the release has speaks for it; each one the disk has fewer (a
// rip of part of it) halves that, each one more (what the release does not hold) quarters it.
constexpr double same_count = 8.0;
constexpr double each_fewer = 0.5;
constexpr double each_more = 0.25;

// The lengths of the tracks, each against its pair in the release: within a few seconds (the
// gap a rip and the release's own measure leave) it speaks for the release, further it speaks
// against; together they tell apart releases of one group, whose tracks differ in their lengths.
constexpr std::chrono::seconds near_length{4};
constexpr double each_near = 4.0;
constexpr double each_far = 0.2;

// The titles: of the album as alike as the same title, alike, or far; of the tracks the share
// that are alike, around half of them neither for nor against.
constexpr double same_title = 10.0;
constexpr double alike_title = 3.0;
constexpr double far_title = 0.2;
constexpr double same_likeness = 0.95;
constexpr double alike_likeness = 0.7;
constexpr double neutral_likeness = 0.5;
constexpr double track_likeness = 0.8;
constexpr double track_spread = 4.0;

// The artist: the same, alike, or another.
constexpr double same_artist = 5.0;
constexpr double alike_artist = 1.5;
constexpr double other_artist = 0.3;
constexpr double artist_likeness = 0.9;
constexpr double near_artist_likeness = 0.6;

// The year: that of this release, or of the first release of its group (a reissue named by the
// year the album first came out); any other, one off as much as ten, speaks against.
constexpr double same_year = 6.0;
constexpr double first_year = 3.0;
constexpr double other_year = 0.15;

// The weight of "none of them": certain at 0.95 and more, close from 0.2, as for films.
constexpr double unknown_weight = 20.0;
constexpr double certain_share = 0.95;
constexpr double likely_share = 0.2;

// `value` within [1/most_weight, most_weight].
double kept(double value) { return std::clamp(value, 1.0 / most_weight, most_weight); }

// The weight of `alike`, the likeness of two titles of albums.
double title_weight(double alike) {
    if (alike >= same_likeness) return same_title;

    if (alike >= alike_likeness) return alike_title;

    return alike >= neutral_likeness ? 1.0 : far_title;
}

// The weight of the artist `clue` against the artist of the release `given`; nothing to weigh
// without either.
double artist_weight(const std::string& clue, const std::string& given) {
    if (clue.empty() || given.empty()) return 1.0;

    const double alike = likeness(normalized(clue), normalized(given));

    if (alike >= artist_likeness) return same_artist;

    return alike >= near_artist_likeness ? alike_artist : other_artist;
}

// How `one` ranks among releases weighed the same: a CD first, then a digital release, then the
// rest; then by its country, for the same choice every time.
int medium_rank(const AlbumRelease& one) {
    if (one.medium == "CD") return 0;

    return one.medium == "Digital Media" ? 1 : 2;
}

}

// The weight of the release: every factor together.
double AlbumWeighing::score() const { return by_count * by_lengths * by_titles * by_artist * by_year; }

// Which track of `one` each of `tracks` is: by the disc and the number when every track has a
// number, else by their order; none for a track the release does not have.
std::vector<std::optional<std::size_t>> paired(const std::vector<Track>& tracks, const AlbumRelease& one) {
    std::vector<std::optional<std::size_t>> made(tracks.size());
    const bool numbered = !tracks.empty() && std::all_of(tracks.begin(), tracks.end(), [](const Track& track) { return track.number.has_value(); });

    for (std::size_t at = 0; at < tracks.size(); ++at) {
        if (!numbered) {
            if (at < one.tracks.size()) made[at] = at;

            continue;
        }

        const int disc = tracks[at].disc.value_or(1);
        const int number = *tracks[at].number;

        for (std::size_t other = 0; other < one.tracks.size(); ++other)
            if (one.tracks[other].disc == disc && one.tracks[other].number == number) made[at] = other;
    }

    return made;
}

// How much `clues` (the album on the disk: its artist, title, year and tracks) speak for `one`:
// the number of its tracks, their lengths each against its pair, the titles of the album and of
// the tracks, the artist and the year (this release's, or the first of its group's, and no other).
AlbumWeighing album_weighed(const AlbumClues& clues, const AlbumRelease& one) {
    AlbumWeighing made;
    const std::size_t mine = clues.tracks.size();
    const std::size_t theirs = one.tracks.size();

    if (mine == theirs) {
        made.count_fit = CountFit::same;
        made.by_count = same_count;
    } else if (mine < theirs) {
        made.count_fit = CountFit::fewer;
        made.by_count = kept(std::pow(each_fewer, static_cast<double>(theirs - mine)));
    } else {
        made.count_fit = CountFit::more;
        made.by_count = kept(std::pow(each_more, static_cast<double>(mine - theirs)));
    }

    const std::vector<std::optional<std::size_t>> pairs = paired(clues.tracks, one);
    std::size_t titled = 0;
    std::size_t alike = 0;
    double lengths = 1.0;

    for (std::size_t at = 0; at < mine; ++at) {
        if (!pairs[at]) continue;

        const Track& track = clues.tracks[at];
        const Released& released = one.tracks[*pairs[at]];

        if (track.length && released.length) {
            ++made.timed;

            if (std::chrono::abs(*track.length - *released.length) <= near_length) {
                ++made.near;
                lengths *= each_near;
            } else {
                lengths *= each_far;
            }
        }

        if (!track.title.empty() && !released.title.empty()) {
            ++titled;

            if (likeness(normalized(track.title), normalized(released.title)) >= track_likeness) ++alike;
        }
    }

    made.by_lengths = kept(lengths);
    made.by_titles = clues.album.empty() ? 1.0 : title_weight(likeness(normalized(clues.album), normalized(one.title)));

    if (titled > 0) made.by_titles = kept(made.by_titles * std::exp(track_spread * (static_cast<double>(alike) / static_cast<double>(titled) - 0.5)));

    made.by_artist = artist_weight(clues.artist, one.artist);

    if (!clues.year || (!one.year && !one.first_year)) {
        made.year_fit = ReleaseYearFit::none;
    } else if (one.year && *clues.year == *one.year) {
        made.year_fit = ReleaseYearFit::same;
        made.by_year = same_year;
    } else if (one.first_year && *clues.year == *one.first_year) {
        made.year_fit = ReleaseYearFit::first;
        made.by_year = first_year;
    } else {
        made.year_fit = ReleaseYearFit::other;
        made.by_year = other_year;
    }

    return made;
}

// Which of `releases` `clues` speak for: each weighed, its share of all the weights with "none of
// them" among them its certainty; certain at 0.95, close from 0.2, else none. Of releases weighed
// the same the medium and then the country choose (`medium_rank`). Without releases, none.
AlbumJudged albums_judged(const AlbumClues& clues, const std::vector<AlbumRelease>& releases) {
    AlbumJudged made;
    double total = unknown_weight;

    for (const AlbumRelease& one : releases) {
        made.weighings.push_back(album_weighed(clues, one));
        total += made.weighings.back().score();
    }

    for (const AlbumWeighing& one : made.weighings) made.certainties.push_back(one.score() / total);

    if (releases.empty()) return made;

    for (std::size_t at = 1; at < releases.size(); ++at) {
        const double mine = made.weighings[at].score();
        const double best = made.weighings[made.best].score();
        const bool tied = std::abs(mine - best) <= 1e-9 * best;
        const AlbumRelease& one = releases[at];
        const AlbumRelease& held = releases[made.best];

        if (mine > best && !tied) made.best = at;
        else if (tied && (medium_rank(one) < medium_rank(held) || (medium_rank(one) == medium_rank(held) && one.country < held.country))) made.best = at;
    }

    made.certainty = made.certainties[made.best];
    made.verdict = made.certainty >= certain_share ? Verdict::certain : made.certainty >= likely_share ? Verdict::close : Verdict::none;

    return made;
}

// `tracks` as the tags of `one` would have them: each paired one (`paired`) with its title,
// artist, number and disc, every one with the album, its artist, year, counts and the numbers of
// MusicBrainz; one without a pair keeps its own title and number.
std::vector<Track> retagged(const std::vector<Track>& tracks, const AlbumRelease& one) {
    std::vector<Track> made = tracks;
    const std::vector<std::optional<std::size_t>> pairs = paired(tracks, one);

    for (std::size_t at = 0; at < made.size(); ++at) {
        Track& track = made[at];

        track.album = one.title;
        track.album_artist = one.artist;
        track.year = one.first_year ? one.first_year : one.year;
        track.discs = one.discs > 1 ? std::optional<int>{one.discs} : std::nullopt;
        track.release_id = one.id;

        if (!pairs[at]) continue;

        const Released& released = one.tracks[*pairs[at]];
        const auto counted = std::count_if(one.tracks.begin(), one.tracks.end(), [&released](const Released& other) { return other.disc == released.disc; });

        track.title = released.title;
        track.artist = released.artist.empty() ? one.artist : released.artist;
        track.number = released.number;
        track.numbers = static_cast<int>(counted);
        track.disc = one.discs > 1 ? std::optional<int>{released.disc} : std::nullopt;
        track.recording_id = released.recording_id;
    }

    return made;
}

}
