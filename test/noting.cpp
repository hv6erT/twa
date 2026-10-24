#include "twa/nfo.hpp"
#include "talcite/bytes.hpp"

#include "xml.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "proving.hpp"
#include "twa/codecs.hpp"

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A separate file for each trial, cleaned up by itself.
struct Spot {
    stdfs::path where;

    // Picks a fresh file name in the temporary folder and makes sure nothing stands there.
    Spot() {
        static std::atomic<int> counted{0};

        where = stdfs::temp_directory_path() / ("twa-nfo-" + std::to_string(counted.fetch_add(1)) + ".nfo");

        std::error_code why;

        stdfs::remove(where, why);
    }

    // Removes the file and the one a safe write may have left beside it.
    ~Spot() {
        std::error_code why;

        stdfs::remove(where, why);

        stdfs::path beside = where;

        beside += ".new";

        stdfs::remove(beside, why);
    }

    // Writes the text into the file as it is.
    void planted(const std::string& text) const { std::ofstream{where, std::ios::binary} << text; }

    // The file's whole content as text.
    [[nodiscard]] std::string slurped() const {
        std::ifstream input{where, std::ios::binary};
        std::ostringstream held;

        held << input.rdbuf();

        return held.str();
    }

    // Whether the file exists.
    [[nodiscard]] bool exists() const {
        std::error_code why;

        return stdfs::is_regular_file(where, why);
    }

    // `Nfo` is a value and knows nothing of the disk: the trial reads and writes the file, as in
    // the program the scan does in the pool or the card window through a promise. A missing file
    // throws, as the caller would.
    [[nodiscard]] talcite::Bytes loaded() const {
        if (!exists()) throw std::runtime_error{"Cannot read the NFO file."};

        return talcite::bytes(slurped());
    }

    // Writes the bytes into the file, replacing what was there.
    void saved(const talcite::Bytes& given) const {
        std::ofstream output{where, std::ios::binary | std::ios::trunc};

        output.write(reinterpret_cast<const char*>(given.data()), static_cast<std::streamsize>(given.size()));
    }
};

// An identity of the given kind, title, years and artist.
Identity built(Kind kind, std::string title, Years years = {}, std::string by = {}) {
    Identity one;

    one.kind = kind;
    one.title = std::move(title);
    one.by = std::move(by);
    one.years = years;

    return one;
}

// An identity nested under a parent, such as a season under a series, with its number.
Identity within(Kind kind, std::string title, int number, Identity above) {
    Identity one = built(kind, std::move(title));

    one.number = number;
    one.parent = std::make_shared<const Identity>(std::move(above));

    return one;
}

// A film card with a trait of every form: text, list, cast with role and thumbnail, ids, date.
Card filmed() {
    Card made;

    made.identity = built(Kind::movie, "Heat", {1995, std::nullopt});
    made.description.set(Trait::plot, std::string{"A heist & its cost."});
    made.description.set(Trait::outline, std::string{"Short."});
    made.description.set(Trait::tagline, std::string{"A Los Angeles crime saga."});
    made.description.set(Trait::rated, std::string{"R"});
    made.description.set(Trait::collection, std::string{"Mann Collection"});
    made.description.set(Trait::language, std::string{"en"});
    made.description.set(Trait::runtime, std::chrono::minutes{170});
    made.description.set(Trait::genre, std::vector<std::string>{"Crime", "Drama"});
    made.description.set(Trait::tag, std::vector<std::string>{"favourite"});
    made.description.set(Trait::country, std::vector<std::string>{"USA"});
    made.description.set(Trait::studio, std::vector<std::string>{"Warner Bros."});
    made.description.set(Trait::director, std::vector<std::string>{"Michael Mann"});
    made.description.set(Trait::writer, std::vector<std::string>{"Michael Mann"});
    made.description.set(Trait::cast, std::vector<Actor>{{"Al Pacino", "Vincent Hanna", "pacino.jpg"},
                                                        {"Robert De Niro", "Neil McCauley", ""}});
    made.description.set(Trait::ids, std::map<std::string, std::string>{{"tmdb", "949"}, {"imdb", "tt0113277"}});
    made.description.set(Trait::premiered, std::chrono::year_month_day{std::chrono::year{1995},
                                                                       std::chrono::month{12},
                                                                       std::chrono::day{15}});

    return made;
}

// An album card with an artist, a review and a true/false trait.
Card sung() {
    Card made;

    made.identity = built(Kind::album, "Album", {1999, std::nullopt}, "Band");
    made.description.set(Trait::plot, std::string{"A review."});
    made.description.set(Trait::compilation, true);
    made.description.set(Trait::style, std::vector<std::string>{"Rock"});
    made.description.set(Trait::mood, std::vector<std::string>{"Loud"});
    made.description.set(Trait::theme, std::vector<std::string>{"Road"});
    made.description.set(Trait::label, std::vector<std::string>{"Indie"});
    made.description.set(Trait::genre, std::vector<std::string>{"Rock"});
    made.description.set(Trait::premiered, std::chrono::year_month_day{std::chrono::year{1999},
                                                                       std::chrono::month{6},
                                                                       std::chrono::day{1}});

    return made;
}

// An episode card under a season and a series, with its air date.
Card aired() {
    Card made;

    made.identity = within(Kind::episode, "Pilot", 5,
                           within(Kind::season, {}, 2, built(Kind::series, "Show", {2001, 2004})));
    made.description.set(Trait::aired, std::chrono::year_month_day{std::chrono::year{2002},
                                                                   std::chrono::month{3},
                                                                   std::chrono::day{9}});
    made.description.set(Trait::plot, std::string{"It begins."});

    return made;
}

// Where the text contains the piece, or npos.
std::size_t found(const std::string& text, const std::string& what) { return text.find(what); }

// The XML seam on a real adapter: twa is not talcite and needs no fake parser.
twa::codecs::Xml codec() {
    return twa::codecs::Xml{talcite::adapters::pugixml::codec()};
}

}

// --- Both ways -----------------------------------------------------------------------------------

// A new file: the declaration, the root from the table of kinds, every form written and read back
// without loss: text, list, cast with role and thumbnail, ids with their type, collection as
// set/name.
TRIAL("NFO: a film goes to disk and comes back in every form") {
    const Spot spot;

    {
        Nfo one{codec()};

        ought(!spot.exists());
        ought(!one.kind().has_value());

        one.describe(filmed(), Layout::jellyfin);
        spot.saved(one.bytes());

        ought(spot.exists());
    }

    const std::string raw = spot.slurped();

    ought(raw.starts_with("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"));
    ought(found(raw, "<movie>") != std::string::npos);
    ought(found(raw, "<title>Heat</title>") != std::string::npos);
    ought(found(raw, "<year>1995</year>") != std::string::npos);
    ought(found(raw, "A heist &amp; its cost.") != std::string::npos);
    ought(found(raw, "<set>") != std::string::npos);
    ought(found(raw, "<name>Mann Collection</name>") != std::string::npos);
    ought(found(raw, "<uniqueid type=\"tmdb\" default=\"true\">949</uniqueid>") != std::string::npos);
    ought(found(raw, "<uniqueid type=\"imdb\">tt0113277</uniqueid>") != std::string::npos);
    ought(found(raw, "<credits>Michael Mann</credits>") != std::string::npos);
    ought(found(raw, "<originallanguage>en</originallanguage>") != std::string::npos);
    ought(found(raw, "<premiered>1995-12-15</premiered>") != std::string::npos);
    ought(found(raw, "<order>0</order>") < found(raw, "<order>1</order>"));
    ought(found(raw, "- Twilight Archivist for jellyfin-->") != std::string::npos);
    ought(found(raw, "<!--created on ") < found(raw, "<movie>"));

    Nfo again{codec()};

    again.bytes(spot.loaded());

    same(again.kind(), std::optional{Kind::movie});
    same(again.title(), std::string{"Heat"});
    ought(again.description() == filmed().description);
}

TRIAL("NFO: an album writes review instead of plot, the artist and a boolean") {
    const Spot spot;

    {
        Nfo one{codec()};

        one.describe(sung(), Layout::jellyfin);
        spot.saved(one.bytes());
    }

    const std::string raw = spot.slurped();

    ought(found(raw, "<album>") != std::string::npos);
    ought(found(raw, "<review>A review.</review>") != std::string::npos);
    ought(found(raw, "<plot>") == std::string::npos);
    ought(found(raw, "<compilation>true</compilation>") != std::string::npos);
    ought(found(raw, "<albumArtistCredits>") != std::string::npos);
    ought(found(raw, "<artist>Band</artist>") != std::string::npos);
    ought(found(raw, "<label>Indie</label>") != std::string::npos);
    ought(found(raw, "<releasedate>1999-06-01</releasedate>") != std::string::npos);
    ought(found(raw, "<premiered>") == std::string::npos);

    Nfo again{codec()};

    again.bytes(spot.loaded());

    same(again.kind(), std::optional{Kind::album});
    ought(again.description() == sung().description);
}

TRIAL("NFO: an episode carries its numbers, the series and the date") {
    const Spot spot;

    {
        Nfo one{codec()};

        one.describe(aired(), Layout::jellyfin);
        spot.saved(one.bytes());
    }

    const std::string raw = spot.slurped();

    ought(found(raw, "<episodedetails>") != std::string::npos);
    ought(found(raw, "<season>2</season>") != std::string::npos);
    ought(found(raw, "<episode>5</episode>") != std::string::npos);
    ought(found(raw, "<showtitle>Show</showtitle>") != std::string::npos);
    ought(found(raw, "<aired>2002-03-09</aired>") != std::string::npos);
    ought(found(raw, "<year>") == std::string::npos);

    Nfo again{codec()};

    again.bytes(spot.loaded());

    same(again.kind(), std::optional{Kind::episode});
    ought(again.description() == aired().description);
}

TRIAL("NFO: a series and a season have their own roots") {
    const Spot spot;

    Card show;

    show.identity = built(Kind::series, "Show", {2001, 2004});
    show.description.set(Trait::status, std::string{"Ended"});

    {
        Nfo one{codec()};

        one.describe(show, Layout::jellyfin);
        spot.saved(one.bytes());
    }

    ought(found(spot.slurped(), "<tvshow>") != std::string::npos);
    ought(found(spot.slurped(), "<status>Ended</status>") != std::string::npos);

    const Spot other;

    Card part;

    part.identity = within(Kind::season, {}, 2, show.identity);

    {
        Nfo one{codec()};

        one.describe(part, Layout::jellyfin);
        other.saved(one.bytes());
    }

    ought(found(other.slurped(), "<season>") != std::string::npos);
    ought(found(other.slurped(), "<seasonnumber>2</seasonnumber>") != std::string::npos);
    ought(found(other.slurped(), "<title>") == std::string::npos);

    Nfo kodi{codec()};

    threw(kodi.describe(part, Layout::kodi));
    threw(kodi.describe(part, Layout::plex));

    kodi.describe(part, Layout::emby);
    kodi.describe(part, Layout::neutral);
}

// --- Target system and signature -----------------------------------------------------------------

// Jellyfin and Emby sign themselves in a comment; Kodi does not, so it cannot be recognized; a
// foreign producer (tinyMediaManager) says nothing about the system either. Our signature says whom
// the file is for.
TRIAL("NFO: the system is recognized by the producer's comment") {
    const Spot spot;

    spot.planted("<?xml version=\"1.0\"?>\n<!--created on 2020-05-27 13:44:08 - Jellyfin 10.5.5-->\n<movie><title>X</title></movie>");

    Nfo jellyfin{codec()};

    jellyfin.bytes(spot.loaded());

    same(jellyfin.layout(), std::optional{Layout::jellyfin});

    spot.planted("<!--created on 2016-02-03 - Emby 3.0.5811.6--><movie><title>X</title></movie>");

    Nfo emby{codec()};

    emby.bytes(spot.loaded());

    same(emby.layout(), std::optional{Layout::emby});

    spot.planted("<!--created on 2020-01-01 - tinyMediaManager 4.0.1--><movie><title>X</title></movie>");

    Nfo foreign{codec()};

    foreign.bytes(spot.loaded());

    ought(!foreign.layout().has_value());

    spot.planted("<movie><title>X</title></movie>");

    Nfo silent{codec()};

    silent.bytes(spot.loaded());

    ought(!silent.layout().has_value());

    Nfo none{codec()};

    ought(!none.layout().has_value());
}

TRIAL("NFO: our signature comes back as the system, is not doubled and does not take a foreign one") {
    const Spot spot;

    spot.planted("<!--created on 2020-05-27 13:44:08 - Jellyfin 10.5.5--><movie><title>X</title></movie>");

    {
        Nfo one{codec()};

        one.bytes(spot.loaded());
        one.describe(filmed(), Layout::kodi);
        spot.saved(one.bytes());
    }

    {
        Nfo one{codec()};

        one.bytes(spot.loaded());

        same(one.layout(), std::optional{Layout::kodi});

        one.describe(filmed(), Layout::emby);
        spot.saved(one.bytes());
    }

    const std::string raw = spot.slurped();

    same(std::count(raw.begin(), raw.end(), '!'), std::ptrdiff_t{2});
    ought(found(raw, "Jellyfin 10.5.5") != std::string::npos);
    ought(found(raw, "Twilight Archivist for emby") != std::string::npos);
    ought(found(raw, "Twilight Archivist for kodi") == std::string::npos);

    Nfo again{codec()};

    again.bytes(spot.loaded());

    same(again.layout(), std::optional{Layout::emby});
}

TRIAL("NFO: the default id follows the order, and without known ones it is the first") {
    const Spot spot;

    Card card;

    card.identity = built(Kind::movie, "Heat", {1995, std::nullopt});
    card.description.set(Trait::ids, std::map<std::string, std::string>{{"imdb", "tt1"}, {"tvdb", "7"}});

    Nfo one{codec()};

    one.describe(card, Layout::kodi);
    spot.saved(one.bytes());

    ought(found(spot.slurped(), "<uniqueid type=\"imdb\" default=\"true\">tt1</uniqueid>") != std::string::npos);
    ought(found(spot.slurped(), "<uniqueid type=\"tvdb\">7</uniqueid>") != std::string::npos);

    card.description.set(Trait::ids, std::map<std::string, std::string>{{"zzz", "1"}, {"aaa", "2"}});

    Nfo other{codec()};

    other.bytes(spot.loaded());
    other.describe(card, Layout::kodi);
    spot.saved(other.bytes());

    ought(found(spot.slurped(), "<uniqueid type=\"aaa\" default=\"true\">2</uniqueid>") != std::string::npos);
    ought(found(spot.slurped(), "<uniqueid type=\"zzz\">1</uniqueid>") != std::string::npos);
}

TRIAL("NFO: Jellyfin's old ids are read when there is no uniqueid") {
    const Spot spot;

    spot.planted("<movie><title>X</title><tmdbid>949</tmdbid><imdbid>tt0113277</imdbid></movie>");

    Nfo one{codec()};

    one.bytes(spot.loaded());

    // We keep the description in a variable: `get` returns a pointer into it, and a temporary
    // description would die at the end of the line.
    const twa::shelf::Description told = one.description();
    const std::map<std::string, std::string>* ids = told.get<std::map<std::string, std::string>>(Trait::ids);

    ought(ids != nullptr);
    same(ids->at("tmdb"), std::string{"949"});
    same(ids->at("imdb"), std::string{"tt0113277"});

    spot.planted("<movie><tmdbid>1</tmdbid><uniqueid type=\"tvdb\">7</uniqueid></movie>");

    Nfo other{codec()};

    other.bytes(spot.loaded());

    same((other.description().get<std::map<std::string, std::string>>(Trait::ids)->size()), std::size_t{1});
}

// --- Merging -------------------------------------------------------------------------------------

// Foreign content stays: the watched state, ratings, artwork, a comment and an element we do not
// know, in the order they were in. Ours goes where it stood; a trait that is absent does not touch
// the file.
TRIAL("NFO: merging leaves foreign elements in place and in order") {
    const Spot spot;

    spot.planted(R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<movie>
  <title>Old</title>
  <playcount>3</playcount>
  <!-- kept -->
  <plot>Old plot</plot>
  <genre>Crime</genre>
  <genre>Thriller</genre>
  <mpaa>R</mpaa>
  <ratings><rating name="imdb" max="10" default="true"><value>8.3</value><votes>1</votes></rating></ratings>
  <thumb aspect="poster">poster.jpg</thumb>
  <lastplayed>2020-01-01</lastplayed>
  <custom>mine</custom>
</movie>
)");

    Card card;

    card.identity = built(Kind::movie, "Heat", {1995, std::nullopt});
    card.description.set(Trait::plot, std::string{"New plot"});
    card.description.set(Trait::genre, std::vector<std::string>{"Drama"});

    {
        Nfo one{codec()};

        one.bytes(spot.loaded());

        same(one.title(), std::string{"Old"});

        one.describe(card, Layout::jellyfin);
        spot.saved(one.bytes());
    }

    const std::string raw = spot.slurped();

    ought(found(raw, "<title>Heat</title>") != std::string::npos);
    ought(found(raw, "<title>Old</title>") == std::string::npos);
    ought(found(raw, "<plot>New plot</plot>") != std::string::npos);
    ought(found(raw, "Old plot") == std::string::npos);
    ought(found(raw, "<genre>Drama</genre>") != std::string::npos);
    ought(found(raw, "Thriller") == std::string::npos);
    ought(found(raw, "<mpaa>R</mpaa>") != std::string::npos);
    ought(found(raw, "<playcount>3</playcount>") != std::string::npos);
    ought(found(raw, "<!-- kept -->") != std::string::npos);
    ought(found(raw, "<votes>1</votes>") != std::string::npos);
    ought(found(raw, "<thumb aspect=\"poster\">poster.jpg</thumb>") != std::string::npos);
    ought(found(raw, "<custom>mine</custom>") != std::string::npos);
    same(std::count(raw.begin(), raw.end(), '!'), std::ptrdiff_t{2});

    ought(found(raw, "<playcount>") < found(raw, "<plot>"));
    ought(found(raw, "<plot>") < found(raw, "<genre>"));
    ought(found(raw, "<genre>") < found(raw, "<mpaa>"));
    ought(found(raw, "<mpaa>") < found(raw, "<ratings>"));
    ought(found(raw, "<ratings>") < found(raw, "<custom>"));
}

TRIAL("NFO: drop takes a trait away, and without a document does nothing") {
    const Spot spot;

    spot.planted("<movie><title>Heat</title><genre>A</genre><plot>P</plot><genre>B</genre></movie>");

    Nfo one{codec()};

    one.bytes(spot.loaded());
    one.drop(Trait::genre);
    spot.saved(one.bytes());

    const std::string raw = spot.slurped();

    ought(found(raw, "<genre>") == std::string::npos);
    ought(found(raw, "<plot>P</plot>") != std::string::npos);
    ought(!one.description().has(Trait::genre));

    Nfo empty{codec()};

    empty.drop(Trait::plot);

    ought(!empty.kind().has_value());
}

// A title that is only the tags of a release ("720p]", as twa once wrote from a torn name) is no
// title: it reads as none and is marked, an identity without a title takes it away and leaves the
// numbers and the rest, and one with a title puts that in its place. A real title stays whatever
// the identity says, and an episode the document does not hold is not present.
TRIAL("NFO: a title of release tags is none, and an identity without a title takes it away") {
    const Spot spot;

    spot.planted("<episodedetails><title>720p]</title><season>1</season><episode>4</episode><plot>P</plot></episodedetails>");

    Nfo one{codec()};

    one.bytes(spot.loaded());
    one.aim(4);

    same(one.title(), std::string{});
    ought(one.mistitled());
    ought(one.present());

    Card untitled = aired();

    untitled.identity.title.clear();
    untitled.identity.number = 4;
    untitled.description = Description{};

    one.describe(untitled, Layout::jellyfin);
    spot.saved(one.bytes());

    const std::string raw = spot.slurped();

    ought(found(raw, "<title>") == std::string::npos);
    ought(found(raw, "<episode>4</episode>") != std::string::npos);
    ought(found(raw, "<plot>P</plot>") != std::string::npos);
    ought(!one.mistitled());

    Nfo named{codec()};

    named.bytes(talcite::bytes("<episodedetails><title>1080p WEB-DL</title><episode>4</episode></episodedetails>"));
    named.aim(4);

    Card titled = untitled;

    titled.identity.title = "Episode 4";

    named.describe(titled, Layout::jellyfin);

    same(named.title(), std::string{"Episode 4"});

    Nfo kept{codec()};

    kept.bytes(talcite::bytes("<episodedetails><title>Web</title><episode>4</episode></episodedetails>"));
    kept.aim(4);

    ought(!kept.mistitled());

    kept.describe(untitled, Layout::jellyfin);

    same(kept.title(), std::string{"Web"});

    kept.aim(5);

    ought(!kept.present());
}

TRIAL("NFO: a trait outside the kind's mask does not go to disk") {
    const Spot spot;

    Card card;

    card.identity = built(Kind::movie, "Heat", {1995, std::nullopt});
    card.description.set(Trait::compilation, true);
    card.description.set(Trait::plot, std::string{"P"});

    Nfo one{codec()};

    one.describe(card, Layout::jellyfin);
    spot.saved(one.bytes());

    ought(found(spot.slurped(), "compilation") == std::string::npos);
    ought(found(spot.slurped(), "<plot>P</plot>") != std::string::npos);
}

// --- Reading foreign files -----------------------------------------------------------------------

// Someone else wrote the file: a bad number, a bad date and an actor without a name drop out
// quietly, while the old form of a collection (bare text in set) and an id without a type can still
// be read.
TRIAL("NFO: reading is lenient with a foreign file") {
    const Spot spot;

    spot.planted(R"(<movie>
  <title>Heat</title>
  <runtime>abc</runtime>
  <premiered>1995-12-15</premiered>
  <set>Old Style</set>
  <actor><role>Nobody</role></actor>
  <actor><name>Al Pacino</name></actor>
  <uniqueid>949</uniqueid>
  <uniqueid type="">950</uniqueid>
  <genre></genre>
  <plot></plot>
</movie>)");

    Nfo one{codec()};

    one.bytes(spot.loaded());

    const Description told = one.description();

    ought(!told.has(Trait::runtime));
    ought(!told.has(Trait::plot));
    ought(!told.has(Trait::genre));
    same(*told.get<std::string>(Trait::collection), std::string{"Old Style"});
    same(told.get<std::vector<Actor>>(Trait::cast)->size(), std::size_t{1});
    same(told.get<std::vector<Actor>>(Trait::cast)->front().name, std::string{"Al Pacino"});
    same((told.get<std::map<std::string, std::string>>(Trait::ids)->at("default")), std::string{"949"});
    same((told.get<std::map<std::string, std::string>>(Trait::ids)->size()), std::size_t{1});
}

TRIAL("NFO: a bad date and a negative runtime are left out, valid ones go in") {
    const Spot spot;

    spot.planted("<album><compilation>false</compilation></album>");

    Nfo album{codec()};

    album.bytes(spot.loaded());

    same(*album.description().get<bool>(Trait::compilation), false);

    spot.planted("<episodedetails><aired>2023-02-30</aired><runtime>-5</runtime></episodedetails>");

    Nfo one{codec()};

    one.bytes(spot.loaded());

    ought(!one.description().has(Trait::aired));
    ought(!one.description().has(Trait::runtime));

    spot.planted("<episodedetails><aired>2023-02-28</aired><runtime>45</runtime></episodedetails>");

    Nfo other{codec()};

    other.bytes(spot.loaded());

    same(other.description().get<std::chrono::minutes>(Trait::runtime)->count(), 45L);
    same(static_cast<unsigned>(other.description().get<std::chrono::year_month_day>(Trait::aired)->day()), 28u);
}

// --- Errors --------------------------------------------------------------------------------------

// Bytes that could not be parsed close the document: after a failed `bytes`, `describe` refuses,
// because otherwise the card would create a new document and the caller would sweep away someone
// else's file. A missing file is the caller's business: `Nfo` got no bytes, so it stays fresh and
// can be described.
TRIAL("NFO: non-XML and a foreign root throw and close the document, a missing file leaves it fresh") {
    const Spot spot;

    Nfo missing{codec()};

    threw(missing.bytes(spot.loaded()));
    ought(!missing.kind().has_value());

    missing.describe(filmed(), Layout::jellyfin);

    same(missing.kind(), std::optional{Kind::movie});

    spot.planted("this is not xml <<<");

    Nfo broken{codec()};

    threw(broken.bytes(spot.loaded()));
    ought(!broken.kind().has_value());
    threw(broken.describe(filmed(), Layout::jellyfin));
    threw((void)broken.bytes());

    same(spot.slurped(), std::string{"this is not xml <<<"});

    spot.planted("<foo><title>x</title></foo>");

    Nfo foreign{codec()};

    threw(foreign.bytes(spot.loaded()));
    ought(!foreign.kind().has_value());
    same(foreign.title(), std::string{});
    threw(foreign.describe(filmed(), Layout::jellyfin));

    spot.planted("<movie><title>Heat</title></movie>");

    foreign.bytes(spot.loaded());
    foreign.describe(filmed(), Layout::jellyfin);
    spot.saved(foreign.bytes());

    ought(found(spot.slurped(), "<plot>") != std::string::npos);
}

TRIAL("NFO: a root of another kind than the card throws, so do a kind without NFO and an empty write") {
    const Spot spot;

    spot.planted("<tvshow><title>Show</title></tvshow>");

    Nfo one{codec()};

    one.bytes(spot.loaded());

    threw(one.describe(filmed(), Layout::jellyfin));

    Card song;

    song.identity = within(Kind::track, "Song", 5, built(Kind::album, "Album", {1999, std::nullopt}, "Band"));

    Nfo other{codec()};

    threw(other.describe(song, Layout::jellyfin));
    threw((void)other.bytes());

    same(spot.slurped(), std::string{"<tvshow><title>Show</title></tvshow>"});
}

TRIAL("NFO: new elements stand where the first old one stood") {
    const Spot spot;

    spot.planted("<movie><a>1</a><genre>X</genre><b>2</b><genre>Y</genre><c>3</c></movie>");

    Card card;

    card.identity = built(Kind::movie, "Heat", {1995, std::nullopt});
    card.description.set(Trait::genre, std::vector<std::string>{"P", "Q"});

    Nfo one{codec()};

    one.bytes(spot.loaded());
    one.describe(card, Layout::jellyfin);
    spot.saved(one.bytes());

    const std::string raw = spot.slurped();

    ought(found(raw, "<a>1</a>") < found(raw, "<genre>P</genre>"));
    ought(found(raw, "<genre>P</genre>") < found(raw, "<genre>Q</genre>"));
    ought(found(raw, "<genre>Q</genre>") < found(raw, "<b>2</b>"));
    ought(found(raw, "<b>2</b>") < found(raw, "<c>3</c>"));
    ought(found(raw, "<genre>X</genre>") == std::string::npos);
    ought(found(raw, "<genre>Y</genre>") == std::string::npos);
    ought(raw.find("<!--", found(raw, "<movie>")) == std::string::npos);
}

// Without an XML provider nothing is read or written; a missing provider is talcite's `Unbound`. A
// document in memory can still be built, because building needs no parser.
TRIAL("NFO: without an XML provider reading and writing throw Unbound, building works") {
    const Spot spot;

    spot.planted("<movie><title>Heat</title></movie>");

    Nfo one{twa::codecs::Xml{}};

    bool amiss = false;

    try {
        one.bytes(spot.loaded());
    } catch (const talcite::Unbound&) {
        amiss = true;
    }

    ought(amiss);

    Nfo fresh{twa::codecs::Xml{}};

    fresh.describe(filmed(), Layout::kodi);

    same(fresh.kind(), std::optional{Kind::movie});
    same(fresh.title(), std::string{"Heat"});

    amiss = false;

    try {
        spot.saved(fresh.bytes());
    } catch (const talcite::Unbound&) {
        amiss = true;
    }

    ought(amiss);
    same(spot.slurped(), std::string{"<movie><title>Heat</title></movie>"});
}
