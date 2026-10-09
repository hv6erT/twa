#include "twa/source.hpp"

#include <chrono>
#include <cstddef>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "twa/codecs.hpp"

#include "tvmaze/tvmaze.hpp"

#include "proving.hpp"

// Źródło TVmaze na atrapie pobierania: odpowiedzi według celu żądania, cel bez nagrania dostaje 404.
// Kształty odpowiedzi z dokumentacji TVmaze, skrócone do tego, co źródło czyta. Nic nie idzie do sieci.

using namespace twa::shelf;

namespace {

namespace tvmaze = twa::sources::tvmaze;

talcite::net::Response answer(int status, const std::string& body) {
    talcite::net::Response made;

    made.status = status;
    made.body = talcite::bytes(body);

    return made;
}

class Recorded : public Fetcher {
public:
    [[nodiscard]] std::string_view name() const override { return "recorded"; }

    void said(const std::string& target, std::vector<talcite::net::Response> answers) {
        const std::lock_guard<std::mutex> held{guard_};

        answers_[target] = std::move(answers);
    }

    [[nodiscard]] talcite::Promise<talcite::net::Response> get(talcite::net::Request request) override {
        talcite::net::Response got = answer(404, "{}");

        {
            const std::lock_guard<std::mutex> held{guard_};

            requests.push_back(request);

            const auto found = answers_.find(request.url.target);

            if (found != answers_.end() && !found->second.empty()) {
                got = found->second.front();

                if (found->second.size() > 1) found->second.erase(found->second.begin());
            }
        }

        return talcite::Promise<talcite::net::Response>{[got](auto resolve, auto) { resolve(got); }};
    }

    std::vector<talcite::net::Request> requests;

private:
    std::mutex guard_;
    std::map<std::string, std::vector<talcite::net::Response>> answers_;
};

struct Stage {
    std::shared_ptr<Recorded> web = std::make_shared<Recorded>();
    std::shared_ptr<Source> source =
        tvmaze::source(talcite::Seam<Fetcher>{web}, twa::codecs::json(), tvmaze::Setting{1, 3, std::chrono::milliseconds{1}});
};

const Tongue polish{"pl-PL", "en-US"};

Identity series(std::string title) {
    Identity made;

    made.kind = Kind::series;
    made.title = std::move(title);

    return made;
}

constexpr const char* searched = R"json([
  {"score": 0.9, "show": {"id": 179, "name": "The Wire", "language": "English", "genres": ["Drama", "Crime"],
   "status": "Ended", "premiered": "2002-06-02", "ended": "2008-03-09",
   "summary": "<p>Policja &amp; <b>Baltimore</b>:\n  handel   narkotykami.</p>",
   "network": {"id": 8, "name": "HBO", "country": {"name": "United States"}}, "webChannel": {"name": "Max"},
   "externals": {"tvrage": 4877, "thetvdb": 79126, "imdb": "tt0306414"},
   "image": {"medium": "https://static.tvmaze.com/uploads/images/medium_portrait/1/2.jpg",
             "original": "https://static.tvmaze.com/uploads/images/original_untouched/1/2.jpg"}}},
  {"score": 0.5, "show": {"id": 180, "name": "The Wire (2025)", "status": "Running", "premiered": "2025-01-01",
   "ended": "2026-01-01", "summary": "Bez < zamknięcia", "webChannel": {"name": "Sieć", "country": null}, "image": {"medium": "https://static.tvmaze.com/uploads/images/medium_portrait/9/9.jpg"}}},
  {"score": 0.4, "show": {"id": 181, "name": "Bez obrazu", "status": "Ended", "premiered": "2010-01-01", "ended": "2009-01-01", "image": null}},
  {"score": 0.1, "show": {"name": "bez numeru"}},
  {"score": 0.1}
])json";

constexpr const char* episodes = R"([
  {"id": 2, "name": "The Detail", "season": 1, "number": 2, "airdate": "2002-06-09", "runtime": 60, "summary": "<p>Drugi.</p>"},
  {"id": 1, "name": "The Target", "season": 1, "number": 1, "airdate": "2002-06-02", "runtime": 60, "summary": "<p>Pierwszy.</p>"},
  {"id": 99, "name": "Specjalny", "season": 1, "number": null, "type": "significant_special"},
  {"id": 13, "name": "Ebb Tide", "season": 2, "number": 1, "airdate": "2003-06-01", "runtime": 0, "summary": null},
  {"id": 14, "name": "", "season": 2, "number": 0}
])";

Candidate wire() {
    Candidate made;

    made.source = "tvmaze";
    made.id = "179";
    made.card.identity.kind = Kind::series;
    made.card.identity.title = "The Wire";

    return made;
}

}

// Szukanie idzie do `search/shows` z zakodowaną nazwą (roku TVmaze nie przyjmuje); kandydat to serial
// z rokiem premiery, zakresem tylko dla zakończonego (trwający z datą końca zakresu nie ma, koniec
// przed początkiem też nie), zarysem bez znaczników HTML (niedomknięty znacznik ucina resztę),
// gatunkami, stacją — a bez niej serwisem — jako wytwórnią, krajem stacji, IMDb i TVDB, plakatem
// w wersji `original`, a bez niej `medium`. Wynik bez numeru odpada. Tytuł jest zarazem oryginalnym.
// Inny rodzaj niż serial i pusta nazwa nie pytają wcale.
TRIAL("TVmaze: szukanie seriali daje kandydatów") {
    Stage stage;

    stage.web->said("/search/shows?q=The%20Wire", {answer(200, searched)});

    const std::vector<Candidate> found = stage.source->seek(series("The Wire"), polish).await();

    same(stage.web->requests.size(), std::size_t{1});
    same(stage.web->requests.front().url.host, std::string{"api.tvmaze.com"});
    ought(stage.web->requests.front().url.secure);
    same(found.size(), std::size_t{3});

    const Card& card = found.front().card;

    same(found.front().id, std::string{"179"});
    same(found.front().source, std::string{"tvmaze"});
    same(card.identity.kind, Kind::series);
    same(card.identity.title, std::string{"The Wire"});
    same(card.identity.years, (Years{2002, 2008}));
    same(*card.description.get<std::string>(Trait::original), std::string{"The Wire"});
    same(*card.description.get<std::string>(Trait::plot), std::string{"Policja & Baltimore : handel narkotykami."});
    same(*card.description.get<std::string>(Trait::status), std::string{"Ended"});
    same(*card.description.get<std::vector<std::string>>(Trait::genre), (std::vector<std::string>{"Drama", "Crime"}));
    same(*card.description.get<std::vector<std::string>>(Trait::studio), (std::vector<std::string>{"HBO"}));
    same(*card.description.get<std::vector<std::string>>(Trait::country), (std::vector<std::string>{"United States"}));

    const auto& ids = *card.description.get<std::map<std::string, std::string>>(Trait::ids);

    same(ids.at("tvmaze"), std::string{"179"});
    same(ids.at("imdb"), std::string{"tt0306414"});
    same(ids.at("tvdb"), std::string{"79126"});
    same(found.front().poster, std::string{"https://static.tvmaze.com/uploads/images/original_untouched/1/2.jpg"});

    same(found[1].card.identity.years, (Years{2025, std::nullopt}));
    same(*found[1].card.description.get<std::string>(Trait::plot), std::string{"Bez"});
    same(*found[1].card.description.get<std::vector<std::string>>(Trait::studio), (std::vector<std::string>{"Sieć"}));
    ought(!found[1].card.description.has(Trait::country));
    same(found[1].poster, std::string{"https://static.tvmaze.com/uploads/images/medium_portrait/9/9.jpg"});
    same(found[2].card.identity.years, (Years{2010, std::nullopt}));
    same(found[2].poster, std::string{});

    Identity film = series("The Wire");

    film.kind = Kind::movie;

    ought(stage.source->seek(film, polish).await().empty());
    ought(stage.source->seek(series(""), polish).await().empty());
    same(stage.web->requests.size(), std::size_t{1});
    ought(stage.source->suits(Kind::series));
    ought(!stage.source->suits(Kind::movie));
    same(stage.source->name(), std::string_view{"TVmaze"});
    same(stage.source->id(), std::string_view{"tvmaze"});
}

// Szczegóły z obsadą (`embed=cast`): osoba, rola i zdjęcie osoby, osoba bez nazwiska odpada, najwyżej
// dwadzieścia osób.
TRIAL("TVmaze: szczegóły z obsadą") {
    Stage stage;

    std::string crowd;

    for (int at = 0; at < 25; ++at) crowd += R"(, {"person": {"name": "Statysta )" + std::to_string(at) + R"("}, "character": {"name": "Tłum"}})";

    stage.web->said("/shows/179?embed=cast", {answer(200, R"({"id": 179, "name": "The Wire", "premiered": "2002-06-02",
      "_embedded": {"cast": [
        {"person": {"name": "Dominic West", "image": {"medium": "https://static.tvmaze.com/m/1.jpg"}}, "character": {"name": "McNulty"}},
        {"person": {"image": null}, "character": {"name": "Nikt"}},
        {"person": {"name": "Idris Elba", "image": null}, "character": null})" + crowd + R"(
      ]}})")});

    const Card card = stage.source->detail(wire(), polish).await();

    const auto& cast = *card.description.get<std::vector<Actor>>(Trait::cast);

    same(cast.size(), std::size_t{20});
    same(cast.front().name, std::string{"Dominic West"});
    same(cast.front().role, std::string{"McNulty"});
    same(cast.front().thumb, std::string{"https://static.tvmaze.com/m/1.jpg"});
    same(cast[1].role, std::string{});
    same(card.identity.years, (Years{2002, std::nullopt}));
}

// **Odcinki** z jednej listy na serial: dwa sezony to jedno zapytanie. Odcinek bez numeru (specjalny)
// i z zerem odpada, kolejność po numerze, tytuł jest oryginalnym, zarys bez znaczników, czas zero to
// brak czasu. Sezonu zerowego TVmaze nie zna i o niego nie pyta.
// **Odpowiedź z nagrania na żywo** (The Wire, przycięta): czas odcinka z `runtime`, a gdy serial
// ma odcinki różnej długości i `runtime` jest pusty — z `averageRuntime`.
TRIAL("TVmaze: serial z nagrania na żywo — czas odcinka") {
    Stage stage;

    stage.web->said("/shows/179?embed=cast", {answer(200, R"json({"id": 179, "name": "The Wire", "language": "English", "genres": ["Drama", "Crime"], "status": "Ended", "runtime": 60, "averageRuntime": 60, "premiered": "2002-06-02", "ended": "2008-03-09", "network": {"name": "HBO", "country": {"name": "United States"}}, "webChannel": null, "externals": {"imdb": "tt0306414", "thetvdb": 79126}, "summary": "<p>The first season of <b>The Wire</b> (2002) concentrated on the often-futile efforts of police to infiltrate a West Baltimore drug ring headed by Avon Barksda</p>", "_embedded": {"cast": [{"person": {"name": "Lance Reddick"}, "character": {"name": "Lt. Cedric Daniels"}}, {"person": {"name": "Sonja Sohn"}, "character": {"name": "Det. Shakima \"Kima\" Greggs"}}]}})json")});

    const Card card = stage.source->detail(wire(), polish).await();

    same(card.identity.title, std::string{"The Wire"});
    same(card.identity.years, (Years{2002, 2008}));
    same(*card.description.get<std::chrono::minutes>(Trait::runtime), std::chrono::minutes{60});
    same(*card.description.get<std::vector<std::string>>(Trait::studio), (std::vector<std::string>{"HBO"}));
    same(card.description.get<std::vector<Actor>>(Trait::cast)->size(), std::size_t{2});

    Stage uneven;

    uneven.web->said("/shows/179?embed=cast", {answer(200, R"json({"id": 179, "name": "The Wire", "premiered": "2002-06-02",
        "runtime": null, "averageRuntime": 58})json")});

    same(*uneven.source->detail(wire(), polish).await().description.get<std::chrono::minutes>(Trait::runtime),
         std::chrono::minutes{58});

    Stage none;

    none.web->said("/shows/179?embed=cast", {answer(200, R"json({"id": 179, "name": "The Wire", "runtime": 0})json")});

    ought(none.source->detail(wire(), polish).await().description.get<std::chrono::minutes>(Trait::runtime) == nullptr);
}

TRIAL("TVmaze: odcinki sezonu z jednej listy na serial") {
    Stage stage;

    stage.web->said("/shows/179/episodes", {answer(200, episodes)});

    const std::vector<Card> first = stage.source->episodes(wire(), 1, polish).await();
    const std::vector<Card> second = stage.source->episodes(wire(), 2, polish).await();

    same(stage.web->requests.size(), std::size_t{1});
    same(first.size(), std::size_t{2});
    same(first.front().identity.number, std::optional<int>{1});
    same(first.front().identity.title, std::string{"The Target"});
    same(*first.front().description.get<std::string>(Trait::original), std::string{"The Target"});
    same(*first.front().description.get<std::string>(Trait::plot), std::string{"Pierwszy."});
    same(*first.front().description.get<std::chrono::minutes>(Trait::runtime), std::chrono::minutes{60});
    same((first.front().description.get<std::map<std::string, std::string>>(Trait::ids)->at("tvmaze")), std::string{"1"});
    same(first.front().identity.parent->number, std::optional<int>{1});
    same(first.front().identity.parent->parent->title, std::string{"The Wire"});
    same(first[1].identity.title, std::string{"The Detail"});
    same(second.size(), std::size_t{1});
    ought(!second.front().description.has(Trait::plot));
    ought(!second.front().description.has(Trait::runtime));

    Candidate other = wire();

    other.id = "181";

    ought(stage.source->episodes(other, 0, polish).await().empty());
    same(stage.web->requests.size(), std::size_t{1});
}

// Odpowiedź inna niż 200 to zepsuta rozmowa — bez klucza nie ma odmowy klucza; 429 i 5xx ponawia
// kolejka. Odpowiedź, która nie jest listą, też jest zepsuta.
TRIAL("TVmaze: 404 i nie-lista to zepsuta rozmowa, 429 ponawia") {
    Stage stage;

    try {
        (void)stage.source->detail(wire(), polish).await();

        ought(false);
    } catch (const SourceTrouble& trouble) {
        same(trouble.why(), SourceTrouble::Why::broken);
    }

    stage.web->said("/search/shows?q=Lost", {answer(429, "{}"), answer(200, "[]")});

    ought(stage.source->seek(series("Lost"), polish).await().empty());

    stage.web->said("/search/shows?q=Odd", {answer(200, "{}")});

    try {
        (void)stage.source->seek(series("Odd"), polish).await();

        ought(false);
    } catch (const SourceTrouble& trouble) {
        same(trouble.why(), SourceTrouble::Why::broken);
    }

    stage.web->said("/shows/180/episodes", {answer(200, "{}")});

    Candidate other = wire();

    other.id = "180";

    try {
        (void)stage.source->episodes(other, 1, polish).await();

        ought(false);
    } catch (const SourceTrouble& trouble) {
        same(trouble.why(), SourceTrouble::Why::broken);
    }

    stage.web->said("/search/shows?q=Bad", {answer(200, "nie JSON")});

    try {
        (void)stage.source->seek(series("Bad"), polish).await();

        ought(false);
    } catch (const SourceTrouble& trouble) {
        same(trouble.why(), SourceTrouble::Why::broken);
    }
}

// Plakat tylko z hosta obrazów TVmaze, przez HTTPS, pod ścieżką z adresu; adres obcy, z `..` albo ze
// znakami spoza zestawu jest odrzucany bez pytania.
TRIAL("TVmaze: plakat z hosta obrazów, obcy adres odrzucony") {
    Stage stage;

    stage.web->said("/uploads/images/original_untouched/1/2.jpg", {answer(200, "obraz")});

    Candidate one = wire();

    one.poster = "https://static.tvmaze.com/uploads/images/original_untouched/1/2.jpg";

    same(talcite::text(stage.source->poster(one).await()), std::string{"obraz"});
    same(stage.web->requests.front().url.host, std::string{"static.tvmaze.com"});
    ought(stage.web->requests.front().url.secure);

    for (const char* address : {"https://evil.example/uploads/images/a.jpg", "https://static.tvmaze.com/uploads/images/../x.jpg",
                                "https://static.tvmaze.com/uploads/images/a b.jpg", "https://static.tvmaze.com/uploads/images/",
                                "http://static.tvmaze.com/uploads/images/a.jpg"}) {
        one.poster = address;

        try {
            (void)stage.source->poster(one).await();

            ought(false);
        } catch (const SourceTrouble& trouble) {
            same(trouble.why(), SourceTrouble::Why::broken);
        }
    }

    same(stage.web->requests.size(), std::size_t{1});
}
