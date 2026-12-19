#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/text.hpp"
#include "tal/scene.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "inquiry.hpp"
#include "folder.hpp"
#include "intakeform.hpp"
#include "library.hpp"
#include "links.hpp"
#include "options.hpp"
#include "properties.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "seeking.hpp"
#include "seeksections.hpp"
#include "shelving.hpp"
#include "sources.hpp"
#include "tidying.hpp"

// The works named by the addresses of their pages: what an address tells (`link_of`), the window
// that searches the sources asking for the work by the number of a link typed in place of its title
// (of a source, or of a site Wikidata keeps the numbers of), falling back to the title and the year
// the address spells, and saying of an address it does not know that it does not; the window of
// albums asking MusicBrainz by the address of a release, of a group or of a page it links.

namespace {

using namespace std::chrono_literals;
using tal::Path;
using tal::testing::Scene;
using twa::Link;
using twa::trial::Desk;

// The work the address `text` names, with what the trials look at: its kind and number, its site,
// its form, its season and episode, its title and year.
Link linked(const std::string& text) { return twa::link_of(text).value_or(Link{{"none", "none"}}); }

// The search of the sources `sources` for the file `name` (`WorkSeeking`), its parts shown in a
// window of their own on `scene`, as the pane shows them.
struct Searching {
    Searching(Desk& desk, Scene& scene, std::vector<std::shared_ptr<twa::Source>> sources, const std::string& name)
        : document(scene.time()), seeking(known_of(name), twa::Server::jellyfin, twa::Titling::original_latin, std::make_shared<twa::Inquiry>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, std::move(sources))) {
        auto form = std::make_shared<tal::Form>("seek");

        seek = &form->body().children().add<twa::SeekSection>();
        results = &form->body().children().add<twa::ResultsSection>();
        detail = &form->body().children().add<twa::DetailSection>();
        seek->bind(&seeking);
        results->bind(&seeking);
        heard = seeking.on<twa::SeekingChanged>([this](twa::SeekingChanged&) { show(); });
        (void)document.children().add<tal::Layers>().open(form);
        scene.show(document);
        seeking.search();
        UNTIL(desk.loop, !seeking.searching());
        scene.wait(0ms);
    }

    // What the disk says of a file named `name`, nothing settled.
    static twa::Recognized known_of(const std::string& name) {
        twa::Recognized made;

        made.standing = twa::Standing::unknown;
        made.now = name;
        made.name = twa::named(Path{name}, 2026);

        return made;
    }

    // Every part as the seeking stands.
    void show() {
        seek->show();
        results->show(std::nullopt);
        detail->show(seeking, results->candidate(), results->place());
    }

    // `text` searched in place of the title, once it is.
    void type(Desk& desk, Scene& scene, std::string text) {
        seeking.search_for(std::move(text));
        UNTIL(desk.loop, !seeking.searching());
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    tal::Document document;
    twa::WorkSeeking seeking;
    twa::SeekSection* seek = nullptr;
    twa::ResultsSection* results = nullptr;
    twa::DetailSection* detail = nullptr;
    tal::Hook heard;
};

// How many questions to the web `desk` holds whose address holds `piece`.
std::ptrdiff_t asked(const Desk& desk, const std::string& piece) {
    return std::count_if(desk.web->asked.begin(), desk.web->asked.end(), [&piece](const tal::net::Request& one) { return one.url.text().find(piece) != std::string::npos; });
}

}

// Each site by its address: TMDB with the form and the episode of its page, IMDb in its forms and
// as a bare number, Wikidata, TVmaze, AniList; Filmweb with its title and year in the address (the
// "+" of its spaces), Letterboxd, Rotten Tomatoes, Metacritic, Trakt, MyAnimeList, TheTVDB by its
// number or by its name only, Kinopoisk, AlloCiné, Douban, an article of Wikipedia (escaped, with
// what its brackets say); MusicBrainz, music. What is no address of a work is none: a title, a
// name of a file, the front page of a site, another site; of these the addresses are told apart,
// and the sites of music are named. U4: a site declined in the line of an address ("Z adresu
// Filmwebu"), one that does not change as it is.
TRIAL("Links: the address of a work at each site, its number, form, title and year") {
    const Link tmdb = linked("https://www.themoviedb.org/movie/4780-obsession");

    SAME(tmdb.number, (twa::Identity{"tmdb", "4780"}));
    SAME(tmdb.site, std::string{"TMDB"});
    SAME(tmdb.form, std::optional<twa::Form>{twa::Form::film});
    OUGHT(!tmdb.music);

    const Link episode = linked("themoviedb.org/tv/1399-game-of-thrones/season/1/episode/2?language=pl");

    SAME(episode.number, (twa::Identity{"tmdb", "1399"}));
    SAME(episode.form, std::optional<twa::Form>{twa::Form::series});
    SAME(episode.season, std::optional<int>{1});
    SAME(episode.episode, std::optional<int>{2});
    SAME(linked("https://www.themoviedb.org/tv/1399/season/1").season, std::optional<int>{});

    for (const std::string text : {"https://m.imdb.com/title/tt0074554/", "https://www.imdb.com/pl/title/tt0074554/?ref_=nv_sr_srsg_0", " tt0074554 ", "HTTPS://WWW.IMDB.COM/title/tt0074554"})
        SAME(linked(text).number, (twa::Identity{"imdb", "tt0074554"}));

    SAME(linked("https://www.wikidata.org/wiki/Q1636264").number, (twa::Identity{"wikidata", "Q1636264"}));
    SAME(linked("Q1636264").number, (twa::Identity{"wikidata", "Q1636264"}));
    SAME(linked("https://www.tvmaze.com/shows/82/game-of-thrones").number, (twa::Identity{"tvmaze", "82"}));
    SAME(linked("https://anilist.co/anime/21/One-Piece/").number, (twa::Identity{"anilist", "21"}));

    const Link filmweb = linked("https://www.filmweb.pl/film/Ojciec+chrzestny-1972-1080");

    SAME(filmweb.number, (twa::Identity{"filmweb", "1080"}));
    SAME(filmweb.site, std::string{"Filmweb"});
    SAME(filmweb.title, std::string{"Ojciec chrzestny"});
    SAME(filmweb.year, std::optional<int>{1972});
    SAME(linked("https://www.filmweb.pl/serial/Gra+o+tron-2011-476848").form, std::optional<twa::Form>{twa::Form::series});
    SAME(linked("https://www.filmweb.pl/film/Ida-2013-%C5%81%C3%B3d%C5%BA-123").title, std::string{"Ida-2013-Łódź"});

    const Link letterboxd = linked("https://letterboxd.com/film/obsession-1976/");

    SAME(letterboxd.number, (twa::Identity{"letterboxd", "obsession-1976"}));
    SAME(letterboxd.title, std::string{"obsession"});
    SAME(letterboxd.year, std::optional<int>{1976});
    SAME(linked("https://letterboxd.com/film/1917/").title, std::string{"1917"});
    SAME(linked("https://letterboxd.com/film/1917/").year, std::optional<int>{});

    const Link tomatoes = linked("https://www.rottentomatoes.com/m/the_thing");

    SAME(tomatoes.number, (twa::Identity{"rottentomatoes", "m/the_thing"}));
    SAME(tomatoes.title, std::string{"the thing"});
    SAME(linked("https://www.metacritic.com/tv/breaking-bad/").number, (twa::Identity{"metacritic", "tv/breaking-bad"}));
    SAME(linked("https://trakt.tv/movies/obsession-1976").year, std::optional<int>{1976});

    const Link anime = linked("https://myanimelist.net/anime/21/One_Piece");

    SAME(anime.number, (twa::Identity{"myanimelist", "21"}));
    SAME(anime.title, std::string{"One Piece"});

    const Link tvdb = linked("https://thetvdb.com/series/breaking-bad");

    SAME(tvdb.number, twa::Identity{});
    SAME(tvdb.title, std::string{"breaking bad"});
    SAME(tvdb.form, std::optional<twa::Form>{twa::Form::series});
    SAME(linked("https://thetvdb.com/dereferrer/series/81189").number, (twa::Identity{"thetvdb", "81189"}));
    SAME(linked("https://www.kinopoisk.ru/film/326/").number, (twa::Identity{"kinopoisk", "326"}));
    SAME(linked("https://www.allocine.fr/film/fichefilm_gen_cfilm=4780.html").number, (twa::Identity{"allocine", "4780"}));
    SAME(linked("https://movie.douban.com/subject/1292052/").number, (twa::Identity{"douban", "1292052"}));

    const Link article = linked("https://pl.m.wikipedia.org/wiki/Obsesja_(film_1976)");

    SAME(article.number, (twa::Identity{"wikipedia", "pl:Obsesja (film 1976)"}));
    SAME(article.title, std::string{"Obsesja"});
    SAME(article.year, std::optional<int>{1976});
    SAME(article.form, std::optional<twa::Form>{twa::Form::film});
    SAME(linked("https://pl.wikipedia.org/wiki/%C5%81%C3%B3d%C5%BA").title, std::string{"Łódź"});
    SAME(linked("https://en.wikipedia.org/wiki/Breaking_Bad_(TV_series)").form, std::optional<twa::Form>{twa::Form::series});

    const Link release = linked("https://musicbrainz.org/release/5F1A92C4-8D3E-4B7A-9C21-0E6D3F8B2A10");

    SAME(release.number, (twa::Identity{"musicbrainz", "5f1a92c4-8d3e-4b7a-9c21-0e6d3f8b2a10"}));
    OUGHT(release.music);
    SAME(linked("https://musicbrainz.org/release-group/5f1a92c4-8d3e-4b7a-9c21-0e6d3f8b2a10").number.kind, std::string{"musicbrainz-group"});

    for (const std::string text : {"Obsesja", "Mr. Robot", "Ocean's.Eleven.2001.mkv", "https://www.rottentomatoes.com/", "https://example.com/m/x", "https://www.imdb.com/name/nm0000233/",
                                   "https://musicbrainz.org/release/123", "tt", "Q", "Quo vadis"})
        OUGHT(!twa::link_of(text).has_value());

    for (const std::string text : {"https://example.com/m/x", "www.example.com", "example.com/film/x", "http://localhost.test"}) OUGHT(twa::address_like(text));

    for (const std::string text : {"Obsesja", "example.com", "Mr. Robot", "a b.com/x", ""}) OUGHT(!twa::address_like(text));

    SAME(twa::site_of("https://www.discogs.com/release/123-Band-Jeden"), std::string{"Discogs"});
    SAME(twa::site_of("https://band.bandcamp.com/album/jeden"), std::string{"Bandcamp"});
    SAME(twa::site_of("https://open.spotify.com/album/x"), std::string{"Spotify"});
    SAME(twa::site_of("https://www.example.com/x"), std::string{"example.com"});
    SAME(twa::site_of("https://www.themoviedb.org/movie/4780"), std::string{"TMDB"});

    SAME(twa::site_genitive("IMDb"), std::string{"IMDb"});
    SAME(twa::site_genitive("Filmweb"), twa::said::search::site_filmweb());
    SAME(twa::said::search::from_link_film(twa::site_genitive("Filmweb"), "123"), std::string{"From the Filmweb address: film number 123"});
}

// A link of TMDB typed in place of the title: TMDB alone is asked, by the number, not by the title
// (the line of the sources says so, Wikidata, which knows numbers of TMDB too, not asked); the
// line under the title says what the address gives, the work is certain, the address speaks for
// it beside what the file says; chosen, it names the file by its own title and year.
TRIAL("Linking: a link of TMDB asks TMDB for its work, chosen by Enter") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/search/movie?include_adult=false&query=Obsesja", 200, R"({"results": []})"},
                        {"/movie/4780?append_to_response=release_dates", 200,
                         R"({"id": 4780, "title": "Obsesja", "original_title": "Obsession", "release_date": "1976-08-01", "runtime": 98})"},
                        {"/movie/4780?append_to_response=credits", 200, R"({"id": 4780, "overview": "Biznesmen traci żonę.", "credits": {"crew": [{"job": "Director", "name": "Brian De Palma"}]}})"}};

    Searching shown{desk, scene, {std::make_shared<twa::TmdbSource>(), std::make_shared<twa::WikidataSource>()}, "Obsesja.mkv"};
    const std::ptrdiff_t titled = asked(desk, "query=");
    const std::ptrdiff_t wikidata = asked(desk, "wikidata");

    OUGHT(shown.seeking.found().candidates.empty());

    shown.type(desk, scene, "https://www.themoviedb.org/movie/4780-obsession");

    SAME(asked(desk, "query="), titled);
    SAME(asked(desk, "wikidata"), wikidata);
    SAME(*shown.seek->clues().text, twa::said::search::from_link_film("TMDB", "4780"));
    SAME(*shown.seek->sources().text, twa::said::search::answered("TMDB", "1") + " · " + twa::said::search::by_link());
    SAME(shown.seeking.found().candidates.size(), std::size_t{1});
    SAME(shown.seeking.found().judged.verdict, twa::Verdict::certain);
    OUGHT(shown.seeking.found().identified);
    OUGHT(shown.detail->evidence().find(twa::said::search::link_evidence("TMDB", "4780")) != std::string::npos);

    if (shown.seeking.order().empty()) return;

    const twa::Recognized named = shown.seeking.chosen(shown.seeking.order().front());

    SAME(named.name.title, std::string{"Obsession"});
    SAME(named.name.year, std::optional<int>{1976});
    SAME(named.consulted->best()->id, std::string{"4780"});
}

// A link of Filmweb: Wikidata finds the film by the number of Filmweb (P5032) and gives its numbers
// at IMDb and TMDB, and TMDB, before it, is asked by its own; the two are one result, of TMDB,
// that both know. A number Wikidata does not know: the title and the year the address spells are
// searched (the year in its field; of that year, then of every year), the line under the title
// saying so with who did not know it.
TRIAL("Linking: Filmweb through Wikidata, then TMDB by its number; unknown, by its title") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/search/movie?include_adult=false&query=Obsesja", 200, R"({"results": []})"},
                        {"/search/movie?include_adult=false&query=Nieznany", 200, R"({"results": []})"},
                        {"haswbstatement%3AP5032%3D4880", 200, R"({"query": {"search": [{"title": "Q1"}]}})"},
                        {"haswbstatement%3AP5032%3D5", 200, R"({"query": {"search": []}})"},
                        {"wbgetentities", 200, R"json({"entities": {"Q1": {"labels": {"pl": {"value": "Obsesja"}},
                             "claims": {"P31": [{"mainsnak": {"datavalue": {"value": {"id": "Q11424"}}}}],
                                        "P577": [{"mainsnak": {"datavalue": {"value": {"time": "+1976-08-01T00:00:00Z"}}}}],
                                        "P345": [{"mainsnak": {"datavalue": {"value": "tt0074554"}}}],
                                        "P4947": [{"mainsnak": {"datavalue": {"value": "4780"}}}]}}}})json"},
                        {"/movie/4780?append_to_response=release_dates", 200,
                         R"({"id": 4780, "title": "Obsesja", "original_title": "Obsession", "release_date": "1976-08-01", "runtime": 98})"}};

    Searching shown{desk, scene, {std::make_shared<twa::TmdbSource>(), std::make_shared<twa::WikidataSource>()}, "Obsesja.mkv"};

    shown.type(desk, scene, "https://www.filmweb.pl/film/Obsesja-1976-4880");

    SAME(*shown.seek->clues().text, twa::said::search::from_link_film(twa::site_genitive("Filmweb"), "4880"));
    SAME(shown.seeking.found().candidates.size(), std::size_t{1});

    if (shown.seeking.found().candidates.empty()) return;

    const twa::Candidate& one = shown.seeking.found().candidates.front();

    SAME(one.source, std::string{"tmdb"});
    SAME(one.id, std::string{"4780"});
    SAME(one.also_at, std::vector<std::string>{"wikidata"});
    SAME(asked(desk, "/find/"), std::ptrdiff_t{0});
    SAME(*shown.seek->sources().text,
         twa::said::search::answered("TMDB", "1") + "   " + twa::said::search::answered("Wikidata", "1") + " · " + twa::said::search::by_link());
    OUGHT(shown.detail->evidence().find(twa::said::search::link_evidence("Filmweb", "4880")) != std::string::npos);

    shown.type(desk, scene, "https://www.filmweb.pl/film/Nieznany-1999-5");

    SAME(*shown.seek->year().text, std::string{"1999"});
    SAME(*shown.seek->clues().text, twa::said::search::from_link_title_year(twa::site_genitive("Filmweb"), "Nieznany", "1999") + " · " + twa::said::search::link_unknown(1, "Wikidata"));
    SAME(asked(desk, "query=Nieznany&year=1999"), std::ptrdiff_t{1});
    SAME(asked(desk, "query=Nieznany"), std::ptrdiff_t{2});
    OUGHT(shown.seeking.found().candidates.empty());
    OUGHT(scene.where(twa::said::search::none()).has_value());
}

// A link of TMDB to an episode: the series found is sought as a series, the line under the title
// saying the episode, which names the file once the series is chosen.
TRIAL("Linking: a link of an episode names the file by that episode") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/search/tv?include_adult=false&query=Gra", 200, R"({"results": []})"},
                        {"/search/movie?include_adult=false&query=Gra", 200, R"({"results": []})"},
                        {"/tv/1399?append_to_response=alternative_titles", 200, R"({"id": 1399, "name": "Gra o tron", "first_air_date": "2011-04-17", "episode_run_time": [55]})"}};

    Searching shown{desk, scene, {std::make_shared<twa::TmdbSource>()}, "Gra.mkv"};

    shown.type(desk, scene, "https://www.themoviedb.org/tv/1399-game-of-thrones/season/1/episode/2");

    SAME(shown.seeking.seeking(), twa::Seeking::series);
    OUGHT(shown.seek->clues().text->ends_with(" · S01E02"));
    SAME(shown.seeking.order().size(), std::size_t{1});

    if (shown.seeking.order().empty()) return;

    const twa::Recognized named = shown.seeking.chosen(shown.seeking.order().front());

    SAME(named.name.season, std::optional<int>{1});
    SAME(named.name.episode, std::optional<int>{2});
    OUGHT(named.target.find("S01E02") != std::string::npos);
}

// An address of a site twa does not know, or of music, typed in place of the title: the line under
// the title says it is not recognized, nothing is asked, no result stays and the window does not
// say the sources know nothing; a title typed again is searched as before.
TRIAL("Linking: an address twa does not know is said to be such, nothing asked") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/search/movie?include_adult=false&query=Heat", 200, R"({"results": [{"id": 949, "title": "Heat", "release_date": "1995-12-15"}]})"},
                        {"/movie/949?", 200, R"({"runtime": 170})"}};

    Searching shown{desk, scene, {std::make_shared<twa::TmdbSource>()}, "Heat.mkv"};
    const std::size_t before = desk.web->asked.size();

    SAME(shown.seeking.found().candidates.size(), std::size_t{1});

    for (const std::string text : {"https://www.rottentomatoes.com/", "https://musicbrainz.org/release/5f1a92c4-8d3e-4b7a-9c21-0e6d3f8b2a10"}) {
        shown.type(desk, scene, text);

        SAME(*shown.seek->clues().text, twa::said::search::unrecognized());
        SAME(shown.seek->clues().marks->front().part, std::string{"bad"});
        SAME(*shown.seek->sources().text, std::string{});
        OUGHT(shown.seeking.found().candidates.empty());
        OUGHT(!scene.where(twa::said::search::none()).has_value());
    }

    SAME(desk.web->asked.size(), before);

    shown.type(desk, scene, "Heat");

    SAME(shown.seeking.found().candidates.size(), std::size_t{1});
    OUGHT(!shown.seek->clues().text->starts_with(twa::said::search::unrecognized()));
}

// The numbers of the sources asked by `identified`: TVmaze by its own and by those of IMDb and
// TheTVDB (one it does not know, 404, is none), AniList by its own and by that of MyAnimeList,
// Wikidata by an article of Wikipedia and by its own; which kinds each knows.
TRIAL("Linking: TVmaze, AniList and Wikidata find works by their numbers") {
    Desk desk;

    desk.web->script = {{"api.tvmaze.com/shows/82", 200, R"({"id": 82, "name": "Game of Thrones", "premiered": "2011-04-17", "runtime": 60})"},
                        {"api.tvmaze.com/lookup/shows?thetvdb=121361", 200, R"({"id": 82, "name": "Game of Thrones", "premiered": "2011-04-17"})"},
                        {"api.tvmaze.com/lookup/shows?imdb=tt0000001", 404, R"(null)"},
                        {"graphql.anilist.co", 200,
                         R"({"data": {"Media": {"id": 21, "format": "TV", "title": {"romaji": "One Piece", "english": "One Piece", "native": "ワンピース"}, "startDate": {"year": 1999}, "duration": 24}}})"},
                        {"sites=plwiki&titles=Obsesja%20%28film%201976%29", 200, R"({"entities": {"Q1": {"id": "Q1"}}})"},
                        {"wbgetentities&format=json&props=labels", 200, R"json({"entities": {"Q1": {"labels": {"pl": {"value": "Obsesja"}},
                             "claims": {"P31": [{"mainsnak": {"datavalue": {"value": {"id": "Q11424"}}}}], "P345": [{"mainsnak": {"datavalue": {"value": "tt0074554"}}}]}}}})json"}};

    twa::TvmazeSource tvmaze;
    twa::AnilistSource anilist;
    twa::WikidataSource wikidata;

    const std::vector<twa::Candidate> show = tal::wait(desk.loop, tvmaze.identified(twa::Form::series, twa::Identity{"tvmaze", "82"}));

    SAME(show.size(), std::size_t{1});
    SAME(show.empty() ? std::string{} : show.front().title, std::string{"Game of Thrones"});
    SAME(tal::wait(desk.loop, tvmaze.identified(twa::Form::series, twa::Identity{"thetvdb", "121361"})).size(), std::size_t{1});
    SAME(tal::wait(desk.loop, tvmaze.identified(twa::Form::series, twa::Identity{"imdb", "tt0000001"})).size(), std::size_t{0});
    SAME(tal::wait(desk.loop, tvmaze.identified(twa::Form::film, twa::Identity{"tvmaze", "82"})).size(), std::size_t{0});
    OUGHT(tvmaze.knows("thetvdb") && tvmaze.knows("imdb") && !tvmaze.knows("filmweb"));

    const std::vector<twa::Candidate> anime = tal::wait(desk.loop, anilist.identified(twa::Form::series, twa::Identity{"myanimelist", "21"}));

    SAME(anime.size(), std::size_t{1});
    OUGHT(std::any_of(desk.web->asked.begin(), desk.web->asked.end(),
                      [](const tal::net::Request& one) { return tal::text::of(one.body).find("idMal:$id") != std::string::npos; }));
    SAME(tal::wait(desk.loop, anilist.identified(twa::Form::film, twa::Identity{"anilist", "21"})).size(), std::size_t{0});
    OUGHT(anilist.knows("myanimelist") && !anilist.knows("imdb"));

    const std::vector<twa::Candidate> film = tal::wait(desk.loop, wikidata.identified(twa::Form::film, twa::Identity{"wikipedia", "pl:Obsesja (film 1976)"}));

    SAME(film.size(), std::size_t{1});

    if (!film.empty()) SAME(film.front().numbers, (std::vector<twa::Identity>{twa::Identity{"imdb", "tt0074554"}}));

    SAME(tal::wait(desk.loop, wikidata.identified(twa::Form::film, twa::Identity{"wikidata", "Q1"})).size(), std::size_t{1});
    OUGHT(wikidata.knows("filmweb") && wikidata.knows("letterboxd") && wikidata.knows("wikipedia") && !wikidata.knows("tvmaze"));
}

// The search of an album with an address typed in place of the album: a release of MusicBrainz is
// asked for by its number, a group of releases by its releases, the page of another site by what
// MusicBrainz links it to; the line over the results says what the address gave, the album and
// the artist typed are not searched.
TRIAL("Linking: an album by the address of its release, of its group, of a page MusicBrainz links") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};
    const std::string release = "5f1a92c4-8d3e-4b7a-9c21-0e6d3f8b2a10";
    const std::string other = "7a2b93d5-9e4f-4c8b-8d32-1f7e4a9c3b21";
    const std::string group = "0c1d2e3f-4a5b-4c6d-8e7f-9a0b1c2d3e4f";
    const auto released = [](const std::string& id, const std::string& title) {
        return R"({"id": ")" + id + R"(", "title": ")" + title +
               R"(", "date": "2003", "artist-credit": [{"name": "Band"}], "media": [{"position": 1, "format": "CD", "tracks": [{"position": 1, "title": "a", "recording": {"id": "x-1"}}]}]})";
    };

    desk.web->script = {{"/ws/2/release/?fmt=json", 200, R"({"releases": []})"},
                        {"/ws/2/release/" + release + "?", 200, released(release, "Jeden")},
                        {"/ws/2/release/" + other + "?", 200, released(other, "Jeden (reedycja)")},
                        {"release-group=" + group, 200, R"({"releases": [{"id": ")" + other + R"("}]})"},
                        {"/ws/2/url?fmt=json&inc=release-rels+release-group-rels&resource=https%3A%2F%2Fwww.discogs.com%2Frelease%2F123-Band-Jeden", 200,
                         R"({"relations": [{"release": {"id": ")" + release + R"("}}]})"},
                        {"/ws/2/url?", 404, R"({"error": "Not Found"})"}};

    auto inquiry = std::make_shared<twa::Inquiry>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, std::vector<std::shared_ptr<twa::Source>>{std::make_shared<twa::MusicBrainzSource>()});
    twa::AlbumClues clues;

    clues.artist = "Band";
    clues.album = "Jeden";

    twa::AlbumSeeking seeking{clues, inquiry, std::nullopt};
    tal::Document document{scene.time()};
    auto form = std::make_shared<tal::Form>("seek");
    auto& seek = form->body().children().add<twa::AlbumSeekSection>();
    auto& releases = form->body().children().add<twa::ReleasesSection>();
    const tal::Hook heard = seeking.on<twa::SeekingChanged>([&](twa::SeekingChanged&) {
        seek.show();
        releases.bind(&seeking);
        releases.show(std::nullopt, false);
    });
    const auto type_in = [&](const std::string& text) {
        seeking.search_for(text);
        UNTIL(desk.loop, !seeking.searching());
        QUIETED(desk.loop);
        scene.wait(0ms);
    };

    seek.bind(&seeking);
    releases.bind(&seeking);
    (void)document.children().add<tal::Layers>().open(form);
    scene.show(document);
    seeking.search();
    UNTIL(desk.loop, !seeking.searching());
    scene.wait(0ms);

    SAME(seeking.found().size(), std::size_t{0});

    type_in("https://musicbrainz.org/release/" + release);

    SAME(seeking.found().size(), std::size_t{1});
    SAME(seeking.found().empty() ? std::string{} : seeking.found().front().title, std::string{"Jeden"});
    OUGHT(scene.where(twa::said::search::from_link_release("MusicBrainz")).has_value());

    type_in("https://musicbrainz.org/release-group/" + group);

    SAME(seeking.found().size(), std::size_t{1});
    SAME(seeking.found().empty() ? std::string{} : seeking.found().front().id, other);
    OUGHT(scene.where(twa::said::search::from_link_group("MusicBrainz")).has_value());

    type_in("https://www.discogs.com/release/123-Band-Jeden");

    SAME(seeking.found().size(), std::size_t{1});
    SAME(seeking.found().empty() ? std::string{} : seeking.found().front().id, release);
    OUGHT(scene.where(twa::said::search::from_link_page("Discogs")).has_value());

    type_in("https://band.bandcamp.com/album/nic");

    SAME(seeking.found().size(), std::size_t{0});
    OUGHT(scene.where(twa::said::search::none()).has_value());
    SAME(asked(desk, "query="), std::ptrdiff_t{1});
}

// The row of the link in the card of a film of a library: an address twa does not know is refused
// as such; a link of TMDB opens the review of the library and, once it recognized its items, the
// search of the film in its pane with the link, which finds it by its number, the focus on it.
TRIAL("Linking: a link given in the card of a film searches it in the review") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    desk.make_folder("/Filmy/Obsesja (1976)");
    desk.write_file("/Filmy/Obsesja (1976)/Obsesja (1976).mkv", twa::trial::film_mkv());
    twa::Library quiet{};

    quiet.reports.missing = false;
    quiet.reports.narrow = false;
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, quiet));
    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/search/", 200, R"({"results": []})"},
                        {"/movie/4780?append_to_response=release_dates", 200,
                         R"({"id": 4780, "title": "Obsesja", "original_title": "Obsession", "release_date": "1976-08-01", "runtime": 98})"}};

    tal::Document document{scene.time()};
    tal::Layers* layers = &document.children().add<tal::Layers>();
    auto screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                                tal::Port<tal::Desktop>{desk.desktop}, Path{"/Filmy"}, std::nullopt,
                                                twa::trial::settings_of(desk));
    const auto settled = [&] {
        QUIETED(desk.loop);
        scene.wait(0ms);
        QUIETED(desk.loop);
    };

    (void)layers->open(screen);
    scene.show(document);
    screen->begin();
    settled();
    dynamic_cast<twa::FolderCard&>(*screen->workspace().panes()[0]->card()).point("Obsesja (1976)");
    screen->commands().find("properties")->run();
    settled();

    auto& card = dynamic_cast<twa::PropertiesCard&>(*screen->workspace().panes()[1]->card());
    const twa::SheetRow* row = twa::row_in(card.sheet(), "identity.link");

    OUGHT(row != nullptr);

    if (row == nullptr) return;

    SAME(row->kind, twa::RowKind::text);
    SAME(row->aside, twa::said::sheet::link_hint());
    SAME(card.give(*row, "https://example.com/film/x"), std::optional<std::string>{twa::said::search::unrecognized()});
    SAME(card.give(*row, "https://musicbrainz.org/release/5f1a92c4-8d3e-4b7a-9c21-0e6d3f8b2a10"), std::optional<std::string>{twa::said::search::unrecognized()});
    OUGHT(dynamic_cast<twa::IntakeForm*>(layers->top()) == nullptr);
    SAME(card.give(*row, " https://www.themoviedb.org/movie/4780 "), std::optional<std::string>{});
    settled();
    UNTIL(desk.loop, dynamic_cast<twa::IntakeForm*>(layers->top()) != nullptr && dynamic_cast<twa::IntakeForm*>(layers->top())->pane().seeking() != nullptr);
    settled();

    auto* window = dynamic_cast<twa::IntakeForm*>(layers->top());

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    const twa::WorkSeeking* seeking = window->pane().seeking();

    UNTIL(desk.loop, !seeking->searching());
    settled();

    SAME(*window->pane().seek().title().text, std::string{"https://www.themoviedb.org/movie/4780"});
    SAME(seeking->link() ? seeking->link()->number : twa::Identity{}, (twa::Identity{"tmdb", "4780"}));
    SAME(seeking->found().candidates.size(), std::size_t{1});
    SAME(document.focused(), static_cast<tal::Node*>(&window->pane().results().results()));
    OUGHT(seeking->chosen(seeking->order().front()).target.find("Obsession (1976)") != std::string::npos);
}
