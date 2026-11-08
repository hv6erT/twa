#include "twa/source.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "twa/codecs.hpp"

#include "anilist/anilist.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The AniList source on a fake fetcher: every POST takes the next recorded answer in turn, and with
// none left the answer is 404. The response shapes come from the AniList API, cut down to what the
// source reads. Nothing goes to the network.

using namespace twa::shelf;

namespace {

namespace anilist = twa::sources::anilist;

// A response with the status and the body.
talcite::net::Response answer(int status, const std::string& body) {
    talcite::net::Response made;

    made.status = status;
    made.body = talcite::bytes(body);

    return made;
}

// A fake fetcher that answers POSTs with recorded answers in turn and GETs with images, keeping every
// request.
class Recorded : public Fetcher {
public:
    // The fetcher's name.
    [[nodiscard]] std::string_view name() const override { return "recorded"; }

    // Adds the next answers to POSTs.
    void said(std::vector<talcite::net::Response> answers) {
        const std::lock_guard<std::mutex> held{guard_};

        for (talcite::net::Response& one : answers) posts_.push_back(std::move(one));
    }

    // Keeps the request and answers with an image body for the AniList image host, 404 otherwise.
    [[nodiscard]] talcite::Promise<talcite::net::Response> get(talcite::net::Request request) override {
        const talcite::net::Response got = request.url.host == "s4.anilist.co" ? answer(200, "obraz") : answer(404, "{}");

        {
            const std::lock_guard<std::mutex> held{guard_};

            requests.push_back(std::move(request));
        }

        return talcite::ready(talcite::net::Response(got));
    }

    // Keeps the request and answers with the next recorded answer, or 404 when none is left.
    [[nodiscard]] talcite::Promise<talcite::net::Response> post(talcite::net::Request request) override {
        talcite::net::Response got = answer(404, "{}");

        {
            const std::lock_guard<std::mutex> held{guard_};

            requests.push_back(std::move(request));

            if (!posts_.empty()) {
                got = posts_.front();
                posts_.pop_front();
            }
        }

        return talcite::ready(talcite::net::Response(got));
    }

    std::vector<talcite::net::Request> requests;

private:
    std::mutex guard_;
    std::deque<talcite::net::Response> posts_;
};

// A fetcher that only fetches: POST stays with the default refusal.
class Plain : public Fetcher {
public:
    // The fetcher's name.
    [[nodiscard]] std::string_view name() const override { return "plain"; }

    // Answers every GET with 404.
    [[nodiscard]] talcite::Promise<talcite::net::Response> get(talcite::net::Request) override {
        return talcite::ready(talcite::net::Response(answer(404, "{}")));
    }
};

struct Stage {
    std::shared_ptr<Recorded> web = std::make_shared<Recorded>();
    std::shared_ptr<Source> source = anilist::source(talcite::Seam<Fetcher>{web}, twa::codecs::json(),
                                                     anilist::Setting{1, 3, std::chrono::milliseconds{1}, std::chrono::milliseconds{0}});
};

const Tongue polish{"pl-PL", "en-US"};

// An identity of the kind with the title.
Identity wanted(Kind kind, std::string title) {
    Identity made;

    made.kind = kind;
    made.title = std::move(title);

    return made;
}

// The body of a request as text.
std::string text_of(const talcite::net::Request& one) { return talcite::text(one.body); }

constexpr const char* searched = R"json({"data": {"Page": {"media": [
  {"id": 199, "idMal": 199, "format": "MOVIE", "status": "FINISHED", "episodes": 1, "duration": 125, "seasonYear": 2001,
   "countryOfOrigin": "JP", "genres": ["Adventure", "Fantasy"],
   "title": {"romaji": "Sen to Chihiro no Kamikakushi", "english": "Spirited Away", "native": "千と千尋の神隠し"},
   "startDate": {"year": 2001, "month": 7, "day": 20}, "endDate": {"year": 2001, "month": 7, "day": 20},
   "description": "Chihiro<br><br>wanders <i>into</i> a world &amp; more.",
   "coverImage": {"extraLarge": "https://s4.anilist.co/file/anilistcdn/media/anime/cover/large/bx199.jpg", "large": null},
   "studios": {"nodes": [{"name": "Studio Ghibli"}]}},
  {"id": 1, "idMal": 1, "format": "TV", "status": "FINISHED", "episodes": 26, "duration": 24, "seasonYear": 1998,
   "countryOfOrigin": "JP", "genres": ["Action"],
   "title": {"romaji": "Cowboy Bebop", "english": "Cowboy Bebop", "native": "カウボーイビバップ"},
   "startDate": {"year": 1998, "month": 4, "day": 3}, "endDate": {"year": 1999, "month": 4, "day": 24},
   "description": null, "coverImage": {"extraLarge": null, "large": "https://s4.anilist.co/file/anilistcdn/media/anime/cover/medium/1.jpg"},
   "studios": {"nodes": []}},
  {"id": 5, "idMal": null, "format": "MUSIC", "title": {"romaji": "Piosenka"}},
  {"id": 7, "format": "TV", "status": "RELEASING", "title": {"romaji": "Nanatsu", "english": null, "native": "七つ"},
   "startDate": {"year": null, "month": null, "day": null}, "seasonYear": 2024, "countryOfOrigin": "XX"}
]}}})json";

// The candidate for Spirited Away, AniList id 199.
Candidate spirited() {
    Candidate made;

    made.source = "anilist";
    made.id = "199";
    made.card.identity = wanted(Kind::movie, "Spirited Away");

    return made;
}

}

// A search is a POST of a GraphQL query with the title in its variables to graphql.anilist.co. A
// film is a movie and a TV entry a series; music videos are left out. The English title leads and
// the romanized one is the original beside it, or the native one when the two are the same; without
// an English title the romanized one leads and the native one is the original. Years, the premiere, the runtime, genres, the studio, the
// country, the outline without tags, the AniList and MyAnimeList ids and the poster come along.
TRIAL("AniList: a search is a GraphQL POST and gives films and series") {
    Stage stage;

    stage.web->said({answer(200, searched)});

    const std::vector<Candidate> found = stage.source->seek(wanted(Kind::movie, "Spirited Away"), polish).get();

    SAME(stage.web->requests.size(), std::size_t{1});

    const talcite::net::Request& asked = stage.web->requests.front();

    SAME(asked.method, std::string{"POST"});
    SAME(asked.url.host, std::string{"graphql.anilist.co"});
    SAME(asked.url.target, std::string{"/"});
    OUGHT(text_of(asked).find("\"search\"") != std::string::npos && text_of(asked).find("\"Spirited Away\"") != std::string::npos);
    OUGHT(text_of(asked).find("type: ANIME") != std::string::npos);
    OUGHT(std::any_of(asked.headers.begin(), asked.headers.end(), [](const talcite::net::Header& one) {
        return one.name == "Content-Type" && one.value == "application/json";
    }));

    SAME(found.size(), std::size_t{3});

    const Candidate& film = found[0];

    SAME(film.source, std::string{"anilist"});
    SAME(film.id, std::string{"199"});
    SAME(film.card.identity.kind, Kind::movie);
    SAME(film.card.identity.title, std::string{"Spirited Away"});
    SAME(*film.card.description.get<std::string>(Trait::original), std::string{"Sen to Chihiro no Kamikakushi"});
    OUGHT(film.card.identity.years.from == std::optional<int>{2001});
    OUGHT(!film.card.identity.years.to.has_value());
    OUGHT(*film.card.description.get<std::chrono::minutes>(Trait::runtime) == std::chrono::minutes{125});
    SAME(*film.card.description.get<std::string>(Trait::plot), std::string{"Chihiro wanders into a world & more."});
    SAME(film.card.description.get<std::vector<std::string>>(Trait::studio)->front(), std::string{"Studio Ghibli"});
    SAME(film.card.description.get<std::vector<std::string>>(Trait::country)->front(), std::string{"Japan"});
    SAME(film.card.description.get<std::vector<std::string>>(Trait::genre)->size(), std::size_t{2});

    const auto& ids = *film.card.description.get<std::map<std::string, std::string>>(Trait::ids);

    SAME(ids.at("anilist"), std::string{"199"});
    SAME(ids.at("mal"), std::string{"199"});
    SAME(film.poster, std::string{"https://s4.anilist.co/file/anilistcdn/media/anime/cover/large/bx199.jpg"});

    const Candidate& series = found[1];

    SAME(series.card.identity.kind, Kind::series);
    SAME(series.card.identity.title, std::string{"Cowboy Bebop"});
    OUGHT(series.card.identity.years.from == std::optional<int>{1998});
    OUGHT(series.card.identity.years.to == std::optional<int>{1999});
    SAME(*series.card.description.get<std::string>(Trait::status), std::string{"Ended"});
    SAME(*series.card.description.get<std::string>(Trait::original), std::string{"カウボーイビバップ"});
    SAME(series.poster, std::string{"https://s4.anilist.co/file/anilistcdn/media/anime/cover/medium/1.jpg"});
    OUGHT(series.card.description.get<std::string>(Trait::plot) == nullptr);

    const Candidate& running = found[2];

    SAME(running.card.identity.title, std::string{"Nanatsu"});
    SAME(*running.card.description.get<std::string>(Trait::original), std::string{"七つ"});
    OUGHT(running.card.identity.years.from == std::optional<int>{2024});
    OUGHT(!running.card.identity.years.to.has_value());
    SAME(*running.card.description.get<std::string>(Trait::status), std::string{"Continuing"});
    OUGHT(running.card.description.get<std::vector<std::string>>(Trait::country) == nullptr);
    OUGHT(running.card.description.get<std::map<std::string, std::string>>(Trait::ids)->count("mal") == 0);

    SAME(stage.source->name(), std::string_view{"AniList"});
    SAME(stage.source->id(), std::string_view{"anilist"});
    OUGHT(stage.source->suits(Kind::movie) && stage.source->suits(Kind::series) && !stage.source->suits(Kind::album));
    SAME(stage.source->address(film.card), std::string{"https://anilist.co/anime/199"});

    // An album, or a title-less identity, asks nobody.
    OUGHT(stage.source->seek(wanted(Kind::album, "Spirited Away"), polish).get().empty());
    OUGHT(stage.source->seek(wanted(Kind::movie, ""), polish).get().empty());
    SAME(stage.web->requests.size(), std::size_t{1});
}

// Details ask by the AniList id and add the characters with their Japanese voice actors: the actor
// is the person, the character the role; an edge without a voice actor gives no one.
TRIAL("AniList: details add the voice actors as the cast") {
    Stage stage;

    stage.web->said({answer(200, R"json({"data": {"Media":
      {"id": 199, "format": "MOVIE", "title": {"romaji": "Sen to Chihiro no Kamikakushi", "english": "Spirited Away"},
       "characters": {"edges": [
         {"node": {"name": {"full": "Chihiro Ogino"}}, "voiceActors": [{"name": {"full": "Rumi Hiiragi"}, "image": {"medium": "https://s4.anilist.co/a.png"}}]},
         {"node": {"name": {"full": "Bez głosu"}}, "voiceActors": []},
         {"node": {"name": {"full": "Haku"}}, "voiceActors": [{"name": {"full": "Miyu Irino"}, "image": null}]}]}}}})json")});

    const Card made = stage.source->detail(spirited(), polish).get().card;

    OUGHT(text_of(stage.web->requests.front()).find("199") != std::string::npos);
    OUGHT(text_of(stage.web->requests.front()).find("voiceActors(language: JAPANESE)") != std::string::npos);

    const auto& cast = *made.description.get<std::vector<Actor>>(Trait::cast);

    SAME(cast.size(), std::size_t{2});
    SAME(cast[0].name, std::string{"Rumi Hiiragi"});
    SAME(cast[0].role, std::string{"Chihiro Ogino"});
    SAME(cast[0].thumb, std::string{"https://s4.anilist.co/a.png"});
    SAME(cast[1].name, std::string{"Miyu Irino"});
    SAME(cast[1].thumb, std::string{});
}

// An id the item carries finds the entry: the AniList id first, else the MyAnimeList one; a missing
// entry (AniList answers 404) is no candidate, and without either id nobody is asked.
TRIAL("AniList: an AniList or MyAnimeList id finds the entry, a missing one finds nothing") {
    Stage stage;

    stage.web->said({answer(200, R"json({"data": {"Media": {"id": 1, "format": "TV", "title": {"english": "Cowboy Bebop"}}}})json"),
                     answer(404, R"json({"errors": [{"message": "Not Found.", "status": 404}], "data": {"Media": null}})json")});

    const std::vector<Candidate> found = stage.source->identified({{"mal", "1"}, {"imdb", "tt0213338"}}, polish).get();

    SAME(found.size(), std::size_t{1});
    SAME(found.front().id, std::string{"1"});
    OUGHT(text_of(stage.web->requests[0]).find("Media(idMal: $id") != std::string::npos);

    OUGHT(stage.source->identified({{"anilist", "999999"}}, polish).get().empty());
    OUGHT(text_of(stage.web->requests[1]).find("Media(id: $id") != std::string::npos);

    OUGHT(stage.source->identified({{"imdb", "tt0213338"}}, polish).get().empty());
    OUGHT(stage.source->identified({{"anilist", "1x"}}, polish).get().empty());
    SAME(stage.web->requests.size(), std::size_t{2});
}

// An answer with errors is a broken exchange with AniList's message; 429 is retried; another status
// is a broken exchange carrying the status; a body that is not JSON is broken too.
TRIAL("AniList: errors, a retried 429, another status and a body that is not JSON") {
    Stage stage;

    stage.web->said({answer(200, R"json({"errors": [{"message": "Invalid query"}], "data": null})json")});

    try {
        (void)stage.source->seek(wanted(Kind::series, "Lost"), polish).get();

        OUGHT(false);
    } catch (const SourceTrouble& trouble) {
        SAME(trouble.why(), SourceTrouble::Why::broken);
        SAME(std::string{trouble.what()}, std::string{"AniList refused: Invalid query."});
    }

    stage.web->said({answer(429, "{}"), answer(200, R"json({"data": {"Page": {"media": []}}})json")});

    OUGHT(stage.source->seek(wanted(Kind::series, "Lost"), polish).get().empty());

    stage.web->said({answer(500, "{}"), answer(500, "{}"), answer(403, "{}")});

    try {
        (void)stage.source->seek(wanted(Kind::series, "Lost"), polish).get();

        OUGHT(false);
    } catch (const SourceTrouble& trouble) {
        OUGHT(trouble.status() == std::optional<int>{403});
    }

    stage.web->said({answer(200, "nie JSON")});

    try {
        (void)stage.source->seek(wanted(Kind::series, "Lost"), polish).get();

        OUGHT(false);
    } catch (const SourceTrouble& trouble) {
        SAME(trouble.why(), SourceTrouble::Why::broken);
    }
}

// A poster only from the AniList image host, over HTTPS, at the path from the address; a foreign
// address is rejected without asking anybody. A fetcher that cannot POST makes every question a
// broken exchange.
TRIAL("AniList: a poster from the image host, a foreign address and a fetcher without POST") {
    Stage stage;

    Candidate one = spirited();

    one.poster = "https://s4.anilist.co/file/anilistcdn/media/anime/cover/large/bx199.jpg";

    const talcite::Bytes got = stage.source->poster(one).get();

    SAME(talcite::text(got), std::string{"obraz"});
    SAME(stage.web->requests.front().url.host, std::string{"s4.anilist.co"});
    SAME(stage.web->requests.front().url.target, std::string{"/file/anilistcdn/media/anime/cover/large/bx199.jpg"});

    for (const char* foreign : {"https://example.com/file/anilistcdn/a.jpg", "https://s4.anilist.co/file/anilistcdn/../a.jpg",
                                "http://s4.anilist.co/file/anilistcdn/a.jpg"}) {
        one.poster = foreign;

        try {
            (void)stage.source->poster(one).get();

            OUGHT(false);
        } catch (const SourceTrouble& trouble) {
            SAME(trouble.why(), SourceTrouble::Why::broken);
        }
    }

    const std::shared_ptr<Source> plain = anilist::source(talcite::Seam<Fetcher>{std::make_shared<Plain>()}, twa::codecs::json(),
                                                          anilist::Setting{1, 1, std::chrono::milliseconds{1}, std::chrono::milliseconds{0}});

    try {
        (void)plain->seek(wanted(Kind::movie, "Akira"), polish).get();

        OUGHT(false);
    } catch (const SourceTrouble& trouble) {
        SAME(std::string{trouble.what()}, std::string{"This fetcher does not send POST."});
    }
}

// An AniList address names the anime, as the site shows it and as `address` writes it; it does not
// say film or series, so it is the kind looked for, and a series when AniList does not serve that
// kind. A manga, a character or another host point at nothing, and nothing is asked.
TRIAL("AniList: an address of an anime points at it in the kind looked for, other addresses at nothing") {
    Stage stage;

    const std::optional<std::vector<Candidate>> film = linked_by(*stage.source, "https://anilist.co/anime/199/Sen-to-Chihiro-no-Kamikakushi/", Kind::movie);

    OUGHT(film.has_value() && film->size() == 1);
    SAME(film->front().id, std::string{"199"});
    SAME(film->front().source, std::string{"anilist"});
    SAME(film->front().card.identity.kind, Kind::movie);

    SAME(linked_by(*stage.source, "anilist.co/anime/21", Kind::series)->front().card.identity.kind, Kind::series);
    SAME(linked_by(*stage.source, "anilist.co/anime/21", Kind::album)->front().card.identity.kind, Kind::series);

    OUGHT(!linked_by(*stage.source, "https://anilist.co/manga/30013/One-Piece", Kind::series));
    OUGHT(!linked_by(*stage.source, "https://anilist.co/character/40/Luffy", Kind::series));
    OUGHT(!linked_by(*stage.source, "https://anilist.co/anime/", Kind::series));
    OUGHT(!linked_by(*stage.source, "https://myanimelist.net/anime/21", Kind::series));
    SAME(stage.web->requests.size(), std::size_t{0});
}
