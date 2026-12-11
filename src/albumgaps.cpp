#include "albumgaps.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

#include "tal/text.hpp"

// How the tracks of an album on the disk fit the releases of its group (`album_fitted`): each
// release aligned with them (`tracks_aligned`, Needleman–Wunsch over the likeness of their titles
// and lengths), the release that explains them with the fewest tracks over (parsimony), and what of
// it is missing or cut short; and the gaps the tags tell alone (`gaps_tagged`). All of it pure.
namespace twa {

namespace {

// The weights of the title and the length in the likeness of two tracks, and the seconds over which
// a difference of lengths costs a factor of e.
constexpr double title_weight = 0.55;
constexpr double length_weight = 0.45;
constexpr double length_scale_ms = 3000.0;

// What a track of the release missing on the disk costs, and a track of the disk the release does
// not have; the likeness below which a pair is no pair.
constexpr double missing_gap = -0.2;
constexpr double extra_gap = -0.6;
constexpr double paired_from = 0.5;

// What tracks of the release beyond those of the disk cost (as a share of its tracks).
constexpr double surplus_cost = 0.3;

// The share of a track's length on the disk below which it is cut short.
constexpr double cut_below = 0.9;

// The share of the disk's tracks the best release must explain, and their least mean likeness, for
// the album to be recognized.
constexpr double explained_from = 0.6;
constexpr double recognized_from = 0.75;

// The words that mark a version of a track rather than another track: in brackets, or after " - ".
constexpr std::array<std::string_view, 12> version_words{"remaster", "remastered", "mix", "remix", "version", "edit", "mono", "stereo", "bonus", "demo", "feat", "ft"};

// Whether `text` (lowered) holds a word of `version_words`.
bool versioned(std::string_view text) {
    std::string word;

    for (std::size_t at = 0; at <= text.size(); ++at) {
        const char one = at < text.size() ? text[at] : ' ';

        if ((one >= 'a' && one <= 'z') || (one >= '0' && one <= '9')) {
            word += one;

            continue;
        }

        if (std::find(version_words.begin(), version_words.end(), word) != version_words.end()) return true;

        word.clear();
    }

    return false;
}

// The code points of `text`.
std::vector<char32_t> points_of(std::string_view text) {
    std::vector<char32_t> made;

    for (std::size_t at = 0; at < text.size();) {
        const std::optional<char32_t> one = tal::text::decoded(text, at);

        if (!one) break;

        made.push_back(*one);
    }

    return made;
}

// The tracks of the disk in their order: by disc, number and place.
std::vector<std::size_t> disk_ordered(const std::vector<Track>& local) {
    std::vector<std::size_t> made(local.size());

    for (std::size_t at = 0; at < made.size(); ++at) made[at] = at;

    std::stable_sort(made.begin(), made.end(), [&local](std::size_t one, std::size_t other) {
        return std::tuple{local[one].disc.value_or(1), local[one].number.value_or(0), local[one].where.text()} < std::tuple{local[other].disc.value_or(1), local[other].number.value_or(0), local[other].where.text()};
    });

    return made;
}

// The pairs of the tracks `mine` (places among `local`) with the tracks `theirs` (places among the
// release's) by the alignment of the greatest weight, into `made` (indexed by the release's track).
void pairs_aligned(const std::vector<Track>& local, const std::vector<std::size_t>& mine, const AlbumRelease& release, const std::vector<std::size_t>& theirs,
                   std::vector<std::optional<std::size_t>>& made, std::vector<double>& alike) {
    const std::size_t rows = mine.size();
    const std::size_t columns = theirs.size();
    std::vector<std::vector<double>> best(rows + 1, std::vector<double>(columns + 1, 0.0));
    std::vector<std::vector<char>> step(rows + 1, std::vector<char>(columns + 1, 0));

    for (std::size_t at = 1; at <= rows; ++at) {
        best[at][0] = best[at - 1][0] + extra_gap;
        step[at][0] = 'e';
    }

    for (std::size_t other = 1; other <= columns; ++other) {
        best[0][other] = best[0][other - 1] + missing_gap;
        step[0][other] = 'm';
    }

    for (std::size_t at = 1; at <= rows; ++at)
        for (std::size_t other = 1; other <= columns; ++other) {
            const double paired = best[at - 1][other - 1] + track_likeness(local[mine[at - 1]], release.tracks[theirs[other - 1]]);
            const double left = best[at - 1][other] + extra_gap;
            const double skipped = best[at][other - 1] + missing_gap;

            best[at][other] = paired;
            step[at][other] = 'p';

            if (left > best[at][other]) {
                best[at][other] = left;
                step[at][other] = 'e';
            }

            if (skipped > best[at][other]) {
                best[at][other] = skipped;
                step[at][other] = 'm';
            }
        }

    for (std::size_t at = rows, other = columns; at > 0 || other > 0;) {
        const char how = step[at][other];

        if (how == 'p') {
            const double likeness = track_likeness(local[mine[at - 1]], release.tracks[theirs[other - 1]]);

            if (likeness >= paired_from) {
                made[theirs[other - 1]] = mine[at - 1];
                alike[theirs[other - 1]] = likeness;
            }

            --at;
            --other;
        } else if (how == 'e') {
            --at;
        } else {
            --other;
        }
    }
}

}

// The title of a track without what marks a version of it: lowered, without accents, without a
// part in brackets or after " - " that speaks of a remaster, a mix, an edit and the like, and
// without "feat." and what follows; letters and digits alone, single spaces between words.
std::string track_title_normalized(std::string_view title) {
    const std::string lowered = tal::text::lowered(tal::text::unmarked(title));
    std::string kept;
    std::string bracketed;
    int depth = 0;

    for (const char one : lowered) {
        if (one == '(' || one == '[') {
            if (depth++ == 0) bracketed.clear();

            continue;
        }

        if ((one == ')' || one == ']') && depth > 0) {
            if (--depth == 0 && !versioned(bracketed)) kept += " " + bracketed + " ";

            continue;
        }

        (depth > 0 ? bracketed : kept) += one;
    }

    if (const std::size_t dash = kept.find(" - "); dash != std::string::npos && versioned(kept.substr(dash + 3))) kept.erase(dash);

    for (const std::string_view mark : {std::string_view{" feat. "}, std::string_view{" feat "}, std::string_view{" ft. "}})
        if (const std::size_t at = kept.find(mark); at != std::string::npos) kept.erase(at);

    std::string made;

    for (const char one : kept) {
        const bool word = (one >= 'a' && one <= 'z') || (one >= '0' && one <= '9') || static_cast<unsigned char>(one) >= 0x80;

        if (word) made += one;
        else if (!made.empty() && made.back() != ' ') made += ' ';
    }

    while (!made.empty() && made.back() == ' ') made.pop_back();

    return made;
}

// How alike two titles are once normalized (`track_title_normalized`): 1 less their Levenshtein
// distance over the longer, in code points; 0 when either is empty.
double title_likeness(std::string_view one, std::string_view other) {
    const std::vector<char32_t> mine = points_of(track_title_normalized(one));
    const std::vector<char32_t> theirs = points_of(track_title_normalized(other));

    if (mine.empty() || theirs.empty()) return 0.0;

    std::vector<std::size_t> row(theirs.size() + 1);

    for (std::size_t at = 0; at < row.size(); ++at) row[at] = at;

    for (std::size_t at = 1; at <= mine.size(); ++at) {
        std::size_t diagonal = row[0];

        row[0] = at;

        for (std::size_t column = 1; column <= theirs.size(); ++column) {
            const std::size_t above = row[column];

            row[column] = std::min({row[column] + 1, row[column - 1] + 1, diagonal + (mine[at - 1] == theirs[column - 1] ? 0 : 1)});
            diagonal = above;
        }
    }

    return 1.0 - static_cast<double>(row.back()) / static_cast<double>(std::max(mine.size(), theirs.size()));
}

// How alike a track of the disk and a track of a release are: 0.55 of their titles' likeness and
// 0.45 of e to the minus their difference of lengths over three seconds; the titles alone when a
// length is not known.
double track_likeness(const Track& mine, const Released& theirs) {
    const double titled = title_likeness(mine.title, theirs.title);

    if (!mine.length || !theirs.length) return titled;

    const double apart = std::abs(static_cast<double>(mine.length->count() - theirs.length->count()));

    return title_weight * titled + length_weight * std::exp(-apart / length_scale_ms);
}

// The tracks of the disk `local` aligned with those of `release` (the `index`th of its group): disc
// by disc when the release has several and every track of the disk says its disc, else all in one
// order. A pair less alike than one half is two gaps. A paired track shorter than nine tenths of
// the release's is cut short. Its score is the likeness of the pairs over the tracks of the disk,
// less 0.3 times the share of the release's tracks beyond the disk's.
TrackAlignment tracks_aligned(const std::vector<Track>& local, const AlbumRelease& release, std::size_t index) {
    TrackAlignment made;
    std::vector<std::optional<std::size_t>> pairs(release.tracks.size());
    std::vector<double> alike(release.tracks.size(), 0.0);
    const std::vector<std::size_t> order = disk_ordered(local);
    const bool by_discs = release.discs > 1 && std::all_of(local.begin(), local.end(), [](const Track& one) { return one.disc.has_value(); });

    if (by_discs) {
        std::map<int, std::vector<std::size_t>> mine;
        std::map<int, std::vector<std::size_t>> theirs;

        for (const std::size_t at : order) mine[*local[at].disc].push_back(at);

        for (std::size_t at = 0; at < release.tracks.size(); ++at) theirs[release.tracks[at].disc].push_back(at);

        for (const auto& [disc, tracks] : theirs) pairs_aligned(local, mine[disc], release, tracks, pairs, alike);
    } else {
        std::vector<std::size_t> theirs(release.tracks.size());

        for (std::size_t at = 0; at < theirs.size(); ++at) theirs[at] = at;

        pairs_aligned(local, order, release, theirs, pairs, alike);
    }

    std::set<std::size_t> taken;
    double sum = 0.0;

    for (std::size_t at = 0; at < release.tracks.size(); ++at) {
        PairedTrack one;

        one.released = at;
        one.local = pairs[at];
        one.likeness = alike[at];

        if (pairs[at]) {
            taken.insert(*pairs[at]);
            sum += alike[at];

            const std::optional<std::chrono::milliseconds>& mine = local[*pairs[at]].length;
            const std::optional<std::chrono::milliseconds>& theirs = release.tracks[at].length;

            one.cut = mine && theirs && static_cast<double>(mine->count()) < cut_below * static_cast<double>(theirs->count());
        }

        made.tracks.push_back(one);
    }

    for (const std::size_t at : order)
        if (!taken.contains(at)) made.extra.push_back(at);

    const double count = static_cast<double>(std::max<std::size_t>(local.size(), 1));
    const double surplus = release.tracks.empty() ? 0.0 : static_cast<double>(release.tracks.size() > local.size() ? release.tracks.size() - local.size() : 0) / static_cast<double>(release.tracks.size());

    made.fit.release = index;
    made.fit.tracks = release.tracks.size();
    made.fit.matched = taken.size();
    made.fit.mean = taken.empty() ? 0.0 : sum / static_cast<double>(taken.size());
    made.fit.score = sum / count - surplus_cost * surplus;

    return made;
}

// The disk's tracks `local` against every release of their group `editions`: each aligned, the
// best by score, then the fewest tracks, then an official one, then the oldest; recognized when it
// explains three fifths of the disk's tracks at a mean likeness of three quarters. The fits of all
// in order of their scores.
AlbumFit album_fitted(const std::vector<Track>& local, const std::vector<AlbumRelease>& editions) {
    AlbumFit made;

    if (local.empty()) return made;

    std::vector<TrackAlignment> all;

    for (std::size_t at = 0; at < editions.size(); ++at)
        if (!editions[at].tracks.empty()) all.push_back(tracks_aligned(local, editions[at], at));

    if (all.empty()) return made;

    const auto before = [&editions](const TrackAlignment& one, const TrackAlignment& other) {
        if (std::abs(one.fit.score - other.fit.score) > 1e-9) return one.fit.score > other.fit.score;

        if (one.fit.tracks != other.fit.tracks) return one.fit.tracks < other.fit.tracks;

        const bool official = editions[one.fit.release].status == "Official";

        if (official != (editions[other.fit.release].status == "Official")) return official;

        return editions[one.fit.release].year.value_or(9999) < editions[other.fit.release].year.value_or(9999);
    };

    std::stable_sort(all.begin(), all.end(), before);

    for (const TrackAlignment& one : all) made.editions.push_back(one.fit);

    made.best = all.front();
    made.recognized = static_cast<double>(made.best->fit.matched) >= explained_from * static_cast<double>(local.size()) && made.best->fit.mean >= recognized_from;

    return made;
}

// The tracks the tags of `local` tell are missing, disc by disc: each number from one to the most
// the disc's tracks hold or count (TRACKTOTAL) that none has; none of a disc without a number.
std::vector<std::pair<int, int>> gaps_tagged(const std::vector<Track>& local) {
    std::map<int, std::set<int>> held;
    std::map<int, int> most;

    for (const Track& one : local) {
        const int disc = one.disc.value_or(1);

        if (one.number) {
            held[disc].insert(*one.number);
            most[disc] = std::max(most[disc], *one.number);
        }

        if (one.numbers) most[disc] = std::max(most[disc], *one.numbers);
    }

    std::vector<std::pair<int, int>> made;

    for (const auto& [disc, numbers] : held)
        for (int number = 1; number <= most[disc]; ++number)
            if (!numbers.contains(number)) made.emplace_back(disc, number);

    return made;
}

// The code of the track `number` of the disc `disc`: "04", or "2-04" of an album of more discs
// (`discs`).
std::string track_code(int disc, int number, bool discs) {
    std::string made = (number < 10 ? "0" : "") + std::to_string(number);

    return discs ? std::to_string(disc) + "-" + made : made;
}

}
