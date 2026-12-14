#include "evidence.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <iterator>
#include <numbers>
#include <string>
#include <utility>

#include "tal/text.hpp"

// `Identity` is the number of a work at a source or another site: the kind of the number (the id of
// a source, "imdb", or of a site, "filmweb") and the number as the site writes it.
namespace twa {

namespace {

// Every evidence is the ratio of how well what the disk says fits a candidate to how well it would
// fit a film at random, kept within [1/most_weight, most_weight] so that no single one (a wrong
// year in a source, say) decides alone.
constexpr double most_weight = 50.0;

// The name: the same title after `normalized`, the title without the part after its colon (or
// before it), and otherwise the likeness of the two (`likeness`, from 0 to 1) at which the name is
// neither for nor against; a part numbered differently is as far as a name gets.
constexpr double same_name = most_weight;
constexpr double shortened_name = 20.0;
constexpr double neutral_likeness = 0.5;
constexpr double near_likeness = 0.7;

// The year: how often a film named with year y comes out in each relation to the dates the source
// knows for it (the nearest of them): the same year, one year off (premiered elsewhere first), two
// off (released late), the same last two digits in another century (1912 for 2012), two
// neighbouring digits swapped (1986 for 1968). The rest is another film.
constexpr double same_year = 0.85;
constexpr double year_abroad = 0.12;
constexpr double year_late = 0.02;
constexpr double century_slip = 0.01;
constexpr double digits_swapped = 0.005;
constexpr double year_otherwise = 1.0 - same_year - year_abroad - year_late - century_slip - digits_swapped;

// The year of a series: how often a release of one of its later seasons is named with the year that
// season came out rather than the year the series began, any year of its run as likely.
constexpr double later_season_year = 0.3;

// The first year of films; no year before it, and none after this one, is a year of a film.
constexpr int first_film_year = 1888;

// The length: the file against the runtime of the source as ρ = (t − T) / T. The same cut spreads
// around 0 as the runtime is rounded and the header is read (at least a minute, at least 1%); a
// PAL release, sped up from 23.976 to 25 frames a second, around −4.1%; another cut anywhere from
// 15% shorter to 40% longer. A file under a fifth of the runtime is a trailer or a sample.
constexpr double least_spread = 0.01;
constexpr double pal_shift = 23.976 / 25.0 - 1.0;
constexpr double shortest_cut = -0.15;
constexpr double longest_cut = 0.40;
constexpr double sample_share = 0.2;

// How likely each is, without a mark of another cut in the name and with one (DC, Extended…).
constexpr std::array<double, 3> plain_causes{0.80, 0.10, 0.10};
constexpr std::array<double, 3> marked_causes{0.35, 0.05, 0.60};

// The lengths of films at random: log-normal around 100 minutes, spread 0.3 in its logarithm.
constexpr double usual_minutes = 100.0;
constexpr double usual_spread = 0.3;

// The weight of "none of them" against the candidates: a name alone, without year or length, is
// not enough to be certain.
constexpr double unknown_weight = 20.0;

// Certain at 0.95 and more; below 0.2 none of the candidates is likely enough to be offered.
constexpr double certain_share = 0.95;
constexpr double likely_share = 0.2;

// The words that open a title, which are left out.
constexpr std::array<std::string_view, 15> articles{"the", "a", "an", "der", "die", "das", "le", "la", "les", "el", "il", "lo", "gli", "de", "het"};

// The roman numerals of parts, II to XX, as numbers ("I" alone is too often a word).
constexpr std::array<std::string_view, 19> romans{"ii", "iii", "iv", "v", "vi", "vii", "viii", "ix", "x", "xi", "xii", "xiii", "xiv", "xv", "xvi", "xvii", "xviii", "xix", "xx"};

// The marks of another cut in the name of a release, in small letters: words of their own, and
// phrases with their words run together ("Director's Cut" as "directorscut").

// `value` within [1/most_weight, most_weight].
double kept(double value) { return std::clamp(value, 1.0 / most_weight, most_weight); }

// The words of `text`: runs of letters and digits, the rest dropped.
std::vector<std::string> words_of(std::string_view text) {
    std::vector<std::string> made;
    std::string word;

    for (const char one : text) {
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


// The main title of `given`, normalized (`main_part`); none without a subtitle.
std::string main_title(std::string_view given) {
    const std::string_view main = main_part(given);

    return main.empty() ? std::string{} : normalized(main);
}

// Whether the normalized titles `one` and `other` are parts of one series numbered apart: both
// numbered and differently ("alien 3", "alien 4"), or one a part from the second on and the other
// the same title without a number ("rocky 2", "rocky").
bool numbered_apart(std::string_view one, std::string_view other) {
    const std::optional<int> mine = part_of(one);
    const std::optional<int> theirs = part_of(other);
    const auto bare = [](std::string_view title) { return title.substr(0, title.rfind(' ')); };

    if (mine && theirs) return *mine != *theirs;

    if (mine && *mine >= 2) return bare(one) == other;

    if (theirs && *theirs >= 2) return bare(other) == one;

    return false;
}

// How well the name `clue` fits the title `given` of a source, and how.
std::pair<NameFit, double> name_against(std::string_view clue, std::string_view given) {
    const std::string theirs = normalized(given);

    if (clue.empty() || theirs.empty()) return {NameFit::none, 1.0};

    if (numbered_apart(clue, theirs)) return {NameFit::numbered, 1.0 / most_weight};

    if (clue == theirs) return {NameFit::same, same_name};

    const std::string main = main_title(given);

    if (!main.empty() && clue == main) return {NameFit::shortened, shortened_name};

    const double alike = likeness(clue, theirs);
    const double weight = kept(std::pow(most_weight, (alike - neutral_likeness) / (1.0 - neutral_likeness)));

    return {alike >= near_likeness ? NameFit::near : NameFit::far, weight};
}

// Whether `one` and `other` are four digits with two neighbouring ones swapped.
bool swapped(int one, int other) {
    const std::string mine = std::to_string(one);
    const std::string theirs = std::to_string(other);

    if (mine.size() != 4 || theirs.size() != 4 || mine == theirs) return false;

    for (std::size_t at = 0; at + 1 < 4; ++at) {
        std::string made = mine;

        std::swap(made[at], made[at + 1]);

        if (made == theirs) return true;
    }

    return false;
}

// How well the year `clue` fits the year `given` of the source, and how: the likelihood of the
// relation between them over the chance of a year at random.
std::pair<YearFit, double> year_against(int clue, int given, int now) {
    const double random = 1.0 / static_cast<double>(now - first_film_year + 1);
    const int apart = std::abs(clue - given);

    if (apart == 0) return {YearFit::same, kept(same_year / random)};

    if (apart == 1) return {YearFit::abroad, kept(year_abroad / 2.0 / random)};

    if (apart == 2) return {YearFit::late, kept(year_late / 2.0 / random)};

    if (apart == 100 && clue % 100 == given % 100) return {YearFit::century, kept(century_slip / random)};

    if (swapped(clue, given)) return {YearFit::swapped, kept(digits_swapped / random)};

    return {YearFit::other, kept(year_otherwise)};
}

// The density of the normal distribution of spread `spread` around `middle` at `value`.
double normal(double value, double middle, double spread) {
    const double z = (value - middle) / spread;

    return std::exp(-0.5 * z * z) / (spread * std::sqrt(2.0 * std::numbers::pi));
}

// How well a file of `length` fits the runtime `runtime`, and how; `edition` when the name marks
// another cut.
std::pair<LengthFit, double> length_against(std::chrono::seconds length, std::chrono::minutes runtime, bool edition) {
    const double t = static_cast<double>(length.count()) / 60.0;
    const auto big_t = static_cast<double>(runtime.count());

    if (t < sample_share * big_t) return {LengthFit::sample, 1.0 / most_weight};

    const double rho = (t - big_t) / big_t;
    const double spread = std::max(1.0 / big_t, least_spread);
    const std::array<double, 3>& causes = edition ? marked_causes : plain_causes;
    const std::array<double, 3> likely{causes[0] * normal(rho, 0.0, spread), causes[1] * normal(rho, pal_shift, spread),
                                       rho >= shortest_cut && rho <= longest_cut ? causes[2] / (longest_cut - shortest_cut) : 0.0};
    const double random = normal(std::log(t / usual_minutes), 0.0, usual_spread) / t;
    const double weight = kept((likely[0] + likely[1] + likely[2]) / big_t / random);
    const auto most = static_cast<std::size_t>(std::max_element(likely.begin(), likely.end()) - likely.begin());
    const LengthFit fit = weight <= 1.0 ? LengthFit::other : most == 0 ? LengthFit::same : most == 1 ? LengthFit::pal : LengthFit::cut;

    return {fit, weight};
}

}

// The likeness of `one` and `other` as the Sørensen–Dice coefficient of their pairs of letters: 1
// for the same text, 0 for texts with no pair in common.
double likeness(std::string_view one, std::string_view other) {
    if (one == other) return 1.0;

    const auto pairs = [](std::string_view text) {
        std::vector<std::string_view> made;

        for (std::size_t at = 0; at + 1 < text.size(); ++at)
            if (text[at] != ' ' && text[at + 1] != ' ') made.push_back(text.substr(at, 2));

        std::sort(made.begin(), made.end());

        return made;
    };
    const std::vector<std::string_view> mine = pairs(one);
    const std::vector<std::string_view> theirs = pairs(other);

    if (mine.empty() || theirs.empty()) return 0.0;

    std::vector<std::string_view> common;

    std::set_intersection(mine.begin(), mine.end(), theirs.begin(), theirs.end(), std::back_inserter(common));

    return 2.0 * static_cast<double>(common.size()) / static_cast<double>(mine.size() + theirs.size());
}

// `title` as titles are compared: its marks and strokes gone ("Gorączka" as "goraczka"), in small
// letters, "&" as "and", words only, a leading article left out where words follow it, the roman
// numerals II to XX as numbers, one space between the words.
std::string normalized(std::string_view title) {
    std::string text = tal::text::folded(tal::text::unmarked(title));
    std::string spaced;

    for (const char one : text) spaced += one == '&' ? std::string{" and "} : std::string(1, one);

    std::vector<std::string> words = words_of(spaced);

    if (words.size() > 1 && std::find(articles.begin(), articles.end(), words.front()) != articles.end()) words.erase(words.begin());

    std::string made;

    for (std::string& word : words) {
        if (const auto roman = std::find(romans.begin(), romans.end(), word); roman != romans.end()) word = std::to_string(roman - romans.begin() + 2);

        made += (made.empty() ? "" : " ") + word;
    }

    return made;
}

// The title `given` as it stands before its subtitle, after a colon or " - ", without the spaces
// before them; none without a subtitle.
std::string_view main_part(std::string_view given) {
    const std::size_t at = std::min(given.find(':'), given.find(" - "));

    if (at == std::string_view::npos) return {};

    std::string_view main = given.substr(0, at);

    while (!main.empty() && main.back() == ' ') main.remove_suffix(1);

    return main;
}

// The part a normalized title numbers at its end ("rocky 2"), from 1 to 20, with words before it;
// none otherwise ("1917", "2001 space odyssey").
std::optional<int> part_of(std::string_view normalized_title) {
    const std::size_t space = normalized_title.rfind(' ');

    if (space == std::string_view::npos) return std::nullopt;

    const std::string_view last = normalized_title.substr(space + 1);

    if (last.empty() || last.size() > 2 || !std::all_of(last.begin(), last.end(), [](char one) { return one >= '0' && one <= '9'; })) return std::nullopt;

    const int made = std::stoi(std::string{last});

    return made >= 1 && made <= 20 ? std::optional<int>{made} : std::nullopt;
}

// The year it is by the calendar of `clock`, in UTC.
int this_year(const tal::Port<tal::Clock>& clock) {
    const std::chrono::year_month_day day{std::chrono::floor<std::chrono::days>(clock->calendar())};

    return static_cast<int>(day.year());
}

// Whether `year` can be the year of a film on the disk `now`: from the first films to this year.
bool plausible_year(int year, int now) { return year >= first_film_year && year <= now; }

// How well the year `clue` fits the run of a series that the source dates `years` (its first year
// to its last, or to `now` when it gives one alone), past its first year: a later season named by
// the year it came out (`later_season_year`), every year of the run alike. The first year of the
// run with the weight, or none for a year outside the run or its first year.
std::optional<std::pair<int, double>> season_against(int clue, const std::vector<int>& years, int now) {
    std::vector<int> run;

    for (const int year : years)
        if (plausible_year(year, now)) run.push_back(year);

    if (run.empty()) return std::nullopt;

    const int first = *std::min_element(run.begin(), run.end());
    const int last = run.size() > 1 ? *std::max_element(run.begin(), run.end()) : now;

    if (clue <= first || clue > last) return std::nullopt;

    const double random = 1.0 / static_cast<double>(now - first_film_year + 1);

    return std::pair{first, kept(later_season_year / static_cast<double>(last - first) / random)};
}

// What speaks for and against the candidate `one` given `clues`, `now` the year: the name (and the
// other titles of the name, `also`) against each of its titles (the best one), the year against each of its dates up to now (the best one),
// for a series also against the years of its run past the first (`season_against`), the length of
// the file against its runtime.
Weighing weighed(const Clues& clues, const Candidate& one, int now) {
    Weighing made;
    std::vector<std::string> clued{normalized(clues.title)};
    std::vector<std::string_view> titles{one.title, one.original};

    for (const std::string& other : clues.also) clued.push_back(normalized(other));

    for (const std::string& other : one.others) titles.push_back(other);

    for (const std::string& clue : clued)
        for (const std::string_view title : titles) {
            const auto [fit, weight] = name_against(clue, title);

            if (fit == NameFit::none) continue;

            if (made.name_fit == NameFit::none || weight > made.by_name) {
                made.name_fit = fit;
                made.by_name = weight;
            }
        }

    if (clues.year && plausible_year(*clues.year, now)) {
        for (const int year : one.years) {
            if (!plausible_year(year, now)) continue;

            const auto [fit, weight] = year_against(*clues.year, year, now);

            if (made.year_fit == YearFit::none || weight > made.by_year) {
                made.year_fit = fit;
                made.by_year = weight;
                made.year = year;
            }
        }

        if (one.form == Form::series)
            if (const std::optional<std::pair<int, double>> run = season_against(*clues.year, one.years, now); run && (made.year_fit == YearFit::none || run->second > made.by_year)) {
                made.year_fit = YearFit::season;
                made.by_year = run->second;
                made.year = run->first;
            }
    }

    if (clues.length && one.runtime && one.runtime->count() > 0 && clues.length->count() > 0) {
        const auto [fit, weight] = length_against(*clues.length, *one.runtime, clues.edition);

        made.length_fit = fit;
        made.by_length = weight;
    }

    return made;
}

// Which of `candidates` `clues` speak for, `now` the year: each weighed, its share of all the
// weights with "none of them" among them its certainty; certain at 0.95, close from 0.2, else
// none. Without candidates, none.
Judged judged(const Clues& clues, const std::vector<Candidate>& candidates, int now) {
    Judged made;
    double total = unknown_weight;

    for (const Candidate& one : candidates) {
        made.weighings.push_back(weighed(clues, one, now));
        total += made.weighings.back().score();
    }

    for (const Weighing& one : made.weighings) made.certainties.push_back(one.score() / total);

    if (candidates.empty()) return made;

    made.best = static_cast<std::size_t>(std::max_element(made.certainties.begin(), made.certainties.end()) - made.certainties.begin());
    made.certainty = made.certainties[made.best];
    made.verdict = made.certainty >= certain_share ? Verdict::certain : made.certainty >= likely_share ? Verdict::close : Verdict::none;

    return made;
}

}
