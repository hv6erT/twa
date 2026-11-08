#include "twa/match.hpp"

#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "tal/testing.hpp"

using namespace twa::shelf;

namespace {

// A local recognition as a name on disk gives it: a title and a year; its certainty does not matter
// for the score.
Recognition ours(std::string title, std::optional<int> year = std::nullopt) {
    Recognition made;

    made.identity.title = std::move(title);
    made.identity.years.from = year;

    return made;
}

// A candidate as a search in a source returns it: the title in the language, the original title and
// the year.
Candidate theirs(std::string title, std::optional<int> year, std::string id, std::string original = {}) {
    Candidate made;

    made.source = "tmdb";
    made.id = std::move(id);
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;

    if (!original.empty()) made.card.description.set(Trait::original, original);

    return made;
}

// Whether two scores are equal up to rounding.
bool near(double one, double two) { return one - two < 1e-9 && two - one < 1e-9; }

// A recognition whose film file runs for the given minutes.
Recognition running(std::string title, int minutes, std::optional<int> year = std::nullopt) {
    Recognition made = ours(std::move(title), year);

    made.runtime = std::chrono::minutes{minutes};

    return made;
}

// A candidate whose details gave its running time.
Candidate lasting(std::string title, std::optional<int> year, std::string id, int minutes) {
    Candidate made = theirs(std::move(title), year, std::move(id));

    made.card.description.set(Trait::runtime, std::chrono::minutes{minutes});

    return made;
}

// The candidates' ids in ranked order.
std::vector<std::string> order(const std::vector<Ranked>& given) {
    std::vector<std::string> made;

    for (const Ranked& one : given) made.push_back(one.candidate.id);

    return made;
}

}

TRIAL("Scoring: a matching title and year score in full and decide") {
    const std::vector<Ranked> made = ranked(ours("Heat", 1995), {theirs("Heat", 1995, "949")});

    SAME(made.size(), std::size_t{1});
    OUGHT(near(made.front().score, 1.0));
    OUGHT(decisive(made));
}

// A name without a year: the year is no evidence for or against anyone, so the title and the kind
// carry the whole score, on seven tenths of the weight. A matching title alone scores in full and
// decides when nobody else is close; a title off by a letter still decides on its own.
TRIAL("Scoring: a title without a year weighs on the title and the kind, and decides when alone") {
    const std::vector<Ranked> alone = ranked(ours("Solaris"), {theirs("Solaris", 1972, "593")});

    OUGHT(near(alone.front().score, 1.0));
    OUGHT(near(alone.front().coverage, 0.7));
    OUGHT(decisive(alone));

    // One letter off in fifteen: (0.6 · 14/15 + 0.1) / 0.7.
    const std::vector<Ranked> near_by = ranked(ours("Ziemia obiecan"), {theirs("Ziemia obiecana", 1975, "1")});

    OUGHT(near(near_by.front().score, (0.6 * 14.0 / 15.0 + 0.1) / 0.7));
    OUGHT(decisive(near_by));

    // One letter off in five is too far: (0.6 · 4/5 + 0.1) / 0.7 is below 0.85.
    OUGHT(!decisive(ranked(ours("Rejs"), {theirs("Rejsy", 1970, "2")})));

    // A remake under the same title: two equal scores, nobody leads.
    const std::vector<Ranked> remade = ranked(ours("Solaris"), {theirs("Solaris", 1972, "593"), theirs("Solaris", 2002, "2103")});

    OUGHT(!decisive(remade));
    SAME(order(remade), (std::vector<std::string>{"593", "2103"}));

    // A year on our side decides between them.
    const std::vector<Ranked> dated =
        ranked(ours("Solaris", 2002), {theirs("Solaris", 1972, "593"), theirs("Solaris", 2002, "2103")});

    SAME(order(dated), (std::vector<std::string>{"2103", "593"}));
    OUGHT(decisive(dated));
}

TRIAL("Scoring: a year off by one still decides, off by two no longer") {
    const std::vector<Ranked> close = ranked(ours("Heat", 1996), {theirs("Heat", 1995, "949")});

    OUGHT(near(close.front().score, 0.6 + 0.3 * 0.6 + 0.1));
    OUGHT(decisive(close));

    const std::vector<Ranked> far = ranked(ours("Heat", 1997), {theirs("Heat", 1995, "949")});

    OUGHT(near(far.front().score, 0.7));
    OUGHT(!decisive(far));

    // A year one too early counts the same as one too late.
    const std::vector<Ranked> early = ranked(ours("Heat", 1994), {theirs("Heat", 1995, "949")});

    OUGHT(near(early.front().score, close.front().score));
}

TRIAL("Scoring: a number in the title tells a film from its sequel") {
    const std::vector<Ranked> made = ranked(ours("Obcy", 1979), {theirs("Obcy 3", 1992, "8077"), theirs("Obcy", 1979, "348")});

    SAME(order(made), (std::vector<std::string>{"348", "8077"}));
    OUGHT(decisive(made));

    // A title similar in letters but with another number: a penalty for the number.
    const std::vector<Ranked> sequel = ranked(ours("Obcy 3"), {theirs("Obcy 4", std::nullopt, "8078")});

    OUGHT(sequel.front().score < 0.6);
}

TRIAL("Scoring: Roman numerals and digits are one number, a lone X is a word") {
    const std::vector<Ranked> rocky = ranked(ours("Rocky II", 1979), {theirs("Rocky 2", 1979, "1367")});

    OUGHT(near(rocky.front().score, 1.0));

    const std::vector<Ranked> xmen = ranked(ours("X-Men", 2000), {theirs("X-Men", 2000, "36657")});

    OUGHT(near(xmen.front().score, 1.0));

    const std::vector<Ranked> two = ranked(ours("X-Men", 2003), {theirs("X-Men 2", 2003, "36658")});

    OUGHT(two.front().score < 0.85);
}

TRIAL("Scoring: letter case, diacritics and punctuation do not matter") {
    const std::vector<Ranked> polish = ranked(ours("zazolc gesla jazn", 2001), {theirs("Zażółć gęślą jaźń!", 2001, "1")});

    OUGHT(near(polish.front().score, 1.0));

    const std::vector<Ranked> colon = ranked(ours("Mission Impossible", 1996), {theirs("Mission: Impossible", 1996, "954")});

    OUGHT(near(colon.front().score, 1.0));

    const std::vector<Ranked> signs = ranked(ours("AEROFLOT STRASSE OEUVRE", 2000), {theirs("Æroflot Straße Œuvre", 2000, "2")});

    OUGHT(near(signs.front().score, 1.0));

    const std::vector<Ranked> cyrillic = ranked(ours("СОЛЯРИС", 1972), {theirs("Солярис", 1972, "593")});

    OUGHT(near(cyrillic.front().score, 1.0));

    const std::vector<Ranked> yo = ranked(ours("ЁЛКИ", 2010), {theirs("ёлки", 2010, "3")});

    OUGHT(near(yo.front().score, 1.0));

    const std::vector<Ranked> thorn = ranked(ours("Thor", 2011), {theirs("Þór", 2011, "10195")});

    OUGHT(near(thorn.front().score, 1.0));

    // The multiplication sign and a dash from General Punctuation are spaces, as in ASCII.
    const std::vector<Ranked> times = ranked(ours("Frost Nixon", 2008), {theirs("Frost×Nixon", 2008, "11499")});

    OUGHT(near(times.front().score, 1.0));

    const std::vector<Ranked> spaced = ranked(ours("Frost Nixon", 2008), {theirs("Frost × Nixon", 2008, "11499")});

    OUGHT(near(spaced.front().score, 1.0));

    const std::vector<Ranked> dash = ranked(ours("Mission Impossible", 1996), {theirs("Mission — Impossible", 1996, "954")});

    OUGHT(near(dash.front().score, 1.0));

    // A name made on a Mac writes the accents after their letters (NFD); it compares like the
    // composed title.
    const std::vector<Ranked> apart = ranked(ours("Ame\xcc\x81lie", 2001), {theirs("Amélie", 2001, "194")});

    OUGHT(near(apart.front().score, 1.0));
    SAME(twa::shelf::plained("Ame\xcc\x81lie"), twa::shelf::plained("Amélie"));
}

TRIAL("Scoring: the distance knows insertion, deletion and substitution") {
    SAME(ranked(ours("Heat", 1995), {theirs("Heats", 1995, "1")}).front().score,
         ranked(ours("Heats", 1995), {theirs("Heat", 1995, "1")}).front().score);

    OUGHT(near(ranked(ours("Heat", 1995), {theirs("Heats", 1995, "1")}).front().score, 0.6 * 0.8 + 0.4));
    OUGHT(near(ranked(ours("Heat", 1995), {theirs("Hear", 1995, "1")}).front().score, 0.6 * 0.75 + 0.4));
}

TRIAL("Scoring: a word of digits and letters is not a number") {
    const std::vector<Ranked> made = ranked(ours("Up 3D", 2009), {theirs("Up", 2009, "14160")});

    OUGHT(near(made.front().score, 0.6 * 0.4 + 0.4));
}

TRIAL("Scoring: the candidate's original title counts the same as the translated one") {
    const std::vector<Ranked> english = ranked(ours("Heat", 1995), {theirs("Gorączka", 1995, "949", "Heat")});

    OUGHT(near(english.front().score, 1.0));

    const std::vector<Ranked> polish = ranked(ours("Gorączka", 1995), {theirs("Gorączka", 1995, "949", "Heat")});

    OUGHT(near(polish.front().score, 1.0));
}

// A candidate carrying the item's own id is the item, whatever its title says; another id, or an id
// of another database with the same value, decides nothing.
TRIAL("Scoring: the same IMDb id scores in full") {
    Recognition mine = ours("Dyrygent Film edited", 1979);

    mine.ids = {{"imdb", "tt0080681"}};

    Candidate same_id = theirs("The Conductor", 1980, "31428");

    same_id.card.description.set(Trait::ids, std::map<std::string, std::string>{{"imdb", "tt0080681"}, {"tmdb", "31428"}});

    Candidate other_id = theirs("Dyrygent", 1979, "1");

    other_id.card.description.set(Trait::ids, std::map<std::string, std::string>{{"imdb", "tt0000001"}, {"tmdb", "tt0080681"}});

    const std::vector<Ranked> made = ranked(mine, {other_id, same_id});

    SAME(made.front().candidate.id, std::string{"31428"});
    OUGHT(near(made.front().score, 1.0));
    OUGHT(made.back().score < 1.0);
}

// TMDB numbers films and series separately: a film whose NFO says tmdb 1399 is not the series with
// id 1399, however full the id match looks; the same number for a film of that number still is.
TRIAL("Scoring: the same id of another kind is another work") {
    Recognition mine = ours("Inny film", 2011);

    mine.ids = {{"tmdb", "1399"}};

    Candidate series = theirs("Game of Thrones", 2011, "1399");

    series.card.identity.kind = Kind::series;
    series.card.description.set(Trait::ids, std::map<std::string, std::string>{{"tmdb", "1399"}});

    Candidate film = theirs("Inny film", 2011, "1399");

    film.card.description.set(Trait::ids, std::map<std::string, std::string>{{"tmdb", "1399"}});

    const std::vector<Ranked> made = ranked(mine, {series, film});

    SAME(made.size(), std::size_t{2});
    OUGHT(made.front().candidate.card.identity.kind == Kind::movie);
    OUGHT(near(made.front().score, 1.0));
    OUGHT(made.back().score < 1.0);
}

// A name with both titles, as downloaded films often have, decides against a candidate that has both,
// in either order; one of the two titles alone stays far from deciding, and a single shared word
// gains nothing from the joining.
TRIAL("Scoring: a name with the original and the translated title decides") {
    const Candidate sun = theirs("Miejsce pod słońcem", 1951, "25673", "A Place in the Sun");

    OUGHT(near(ranked(ours("A place in the Sun Miejsce pod słońcem", 1951), {sun}).front().score, 1.0));
    OUGHT(near(ranked(ours("Miejsce pod słońcem A Place in the Sun", 1951), {sun}).front().score, 1.0));
    OUGHT(decisive(ranked(ours("A.place. in.the. Sun. Miejsce. pod. słońcem.", 1951), {sun})));

    OUGHT(ranked(ours("A place in the Sun Miejsce pod słońcem", 1951), {theirs("A Place in the Sun", 1951, "1")}).front().score < 0.85);
    OUGHT(ranked(ours("Sun Valley", 1951), {sun}).front().score < 0.85);
}

TRIAL("Scoring: an article costs, because we do not strip it") {
    const std::vector<Ranked> made = ranked(ours("Matrix", 1999), {theirs("The Matrix", 1999, "603")});

    OUGHT(made.front().score < 0.85);
    OUGHT(made.front().score > 0.7);
}

TRIAL("Scoring: another kind loses one tenth") {
    Candidate series = theirs("Heat", 1995, "1");

    series.card.identity.kind = Kind::series;

    const std::vector<Ranked> made = ranked(ours("Heat", 1995), {series});

    OUGHT(near(made.front().score, 0.9));
}

TRIAL("Scoring: a lead equal to the threshold decides") {
    // The same title and year, but the second candidate is of another kind: the lead is exactly one
    // tenth, and in floating point a hair less.
    Candidate series = theirs("Heat", 1995, "2");

    series.card.identity.kind = Kind::series;

    const std::vector<Ranked> made = ranked(ours("Heat", 1995), {series, theirs("Heat", 1995, "1")});

    SAME(order(made), (std::vector<std::string>{"1", "2"}));
    OUGHT(decisive(made));
}

TRIAL("Scoring: nothing and empty titles do not decide") {
    OUGHT(!decisive({}));

    // Without a title and a year only the kind is known: a tenth of the weight, too little to decide
    // however well it matches.
    const std::vector<Ranked> blank = ranked(ours(""), {theirs("", std::nullopt, "1")});

    OUGHT(near(blank.front().coverage, 0.1));
    OUGHT(!decisive(blank));
}

TRIAL("Scoring: a lead just below the threshold is not enough") {
    // A year one off (0.88) against a matching title without a year on the candidate's side (0.85):
    // a lead of 0.03.
    const std::vector<Ranked> made =
        ranked(ours("Heat", 1996), {theirs("Heat", std::nullopt, "1"), theirs("Heat", 1995, "949")});

    SAME(order(made), (std::vector<std::string>{"949", "1"}));
    OUGHT(!decisive(made));
}

TRIAL("Scoring: the identity from a candidate takes the original title and year") {
    const Identity made = adopted(theirs("Gorączka", 1995, "949", "Heat"));

    SAME(made.title, std::string{"Heat"});
    SAME(made.years.from, std::optional<int>{1995});
    OUGHT(made.kind == Kind::movie);

    SAME(adopted(theirs("Gorączka", 1995, "949")).title, std::string{"Gorączka"});

    // An empty original title means no original title.
    Candidate blank = theirs("Gorączka", 1995, "949");

    blank.card.description.set(Trait::original, std::string{});

    SAME(adopted(blank).title, std::string{"Gorączka"});

    Candidate series = theirs("Czarne lustro", 2011, "42009", "Black Mirror");

    series.card.identity.kind = Kind::series;

    OUGHT(adopted(series).kind == Kind::series);
}

// Two films under one title without a year tie on the name; the running time of the file parts
// them: the 2002 Solaris runs 99 minutes, the 1972 one 167. The fitting one scores in full on nine
// tenths of the whole weight, the other loses the running-time term.
TRIAL("Scoring: the running time parts two films under one title") {
    const std::vector<Ranked> tied =
        ranked(ours("Solaris"), {lasting("Solaris", 1972, "593", 167), lasting("Solaris", 2002, "2103", 99)});

    OUGHT(!decisive(tied));

    const std::vector<Ranked> made =
        ranked(running("Solaris", 101), {lasting("Solaris", 1972, "593", 167), lasting("Solaris", 2002, "2103", 99)});

    OUGHT(order(made) == std::vector<std::string>{"2103", "593"});
    OUGHT(near(made.front().score, 1.0));
    OUGHT(near(made.front().coverage, 0.9));
    OUGHT(near(made[1].score, 0.7 / 0.9));
    OUGHT(decisive(made));
}

// The likeness falls evenly past the tolerance (five percent, at least three minutes) and reaches
// zero at four times it.
TRIAL("Scoring: the running time within the tolerance is the same, past it the likeness falls") {
    // The second candidate always fits, so the term counts; the score of the first is the question.
    const auto first = [](int mine, int theirs_minutes) {
        const std::vector<Ranked> made =
            ranked(running("Heat", mine, 1995), {lasting("Heat", 1995, "949", theirs_minutes), lasting("Heat", 1995, "1", mine)});

        for (const Ranked& one : made)
            if (one.candidate.id == "949") return one.score;

        return -1.0;
    };

    OUGHT(near(first(170, 170), 1.0));
    OUGHT(near(first(164, 170), 1.0));
    OUGHT(near(first(170, 161), (1.0 + 0.2 * (1.0 - (9.0 - 8.05) / (3.0 * 8.05))) / 1.2));
    OUGHT(near(first(100, 170), 1.0 / 1.2));
}

// A file that fits no candidate (a longer cut, a sample) says something about itself: the running
// time then counts for nobody, and the item decides as without it. A candidate that does not know
// its running time is not judged by it either.
TRIAL("Scoring: a running time that fits nobody counts for nobody, an unknown one neither") {
    const std::vector<Ranked> longer =
        ranked(running("The Lord of the Rings", 228, 2001), {lasting("The Lord of the Rings", 2001, "120", 178)});

    OUGHT(near(longer.front().score, 1.0));
    OUGHT(near(longer.front().coverage, 1.0));
    OUGHT(decisive(longer));

    const std::vector<Ranked> unknown = ranked(running("Heat", 170, 1995), {theirs("Heat", 1995, "949")});

    OUGHT(near(unknown.front().score, 1.0));
    OUGHT(decisive(unknown));
}
