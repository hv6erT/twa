#include "albums.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <numeric>
#include <string_view>
#include <unordered_set>

#include "tal/text.hpp"

namespace twa {

namespace {

// The number `value` as an edit writes it; nought takes it away.
std::uint32_t written_number(const std::optional<int>& value) { return value && *value > 0 ? static_cast<std::uint32_t>(*value) : 0U; }

// Every weight of one piece of evidence lies within [1/most_weight, most_weight], as the weights
// of films do; a weight made of many (the lengths, the titles of the tracks) within the cube.
constexpr double most_weight = 50.0;
constexpr int most_pieces = 3;

// The length of a track: the difference between the rip and its pair in the release spreads as
// a Laplace curve this wide (the rip and the release measure the same audio with gaps of a
// second or two); any track at all (the other way to land there) is log-normal around this
// median with this spread. Within `near_length` it counts as near.
constexpr double length_spread = 1.5;
constexpr double track_median = 230.0;
constexpr double track_sigma = 0.45;
constexpr std::chrono::milliseconds near_length{2000};

// The title of a track against its pair: alike, half alike, or another.
constexpr double alike_track = 4.0;
constexpr double half_track = 1.0;
constexpr double other_track = 0.3;
constexpr double track_likeness = 0.8;
constexpr double half_likeness = 0.5;

// The gaps of the alignment: a track of the disk the release has not (a bonus, a hidden track),
// and one of the release the disk has not (a rip of part of it). The same count on both.
constexpr double each_extra = 0.2;
constexpr double each_missing = 0.4;
constexpr double same_count = 4.0;

// The title of the album, against the title of the release and of its group, the marks of an
// edition dropped: the same, its main part the same, alike, half alike, or another.
constexpr double same_title = 10.0;
constexpr double main_title = 5.0;
constexpr double alike_title = 3.0;
constexpr double half_title = 1.0;
constexpr double other_title = 0.2;
constexpr double same_likeness = 0.95;
constexpr double alike_likeness = 0.7;

// The marks of an edition ("deluxe", "remaster"): each one the release also has; none of them
// in it; the release marked when the album is not.
constexpr double each_mark = 3.0;
constexpr double no_mark = 0.5;
constexpr double unmarked = 0.8;

// The artist: the same, alike, or another.
constexpr double same_artist = 5.0;
constexpr double alike_artist = 1.5;
constexpr double other_artist = 0.3;
constexpr double artist_likeness = 0.9;
constexpr double near_artist_likeness = 0.6;

// The year: that of this release, of the first release of its group, one off either, another.
constexpr double same_year = 6.0;
constexpr double first_year = 4.0;
constexpr double near_year = 1.5;
constexpr double other_year = 0.3;

// The number of discs: the same, or another.
constexpr double same_discs = 3.0;
constexpr double other_discs = 0.3;

// The status of the release in MusicBrainz: a bootleg, a promotion, a translation.
constexpr double bootleg = 0.3;
constexpr double promotion = 0.7;
constexpr double pseudo = 0.5;

// The numbers of MusicBrainz in the tags: the release; the recordings, as the share of them the
// release holds, none of them against it. The table of contents read from a .cue or a .log: the
// release among those it names, or not. AcoustID: each track heard on the release for it, each
// one heard elsewhere against it.
constexpr double tagged_release = 50.0;
constexpr double tagged_none = 0.3;
constexpr double read_disc = 50.0;
constexpr double unread_disc = 0.5;
constexpr double each_heard = 5.0;
constexpr double each_unheard = 0.5;

// The numbers of MusicBrainz in album.nfo beside the album: the release, its group (W10b). The
// barcode and the catalogue number of the tags or the name of its folder, the same as the
// release's; another says nothing, as one barcode goes on many pressings and back.
constexpr double described_release = 50.0;
constexpr double described_group = 10.0;
constexpr double same_barcode = 30.0;
constexpr double same_catalog = 5.0;

// The weight of "none of them": certain at 0.95 and more, close from 0.2, as for films.
constexpr double unknown_weight = 20.0;
constexpr double certain_share = 0.95;
constexpr double likely_share = 0.2;

// The marks of an edition, by the words that make them ("remastered" is "remaster").
struct Mark {
    std::string_view word;
    std::string_view mark;
};

constexpr std::array<Mark, 14> marks_of{{
    {"deluxe", "deluxe"},
    {"remaster", "remaster"},
    {"remastered", "remaster"},
    {"remasters", "remaster"},
    {"anniversary", "anniversary"},
    {"expanded", "expanded"},
    {"bonus", "bonus"},
    {"special", "special"},
    {"limited", "limited"},
    {"collector", "collector"},
    {"collectors", "collector"},
    {"mono", "mono"},
    {"legacy", "legacy"},
    {"reissue", "reissue"},
}};

// Words that only say that what stands near them is an edition.
constexpr std::array<std::string_view, 5> edition_fill{"edition", "version", "ed", "remix", "mix"};

// `value` within [most_weight^-pieces, most_weight^pieces]; 1 for no number (NaN).
double kept(double value, int pieces = 1) {
    const double most = std::pow(most_weight, pieces);

    // No number says nothing either way.
    if (std::isnan(value)) return 1.0;

    return std::clamp(value, 1.0 / most, most);
}

// The words of `text` folded, runs of letters and digits.
std::vector<std::string> words_in(std::string_view text) {
    std::vector<std::string> made;
    std::string word;

    for (const char one : tal::text::folded(tal::text::unmarked(text))) {
        const auto byte = static_cast<unsigned char>(one);

        if (std::isalnum(byte) != 0 || byte >= 0x80) {
            word += one;
        } else if (!word.empty()) {
            made.push_back(std::move(word));
            word.clear();
        }
    }

    if (!word.empty()) made.push_back(std::move(word));

    return made;
}

// The mark `word` makes; none for a word that is no mark.
std::string_view mark_of(std::string_view word) {
    for (const Mark& one : marks_of)
        if (one.word == word) return one.mark;

    return {};
}

// Whether `word` speaks of an edition: a mark or a word that goes with one.
bool of_edition(std::string_view word) { return !mark_of(word).empty() || std::find(edition_fill.begin(), edition_fill.end(), word) != edition_fill.end(); }

// Whether the title of a track says nothing of it: a name a ripper gives ("Track 01", "02").
bool untitled(std::string_view title) {
    const std::vector<std::string> words = words_in(title);

    return std::all_of(words.begin(), words.end(), [](const std::string& word) {
        return word == "track" || word == "utwor" || word == "piste" || word == "titel" || std::all_of(word.begin(), word.end(), [](char one) { return one >= '0' && one <= '9'; });
    });
}

// How likely the length `rip` is when it is `release` (a Laplace curve) against when it is any
// track at all (log-normal), within [1/most_weight, most_weight]. Weighed in logarithms: for a
// length far from both the two likelihoods would vanish, and their quotient with them.
double length_weight(std::chrono::milliseconds rip, std::chrono::milliseconds release) {
    const double seconds = static_cast<double>(rip.count()) / 1000.0;
    const double apart = std::abs(static_cast<double>(rip.count()) - static_cast<double>(release.count())) / 1000.0;

    if (seconds <= 0.0) return 1.0;

    const double laplace = -apart / length_spread - std::log(2.0 * length_spread);
    const double spread = (std::log(seconds) - std::log(track_median)) / track_sigma;
    const double any = -0.5 * spread * spread - std::log(seconds * track_sigma * std::sqrt(2.0 * std::numbers::pi));
    const double bound = std::log(most_weight);

    return std::exp(std::clamp(laplace - any, -bound, bound));
}

// The weight of the title of `track` against `released`; even without either.
double track_title_weight(const Track& track, const Released& released) {
    if (track.title.empty() || released.title.empty() || untitled(track.title)) return 1.0;

    const double alike = likeness(normalized(track.title), normalized(released.title));

    if (alike >= track_likeness) return alike_track;

    return alike >= half_likeness ? half_track : other_track;
}

// The weight of a pair: its length and its title together.
double pair_weight(const Track& track, const Released& released) {
    double made = track_title_weight(track, released);

    if (track.length && released.length) made *= length_weight(*track.length, *released.length);

    return made;
}

// The weight of the title `clue` (normalized, the marks dropped) against `given`.
double title_weight(const std::string& clue, std::string_view given) {
    if (clue.empty() || given.empty()) return 1.0;

    const std::string theirs = album_title_normalized(given);
    const double alike = likeness(clue, theirs);

    if (alike >= same_likeness) return same_title;

    const std::string_view main = main_part(given);

    if (!main.empty() && album_title_normalized(main) == clue) return main_title;

    if (alike >= alike_likeness) return alike_title;

    return alike >= half_likeness ? half_title : other_title;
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

// Whether `one` goes before `other` among releases weighed the same (`medium_rank`).
bool ranked_before(const AlbumRelease& one, const AlbumRelease& other) {
    if (medium_rank(one) != medium_rank(other)) return medium_rank(one) < medium_rank(other);

    return one.country < other.country;
}

// The order in which the tracks of the disk stand: by disc and number when every one has a
// number, else as given.
std::vector<std::size_t> disk_order(const std::vector<Track>& tracks) {
    std::vector<std::size_t> made(tracks.size());

    std::iota(made.begin(), made.end(), std::size_t{0});

    const bool numbered = std::all_of(tracks.begin(), tracks.end(), [](const Track& track) { return track.number.has_value(); });

    if (numbered)
        std::stable_sort(made.begin(), made.end(), [&tracks](std::size_t one, std::size_t other) {
            const auto key = [&tracks](std::size_t at) { return std::pair{tracks[at].disc.value_or(1), *tracks[at].number}; };

            return key(one) < key(other);
        });

    return made;
}

// The pairs by the numbers: when every track of the disk has a number found once in the
// release, and no two the same; none otherwise.
std::optional<std::vector<std::optional<std::size_t>>> numbered_pairs(const std::vector<Track>& tracks, const AlbumRelease& one) {
    if (tracks.empty()) return std::nullopt;

    std::vector<std::optional<std::size_t>> made(tracks.size());
    std::unordered_set<std::size_t> taken;

    for (std::size_t at = 0; at < tracks.size(); ++at) {
        if (!tracks[at].number) return std::nullopt;

        const int disc = tracks[at].disc.value_or(1);
        const auto found = std::find_if(one.tracks.begin(), one.tracks.end(), [&](const Released& released) { return released.disc == disc && released.number == *tracks[at].number; });

        if (found == one.tracks.end()) return std::nullopt;

        const auto index = static_cast<std::size_t>(found - one.tracks.begin());

        if (!taken.insert(index).second) return std::nullopt;

        made[at] = index;
    }

    return made;
}

// The pairs by aligning the tracks of the disk in their order with those of the release: each
// pair weighs as `pair_weight`, a track left out as a gap (`each_extra`, `each_missing`); the
// alignment of the greatest weight. Without anything to weigh a pair still beats two gaps.
std::vector<std::optional<std::size_t>> aligned(const std::vector<Track>& tracks, const AlbumRelease& one) {
    const std::vector<std::size_t> order = disk_order(tracks);
    const std::size_t mine = order.size();
    const std::size_t theirs = one.tracks.size();
    const double extra = std::log(each_extra);
    const double missing = std::log(each_missing);
    std::vector<std::vector<double>> best(mine + 1, std::vector<double>(theirs + 1, 0.0));
    std::vector<std::vector<char>> step(mine + 1, std::vector<char>(theirs + 1, 0));

    for (std::size_t at = 1; at <= mine; ++at) {
        best[at][0] = best[at - 1][0] + extra;
        step[at][0] = 'e';
    }

    for (std::size_t other = 1; other <= theirs; ++other) {
        best[0][other] = best[0][other - 1] + missing;
        step[0][other] = 'm';
    }

    for (std::size_t at = 1; at <= mine; ++at)
        for (std::size_t other = 1; other <= theirs; ++other) {
            const double pair = best[at - 1][other - 1] + std::log(pair_weight(tracks[order[at - 1]], one.tracks[other - 1]));
            const double left = best[at - 1][other] + extra;
            const double skipped = best[at][other - 1] + missing;

            best[at][other] = pair;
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

    std::vector<std::optional<std::size_t>> made(tracks.size());

    for (std::size_t at = mine, other = theirs; at > 0 || other > 0;) {
        const char how = step[at][other];

        if (how == 'p') {
            made[order[at - 1]] = other - 1;
            --at;
            --other;
        } else if (how == 'e') {
            --at;
        } else {
            --other;
        }
    }

    return made;
}

}

// The weight of the release: every factor together.
double AlbumWeighing::score() const {
    return by_ids * by_disc * by_heard * by_lengths * by_count * by_title * by_tracks * by_artist * by_year * by_discs * by_edition * by_status * by_described * by_barcode * by_catalog;
}

// The marks of an edition in `name` ("Deluxe Edition", "2011 Remaster"), each once, in order.
std::vector<std::string> edition_marks(std::string_view name) {
    std::vector<std::string> made;

    for (const std::string& word : words_in(name)) {
        const std::string_view mark = mark_of(word);

        if (!mark.empty() && std::find(made.begin(), made.end(), mark) == made.end()) made.emplace_back(mark);
    }

    return made;
}

// A barcode as its digits alone, without the zeros before them, so that a UPC (12 digits) and the
// EAN of it (a 0 before) are one; empty without digits.
std::string barcode_normalized(std::string_view code) {
    std::string made;

    for (const char one : code)
        if (one >= '0' && one <= '9' && (!made.empty() || one != '0')) made += one;

    return made;
}

// A catalogue number as its letters (small) and digits alone: "SRCS-9431", "srcs 9431" and
// "SRCS9431" are one.
std::string catalog_normalized(std::string_view code) {
    std::string made;

    for (const char one : code)
        if ((one >= '0' && one <= '9') || (one >= 'a' && one <= 'z')) made += one;
        else if (one >= 'A' && one <= 'Z') made += static_cast<char>(one - 'A' + 'a');

    return made;
}

// The title of an album `normalized` without what speaks of its edition: a part in brackets
// that has a mark ("(Deluxe Edition)", "[2011 Remaster]") and the words of marks elsewhere.
std::string album_title_normalized(std::string_view title) {
    std::string kept_part;
    std::string bracketed;
    int depth = 0;

    for (const char one : title) {
        if (one == '(' || one == '[') {
            if (depth++ == 0) bracketed.clear();

            continue;
        }

        if ((one == ')' || one == ']') && depth > 0) {
            if (--depth == 0) {
                const std::vector<std::string> words = words_in(bracketed);

                if (std::none_of(words.begin(), words.end(), [](const std::string& word) { return !mark_of(word).empty(); })) kept_part += " " + bracketed + " ";
                else kept_part += ' ';
            }

            continue;
        }

        (depth > 0 ? bracketed : kept_part) += one;
    }

    if (depth > 0) kept_part += " " + bracketed;

    const std::vector<std::string> words = words_in(kept_part);
    const bool marked = std::any_of(words.begin(), words.end(), [](const std::string& word) { return !mark_of(word).empty(); });
    std::string made;

    for (const std::string& word : words) {
        if (!mark_of(word).empty() || (marked && of_edition(word))) continue;

        made += (made.empty() ? "" : " ") + word;
    }

    return normalized(made.empty() ? kept_part : made);
}

// Which track of `one` each of `tracks` is: by the disc and the number when every track has a
// number the release has (`numbered_pairs`), else by aligning them (`aligned`); none for a track
// the release does not have.
std::vector<std::optional<std::size_t>> paired(const std::vector<Track>& tracks, const AlbumRelease& one) {
    if (auto made = numbered_pairs(tracks, one)) return *made;

    return aligned(tracks, one);
}

namespace {

// Weighs in `made` the numbers of MusicBrainz in the tags of `clues` against `one`: its own release
// named, and the share of the recordings named that it has.
void weigh_ids(AlbumWeighing& made, const AlbumClues& clues, const AlbumRelease& one) {
    std::unordered_set<std::string> recordings;

    for (const Released& released : one.tracks)
        if (!released.recording_id.empty()) recordings.insert(released.recording_id);

    std::size_t with_ids = 0;
    std::size_t found_ids = 0;
    bool release_tagged = false;

    for (const Track& track : clues.tracks) {
        if (!track.release_id.empty() && track.release_id == one.id) release_tagged = true;

        if (track.recording_id.empty()) continue;

        ++with_ids;

        if (recordings.contains(track.recording_id)) ++found_ids;
    }

    made.tagged = release_tagged;

    if (release_tagged) made.by_ids *= tagged_release;

    if (with_ids > 0) {
        const double share = static_cast<double>(found_ids) / static_cast<double>(with_ids);

        made.by_ids *= found_ids == 0 ? tagged_none : 1.0 + (most_weight - 1.0) * share;
    }

    made.by_ids = kept(made.by_ids, 2);
}

// Weighs in `made` the numbers that name `one` elsewhere: of album.nfo (the release, else its
// group), the barcode and the catalogue number, the table of contents read and what AcoustID heard.
void weigh_codes(AlbumWeighing& made, const AlbumClues& clues, const AlbumRelease& one) {
    if (!clues.described.empty()) {
        made.described = clues.described.contains(one.id);

        if (made.described) made.by_described = described_release;
        else if (!one.group_id.empty() && clues.described.contains(one.group_id)) made.by_described = described_group;
    }

    if (const std::string mine_code = barcode_normalized(clues.barcode); !mine_code.empty() && mine_code == barcode_normalized(one.barcode)) {
        made.barcoded = true;
        made.by_barcode = same_barcode;
    }

    if (const std::string mine_code = catalog_normalized(clues.catalog); !mine_code.empty() && mine_code == catalog_normalized(one.catalog)) {
        made.catalogued = true;
        made.by_catalog = same_catalog;
    }

    // The table of contents and AcoustID.
    if (!clues.read.empty()) {
        made.read = clues.read.contains(one.id);
        made.by_disc = made.read ? read_disc : unread_disc;
    }

    if (clues.printed > 0) {
        const auto found = clues.heard.find(one.id);

        made.heard = found == clues.heard.end() ? 0 : std::min(found->second, clues.printed);
        made.by_heard = kept(std::pow(each_heard, static_cast<double>(made.heard)) * std::pow(each_unheard, static_cast<double>(clues.printed - made.heard)), most_pieces);
    }
}

// Weighs in `made` the tracks of `clues` paired (`paired`) with those of `one`: their lengths and
// titles, the tracks left over and those missing (none without tracks known of the disk).
void weigh_tracks(AlbumWeighing& made, const AlbumClues& clues, const AlbumRelease& one) {
    const std::size_t mine = clues.tracks.size();
    const std::size_t theirs = one.tracks.size();
    const std::vector<std::optional<std::size_t>> pairs = paired(clues.tracks, one);
    std::vector<bool> used(theirs, false);
    double lengths = 1.0;
    double titles = 1.0;

    for (std::size_t at = 0; at < mine; ++at) {
        if (!pairs[at]) {
            ++made.extra;

            continue;
        }

        ++made.paired;
        used[*pairs[at]] = true;

        const Track& track = clues.tracks[at];
        const Released& released = one.tracks[*pairs[at]];

        if (track.length && released.length) {
            ++made.timed;

            if (std::chrono::abs(*track.length - *released.length) <= near_length) ++made.near;

            lengths *= length_weight(*track.length, *released.length);
        }

        if (!track.title.empty() && !released.title.empty() && !untitled(track.title)) {
            ++made.titled;

            const double weight = track_title_weight(track, released);

            if (weight >= alike_track) ++made.alike;

            titles *= weight;
        }
    }

    made.missing = mine == 0 ? 0 : static_cast<std::size_t>(std::count(used.begin(), used.end(), false));
    lengths *= std::pow(each_extra, static_cast<double>(made.extra)) * std::pow(each_missing, static_cast<double>(made.missing));
    made.by_lengths = kept(lengths, most_pieces);
    made.by_tracks = kept(titles, most_pieces);
}

// Weighs in `made` the album of `clues` against `one`: its titles, the artist, the year, the discs,
// the marks of the edition and the status of the release.
void weigh_album(AlbumWeighing& made, const AlbumClues& clues, const AlbumRelease& one) {
    const std::string album = album_title_normalized(clues.album);

    made.by_title = std::max(title_weight(album, one.title), title_weight(album, one.group_title));
    made.by_artist = artist_weight(clues.artist, one.artist);

    if (!clues.year || (!one.year && !one.first_year)) {
        made.year_fit = ReleaseYearFit::none;
    } else if (one.year && *clues.year == *one.year) {
        made.year_fit = ReleaseYearFit::same;
        made.by_year = same_year;
    } else if (one.first_year && *clues.year == *one.first_year) {
        made.year_fit = ReleaseYearFit::first;
        made.by_year = first_year;
    } else if ((one.year && std::abs(*clues.year - *one.year) == 1) || (one.first_year && std::abs(*clues.year - *one.first_year) == 1)) {
        made.year_fit = ReleaseYearFit::near;
        made.by_year = near_year;
    } else {
        made.year_fit = ReleaseYearFit::other;
        made.by_year = other_year;
    }

    if (clues.discs > 0 && one.discs > 0) made.by_discs = clues.discs == one.discs ? same_discs : other_discs;

    const std::vector<std::string> theirs_marks = edition_marks(one.title + " " + one.disambiguation);

    if (clues.marks.empty()) {
        if (!theirs_marks.empty()) made.by_edition = unmarked;
    } else {
        const auto matched = std::count_if(clues.marks.begin(), clues.marks.end(), [&theirs_marks](const std::string& mark) { return std::find(theirs_marks.begin(), theirs_marks.end(), mark) != theirs_marks.end(); });

        made.by_edition = matched == 0 ? no_mark : kept(std::pow(each_mark, static_cast<double>(matched)));
    }

    const std::string status = tal::text::folded(one.status);

    if (status == "bootleg") made.by_status = bootleg;
    else if (status == "promotion") made.by_status = promotion;
    else if (status == "pseudo-release") made.by_status = pseudo;
}

}

// How much `clues` speak for `one`, each piece of evidence as a likelihood ratio: the count, the
// numbers in the tags (`weigh_ids`), those that name it elsewhere, the table of contents and
// AcoustID (`weigh_codes`), the tracks paired by their lengths and titles with the gaps left
// (`weigh_tracks`), the titles of the album, the artist, the year, the discs, the marks of the
// edition and the status of the release (`weigh_album`).
AlbumWeighing album_weighed(const AlbumClues& clues, const AlbumRelease& one) {
    AlbumWeighing made;
    const std::size_t mine = clues.tracks.size();
    const std::size_t theirs = one.tracks.size();

    made.count_fit = mine == theirs ? CountFit::same : mine < theirs ? CountFit::fewer : CountFit::more;

    if (mine > 0 && mine == theirs) made.by_count = same_count;

    weigh_ids(made, clues, one);
    weigh_codes(made, clues, one);
    weigh_tracks(made, clues, one);
    weigh_album(made, clues, one);

    return made;
}

// Which of `releases` `clues` speak for, at two levels: the album (the group of releases) and
// its edition. Each release is weighed (`album_weighed`); its share of all the weights with
// "none of them" among them is its certainty, the share of an album the sum of its editions'.
// The best album is the one of the greatest share, the best release its edition of the greatest
// weight (among those weighed the same, `ranked_before`); the verdict, certain at 0.95 and close
// from 0.2, is the album's. Without releases, none.
AlbumJudged albums_judged(const AlbumClues& clues, const std::vector<AlbumRelease>& releases) {
    AlbumJudged made;
    double total = unknown_weight;

    for (const AlbumRelease& one : releases) {
        made.weighings.push_back(album_weighed(clues, one));
        total += made.weighings.back().score();
    }

    for (const AlbumWeighing& one : made.weighings) made.certainties.push_back(one.score() / total);

    if (releases.empty()) return made;

    const auto better = [&](std::size_t one, std::size_t other) {
        const double mine = made.weighings[one].score();
        const double theirs = made.weighings[other].score();

        if (std::abs(mine - theirs) > 1e-9 * std::max(mine, theirs)) return mine > theirs;

        return ranked_before(releases[one], releases[other]);
    };

    for (std::size_t at = 0; at < releases.size(); ++at) {
        const AlbumRelease& one = releases[at];
        const std::string group = one.group_id.empty() ? one.id : one.group_id;
        auto found = std::find_if(made.groups.begin(), made.groups.end(), [&group](const AlbumGroup& other) { return other.id == group; });

        if (found == made.groups.end()) {
            made.groups.push_back(AlbumGroup{group, {}, one.artist, {}, {}, 0.0});
            found = made.groups.end() - 1;
        }

        found->editions.push_back(at);
        found->share += made.certainties[at];

        const std::optional<int> year = one.first_year ? one.first_year : one.year;

        if (year && (!found->year || *year < *found->year)) found->year = year;
    }

    for (AlbumGroup& group : made.groups) {
        std::stable_sort(group.editions.begin(), group.editions.end(), better);

        const AlbumRelease& best = releases[group.editions.front()];

        group.title = best.group_title.empty() ? best.title : best.group_title;
    }

    std::stable_sort(made.groups.begin(), made.groups.end(), [&](const AlbumGroup& one, const AlbumGroup& other) {
        if (std::abs(one.share - other.share) > 1e-12) return one.share > other.share;

        return better(one.editions.front(), other.editions.front());
    });

    const AlbumGroup& chosen = made.groups.front();

    made.best = chosen.editions.front();
    made.certainty = chosen.share;
    made.edition = chosen.share > 0.0 ? made.certainties[made.best] / chosen.share : 0.0;
    made.verdict = made.certainty >= certain_share ? Verdict::certain : made.certainty >= likely_share ? Verdict::close : Verdict::none;

    return made;
}

// `tracks` as the tags of `one` would have them: each paired one (`paired`) with its title,
// artist, number and disc, every one with the album, its artist, the year it first came out,
// counts and the numbers of MusicBrainz; one without a pair keeps its own title and number.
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

// What writing the tags of `after` over those of `now` changes: each field that differs, an empty
// text or a nought taking one away; the date given as the year (the date as the file has it kept
// when the year stays).
tal::meta::Edit tags_edit(const Track& now, const Track& after) {
    tal::meta::Edit made;
    const auto text = [](std::optional<std::string>& into, const std::string& was, const std::string& is) {
        if (was != is) into = is;
    };
    const auto number = [](std::optional<std::uint32_t>& into, const std::optional<int>& was, const std::optional<int>& is) {
        if (written_number(was) != written_number(is)) into = written_number(is);
    };

    text(made.title, now.title, after.title);
    text(made.artist, now.artist, after.artist);
    text(made.album_artist, now.album_artist, after.album_artist);
    text(made.album, now.album, after.album);
    text(made.recording_id, now.recording_id, after.recording_id);
    text(made.release_id, now.release_id, after.release_id);

    if (now.year != after.year) made.date = after.year ? std::to_string(*after.year) : std::string{};

    number(made.track, now.number, after.number);
    number(made.tracks, now.numbers, after.numbers);
    number(made.disc, now.disc, after.disc);
    number(made.discs, now.discs, after.discs);

    return made;
}

// The tags of `now` that `after` (`tags_edit`) changes, as they are: what writes them back.
tal::meta::Edit tags_before(const Track& now, const tal::meta::Edit& after) {
    tal::meta::Edit made;

    if (after.title) made.title = now.title;

    if (after.artist) made.artist = now.artist;

    if (after.album_artist) made.album_artist = now.album_artist;

    if (after.album) made.album = now.album;

    if (after.recording_id) made.recording_id = now.recording_id;

    if (after.release_id) made.release_id = now.release_id;

    if (after.date) made.date = now.date.empty() && now.year ? std::to_string(*now.year) : now.date;

    if (after.track) made.track = written_number(now.number);

    if (after.tracks) made.tracks = written_number(now.numbers);

    if (after.disc) made.disc = written_number(now.disc);

    if (after.discs) made.discs = written_number(now.discs);

    return made;
}

}
