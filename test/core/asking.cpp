#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clock.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/executor.hpp"
#include "tal/http.hpp"
#include "tal/secrets.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "imdbsource.hpp"
#include "inquiry.hpp"
#include "options.hpp"
#include "said.hpp"
#include "sources.hpp"

// The sources of the data of films asked through a web of the trials, which answers from a script
// and keeps what it was asked: TMDB with a key of each kind and without one, Wikidata, TVmaze and
// AniList, what each makes of its answers, and the failures every source meets the same way.

namespace {

using namespace std::chrono_literals;
using twa::Candidate;
using twa::Form;
using twa::Query;

using Scripted = twa::trial::ScriptedWeb;

// The value of the header `name` of `one`, or none.
std::optional<std::string> header_of(const tal::net::Request& one, std::string_view name) {
    for (const tal::net::Header& header : one.headers)
        if (header.name == name) return header.value;

    return std::nullopt;
}

// The kind of trouble `work` ended in, or "none".
template <typename T>
std::string kind_of(tal::Loop& loop, tal::Task<T> work) {
    try {
        (void)tal::wait(loop, std::move(work));
    } catch (const tal::Trouble& why) {
        return std::string{tal::spoken(why.kind())};
    }

    return "none";
}

// The language TMDB is asked in: the one twa speaks, English while none is spoken.
std::string spoken() {
    const std::string code = twa::said::dictionary().code();

    return code.empty() ? std::string{"en-US"} : code;
}

// What TMDB says of Heat: two films found, the details of each with its runtime, the dates of its
// release and its other titles.
void script_heats(Scripted& web) {
    web.script.push_back({"/search/movie", 200,
                          R"({"results": [{"id": 949, "title": "Gorączka", "original_title": "Heat", "release_date": "1995-12-15", "poster_path": "/h.jpg"},
                                          {"id": 10652, "title": "Heat", "original_title": "Heat", "release_date": "1986-03-14"}]})"});
    web.script.push_back({"/movie/949", 200,
                          R"({"runtime": 170, "release_dates": {"results": [{"iso_3166_1": "US", "release_dates": [{"release_date": "1995-12-15T00:00:00.000Z", "type": 3}, {"release_date": "2017-09-05T00:00:00.000Z", "type": 5}]},
                                                                             {"iso_3166_1": "PL", "release_dates": [{"release_date": "1996-02-23T00:00:00.000Z", "type": 3}]}]},
                                 "alternative_titles": {"titles": [{"title": "Heat - Gorączka"}]}})"});
    web.script.push_back({"/movie/10652", 200, R"({"runtime": 101, "release_dates": {"results": []}, "alternative_titles": {"titles": []}})"});
}

}

// The value of a query and the years of dates, as the sources are asked and read.
TRIAL("Asking: queries encoded, years read from dates") {
    SAME(twa::query_encoded("Gorączka & co"), std::string{"Gor%C4%85czka%20%26%20co"});
    SAME(twa::query_encoded("a-b.c_d~e"), std::string{"a-b.c_d~e"});
    SAME(twa::years_in({"1995-12-15", "1996", "1995-01-01T00:00:00Z", "", "abc", "95"}), (std::vector<int>{1995, 1996}));
}

// TMDB with a key v3 (in the query) and a token v4 (as a bearer): the films found, the first ones
// in detail, every date of release and every title; without a key nothing is asked and it is
// refused. The check of a key asks the authentication of the API.
TRIAL("Asking: TMDB finds films with a key of each kind, refused without one") {
    tal::Loop loop;
    const auto web = std::make_shared<Scripted>();
    const auto secrets = std::make_shared<tal::MemorySecrets>();
    twa::TmdbSource tmdb{tal::Port<twa::Web>{web}, tal::Port<tal::Secrets>{secrets}};

    script_heats(*web);

    SAME(kind_of(loop, tmdb.sought(Query{Form::film, "Heat", 1995})), std::string{tal::spoken(tal::Kind::refused)});
    OUGHT(web->asked.empty());

    secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";

    const std::vector<Candidate> found = tal::wait(loop, tmdb.sought(Query{Form::film, "Heat", 1995}));

    SAME(found.size(), std::size_t{2});
    SAME(found[0].id, std::string{"949"});
    SAME(found[0].title, std::string{"Gorączka"});
    SAME(found[0].original, std::string{"Heat"});
    SAME(found[0].years, (std::vector<int>{1995, 1996}));
    SAME(found[0].runtime, std::optional<std::chrono::minutes>{170min});
    SAME(found[0].others, std::vector<std::string>{"Heat - Gorączka"});
    SAME(found[0].thumbnail, std::string{"https://image.tmdb.org/t/p/w92/h.jpg"});
    SAME(found[1].runtime, std::optional<std::chrono::minutes>{101min});
    SAME(found[1].years, std::vector<int>{1986});
    SAME(web->asked.size(), std::size_t{3});
    OUGHT(web->asked[0].url.text().find("query=Heat") != std::string::npos);
    OUGHT(web->asked[0].url.text().find("api_key=0123456789abcdef0123456789abcdef") != std::string::npos);
    OUGHT(web->asked[0].url.text().find("&year=1995") != std::string::npos);
    OUGHT(web->asked[0].url.text().find("language=" + spoken()) != std::string::npos);
    OUGHT(!header_of(web->asked[0], "Authorization"));
    SAME(header_of(web->asked[0], "User-Agent").value_or("").rfind("twa/", 0), std::size_t{0});

    web->asked.clear();
    secrets->held[std::string{twa::tmdb_secret}] = "eyJhbGciOiJIUzI1NiJ9.token";

    SAME(tal::wait(loop, tmdb.sought(Query{Form::film, "Heat", {}})).size(), std::size_t{2});
    OUGHT(web->asked[0].url.text().find("api_key") == std::string::npos);
    SAME(header_of(web->asked[0], "Authorization"), std::optional<std::string>{"Bearer eyJhbGciOiJIUzI1NiJ9.token"});

    const tal::net::Request check = twa::TmdbSource::checking("0123456789abcdef0123456789abcdef");

    SAME(check.url.text(), std::string{"https://api.themoviedb.org/3/authentication?api_key=0123456789abcdef0123456789abcdef"});
    SAME(header_of(twa::TmdbSource::checking("eyJ.token"), "Authorization"), std::optional<std::string>{"Bearer eyJ.token"});
}

// TMDB is asked of the year a name gives (of a film its release, of a series its first episode);
// when that finds nothing, of every year, as a name may give a year a year off. Without a year it
// is asked once.
TRIAL("Asking: TMDB asked of the year, then of every year") {
    tal::Loop loop;
    const auto web = std::make_shared<Scripted>();
    const auto secrets = std::make_shared<tal::MemorySecrets>();
    twa::TmdbSource tmdb{tal::Port<twa::Web>{web}, tal::Port<tal::Secrets>{secrets}};

    secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    web->script.push_back({"&year=1994", 200, R"({"results": []})"});
    web->script.push_back({"&first_air_date_year=1989", 200, R"({"results": [{"id": 790, "name": "Poirot", "original_name": "Agatha Christie's Poirot", "first_air_date": "1989-01-08"}]})"});
    script_heats(*web);

    const std::vector<Candidate> heat = tal::wait(loop, tmdb.sought(Query{Form::film, "Heat", 1994}));

    SAME(heat.size(), std::size_t{2});
    SAME(heat[0].id, std::string{"949"});
    OUGHT(web->asked[0].url.text().find("/search/movie?") != std::string::npos);
    OUGHT(web->asked[0].url.text().find("&year=1994") != std::string::npos);
    OUGHT(web->asked[1].url.text().find("/search/movie?") != std::string::npos);
    OUGHT(web->asked[1].url.text().find("year=") == std::string::npos);

    web->asked.clear();
    web->script.push_back({"/tv/790", 200, R"({"episode_run_time": [50]})"});

    const std::vector<Candidate> poirot = tal::wait(loop, tmdb.sought(Query{Form::series, "Poirot", 1989}));

    SAME(poirot.size(), std::size_t{1});
    SAME(poirot[0].title, std::string{"Poirot"});
    SAME(web->asked.size(), std::size_t{2});
    OUGHT(web->asked[0].url.text().find("/search/tv?") != std::string::npos);
    OUGHT(web->asked[0].url.text().find("&first_air_date_year=1989") != std::string::npos);
    OUGHT(web->asked[1].url.text().find("/tv/790") != std::string::npos);
}

// The posters of TMDB asked in the language twa speaks, without words and in English, and given in
// that order, each kind in TMDB's own.
TRIAL("Asking: TMDB posters in the language spoken first, then without words") {
    tal::Loop loop;
    const auto web = std::make_shared<Scripted>();
    const auto secrets = std::make_shared<tal::MemorySecrets>();
    twa::TmdbSource tmdb{tal::Port<twa::Web>{web}, tal::Port<tal::Secrets>{secrets}};
    const std::string own = spoken().substr(0, 2);

    secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    web->script.push_back({"/movie/949/images", 200,
                           R"({"posters": [{"file_path": "/de.jpg", "iso_639_1": "de"}, {"file_path": "/none.jpg", "iso_639_1": null},
                                           {"file_path": "/own.jpg", "iso_639_1": ")" + own + R"("}]})"});

    const std::vector<twa::Poster> posters = tal::wait(loop, tmdb.posters(Form::film, twa::Identity{"tmdb", "949"}));

    SAME(posters.size(), std::size_t{3});
    SAME(posters[0].language, own);
    SAME(posters[1].language, std::string{});
    SAME(posters[2].language, std::string{"de"});
    OUGHT(web->asked[0].url.text().find("include_image_language=" + own + ",null,en") != std::string::npos);
}

// W10a. The titles of a film's translations join its other titles: the English one and the one
// in the language spoken, of its own country first; a translation without a title of its own adds
// nothing, nor does a title it has already.
TRIAL("Asking: TMDB adds the English title of a film and the one in the language spoken") {
    tal::Loop loop;
    const auto web = std::make_shared<Scripted>();
    const auto secrets = std::make_shared<tal::MemorySecrets>();
    twa::TmdbSource tmdb{tal::Port<twa::Web>{web}, tal::Port<tal::Secrets>{secrets}};
    const std::string own = spoken().substr(0, 2);
    const std::string land = spoken().substr(3);

    secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    web->script.push_back({"/search/movie", 200, R"({"results": [{"id": 5, "title": "Popiół i diament", "original_title": "Popiół i diament", "release_date": "1958-10-03"}]})"});
    web->script.push_back({"/movie/5?", 200, R"({"runtime": 103, "alternative_titles": {"titles": [{"title": "Ashes and Diamonds"}]},
                                                 "translations": {"translations": [
                                                     {"iso_639_1": "en", "iso_3166_1": "GB", "data": {"title": "Ashes & Diamonds"}},
                                                     {"iso_639_1": "en", "iso_3166_1": "US", "data": {"title": "Ashes and Diamonds"}},
                                                     {"iso_639_1": "de", "iso_3166_1": "DE", "data": {"title": "Asche und Diamant"}},
                                                     {"iso_639_1": ")" + own + R"(", "iso_3166_1": "XX", "data": {"title": "Ein anderer"}},
                                                     {"iso_639_1": ")" + own + R"(", "iso_3166_1": ")" + land + R"(", "data": {"title": "Popiół i diament"}},
                                                     {"iso_639_1": "fr", "iso_3166_1": "FR", "data": {"title": ""}}]}})"});

    const std::vector<Candidate> found = tal::wait(loop, tmdb.sought(Query{Form::film, "Popiół i diament", 1958}));

    SAME(found.size(), std::size_t{1});
    SAME(found[0].others, std::vector<std::string>{"Ashes and Diamonds"});
    OUGHT(web->asked[1].url.text().find("append_to_response=release_dates,alternative_titles,translations") != std::string::npos);
}

// Every source meets the same failures the same way: 401 refused; 429 waited out as long as the
// source says, then answered; 500 broken; an answer that is no JSON malformed; the network gone
// broken.
TRIAL("Asking: refused, too many, broken, malformed, no network") {
    tal::Loop loop;
    const auto web = std::make_shared<Scripted>();
    const auto secrets = std::make_shared<tal::MemorySecrets>();
    twa::TmdbSource tmdb{tal::Port<twa::Web>{web}, tal::Port<tal::Secrets>{secrets}};

    secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    web->script.push_back({"/search/movie", 401, R"({"status_message": "Invalid API key"})"});

    SAME(kind_of(loop, tmdb.sought(Query{Form::film, "Heat", {}})), std::string{tal::spoken(tal::Kind::refused)});

    web->script = {{"/search/movie", 429, "{}", {tal::net::Header{"Retry-After", "0"}}, 1}, {"/search/movie", 200, R"({"results": []})"}};
    web->asked.clear();

    SAME(kind_of(loop, tmdb.sought(Query{Form::film, "Heat", {}})), std::string{"none"});
    SAME(web->asked.size(), std::size_t{2});

    web->script = {{"/search/movie", 429, "{}", {tal::net::Header{"Retry-After", "0"}}}};
    web->asked.clear();

    SAME(kind_of(loop, tmdb.sought(Query{Form::film, "Heat", {}})), std::string{tal::spoken(tal::Kind::broken)});
    SAME(web->asked.size(), std::size_t{4});

    web->script = {{"/search/movie", 500, "{}"}};

    SAME(kind_of(loop, tmdb.sought(Query{Form::film, "Heat", {}})), std::string{tal::spoken(tal::Kind::broken)});

    web->script = {{"/search/movie", 200, "<html>"}};

    SAME(kind_of(loop, tmdb.sought(Query{Form::film, "Heat", {}})), std::string{tal::spoken(tal::Kind::malformed)});

    web->script.clear();

    SAME(kind_of(loop, tmdb.sought(Query{Form::film, "Heat", {}})), std::string{tal::spoken(tal::Kind::broken)});
}

// Wikidata: the items its search finds, only the films (or the series) among them, each with its
// label in Polish, its title, its other names, every date of its publication and its duration in
// minutes; a duration in another unit is no runtime.
TRIAL("Asking: Wikidata finds films by their class, with their dates and duration") {
    tal::Loop loop;
    const auto web = std::make_shared<Scripted>();
    twa::WikidataSource wikidata{tal::Port<twa::Web>{web}};

    web->script.push_back({"wbsearchentities", 200, R"({"search": [{"id": "Q1"}, {"id": "Q2"}, {"id": "Q3"}]})"});
    web->script.push_back({"wbgetentities", 200, R"json({"entities": {
        "Q1": {"labels": {"pl": {"value": "Rejs"}, "en": {"value": "The Cruise"}},
               "aliases": {"pl": [{"value": "Rejs (film)"}]},
               "claims": {"P31": [{"mainsnak": {"datavalue": {"value": {"id": "Q11424"}}}}],
                          "P1476": [{"mainsnak": {"datavalue": {"value": {"text": "Rejs", "language": "pl"}}}}],
                          "P577": [{"mainsnak": {"datavalue": {"value": {"time": "+1970-12-04T00:00:00Z"}}}}, {"mainsnak": {"datavalue": {"value": {"time": "+1971-01-01T00:00:00Z"}}}}],
                          "P2047": [{"mainsnak": {"datavalue": {"value": {"amount": "+73", "unit": "http://www.wikidata.org/entity/Q7727"}}}}]}},
        "Q2": {"labels": {"pl": {"value": "Rejs"}}, "claims": {"P31": [{"mainsnak": {"datavalue": {"value": {"id": "Q5"}}}}]}},
        "Q3": {"labels": {"en": {"value": "Rejs"}},
               "claims": {"P31": [{"mainsnak": {"datavalue": {"value": {"id": "Q506240"}}}}],
                          "P2047": [{"mainsnak": {"datavalue": {"value": {"amount": "+4380", "unit": "http://www.wikidata.org/entity/Q11574"}}}}]}}}})json"});

    const std::vector<Candidate> found = tal::wait(loop, wikidata.sought(Query{Form::film, "Rejs", {}}));

    SAME(found.size(), std::size_t{2});
    SAME(found[0].id, std::string{"Q1"});
    SAME(found[0].title, std::string{"Rejs"});
    SAME(found[0].original, std::string{"Rejs"});
    SAME(found[0].others, (std::vector<std::string>{"The Cruise", "Rejs (film)"}));
    SAME(found[0].years, (std::vector<int>{1970, 1971}));
    SAME(found[0].runtime, std::optional<std::chrono::minutes>{73min});
    SAME(found[1].id, std::string{"Q3"});
    SAME(found[1].title, std::string{"Rejs"});
    OUGHT(!found[1].runtime);
    OUGHT(web->asked[1].url.text().find("ids=Q1%7CQ2%7CQ3") != std::string::npos);
    SAME(tal::wait(loop, wikidata.sought(Query{Form::series, "Rejs", {}})).size(), std::size_t{0});

    web->script = {{"wbsearchentities", 200, R"({"search": []})"}};
    web->asked.clear();

    SAME(tal::wait(loop, wikidata.sought(Query{Form::film, "Nic", {}})).size(), std::size_t{0});
    SAME(web->asked.size(), std::size_t{1});
}

// TVmaze knows series only: a film asked for asks nothing; a series found with its first date and
// the runtime of an episode (the average where the show has none of its own).
TRIAL("Asking: TVmaze finds series, never films") {
    tal::Loop loop;
    const auto web = std::make_shared<Scripted>();
    twa::TvmazeSource tvmaze{tal::Port<twa::Web>{web}};

    web->script.push_back({"/search/shows", 200, R"([{"score": 0.9, "show": {"id": 9, "name": "Poirot", "premiered": "1989-01-08", "runtime": 50, "image": {"medium": "https://x/p.jpg"}}},
                                                     {"score": 0.5, "show": {"id": 10, "name": "Poirot 2", "premiered": "2010-01-01", "runtime": null, "averageRuntime": 45}},
                                                     {"score": 0.1}])"});

    SAME(tal::wait(loop, tvmaze.sought(Query{Form::film, "Poirot", {}})).size(), std::size_t{0});
    OUGHT(web->asked.empty());

    const std::vector<Candidate> found = tal::wait(loop, tvmaze.sought(Query{Form::series, "Poirot", {}}));

    SAME(found.size(), std::size_t{2});
    SAME(found[0].form, Form::series);
    SAME(found[0].years, std::vector<int>{1989});
    SAME(found[0].runtime, std::optional<std::chrono::minutes>{50min});
    SAME(found[0].thumbnail, std::string{"https://x/p.jpg"});
    SAME(found[1].runtime, std::optional<std::chrono::minutes>{45min});
    OUGHT(web->asked[0].url.text().find("q=Poirot") != std::string::npos);
}

// AniList is asked with a POST of GraphQL, the name in its variables; a MOVIE is a film, the rest
// series, each with its titles, the year it began and its length.
TRIAL("Asking: AniList finds anime films and series by their format") {
    tal::Loop loop;
    const auto web = std::make_shared<Scripted>();
    twa::AnilistSource anilist{tal::Port<twa::Web>{web}};

    web->script.push_back({"graphql.anilist.co", 200, R"({"data": {"Page": {"media": [
        {"id": 199, "format": "MOVIE", "title": {"romaji": "Sen to Chihiro no Kamikakushi", "english": "Spirited Away", "native": "千と千尋の神隠し"}, "startDate": {"year": 2001}, "duration": 125},
        {"id": 1, "format": "TV", "title": {"romaji": "Cowboy Bebop", "english": null, "native": "カウボーイビバップ"}, "startDate": {"year": 1998}, "duration": 24}]}}})"});

    const std::vector<Candidate> films = tal::wait(loop, anilist.sought(Query{Form::film, "Spirited Away", {}}));

    SAME(films.size(), std::size_t{1});
    SAME(films[0].title, std::string{"Spirited Away"});
    SAME(films[0].original, std::string{"千と千尋の神隠し"});
    SAME(films[0].others, std::vector<std::string>{"Sen to Chihiro no Kamikakushi"});
    SAME(films[0].years, std::vector<int>{2001});
    SAME(films[0].runtime, std::optional<std::chrono::minutes>{125min});
    SAME(web->asked[0].method, std::string{"POST"});
    OUGHT(tal::text::of(web->asked[0].body).find(R"("search":"Spirited Away")") != std::string::npos);

    const std::vector<Candidate> series = tal::wait(loop, anilist.sought(Query{Form::series, "Cowboy Bebop", {}}));

    SAME(series.size(), std::size_t{1});
    SAME(series[0].title, std::string{"Cowboy Bebop"});
    SAME(series[0].runtime, std::optional<std::chrono::minutes>{24min});
}

// A pace of two requests in a window of 300 ms: the third waits for the window; a wait the source
// asked for holds the next one. A turn waited for and not taken (a request given up as it came to
// go, W8d) holds no place: the next one goes at once.
TRIAL("Asking: the pace of a source and its waits") {
    tal::Loop loop;
    twa::Pacer pace{2, 2, 300ms};
    const auto started = std::chrono::steady_clock::now();

    for (int one = 0; one < 3; ++one) {
        tal::wait(loop, pace.turn());
        OUGHT(pace.take());
        pace.finish();
    }

    OUGHT(std::chrono::steady_clock::now() - started >= 250ms);

    twa::Pacer held{1, 100, 1000ms};
    const auto before = std::chrono::steady_clock::now();

    held.hold(200ms);
    tal::wait(loop, held.turn());

    OUGHT(std::chrono::steady_clock::now() - before >= 150ms);

    twa::Pacer one_at_once{1, 100, 1000ms};
    const auto first = std::chrono::steady_clock::now();

    tal::wait(loop, one_at_once.turn());
    tal::wait(loop, one_at_once.turn());

    OUGHT(std::chrono::steady_clock::now() - first < 100ms);
    OUGHT(one_at_once.take());
    OUGHT(!one_at_once.take());
}

namespace {

// A source of the trials named `name`, which answers from `films` every question and keeps how many
// it was asked; `broken` makes it fail as a source without a network does.
class Canned : public twa::Source {
public:
    Canned(std::string name, std::vector<Candidate> films) : name_(std::move(name)), films_(std::move(films)) {}

    [[nodiscard]] std::string_view id() const override { return name_; }

    // The films of the source, every time (only for the title `answering` when that is given), the
    // titles asked kept; a trouble when it is broken.
    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query asked) override {
        ++questions;
        titles.push_back(asked.title);

        if (broken) throw tal::Trouble{tal::Kind::broken, "no network"};

        if (!answering.empty() && asked.title != answering) co_return std::vector<Candidate>{};

        co_return films_;
    }

    // The first film of the source for the number of IMDb "tt1", nothing for another.
    [[nodiscard]] tal::Task<std::vector<Candidate>> identified(Form, twa::Identity known) override {
        ++questions;

        if (broken) throw tal::Trouble{tal::Kind::broken, "no network"};

        if (known.kind != "imdb" || known.id != "tt1" || films_.empty()) co_return std::vector<Candidate>{};

        co_return std::vector<Candidate>{films_.front()};
    }

    int questions = 0;
    bool broken = false;
    std::string answering;
    std::vector<std::string> titles;

private:
    std::string name_;
    std::vector<Candidate> films_;
};

// A film of `source` numbered `id`, named `title`, of the years `years` and the runtime `runtime`.
Candidate film_of(std::string source, std::string id, std::string title, std::vector<int> years, std::optional<std::chrono::minutes> runtime = std::nullopt) {
    Candidate made;

    made.source = std::move(source);
    made.id = std::move(id);
    made.title = std::move(title);
    made.years = std::move(years);
    made.runtime = runtime;

    return made;
}

// What the disk says of a film: `title` of `year` and `length`.
twa::Clues clues_of(std::string title, std::optional<int> year = std::nullopt, std::optional<std::chrono::seconds> length = std::nullopt) { return twa::Clues{std::move(title), year, false, length}; }

}

// A candidate as the file of the answers keeps it and reads it back; what is not one is none.
TRIAL("Asking: candidates kept and read back") {
    Candidate one = film_of("tmdb", "949", "Gorączka", {1995, 1996}, 170min);

    one.original = "Heat";
    one.others = {"Heat - Gorączka"};
    one.thumbnail = "https://image.tmdb.org/t/p/w92/h.jpg";

    SAME(twa::candidate_read(twa::candidate_saved(one)), std::optional<Candidate>{one});
    SAME(twa::candidate_read(tal::json::parsed(R"({"source": "tmdb", "id": "", "title": "Heat"})")), std::optional<Candidate>{});
    SAME(twa::candidate_read(tal::json::parsed("[]")), std::optional<Candidate>{});
    SAME(twa::asked_key(Query{Form::film, "The Heat!", 1995}), std::string{"film:heat"});
    SAME(twa::asked_key(Form::series, twa::Identity{"imdb", "tt1"}), std::string{"series#imdb:tt1"});
    SAME(twa::replies_file(tal::Path{"/Filmy"}, "tmdb").text(), std::string{"/Filmy/.twa/sources/tmdb.json"});
}

// The same film of two sources is one: a title of each the same once normalized, the years a year
// apart at most; the one of the first source keeps its number and gains what the other adds.
TRIAL("Asking: the same film of two sources counts once") {
    Candidate tmdb = film_of("tmdb", "949", "Gorączka", {1995});
    Candidate wikidata = film_of("wikidata", "Q1", "Heat", {1996}, 170min);

    tmdb.original = "Heat";

    OUGHT(twa::same_film(tmdb, wikidata));
    OUGHT(!twa::same_film(tmdb, film_of("wikidata", "Q2", "Heat", {1986})));
    OUGHT(twa::same_film(tmdb, film_of("wikidata", "Q3", "Heat", {})));
    OUGHT(!twa::same_film(tmdb, film_of("wikidata", "Q4", "Amadeusz", {1995})));

    Candidate series = wikidata;

    series.form = Form::series;

    OUGHT(!twa::same_film(tmdb, series));

    const Candidate both = twa::merged(tmdb, wikidata);

    SAME(both.id, std::string{"949"});
    SAME(both.years, (std::vector<int>{1995, 1996}));
    SAME(both.runtime, std::optional<std::chrono::minutes>{170min});
    OUGHT(both.others.empty());
    SAME(both.also_at, std::vector<std::string>{"wikidata"});

    Candidate third = film_of("anilist", "7", "Heat", {1995});

    third.also_at = {"wikidata", "tvmaze"};

    SAME(twa::merged(both, third).also_at, (std::vector<std::string>{"wikidata", "anilist", "tvmaze"}));
    SAME(twa::merged(both, both).also_at, std::vector<std::string>{"wikidata"});
}

// The sources asked in their order: the first certain, the rest not asked; the first silent (no
// network), the next asked and the first named silent; candidates of two sources weighed together,
// the same film once; a number of the description settles it at once.
TRIAL("Asking: the sources in their order, the silent ones passed") {
    tal::Loop loop;
    const auto files = std::make_shared<tal::fs::Memory>();
    const auto first = std::make_shared<Canned>("tmdb", std::vector<Candidate>{film_of("tmdb", "949", "Heat", {1995}, 170min), film_of("tmdb", "10652", "Heat", {1986}, 101min)});
    const auto second = std::make_shared<Canned>("wikidata", std::vector<Candidate>{film_of("wikidata", "Q1", "Heat", {1995}, 170min)});

    tal::wait(loop, files->make(tal::Path{"/Filmy/.twa"}));

    twa::Inquiry inquiry{tal::Port<tal::fs::Files>{files}, tal::Path{"/Filmy"}, {first, second}};

    const twa::Consulted sure = tal::wait(loop, inquiry.consulted(clues_of("Heat", 1995, 170min), Form::film, {}, false));

    SAME(sure.judged.verdict, twa::Verdict::certain);
    SAME(sure.best()->id, std::string{"949"});
    SAME(sure.answered, std::vector<std::string>{"tmdb"});
    SAME(second->questions, 0);

    const twa::Consulted close = tal::wait(loop, inquiry.consulted(clues_of("Heat"), Form::film, {}, true));

    SAME(close.judged.verdict, twa::Verdict::close);
    SAME(close.answered, (std::vector<std::string>{"tmdb", "wikidata"}));
    SAME(close.candidates.size(), std::size_t{2});
    SAME(second->questions, 1);

    first->broken = true;

    const twa::Consulted passed = tal::wait(loop, inquiry.consulted(clues_of("Heat", 1995), Form::film, {}, true));

    SAME(passed.silent, std::vector<std::string>{"tmdb"});
    SAME(passed.answered, std::vector<std::string>{"wikidata"});
    SAME(passed.best()->id, std::string{"Q1"});

    first->broken = false;

    const twa::Consulted numbered = tal::wait(loop, inquiry.consulted(clues_of("Gorączka"), Form::film, {twa::Identity{"imdb", "tt1"}}, false));

    OUGHT(numbered.identified);
    SAME(numbered.judged.verdict, twa::Verdict::certain);
    SAME(numbered.best()->id, std::string{"949"});
}

// W10c. A title the source does not know is asked again by the other title of the name, at that
// source; the name weighs by the better of its two titles.
TRIAL("Asking: the other title of a name asked when the title finds nothing") {
    tal::Loop loop;
    const auto files = std::make_shared<tal::fs::Memory>();
    const auto tmdb = std::make_shared<Canned>("tmdb", std::vector<Candidate>{film_of("tmdb", "4780", "Obsession", {1976}, 98min)});

    tmdb->answering = "Obsession";
    tal::wait(loop, files->make(tal::Path{"/Filmy/.twa"}));

    twa::Inquiry inquiry{tal::Port<tal::fs::Files>{files}, tal::Path{"/Filmy"}, {tmdb}};
    twa::Clues clues = clues_of("Obsesja", 1976, 98min);

    clues.also = {"Obsession"};

    const twa::Consulted made = tal::wait(loop, inquiry.consulted(clues, Form::film, {}, false));

    SAME(tmdb->titles, (std::vector<std::string>{"Obsesja", "Obsession"}));
    OUGHT(made.best() != nullptr && made.best()->id == "4780");
    SAME(made.judged.weighings.front().name_fit, twa::NameFit::same);
}

// What was answered is kept in the library: the same question again asks no source; "again" asks;
// the answers written and read by another inquiry; a file of the answers broken or of another make
// gives none and is written anew; a file that cannot be written leaves what there was.
TRIAL("Asking: the answers kept, asked once, asked again") {
    tal::Loop loop;
    const auto files = std::make_shared<tal::fs::Memory>();
    const auto tmdb = std::make_shared<Canned>("tmdb", std::vector<Candidate>{film_of("tmdb", "949", "Heat", {1995}, 170min)});
    const tal::Path root{"/Filmy"};
    const tal::Path file = twa::replies_file(root, "tmdb");

    tal::wait(loop, files->make(root / ".twa"));

    {
        twa::Inquiry inquiry{tal::Port<tal::fs::Files>{files}, root, {tmdb}};

        (void)tal::wait(loop, inquiry.consulted(clues_of("Heat", 1995), Form::film, {}, false));
        (void)tal::wait(loop, inquiry.consulted(clues_of("Heat", 1995), Form::film, {}, false));

        SAME(tmdb->questions, 1);
        SAME(inquiry.asked("tmdb"), std::size_t{2});

        (void)tal::wait(loop, inquiry.consulted(clues_of("Heat", 1995), Form::film, {}, true));

        SAME(tmdb->questions, 2);

        tal::wait(loop, inquiry.keep());
    }

    const tal::json::Value written = tal::json::parsed(tal::text::of(tal::wait(loop, files->read(file)).value()));

    OUGHT(written.find("asked")->find("film:heat") != nullptr);
    SAME(written.find("asked")->find("film:heat")->find("asked")->string().size(), std::size_t{10});

    {
        twa::Inquiry again{tal::Port<tal::fs::Files>{files}, root, {tmdb}};
        const twa::Consulted read = tal::wait(loop, again.consulted(clues_of("Heat", 1995), Form::film, {}, false));

        SAME(tmdb->questions, 2);
        SAME(read.best()->runtime, std::optional<std::chrono::minutes>{170min});
    }

    for (const char* broken : {R"({"version": 1, "asked": {"film:heat": {"cand)", R"({"version": 9, "asked": {"film:heat": {"asked": "2026-01-01", "candidates": [{"source": "tmdb", "id": "1", "title": "Heat"}]}}})", "[]"}) {
        tal::wait(loop, files->write(file, tal::bytes(broken)));

        twa::Inquiry anew{tal::Port<tal::fs::Files>{files}, root, {tmdb}};
        const int before = tmdb->questions;

        (void)tal::wait(loop, anew.consulted(clues_of("Heat", 1995), Form::film, {}, false));

        SAME(tmdb->questions, before + 1);

        tal::wait(loop, anew.keep());

        OUGHT(tal::json::parsed(tal::text::of(tal::wait(loop, files->read(file)).value())).find("asked")->find("film:heat") != nullptr);
    }

    const tal::Bytes before = tal::wait(loop, files->read(file)).value();

    tal::wait(loop, files->remove(root / ".twa" / "sources", tal::fs::Removing{false, true}));
    tal::wait(loop, files->write(root / ".twa" / "sources", tal::bytes("a file in the way")));

    twa::Inquiry blocked{tal::Port<tal::fs::Files>{files}, root, {tmdb}};

    (void)tal::wait(loop, blocked.consulted(clues_of("Heat", 1995), Form::film, {}, false));
    tal::wait(loop, blocked.keep());

    SAME(tal::text::of(tal::wait(loop, files->read(root / ".twa" / "sources")).value()), std::string{"a file in the way"});
    OUGHT(!before.empty());
}

// What is asked of sources that give no posters, no episodes or no details is not asked of them:
// with none that gives them there are none, with no answer of one that gives them (TMDB without a
// key) its trouble.
TRIAL("Asking: what a source does not give is passed, a source that cannot answer is not") {
    tal::Loop loop;
    const auto files = std::make_shared<tal::fs::Memory>();
    const auto secrets = std::make_shared<tal::MemorySecrets>();

    tal::wait(loop, files->make(tal::Path{"/Filmy/.twa"}));

    twa::Inquiry plain{tal::Port<tal::fs::Files>{files}, tal::Path{"/Filmy"}, {std::make_shared<twa::TvmazeSource>()}};
    const std::vector<twa::Identity> known{{"tmdb", "78"}};

    OUGHT(tal::wait(loop, plain.posters(Form::film, known)).empty());
    OUGHT(!tal::wait(loop, plain.details(Form::film, known)).has_value());

    twa::Inquiry keyless{tal::Port<tal::fs::Files>{files}, tal::Path{"/Filmy"}, {std::make_shared<twa::TmdbSource>(tal::Port<twa::Web>{}, tal::Port<tal::Secrets>{secrets}), std::make_shared<twa::TvmazeSource>()}};

    THREW(tal::wait(loop, keyless.posters(Form::film, known)));
    THREW(tal::wait(loop, keyless.details(Form::film, known)));
}


namespace {

// A source of the trials that offers posters alone (as `offering` says) and counts what it is
// asked; `refusing` makes it refuse as a source without a key does (no server behind it), or as a
// server that turns the key away (`status`).
class Pictured : public twa::Source {
public:
    [[nodiscard]] std::string_view id() const override { return "pictured"; }

    [[nodiscard]] bool offers(twa::Offering what) const override { return offering && what == twa::Offering::posters; }

    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query) override { co_return std::vector<Candidate>{}; }

    // A poster, or the refusal.
    [[nodiscard]] tal::Task<std::vector<twa::Poster>> posters(Form, twa::Identity) override {
        ++posters_asked;

        if (refusing) throw tal::Trouble{tal::Kind::refused, "pictured: no key", {}, status};

        co_return std::vector<twa::Poster>{twa::Poster{"small", "large", "pl", 500, 750}};
    }

    // Backgrounds it does not offer: never to be asked.
    [[nodiscard]] tal::Task<std::vector<twa::Poster>> backdrops(Form, twa::Identity) override {
        ++backdrops_asked;

        co_return std::vector<twa::Poster>{};
    }

    bool offering = true;
    bool refusing = false;
    int status = 0;
    int posters_asked = 0;
    int backdrops_asked = 0;
};

}

// What each source offers besides finding works. A source is asked only for what it offers: its
// posters, never its backgrounds. One that refused for want of a key is asked once in an inquiry,
// its refusal standing for later questions; one a server turned away is asked every time.
TRIAL("Asking: a source asked only for what it offers, one without a key asked once") {
    OUGHT(twa::TmdbSource{}.offers(twa::Offering::posters) && twa::TmdbSource{}.offers(twa::Offering::collections) && !twa::TmdbSource{}.offers(twa::Offering::covers));
    OUGHT(twa::TvmazeSource{}.offers(twa::Offering::telecasts) && !twa::TvmazeSource{}.offers(twa::Offering::posters));
    OUGHT(!twa::WikidataSource{}.offers(twa::Offering::details) && !twa::AnilistSource{}.offers(twa::Offering::posters));
    OUGHT(twa::MusicBrainzSource{}.offers(twa::Offering::discographies) && !twa::MusicBrainzSource{}.offers(twa::Offering::covers));
    OUGHT(twa::CoverArtSource{}.offers(twa::Offering::covers) && twa::AcoustidSource{}.offers(twa::Offering::hearing));
    OUGHT(twa::ImdbSource{}.offers(twa::Offering::telecasts) && !twa::ImdbSource{}.offers(twa::Offering::posters));

    tal::Loop loop;
    const auto files = std::make_shared<tal::fs::Memory>();
    const std::vector<twa::Identity> known{{"tmdb", "78"}};

    for (const char* root : {"/Filmy/.twa", "/Seriale/.twa", "/Muzyka/.twa", "/Inne/.twa"}) tal::wait(loop, files->make(tal::Path{root}));

    const auto giving = std::make_shared<Pictured>();
    twa::Inquiry asking{tal::Port<tal::fs::Files>{files}, tal::Path{"/Filmy"}, {giving}};

    SAME(tal::wait(loop, asking.posters(Form::film, known)).size(), std::size_t{1});
    OUGHT(tal::wait(loop, asking.backdrops(Form::film, known)).empty());
    SAME(giving->posters_asked, 1);
    SAME(giving->backdrops_asked, 0);

    const auto silent = std::make_shared<Pictured>();

    silent->offering = false;

    twa::Inquiry passing{tal::Port<tal::fs::Files>{files}, tal::Path{"/Seriale"}, {silent}};

    OUGHT(tal::wait(loop, passing.posters(Form::film, known)).empty());
    SAME(silent->posters_asked, 0);

    const auto keyless = std::make_shared<Pictured>();

    keyless->refusing = true;

    twa::Inquiry refused{tal::Port<tal::fs::Files>{files}, tal::Path{"/Muzyka"}, {keyless}};

    THREW(tal::wait(loop, refused.posters(Form::film, known)));
    THREW(tal::wait(loop, refused.posters(Form::film, {{"tmdb", "79"}})));
    SAME(keyless->posters_asked, 1);

    const auto turned = std::make_shared<Pictured>();

    turned->refusing = true;
    turned->status = 401;

    twa::Inquiry away{tal::Port<tal::fs::Files>{files}, tal::Path{"/Inne"}, {turned}};

    THREW(tal::wait(loop, away.posters(Form::film, known)));
    THREW(tal::wait(loop, away.posters(Form::film, {{"tmdb", "79"}})));
    SAME(turned->posters_asked, 2);
}
