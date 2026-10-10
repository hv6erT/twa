#include "twa/card.hpp"

#include <chrono>
#include <map>
#include <optional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "proving.hpp"

using namespace twa::shelf;

namespace {

// A film with a title and a year.
Identity movie(std::string title, int year) {
    Identity made;

    made.kind = Kind::movie;
    made.title = std::move(title);
    made.years.from = year;

    return made;
}

// A series running from one year, open or up to another.
Identity series(std::string title, int from, std::optional<int> to = {}) {
    Identity made;

    made.kind = Kind::series;
    made.title = std::move(title);
    made.years = {from, to};

    return made;
}

// An identity of the given kind with a number inside a parent.
Identity within(Kind kind, std::string title, int number, Identity parent) {
    Identity made;

    made.kind = kind;
    made.title = std::move(title);
    made.number = number;
    made.parent = std::make_shared<const Identity>(std::move(parent));

    return made;
}

// An album with a title, an artist and a year.
Identity album(std::string title, std::string by, int year) {
    Identity made;

    made.kind = Kind::album;
    made.title = std::move(title);
    made.by = std::move(by);
    made.years.from = year;

    return made;
}

// An episode with the given number in the given season of the series "Show" (2001-2004).
Identity episode(int season, int number) {
    return within(Kind::episode, "Pilot", number,
                  within(Kind::season, "Season", season, series("Show", 2001, 2004)));
}

}

// --- Table of kinds ---------------------------------------------------------------------------

// Eight rows, each checked in full: what lies in what, whose creator is part of the key, whose year
// is a range, and what NFO root it has. Tracks and books have no NFO; an empty root means "do not
// write".
TRIAL("Card: the table of kinds says what lies in what, what has a creator and what has a range of years") {
    const auto row = [](Kind kind, std::optional<Kind> parent, bool by, bool ranged,
                        std::string_view nfo) {
        const Nature& one = nature(kind);

        same(one.kind, kind);
        same(one.parent, parent);
        same(one.by, by);
        same(one.ranged, ranged);
        same(one.root, nfo);
    };

    row(Kind::movie, std::nullopt, false, false, "movie");
    row(Kind::series, std::nullopt, false, true, "tvshow");
    row(Kind::season, Kind::series, false, false, "season");
    row(Kind::episode, Kind::season, false, false, "episodedetails");
    row(Kind::album, std::nullopt, true, false, "album");
    row(Kind::track, Kind::album, false, false, "");
    row(Kind::book, Kind::cycle, true, false, "");
    row(Kind::cycle, std::nullopt, true, true, "");
}

TRIAL("Card: the mask of kinds tells eight bits apart") {
    const Kinds two = bit(Kind::movie) | bit(Kind::cycle);

    ought(has(two, Kind::movie));
    ought(has(two, Kind::cycle));
    ought(!has(two, Kind::series));
    ought(!has(two, Kind::book));
    ought(!has(Kinds{0}, Kind::movie));
}

// --- Validity of identities -------------------------------------------------------------------

TRIAL("Card: a film is a title and a year, with no creator, no range and no parent") {
    ought(valid(movie("Heat", 1995)));

    Identity titled = movie("", 1995);

    ought(!valid(titled));

    Identity made = movie("Heat", 1995);

    made.by = "Mann";

    ought(!valid(made));

    Identity ranged = movie("Heat", 1995);

    ranged.years.to = 1996;

    ought(!valid(ranged));

    Identity parented = within(Kind::movie, "Heat", 1, series("Show", 2001));

    ought(!valid(parented));
}

TRIAL("Card: a series has a range of years, open or closed, but not backward") {
    ought(valid(series("Show", 2001)));
    ought(valid(series("Show", 2001, 2004)));
    ought(!valid(series("Show", 2004, 2001)));
    ought(valid(series("Show", 2001, 2001)));

    // A missing year is missing, not zero: a year zero, a negative year and an end without a start
    // are rejected, so a negative year typed in the card window cannot pass as valid.
    Identity odd = series("Show", 2001);

    odd.years = Years{0, std::nullopt};
    ought(!valid(odd));

    odd.years = Years{-5, std::nullopt};
    ought(!valid(odd));

    odd.years = Years{std::nullopt, 2004};
    ought(!valid(odd));

    odd.years = Years{};
    ought(valid(odd));
}

TRIAL("Card: a season must be in a series, an episode in a season") {
    ought(valid(episode(1, 1)));

    Identity lone;

    lone.kind = Kind::season;
    lone.title = "Season";
    lone.number = 1;

    ought(!valid(lone));

    ought(!valid(within(Kind::season, "Season", 1, album("Album", "Band", 1999))));
    ought(!valid(within(Kind::episode, "Pilot", 1, series("Show", 2001))));
}

// A title is required where there is no number: a season and an episode are identified by their
// number in the parent, and the disk more often does not know their title than knows it. A film
// without a title is nothing.
TRIAL("Card: only what has a number may stand without a title") {
    ought(valid(within(Kind::season, "", 2, series("Show", 2001))));
    ought(valid(within(Kind::episode, "", 5, within(Kind::season, "", 2, series("Show", 2001)))));
    ought(valid(within(Kind::track, "", 3, album("Album", "Band", 1999))));
    ought(!valid(movie("", 1995)));
    ought(!valid(series("", 2001)));
    ought(!valid(album("", "Band", 1999)));
}

// Missing is missing and zero is zero: season zero is valid (specials), episode zero is not, since
// episodes count from one. A number without a parent and a parent without a number are mistakes.
TRIAL("Card: there is a number exactly when there is a parent; seasons count from zero, the rest from one") {
    Identity zero = episode(1, 0);

    ought(!valid(zero));

    Identity numbered = movie("Heat", 1995);

    numbered.number = 3;

    ought(!valid(numbered));

    Identity specials = within(Kind::season, "", 0, series("Show", 2001));

    ought(valid(specials));
    ought(valid(within(Kind::episode, "Bloopers", 1, specials)));

    Identity unnumbered = specials;

    unnumbered.number.reset();

    ought(!valid(unnumbered));

    Identity negative = specials;

    negative.number = -1;

    ought(!valid(negative));
}

TRIAL("Card: an invalid parent spoils the child") {
    Identity broken = within(Kind::season, "Season", 1, series("", 2001));

    ought(!valid(broken));
}

TRIAL("Card: an album has a creator, and a track does not repeat it") {
    ought(valid(album("Album", "Band", 1999)));
    ought(valid(album("Album", "", 1999)));
    ought(valid(within(Kind::track, "Song", 3, album("Album", "Band", 1999))));

    Identity credited = within(Kind::track, "Song", 3, album("Album", "Band", 1999));

    credited.by = "Band";

    ought(!valid(credited));
}

// Only a track has a disc number, and it counts from one; two tracks on different discs are
// different tracks, even with the same number and title.
TRIAL("Card: only a track has a disc number, counted from one, and it tells tracks apart") {
    Identity first = within(Kind::track, "Intro", 1, album("Album", "Band", 1999));
    Identity second = first;

    first.disc = 1;
    second.disc = 2;

    ought(valid(first));
    ought(!(first == second));

    Identity zero = first;

    zero.disc = 0;

    ought(!valid(zero));

    Identity whole = album("Album", "Band", 1999);

    whole.disc = 1;

    ought(!valid(whole));
}

// A book is the only kind whose parent is optional: alone or in a cycle. A volume is not a separate
// kind; it is a book with a parent and a number.
TRIAL("Card: a book stands alone or in a cycle, never in a series") {
    Identity alone;

    alone.kind = Kind::book;
    alone.title = "Dune";
    alone.by = "Herbert";
    alone.years.from = 1965;

    ought(valid(alone));

    Identity cycle;

    cycle.kind = Kind::cycle;
    cycle.title = "Dune";
    cycle.by = "Herbert";
    cycle.years = {1965, 1985};

    ought(valid(cycle));
    ought(valid(within(Kind::book, "Dune Messiah", 2, cycle)));
    ought(!valid(within(Kind::book, "Dune Messiah", 2, series("Show", 2001))));
}

// --- Equality and containment -----------------------------------------------------------------

// The parent is compared in depth, not by address: two episodes from separately loaded series are
// equal.
TRIAL("Card: identities are equal in depth, through separately built parents") {
    ought(episode(1, 1) == episode(1, 1));
    ought(!(episode(1, 1) == episode(1, 2)));
    ought(!(episode(1, 1) == episode(2, 1)));

    Identity other = within(Kind::episode, "Pilot", 1,
                            within(Kind::season, "Season", 1, series("Other", 2001, 2004)));

    ought(!(episode(1, 1) == other));

    Identity ranged = within(Kind::episode, "Pilot", 1,
                             within(Kind::season, "Season", 1, series("Show", 2001)));

    ought(!(episode(1, 1) == ranged));
    ought(movie("Heat", 1995) == movie("Heat", 1995));
    ought(!(movie("Heat", 1995) == movie("Heat", 1996)));
    ought(!(album("X", "A", 1999) == album("X", "B", 1999)));
}

TRIAL("Card: under follows the parents all the way up") {
    const Identity one = episode(2, 5);

    ought(under(series("Show", 2001, 2004), one));
    ought(under(within(Kind::season, "Season", 2, series("Show", 2001, 2004)), one));
    ought(!under(within(Kind::season, "Season", 1, series("Show", 2001, 2004)), one));
    ought(!under(series("Other", 2001, 2004), one));
    ought(!under(one, one));
    ought(!under(series("Show", 2001, 2004), movie("Heat", 1995)));
}

// --- Table of traits --------------------------------------------------------------------------

TRIAL("Card: every trait has a rule with a type, a mask and a tag") {
    same(rules().size(), std::size_t{24});

    for (const Rule& one : rules()) same(&rule(one.trait), &one);

    same(rule(Trait::plot).type, Value{std::string{}}.index());
    same(rule(Trait::runtime).type, Value{std::chrono::minutes{1}}.index());
    same(rule(Trait::aired).type, Value{std::chrono::year_month_day{}}.index());
    same(rule(Trait::genre).type, Value{std::vector<std::string>{}}.index());
    same(rule(Trait::cast).type, Value{std::vector<Actor>{}}.index());
    same(rule(Trait::ids).type, (Value{std::map<std::string, std::string>{}}.index()));
    same(rule(Trait::compilation).type, Value{true}.index());

    same(rule(Trait::plot).tag, std::string_view{"plot"});
    same(rule(Trait::rated).tag, std::string_view{"mpaa"});
    same(rule(Trait::director).tag, std::string_view{"director"});
    same(rule(Trait::writer).tag, std::string_view{"credits"});
    same(rule(Trait::language).tag, std::string_view{"originallanguage"});
    same(rule(Trait::ids).tag, std::string_view{"uniqueid"});
}

TRIAL("Card: the mask of a trait says which kinds carry it") {
    for (const Kind kind : {Kind::movie, Kind::series, Kind::season, Kind::episode, Kind::album,
                            Kind::track, Kind::book, Kind::cycle}) {
        ought(has(rule(Trait::plot).kinds, kind));
        ought(has(rule(Trait::genre).kinds, kind));
        ought(has(rule(Trait::ids).kinds, kind));
    }

    ought(has(rule(Trait::cast).kinds, Kind::movie));
    ought(has(rule(Trait::cast).kinds, Kind::episode));
    ought(!has(rule(Trait::cast).kinds, Kind::album));
    ought(!has(rule(Trait::cast).kinds, Kind::book));
    ought(has(rule(Trait::runtime).kinds, Kind::track));
    ought(!has(rule(Trait::runtime).kinds, Kind::series));
    ought(has(rule(Trait::aired).kinds, Kind::episode));
    ought(!has(rule(Trait::aired).kinds, Kind::movie));
    ought(has(rule(Trait::premiered).kinds, Kind::movie));
    ought(has(rule(Trait::premiered).kinds, Kind::album));
    ought(!has(rule(Trait::premiered).kinds, Kind::episode));
    ought(has(rule(Trait::status).kinds, Kind::cycle));
    ought(!has(rule(Trait::status).kinds, Kind::movie));
    ought(has(rule(Trait::collection).kinds, Kind::movie));
    ought(!has(rule(Trait::collection).kinds, Kind::series));
    ought(!has(rule(Trait::country).kinds, Kind::track));
    ought(has(rule(Trait::original).kinds, Kind::book));
    ought(!has(rule(Trait::original).kinds, Kind::album));
    ought(has(rule(Trait::writer).kinds, Kind::episode));
    ought(!has(rule(Trait::writer).kinds, Kind::series));
    ought(has(rule(Trait::outline).kinds, Kind::series));
    ought(!has(rule(Trait::outline).kinds, Kind::episode));
    ought(!has(rule(Trait::studio).kinds, Kind::album));
    ought(has(rule(Trait::label).kinds, Kind::album));
    ought(!has(rule(Trait::label).kinds, Kind::movie));

    for (const Trait one : {Trait::style, Trait::mood, Trait::theme, Trait::compilation}) {
        ought(has(rule(one).kinds, Kind::album));
        ought(!has(rule(one).kinds, Kind::track));
        ought(!has(rule(one).kinds, Kind::movie));
    }
}

// --- Description ------------------------------------------------------------------------------

TRIAL("Card: a description gives a trait under its type and nothing under another") {
    Description one;

    ought(one.empty());
    ought(!one.has(Trait::plot));
    ought(one.get<std::string>(Trait::plot) == nullptr);

    one.set(Trait::plot, std::string{"A heist."});

    ought(!one.empty());
    ought(one.has(Trait::plot));
    same(*one.get<std::string>(Trait::plot), std::string{"A heist."});
    ought(one.get<std::vector<std::string>>(Trait::plot) == nullptr);
    same(one.all().size(), std::size_t{1});
}

// The only place where the type is checked: a wrong type gets in neither from the form nor from the
// wire.
TRIAL("Card: a description rejects a value of the wrong type") {
    Description one;

    threw(one.set(Trait::plot, std::vector<std::string>{"x"}));
    threw(one.set(Trait::runtime, std::string{"90"}));
    threw(one.set(Trait::cast, std::vector<std::string>{"x"}));
    threw(one.set(Trait::compilation, std::string{"true"}));

    ought(one.empty());
}

TRIAL("Card: set replaces, drop removes") {
    Description one;

    one.set(Trait::genre, std::vector<std::string>{"Crime"});
    one.set(Trait::genre, std::vector<std::string>{"Drama"});

    same(one.all().size(), std::size_t{1});
    same(*one.get<std::vector<std::string>>(Trait::genre), std::vector<std::string>{"Drama"});

    one.set(Trait::runtime, std::chrono::minutes{170});
    one.drop(Trait::genre);

    ought(!one.has(Trait::genre));
    ought(one.has(Trait::runtime));

    one.drop(Trait::genre);

    same(one.all().size(), std::size_t{1});
}

// "Fill in the empty ones": what is there stays, what is missing comes in.
TRIAL("Card: += adds only the missing traits") {
    Description mine;

    mine.set(Trait::plot, std::string{"Mine"});

    Description theirs;

    theirs.set(Trait::plot, std::string{"Theirs"});
    theirs.set(Trait::rated, std::string{"R"});
    theirs.set(Trait::cast, std::vector<Actor>{{"Al Pacino", "Vincent Hanna", "pacino.jpg"}});

    mine += theirs;

    same(*mine.get<std::string>(Trait::plot), std::string{"Mine"});
    same(*mine.get<std::string>(Trait::rated), std::string{"R"});
    same(mine.get<std::vector<Actor>>(Trait::cast)->front().role, std::string{"Vincent Hanna"});
    same(mine.get<std::vector<Actor>>(Trait::cast)->front().thumb, std::string{"pacino.jpg"});
    same(mine.all().size(), std::size_t{3});
}

// The same contents set in a different order make the same description; entries lie in the order
// of traits.
TRIAL("Card: descriptions are equal by contents, a card by both halves") {
    Description left;
    Description right;

    left.set(Trait::plot, std::string{"Same"});
    left.set(Trait::rated, std::string{"R"});
    right.set(Trait::rated, std::string{"R"});
    right.set(Trait::plot, std::string{"Same"});

    ought(left == right);
    same(left.all().front().first, Trait::plot);

    right.drop(Trait::rated);
    left.drop(Trait::rated);

    ought(left == right);

    right.set(Trait::rated, std::string{"R"});

    ought(!(left == right));

    Card one{movie("Heat", 1995), left};
    Card other{movie("Heat", 1995), left};

    ought(one == other);

    other.description = right;

    ought(!(one == other));

    other.description = left;
    other.identity = movie("Heat", 1996);

    ought(!(one == other));
}

// --- Card as text ---------------------------------------------------------------------------------

// Every trait type that has text comes back from it equal: a string, minutes, a date, a
// comma-separated list, the cast one line per actor, identifiers as kind=value. A boolean has no
// text; in the window it is a yes/no choice.
TRIAL("Card as text: texted and valued are inverses for every type that has text") {
    const std::vector<std::pair<Trait, Value>> these{
        {Trait::rated, Value{std::string{"R"}}},
        {Trait::runtime, Value{std::chrono::minutes{170}}},
        {Trait::premiered, Value{std::chrono::year_month_day{std::chrono::year{1995}, std::chrono::month{12},
                                                               std::chrono::day{5}}}},
        {Trait::genre, Value{std::vector<std::string>{"Crime", "Drama"}}},
        {Trait::cast, Value{std::vector<Actor>{{"Al Pacino", "Vincent Hanna", ""}, {"Val Kilmer", "", ""}}}},
        {Trait::ids, Value{std::map<std::string, std::string>{{"imdb", "tt0113277"}, {"tmdb", "949"}}}},
    };

    for (const auto& [trait, value] : these) {
        const std::string text = texted(value);
        const std::optional<Value> back = valued(rule(trait), text);

        ought(back.has_value());
        ought(*back == value);
    }

    same(texted(Value{std::chrono::minutes{170}}), std::string{"170"});
    const std::chrono::year_month_day day{std::chrono::year{1995}, std::chrono::month{2}, std::chrono::day{3}};

    same(texted(Value{day}), std::string{"1995-02-03"});
    same(texted(Value{std::vector<std::string>{"a", "b"}}), std::string{"a, b"});
    same(texted(Value{std::vector<Actor>{{"A", "B", ""}}}), std::string{"A as B\n"});
    same(texted(Value{true}), std::string{});
}

// The text is trimmed and empty pieces drop out; bad text gives `nullopt`. An actor's thumbnail
// stays when the name matches what was there.
TRIAL("Card as text: valued trims, rejects bad text and keeps the thumbnail of a known actor") {
    ought(*valued(rule(Trait::genre), " Crime ,, Drama ") == Value{std::vector<std::string>{"Crime", "Drama"}});
    ought(*valued(rule(Trait::genre), "\tCrime\r\n,\n Drama\t") == Value{std::vector<std::string>{"Crime", "Drama"}});
    ought(!valued(rule(Trait::runtime), "12a").has_value());
    ought(!valued(rule(Trait::runtime), "-5").has_value());
    ought(!valued(rule(Trait::premiered), "1995-13-01").has_value());
    ought(!valued(rule(Trait::premiered), "1995/12/01").has_value());
    ought(!valued(rule(Trait::ids), "imdb").has_value());
    ought(!valued(rule(Trait::ids), "=tt1").has_value());
    ought(!valued(rule(Trait::compilation), "yes").has_value());

    const std::vector<Actor> known{{"Al Pacino", "Vincent Hanna", "pacino.jpg"}};
    const std::optional<Value> cast = valued(rule(Trait::cast), "Al Pacino as Hanna\nVal Kilmer", known);

    ought(cast.has_value());
    ought(*cast == Value{std::vector<Actor>{{"Al Pacino", "Hanna", "pacino.jpg"}, {"Val Kilmer", "", ""}}});
}

// Years as they stand in a folder name: an open range "2001-", a closed one "2001-2004", and without
// a range the year alone. The inverse reads all three; an empty text means no years, any other text
// gives `nullopt`.
TRIAL("Card as text: yeared and unyeared handle a year, an open range and a closed range") {
    same(yeared(Years{1995, std::nullopt}, false), std::string{"1995"});
    same(yeared(Years{2001, std::nullopt}, true), std::string{"2001-"});
    same(yeared(Years{2001, 2004}, true), std::string{"2001-2004"});
    same(yeared(Years{}, true), std::string{});

    ought(*unyeared("1995") == (Years{1995, std::nullopt}));
    ought(*unyeared(" 2001- ") == (Years{2001, std::nullopt}));
    ought(*unyeared("2001-2004") == (Years{2001, 2004}));
    ought(*unyeared("") == Years{});
    ought(!unyeared("19x5").has_value());
    ought(!unyeared("2001-20x4").has_value());
    ought(!unyeared("-2004").has_value());
    ought(!unyeared("0").has_value());
    ought(!unyeared("0000").has_value());
    ought(!unyeared("2001-0").has_value());
}
