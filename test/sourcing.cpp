#include "twa/source.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "talcite/address.hpp"
#include "talcite/fs.hpp"
#include "talcite/listener.hpp"
#include "talcite/stream.hpp"
#include "talcite/loop.hpp"
#include "twa/codecs.hpp"
#include "twa/settings.hpp"

#include "tmdb/tmdb.hpp"

#include "proving.hpp"
#include "stage.hpp"

// The TMDB source on fake seams: the fetcher returns recorded answers by request target (without
// the key), and the vault keeps the key in memory. Nothing goes to the network; one trial only
// checks that `fetcher` really asks `HttpClient`, on a loopback gate.

using namespace twa::shelf;

namespace {

// An answer driven to its end on the trial's loop. The settings vault works on the loop, so a `get`
// on the loop's own thread would hang forever.
template <typename T>
T answered(talcite::Loop& loop, talcite::Promise<T> what) {
    const auto got = std::make_shared<std::optional<T>>();

    talcite::Promise<void> kept = std::move(what).then([got](T one) { *got = std::move(one); });

    ought(awaited(loop, [got] { return got->has_value(); }));

    return got->value_or(T{});
}

namespace stdfs = std::filesystem;
namespace tmdb = twa::sources::tmdb;

// A request target without api_key; the key must never get into the recordings.
std::string keyless(const std::string& target) {
    std::string made;

    std::size_t at = 0;

    while (at < target.size()) {
        const std::size_t from = target.find("api_key=", at);

        if (from == std::string::npos) {
            made += target.substr(at);

            break;
        }

        made += target.substr(at, from - at);

        const std::size_t end = target.find('&', from);

        at = end == std::string::npos ? target.size() : end + 1;
    }

    while (!made.empty() && (made.back() == '&' || made.back() == '?')) made.pop_back();

    return made;
}

// A recorded answer with a status, a body and headers.
talcite::net::Response answer(int status, const std::string& body, std::vector<talcite::net::Header> headers = {}) {
    talcite::net::Response made;

    made.status = status;
    made.body = talcite::bytes(body);
    made.headers = std::move(headers);

    return made;
}

// A fake fetcher: under each request target (without the key) a queue of answers; every request
// takes one off, and the last one stays forever. A target without a recording gets an empty search
// result. It records the requests and tracks how many are in flight at once; `holding` keeps the
// answers back until the trial releases them.
class Recorded : public Fetcher {
public:
    // The fetcher's name in diagnostics.
    [[nodiscard]] std::string_view name() const override { return "recorded"; }

    // Records the answers for a request target.
    void said(const std::string& target, std::vector<talcite::net::Response> answers) {
        const std::lock_guard<std::mutex> held{guard_};

        answers_[target] = std::move(answers);
    }

    // Answers a request from the recordings, at once or, while `holding`, only once released.
    [[nodiscard]] talcite::Promise<talcite::net::Response> get(talcite::net::Request request) override {
        talcite::net::Response got = answer(200, R"({"results": []})");

        {
            const std::lock_guard<std::mutex> held{guard_};

            requests.push_back(request);

            const auto found = answers_.find(keyless(request.url.target));

            if (found != answers_.end() && !found->second.empty()) {
                got = found->second.front();

                if (found->second.size() > 1) found->second.erase(found->second.begin());
            }

            most = std::max(most, ++flying);
        }

        if (!holding) {
            return talcite::run(talcite::io(), [this, got]() -> talcite::net::Response {
                {
                    const std::lock_guard<std::mutex> held{guard_};

                    --flying;
                }

                return got;
            });
        }

        auto [made, settle] = talcite::promised<talcite::net::Response>();

        {
            const std::lock_guard<std::mutex> held{guard_};

            parked.push_back(Parked{keyless(request.url.target), std::move(got), std::move(settle)});
        }

        return std::move(made);
    }

    // Releases the held answers: all of them, or only those under the given target.
    std::size_t released(const std::string& target = {}) {
        std::vector<Parked> now;

        {
            const std::lock_guard<std::mutex> held{guard_};

            for (auto one = parked.begin(); one != parked.end();) {
                if (!target.empty() && one->target != target) {
                    ++one;

                    continue;
                }

                now.push_back(std::move(*one));
                one = parked.erase(one);
            }

            flying -= now.size();
        }

        for (Parked& one : now) (void)one.settle.value(std::move(one.got));

        return now.size();
    }

    // How many answers are held right now.
    std::size_t parked_now() {
        const std::lock_guard<std::mutex> held{guard_};

        return parked.size();
    }

    std::vector<talcite::net::Request> requests;
    std::size_t flying = 0;
    std::size_t most = 0;
    bool holding = false;

private:
    // An answer held back, with the request target it answers and the settle of its promise.
    struct Parked {
        std::string target;
        talcite::net::Response got;
        talcite::Settle<talcite::net::Response> settle;
    };

    std::mutex guard_;
    std::map<std::string, std::vector<talcite::net::Response>> answers_;
    std::vector<Parked> parked;
};

class Kept : public Vault {
public:
    // A vault holding the given TMDB key, or none.
    explicit Kept(std::optional<std::string> key) : key(std::move(key)) {}

    // The vault's name in diagnostics.
    [[nodiscard]] std::string_view name() const override { return "kept"; }

    // The TMDB key, if the vault holds one; it counts every question.
    [[nodiscard]] talcite::Promise<std::optional<std::string>> secret(std::string name) override {
        ++asked;

        std::optional<std::string> made = name == "tmdb" ? key : std::nullopt;

        return talcite::ready(std::optional<std::string>(made));
    }

    // Keeps the new key in memory.
    [[nodiscard]] talcite::Promise<void> keep(std::string, std::string value) override {
        key = std::move(value);

        return talcite::ready();
    }

    std::optional<std::string> key;
    std::atomic<int> asked{0};
};

constexpr const char* v3 = "0123456789abcdef0123456789abcdef";
constexpr const char* token = "eyJhbGciOiJIUzI1NiJ9.eyJhdWQiOiJ0d2EifQ.c2lnbmF0dXJh";

struct Stage {
    std::shared_ptr<Recorded> web = std::make_shared<Recorded>();
    std::shared_ptr<Kept> vault;
    std::shared_ptr<Source> source;

    // A TMDB source over a fresh fake fetcher and a vault with the given key and pacing.
    explicit Stage(std::optional<std::string> key = std::string{v3}, tmdb::Setting setting = {1, 3, std::chrono::milliseconds{1}})
        : vault(std::make_shared<Kept>(std::move(key))),
          source(tmdb::source(talcite::Seam<Fetcher>{web}, talcite::Seam<Vault>{vault}, twa::codecs::json(), setting)) {}
};

const Tongue polish{"pl-PL", "en-US"};

// A film identity with a title and a year.
Identity wanted(std::string title, std::optional<int> year) {
    Identity made;

    made.kind = Kind::movie;
    made.title = std::move(title);
    made.years.from = year;

    return made;
}

// A recorded search answer: the shape from the TMDB documentation, cut down to what the source
// reads.
constexpr const char* searched = R"({
  "page": 1,
  "results": [
    {"id": 603, "title": "Matrix", "original_title": "The Matrix", "release_date": "1999-03-30",
     "overview": "Haker Neo odkrywa prawdę.", "poster_path": "/p96dm7sCMn4VYAStA6siNz30G1r.jpg",
     "original_language": "en", "genre_ids": [28, 878]},
    {"id": 604, "title": "Matrix Reaktywacja", "original_title": "The Matrix Reloaded",
     "release_date": "2003-05-15", "overview": "", "poster_path": null},
    {"title": "bez numeru"},
    {"id": null, "title": "numer pusty"},
    {"id": "609", "title": "numer napisem"},
    {"id": 605, "title": "", "original_title": "The Matrix Revolutions", "release_date": ""},
    {"id": 606, "title": "Data z ogonem", "release_date": "1999-03-30T00"},
    {"id": 607, "title": "Data z ukośnikami", "release_date": "1999/03/30"},
    {"id": 608, "title": "Data niemożliwa", "release_date": "1999-02-30", "runtime": 0}
  ],
  "total_pages": 1,
  "total_results": 4
})";

constexpr const char* nothing = R"({"page": 1, "results": [], "total_pages": 0, "total_results": 0})";

// A recorded film detail answer with the given overview and tagline and that many actors, listed in
// reverse order, plus one without a name.
std::string detailed(const std::string& overview, const std::string& tagline, int cast) {
    std::string actors;

    for (int at = cast - 1; at >= 0; --at) {
        if (!actors.empty()) actors += ",";

        actors += R"({"name": "Aktor )" + std::to_string(at) + R"(", "character": "Rola )" + std::to_string(at) +
                  R"(", "order": )" + std::to_string(at) + R"(, "profile_path": ")" + (at == 0 ? "/keanu.jpg" : "") + "\"}";
    }

    return R"({
  "id": 603, "imdb_id": "tt0133093", "title": "Matrix", "original_title": "The Matrix",
  "release_date": "1999-03-30", "runtime": 136, "overview": ")" + overview + R"(", "tagline": ")" + tagline + R"(",
  "original_language": "en",
  "genres": [{"id": 28, "name": "Akcja"}, {"id": 878, "name": "Sci-Fi"}],
  "production_countries": [{"iso_3166_1": "US", "name": "United States of America"}],
  "production_companies": [{"id": 79, "name": "Village Roadshow Pictures"}, {"id": 174, "name": "Warner Bros. Pictures"}],
  "credits": {
    "cast": [)" + actors + R"(, {"character": "Bez nazwiska", "order": -1}],
    "crew": [
      {"name": "Lana Wachowski", "job": "Director", "department": "Directing"},
      {"name": "Lilly Wachowski", "job": "Director", "department": "Directing"},
      {"name": "Lana Wachowski", "job": "Writer", "department": "Writing"},
      {"name": "Lilly Wachowski", "job": "Writer", "department": "Writing"},
      {"name": "Lana Wachowski", "job": "Screenplay", "department": "Writing"},
      {"name": "Bill Pope", "job": "Director of Photography", "department": "Camera"},
      {"job": "Director"}
    ]
  }
})";
}

const std::string search_target = "/3/search/movie?query=Matrix&include_adult=false&language=pl-PL&year=1999";
const std::string bare_target = "/3/search/movie?query=Matrix&include_adult=false&language=pl-PL";
const std::string detail_target = "/3/movie/603?language=pl-PL&append_to_response=credits";
const std::string fallback_target = "/3/movie/603?language=en-US";

// The kind of `SourceTrouble` the promise ends with, or nothing when it succeeds or fails
// otherwise.
std::optional<SourceTrouble::Why> why(auto promise) {
    try {
        (void)std::move(promise).get();
    } catch (const SourceTrouble& trouble) {
        return trouble.why();
    } catch (const std::exception&) {
        return std::nullopt;
    }

    return std::nullopt;
}

}

// --- Search --------------------------------------------------------------------------------------

// A search goes to search/movie with the title, the year and the language, the v3 key in a
// parameter; candidates have the TMDB id, the title in the language, the original title, the year,
// the overview and the full poster address (fetched only on demand). A result without an id drops
// out; an empty title is replaced by the original one; an empty date means no year.
TRIAL("TMDB: a search by title and year gives candidates") {
    Stage stage;

    stage.web->said(search_target, {answer(200, searched)});

    const std::vector<Candidate> found = stage.source->seek(wanted("Matrix", 1999), polish).get();

    same(stage.web->requests.size(), std::size_t{1});

    const talcite::net::Request& asked = stage.web->requests.front();

    ought(asked.url.secure);
    same(asked.url.host, std::string{"api.themoviedb.org"});
    same(asked.url.target, search_target + "&api_key=" + v3);
    same(asked.headers.size(), std::size_t{1});
    same(asked.headers.front().value, std::string{"application/json"});

    same(found.size(), std::size_t{6});

    const Candidate& first = found[0];

    same(first.source, std::string{"tmdb"});
    same(first.id, std::string{"603"});
    same(first.card.identity.title, std::string{"Matrix"});
    same(first.card.identity.kind, Kind::movie);
    same(first.card.identity.years.from, std::optional<int>{1999});
    same(*first.card.description.get<std::string>(Trait::original), std::string{"The Matrix"});
    same(*first.card.description.get<std::string>(Trait::plot), std::string{"Haker Neo odkrywa prawdę."});
    same(*first.card.description.get<std::string>(Trait::language), std::string{"en"});
    same(first.poster, std::string{"https://image.tmdb.org/t/p/original/p96dm7sCMn4VYAStA6siNz30G1r.jpg"});
    same((first.card.description.get<std::map<std::string, std::string>>(Trait::ids)->at("tmdb")), std::string{"603"});

    ought(!found[1].card.description.has(Trait::plot));
    same(found[1].poster, std::string{});
    same(found[2].card.identity.title, std::string{"The Matrix Revolutions"});
    ought(!found[2].card.identity.years.from.has_value());
    ought(!found[2].card.description.has(Trait::premiered));

    // A date must be exactly "YYYY-MM-DD" and real; a runtime of zero means no runtime.
    for (std::size_t at = 3; at < 6; ++at) {
        ought(!found[at].card.identity.years.from.has_value());
        ought(!found[at].card.description.has(Trait::premiered));
        ought(!found[at].card.description.has(Trait::runtime));
    }
    ought(stage.source->suits(Kind::movie));
    ought(stage.source->suits(Kind::series));
    ought(!stage.source->suits(Kind::album));
    same(stage.source->name(), std::string_view{"TMDB"});
}

// The year may not match (a premiere in another country), so when the search with the year finds
// nothing, a second search goes by the title alone. Without a year there is no second search, and
// an empty title does not ask at all.
TRIAL("TMDB: with no result for the year it searches by the title alone") {
    Stage stage;

    stage.web->said(search_target, {answer(200, nothing)});
    stage.web->said(bare_target, {answer(200, searched)});

    same(stage.source->seek(wanted("Matrix", 1999), polish).get().size(), std::size_t{6});
    same(stage.web->requests.size(), std::size_t{2});
    same(keyless(stage.web->requests[1].url.target), bare_target);

    Stage other;

    other.web->said(bare_target, {answer(200, nothing)});

    ought(other.source->seek(wanted("Matrix", std::nullopt), polish).get().empty());
    same(other.web->requests.size(), std::size_t{1});

    ought(other.source->seek(wanted("", 1999), polish).get().empty());
    same(other.web->requests.size(), std::size_t{1});
}

// An IMDb id goes to find with the external source and the language; a film from movie_results and
// a series from tv_results come with the IMDb id kept in their ids. An id of a wrong shape, or no
// IMDb id at all, asks nothing.
TRIAL("TMDB: an IMDb id finds the film through find, a malformed one asks nothing") {
    Stage stage;

    stage.web->said("/3/find/tt0080681?external_source=imdb_id&language=pl-PL",
                    {answer(200, R"({"movie_results": [{"id": 31428, "title": "Dyrygent", "original_title": "Dyrygent",
                                     "release_date": "1980-03-04"}], "tv_results": [], "person_results": []})")});

    const std::vector<Candidate> found = stage.source->identified({{"imdb", "tt0080681"}}, polish).get();

    same(found.size(), std::size_t{1});
    same(found.front().id, std::string{"31428"});
    same(found.front().card.identity.kind, Kind::movie);
    same(found.front().card.identity.years.from, std::optional<int>{1980});

    const auto* ids = found.front().card.description.get<std::map<std::string, std::string>>(Trait::ids);

    ought(ids != nullptr);
    same(ids->at("imdb"), std::string{"tt0080681"});
    same(ids->at("tmdb"), std::string{"31428"});

    const std::size_t asked = stage.web->requests.size();

    ought(stage.source->identified({{"imdb", "tt08/../x"}}, polish).get().empty());
    ought(stage.source->identified({{"tmdb", "31428"}}, polish).get().empty());
    same(stage.web->requests.size(), asked);
}

// A TMDB address names the film or the series itself, as the site shows it and as `address` writes
// it: with or without the scheme and www, in any case of the host, with the name after the number,
// a query or a fragment. Another page of the site, another host and a path without a number point
// at nothing; nothing is asked.
TRIAL("TMDB: an address of a film or a series points at it, other addresses at nothing") {
    Stage stage;

    const std::optional<std::vector<Candidate>> film = linked_by(*stage.source, "https://www.themoviedb.org/movie/949-heat", Kind::series);

    ought(film.has_value() && film->size() == 1);
    same(film->front().id, std::string{"949"});
    same(film->front().source, std::string{"tmdb"});
    same(film->front().card.identity.kind, Kind::movie);

    const std::optional<std::vector<Candidate>> show = linked_by(*stage.source, " HTTP://TheMovieDB.org/tv/1396-breaking-bad?language=pl#cast ", Kind::movie);

    ought(show.has_value() && show->size() == 1);
    same(show->front().id, std::string{"1396"});
    same(show->front().card.identity.kind, Kind::series);

    Card heat;

    heat.identity.kind = Kind::movie;
    heat.description.set(Trait::ids, std::map<std::string, std::string>{{"tmdb", "949"}});

    ought(linked_by(*stage.source, stage.source->address(heat), Kind::movie).has_value());
    same(linked_by(*stage.source, stage.source->address(heat), Kind::movie)->front().id, std::string{"949"});

    ought(!linked_by(*stage.source, "themoviedb.org/person/287-brad-pitt", Kind::movie));
    ought(!linked_by(*stage.source, "themoviedb.org/movie/heat", Kind::movie));
    ought(!linked_by(*stage.source, "themoviedb.org/movie", Kind::movie));
    ought(!linked_by(*stage.source, "https://notthemoviedb.org/movie/949", Kind::movie));
    ought(!linked_by(*stage.source, "https://themoviedb.org.example/movie/949", Kind::movie));
    ought(!linked_by(*stage.source, "https://example.org/themoviedb.org/movie/949", Kind::movie));
    ought(!linked_by(*stage.source, "Heat", Kind::movie));
    same(stage.web->requests.size(), std::size_t{0});
}

// The title is percent-encoded: spaces, reserved characters and Polish letters in UTF-8. An empty
// language is not sent at all.
TRIAL("TMDB: the title is percent-encoded") {
    Stage stage;

    (void)stage.source->seek(wanted("Szczęki & co?/1", std::nullopt), Tongue{}).get();

    same(keyless(stage.web->requests.front().url.target),
         std::string{"/3/search/movie?query=Szcz%C4%99ki%20%26%20co%3F%2F1&include_adult=false"});

    (void)stage.source->seek(wanted("A-z_0.9~", std::nullopt), Tongue{}).get();

    same(keyless(stage.web->requests.back().url.target), std::string{"/3/search/movie?query=A-z_0.9~&include_adult=false"});
}

// An access token goes in the Authorization header, not in a parameter.
TRIAL("TMDB: a token goes in a header, a v3 key in a parameter") {
    Stage stage{std::string{token}};

    stage.web->said(bare_target, {answer(200, nothing)});

    (void)stage.source->seek(wanted("Matrix", std::nullopt), polish).get();

    const talcite::net::Request& asked = stage.web->requests.front();

    same(asked.url.target, bare_target);
    same(asked.headers.size(), std::size_t{2});
    same(asked.headers[1].name, std::string{"Authorization"});
    same(asked.headers[1].value, std::string{"Bearer "} + token);
}

// --- Details -------------------------------------------------------------------------------------

// Details with the crew: titles, overview, tagline, runtime, premiere, genres, countries, studios,
// the TMDB and IMDb ids, directors and writers without repeats, the cast in TMDB's order and at
// most twenty people, an actor's picture as an address.
TRIAL("TMDB: details give a full card") {
    Stage stage;

    stage.web->said(detail_target, {answer(200, detailed("Haker Neo.", "Witaj w prawdziwym świecie.", 25))});

    const Card card = stage.source->detail(Candidate{{}, "tmdb", "603", {}}, polish).get().card;

    same(stage.web->requests.size(), std::size_t{1});
    same(card.identity.title, std::string{"Matrix"});
    same(card.identity.years.from, std::optional<int>{1999});
    same(*card.description.get<std::string>(Trait::original), std::string{"The Matrix"});
    same(*card.description.get<std::string>(Trait::plot), std::string{"Haker Neo."});
    same(*card.description.get<std::string>(Trait::tagline), std::string{"Witaj w prawdziwym świecie."});
    same(*card.description.get<std::chrono::minutes>(Trait::runtime), std::chrono::minutes{136});
    same(*card.description.get<std::chrono::year_month_day>(Trait::premiered),
         (std::chrono::year_month_day{std::chrono::year{1999}, std::chrono::month{3}, std::chrono::day{30}}));
    same(*card.description.get<std::vector<std::string>>(Trait::genre), (std::vector<std::string>{"Akcja", "Sci-Fi"}));
    same(*card.description.get<std::vector<std::string>>(Trait::country),
         (std::vector<std::string>{"United States of America"}));
    same(card.description.get<std::vector<std::string>>(Trait::studio)->size(), std::size_t{2});

    const auto& ids = *card.description.get<std::map<std::string, std::string>>(Trait::ids);

    same(ids.at("tmdb"), std::string{"603"});
    same(ids.at("imdb"), std::string{"tt0133093"});

    same(*card.description.get<std::vector<std::string>>(Trait::director),
         (std::vector<std::string>{"Lana Wachowski", "Lilly Wachowski"}));
    same(*card.description.get<std::vector<std::string>>(Trait::writer),
         (std::vector<std::string>{"Lana Wachowski", "Lilly Wachowski"}));

    const auto& cast = *card.description.get<std::vector<Actor>>(Trait::cast);

    same(cast.size(), std::size_t{20});
    same(cast.front().name, std::string{"Aktor 0"});
    same(cast.front().role, std::string{"Rola 0"});
    same(cast.front().thumb, std::string{"https://image.tmdb.org/t/p/original/keanu.jpg"});
    same(cast[1].thumb, std::string{});
    same(cast.back().name, std::string{"Aktor 19"});
}

// The details bring the poster's address as TMDB has it now, in place of the one the candidate
// came with (remembered, or approved long ago); details without a poster keep the candidate's.
TRIAL("TMDB: details give the poster's address as it is now") {
    std::string told = detailed("Haker Neo.", "Witaj.", 1);

    told.insert(told.find("\"genres\""), R"("poster_path": "/nowy.jpg",)");

    Stage stage;

    stage.web->said(detail_target, {answer(200, told)});

    Candidate old{{}, "tmdb", "603", "https://image.tmdb.org/t/p/w780/stary.jpg"};

    old.pictured = "tvmaze";

    const Candidate got = stage.source->detail(old, polish).get();

    same(got.poster, std::string{"https://image.tmdb.org/t/p/original/nowy.jpg"});
    same(got.pictured, std::string{});
    same(got.id, std::string{"603"});

    Stage bare;

    bare.web->said(detail_target, {answer(200, detailed("Haker Neo.", "Witaj.", 1))});

    same(bare.source->detail(old, polish).get().poster, std::string{"https://image.tmdb.org/t/p/w780/stary.jpg"});
}

// A film of a series of films carries the collection TMDB puts it in, which its NFO writes as the
// set; a film of no collection (null) has none.
TRIAL("TMDB: a film of a collection carries its set") {
    std::string told = detailed("Haker Neo.", "", 1);

    told.insert(told.find("\"genres\""), R"("belongs_to_collection": {"id": 2344, "name": "Matrix – kolekcja", "poster_path": null},)");

    Stage stage;

    stage.web->said(detail_target, {answer(200, told)});

    const Card card = stage.source->detail(Candidate{{}, "tmdb", "603", {}}, polish).get().card;

    same(*card.description.get<std::string>(Trait::collection), std::string{"Matrix – kolekcja"});

    std::string alone = detailed("Haker Neo.", "", 1);

    alone.insert(alone.find("\"genres\""), R"("belongs_to_collection": null,)");

    Stage single;

    single.web->said(detail_target, {answer(200, alone)});

    ought(!single.source->detail(Candidate{{}, "tmdb", "603", {}}, polish).get().card.description.has(Trait::collection));
}

// There is no overview in the language, so it comes from the fallback together with the tagline, in
// one request without the crew. When the fallback is the same or empty, there is no second request;
// an overview in the language stays as it is.
TRIAL("TMDB: overview and tagline from the fallback language") {
    Stage stage;

    stage.web->said(detail_target, {answer(200, detailed("", "", 1))});
    stage.web->said(fallback_target, {answer(200, detailed("A hacker learns the truth.", "Welcome to the real world.", 1))});

    const Card card = stage.source->detail(Candidate{{}, "tmdb", "603", {}}, polish).get().card;

    same(stage.web->requests.size(), std::size_t{2});
    same(keyless(stage.web->requests[1].url.target), fallback_target);
    same(*card.description.get<std::string>(Trait::plot), std::string{"A hacker learns the truth."});
    same(*card.description.get<std::string>(Trait::tagline), std::string{"Welcome to the real world."});
    same(card.identity.title, std::string{"Matrix"});

    Stage same_tongue;

    same_tongue.web->said("/3/movie/603?language=en-US&append_to_response=credits", {answer(200, detailed("", "", 1))});

    ought(!same_tongue.source->detail(Candidate{{}, "tmdb", "603", {}}, Tongue{"en-US", "en-US"}).get().card.description.has(Trait::plot));
    same(same_tongue.web->requests.size(), std::size_t{1});

    Stage bare;

    bare.web->said(detail_target, {answer(200, detailed("", "", 1))});

    (void)bare.source->detail(Candidate{{}, "tmdb", "603", {}}, Tongue{"pl-PL", ""}).get();
    same(bare.web->requests.size(), std::size_t{1});

    Stage half;

    half.web->said(detail_target, {answer(200, detailed("", "Polskie hasło.", 1))});
    half.web->said(fallback_target, {answer(200, detailed("A hacker.", "Welcome.", 1))});

    const Card mixed = half.source->detail(Candidate{{}, "tmdb", "603", {}}, polish).get().card;

    same(*mixed.description.get<std::string>(Trait::plot), std::string{"A hacker."});
    same(*mixed.description.get<std::string>(Trait::tagline), std::string{"Polskie hasło."});

    Stage kept;

    kept.web->said(detail_target, {answer(200, detailed("Haker.", "", 1))});
    kept.web->said(fallback_target, {answer(200, detailed("A hacker.", "Welcome.", 1))});

    const Card own = kept.source->detail(Candidate{{}, "tmdb", "603", {}}, polish).get().card;

    same(kept.web->requests.size(), std::size_t{1});
    same(*own.description.get<std::string>(Trait::plot), std::string{"Haker."});
}

// --- Series --------------------------------------------------------------------------------------

namespace {

// A series identity with a title and a year.
Identity series(std::string title, std::optional<int> year) {
    Identity made = wanted(std::move(title), year);

    made.kind = Kind::series;

    return made;
}

constexpr const char* shows = R"({
  "page": 1,
  "results": [
    {"id": 1396, "name": "Breaking Bad", "original_name": "Breaking Bad", "first_air_date": "2008-01-20",
     "overview": "Nauczyciel chemii.", "poster_path": "/ggFHVNu6YYI5L9pCfOacjizRGt.jpg", "original_language": "en"},
    {"id": 62, "name": "", "original_name": "Bez polskiego tytułu", "first_air_date": ""},
    {"name": "bez numeru"}
  ]
})";

// A recorded series detail answer with the given status, overview and last air date.
std::string show_detail(const std::string& status, const std::string& overview, const std::string& last = "2013-09-29") {
    return R"({
  "id": 1396, "name": "Breaking Bad", "original_name": "Breaking Bad", "first_air_date": "2008-01-20",
  "last_air_date": ")" + last + R"(", "status": ")" + status + R"(", "overview": ")" + overview + R"(", "tagline": "",
  "original_language": "en", "episode_run_time": [0, 47, 30],
  "genres": [{"id": 18, "name": "Dramat"}], "networks": [{"id": 174, "name": "AMC"}],
  "production_countries": [{"iso_3166_1": "US", "name": "United States of America"}],
  "external_ids": {"imdb_id": "tt0903747", "tvdb_id": 81189},
  "credits": {"cast": [{"name": "Bryan Cranston", "character": "Walter White", "order": 0}], "crew": []}
})";
}

// A recorded season answer with two numbered episodes, one numbered zero and one without a number.
std::string season_answer(const std::string& first, const std::string& first_plot, const std::string& second,
                          const std::string& second_plot = "") {
    return R"({"season_number": 1, "poster_path": "/sezon1.jpg", "episodes": [
  {"id": 62085, "episode_number": 1, "name": ")" + first + R"(", "overview": ")" + first_plot + R"(",
   "air_date": "2008-01-20", "runtime": 58,
   "crew": [{"name": "Vince Gilligan", "job": "Director", "department": "Directing"}],
   "guest_stars": [{"name": "Gość", "character": "Rola", "order": 0}]},
  {"id": 62086, "episode_number": 2, "name": ")" + second + R"(", "overview": ")" + second_plot + R"(", "air_date": ""},
  {"id": 62087, "episode_number": 0, "name": "zero"},
  {"id": 62088, "name": "bez numeru"}
]})";
}

// The Breaking Bad candidate, with the original language or without one.
Candidate breaking(std::string language = "en") {
    Candidate made;

    made.source = "tmdb";
    made.id = "1396";
    made.card.identity.kind = Kind::series;
    made.card.identity.title = "Breaking Bad";
    made.card.identity.years.from = 2008;

    if (!language.empty()) made.card.description.set(Trait::language, language);

    return made;
}

const std::string tv_search = "/3/search/tv?query=Breaking%20Bad&include_adult=false&language=pl-PL&first_air_date_year=2008";
const std::string tv_detail = "/3/tv/1396?language=pl-PL&append_to_response=credits%2Cexternal_ids";
const std::string season_pl = "/3/tv/1396/season/1?language=pl-PL";
const std::string season_en = "/3/tv/1396/season/1?language=en";

}

// A series is searched in search/tv with the year of the first air date; the candidate is a series
// with a title, an original title, a year and the original language. The search knows no year
// ranges.
TRIAL("TMDB: a series is searched in search/tv with the first air year") {
    Stage stage;

    stage.web->said(tv_search, {answer(200, shows)});

    const std::vector<Candidate> found = stage.source->seek(series("Breaking Bad", 2008), polish).get();

    same(keyless(stage.web->requests.front().url.target), tv_search);
    same(found.size(), std::size_t{2});
    same(found[0].id, std::string{"1396"});
    same(found[0].card.identity.kind, Kind::series);
    same(found[0].card.identity.title, std::string{"Breaking Bad"});
    same(found[0].card.identity.years, (Years{2008, std::nullopt}));
    same(*found[0].card.description.get<std::string>(Trait::language), std::string{"en"});
    same(found[0].poster, std::string{"https://image.tmdb.org/t/p/original/ggFHVNu6YYI5L9pCfOacjizRGt.jpg"});
    same(found[1].card.identity.title, std::string{"Bez polskiego tytułu"});
    ought(!found[1].card.identity.years.from.has_value());
}

// Series details: the status, a range of years only for an ended (or canceled) series, the episode
// runtime from the first non-zero value, the network as the studio, IMDb and TVDB from
// external_ids. A running series has only its start year. A missing overview in the language comes
// from the fallback, as with a film.
TRIAL("TMDB: series details with a year range only for an ended series") {
    Stage stage;

    stage.web->said(tv_detail, {answer(200, show_detail("Ended", "Nauczyciel chemii."))});

    const Card card = stage.source->detail(breaking(), polish).get().card;

    same(card.identity.kind, Kind::series);
    same(card.identity.years, (Years{2008, 2013}));
    same(*card.description.get<std::string>(Trait::status), std::string{"Ended"});
    same(*card.description.get<std::chrono::minutes>(Trait::runtime), std::chrono::minutes{47});
    same(*card.description.get<std::vector<std::string>>(Trait::studio), (std::vector<std::string>{"AMC"}));
    same(*card.description.get<std::vector<std::string>>(Trait::country),
         (std::vector<std::string>{"United States of America"}));

    const auto& ids = *card.description.get<std::map<std::string, std::string>>(Trait::ids);

    same(ids.at("tmdb"), std::string{"1396"});
    same(ids.at("imdb"), std::string{"tt0903747"});
    same(ids.at("tvdb"), std::string{"81189"});
    same(card.description.get<std::vector<Actor>>(Trait::cast)->front().name, std::string{"Bryan Cranston"});

    Stage canceled;

    canceled.web->said(tv_detail, {answer(200, show_detail("Canceled", "x"))});

    same(canceled.source->detail(breaking(), polish).get().card.identity.years, (Years{2008, 2013}));

    // An end before the start is crooked data, so there is no range.
    Stage crooked;

    crooked.web->said(tv_detail, {answer(200, show_detail("Ended", "x", "2007-01-01"))});

    same(crooked.source->detail(breaking(), polish).get().card.identity.years, (Years{2008, std::nullopt}));

    Stage running;

    running.web->said(tv_detail, {answer(200, show_detail("Returning Series", ""))});
    running.web->said("/3/tv/1396?language=en-US", {answer(200, show_detail("Returning Series", "A chemistry teacher."))});

    const Card open = running.source->detail(breaking(), polish).get().card;

    same(open.identity.years, (Years{2008, std::nullopt}));
    same(*open.description.get<std::string>(Trait::plot), std::string{"A chemistry teacher."});
}

// The counts of a series' seasons from the series' own object, without a language, season zero
// aside and a season without a count dropped; a film asks nothing.
TRIAL("TMDB: the counts of a series' seasons") {
    Stage stage;

    stage.web->said("/3/tv/1396", {answer(200, R"({"id": 1396, "seasons": [
      {"season_number": 0, "episode_count": 9}, {"season_number": 1, "episode_count": 7},
      {"season_number": 2, "episode_count": 13}, {"season_number": 3}]})")});

    ought(stage.source->seasons(breaking()).get() == (std::map<int, int>{{1, 7}, {2, 13}}));
    same(keyless(stage.web->requests.front().url.target), std::string{"/3/tv/1396"});

    Candidate film;

    film.source = "tmdb";
    film.id = "603";
    film.card.identity.kind = Kind::movie;

    ought(stage.source->seasons(film).get().empty());
    same(stage.web->requests.size(), std::size_t{1});
}

// Collections by the title: a search of collections, and the films of the first two found, in the
// order of their years, a film without a date last; a collection without films is left out, and a
// third one is not asked about.
TRIAL("TMDB: collections of films by the title, with their films in order") {
    Stage stage;

    stage.web->said("/3/search/collection?query=Rambo&language=pl-PL",
                    {answer(200, R"({"page": 1, "results": [{"id": 5039, "name": "Rambo - kolekcja"}, {"id": 5040, "name": "Pusta"},
                                                            {"id": 5041, "name": "Trzecia"}]})")});
    stage.web->said("/3/collection/5039?language=pl-PL", {answer(200, R"({"id": 5039, "name": "Rambo - kolekcja", "parts": [
      {"id": 7555, "title": "John Rambo", "release_date": "2008-01-24"},
      {"id": 1368, "title": "Rambo: Pierwsza krew", "original_title": "First Blood", "release_date": "1982-10-22", "poster_path": "/a.jpg"},
      {"id": 1369, "title": "Rambo II", "release_date": "1985-05-21"},
      {"id": 9999, "title": "Zapowiedziany", "release_date": ""}]})")});
    stage.web->said("/3/collection/5040?language=pl-PL", {answer(200, R"({"id": 5040, "name": "Pusta", "parts": []})")});

    const std::vector<Collection> found = stage.source->collections(wanted("Rambo", std::nullopt), polish).get();

    same(stage.web->requests.size(), std::size_t{3});
    same(found.size(), std::size_t{1});

    if (found.size() != 1) return;

    same(found.front().source, std::string{"tmdb"});
    same(found.front().id, std::string{"5039"});
    same(found.front().name, std::string{"Rambo - kolekcja"});
    same(found.front().films.size(), std::size_t{4});
    same(found.front().films[0].id, std::string{"1368"});
    same(found.front().films[0].card.identity.kind, Kind::movie);
    same(*found.front().films[0].card.description.get<std::string>(Trait::original), std::string{"First Blood"});
    same(found.front().films[0].poster, std::string{"https://image.tmdb.org/t/p/original/a.jpg"});
    same(found.front().films[1].id, std::string{"1369"});
    same(found.front().films[2].id, std::string{"7555"});
    same(found.front().films[3].id, std::string{"9999"});

    ought(stage.source->collections(wanted("", std::nullopt), polish).get().empty());
    same(stage.web->requests.size(), std::size_t{3});
}

// An answer from a live recording (Breaking Bad, cut down to the fields we read): TMDB no longer
// fills episode_run_time, so the episode runtime comes from the last aired episode, and without it
// from the next one. The rest of the card is as in the trial above, but from the real shape of the
// answer.
TRIAL("TMDB: a series from a live recording takes the runtime from the last episode") {
    Stage stage;

    stage.web->said(tv_detail, {answer(200, R"json({"id": 1396, "name": "Breaking Bad", "original_name": "Breaking Bad", "original_language": "en", "overview": "Głównym bohaterem jest Walter White, nauczyciel chemii mieszkający w Nowym Meksyku wraz z żoną oraz nastoletnim synem ci", "tagline": "", "first_air_date": "2008-01-20", "last_air_date": "2013-09-29", "status": "Ended", "episode_run_time": [], "last_episode_to_air": {"air_date": "2013-09-29", "episode_number": 16, "season_number": 5, "runtime": 56}, "next_episode_to_air": null, "genres": [{"id": 18, "name": "Dramat"}, {"id": 80, "name": "Kryminał"}], "networks": [{"id": 174, "name": "AMC"}], "production_countries": [{"iso_3166_1": "US", "name": "United States of America"}], "external_ids": {"imdb_id": "tt0903747", "tvdb_id": 81189}, "credits": {"cast": [{"name": "Bryan Cranston", "character": "Walter White", "order": 0}, {"name": "Aaron Paul", "character": "Jesse Pinkman", "order": 1}]}})json")});

    const Card card = stage.source->detail(breaking(), polish).get().card;

    same(card.identity.title, std::string{"Breaking Bad"});
    same(card.identity.years, (Years{2008, 2013}));
    same(*card.description.get<std::chrono::minutes>(Trait::runtime), std::chrono::minutes{56});
    same(*card.description.get<std::vector<std::string>>(Trait::studio), (std::vector<std::string>{"AMC"}));
    using Ids = std::map<std::string, std::string>;

    same(card.description.get<Ids>(Trait::ids)->at("imdb"), std::string{"tt0903747"});
    same(card.description.get<std::vector<Actor>>(Trait::cast)->front().name, std::string{"Bryan Cranston"});

    Stage upcoming;

    upcoming.web->said(tv_detail, {answer(200, R"json({"id": 1396, "name": "Nowy", "first_air_date": "2027-01-01",
        "status": "In Production", "episode_run_time": [], "last_episode_to_air": null,
        "next_episode_to_air": {"runtime": 42}})json")});

    same(*upcoming.source->detail(breaking(), polish).get().card.description.get<std::chrono::minutes>(Trait::runtime),
         std::chrono::minutes{42});

    // A runtime from episode_run_time, when present, wins over the last episode's runtime.
    Stage both;

    both.web->said(tv_detail, {answer(200, R"json({"id": 1396, "name": "Oba", "first_air_date": "2008-01-20",
        "episode_run_time": [47], "last_episode_to_air": {"runtime": 56}})json")});

    same(*both.source->detail(breaking(), polish).get().card.description.get<std::chrono::minutes>(Trait::runtime),
         std::chrono::minutes{47});

    Stage bare;

    bare.web->said(tv_detail, {answer(200, R"json({"id": 1396, "name": "Bez czasu", "first_air_date": "2008-01-20",
        "episode_run_time": [0], "last_episode_to_air": {"runtime": 0}, "next_episode_to_air": {"runtime": 0}})json")});

    ought(bare.source->detail(breaking(), polish).get().card.description.get<std::chrono::minutes>(Trait::runtime) == nullptr);
}

// A season's episodes: the title and overview in the language, the original title from a second
// request in the series' original language; a missing overview need not be asked a third time when
// the fallback is the original language. An episode without a number or with zero drops out; an
// episode has a season under the candidate's series, the air date, the runtime, the direction and
// the guests as cast. The season's object also gives the address of its poster.
TRIAL("TMDB: a season's episodes with the original title and the overview from the fallback") {
    Stage stage;

    stage.web->said(season_pl, {answer(200, season_answer("Pilot (PL)", "", "Kot w worku"))});
    stage.web->said(season_en, {answer(200, season_answer("Pilot", "A teacher.", "Cat's in the Bag..."))});

    const Episodes got = stage.source->episodes(breaking(), 1, polish).get();
    const std::vector<Card>& cards = got.cards;

    same(got.poster, std::string{"https://image.tmdb.org/t/p/original/sezon1.jpg"});
    same(stage.web->requests.size(), std::size_t{2});
    same(cards.size(), std::size_t{2});

    const Card& first = cards.front();

    same(first.identity.kind, Kind::episode);
    same(first.identity.number, std::optional<int>{1});
    same(first.identity.title, std::string{"Pilot (PL)"});
    same(*first.description.get<std::string>(Trait::original), std::string{"Pilot"});
    same(*first.description.get<std::string>(Trait::plot), std::string{"A teacher."});
    same(first.identity.parent->kind, Kind::season);
    same(first.identity.parent->number, std::optional<int>{1});
    same(first.identity.parent->parent->title, std::string{"Breaking Bad"});
    same(*first.description.get<std::chrono::minutes>(Trait::runtime), std::chrono::minutes{58});
    same(*first.description.get<std::vector<std::string>>(Trait::director), (std::vector<std::string>{"Vince Gilligan"}));
    same(first.description.get<std::vector<Actor>>(Trait::cast)->front().name, std::string{"Gość"});
    same((first.description.get<std::map<std::string, std::string>>(Trait::ids)->at("tmdb")), std::string{"62085"});
    same(*cards[1].description.get<std::string>(Trait::original), std::string{"Cat's in the Bag..."});
    ought(!cards[1].description.has(Trait::aired));

    // A series in the language from `Tongue`: no request for the original, the original title is
    // the same; the second episode's missing overview comes from the fallback.
    Stage native;

    native.web->said(season_pl, {answer(200, season_answer("Pilot", "Zarys.", "Drugi"))});
    native.web->said("/3/tv/1396/season/1?language=en-US", {answer(200, season_answer("Pilot", "Plot.", "Second"))});

    const std::vector<Card> own = native.source->episodes(breaking("pl"), 1, polish).get().cards;

    same(native.web->requests.size(), std::size_t{2});
    same(keyless(native.web->requests[1].url.target), std::string{"/3/tv/1396/season/1?language=en-US"});
    same(*own.front().description.get<std::string>(Trait::original), std::string{"Pilot"});
    same(*own.front().description.get<std::string>(Trait::plot), std::string{"Zarys."});

    // A fallback in a language other than the original: the overview from a third request.
    Stage third;

    third.web->said(season_pl, {answer(200, season_answer("Pilot (PL)", "", "Kot"))});
    third.web->said(season_en, {answer(200, season_answer("Pilot", "A teacher.", "Cat"))});
    third.web->said("/3/tv/1396/season/1?language=de-DE", {answer(200, season_answer("Pilot", "Ein Lehrer.", "Katze"))});

    const std::vector<Card> german = third.source->episodes(breaking(), 1, Tongue{"pl-PL", "de-DE"}).get().cards;

    same(third.web->requests.size(), std::size_t{3});
    same(*german.front().description.get<std::string>(Trait::plot), std::string{"Ein Lehrer."});

    // Without the original language (a candidate from the cache) and without a fallback: one
    // request, the title from the language.
    Stage bare;

    bare.web->said(season_pl, {answer(200, season_answer("Pilot (PL)", "", "Kot"))});

    const std::vector<Card> plain = bare.source->episodes(breaking(""), 1, Tongue{"pl-PL", "pl-PL"}).get().cards;

    same(bare.web->requests.size(), std::size_t{1});
    same(*plain.front().description.get<std::string>(Trait::original), std::string{"Pilot (PL)"});

    // Every overview is there, so the fallback is not asked at all; with no fallback, neither.
    Stage full;

    full.web->said(season_pl, {answer(200, season_answer("Pilot (PL)", "Zarys.", "Kot", "Zarys drugi."))});
    full.web->said(season_en, {answer(200, season_answer("Pilot", "A teacher.", "Cat"))});

    (void)full.source->episodes(breaking(), 1, Tongue{"pl-PL", "de-DE"}).get();

    same(full.web->requests.size(), std::size_t{2});

    Stage none;

    none.web->said(season_pl, {answer(200, season_answer("Pilot (PL)", "", "Kot"))});
    none.web->said(season_en, {answer(200, season_answer("Pilot", "", "Cat"))});

    (void)none.source->episodes(breaking(), 1, Tongue{"pl-PL", ""}).get();

    same(none.web->requests.size(), std::size_t{2});

    // The original language is the same as the language from `Tongue`: the original was not asked
    // for, so the fallback goes in a separate request, although it is the same language as the
    // original.
    Stage british;

    british.web->said("/3/tv/1396/season/1?language=en-GB", {answer(200, season_answer("Pilot", "", "Cat"))});
    british.web->said("/3/tv/1396/season/1?language=en-US", {answer(200, season_answer("Pilot", "A teacher.", "Cat"))});

    const std::vector<Card> english = british.source->episodes(breaking(), 1, Tongue{"en-GB", "en-US"}).get().cards;

    same(british.web->requests.size(), std::size_t{2});
    same(*english.front().description.get<std::string>(Trait::plot), std::string{"A teacher."});

    // A season answer without an episode list is a broken exchange.
    Stage broken_one;

    broken_one.web->said(season_pl, {answer(200, R"({"id": 1})")});

    same(why(broken_one.source->episodes(breaking(), 1, polish)), std::optional{SourceTrouble::Why::broken});
}

// --- Key and refusals ----------------------------------------------------------------------------

// Without a key nothing goes to the network. The key is read from the vault once; a 401 forgets it,
// so a key corrected in the vault works from the next request.
TRIAL("TMDB: no key, a wrong key and a corrected key") {
    Stage none{std::nullopt};

    same(why(none.source->seek(wanted("Matrix", 1999), polish)), std::optional{SourceTrouble::Why::keyless});
    ought(none.web->requests.empty());

    Stage stage;

    stage.web->said(bare_target, {answer(200, nothing)});

    (void)stage.source->seek(wanted("Matrix", std::nullopt), polish).get();
    (void)stage.source->seek(wanted("Matrix", std::nullopt), polish).get();

    same(stage.vault->asked.load(), 1);

    stage.web->said(bare_target, {answer(401, R"({"status_code": 7})"), answer(200, nothing)});

    same(why(stage.source->seek(wanted("Matrix", std::nullopt), polish)), std::optional{SourceTrouble::Why::refused});
    same(stage.web->requests.size(), std::size_t{3});

    stage.vault->key = "fedcba9876543210fedcba9876543210";

    ought(stage.source->seek(wanted("Matrix", std::nullopt), polish).get().empty());
    same(stage.vault->asked.load(), 2);
    ought(stage.web->requests.back().url.target.find("api_key=fedcba9876543210fedcba9876543210") != std::string::npos);
}

// Too many requests (429) and server trouble (5xx) are retried until one succeeds or the attempts
// run out; other statuses, an answer that is not JSON and a search without results are a broken
// exchange.
TRIAL("TMDB: retrying after 429 and 5xx, refusing after the rest") {
    Stage stage;

    stage.web->said(bare_target, {answer(429, "{}", {{"Retry-After", "0"}}), answer(503, "{}"), answer(200, nothing)});

    ought(stage.source->seek(wanted("Matrix", std::nullopt), polish).get().empty());
    same(stage.web->requests.size(), std::size_t{3});

    Stage tired;

    tired.web->said(bare_target, {answer(429, "{}")});

    same(why(tired.source->seek(wanted("Matrix", std::nullopt), polish)), std::optional{SourceTrouble::Why::broken});
    same(tired.web->requests.size(), std::size_t{3});

    const auto tried = [](const talcite::net::Response& one) {
        Stage once;

        once.web->said(bare_target, {one, answer(200, nothing)});

        const std::optional<SourceTrouble::Why> made = why(once.source->seek(wanted("Matrix", std::nullopt), polish));

        ought(once.web->requests.size() == 1);

        return made;
    };

    same(tried(answer(404, "{}")), std::optional{SourceTrouble::Why::broken});
    same(tried(answer(403, "{}")), std::optional{SourceTrouble::Why::broken});
    same(tried(answer(200, "to nie JSON")), std::optional{SourceTrouble::Why::broken});
    same(tried(answer(200, R"({"page": 1})")), std::optional{SourceTrouble::Why::broken});
    same(tried(answer(200, R"({"results": {}})")), std::optional{SourceTrouble::Why::broken});
}

// After a 429 the wait is what Retry-After says, and without it `pause`, doubled with every
// attempt; the pause also applies to requests that came in meanwhile.
TRIAL("TMDB: the pause after 429 lasts as long as needed") {
    Stage stage{std::string{v3}, tmdb::Setting{1, 4, std::chrono::milliseconds{60}}};

    stage.web->said(bare_target, {answer(429, "{}"), answer(429, "{}"), answer(200, nothing)});

    const auto started = std::chrono::steady_clock::now();

    ought(stage.source->seek(wanted("Matrix", std::nullopt), polish).get().empty());

    const auto took = std::chrono::steady_clock::now() - started;

    ought(took >= std::chrono::milliseconds{180});

    Stage told{std::string{v3}, tmdb::Setting{1, 4, std::chrono::milliseconds{5000}}};

    told.web->said(bare_target, {answer(429, "{}", {{"Retry-After", "1"}}), answer(200, nothing)});

    const auto begun = std::chrono::steady_clock::now();

    ought(told.source->seek(wanted("Matrix", std::nullopt), polish).get().empty());

    const auto waited = std::chrono::steady_clock::now() - begun;

    ought(waited >= std::chrono::milliseconds{1000});
    ought(waited < std::chrono::milliseconds{4000});
}

// The queue keeps at most `together` requests in flight; the rest wait and start when one comes
// back.
TRIAL("TMDB: at most as many requests in flight as the queue allows") {
    Stage stage{std::string{v3}, tmdb::Setting{2, 3, std::chrono::milliseconds{1}}};

    stage.web->holding = true;
    stage.web->said(bare_target, {answer(200, nothing)});

    std::vector<talcite::Promise<std::vector<Candidate>>> all;

    for (int one = 0; one < 5; ++one) all.push_back(stage.source->seek(wanted("Matrix", std::nullopt), polish));

    std::size_t freed = 0;
    std::size_t widest = 0;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};

    while (freed < 5 && std::chrono::steady_clock::now() < deadline) {
        if (stage.web->parked_now() == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds{2});

            continue;
        }

        // A moment for everything the queue lets go to start; only then the answers.
        std::this_thread::sleep_for(std::chrono::milliseconds{100});

        widest = std::max(widest, stage.web->parked_now());
        freed += stage.web->released();
    }

    same(widest, std::size_t{2});

    for (auto& one : all) ought(std::move(one).get().empty());

    same(freed, std::size_t{5});
    same(stage.web->most, std::size_t{2});
}

// A pause is never shortened: a shorter wait from a later refusal does not cut short a longer one
// already running.
TRIAL("TMDB: a later refusal does not shorten the pause") {
    Stage stage{std::string{v3}, tmdb::Setting{2, 3, std::chrono::milliseconds{1}}};

    const std::string first = "/3/search/movie?query=A&include_adult=false&language=pl-PL";
    const std::string second = "/3/search/movie?query=B&include_adult=false&language=pl-PL";

    stage.web->holding = true;
    stage.web->said(first, {answer(429, "{}", {{"Retry-After", "1"}}), answer(200, nothing)});
    stage.web->said(second, {answer(429, "{}"), answer(200, nothing)});

    auto one = stage.source->seek(wanted("A", std::nullopt), polish);
    auto two = stage.source->seek(wanted("B", std::nullopt), polish);

    const auto parked = [&stage](std::size_t much) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};

        while (stage.web->parked_now() < much && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds{2});

        return stage.web->parked_now() >= much;
    };

    ought(parked(2));
    same(stage.web->released(first), std::size_t{1});

    std::this_thread::sleep_for(std::chrono::milliseconds{50});

    same(stage.web->released(second), std::size_t{1});

    // The second request, after its refusal, waits until the end of the first pause, not its own
    // short one.
    std::this_thread::sleep_for(std::chrono::milliseconds{300});

    same(stage.web->parked_now(), std::size_t{0});

    ought(parked(2));

    stage.web->holding = false;

    (void)stage.web->released();

    ought(std::move(one).get().empty());
    ought(std::move(two).get().empty());
}

// --- Core seams ----------------------------------------------------------------------------------

// --- Posters -------------------------------------------------------------------------------------

// A candidate's poster comes from TMDB's image host, over HTTPS, in the w780 size (not original,
// which runs to several megabytes), and without the key: images do not need it, so the vault is not
// asked and the key does not go out to another host.
TRIAL("TMDB: the poster comes from the image host, in w780 and without the key") {
    Stage stage;

    stage.web->said("/t/p/w780/p96d_mC-n4.jpg", {answer(200, "bajty obrazu")});

    Candidate one;

    one.source = "tmdb";
    one.id = "603";
    one.poster = "https://image.tmdb.org/t/p/original/p96d_mC-n4.jpg";

    ought(stage.source->poster(one).get() == talcite::bytes("bajty obrazu"));
    same(stage.web->requests.size(), std::size_t{1});

    const talcite::net::Request& asked = stage.web->requests.front();

    ought(asked.url.secure);
    same(asked.url.host, std::string{"image.tmdb.org"});
    same(asked.url.port, 443);
    same(asked.url.target, std::string{"/t/p/w780/p96d_mC-n4.jpg"});
    ought(asked.headers.empty());
    same(stage.vault->asked.load(), 0);

    // An address from the search has the shape the source accepts.
    stage.web->said(search_target, {answer(200, searched)});

    const std::vector<Candidate> found = stage.source->seek(wanted("Matrix", 1999), polish).get();

    stage.web->said("/t/p/w780/p96dm7sCMn4VYAStA6siNz30G1r.jpg", {answer(200, "matrix")});

    ought(stage.source->poster(found.front()).get() == talcite::bytes("matrix"));
}

// The address comes from the candidate, and a candidate may come from the cache on disk, so the
// source accepts only its own shape and asks the network about nothing else. A missing image and a
// broken answer are a broken exchange; 5xx is retried as with the API.
TRIAL("TMDB: a foreign poster address is refused without asking, 404 is a trouble, 5xx retries") {
    Stage stage;

    const auto refused = [&stage](const std::string& address) {
        Candidate one;

        one.source = "tmdb";
        one.poster = address;

        const std::size_t before = stage.web->requests.size();
        const std::optional<SourceTrouble::Why> made = why(stage.source->poster(one));

        return made == SourceTrouble::Why::broken && stage.web->requests.size() == before;
    };

    ought(refused(""));
    ought(refused("http://image.tmdb.org/t/p/original/x.jpg"));
    ought(refused("https://image.tmdb.org.zly.pl/t/p/original/x.jpg"));
    ought(refused("https://example.com/t/p/original/x.jpg"));
    ought(refused("https://image.tmdb.org/t/p//x.jpg"));
    ought(refused("https://image.tmdb.org/t/p/original/"));
    ought(refused("https://image.tmdb.org/t/p/original/../x.jpg"));
    ought(refused("https://image.tmdb.org/t/p/original/a/x.jpg"));
    ought(refused("https://image.tmdb.org/t/p/orig.inal/x.jpg"));
    ought(refused("https://image.tmdb.org/t/p/original/.x.jpg"));
    ought(refused("https://image.tmdb.org/t/p/original/x.jpg?a=b"));
    ought(refused("https://image.tmdb.org/t/p/original/x%2F.jpg"));
    ought(refused("https://image.tmdb.org/t/p/original"));

    Candidate one;

    one.source = "tmdb";
    one.poster = "https://image.tmdb.org/t/p/w500/x.jpg";

    stage.web->said("/t/p/w780/x.jpg", {answer(404, "")});

    same(why(stage.source->poster(one)), std::optional{SourceTrouble::Why::broken});

    stage.web->said("/t/p/w780/x.jpg", {answer(503, ""), answer(200, "obraz")});

    ought(stage.source->poster(one).get() == talcite::bytes("obraz"));
}

// `fetcher` puts talcite's `HttpClient` behind the seam: the request really goes through it.
TRIAL("Seams: fetcher asks the talcite HTTP client") {
    const talcite::net::Listener gate{talcite::net::Address::loopback(talcite::net::Family::four, 0)};

    const std::shared_ptr<Fetcher> one = fetcher(talcite::net::HttpClient{talcite::Seam<talcite::net::TlsProvider>{}});

    ought(one->name() == "talcite HTTP");

    talcite::net::Request request;

    request.url = *talcite::net::Url::from_string("http://127.0.0.1:" + std::to_string(gate.mine().port()) + "/a");

    auto got = one->get(request);

    talcite::net::Stream desk = gate.accept(std::chrono::milliseconds{8000}).get();

    std::string heard;

    while (heard.find("\r\n\r\n") == std::string::npos)
        heard += talcite::text(desk.read(4096, std::chrono::milliseconds{8000}).get());

    ought(heard.rfind("GET /a HTTP/1.1\r\n", 0) == 0);

    desk.write(talcite::bytes("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"), std::chrono::milliseconds{8000}).get();

    same(talcite::text(std::move(got).get().body), std::string{"ok"});
}

// User-Agent: Wikimedia requires it, so `fetcher` adds the given one to every request, unless the
// request carries its own, in any spelling of the name. Without a given one it adds nothing.
TRIAL("Seams: fetcher adds a User-Agent and leaves the request's own alone") {
    const talcite::net::Listener gate{talcite::net::Address::loopback(talcite::net::Family::four, 0)};

    const auto heard = [&gate](const std::shared_ptr<Fetcher>& one, std::vector<talcite::net::Header> headers) {
        talcite::net::Request request;

        request.url = *talcite::net::Url::from_string("http://127.0.0.1:" + std::to_string(gate.mine().port()) + "/a");
        request.headers = std::move(headers);

        auto got = one->get(request);

        talcite::net::Stream desk = gate.accept(std::chrono::milliseconds{8000}).get();

        std::string told;

        while (told.find("\r\n\r\n") == std::string::npos)
            told += talcite::text(desk.read(4096, std::chrono::milliseconds{8000}).get());

        desk.write(talcite::bytes("HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok"),
                   std::chrono::milliseconds{8000})
            .get();

        (void)std::move(got).get();

        return told;
    };

    const talcite::net::HttpClient client{talcite::Seam<talcite::net::TlsProvider>{}};

    ought(heard(fetcher(client, "twa/0.1.0 (kontakt)"), {}).find("\r\nUser-Agent: twa/0.1.0 (kontakt)\r\n") !=
          std::string::npos);

    const std::string own = heard(fetcher(client, "twa/0.1.0"), {{"user-agent", "inny/1"}});

    ought(own.find("user-agent: inny/1") != std::string::npos);
    ought(own.find("twa/0.1.0") == std::string::npos);

    ought(heard(fetcher(client), {}).find("User-Agent") == std::string::npos);
}

// The vault in the settings, in the keys section: the built-in empty entry and a missing entry both
// mean no key; writing goes to the store and to a file for the owner only. The store lives on the
// loop, so a question from another thread comes back too: the vault moves it to its loop.
TRIAL("Seams: the vault keeps keys in the settings and works on the loop") {
    const stdfs::path root = nooked("twa-sejf");
    const stdfs::path where = root / talcite::fs::from_string("głębiej") / "settings.json";

    talcite::Loop loop;
    twa::Settings settings{where};

    const std::shared_ptr<Vault> one = vault(settings);

    ought(one->name() == "settings");
    ought(!answered(loop, one->secret("tmdb")).has_value());
    ought(!answered(loop, one->secret("nie ma")).has_value());

    settings.set("keys", "tmdb", v3);

    same(answered(loop, one->secret("tmdb")), std::optional<std::string>{v3});

    same(outcome(loop, one->keep("tmdb", token)), std::string{});
    same(settings.get<std::string>("keys", "tmdb"), std::string{token});

    {
        std::ifstream written{where, std::ios::binary};

        const std::string whole{std::istreambuf_iterator<char>{written}, std::istreambuf_iterator<char>{}};

        ought(whole.find(token) != std::string::npos);
    }

#ifndef _WIN32
    const stdfs::perms rights = stdfs::status(where).permissions() & stdfs::perms::all;

    same(rights, stdfs::perms::owner_read | stdfs::perms::owner_write);
#endif

    const auto far = std::make_shared<std::optional<std::string>>();
    const auto there = std::make_shared<std::thread::id>();
    std::optional<talcite::Promise<void>> asked;

    std::thread other{[&asked, &one, far, there] {
        asked.emplace(one->secret("tmdb").then([far, there](std::optional<std::string> got) {
            *far = got.value_or("pusto");
            *there = std::this_thread::get_id();
        }));
    }};

    other.join();

    ought(awaited(loop, [far] { return far->has_value(); }));
    same(**far, std::string{token});
    ought(*there == std::this_thread::get_id());

    // A write from another thread also goes on the loop: until the trial turns it, the store stays
    // as it was. The write's continuation comes from the pool, after the file is written, hence the
    // atomic flag.
    const auto wrote = std::make_shared<std::atomic<bool>>(false);
    std::optional<talcite::Promise<void>> keeping;

    std::thread writer{[&keeping, &one, wrote] {
        keeping.emplace(one->keep("tmdb", v3).then([wrote] { *wrote = true; }));
    }};

    writer.join();

    same(settings.get<std::string>("keys", "tmdb"), std::string{token});

    ought(awaited(loop, [wrote] { return wrote->load(); }));
    same(settings.get<std::string>("keys", "tmdb"), std::string{v3});

    settings.set("keys", "tmdb", "");

    ought(!answered(loop, one->secret("tmdb")).has_value());
}

TRIAL("Seams: a vault off the loop is a programmer's mistake") {
    twa::Settings settings;

    bool refused = false;

    std::thread other{[&settings, &refused] {
        try {
            (void)vault(settings);
        } catch (const std::logic_error&) {
            refused = true;
        }
    }};

    other.join();

    ought(refused);
}
