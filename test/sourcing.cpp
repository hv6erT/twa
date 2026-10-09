#include "twa/source.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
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

// Źródło TMDB na atrapach szwów: pobieranie oddaje nagrane odpowiedzi według celu żądania (bez
// klucza), sejf trzyma klucz w pamięci. Nic nie idzie do sieci; jedna próba sprawdza tylko, że
// `fetcher` naprawdę pyta `HttpClient` — na bramie z pętli zwrotnej.

using namespace twa::shelf;

namespace {

// Odpowiedź doprowadzona do końca na pętli próby. Sejf ustawień pracuje na pętli, więc `await`
// na jej własnym wątku stanąłby na zawsze.
template <typename T>
T answered(talcite::Loop& loop, talcite::Promise<T> what) {
    const auto got = std::make_shared<std::optional<T>>();

    talcite::Promise<void> kept = what.then([got](T one) { *got = std::move(one); });

    kept.start();

    ought(awaited(loop, [got] { return got->has_value(); }));

    return got->value_or(T{});
}

namespace stdfs = std::filesystem;
namespace tmdb = twa::sources::tmdb;

// Cel żądania bez `api_key` — klucz nie ma prawa trafić do nagrań.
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

talcite::net::Response answer(int status, const std::string& body, std::vector<talcite::net::Header> headers = {}) {
    talcite::net::Response made;

    made.status = status;
    made.body = talcite::bytes(body);
    made.headers = std::move(headers);

    return made;
}

// Atrapa pobierania: pod celem żądania (bez klucza) kolejka odpowiedzi — każde pytanie zdejmuje
// jedną, ostatnia zostaje na zawsze; cel bez nagrania dostaje pusty wynik wyszukiwania. Zapisuje żądania i pilnuje, ile naraz jest w locie; `held`
// zatrzymuje odpowiedzi, dopóki próba ich nie puści.
class Recorded : public Fetcher {
public:
    [[nodiscard]] std::string_view name() const override { return "recorded"; }

    void said(const std::string& target, std::vector<talcite::net::Response> answers) {
        const std::lock_guard<std::mutex> held{guard_};

        answers_[target] = std::move(answers);
    }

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
            return talcite::Promise<talcite::net::Response>{[this, got](auto resolve, auto) {
                {
                    const std::lock_guard<std::mutex> held{guard_};

                    --flying;
                }

                resolve(got);
            }};
        }

        return talcite::Promise<talcite::net::Response>{[this, got, target = keyless(request.url.target)](auto resolve, auto) {
            const std::lock_guard<std::mutex> held{guard_};

            parked.emplace_back(target, [this, got, resolve] {
                {
                    const std::lock_guard<std::mutex> again{guard_};

                    --flying;
                }

                resolve(got);
            });
        }};
    }

    // Puszcza zatrzymane odpowiedzi — wszystkie albo tylko te pod danym celem.
    std::size_t released(const std::string& target = {}) {
        std::vector<std::function<void()>> now;

        {
            const std::lock_guard<std::mutex> held{guard_};

            for (auto one = parked.begin(); one != parked.end();) {
                if (!target.empty() && one->first != target) {
                    ++one;

                    continue;
                }

                now.push_back(std::move(one->second));
                one = parked.erase(one);
            }
        }

        for (auto& one : now) one();

        return now.size();
    }

    std::size_t parked_now() {
        const std::lock_guard<std::mutex> held{guard_};

        return parked.size();
    }

    std::vector<talcite::net::Request> requests;
    std::size_t flying = 0;
    std::size_t most = 0;
    bool holding = false;

private:
    std::mutex guard_;
    std::map<std::string, std::vector<talcite::net::Response>> answers_;
    std::vector<std::pair<std::string, std::function<void()>>> parked;
};

class Kept : public Vault {
public:
    explicit Kept(std::optional<std::string> key) : key(std::move(key)) {}

    [[nodiscard]] std::string_view name() const override { return "kept"; }

    [[nodiscard]] talcite::Promise<std::optional<std::string>> secret(std::string name) override {
        ++asked;

        std::optional<std::string> made = name == "tmdb" ? key : std::nullopt;

        return talcite::Promise<std::optional<std::string>>{[made](auto resolve, auto) { resolve(made); }};
    }

    [[nodiscard]] talcite::Promise<void> keep(std::string, std::string value) override {
        key = std::move(value);

        return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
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

    explicit Stage(std::optional<std::string> key = std::string{v3}, tmdb::Setting setting = {1, 3, std::chrono::milliseconds{1}})
        : vault(std::make_shared<Kept>(std::move(key))),
          source(tmdb::source(talcite::Seam<Fetcher>{web}, talcite::Seam<Vault>{vault}, twa::codecs::json(), setting)) {}
};

const Tongue polish{"pl-PL", "en-US"};

Identity wanted(std::string title, std::optional<int> year) {
    Identity made;

    made.kind = Kind::movie;
    made.title = std::move(title);
    made.years.from = year;

    return made;
}

// Nagrana odpowiedź wyszukiwania — kształt z dokumentacji TMDB, skrócony do tego, co źródło czyta.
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

std::optional<SourceTrouble::Why> why(auto promise) {
    try {
        (void)promise.await();
    } catch (const SourceTrouble& trouble) {
        return trouble.why();
    } catch (const std::exception&) {
        return std::nullopt;
    }

    return std::nullopt;
}

}

// --- Szukanie -----------------------------------------------------------------------------------

// Szukanie idzie do `search/movie` z tytułem, rokiem i językiem, kluczem v3 w parametrze; kandydaci
// mają numer TMDB, tytuł w języku, oryginalny, rok, zarys i pełny adres plakatu (pobierany dopiero
// na życzenie). Wynik bez numeru odpada; pusty tytuł zastępuje oryginalny; pusta data to brak roku.
TRIAL("TMDB: szukanie tytułem i rokiem daje kandydatów") {
    Stage stage;

    stage.web->said(search_target, {answer(200, searched)});

    const std::vector<Candidate> found = stage.source->seek(wanted("Matrix", 1999), polish).await();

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

    // Data musi być dokładnie „RRRR-MM-DD" i prawdziwa; czas zero to brak czasu.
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

// Rok potrafi się nie zgadzać (premiera w innym kraju), więc gdy z rokiem nic nie ma, idzie drugie
// szukanie samym tytułem. Bez roku drugiego szukania nie ma, a pusty tytuł nie pyta wcale.
TRIAL("TMDB: bez wyniku z rokiem szuka samym tytułem") {
    Stage stage;

    stage.web->said(search_target, {answer(200, nothing)});
    stage.web->said(bare_target, {answer(200, searched)});

    same(stage.source->seek(wanted("Matrix", 1999), polish).await().size(), std::size_t{6});
    same(stage.web->requests.size(), std::size_t{2});
    same(keyless(stage.web->requests[1].url.target), bare_target);

    Stage other;

    other.web->said(bare_target, {answer(200, nothing)});

    ought(other.source->seek(wanted("Matrix", std::nullopt), polish).await().empty());
    same(other.web->requests.size(), std::size_t{1});

    ought(other.source->seek(wanted("", 1999), polish).await().empty());
    same(other.web->requests.size(), std::size_t{1});
}

// Tytuł idzie zakodowany procentowo: spacje, znaki zastrzeżone i polskie litery w UTF-8. Pusty
// język nie idzie wcale.
TRIAL("TMDB: tytuł zakodowany procentowo") {
    Stage stage;

    (void)stage.source->seek(wanted("Szczęki & co?/1", std::nullopt), Tongue{}).await();

    same(keyless(stage.web->requests.front().url.target),
         std::string{"/3/search/movie?query=Szcz%C4%99ki%20%26%20co%3F%2F1&include_adult=false"});

    (void)stage.source->seek(wanted("A-z_0.9~", std::nullopt), Tongue{}).await();

    same(keyless(stage.web->requests.back().url.target), std::string{"/3/search/movie?query=A-z_0.9~&include_adult=false"});
}

// Token dostępu idzie nagłówkiem `Authorization`, a nie parametrem.
TRIAL("TMDB: token idzie nagłówkiem, klucz v3 parametrem") {
    Stage stage{std::string{token}};

    stage.web->said(bare_target, {answer(200, nothing)});

    (void)stage.source->seek(wanted("Matrix", std::nullopt), polish).await();

    const talcite::net::Request& asked = stage.web->requests.front();

    same(asked.url.target, bare_target);
    same(asked.headers.size(), std::size_t{2});
    same(asked.headers[1].name, std::string{"Authorization"});
    same(asked.headers[1].value, std::string{"Bearer "} + token);
}

// --- Szczegóły ----------------------------------------------------------------------------------

// Szczegóły z ekipą: tytuły, zarys, hasło, czas, premiera, gatunki, kraje, wytwórnie, identyfikatory
// TMDB i IMDb, reżyserzy i scenarzyści bez powtórzeń, obsada w kolejności TMDB i najwyżej dwadzieścia
// osób, zdjęcie aktora jako adres.
TRIAL("TMDB: szczegóły dają pełną kartę") {
    Stage stage;

    stage.web->said(detail_target, {answer(200, detailed("Haker Neo.", "Witaj w prawdziwym świecie.", 25))});

    const Card card = stage.source->detail(Candidate{{}, "tmdb", "603", {}}, polish).await();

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

// Zarysu w języku nie ma — dochodzi z zapasowego razem z hasłem, jednym zapytaniem bez ekipy. Gdy
// zapasowy jest ten sam albo pusty, drugiego zapytania nie ma; zarys w języku zostaje, jak jest.
TRIAL("TMDB: zarys i hasło z języka zapasowego") {
    Stage stage;

    stage.web->said(detail_target, {answer(200, detailed("", "", 1))});
    stage.web->said(fallback_target, {answer(200, detailed("A hacker learns the truth.", "Welcome to the real world.", 1))});

    const Card card = stage.source->detail(Candidate{{}, "tmdb", "603", {}}, polish).await();

    same(stage.web->requests.size(), std::size_t{2});
    same(keyless(stage.web->requests[1].url.target), fallback_target);
    same(*card.description.get<std::string>(Trait::plot), std::string{"A hacker learns the truth."});
    same(*card.description.get<std::string>(Trait::tagline), std::string{"Welcome to the real world."});
    same(card.identity.title, std::string{"Matrix"});

    Stage same_tongue;

    same_tongue.web->said("/3/movie/603?language=en-US&append_to_response=credits", {answer(200, detailed("", "", 1))});

    ought(!same_tongue.source->detail(Candidate{{}, "tmdb", "603", {}}, Tongue{"en-US", "en-US"}).await().description.has(Trait::plot));
    same(same_tongue.web->requests.size(), std::size_t{1});

    Stage bare;

    bare.web->said(detail_target, {answer(200, detailed("", "", 1))});

    (void)bare.source->detail(Candidate{{}, "tmdb", "603", {}}, Tongue{"pl-PL", ""}).await();
    same(bare.web->requests.size(), std::size_t{1});

    Stage half;

    half.web->said(detail_target, {answer(200, detailed("", "Polskie hasło.", 1))});
    half.web->said(fallback_target, {answer(200, detailed("A hacker.", "Welcome.", 1))});

    const Card mixed = half.source->detail(Candidate{{}, "tmdb", "603", {}}, polish).await();

    same(*mixed.description.get<std::string>(Trait::plot), std::string{"A hacker."});
    same(*mixed.description.get<std::string>(Trait::tagline), std::string{"Polskie hasło."});

    Stage kept;

    kept.web->said(detail_target, {answer(200, detailed("Haker.", "", 1))});
    kept.web->said(fallback_target, {answer(200, detailed("A hacker.", "Welcome.", 1))});

    const Card own = kept.source->detail(Candidate{{}, "tmdb", "603", {}}, polish).await();

    same(kept.web->requests.size(), std::size_t{1});
    same(*own.description.get<std::string>(Trait::plot), std::string{"Haker."});
}

// --- Seriale (L9b) -------------------------------------------------------------------------------

namespace {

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

std::string season_answer(const std::string& first, const std::string& first_plot, const std::string& second,
                          const std::string& second_plot = "") {
    return R"({"season_number": 1, "episodes": [
  {"id": 62085, "episode_number": 1, "name": ")" + first + R"(", "overview": ")" + first_plot + R"(",
   "air_date": "2008-01-20", "runtime": 58,
   "crew": [{"name": "Vince Gilligan", "job": "Director", "department": "Directing"}],
   "guest_stars": [{"name": "Gość", "character": "Rola", "order": 0}]},
  {"id": 62086, "episode_number": 2, "name": ")" + second + R"(", "overview": ")" + second_plot + R"(", "air_date": ""},
  {"id": 62087, "episode_number": 0, "name": "zero"},
  {"id": 62088, "name": "bez numeru"}
]})";
}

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

// Serial szuka się w `search/tv` z rokiem pierwszej emisji; kandydat jest serialem z tytułem, tytułem
// oryginalnym, rokiem i językiem oryginału. Wyszukiwanie lat zakresu nie zna.
TRIAL("TMDB: serial szuka się w search/tv z rokiem pierwszej emisji") {
    Stage stage;

    stage.web->said(tv_search, {answer(200, shows)});

    const std::vector<Candidate> found = stage.source->seek(series("Breaking Bad", 2008), polish).await();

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

// Szczegóły serialu: status, zakres lat tylko dla zakończonego (i odwołanego), czas odcinka z pierwszej
// niezerowej wartości, stacja jako wytwórnia, IMDb i TVDB z `external_ids`. Trwający ma sam rok.
// Zarysu w języku brak — dochodzi z zapasowego, jak przy filmie.
TRIAL("TMDB: szczegóły serialu z zakresem lat tylko dla zakończonego") {
    Stage stage;

    stage.web->said(tv_detail, {answer(200, show_detail("Ended", "Nauczyciel chemii."))});

    const Card card = stage.source->detail(breaking(), polish).await();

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

    same(canceled.source->detail(breaking(), polish).await().identity.years, (Years{2008, 2013}));

    // Koniec przed początkiem to krzywe dane — bez zakresu.
    Stage crooked;

    crooked.web->said(tv_detail, {answer(200, show_detail("Ended", "x", "2007-01-01"))});

    same(crooked.source->detail(breaking(), polish).await().identity.years, (Years{2008, std::nullopt}));

    Stage running;

    running.web->said(tv_detail, {answer(200, show_detail("Returning Series", ""))});
    running.web->said("/3/tv/1396?language=en-US", {answer(200, show_detail("Returning Series", "A chemistry teacher."))});

    const Card open = running.source->detail(breaking(), polish).await();

    same(open.identity.years, (Years{2008, std::nullopt}));
    same(*open.description.get<std::string>(Trait::plot), std::string{"A chemistry teacher."});
}

// **Odpowiedź z nagrania na żywo** (Breaking Bad, przycięta do pól, które czytamy): TMDB przestał
// wypełniać `episode_run_time`, więc czas odcinka idzie z ostatniego wyemitowanego, a bez niego —
// z następnego. Reszta karty taka, jak w próbie wyżej, ale z prawdziwego kształtu odpowiedzi.
TRIAL("TMDB: serial z nagrania na żywo — czas z ostatniego odcinka") {
    Stage stage;

    stage.web->said(tv_detail, {answer(200, R"json({"id": 1396, "name": "Breaking Bad", "original_name": "Breaking Bad", "original_language": "en", "overview": "Głównym bohaterem jest Walter White, nauczyciel chemii mieszkający w Nowym Meksyku wraz z żoną oraz nastoletnim synem ci", "tagline": "", "first_air_date": "2008-01-20", "last_air_date": "2013-09-29", "status": "Ended", "episode_run_time": [], "last_episode_to_air": {"air_date": "2013-09-29", "episode_number": 16, "season_number": 5, "runtime": 56}, "next_episode_to_air": null, "genres": [{"id": 18, "name": "Dramat"}, {"id": 80, "name": "Kryminał"}], "networks": [{"id": 174, "name": "AMC"}], "production_countries": [{"iso_3166_1": "US", "name": "United States of America"}], "external_ids": {"imdb_id": "tt0903747", "tvdb_id": 81189}, "credits": {"cast": [{"name": "Bryan Cranston", "character": "Walter White", "order": 0}, {"name": "Aaron Paul", "character": "Jesse Pinkman", "order": 1}]}})json")});

    const Card card = stage.source->detail(breaking(), polish).await();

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

    same(*upcoming.source->detail(breaking(), polish).await().description.get<std::chrono::minutes>(Trait::runtime),
         std::chrono::minutes{42});

    // Czas z `episode_run_time`, gdy jest, wygrywa z czasem ostatniego odcinka.
    Stage both;

    both.web->said(tv_detail, {answer(200, R"json({"id": 1396, "name": "Oba", "first_air_date": "2008-01-20",
        "episode_run_time": [47], "last_episode_to_air": {"runtime": 56}})json")});

    same(*both.source->detail(breaking(), polish).await().description.get<std::chrono::minutes>(Trait::runtime),
         std::chrono::minutes{47});

    Stage bare;

    bare.web->said(tv_detail, {answer(200, R"json({"id": 1396, "name": "Bez czasu", "first_air_date": "2008-01-20",
        "episode_run_time": [0], "last_episode_to_air": {"runtime": 0}, "next_episode_to_air": {"runtime": 0}})json")});

    ought(bare.source->detail(breaking(), polish).await().description.get<std::chrono::minutes>(Trait::runtime) == nullptr);
}

// **Odcinki sezonu**: tytuł i zarys w języku, tytuł oryginalny drugim zapytaniem w języku oryginału
// serialu; zarysu, którego brak, nie trzeba pytać trzeci raz, gdy język zapasowy jest językiem
// oryginału. Odcinek bez numeru albo z zerem odpada; odcinek ma sezon pod serialem kandydata, datę
// emisji, czas, reżyserię i gości jako obsadę.
TRIAL("TMDB: odcinki sezonu z tytułem oryginalnym i zarysem z zapasowego") {
    Stage stage;

    stage.web->said(season_pl, {answer(200, season_answer("Pilot (PL)", "", "Kot w worku"))});
    stage.web->said(season_en, {answer(200, season_answer("Pilot", "A teacher.", "Cat's in the Bag..."))});

    const std::vector<Card> cards = stage.source->episodes(breaking(), 1, polish).await();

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

    // Serial w języku z `Tongue`: bez pytania o oryginał, tytuł oryginalny to ten sam; brakujący zarys
    // drugiego odcinka przychodzi z zapasowego.
    Stage native;

    native.web->said(season_pl, {answer(200, season_answer("Pilot", "Zarys.", "Drugi"))});
    native.web->said("/3/tv/1396/season/1?language=en-US", {answer(200, season_answer("Pilot", "Plot.", "Second"))});

    const std::vector<Card> own = native.source->episodes(breaking("pl"), 1, polish).await();

    same(native.web->requests.size(), std::size_t{2});
    same(keyless(native.web->requests[1].url.target), std::string{"/3/tv/1396/season/1?language=en-US"});
    same(*own.front().description.get<std::string>(Trait::original), std::string{"Pilot"});
    same(*own.front().description.get<std::string>(Trait::plot), std::string{"Zarys."});

    // Zapasowy w innym języku niż oryginał — zarys z trzeciego zapytania.
    Stage third;

    third.web->said(season_pl, {answer(200, season_answer("Pilot (PL)", "", "Kot"))});
    third.web->said(season_en, {answer(200, season_answer("Pilot", "A teacher.", "Cat"))});
    third.web->said("/3/tv/1396/season/1?language=de-DE", {answer(200, season_answer("Pilot", "Ein Lehrer.", "Katze"))});

    const std::vector<Card> german = third.source->episodes(breaking(), 1, Tongue{"pl-PL", "de-DE"}).await();

    same(third.web->requests.size(), std::size_t{3});
    same(*german.front().description.get<std::string>(Trait::plot), std::string{"Ein Lehrer."});

    // Bez języka oryginału (kandydat z pamięci) i bez zapasowego: jedno zapytanie, tytuł z języka.
    Stage bare;

    bare.web->said(season_pl, {answer(200, season_answer("Pilot (PL)", "", "Kot"))});

    const std::vector<Card> plain = bare.source->episodes(breaking(""), 1, Tongue{"pl-PL", "pl-PL"}).await();

    same(bare.web->requests.size(), std::size_t{1});
    same(*plain.front().description.get<std::string>(Trait::original), std::string{"Pilot (PL)"});

    // Każdy zarys jest — zapasowego nie pyta się wcale; zapasowego brak — też nie.
    Stage full;

    full.web->said(season_pl, {answer(200, season_answer("Pilot (PL)", "Zarys.", "Kot", "Zarys drugi."))});
    full.web->said(season_en, {answer(200, season_answer("Pilot", "A teacher.", "Cat"))});

    (void)full.source->episodes(breaking(), 1, Tongue{"pl-PL", "de-DE"}).await();

    same(full.web->requests.size(), std::size_t{2});

    Stage none;

    none.web->said(season_pl, {answer(200, season_answer("Pilot (PL)", "", "Kot"))});
    none.web->said(season_en, {answer(200, season_answer("Pilot", "", "Cat"))});

    (void)none.source->episodes(breaking(), 1, Tongue{"pl-PL", ""}).await();

    same(none.web->requests.size(), std::size_t{2});

    // Język oryginału ten sam co język z `Tongue` — o oryginał się nie pytało, więc zapasowy idzie
    // osobnym zapytaniem, choć to ten sam język co oryginał.
    Stage british;

    british.web->said("/3/tv/1396/season/1?language=en-GB", {answer(200, season_answer("Pilot", "", "Cat"))});
    british.web->said("/3/tv/1396/season/1?language=en-US", {answer(200, season_answer("Pilot", "A teacher.", "Cat"))});

    const std::vector<Card> english = british.source->episodes(breaking(), 1, Tongue{"en-GB", "en-US"}).await();

    same(british.web->requests.size(), std::size_t{2});
    same(*english.front().description.get<std::string>(Trait::plot), std::string{"A teacher."});

    // Odpowiedź o sezon bez listy odcinków to zepsuta rozmowa.
    Stage broken_one;

    broken_one.web->said(season_pl, {answer(200, R"({"id": 1})")});

    same(why(broken_one.source->episodes(breaking(), 1, polish)), std::optional{SourceTrouble::Why::broken});
}

// --- Klucz i odmowy ------------------------------------------------------------------------------

// Bez klucza nic nie idzie w sieć. Klucz czyta się z sejfu raz; 401 go zapomina, więc poprawiony
// w sejfie klucz działa od następnego zapytania.
TRIAL("TMDB: brak klucza, zły klucz i klucz poprawiony") {
    Stage none{std::nullopt};

    same(why(none.source->seek(wanted("Matrix", 1999), polish)), std::optional{SourceTrouble::Why::keyless});
    ought(none.web->requests.empty());

    Stage stage;

    stage.web->said(bare_target, {answer(200, nothing)});

    (void)stage.source->seek(wanted("Matrix", std::nullopt), polish).await();
    (void)stage.source->seek(wanted("Matrix", std::nullopt), polish).await();

    same(stage.vault->asked.load(), 1);

    stage.web->said(bare_target, {answer(401, R"({"status_code": 7})"), answer(200, nothing)});

    same(why(stage.source->seek(wanted("Matrix", std::nullopt), polish)), std::optional{SourceTrouble::Why::refused});
    same(stage.web->requests.size(), std::size_t{3});

    stage.vault->key = "fedcba9876543210fedcba9876543210";

    ought(stage.source->seek(wanted("Matrix", std::nullopt), polish).await().empty());
    same(stage.vault->asked.load(), 2);
    ought(stage.web->requests.back().url.target.find("api_key=fedcba9876543210fedcba9876543210") != std::string::npos);
}

// Za dużo zapytań (429) i kłopot serwera (5xx) ponawia się, aż wyjdzie albo skończą się próby; inne
// statusy, odpowiedź, która nie jest JSON-em, i wyszukiwanie bez wyników to zepsuta rozmowa.
TRIAL("TMDB: ponawianie po 429 i 5xx, odmowa po reszcie") {
    Stage stage;

    stage.web->said(bare_target, {answer(429, "{}", {{"Retry-After", "0"}}), answer(503, "{}"), answer(200, nothing)});

    ought(stage.source->seek(wanted("Matrix", std::nullopt), polish).await().empty());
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

// Po 429 czekanie mówi `Retry-After`, a bez niego `pause` podwajana z każdą próbą; wstrzymanie
// dotyczy także zapytań, które przyszły w tym czasie.
TRIAL("TMDB: wstrzymanie po 429 trwa tyle, ile trzeba") {
    Stage stage{std::string{v3}, tmdb::Setting{1, 4, std::chrono::milliseconds{60}}};

    stage.web->said(bare_target, {answer(429, "{}"), answer(429, "{}"), answer(200, nothing)});

    const auto started = std::chrono::steady_clock::now();

    ought(stage.source->seek(wanted("Matrix", std::nullopt), polish).await().empty());

    const auto took = std::chrono::steady_clock::now() - started;

    ought(took >= std::chrono::milliseconds{180});

    Stage told{std::string{v3}, tmdb::Setting{1, 4, std::chrono::milliseconds{5000}}};

    told.web->said(bare_target, {answer(429, "{}", {{"Retry-After", "1"}}), answer(200, nothing)});

    const auto begun = std::chrono::steady_clock::now();

    ought(told.source->seek(wanted("Matrix", std::nullopt), polish).await().empty());

    const auto waited = std::chrono::steady_clock::now() - begun;

    ought(waited >= std::chrono::milliseconds{1000});
    ought(waited < std::chrono::milliseconds{4000});
}

// Kolejka trzyma w locie najwyżej `together` zapytań, reszta czeka i rusza, gdy któreś wróci.
TRIAL("TMDB: w locie najwyżej tyle zapytań, ile pozwala kolejka") {
    Stage stage{std::string{v3}, tmdb::Setting{2, 3, std::chrono::milliseconds{1}}};

    stage.web->holding = true;
    stage.web->said(bare_target, {answer(200, nothing)});

    std::vector<talcite::Promise<std::vector<Candidate>>> all;

    for (int one = 0; one < 5; ++one) {
        all.push_back(stage.source->seek(wanted("Matrix", std::nullopt), polish));
        all.back().start();
    }

    std::size_t freed = 0;
    std::size_t widest = 0;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};

    while (freed < 5 && std::chrono::steady_clock::now() < deadline) {
        if (stage.web->parked_now() == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds{2});

            continue;
        }

        // Chwila na to, żeby ruszyło wszystko, co kolejka puści — dopiero potem odpowiedzi.
        std::this_thread::sleep_for(std::chrono::milliseconds{100});

        widest = std::max(widest, stage.web->parked_now());
        freed += stage.web->released();
    }

    same(widest, std::size_t{2});

    for (auto& one : all) ought(one.await().empty());

    same(freed, std::size_t{5});
    same(stage.web->most, std::size_t{2});
}

// Wstrzymanie się nie skraca: krótsze czekanie z późniejszej odmowy nie przerywa dłuższego, które
// już trwa.
TRIAL("TMDB: późniejsza odmowa nie skraca wstrzymania") {
    Stage stage{std::string{v3}, tmdb::Setting{2, 3, std::chrono::milliseconds{1}}};

    const std::string first = "/3/search/movie?query=A&include_adult=false&language=pl-PL";
    const std::string second = "/3/search/movie?query=B&include_adult=false&language=pl-PL";

    stage.web->holding = true;
    stage.web->said(first, {answer(429, "{}", {{"Retry-After", "1"}}), answer(200, nothing)});
    stage.web->said(second, {answer(429, "{}"), answer(200, nothing)});

    auto one = stage.source->seek(wanted("A", std::nullopt), polish);
    auto two = stage.source->seek(wanted("B", std::nullopt), polish);

    one.start();
    two.start();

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

    // Drugie zapytanie po swojej odmowie czeka do końca pierwszego wstrzymania, a nie swoją chwilkę.
    std::this_thread::sleep_for(std::chrono::milliseconds{300});

    same(stage.web->parked_now(), std::size_t{0});

    ought(parked(2));

    stage.web->holding = false;

    (void)stage.web->released();

    ought(one.await().empty());
    ought(two.await().empty());
}

// --- Szwy rdzenia -------------------------------------------------------------------------------

// --- Plakaty -------------------------------------------------------------------------------------

// Plakat kandydata (L7) idzie z hosta obrazów TMDB, przez HTTPS, w wielkości `w780` — nie
// `original`, który ma po kilka megabajtów — i bez klucza: obrazy go nie potrzebują, więc sejf nie
// jest pytany, a klucz nie wychodzi do innego hosta.
TRIAL("TMDB: plakat z hosta obrazów, w w780 i bez klucza") {
    Stage stage;

    stage.web->said("/t/p/w780/p96d_mC-n4.jpg", {answer(200, "bajty obrazu")});

    Candidate one;

    one.source = "tmdb";
    one.id = "603";
    one.poster = "https://image.tmdb.org/t/p/original/p96d_mC-n4.jpg";

    ought(stage.source->poster(one).await() == talcite::bytes("bajty obrazu"));
    same(stage.web->requests.size(), std::size_t{1});

    const talcite::net::Request& asked = stage.web->requests.front();

    ought(asked.url.secure);
    same(asked.url.host, std::string{"image.tmdb.org"});
    same(asked.url.port, 443);
    same(asked.url.target, std::string{"/t/p/w780/p96d_mC-n4.jpg"});
    ought(asked.headers.empty());
    same(stage.vault->asked.load(), 0);

    // Adres z wyszukiwania ma kształt, który źródło przyjmuje.
    stage.web->said(search_target, {answer(200, searched)});

    const std::vector<Candidate> found = stage.source->seek(wanted("Matrix", 1999), polish).await();

    stage.web->said("/t/p/w780/p96dm7sCMn4VYAStA6siNz30G1r.jpg", {answer(200, "matrix")});

    ought(stage.source->poster(found.front()).await() == talcite::bytes("matrix"));
}

// Adres przychodzi z kandydata, a kandydat bywa z pamięci na dysku — więc źródło przyjmuje wyłącznie
// swój kształt i nie pyta sieci o nic innego. Brak obrazu i zepsuta odpowiedź to zepsuta rozmowa;
// 5xx ponawia się jak przy API.
TRIAL("TMDB: obcy adres plakatu odrzucony bez pytania, 404 to kłopot, 5xx ponawia") {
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

    ought(stage.source->poster(one).await() == talcite::bytes("obraz"));
}


// `fetcher` podpina `HttpClient` z talcite pod szew: żądanie idzie przez niego naprawdę.
TRIAL("Szwy: fetcher pyta klienta HTTP talcite") {
    const talcite::net::Listener gate{talcite::net::Address::loopback(talcite::net::Family::four, 0)};

    const std::shared_ptr<Fetcher> one = fetcher(talcite::net::HttpClient{talcite::Seam<talcite::net::TlsProvider>{}});

    ought(one->name() == "talcite HTTP");

    talcite::net::Request request;

    request.url = *talcite::net::Url::from_string("http://127.0.0.1:" + std::to_string(gate.mine().port()) + "/a");

    auto got = one->get(request);

    got.start();

    talcite::net::Stream desk = gate.accept(std::chrono::milliseconds{8000}).await();

    std::string heard;

    while (heard.find("\r\n\r\n") == std::string::npos)
        heard += talcite::text(desk.read(4096, std::chrono::milliseconds{8000}).await());

    ought(heard.rfind("GET /a HTTP/1.1\r\n", 0) == 0);

    desk.write(talcite::bytes("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"), std::chrono::milliseconds{8000}).await();

    same(talcite::text(got.await().body), std::string{"ok"});
}

// User-Agent (L4): Wikimedia go wymaga, więc `fetcher` dokłada podany do każdego żądania — chyba że
// żądanie niesie własny, w dowolnej pisowni nazwy. Bez podanego nie dokłada nic.
TRIAL("Szwy: fetcher dokłada User-Agent, a własnego żądania nie rusza") {
    const talcite::net::Listener gate{talcite::net::Address::loopback(talcite::net::Family::four, 0)};

    const auto heard = [&gate](const std::shared_ptr<Fetcher>& one, std::vector<talcite::net::Header> headers) {
        talcite::net::Request request;

        request.url = *talcite::net::Url::from_string("http://127.0.0.1:" + std::to_string(gate.mine().port()) + "/a");
        request.headers = std::move(headers);

        auto got = one->get(request);

        got.start();

        talcite::net::Stream desk = gate.accept(std::chrono::milliseconds{8000}).await();

        std::string told;

        while (told.find("\r\n\r\n") == std::string::npos)
            told += talcite::text(desk.read(4096, std::chrono::milliseconds{8000}).await());

        desk.write(talcite::bytes("HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok"),
                   std::chrono::milliseconds{8000})
            .await();

        (void)got.await();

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

// Sejf w ustawieniach, w sekcji `keys`: wbudowany pusty wpis i wpis, którego nie ma, to brak
// klucza; zapis idzie do magazynu i do pliku tylko dla właściciela. Magazyn żyje na pętli, więc
// pytanie z innego wątku też wraca — sejf przenosi je na swoją pętlę.
TRIAL("Szwy: sejf trzyma klucze w ustawieniach i pracuje na pętli") {
    const stdfs::path root = nooked("twa-sejf");
    const stdfs::path where = root / "głębiej" / "settings.json";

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

        asked->start();
    }};

    other.join();

    ought(awaited(loop, [far] { return far->has_value(); }));
    same(**far, std::string{token});
    ought(*there == std::this_thread::get_id());

    // Zapis z innego wątku też idzie na pętli: dopóki próba jej nie obróci, magazyn stoi, jak stał.
    // Dalszy ciąg zapisu przychodzi z puli, po zapisie pliku — stąd znacznik atomowy.
    const auto wrote = std::make_shared<std::atomic<bool>>(false);
    std::optional<talcite::Promise<void>> keeping;

    std::thread writer{[&keeping, &one, wrote] {
        keeping.emplace(one->keep("tmdb", v3).then([wrote] { *wrote = true; }));

        keeping->start();
    }};

    writer.join();

    same(settings.get<std::string>("keys", "tmdb"), std::string{token});

    ought(awaited(loop, [wrote] { return wrote->load(); }));
    same(settings.get<std::string>("keys", "tmdb"), std::string{v3});

    settings.set("keys", "tmdb", "");

    ought(!answered(loop, one->secret("tmdb")).has_value());
}

TRIAL("Szwy: sejf poza pętlą to pomyłka programisty") {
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
