#include <chrono>
#include <cstddef>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/http.hpp"
#include "twa/codecs.hpp"
#include "twa/match.hpp"
#include "twa/plan.hpp"
#include "twa/source.hpp"

#include "coverart/coverart.hpp"
#include "pictures.hpp"
#include "kit/kit.hpp"
#include "listenbrainz/listenbrainz.hpp"
#include "musicbrainz/musicbrainz.hpp"
#include "wikidata/wikidata.hpp"
#include "wikipedia/wikipedia.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// Music sources and Wikipedia on a fake fetcher: answers by host and request target, and a target
// without a recording gets 404. The answers are cut down to what the sources read: the MusicBrainz
// search and release group, ListenBrainz metadata, Wikidata site links and the Wikipedia summary.
// Nothing goes to the network; the real answers are checked by a live run.

using namespace twa::shelf;

namespace {

using Ids = std::map<std::string, std::string>;

// A response with the given status and body.
talcite::net::Response answer(int status, const std::string& body) {
    talcite::net::Response made;

    made.status = status;
    made.body = talcite::bytes(body);

    return made;
}

// A fetcher that answers from recordings and remembers every request.
class Recorded : public Fetcher {
public:
    // The fetcher's name.
    [[nodiscard]] std::string_view name() const override { return "recorded"; }

    // Records the answer for host plus target `where`.
    void said(const std::string& where, talcite::net::Response got) {
        const std::lock_guard<std::mutex> held{guard_};

        answers_[where] = std::move(got);
    }

    // Remembers the request and answers with its recording, or 404 when there is none.
    [[nodiscard]] talcite::Promise<talcite::net::Response> get(talcite::net::Request request) override {
        talcite::net::Response got = answer(404, "Not Found");

        {
            const std::lock_guard<std::mutex> held{guard_};

            requests.push_back(request);

            if (const auto found = answers_.find(request.url.host + request.url.target); found != answers_.end()) got = found->second;
        }

        return talcite::ready(talcite::net::Response(got));
    }

    // The host plus target of every request so far, in order.
    std::vector<std::string> asked() {
        const std::lock_guard<std::mutex> held{guard_};

        std::vector<std::string> made;

        for (const talcite::net::Request& one : requests) made.push_back(one.url.host + one.url.target);

        return made;
    }

    std::vector<talcite::net::Request> requests;

private:
    std::mutex guard_;
    std::map<std::string, talcite::net::Response> answers_;
};

const Tongue polish{"pl-PL", "en-US"};

// What is sought: a title, optionally a performer, and a kind (an album by default).
Identity wanted(std::string title, std::string by = {}, Kind kind = Kind::album) {
    Identity made;

    made.kind = kind;
    made.title = std::move(title);
    made.by = std::move(by);

    return made;
}

// A card of the given kind with only a title and the given database ids.
Card carded(Kind kind, Ids ids) {
    Card made;

    made.identity.kind = kind;
    made.identity.title = "Tytuł";
    made.description.set(Trait::ids, std::move(ids));

    return made;
}

// The database ids of a card, or null.
const Ids* ids_of(const Card& one) { return one.description.get<Ids>(Trait::ids); }

// --- MusicBrainz ----------------------------------------------------------------------------------

namespace musicbrainz = twa::sources::musicbrainz;

struct Brainz {
    std::shared_ptr<Recorded> web = std::make_shared<Recorded>();
    std::shared_ptr<Source> source = musicbrainz::source(talcite::Seam<Fetcher>{web}, twa::codecs::json(),
                                                         musicbrainz::Setting{1, 2, std::chrono::milliseconds{1}, std::chrono::milliseconds{0}});
};

const std::string wall = "5ae3e9e2-e1a2-3d2b-9b56-95d8e6f8f1ed";
const std::string floyd = "83d91898-7763-47d7-b03b-b92132375c47";

// The host and target of a MusicBrainz release group search.
std::string searched(const std::string& query) {
    return "musicbrainz.org/ws/2/release-group/?query=" + twa::sources::kit::encoded(query) + "&fmt=json&limit=10";
}

// The host and target of a MusicBrainz release group lookup.
std::string looked(const std::string& group) {
    return "musicbrainz.org/ws/2/release-group/" + group + "?inc=artist-credits+genres+url-rels&fmt=json";
}

const std::string results = R"({"created": "2026-10-08T10:00:00.000Z", "count": 3, "offset": 0, "release-groups": [
  {"id": ")" + wall + R"(", "score": 100, "title": "The Wall", "primary-type": "Album", "secondary-types": ["Live"],
   "first-release-date": "1979-11-30",
   "artist-credit": [{"name": "Pink Floyd", "artist": {"id": ")" + floyd + R"(", "name": "Pink Floyd"}}]},
  {"id": "11111111-2222-3333-4444-555555555555", "score": "90", "title": "Bookends", "primary-type": "Album",
   "secondary-types": ["Compilation"], "first-release-date": "1968",
   "artist-credit": [{"name": "Simon", "joinphrase": " & ", "artist": {"id": "a1"}}, {"name": "Garfunkel", "artist": {"id": "a2"}}]},
  {"id": "66666666-7777-8888-9999-000000000000", "title": "", "artist-credit": []},
  {"id": "77777777-7777-8888-9999-000000000000", "title": "Bez daty", "first-release-date": "19x9"}
]})";

const std::string group = R"({"id": ")" + wall + R"(", "title": "The Wall", "primary-type": "Album", "secondary-types": [],
  "first-release-date": "1979-11-30",
  "artist-credit": [{"name": "Pink Floyd", "joinphrase": "", "artist": {"id": ")" + floyd + R"("}}],
  "genres": [{"name": "rock", "count": 3}, {"name": "progressive rock", "count": 12}, {"name": "art rock", "count": 5},
             {"name": "g4", "count": 1}, {"name": "g5", "count": 1}, {"name": "g6", "count": 1}, {"name": "g7", "count": 1},
             {"name": "g8", "count": 1}, {"name": "g9", "count": 1}],
  "relations": [{"type": "discogs", "url": {"resource": "https://www.discogs.com/master/10916"}},
                {"type": "wikipedia", "url": {"resource": "https://en.wikipedia.org/wiki/The_Wall"}},
                {"type": "wikidata", "url": {"resource": "https://www.wikidata.org/wiki/Q193496"}}]})";

}

TRIAL("MusicBrainz: search by title and performer, a card from the release group") {
    Brainz stage;

    stage.web->said(searched(R"(releasegroup:"The Wall" AND artist:"Pink Floyd")"), answer(200, results));

    const std::vector<Candidate> got = stage.source->seek(wanted("The Wall", "Pink Floyd"), polish).get();

    SAME(got.size(), std::size_t{3});

    if (got.size() != 3) return;

    SAME(got[0].source, std::string{"musicbrainz"});
    SAME(got[0].id, wall);
    SAME(got[0].card.identity.title, std::string{"The Wall"});
    SAME(got[0].card.identity.by, std::string{"Pink Floyd"});
    OUGHT(got[0].card.identity.years.from == 1979);
    OUGHT(got[0].card.identity.kind == Kind::album);
    SAME(*ids_of(got[0].card), (Ids{{"musicbrainzreleasegroup", wall}, {"musicbrainzalbumartist", floyd}}));
    OUGHT(got[0].card.description.get<bool>(Trait::compilation) == nullptr);

    // Performers with a join phrase, a year from a bare year, a compilation from the secondary type.
    SAME(got[1].card.identity.by, std::string{"Simon & Garfunkel"});
    OUGHT(got[1].card.identity.years.from == 1968);
    OUGHT(got[1].card.description.get<bool>(Trait::compilation) != nullptr);

    // A group without a title drops out; a date that does not start with a year gives no year.
    SAME(got[2].card.identity.title, std::string{"Bez daty"});
    OUGHT(!got[2].card.identity.years.from);
}

TRIAL("MusicBrainz: without a performer the title alone, quotes and backslash in it stay the title") {
    Brainz stage;

    THREW(stage.source->seek(wanted(R"(Say "Hi" \ Bye)"), polish).get());

    SAME(stage.web->asked(), std::vector<std::string>{searched(R"(releasegroup:"Say \"Hi\" \\ Bye")")});
}

TRIAL("MusicBrainz: knows only albums, and does not ask without a title") {
    Brainz stage;

    OUGHT(stage.source->suits(Kind::album));
    OUGHT(!stage.source->suits(Kind::movie));
    OUGHT(!stage.source->suits(Kind::track));

    OUGHT(stage.source->seek(wanted("Heat", "", Kind::movie), polish).get().empty());
    OUGHT(stage.source->seek(wanted(""), polish).get().empty());
    OUGHT(stage.web->asked().empty());
}

TRIAL("MusicBrainz: details with genres from the most frequent and the Wikidata id from relations") {
    Brainz stage;

    stage.web->said(looked(wall), answer(200, group));

    Candidate one;

    one.card.identity.kind = Kind::album;
    one.source = "musicbrainz";
    one.id = wall;

    const Card got = stage.source->detail(one, polish).get().card;

    SAME(got.identity.title, std::string{"The Wall"});
    SAME(*got.description.get<std::vector<std::string>>(Trait::genre),
         (std::vector<std::string>{"progressive rock", "art rock", "rock", "g4", "g5", "g6", "g7", "g8"}));
    SAME(*ids_of(got), (Ids{{"musicbrainzreleasegroup", wall}, {"musicbrainzalbumartist", floyd}, {"wikidata", "Q193496"}}));
    SAME(stage.source->address(got), "https://musicbrainz.org/release-group/" + wall);
}

TRIAL("MusicBrainz: an album from tags is completed by its group id, without the id it is unknown") {
    Brainz stage;

    stage.web->said(looked(wall), answer(200, group));

    const Card tagged = carded(Kind::album, {{"musicbrainzreleasegroup", wall}});

    OUGHT(stage.source->knows(tagged));
    OUGHT(!stage.source->pictures(tagged));
    OUGHT(!stage.source->knows(carded(Kind::album, {{"musicbrainzalbum", "x"}})));
    OUGHT(!stage.source->knows(carded(Kind::movie, {{"musicbrainzreleasegroup", wall}})));

    const Description told = stage.source->added(tagged, polish).get();

    SAME(told.get<std::vector<std::string>>(Trait::genre)->front(), std::string{"progressive rock"});
    SAME(told.get<Ids>(Trait::ids)->at("wikidata"), std::string{"Q193496"});

    OUGHT(stage.source->added(carded(Kind::album, {}), polish).get().all().empty());
    SAME(stage.web->asked().size(), std::size_t{1});
}

TRIAL("MusicBrainz: a refusal with a reason, a non-JSON answer and a search without groups are broken") {
    Brainz stage;

    stage.web->said(searched(R"(releasegroup:"Zła")"), answer(400, R"({"error": "Invalid query"})"));
    stage.web->said(searched(R"(releasegroup:"Pusta")"), answer(200, R"({"count": 0})"));

    const auto said = [&stage](const std::string& title) {
        try {
            (void)stage.source->seek(wanted(title), polish).get();
        } catch (const SourceTrouble& why) {
            return std::string{why.what()};
        }

        return std::string{};
    };

    SAME(said("Zła"), std::string{"MusicBrainz refused: Invalid query."});
    SAME(said("Brak"), std::string{"MusicBrainz answered 404."});
    SAME(said("Pusta"), std::string{"MusicBrainz answered a search without release groups."});

    THREW(stage.source->poster(Candidate{}).get());
}

// A MusicBrainz address of a release group names the album, as the site shows it and as `address`
// writes it; a group number of another shape, an artist, or another host point at nothing, and
// nothing is asked.
TRIAL("MusicBrainz: an address of a release group points at the album, other addresses at nothing") {
    Brainz brainz;

    const std::optional<std::vector<Candidate>> album = linked_by(*brainz.source, "https://musicbrainz.org/release-group/" + wall, Kind::movie);

    OUGHT(album.has_value() && album->size() == 1);
    SAME(album->front().id, wall);
    SAME(album->front().source, std::string{"musicbrainz"});
    SAME(album->front().card.identity.kind, Kind::album);

    OUGHT(linked_by(*brainz.source, "musicbrainz.org/release-group/" + wall + "?tab=reviews", Kind::album).has_value());
    OUGHT(!linked_by(*brainz.source, "https://musicbrainz.org/release-group/" + wall.substr(1), Kind::album));
    OUGHT(!linked_by(*brainz.source, "https://musicbrainz.org/release-group/" + wall.substr(1) + "x", Kind::album));
    OUGHT(!linked_by(*brainz.source, "https://musicbrainz.org/artist/" + floyd, Kind::album));
    OUGHT(!linked_by(*brainz.source, "https://example.org/release-group/" + wall, Kind::album));
    SAME(brainz.web->requests.size(), std::size_t{0});
}

// The page of a release, one edition of an album, leads to the album through its release group,
// which MusicBrainz is asked about once; a release it does not know (404) points at nothing, and an
// answer without the group is a broken exchange. The album then gets its details as any candidate.
TRIAL("MusicBrainz: an address of a release points at its album through the release group") {
    Brainz brainz;

    const std::string release = "a5b3e1f2-0c4d-4e6f-8a9b-0c1d2e3f4a5b";
    const std::string unknown = "00000000-0000-0000-0000-000000000000";
    const std::string bare = "11111111-1111-1111-1111-111111111111";
    const auto asked = [](const std::string& one) { return "musicbrainz.org/ws/2/release/" + one + "?inc=release-groups&fmt=json"; };

    brainz.web->said(asked(release), answer(200, R"({"id": ")" + release + R"(", "title": "The Wall", "release-group": )" + group + "}"));
    brainz.web->said(asked(bare), answer(200, R"({"id": ")" + bare + R"(", "title": "The Wall"})"));

    const std::optional<std::vector<Candidate>> album =
        linked_by(*brainz.source, "https://musicbrainz.org/release/" + release + "/cover-art", Kind::movie);

    OUGHT(album.has_value() && album->size() == 1);

    if (album && album->size() == 1) {
        SAME(album->front().id, wall);
        SAME(album->front().source, std::string{"musicbrainz"});
        SAME(album->front().card.identity.kind, Kind::album);
        SAME(album->front().card.identity.title, std::string{"The Wall"});
    }

    SAME(brainz.web->asked(), std::vector<std::string>{asked(release)});

    const std::optional<std::vector<Candidate>> none = linked_by(*brainz.source, "musicbrainz.org/release/" + unknown, Kind::album);

    OUGHT(none.has_value() && none->empty());

    THREW((void)linked_by(*brainz.source, "musicbrainz.org/release/" + bare, Kind::album));
    OUGHT(!linked_by(*brainz.source, "musicbrainz.org/release/" + release.substr(1), Kind::album));

    // Searched for as a link, the album comes with its details, pointed at.
    brainz.web->said(looked(wall), answer(200, group));

    Search search;

    search.sources.emplace_back(brainz.source);

    const std::optional<std::vector<Ranked>> followed_up = followed(search, "https://musicbrainz.org/release/" + release, Kind::album).get();

    OUGHT(followed_up.has_value() && followed_up->size() == 1);

    if (followed_up && followed_up->size() == 1) {
        const Candidate& one = followed_up->front().candidate;

        OUGHT(one.pointed);
        SAME(one.card.identity.by, std::string{"Pink Floyd"});
        OUGHT(one.card.description.get<std::vector<std::string>>(Trait::genre) != nullptr);
    }
}

// MusicBrainz accepts one request per second: the queue keeps that spacing unless told otherwise.
TRIAL("MusicBrainz and ListenBrainz: by default one request at a time and a second apart") {
    const musicbrainz::Setting brainz;
    const twa::sources::listenbrainz::Setting listen;

    SAME(brainz.together, std::size_t{1});
    OUGHT(brainz.spacing == std::chrono::milliseconds{1000});
    SAME(listen.together, std::size_t{1});
    OUGHT(listen.spacing == std::chrono::milliseconds{1000});
}

// --- Cover Art Archive ----------------------------------------------------------------------------

TRIAL("Cover Art Archive: the release group cover, else the release's; 404 means no cover") {
    const auto web = std::make_shared<Recorded>();
    const std::shared_ptr<Source> source = twa::sources::coverart::source(talcite::Seam<Fetcher>{web});

    web->said("coverartarchive.org/release-group/" + wall + "/front-500", answer(200, "okładka grupy"));
    web->said("coverartarchive.org/release/r1/front-500", answer(200, "okładka wydania"));

    Candidate one;

    one.card = carded(Kind::album, {{"musicbrainzreleasegroup", wall}, {"musicbrainzalbum", "r1"}});

    SAME(talcite::text(source->poster(one).get()), std::string{"okładka grupy"});
    OUGHT(web->requests.back().headers.empty());

    one.card = carded(Kind::album, {{"musicbrainzalbum", "r1"}});

    SAME(talcite::text(source->poster(one).get()), std::string{"okładka wydania"});
    SAME(source->address(one.card), std::string{"https://coverartarchive.org/release/r1"});

    one.card = carded(Kind::album, {{"musicbrainzalbum", "brak"}});

    bool missing = false;

    try {
        (void)source->poster(one).get();
    } catch (const SourceTrouble& why) {
        missing = std::string{why.what()} == "The Cover Art Archive has no cover for this album.";
    }

    OUGHT(missing);

    one.card = carded(Kind::album, {});

    THREW(source->poster(one).get());
    SAME(web->requests.size(), std::size_t{3});
}

TRIAL("Cover Art Archive: knows an album with a MusicBrainz id, does not search, describes nothing") {
    const auto web = std::make_shared<Recorded>();
    const std::shared_ptr<Source> source = twa::sources::coverart::source(talcite::Seam<Fetcher>{web});

    OUGHT(source->knows(carded(Kind::album, {{"musicbrainzreleasegroup", wall}})));
    OUGHT(!source->knows(carded(Kind::album, {})));
    OUGHT(!source->knows(carded(Kind::movie, {{"musicbrainzalbum", "r1"}})));
    OUGHT(source->pictures(carded(Kind::album, {{"musicbrainzreleasegroup", wall}})));
    OUGHT(!source->pictures(carded(Kind::album, {})));
    OUGHT(source->suits(Kind::album) && !source->suits(Kind::movie));
    OUGHT(source->seek(wanted("The Wall"), polish).get().empty());
    SAME(source->address(carded(Kind::album, {{"musicbrainzreleasegroup", wall}})), "https://coverartarchive.org/release-group/" + wall);

    Candidate one;

    one.card = carded(Kind::album, {{"musicbrainzreleasegroup", wall}});

    OUGHT(source->detail(one, polish).get().card == one.card);
    OUGHT(web->requests.empty());
}

// --- ListenBrainz ---------------------------------------------------------------------------------

TRIAL("ListenBrainz: the genres of MusicBrainz by group id, most frequent first, without loose tags") {
    const auto web = std::make_shared<Recorded>();
    const std::shared_ptr<Source> source = twa::sources::listenbrainz::source(
        talcite::Seam<Fetcher>{web}, twa::codecs::json(),
        twa::sources::listenbrainz::Setting{1, 2, std::chrono::milliseconds{1}, std::chrono::milliseconds{0}});

    web->said("api.listenbrainz.org/1/metadata/release_group/?release_group_mbids=" + wall + "&inc=tag",
              answer(200, R"({")" + wall + R"(": {"tag": {
                  "artist": [{"tag": "british", "count": 50, "artist_mbid": "x"}],
                  "release_group": [{"tag": "rock", "count": 4, "genre_mbid": "g1"},
                                    {"tag": "seen live", "count": 40},
                                    {"tag": "rock opera", "count": 9, "genre_mbid": "g2"}]}}})"));

    const Card known = carded(Kind::album, {{"musicbrainzreleasegroup", wall}});

    OUGHT(source->knows(known));
    OUGHT(!source->knows(carded(Kind::album, {})));
    OUGHT(!source->knows(carded(Kind::movie, {{"musicbrainzreleasegroup", wall}})));

    const Description told = source->added(known, polish).get();

    SAME(*told.get<std::vector<std::string>>(Trait::genre), (std::vector<std::string>{"rock opera", "rock"}));
    SAME(source->address(known), "https://listenbrainz.org/album/" + wall + "/");

}

TRIAL("ListenBrainz: an unknown album gives an empty description, a server refusal is broken") {
    const auto web = std::make_shared<Recorded>();
    const std::shared_ptr<Source> source = twa::sources::listenbrainz::source(
        talcite::Seam<Fetcher>{web}, twa::codecs::json(),
        twa::sources::listenbrainz::Setting{1, 1, std::chrono::milliseconds{1}, std::chrono::milliseconds{0}});

    web->said("api.listenbrainz.org/1/metadata/release_group/?release_group_mbids=pusty&inc=tag", answer(200, "{}"));

    OUGHT(source->added(carded(Kind::album, {{"musicbrainzreleasegroup", "pusty"}}), polish).get().all().empty());

    web->said("api.listenbrainz.org/1/metadata/release_group/?release_group_mbids=zly&inc=tag",
              answer(400, R"({"code": 400, "error": "invalid release_group_mbid"})"));

    THREW(source->added(carded(Kind::album, {{"musicbrainzreleasegroup", "zly"}}), polish).get());

    OUGHT(source->added(carded(Kind::album, {}), polish).get().all().empty());
    SAME(web->requests.size(), std::size_t{2});
}

// --- Wikipedia ------------------------------------------------------------------------------------

namespace {

namespace wikipedia = twa::sources::wikipedia;

// The Wikipedia source on the given fetcher.
std::shared_ptr<Source> encyclopedia(const std::shared_ptr<Recorded>& web) {
    return wikipedia::source(talcite::Seam<Fetcher>{web}, twa::codecs::json(), wikipedia::Setting{1, 1, std::chrono::milliseconds{1}});
}

// The host and target of a Wikidata site links request.
std::string linked(const std::string& entity, const std::string& sites) {
    return "www.wikidata.org/w/api.php?action=wbgetentities&format=json&props=sitelinks&ids=" + entity + "&sitefilter=" +
           twa::sources::kit::encoded(sites);
}

// The host and target of a Wikipedia page summary request.
std::string summary(const std::string& language, const std::string& title) {
    return language + ".wikipedia.org/api/rest_v1/page/summary/" + twa::sources::kit::encoded(title);
}

}

TRIAL("Wikipedia: a film outline from the article in the settings language, its address in sources") {
    const auto web = std::make_shared<Recorded>();
    const std::shared_ptr<Source> source = encyclopedia(web);

    web->said(linked("Q496255", "plwiki|enwiki"),
              answer(200, R"x({"entities": {"Q496255": {"sitelinks": {"enwiki": {"title": "Heat (1995 film)"},
                                                                          "plwiki": {"title": "Gorączka (film 1995)"}}}}})x"));
    web->said(summary("pl", "Gorączka_(film_1995)"), answer(200, R"({"type": "standard", "extract": "Gorączka – film Michaela Manna."})"));

    const Card film = carded(Kind::movie, {{"wikidata", "Q496255"}});

    OUGHT(source->knows(film));

    const Description told = source->added(film, polish).get();

    SAME(*told.get<std::string>(Trait::outline), std::string{"Gorączka – film Michaela Manna."});
    OUGHT(told.get<std::string>(Trait::plot) == nullptr);
    SAME(told.get<Ids>(Trait::ids)->at("wikipedia"), std::string{"pl:Gorączka (film 1995)"});

    // As `detailed` would combine it: the article id joins the card's ids.
    Card shown = film;
    Card added;

    added.description = told;

    completed(shown, added);

    SAME(source->address(shown), std::string{"https://pl.wikipedia.org/wiki/Gorączka_(film_1995)"});
}

TRIAL("Wikipedia: without an article in the language, English; an album gets a plot; disambiguation is nothing") {
    const auto web = std::make_shared<Recorded>();
    const std::shared_ptr<Source> source = encyclopedia(web);

    web->said(linked("Q193496", "plwiki|enwiki"),
              answer(200, R"({"entities": {"Q193496": {"sitelinks": {"enwiki": {"title": "The Wall"}}}}})"));
    web->said(summary("en", "The_Wall"), answer(200, R"({"type": "standard", "extract": "The Wall is the eleventh album."})"));

    const Description album = source->added(carded(Kind::album, {{"wikidata", "Q193496"}}), polish).get();

    SAME(*album.get<std::string>(Trait::plot), std::string{"The Wall is the eleventh album."});
    SAME(album.get<Ids>(Trait::ids)->at("wikipedia"), std::string{"en:The Wall"});

    web->said(linked("Q1", "plwiki|enwiki"), answer(200, R"({"entities": {"Q1": {"sitelinks": {"plwiki": {"title": "Heat"}}}}})"));
    web->said(summary("pl", "Heat"), answer(200, R"({"type": "disambiguation", "extract": "Heat może oznaczać:"})"));

    OUGHT(source->added(carded(Kind::movie, {{"wikidata", "Q1"}}), polish).get().all().empty());

    // Without any article, only the site links are asked for.
    web->said(linked("Q2", "plwiki|enwiki"), answer(200, R"({"entities": {"Q2": {"sitelinks": {}}}})"));

    const std::size_t before = web->requests.size();

    OUGHT(source->added(carded(Kind::movie, {{"wikidata", "Q2"}}), polish).get().all().empty());
    SAME(web->requests.size(), before + 1);
}

TRIAL("Wikipedia: knows a film, series and album with a Wikidata id, does not search; address only from the article id") {
    const auto web = std::make_shared<Recorded>();
    const std::shared_ptr<Source> source = encyclopedia(web);

    OUGHT(source->knows(carded(Kind::series, {{"wikidata", "Q1"}})));
    OUGHT(!source->knows(carded(Kind::movie, {})));
    OUGHT(!source->knows(carded(Kind::episode, {{"wikidata", "Q1"}})));
    OUGHT(source->seek(wanted("Heat", "", Kind::movie), polish).get().empty());

    OUGHT(source->address(carded(Kind::movie, {{"wikipedia", "bez dwukropka"}})).empty());
    OUGHT(source->address(carded(Kind::movie, {{"wikipedia", ":Tytuł"}})).empty());
    OUGHT(source->address(carded(Kind::movie, {{"wikipedia", "pl:"}})).empty());
    OUGHT(source->address(carded(Kind::movie, {})).empty());
    OUGHT(web->requests.empty());

    // The settings language in Wikipedia's notation: "pt-BR" is the Portuguese edition.
    web->said(linked("Q3", "ptwiki|enwiki"), answer(200, R"({"entities": {"Q3": {"sitelinks": {}}}})"));

    OUGHT(source->added(carded(Kind::movie, {{"wikidata", "Q3"}}), Tongue{"pt-BR", "en-US"}).get().all().empty());
    SAME(web->asked().back(), linked("Q3", "ptwiki|enwiki"));
}

// --- Wikidata for albums --------------------------------------------------------------------------

namespace {

// The host and target of a Wikidata entities request, with Polish and English labels.
std::string entities(const std::string& ids, const std::string& props) {
    return "www.wikidata.org/w/api.php?action=wbgetentities&format=json&props=" + twa::sources::kit::encoded(props) +
           "&languages=" + twa::sources::kit::encoded("pl|en") + "&ids=" + twa::sources::kit::encoded(ids);
}

}

TRIAL("Wikidata: an album with an id is completed with genres and label, albums are not searched") {
    const auto web = std::make_shared<Recorded>();
    const std::shared_ptr<Source> source = twa::sources::wikidata::source(
        talcite::Seam<Fetcher>{web}, twa::codecs::json(), twa::sources::wikidata::Setting{1, 1, std::chrono::milliseconds{1}});

    const std::string claim = R"({"rank": "normal", "mainsnak": {"datavalue": {"value": {"id": "%"}}}})";

    const auto claimed = [&claim](const std::string& id) {
        std::string made = claim;

        made.replace(made.find('%'), 1, id);

        return made;
    };

    web->said(entities("Q193496", "labels|claims"),
              answer(200, R"({"entities": {"Q193496": {"labels": {}, "claims": {"P136": [)" + claimed("Q49451") + R"(],
                                                                                  "P264": [)" + claimed("Q1") + R"(],
                                                                                  "P57": [)" + claimed("Q9") + R"(]}}}})"));
    web->said(entities("Q49451|Q1", "labels"),
              answer(200, R"({"entities": {"Q49451": {"labels": {"pl": {"value": "rock progresywny"}}},
                                           "Q1": {"labels": {"en": {"value": "Harvest"}}}}})"));

    const Card album = carded(Kind::album, {{"wikidata", "Q193496"}});

    OUGHT(source->knows(album));
    OUGHT(!source->knows(carded(Kind::album, {})));
    OUGHT(!source->knows(carded(Kind::track, {{"wikidata", "Q193496"}})));

    const Description told = source->added(album, polish).get();

    SAME(*told.get<std::vector<std::string>>(Trait::genre), std::vector<std::string>{"rock progresywny"});
    SAME(*told.get<std::vector<std::string>>(Trait::label), std::vector<std::string>{"Harvest"});
    OUGHT(told.get<std::vector<std::string>>(Trait::director) == nullptr);

    const std::size_t before = web->requests.size();

    OUGHT(source->seek(wanted("The Wall"), polish).get().empty());
    SAME(web->requests.size(), before);
}

TRIAL("Wikidata: a film with an id is completed with directors and the rest the details give") {
    const auto web = std::make_shared<Recorded>();
    const std::shared_ptr<Source> source = twa::sources::wikidata::source(
        talcite::Seam<Fetcher>{web}, twa::codecs::json(), twa::sources::wikidata::Setting{1, 1, std::chrono::milliseconds{1}});

    web->said(entities("Q496255", "labels|claims"),
              answer(200, R"({"entities": {"Q496255": {"labels": {}, "claims": {
                  "P57": [{"rank": "normal", "mainsnak": {"datavalue": {"value": {"id": "Q8"}}}}]}}}})"));
    web->said(entities("Q8", "labels"), answer(200, R"({"entities": {"Q8": {"labels": {"pl": {"value": "Michael Mann"}}}}})"));

    const Description told = source->added(carded(Kind::movie, {{"wikidata", "Q496255"}}), polish).get();

    SAME(*told.get<std::vector<std::string>>(Trait::director), std::vector<std::string>{"Michael Mann"});

    OUGHT(source->added(carded(Kind::movie, {}), polish).get().all().empty());
}

// An album from five sources, as the card combines it: MusicBrainz leads and gives the Wikidata id,
// then Wikidata adds the label, Wikipedia the description, ListenBrainz has nothing new (the genres
// are already there), and the Cover Art Archive gives the cover. "Sources:" names only those that
// gave something.
TRIAL("Album: MusicBrainz leads, Wikidata, Wikipedia and the cover complete, ListenBrainz with nothing new is silent") {
    const auto web = std::make_shared<Recorded>();
    const talcite::Seam<Fetcher> fetcher{web};

    web->said(looked(wall), answer(200, group));
    web->said(entities("Q193496", "labels|claims"),
              answer(200, R"({"entities": {"Q193496": {"labels": {}, "claims": {
                  "P264": [{"rank": "normal", "mainsnak": {"datavalue": {"value": {"id": "Q1"}}}}]}}}})"));
    web->said(entities("Q1", "labels"), answer(200, R"({"entities": {"Q1": {"labels": {"en": {"value": "Harvest"}}}}})"));
    web->said(linked("Q193496", "plwiki|enwiki"),
              answer(200, R"({"entities": {"Q193496": {"sitelinks": {"plwiki": {"title": "The Wall"}}}}})"));
    web->said(summary("pl", "The_Wall"), answer(200, R"({"type": "standard", "extract": "The Wall – album Pink Floyd."})"));
    web->said("api.listenbrainz.org/1/metadata/release_group/?release_group_mbids=" + wall + "&inc=tag",
              answer(200, R"({")" + wall + R"(": {"tag": {"release_group": [{"tag": "rock", "count": 1, "genre_mbid": "g"}]}}})"));
    web->said("coverartarchive.org/release-group/" + wall + "/front-500", answer(200, "okładka"));

    Search search;

    search.tongue = polish;
    search.sources = {
        talcite::Seam<Source>{musicbrainz::source(fetcher, twa::codecs::json(),
                                                  musicbrainz::Setting{1, 1, std::chrono::milliseconds{1}, std::chrono::milliseconds{0}})},
        talcite::Seam<Source>{twa::sources::coverart::source(fetcher)},
        talcite::Seam<Source>{twa::sources::wikidata::source(fetcher, twa::codecs::json(),
                                                             twa::sources::wikidata::Setting{1, 1, std::chrono::milliseconds{1}})},
        talcite::Seam<Source>{encyclopedia(web)},
        talcite::Seam<Source>{twa::sources::listenbrainz::source(
            fetcher, twa::codecs::json(),
            twa::sources::listenbrainz::Setting{1, 1, std::chrono::milliseconds{1}, std::chrono::milliseconds{0}})}};

    Candidate one;

    one.card = carded(Kind::album, {{"musicbrainzreleasegroup", wall}});
    one.source = "musicbrainz";
    one.id = wall;

    const Candidate made = detailed(search, one).get();

    SAME(made.card.identity.by, std::string{"Pink Floyd"});
    SAME(made.card.description.get<std::vector<std::string>>(Trait::genre)->front(), std::string{"progressive rock"});
    SAME(*made.card.description.get<std::vector<std::string>>(Trait::label), std::vector<std::string>{"Harvest"});
    SAME(*made.card.description.get<std::string>(Trait::plot), std::string{"The Wall – album Pink Floyd."});
    SAME(made.filled, (std::vector<std::string>{"wikidata", "wikipedia"}));

    SAME(origins(search, made), (std::vector<Origin>{{"musicbrainz", "https://musicbrainz.org/release-group/" + wall},
                                                     {"wikidata", "https://www.wikidata.org/wiki/Q193496"},
                                                     {"wikipedia", "https://pl.wikipedia.org/wiki/The_Wall"}}));

    SAME(talcite::text(posted(search, made).get()), std::string{"okładka"});
}
