#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "tal/testing.hpp"

#include "evidence.hpp"

// What speaks for a candidate of a source: the name normalized and compared, the year against the
// dates of the source with the slips people make, the length of the file against the runtime with
// the PAL speed and other cuts, and the candidates judged together with "none of them".

namespace {

using namespace std::chrono_literals;
using twa::Candidate;
using twa::Clues;
using twa::LengthFit;
using twa::NameFit;
using twa::Verdict;
using twa::YearFit;

// The year the trials take for this one.
constexpr int now = 2026;

// A film of the source named `title`, of the years `years` and the runtime `runtime`.
Candidate film(std::string title, std::vector<int> years, std::optional<std::chrono::minutes> runtime = std::nullopt, std::string original = {}) {
    Candidate made;

    made.source = "tmdb";
    made.title = std::move(title);
    made.original = std::move(original);
    made.years = std::move(years);
    made.runtime = runtime;

    return made;
}

// What the disk says: `title`, `year`, the length `length`, `edition` when the name marks a cut.
Clues clues(std::string title, std::optional<int> year = std::nullopt, std::optional<std::chrono::seconds> length = std::nullopt, bool edition = false) {
    return Clues{std::move(title), year, edition, length};
}

}

// Titles compared without case, marks, strokes, articles and punctuation, "&" as "and", roman
// numerals of parts as numbers; the part at the end of a title, none for a title that is a number.
TRIAL("Weighing: titles normalized, their parts") {
    SAME(twa::normalized("Gorączka"), std::string{"goraczka"});
    SAME(twa::normalized("Łowca androidów"), std::string{"lowca androidow"});
    SAME(twa::normalized("The Lord of the Rings: The Fellowship"), std::string{"lord of the rings the fellowship"});
    SAME(twa::normalized("Rocky II"), std::string{"rocky 2"});
    SAME(twa::normalized("Rocky 2"), std::string{"rocky 2"});
    SAME(twa::normalized("Fast & Furious"), std::string{"fast and furious"});
    SAME(twa::normalized("The"), std::string{"the"});

    SAME(twa::part_of("rocky 2"), std::optional<int>{2});
    SAME(twa::part_of("obcy 4"), std::optional<int>{4});
    SAME(twa::part_of("1917"), std::optional<int>{});
    SAME(twa::part_of("2001 a space odyssey"), std::optional<int>{});
    SAME(twa::part_of("blade runner 2049"), std::optional<int>{});
    SAME(twa::part_of("oceans 21"), std::optional<int>{});
}

// A year is from 1888 to now; another cut is marked by its words, case aside, and "Remastered" or
// "1080p" mark none.
TRIAL("Weighing: years that can be, cuts marked") {
    OUGHT(twa::plausible_year(1888, now));
    OUGHT(twa::plausible_year(now, now));
    OUGHT(!twa::plausible_year(1887, now));
    OUGHT(!twa::plausible_year(now + 1, now));
    OUGHT(!twa::plausible_year(2049, now));

    for (const char* one : {"Amadeus.1984.DC.1080p", "Blade Runner (1982) - Final Cut", "Aliens Director's Cut", "Kingdom.of.Heaven.Directors.Cut", "Leon.EXTENDED", "Apocalypse Now Redux", "Unrated"})
        OUGHT(twa::edition_marked(one));

    for (const char* one : {"Heat [1080p]", "Alien (1979) Remastered", "Cutting Edge", "DCeased", "The Director"}) OUGHT(!twa::edition_marked(one));
}

// The name: the same title strongly for, the title without its subtitle for, a near one a little,
// a far one against; another part of a series as much against as anything can be, and no part at
// all against the second; the original title and the others count as well as the title.
TRIAL("Weighing: the name against the titles of the source") {
    const auto by = [](const char* mine, Candidate theirs) { return twa::weighed(clues(mine), theirs, now); };

    SAME(by("Heat", film("Heat", {})).name_fit, NameFit::same);
    SAME(by("Heat", film("Heat", {})).by_name, 50.0);
    SAME(by("Gorączka", film("Gorączka", {})).name_fit, NameFit::same);
    SAME(by("Goraczka", film("Gorączka", {})).name_fit, NameFit::same);
    SAME(by("Heat", film("Gorączka", {}, std::nullopt, "Heat")).name_fit, NameFit::same);
    SAME(by("Diuna", film("Diuna: część pierwsza", {})).name_fit, NameFit::shortened);
    SAME(by("Diuna", film("Diuna - część pierwsza", {})).by_name, 20.0);
    SAME(by("Rocky II", film("Rocky 2", {})).name_fit, NameFit::same);
    SAME(by("Obcy 3", film("Obcy 4", {})).name_fit, NameFit::numbered);
    SAME(by("Rocky", film("Rocky 2", {})).name_fit, NameFit::numbered);
    SAME(by("Rocky 2", film("Rocky", {})).by_name, 1.0 / 50.0);
    SAME(by("Rocky 1", film("Rocky", {})).name_fit, NameFit::near);

    const twa::Weighing near = by("Wszystko wszedzie naraz", film("Wszystko wszędzie naraz", {}));
    const twa::Weighing typo = by("Wszysko wszędzie narazz", film("Wszystko wszędzie naraz", {}));
    const twa::Weighing far = by("Amadeusz", film("Gorączka", {}));

    SAME(near.name_fit, NameFit::same);
    SAME(typo.name_fit, NameFit::near);
    OUGHT(typo.by_name > 5.0 && typo.by_name < 50.0);
    SAME(far.name_fit, NameFit::far);
    OUGHT(far.by_name < 1.0);

    Candidate others = film("Gorączka", {});

    others.others = {"Heat - Gorączka"};

    SAME(by("Heat", others).name_fit, NameFit::shortened);
}

// The year against the nearest date the source knows: the same year strongly for, one off for
// (premiered elsewhere), two off a little; another century with the same last digits (1912 for
// 2012) and two neighbouring digits swapped (1986 for 1968) about even; anything else against. A
// year the file cannot have (after now, before the films) is no year, and a date of the source
// after now does not count.
TRIAL("Weighing: the year with the slips of people") {
    const auto by = [](int mine, std::vector<int> theirs) { return twa::weighed(clues("Heat", mine), film("Heat", std::move(theirs)), now); };

    SAME(by(1995, {1995}).year_fit, YearFit::same);
    SAME(by(1995, {1995}).by_year, 50.0);
    SAME(by(1996, {1995}).year_fit, YearFit::abroad);
    OUGHT(by(1996, {1995}).by_year > 2.0);
    SAME(by(1996, {1995, 1996}).year_fit, YearFit::same);
    SAME(by(1996, {1995, 1996}).year, std::optional<int>{1996});
    SAME(by(1997, {1995}).year_fit, YearFit::late);
    SAME(by(1912, {2012}).year_fit, YearFit::century);
    OUGHT(by(1912, {2012}).by_year > 0.5 && by(1912, {2012}).by_year < 2.0);
    SAME(by(1986, {1968}).year_fit, YearFit::swapped);
    SAME(by(1986, {1995}).year_fit, YearFit::other);
    SAME(by(1986, {1995}).by_year, 1.0 / 50.0);

    SAME(by(2056, {1956}).year_fit, YearFit::none);
    SAME(by(2056, {1956}).by_year, 1.0);
    SAME(by(1956, {2056}).year_fit, YearFit::none);
    SAME(by(1887, {1887}).year_fit, YearFit::none);
    SAME(twa::weighed(clues("Heat"), film("Heat", {1995}), now).year_fit, YearFit::none);
    SAME(twa::weighed(clues("Heat", 1995), film("Heat", {}), now).year_fit, YearFit::none);
    SAME(by(2026, {2026}).year_fit, YearFit::same);
    SAME(twa::weighed(clues("Heat", 2026), film("Heat", {2026}), 2025).year_fit, YearFit::none);
}

// A series named by the year one of its later seasons came out: the year speaks for it when it
// falls in its run (past its first year, up to its last or now), the series dated by its first year;
// a film of that year, a year before the run or after its end, do not; a remake of that very year
// weighs more. A series named so alone is close, not certain (any year of a run of ten as likely);
// one named by a year before it began is none.
TRIAL("Weighing: a series named by the year of a later season") {
    Candidate series = film("Nazwa", {2016});

    series.form = twa::Form::series;

    const twa::Weighing seasoned = twa::weighed(clues("Nazwa", 2020), series, now);

    SAME(seasoned.year_fit, YearFit::season);
    SAME(seasoned.year, std::optional<int>{2016});
    OUGHT(seasoned.by_year > 2.0);
    SAME(twa::weighed(clues("Nazwa", 2020), film("Nazwa", {2016}), now).year_fit, YearFit::other);
    SAME(twa::weighed(clues("Nazwa", 2016), series, now).year_fit, YearFit::same);
    SAME(twa::weighed(clues("Nazwa", 2010), series, now).year_fit, YearFit::other);
    SAME(twa::season_against(2020, {2016, 2019}, now), std::nullopt);
    OUGHT(twa::season_against(2018, {2016, 2019}, now).has_value());
    SAME(twa::season_against(2016, {2016}, now), std::nullopt);

    Candidate remake = film("Nazwa", {2022});

    remake.form = twa::Form::series;

    SAME(twa::judged(clues("Nazwa", 2022), {series, remake}, now).best, std::size_t{1});
    SAME(twa::judged(clues("Nazwa", 2020), {series}, now).verdict, Verdict::close);
    SAME(twa::judged(clues("Nazwa", 2010), {series}, now).verdict, Verdict::none);
}

// The length against the runtime: the same cut strongly for, a PAL release (4% shorter) for,
// another cut for when the name marks one and less without; a file under a fifth of the runtime
// a sample, a length far off against; none without either.
TRIAL("Weighing: the length with PAL and other cuts") {
    const auto by = [](std::chrono::seconds mine, std::chrono::minutes theirs, bool edition = false) { return twa::weighed(clues("Heat", std::nullopt, mine, edition), film("Heat", {}, theirs), now); };

    SAME(by(170min, 170min).length_fit, LengthFit::same);
    SAME(by(170min, 170min).by_length, 50.0);
    SAME(by(170min + 30s, 170min).length_fit, LengthFit::same);
    SAME(by(163min, 170min).length_fit, LengthFit::pal);
    OUGHT(by(163min, 170min).by_length > 10.0);
    SAME(by(200min, 170min, true).length_fit, LengthFit::cut);
    OUGHT(by(200min, 170min, true).by_length > by(200min, 170min).by_length);
    OUGHT(by(200min, 170min).by_length > 1.0);
    SAME(by(101min, 170min).length_fit, LengthFit::other);
    SAME(by(101min, 170min).by_length, 1.0 / 50.0);
    SAME(by(250min, 170min, true).length_fit, LengthFit::other);
    SAME(by(2min, 170min).length_fit, LengthFit::sample);
    SAME(by(2min, 170min).by_length, 1.0 / 50.0);
    SAME(by(33min, 170min).length_fit, LengthFit::sample);
    OUGHT(by(35min, 170min).length_fit != LengthFit::sample);
    SAME(by(22min, 22min).length_fit, LengthFit::same);
    SAME(by(23min, 22min).length_fit, LengthFit::same);

    SAME(twa::weighed(clues("Heat"), film("Heat", {}, 170min), now).length_fit, LengthFit::none);
    SAME(twa::weighed(clues("Heat", std::nullopt, 170min), film("Heat", {}), now).length_fit, LengthFit::none);
    SAME(twa::weighed(clues("Heat", std::nullopt, 170min), film("Heat", {}, 0min), now).length_fit, LengthFit::none);
}

// The candidates judged together: Heat of 1995 against Heat of 1986 by year and length is certain;
// by name alone two Heats are close, and one is close too; nothing like the name, or no candidates,
// none; the best one is the one the most speaks for.
TRIAL("Weighing: candidates judged with none of them") {
    const std::vector<Candidate> heats{film("Heat", {1986}, 101min), film("Heat", {1995}, 170min)};
    const twa::Judged both = twa::judged(clues("Heat", 1995, 170min), heats, now);

    SAME(both.verdict, Verdict::certain);
    SAME(both.best, std::size_t{1});
    OUGHT(both.certainty >= 0.95);
    SAME(both.certainties.size(), std::size_t{2});

    const twa::Judged by_length = twa::judged(clues("Heat", std::nullopt, 163min), heats, now);

    SAME(by_length.verdict, Verdict::certain);
    SAME(by_length.best, std::size_t{1});

    const twa::Judged by_name = twa::judged(clues("Heat"), heats, now);

    SAME(by_name.verdict, Verdict::close);

    const twa::Judged alone = twa::judged(clues("Heat"), {film("Heat", {1995})}, now);

    SAME(alone.verdict, Verdict::close);
    OUGHT(alone.certainty < 0.95);

    const twa::Judged with_year = twa::judged(clues("Heat", 1995), {film("Heat", {1995})}, now);

    SAME(with_year.verdict, Verdict::certain);

    SAME(twa::judged(clues("Amadeusz", 1984), {film("Gorączka", {1995}, 170min)}, now).verdict, Verdict::none);
    SAME(twa::judged(clues("Heat", 1995), {}, now).verdict, Verdict::none);
    SAME(twa::judged(clues("Heat", 1995), {}, now).certainties.size(), std::size_t{0});
}
