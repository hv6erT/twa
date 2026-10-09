#include "twa/match.hpp"

#include <optional>
#include <string>
#include <vector>

#include "proving.hpp"

using namespace twa::shelf;

namespace {

// Rozpoznanie lokalne takie, jakie daje nazwa na dysku: tytuł i rok, pewność bez znaczenia dla oceny.
Recognition ours(std::string title, std::optional<int> year = std::nullopt) {
    Recognition made;

    made.identity.title = std::move(title);
    made.identity.years.from = year;

    return made;
}

// Kandydat tak, jak oddaje go szukanie w źródle: tytuł w języku, oryginalny i rok.
Candidate theirs(std::string title, std::optional<int> year, std::string id, std::string original = {}) {
    Candidate made;

    made.source = "tmdb";
    made.id = std::move(id);
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;

    if (!original.empty()) made.card.description.set(Trait::original, original);

    return made;
}

bool near(double one, double two) { return one - two < 1e-9 && two - one < 1e-9; }

std::vector<std::string> order(const std::vector<Ranked>& given) {
    std::vector<std::string> made;

    for (const Ranked& one : given) made.push_back(one.candidate.id);

    return made;
}

}

TRIAL("Ocena: zgodny tytuł i rok to całość i rozstrzygnięcie") {
    const std::vector<Ranked> made = ranked(ours("Heat", 1995), {theirs("Heat", 1995, "949")});

    same(made.size(), std::size_t{1});
    ought(near(made.front().score, 1.0));
    ought(decisive(made));
}

TRIAL("Ocena: sam tytuł bez roku rozstrzyga tylko w pojedynkę") {
    const std::vector<Ranked> alone = ranked(ours("Solaris"), {theirs("Solaris", 1972, "593")});

    ought(near(alone.front().score, 0.85));
    ought(decisive(alone));

    // Przeróbka pod tym samym tytułem: dwa równe wyniki, nikt nie prowadzi.
    const std::vector<Ranked> remade = ranked(ours("Solaris"), {theirs("Solaris", 1972, "593"), theirs("Solaris", 2002, "2103")});

    ought(!decisive(remade));
    same(order(remade), (std::vector<std::string>{"593", "2103"}));

    // Rok po naszej stronie rozstrzyga między nimi.
    const std::vector<Ranked> dated =
        ranked(ours("Solaris", 2002), {theirs("Solaris", 1972, "593"), theirs("Solaris", 2002, "2103")});

    same(order(dated), (std::vector<std::string>{"2103", "593"}));
    ought(decisive(dated));
}

TRIAL("Ocena: rok o jeden obok jeszcze rozstrzyga, o dwa już nie") {
    const std::vector<Ranked> close = ranked(ours("Heat", 1996), {theirs("Heat", 1995, "949")});

    ought(near(close.front().score, 0.6 + 0.3 * 0.6 + 0.1));
    ought(decisive(close));

    const std::vector<Ranked> far = ranked(ours("Heat", 1997), {theirs("Heat", 1995, "949")});

    ought(near(far.front().score, 0.7));
    ought(!decisive(far));

    // Rok o jeden wcześniej liczy się tak samo jak o jeden później.
    const std::vector<Ranked> early = ranked(ours("Heat", 1994), {theirs("Heat", 1995, "949")});

    ought(near(early.front().score, close.front().score));
}

TRIAL("Ocena: numer w tytule odróżnia część od kontynuacji") {
    const std::vector<Ranked> made = ranked(ours("Obcy", 1979), {theirs("Obcy 3", 1992, "8077"), theirs("Obcy", 1979, "348")});

    same(order(made), (std::vector<std::string>{"348", "8077"}));
    ought(decisive(made));

    // Tytuł podobny w literach, a numer inny: kara za numer.
    const std::vector<Ranked> sequel = ranked(ours("Obcy 3"), {theirs("Obcy 4", std::nullopt, "8078")});

    ought(sequel.front().score < 0.6);
}

TRIAL("Ocena: liczby rzymskie i cyfry to jeden numer, pojedyncze X to słowo") {
    const std::vector<Ranked> rocky = ranked(ours("Rocky II", 1979), {theirs("Rocky 2", 1979, "1367")});

    ought(near(rocky.front().score, 1.0));

    const std::vector<Ranked> xmen = ranked(ours("X-Men", 2000), {theirs("X-Men", 2000, "36657")});

    ought(near(xmen.front().score, 1.0));

    const std::vector<Ranked> two = ranked(ours("X-Men", 2003), {theirs("X-Men 2", 2003, "36658")});

    ought(two.front().score < 0.85);
}

TRIAL("Ocena: wielkość liter, polskie litery i interpunkcja nie grają roli") {
    const std::vector<Ranked> polish = ranked(ours("zazolc gesla jazn", 2001), {theirs("Zażółć gęślą jaźń!", 2001, "1")});

    ought(near(polish.front().score, 1.0));

    const std::vector<Ranked> colon = ranked(ours("Mission Impossible", 1996), {theirs("Mission: Impossible", 1996, "954")});

    ought(near(colon.front().score, 1.0));

    const std::vector<Ranked> signs = ranked(ours("AEROFLOT STRASSE OEUVRE", 2000), {theirs("Æroflot Straße Œuvre", 2000, "2")});

    ought(near(signs.front().score, 1.0));

    const std::vector<Ranked> cyrillic = ranked(ours("СОЛЯРИС", 1972), {theirs("Солярис", 1972, "593")});

    ought(near(cyrillic.front().score, 1.0));

    const std::vector<Ranked> yo = ranked(ours("ЁЛКИ", 2010), {theirs("ёлки", 2010, "3")});

    ought(near(yo.front().score, 1.0));

    const std::vector<Ranked> thorn = ranked(ours("Thor", 2011), {theirs("Þór", 2011, "10195")});

    ought(near(thorn.front().score, 1.0));

    // Znak mnożenia i myślnik z interpunkcji ogólnej to odstępy, jak ASCII.
    const std::vector<Ranked> times = ranked(ours("Frost Nixon", 2008), {theirs("Frost×Nixon", 2008, "11499")});

    ought(near(times.front().score, 1.0));

    const std::vector<Ranked> spaced = ranked(ours("Frost Nixon", 2008), {theirs("Frost × Nixon", 2008, "11499")});

    ought(near(spaced.front().score, 1.0));

    const std::vector<Ranked> dash = ranked(ours("Mission Impossible", 1996), {theirs("Mission — Impossible", 1996, "954")});

    ought(near(dash.front().score, 1.0));
}

TRIAL("Ocena: odległość zna wstawienie, usunięcie i zamianę") {
    same(ranked(ours("Heat", 1995), {theirs("Heats", 1995, "1")}).front().score,
         ranked(ours("Heats", 1995), {theirs("Heat", 1995, "1")}).front().score);

    ought(near(ranked(ours("Heat", 1995), {theirs("Heats", 1995, "1")}).front().score, 0.6 * 0.8 + 0.4));
    ought(near(ranked(ours("Heat", 1995), {theirs("Hear", 1995, "1")}).front().score, 0.6 * 0.75 + 0.4));
}

TRIAL("Ocena: słowo z cyframi i literami nie jest numerem") {
    const std::vector<Ranked> made = ranked(ours("Up 3D", 2009), {theirs("Up", 2009, "14160")});

    ought(near(made.front().score, 0.6 * 0.4 + 0.4));
}

TRIAL("Ocena: tytuł oryginalny kandydata liczy się tak samo jak przetłumaczony") {
    const std::vector<Ranked> english = ranked(ours("Heat", 1995), {theirs("Gorączka", 1995, "949", "Heat")});

    ought(near(english.front().score, 1.0));

    const std::vector<Ranked> polish = ranked(ours("Gorączka", 1995), {theirs("Gorączka", 1995, "949", "Heat")});

    ought(near(polish.front().score, 1.0));
}

TRIAL("Ocena: rodzajnik kosztuje, bo go nie zdejmujemy") {
    const std::vector<Ranked> made = ranked(ours("Matrix", 1999), {theirs("The Matrix", 1999, "603")});

    ought(made.front().score < 0.85);
    ought(made.front().score > 0.7);
}

TRIAL("Ocena: inny rodzaj traci dziesiątą część") {
    Candidate series = theirs("Heat", 1995, "1");

    series.card.identity.kind = Kind::series;

    const std::vector<Ranked> made = ranked(ours("Heat", 1995), {series});

    ought(near(made.front().score, 0.9));
}

TRIAL("Ocena: przewaga równa progowi rozstrzyga") {
    // Ten sam tytuł i rok, ale drugi kandydat innego rodzaju: przewaga to dokładnie dziesiąta część,
    // a w liczbach zmiennoprzecinkowych o włos mniej.
    Candidate series = theirs("Heat", 1995, "2");

    series.card.identity.kind = Kind::series;

    const std::vector<Ranked> made = ranked(ours("Heat", 1995), {series, theirs("Heat", 1995, "1")});

    same(order(made), (std::vector<std::string>{"1", "2"}));
    ought(decisive(made));
}

TRIAL("Ocena: pusto i puste tytuły nie rozstrzygają") {
    ought(!decisive({}));

    const std::vector<Ranked> blank = ranked(ours(""), {theirs("", std::nullopt, "1")});

    ought(near(blank.front().score, 0.3 * 0.5 + 0.1));
    ought(!decisive(blank));
}

TRIAL("Ocena: przewaga tuż pod progiem nie wystarcza") {
    // Rok o jeden obok (0,88) przeciw zgodnemu tytułowi bez roku po stronie kandydata (0,85):
    // przewaga 0,03.
    const std::vector<Ranked> made =
        ranked(ours("Heat", 1996), {theirs("Heat", std::nullopt, "1"), theirs("Heat", 1995, "949")});

    same(order(made), (std::vector<std::string>{"949", "1"}));
    ought(!decisive(made));
}

TRIAL("Ocena: tożsamość z kandydata bierze tytuł oryginalny i rok") {
    const Identity made = adopted(theirs("Gorączka", 1995, "949", "Heat"));

    same(made.title, std::string{"Heat"});
    same(made.years.from, std::optional<int>{1995});
    ought(made.kind == Kind::movie);

    same(adopted(theirs("Gorączka", 1995, "949")).title, std::string{"Gorączka"});

    // Pusty tytuł oryginalny to brak tytułu oryginalnego.
    Candidate blank = theirs("Gorączka", 1995, "949");

    blank.card.description.set(Trait::original, std::string{});

    same(adopted(blank).title, std::string{"Gorączka"});

    Candidate series = theirs("Czarne lustro", 2011, "42009", "Black Mirror");

    series.card.identity.kind = Kind::series;

    ought(adopted(series).kind == Kind::series);
}
