#include "twa/match.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/encoding.hpp"

// Candidates are scored here, not by the source. Sources have different relevance scales or none
// at all, so every candidate is compared with what was recognized locally, by one measure: a
// weighted mean of the evidence our side knows,
//
//     score = sum(w_i * z_i) / sum(w_i),   over the features we know,   each z_i in [0, 1],
//
// with the weights title 0.6, year 0.3 and kind 0.1. A feature we do not know (a name without a
// year) is no evidence for or against any candidate, so it leaves both sums; a feature we know and
// the candidate does not counts as half alike, since the candidate cannot confirm it while another
// one may. Beside the score stands the coverage, the weight the score rests on as a share of the
// title, year and kind together (at most 1). A new feature is a new term with its weight, and the
// thresholds stay.
//
// The running time of the film file is such a term, with the weight 0.2, and it differs from the
// others in two ways. A candidate that does not know its running time has no term at all: sources
// give it only in the details, so its absence says nothing about the candidate. And the term counts
// only when at least one candidate fits it: a file that fits none (a sample, a longer cut, a
// recording with adverts) says something about itself, not about which film it is. Then two films
// under one title, a remake of different length, part on the running time alone.
//
// The episodes a series item holds are such a term too, with the same weight and the same two
// rules: a candidate without its seasons' counts (`Candidate::seasons`, from the source's details)
// has no term, and the term counts only when some candidate holds every episode of the item. A
// candidate holds an episode when its season has that many episodes, or, for an episode numbered
// across the series, when the whole series has; one that holds them all and no more fits fully, one
// with more episodes than the item holds a little less, since a person may keep a part of a series.
//
// A candidate is decisive when it has at least 0.85, the coverage is at least 0.7 (the title and the
// kind), and it leads the second by at least 0.10 or is the only one. A matching title and year give
// 1, and so does a matching title for a name without a year; a remake under the same title then
// ties and stays "to confirm", unless the running time parts them. The weights and thresholds are a starting point for tuning against
// recorded responses, not settled truth.
namespace twa::shelf {

namespace {

constexpr double title_weight = 0.6;
constexpr double year_weight = 0.3;
constexpr double kind_weight = 0.1;
constexpr double runtime_weight = 0.2;
constexpr double count_weight = 0.2;

// The likeness of the count of a candidate that holds every episode of the item and more besides.
constexpr double partly = 0.8;

// A running time within this share of the candidate's, or within these minutes, is the same one: a
// PAL copy runs 4% faster, and a studio logo or longer credits add a minute or two. Past it the
// likeness falls evenly to zero at four times the tolerance.
constexpr double close_share = 0.05;
constexpr double close_minutes = 3.0;

// The likeness of running time from which a candidate fits the file.
constexpr double fitting = 0.5;

constexpr double enough = 0.85;
constexpr double ahead = 0.10;
constexpr double covered = 0.7;

// The scores below `enough` that still say something: from `likely` a candidate may well be the
// item, from `faint` it only resembles it.
constexpr double likely = 0.6;
constexpr double faint = 0.35;

// Comparisons of scores carry rounding error: 0.6 + 0.15 + 0.1 in floating point need not give
// exactly 0.85, and a threshold has to work as a threshold.
constexpr double slack = 1e-9;

// The factor a candidate with a different number in its title is scaled by: "Alien" and "Alien 3"
// are different films, though their letters are nearly the same.
constexpr double numbered = 0.4;

// For an album the artist also weighs in the title match when both sides know it: "The Wall" by
// Pink Floyd and "The Wall" by someone else are different albums under the same title.
constexpr double by_share = 0.25;

// The Latin letters of Latin-1 and Latin Extended-A reduced to plain letters. A character in the
// table is a letter; `A` means "ae", `T` "th", `S` "ss", `J` "ij", `Q` "oe", and a space means a
// separator.
constexpr std::string_view latin1 = "aaaaaaAceeeeiiiidnooooo ouuuuyTSaaaaaaAceeeeiiiidnooooo ouuuuyTy";
constexpr std::string_view extended =
    "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiJJjjkkkllllllllllnnnnnnnnnooooooQQrrrrrrssssssssttttttuuuuuuuuuuuu"
    "wwyyyzzzzzzs";

// Appends the plain spelling of one table mark: a letter as is, the capitals for their pairs.
void spelled(char mark, std::u32string& into) {
    switch (mark) {
        case 'A': into += U"ae"; return;
        case 'T': into += U"th"; return;
        case 'S': into += U"ss"; return;
        case 'J': into += U"ij"; return;
        case 'Q': into += U"oe"; return;
        default: into += static_cast<char32_t>(mark); return;
    }
}

// Roman numerals from II to IX as digits, so that "Rocky II" and "Rocky 2" are one title. A single
// I, V or X stays a word, since these are too often ordinary words ("I", "X-Men").
std::u32string arabic(const std::u32string& word) {
    static const std::vector<std::pair<std::u32string, std::u32string>> roman{
        {U"ii", U"2"}, {U"iii", U"3"}, {U"iv", U"4"}, {U"vi", U"6"}, {U"vii", U"7"}, {U"viii", U"8"}, {U"ix", U"9"}};

    for (const auto& [written, digits] : roman)
        if (word == written) return digits;

    return word;
}

// Whether the character is a combining diacritical mark, an accent written after its letter: the
// blocks of combining marks for Latin, Greek and Cyrillic text, and their supplements.
bool diacritic(char32_t one) {
    return (one >= 0x300 && one <= 0x36F) || (one >= 0x1AB0 && one <= 0x1AFF) || (one >= 0x1DC0 && one <= 0x1DFF) ||
           (one >= 0x20D0 && one <= 0x20FF) || (one >= 0xFE20 && one <= 0xFE2F);
}

// A title in the form used for comparison: lowercase, Latin letters without diacritics, Cyrillic in
// lowercase, Roman numerals as digits, punctuation and symbols as spaces; runs of spaces collapsed,
// none at the edges. Other scripts stay as they are and compare only with themselves.
std::u32string plain(std::string_view title) {
    std::u32string made;

    const auto gap = [&made] {
        if (!made.empty() && made.back() != U' ') made += U' ';
    };

    std::size_t at = 0;

    while (at < title.size()) {
        const std::size_t began = at;
        const char32_t one = talcite::utf8::decode(title, at);

        if (at == began) break;

        if (one < 0x80) {
            if (one >= U'A' && one <= U'Z') made += one - U'A' + U'a';
            else if ((one >= U'a' && one <= U'z') || (one >= U'0' && one <= U'9')) made += one;
            else gap();
        } else if (one >= 0xC0 && one < 0x100) {
            const char mark = latin1[one - 0xC0];

            if (mark == ' ') gap();
            else spelled(mark, made);
        } else if (one >= 0x100 && one < 0x180) {
            spelled(extended[one - 0x100], made);
        } else if (diacritic(one)) {
            // A name from macOS keeps its accents as separate marks after the letter ("e" and
            // U+0301 for "é"); the letter alone stays, as with the composed form.
            continue;
        } else if (one >= 0x410 && one <= 0x42F) {
            made += one + 0x20;
        } else if (one == 0x401) {
            made += 0x451;
        } else if (one < 0xC0 || (one >= 0x2000 && one <= 0x206F)) {
            gap();
        } else {
            made += one;
        }
    }

    // The words again, with Roman numerals as digits; a trailing space makes no word.
    std::u32string words;
    std::size_t from = 0;

    while (from < made.size()) {
        std::size_t end = made.find(U' ', from);

        if (end == std::u32string::npos) end = made.size();

        if (!words.empty()) words += U' ';

        words += arabic(made.substr(from, end - from));

        from = end + 1;
    }

    return words;
}

// The Levenshtein edit distance, in characters, computed with a single row of the table.
std::size_t distance(const std::u32string& one, const std::u32string& two) {
    std::vector<std::size_t> row(two.size() + 1);

    for (std::size_t at = 0; at <= two.size(); ++at) row[at] = at;

    for (std::size_t i = 1; i <= one.size(); ++i) {
        std::size_t corner = row[0];

        row[0] = i;

        for (std::size_t j = 1; j <= two.size(); ++j) {
            const std::size_t above = row[j];
            const std::size_t swapped = corner + (one[i - 1] == two[j - 1] ? 0 : 1);

            row[j] = std::min({above + 1, row[j - 1] + 1, swapped});
            corner = above;
        }
    }

    return row[two.size()];
}

// The numbers in a title, in order: words made of digits only (Roman numerals already are digits
// after `plain`).
std::vector<std::u32string> numbers(const std::u32string& title) {
    std::vector<std::u32string> made;
    std::size_t at = 0;

    while (at < title.size()) {
        std::size_t end = title.find(U' ', at);

        if (end == std::u32string::npos) end = title.size();

        const std::u32string word = title.substr(at, end - at);

        at = end + 1;

        if (std::all_of(word.begin(), word.end(), [](char32_t one) { return one >= U'0' && one <= U'9'; }))
            made.push_back(word);
    }

    return made;
}

// How alike two titles are, in [0, 1]: one minus the edit distance over the longer length, scaled
// down by `numbered` when the numbers in them differ. Two empty titles are not alike at all.
double likeness(const std::u32string& ours, const std::string& theirs) {
    const std::u32string other = plain(theirs);

    const std::size_t longer = std::max(ours.size(), other.size());

    if (longer == 0) return 0;

    double made = 1.0 - static_cast<double>(distance(ours, other)) / static_cast<double>(longer);

    if (numbers(ours) != numbers(other)) made *= numbered;

    return made;
}

// The title term of the score: the best likeness to the candidate's title, its original title, or
// both of them joined in either order, blended with the artist's likeness when the kind has an
// artist and both sides know it. Downloaded films are often named with both titles, the original and
// the translated one ("A.Place.in.the.Sun.Miejsce.pod.sloncem.1951"); against either title alone
// such a name is only half alike, and the joined pair takes the whole of it. Both titles must agree,
// so a lone word shared with a title gains nothing.
double titled(const Recognition& ours, const Candidate& theirs) {
    const std::u32string mine = plain(ours.identity.title);
    const std::string& title = theirs.card.identity.title;

    double made = likeness(mine, title);

    if (const std::string* original = theirs.card.description.get<std::string>(Trait::original); original != nullptr) {
        made = std::max(made, likeness(mine, *original));

        if (!original->empty() && !title.empty() && plain(*original) != plain(title))
            made = std::max({made, likeness(mine, *original + " " + title), likeness(mine, title + " " + *original)});
    }

    if (nature(ours.identity.kind).by && !ours.identity.by.empty() && !theirs.card.identity.by.empty())
        made = (1.0 - by_share) * made + by_share * likeness(plain(ours.identity.by), theirs.card.identity.by);

    return made;
}

// The year term of the score: 1 for the same first year, 0.6 for one year apart, 0 otherwise, and
// 0.5 when the candidate does not know the year we know. Without a year on our side there is no
// term (`ranked`).
double dated(const Recognition& ours, const Candidate& theirs) {
    const std::optional<int> mine = ours.identity.years.from;
    const std::optional<int> other = theirs.card.identity.years.from;

    if (!mine || !other) return 0.5;

    const int apart = *mine > *other ? *mine - *other : *other - *mine;

    if (apart == 0) return 1.0;

    if (apart == 1) return 0.6;

    return 0.0;
}

// The running-time term: 1 within the tolerance of the candidate's running time, falling to 0 at four
// times the tolerance. None when either side does not know the running time.
std::optional<double> timed(const Recognition& ours, const Candidate& theirs) {
    if (!ours.runtime || ours.runtime->count() <= 0) return std::nullopt;

    const auto* minutes = theirs.card.description.get<std::chrono::minutes>(Trait::runtime);

    if (minutes == nullptr || minutes->count() <= 0) return std::nullopt;

    const double mine = static_cast<double>(ours.runtime->count()) / 60.0;
    const auto other = static_cast<double>(minutes->count());
    const double apart = std::abs(mine - other);
    const double tolerance = std::max(close_minutes, close_share * other);

    if (apart <= tolerance) return 1.0;

    return std::max(0.0, 1.0 - (apart - tolerance) / (3.0 * tolerance));
}

// The count term: the share of the item's episodes the candidate holds (`Recognition::held`), in
// full when the candidate has exactly as many as the item, `partly` when it has more. None when
// either side does not know its episodes; a season zero on our side (specials) is not counted,
// since the sources count it differently or not at all.
std::optional<double> counted(const Recognition& ours, const Candidate& theirs) {
    if (ours.held.empty() || theirs.seasons.empty()) return std::nullopt;

    int whole = 0;

    for (const auto& [season, count] : theirs.seasons)
        if (season > 0) whole += std::max(count, 0);

    std::size_t asked = 0;
    std::size_t held = 0;

    for (const Held& one : ours.held) {
        if (one.season && *one.season <= 0) continue;

        ++asked;

        if (!one.season) {
            if (one.number <= whole) ++held;

            continue;
        }

        const auto found = theirs.seasons.find(*one.season);

        if (found != theirs.seasons.end() && one.number <= found->second) ++held;
    }

    if (asked == 0) return std::nullopt;

    const double share = static_cast<double>(held) / static_cast<double>(asked);

    return share * (static_cast<int>(asked) == whole ? 1.0 : partly);
}

// Whether the candidate carries an id the recognition carries too: the same kind, the same
// database and the same value. Such a candidate is the item itself, whatever its title says. The
// kind counts as in `alike`: TMDB numbers films and series separately, so a film with id 1399 and
// the series with id 1399 are two works.
bool identical(const Recognition& ours, const Candidate& theirs) {
    if (theirs.card.identity.kind != ours.identity.kind) return false;

    const auto* ids = theirs.card.description.get<std::map<std::string, std::string>>(Trait::ids);

    if (ids == nullptr) return false;

    return std::any_of(ours.ids.begin(), ours.ids.end(), [ids](const auto& one) {
        const auto found = ids->find(one.first);

        return found != ids->end() && found->second == one.second;
    });
}

// The candidates scored against one reading of the item, our recognition's identity, in their
// order. A candidate with the same id as the item (`identical`) scores in full.
std::vector<Ranked> scored_by(const Recognition& ours, const std::vector<Candidate>& theirs) {
    std::vector<Ranked> made;

    made.reserve(theirs.size());

    // What our side knows decides which terms there are; it is the same for every candidate.
    const bool named = !ours.identity.title.empty();
    const bool yeared = ours.identity.years.from.has_value();

    const double known = (named ? title_weight : 0.0) + (yeared ? year_weight : 0.0) + kind_weight;
    const double whole = title_weight + year_weight + kind_weight;

    // The running time counts for the item only when some candidate fits it.
    std::vector<std::optional<double>> times;

    times.reserve(theirs.size());

    for (const Candidate& one : theirs) times.push_back(timed(ours, one));

    const bool fits = std::any_of(times.begin(), times.end(), [](const std::optional<double>& one) {
        return one.has_value() && *one >= fitting - slack;
    });

    // The count counts for the item only when some candidate holds all its episodes.
    std::vector<std::optional<double>> counts;

    counts.reserve(theirs.size());

    for (const Candidate& one : theirs) counts.push_back(counted(ours, one));

    const bool holding = std::any_of(counts.begin(), counts.end(), [](const std::optional<double>& one) {
        return one.has_value() && *one >= partly - slack;
    });

    for (std::size_t at = 0; at < theirs.size(); ++at) {
        const Candidate& one = theirs[at];
        const double kind = one.card.identity.kind == ours.identity.kind ? 1.0 : 0.0;

        double sum = kind_weight * kind;
        double weight = known;

        if (named) sum += title_weight * titled(ours, one);
        if (yeared) sum += year_weight * dated(ours, one);

        if (fits && times[at]) {
            sum += runtime_weight * *times[at];
            weight += runtime_weight;
        }

        if (holding && counts[at]) {
            sum += count_weight * *counts[at];
            weight += count_weight;
        }

        const bool same = identical(ours, one);

        made.push_back(Ranked{one, same ? 1.0 : sum / weight, same ? 1.0 : std::min(1.0, weight / whole)});
    }

    return made;
}

}

// The candidates scored against our recognition, best first; equal scores keep the sources' order.
// A recognition with other readings of its name (`Recognition::alternatives`) scores each candidate
// by the reading it fits best, the likeliest one when two fit alike: for "Blade.Runner.2049.1080p"
// the film of 2017 fits the reading "Blade Runner 2049" without a year, though the likeliest one is
// "Blade Runner" from 2049.
std::vector<Ranked> ranked(const Recognition& ours, std::vector<Candidate> theirs) {
    std::vector<Ranked> made = scored_by(ours, theirs);

    for (const Identity& other : ours.alternatives) {
        Recognition reread = ours;

        reread.identity = other;
        reread.alternatives.clear();

        std::vector<Ranked> again = scored_by(reread, theirs);

        for (std::size_t at = 0; at < made.size(); ++at)
            if (again[at].score > made[at].score + slack) made[at] = std::move(again[at]);
    }

    std::stable_sort(made.begin(), made.end(), [](const Ranked& one, const Ranked& two) { return one.score > two.score; });

    return made;
}

// Whether a candidate scores enough to decide, were it alone: a score of at least `enough` on
// evidence that covers at least `covered` of the whole weight.
bool assured(const Ranked& best) { return best.score >= enough - slack && best.coverage >= covered - slack; }

// How well a candidate fits the item, in the words the plan shows instead of a score: assured is
// high, a likely score medium, a faint resemblance low, anything less minimal. A candidate alone
// never reaches full, which only a person or the item's own database ids give (`confidence` of a
// placement).
Confidence confidence(const Ranked& one) {
    if (handmade(one.candidate)) return Confidence::full;
    if (assured(one)) return Confidence::high;
    if (one.score >= likely - slack) return Confidence::medium;
    if (one.score >= faint - slack) return Confidence::low;

    return Confidence::minimal;
}

// Whether the best of the ranked candidates decides: assured, and either alone or ahead of the
// second by `ahead`.
bool decisive(const std::vector<Ranked>& ranked) {
    if (ranked.empty() || !assured(ranked.front())) return false;

    return ranked.size() == 1 || ranked.front().score - ranked[1].score >= ahead - slack;
}

// How many candidates at the head of the ranked list stand so close to the best that none of them
// decides: those within `ahead` of the best score, the best included. Nothing ranked gives none.
std::size_t contested(const std::vector<Ranked>& ranked) {
    if (ranked.empty()) return 0;

    std::size_t made = 1;

    while (made < ranked.size() && ranked.front().score - ranked[made].score < ahead - slack) ++made;

    return made;
}

// The identity for the name on disk, taken from a candidate: the original title, or the title when
// there is none; as years the release year, or the whole range for a finished series; the album
// artist, because it stands in the path above the title. This matches local recognition, which
// takes the original title from an NFO file before the translated one.
Identity adopted(const Candidate& one) {
    Identity made;

    made.kind = one.card.identity.kind;
    made.title = one.card.identity.title;
    made.years = one.card.identity.years;

    if (nature(made.kind).by) made.by = one.card.identity.by;

    if (const std::string* original = one.card.description.get<std::string>(Trait::original);
        original != nullptr && !original->empty())
        made.title = *original;

    return made;
}

// Whether two candidates from two sources are the same work. A shared identifier decides both ways:
// the same value under the same key is the same work, a different value is certainly another one.
// Identifiers are compared only for the same kind, because TMDB numbers films and series
// separately. Without a shared key what remains is the normalized title (`plain`, the plain or the
// original one from either side) and the same first year, known on both sides. Different years are
// different works, so a remake does not merge.
bool alike(const Candidate& one, const Candidate& two) {
    if (one.card.identity.kind != two.card.identity.kind) return false;

    using Ids = std::map<std::string, std::string>;

    const Ids* left = one.card.description.get<Ids>(Trait::ids);
    const Ids* right = two.card.description.get<Ids>(Trait::ids);

    if (left != nullptr && right != nullptr) {
        bool shared = false;

        for (const auto& [key, value] : *left) {
            const auto found = right->find(key);

            if (found == right->end() || value.empty() || found->second.empty()) continue;

            if (found->second != value) return false;

            shared = true;
        }

        if (shared) return true;
    }

    const std::optional<int> first = one.card.identity.years.from;

    if (!first || first != two.card.identity.years.from) return false;

    const auto spellings = [](const Candidate& each) {
        std::vector<std::u32string> made{plain(each.card.identity.title)};

        if (const std::string* original = each.card.description.get<std::string>(Trait::original);
            original != nullptr && !original->empty())
            made.push_back(plain(*original));

        return made;
    };

    for (const std::u32string& mine : spellings(one))
        for (const std::u32string& theirs : spellings(two))
            if (!mine.empty() && mine == theirs) return true;

    return false;
}

// Recombination: the card of a later source completes the card of an earlier one with what it lacks,
// that is description traits, identifiers key by key, and in the identity the artist and the years.
// It overwrites nothing the earlier one has already said; the title always stays the earlier one's.
// The end of the years is taken only with the same start, because a different start is a different
// count, not a missing piece.
void completed(Card& into, const Card& from) {
    using Ids = std::map<std::string, std::string>;

    Ids ids;

    if (const Ids* kept = into.description.get<Ids>(Trait::ids); kept != nullptr) ids = *kept;

    if (const Ids* more = from.description.get<Ids>(Trait::ids); more != nullptr)
        for (const auto& [key, value] : *more) ids.try_emplace(key, value);

    into.description += from.description;

    if (!ids.empty()) into.description.set(Trait::ids, std::move(ids));

    Identity& mine = into.identity;
    const Identity& theirs = from.identity;

    if (mine.by.empty()) mine.by = theirs.by;

    if (!mine.years.from) mine.years = theirs.years;
    else if (!mine.years.to && theirs.years.from == mine.years.from) mine.years.to = theirs.years.to;
}

// Candidates from several sources merge into one per work. Otherwise the same series from TMDB and
// TVmaze would stand on the list twice with equal scores, neither would lead and nothing would
// decide. The source earlier in the order from the settings (`order`) leads, also for cached answers
// saved in another order; later ones complete what the leader lacks (`completed`). The poster stays
// with the leader, and when it has none, it comes from the first one that has it, together with the
// name of its source (`pictured`), because only that source can fetch the poster's address.
// The keys of the absorbed candidates (`also`) stay with the leader, so a user's choice saved under
// any of them still finds its target. Two entries of one source never merge: the source itself says
// they are two things (two series "Fargo" from the same year). The same entry twice, by its key (a
// source answering two readings of one name with it, or the memory and a new answer both holding
// it), is one: it completes the one already there and nothing more.
std::vector<Candidate> merged(std::vector<Candidate> theirs, std::span<const std::string> order) {
    const auto rank = [order](const Candidate& one) {
        return static_cast<std::size_t>(std::find(order.begin(), order.end(), one.source) - order.begin());
    };

    std::stable_sort(theirs.begin(), theirs.end(),
                     [&rank](const Candidate& one, const Candidate& two) { return rank(one) < rank(two); });

    std::vector<Candidate> made;

    for (Candidate& one : theirs) {
        const std::string key = keyed(one);

        const auto again = std::find_if(made.begin(), made.end(), [&one, &key](const Candidate& each) {
            return (each.source == one.source && each.id == one.id) || std::find(each.also.begin(), each.also.end(), key) != each.also.end();
        });

        if (!one.id.empty() && again != made.end()) {
            completed(again->card, one.card);

            continue;
        }

        // Two entries of one source are two different things to that source; merging happens only
        // between sources.
        const auto twin = std::find_if(made.begin(), made.end(), [&one](const Candidate& each) {
            const auto same_source = [&one](const std::string& key) { return key.starts_with(one.source + ":"); };

            return each.source != one.source && std::none_of(each.also.begin(), each.also.end(), same_source) &&
                   alike(each, one);
        });

        if (twin == made.end()) {
            made.push_back(std::move(one));

            continue;
        }

        completed(twin->card, one.card);

        if (twin->poster.empty() && !one.poster.empty()) {
            twin->poster = one.poster;
            twin->pictured = one.source;
        }

        twin->also.push_back(keyed(one));
    }

    return made;
}

// A title in the form used for comparison (`plain`), written in UTF-8: the key under which a source
// with a local base looks titles up, so that its keys and our comparison agree.
std::string plained(std::string_view title) {
    std::string made;

    for (const char32_t one : plain(title)) talcite::utf8::encode(one, made);

    return made;
}

// A candidate the person entered by hand: what they typed (the kind, the title, the year, an album's
// artist) and nothing else, from the source `handmade_source` ("entered"), which no search asks. Its
// id comes from what was typed (FNV-1a over the kind, title, year and artist), so the same entry
// gives the same key in the match memory the next time the library is tidied.
Candidate handmade(Identity identity) {
    std::string text = std::to_string(static_cast<int>(identity.kind)) + '\n' + identity.title + '\n' +
                       (identity.years.from ? std::to_string(*identity.years.from) : std::string{}) + '\n' + identity.by;

    std::uint64_t hash = 14695981039346656037ULL;

    for (const char one : text) {
        hash ^= static_cast<unsigned char>(one);
        hash *= 1099511628211ULL;
    }

    constexpr const char* digits = "0123456789abcdef";

    std::string id;

    for (int shift = 60; shift >= 0; shift -= 4) id += digits[(hash >> shift) & 0xf];

    Candidate made;

    made.source = std::string{handmade_source};
    made.id = std::move(id);
    made.card.identity = std::move(identity);

    return made;
}

// Whether the candidate was entered by hand.
bool handmade(const Candidate& one) { return one.source == handmade_source; }

}
