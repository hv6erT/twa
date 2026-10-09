#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/nfo.hpp"
#include "twa/shelf.hpp"

#include "image.hpp"
#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// NFO seriali (L9b2): `tvshow.nfo`, `season.nfo` w układach z sezonem w katalogu i NFO każdego
// odcinka — w planie za kandydatem, po szczegółach serialu i odcinków z przygotowania, z kilkoma
// korzeniami w pliku z kilkoma odcinkami — i plakat serialu w jego katalogu. Źródło to atrapa.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

bool there(const stdfs::path& root, const std::string& relative) {
    std::error_code why;

    return stdfs::exists(root / pathed(relative), why);
}

Library shelf_of(const stdfs::path& root, Layout layout = Layout::jellyfin, bool described = true) {
    return Library{root, layout, Realm::film, described};
}

History chronicle(const stdfs::path& root) { return History{root, twa::codecs::json()}; }

Candidate breaking() {
    Candidate made;

    made.source = "atrapa";
    made.id = "1396";
    made.poster = "https://obrazy/breaking.jpg";
    made.card.identity.kind = Kind::series;
    made.card.identity.title = "Breaking Bad";
    made.card.identity.years = Years{2008, 2013};
    made.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"atrapa", "1396"}}});

    return made;
}

Card show_card() {
    Card made = breaking().card;

    made.description.set(Trait::plot, Value{std::string{"Nauczyciel chemii."}});
    made.description.set(Trait::studio, Value{std::vector<std::string>{"AMC"}});
    made.description.set(Trait::language, Value{std::string{"en"}});

    return made;
}

// Karta odcinka ze źródła: tytuł, oryginalny, zarys — tak oddaje `Source::episodes`.
Card episode_card(int season, int number, const std::string& title) {
    Card made;

    made.identity.kind = Kind::episode;
    made.identity.title = title;
    made.identity.number = number;
    made.identity.parent = std::make_shared<const Identity>(Identity{Kind::season, "", "", {}, season, {}, {}});
    made.description.set(Trait::original, Value{title});
    made.description.set(Trait::plot, Value{"Zarys " + std::to_string(season) + "x" + std::to_string(number) + "."});

    return made;
}

// PNG 20×8 — ten sam co w próbach plakatów filmu.
talcite::Bytes picture() {
    constexpr unsigned char png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x14,
        0x00, 0x00, 0x00, 0x08, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf9, 0x9d, 0xdf, 0xed, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41,
        0x54, 0x78, 0xda, 0x63, 0xb0, 0xd9, 0x77, 0xf2, 0x3f, 0x35, 0x31, 0xc3, 0x08, 0x34, 0x70, 0x14, 0x50, 0x0c, 0x00, 0x95,
        0xa6, 0xdc, 0xa1, 0x9f, 0x6d, 0x4f, 0xb7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    talcite::Bytes made;

    for (const unsigned char one : png) made.push_back(std::byte{one});

    return made;
}

// Atrapa: szczegóły serialu, odcinki sezonów (albo odmowa) i plakat; liczy pytania.
class Captioned : public Source {
public:
    [[nodiscard]] std::string_view name() const override { return "Atrapa"; }

    [[nodiscard]] std::string_view id() const override { return "atrapa"; }

    [[nodiscard]] bool suits(Kind) const override { return true; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{breaking()}); }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate, Tongue) override {
        details.fetch_add(1);

        return talcite::Promise<Card>{[](auto resolve, auto) { resolve(show_card()); }};
    }

    [[nodiscard]] talcite::Promise<std::vector<Card>> episodes(Candidate show, int season, Tongue) override {
        {
            const std::lock_guard<std::mutex> held{guard_};

            seasons.insert(season);

            const std::string* language = show.card.description.get<std::string>(Trait::language);

            languages.push_back(language != nullptr ? *language : "");
        }

        return talcite::Promise<std::vector<Card>>{[this, season](auto resolve, auto reject) {
            if (failing.load()) {
                reject(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, "Atrapa milczy."}));

                return;
            }

            std::vector<Card> made;

            // Źródło nie zna tytułu odcinka 2x1 — wtedy zostaje tytuł z dysku.
            for (int number = 1; number <= 3; ++number)
                made.push_back(episode_card(season, number,
                                            season == 2 && number == 1 ? std::string{}
                                                                       : "Odcinek " + std::to_string(season) + "x" + std::to_string(number)));

            resolve(std::move(made));
        }};
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        posters.fetch_add(1);

        return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(picture()); }};
    }

    std::atomic<int> details{0};
    std::atomic<int> posters{0};
    std::atomic<bool> failing{false};
    std::set<int> seasons;
    std::vector<std::string> languages;

private:
    std::mutex guard_;
};

Search searched(const std::shared_ptr<Source>& one) {
    Search made;

    made.sources.push_back(talcite::Seam<Source>{one});
    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

talcite::Seam<talcite::ImageProvider> images() {
    return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()};
}

// Plan biblioteki z kandydatem wybranym dla pierwszej pozycji serialowej — tą samą drogą co wybór
// człowieka — i sam ten serial, pewny, jak go oddaje okno planu.
Plan chose(const Library& on) {
    Plan made = planned(on, coded()).await();

    std::size_t at = 0;

    while (at < made.placements.size() && made.placements[at].parts.empty()) ++at;

    if (at == made.placements.size()) throw std::runtime_error{"W planie nie ma serialu."};

    made.placements[at].candidates = {Ranked{breaking(), 1.0}};

    Plan picked = chosen(std::move(made), at, 0).await();

    Placement one = picked.placements[at];

    one.standing = Standing::certain;

    picked.placements = {one};
    picked.clashes.clear();

    return picked;
}

// Kroki NFO pozycji jednym napisem: `+` nowe, `~` uzupełniane.
std::string notes(const Placement& one) {
    std::string made;

    for (const Step& step : one.steps)
        if (const auto* wrote = std::get_if<Wrote>(&step))
            made += std::string{made.empty() ? "" : " | "} + (wrote->fresh ? "+ " : "~ ") + slashed(wrote->at);

    return made;
}

// Odcinek z pliku NFO: tytuł i zarys korzenia o tym numerze.
struct Episode {
    std::string title;
    std::string plot;
};

Episode episode_in(const stdfs::path& where, int number) {
    Nfo one{coded()};

    one.bytes(talcite::bytes(inside(where)));
    one.aim(number);

    const Description told = one.description();
    const std::string* plot = told.get<std::string>(Trait::plot);

    return Episode{one.title(), plot != nullptr ? *plot : std::string{}};
}

std::size_t roots_in(const stdfs::path& where) {
    const std::string text = inside(where);

    std::size_t made = 0;

    for (std::size_t at = text.find("<episodedetails>"); at != std::string::npos; at = text.find("<episodedetails>", at + 1)) ++made;

    return made;
}

}

// --- Kroki NFO w planie --------------------------------------------------------------------------

// Za kandydatem serial dostaje na końcu kroki NFO: serialu, sezonu w jego katalogu (Jellyfin) i każdego
// odcinka obok wideo, pod tym samym trzonem — także odcinka, który już stoi na miejscu.
TRIAL("Seriale: NFO serialu, sezonów i odcinków za kandydatem") {
    const stdfs::path root = nooked("twa-l9b2-kroki");

    put(root, "Breaking.Bad.S01E01.720p.mkv", "e1");
    put(root, "Breaking.Bad.S01E02E03.mkv", "e2");
    put(root, "Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E01 - Grilled.mkv", "e4");

    const Placement one = chose(shelf_of(root)).placements.front();

    same(notes(one), std::string{"+ Breaking Bad (2008-2013)/tvshow.nfo | + Breaking Bad (2008-2013)/Season 01/season.nfo | + Breaking Bad (2008-2013)/Season 02/season.nfo | + Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E01 - Grilled.nfo | + Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E01.nfo | + Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E02-E03.nfo"});
}

// Kodi opisuje sezony w NFO serialu, więc `season.nfo` nie ma (i pisze serial samym rokiem); biblioteka bez NFO (Plex) nie dostaje
// żadnego kroku, a rozpoznanie z dysku — bez kandydata — nie ma czego dopisać.
TRIAL("Seriale: bez season.nfo w Kodi, bez NFO w bibliotece bez opisów i bez kandydata") {
    const stdfs::path root = nooked("twa-l9b2-uklady");

    put(root, "Breaking.Bad.S01E01.720p.mkv", "e1");

    same(notes(chose(shelf_of(root, Layout::kodi)).placements.front()),
         std::string{"+ Breaking Bad (2008)/tvshow.nfo | + Breaking Bad (2008)/Season 01/Breaking Bad S01E01.nfo"});

    ought(notes(chose(shelf_of(root, Layout::jellyfin, false)).placements.front()).empty());

    for (const Placement& each : planned(shelf_of(root), coded()).await().placements) ought(notes(each).empty());
}

// NFO, które już jest, uzupełnia się (`~`): `tvshow.nfo` w katalogu serialu, który zmienia nazwę —
// dysk pyta się o nie pod nazwą sprzed przenosin — i NFO odcinka, które jedzie z wideo jako plik
// towarzyszący.
TRIAL("Seriale: NFO uzupełniane — w przemianowanym katalogu i jadące z wideo") {
    const stdfs::path root = nooked("twa-l9b2-uzupelniane");

    put(root, "Breaking.Bad.2008.1080p/tvshow.nfo", "<tvshow><title>Breaking Bad</title></tvshow>");
    put(root, "Breaking.Bad.2008.1080p/Season 01/Breaking.Bad.S01E01.mkv", "e1");
    put(root, "Breaking.Bad.2008.1080p/Season 01/Breaking.Bad.S01E01.nfo", "<episodedetails/>");

    same(notes(chose(shelf_of(root)).placements.front()),
         std::string{"~ Breaking Bad (2008-2013)/tvshow.nfo | + Breaking Bad (2008-2013)/Season 01/season.nfo | ~ Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E01.nfo"});
}

// Odcinek, który zostaje przez kolizję, nie ma NFO, a jego sezon — gdy nic w nim nie idzie.
TRIAL("Seriale: odcinek w kolizji i jego pusty sezon bez NFO") {
    const stdfs::path root = nooked("twa-l9b2-kolizja");

    put(root, "Breaking.Bad.S01E01.mkv", "e1");
    put(root, "Breaking.Bad.S02E01.mkv", "e4");
    put(root, "Breaking Bad (2008-2013)/Season 02/Breaking Bad S02E01.mkv", "inny");

    same(notes(chose(shelf_of(root)).placements.front()),
         std::string{"+ Breaking Bad (2008-2013)/tvshow.nfo | + Breaking Bad (2008-2013)/Season 01/season.nfo | + Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E01.nfo"});
}

// Plik albo film w miejscu katalogu serialu blokuje cały serial — wtedy żadnego NFO.
TRIAL("Seriale: serial zablokowany w całości nie ma kroków NFO") {
    const stdfs::path root = nooked("twa-l9b2-zablokowany");

    put(root, "Breaking.Bad.S01E01.mkv", "e1");
    put(root, "Breaking Bad (2008-2013)", "plik w miejscu katalogu");

    Plan made = planned(shelf_of(root), coded()).await();

    std::size_t at = 0;

    while (made.placements[at].parts.empty()) ++at;

    made.placements[at].candidates = {Ranked{breaking(), 1.0}};

    ought(notes(chosen(std::move(made), at, 0).await().placements[at]).empty());
}

// --- Przygotowanie i wykonanie -------------------------------------------------------------------

// Przygotowanie: szczegóły serialu, potem jedno pytanie na sezon — z kartą serialu, która zna język
// oryginału — i każdy odcinek bierze swoje karty: plik z dwoma odcinkami dwie. Wykonanie pisze
// `tvshow.nfo` z opisem serialu, `season.nfo` z numerem i tytułem sezonu i NFO odcinków z tytułem
// i zarysem ze źródła; plik z dwoma odcinkami ma dwa korzenie `<episodedetails>`, jak u Kodi.
// Cofnięcie zdejmuje wszystkie nowe NFO.
TRIAL("Seriale: przygotowanie daje szczegóły odcinków, wykonanie pisze NFO, cofnięcie je zdejmuje") {
    const stdfs::path root = nooked("twa-l9b2-wykonanie");

    put(root, "Breaking.Bad.S01E01.720p.mkv", "e1");
    put(root, "Breaking.Bad.S01E02E03.mkv", "e2");

    const auto source = std::make_shared<Captioned>();

    const Plan ready = readied(chose(shelf_of(root)), searched(source), images()).await();
    const Placement& one = ready.placements.front();

    same(source->details.load(), 1);
    same(source->seasons, (std::set<int>{1}));
    same(source->languages, (std::vector<std::string>{"en"}));
    ought(one.described.has_value());
    same(one.parts.size(), std::size_t{2});

    for (const Part& part : one.parts) same(part.described.size(), std::size_t{part.identity.through ? 2U : 1U});

    History history = chronicle(root);

    const Entry entry = carried(history, ready, {}, coded()).await().value();

    ought(entry.missed.empty());

    const stdfs::path show = root / "Breaking Bad (2008-2013)";

    Nfo series{coded()};

    series.bytes(talcite::bytes(inside(show / "tvshow.nfo")));

    same(series.kind(), std::optional{Kind::series});
    same(series.title(), std::string{"Breaking Bad"});
    const Description about = series.description();

    same(*about.get<std::string>(Trait::plot), std::string{"Nauczyciel chemii."});

    Nfo season{coded()};

    season.bytes(talcite::bytes(inside(show / "Season 01" / "season.nfo")));

    same(season.kind(), std::optional{Kind::season});
    same(season.title(), std::string{"Season 1"});
    ought(inside(show / "Season 01" / "season.nfo").find("<seasonnumber>1</seasonnumber>") != std::string::npos);

    const Episode first = episode_in(show / "Season 01" / "Breaking Bad S01E01.nfo", 1);

    same(first.title, std::string{"Odcinek 1x1"});
    same(first.plot, std::string{"Zarys 1x1."});

    const stdfs::path double_nfo = show / "Season 01" / "Breaking Bad S01E02-E03.nfo";

    same(roots_in(double_nfo), std::size_t{2});
    same(episode_in(double_nfo, 2).title, std::string{"Odcinek 1x2"});
    same(episode_in(double_nfo, 3).title, std::string{"Odcinek 1x3"});
    same(episode_in(double_nfo, 3).plot, std::string{"Zarys 1x3."});

    const Entry undone = carried(history, reversed(history, entry).await()).await().value();

    ought(undone.missed.empty());
    ought(!there(root, "Breaking Bad (2008-2013)"));
    ought(there(root, "Breaking.Bad.S01E02E03.mkv"));
}

// Sezon, który nie przyszedł, zostawia odcinki bez szczegółów — ich NFO powstaje z samej tożsamości
// (sezon, numer, tytuł z dysku). Wykonanie drugi raz nie ma czego dopisać i niczego nie rusza.
TRIAL("Seriale: odcinki bez szczegółów mają NFO z tożsamości, a drugie wykonanie nie zmienia nic") {
    const stdfs::path root = nooked("twa-l9b2-bez-szczegolow");

    put(root, "Breaking.Bad.S01E01.Pilot.720p.mkv", "e1");

    const auto source = std::make_shared<Captioned>();

    source->failing = true;

    const Plan ready = readied(chose(shelf_of(root)), searched(source), images()).await();

    ought(ready.placements.front().parts.front().described.empty());

    History history = chronicle(root);

    ought(carried(history, ready, {}, coded()).await().value().missed.empty());

    const stdfs::path nfo = root / "Breaking Bad (2008-2013)" / "Season 01" / "Breaking Bad S01E01 - Pilot.nfo";

    same(episode_in(nfo, 1).title, std::string{"Pilot"});
    ought(inside(nfo).find("<season>1</season>") != std::string::npos);
    ought(inside(nfo).find("<episode>1</episode>") != std::string::npos);

    source->failing = false;

    const std::string before = inside(nfo);

    const Plan again = readied(chose(shelf_of(root)), searched(source), images()).await();
    const std::optional<Entry> second = carried(history, again, {}, coded()).await();

    // Szczegóły przyszły tym razem, więc dochodzi zarys — ale tytuł z dysku zostaje, bo NFO tylko się
    // uzupełnia.
    same(episode_in(nfo, 1).title, std::string{"Pilot"});
    same(episode_in(nfo, 1).plot, std::string{"Zarys 1x1."});
    ought(inside(nfo) != before);

    const std::string after = inside(nfo);

    // Trzecie wykonanie nie ma czego dopisać: żadnego zapisu NFO we wpisie i plik co do bajtu ten sam.
    // Samo porównanie bajtów nie wystarcza, bo podpis niesie czas tylko z dokładnością do sekundy.
    const std::optional<Entry> third =
        carried(history, readied(chose(shelf_of(root)), searched(source), images()).await(), {}, coded()).await();

    if (third)
        for (const Step& step : third->steps) ought(!std::holds_alternative<Wrote>(step));

    same(inside(nfo), after);
    ought(second.has_value());
}

// Plik z dwoma odcinkami, którego NFO opisuje tylko pierwszy: drugi dochodzi jako kolejny korzeń,
// a pierwszy tylko się uzupełnia.
TRIAL("Seriale: NFO pliku z dwoma odcinkami dostaje drugi korzeń") {
    const stdfs::path root = nooked("twa-l9b2-drugi-korzen");

    put(root, "Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E02-E03.mkv", "e2");
    put(root, "Breaking Bad (2008-2013)/Season 01/Breaking Bad S01E02-E03.nfo",
        "<episodedetails><title>Własny</title><season>1</season><episode>2</episode></episodedetails>");

    const auto source = std::make_shared<Captioned>();

    const Plan ready = readied(chose(shelf_of(root)), searched(source), images()).await();

    ought(carried(chronicle(root), ready, {}, coded()).await().value().missed.empty());

    const stdfs::path nfo = root / "Breaking Bad (2008-2013)" / "Season 01" / "Breaking Bad S01E02-E03.nfo";

    same(roots_in(nfo), std::size_t{2});
    same(episode_in(nfo, 2).title, std::string{"Własny"});
    same(episode_in(nfo, 2).plot, std::string{"Zarys 1x2."});
    same(episode_in(nfo, 3).title, std::string{"Odcinek 1x3"});
}

// Plakat serialu leży w jego katalogu jako `poster`. Serial, który plakat już ma — choćby pozycja
// zaczynała się paczką sezonu, a plakat leżał w katalogu serialu w bibliotece — nie pobiera drugiego.
TRIAL("Seriale: plakat serialu w jego katalogu, a ten, który jest, wystarcza") {
    const stdfs::path root = nooked("twa-l9b2-plakat");

    put(root, "Breaking.Bad.S01.720p/Breaking.Bad.S01E01.mkv", "e1");

    const auto source = std::make_shared<Captioned>();

    Plan plan = chose(shelf_of(root));

    plan.placements.front().pictured = true;

    const Plan ready = readied(plan, searched(source), images()).await();

    same(source->posters.load(), 1);

    const auto* moved = std::get_if<Moved>(&ready.placements.front().steps.back());

    ought(moved != nullptr);
    same(slashed(moved->to), std::string{"Breaking Bad (2008-2013)/poster.png"});

    ought(carried(chronicle(root), ready, {}, coded()).await().value().missed.empty());
    ought(there(root, "Breaking Bad (2008-2013)/poster.png"));

    put(root, "Breaking.Bad.S02.720p/Breaking.Bad.S02E01.mkv", "e4");

    Plan more = chose(shelf_of(root));

    more.placements.front().pictured = true;

    const Plan second = readied(more, searched(source), images()).await();

    same(source->posters.load(), 1);
    ought(!second.placements.front().pictured);
}

// --- NFO z kilkoma odcinkami ---------------------------------------------------------------------

// `aim` wskazuje korzeń odcinka o tym numerze: tytuł, opis i `drop` mówią o nim. Odcinka, którego
// plik nie opisuje, nie ma — `describe` dopisuje go na końcu, a podpis staje raz, przed pierwszym
// korzeniem. Jedyny korzeń bez numeru jest odcinkiem, o który pytamy. Bez `aim` — pierwszy korzeń.
TRIAL("NFO: aim wskazuje korzeń odcinka, a brakujący dopisuje się na końcu") {
    Nfo one{coded()};

    one.bytes(talcite::bytes("<episodedetails><title>A</title><episode>1</episode><plot>Pierwszy.</plot></episodedetails>"
                             "<episodedetails><title>B</title><episode>2</episode><plot>Drugi.</plot></episodedetails>"));

    same(one.title(), std::string{"A"});

    one.aim(2);

    same(one.title(), std::string{"B"});

    {
        const Description told = one.description();

        same(*told.get<std::string>(Trait::plot), std::string{"Drugi."});
    }

    one.drop(Trait::plot);
    one.aim(1);

    {
        const Description told = one.description();

        same(*told.get<std::string>(Trait::plot), std::string{"Pierwszy."});
    }

    one.aim(3);

    same(one.title(), std::string{});
    ought(one.description().all().empty());

    one.describe(episode_card(1, 3, "C"), Layout::jellyfin);

    same(one.title(), std::string{"C"});

    const std::string text = talcite::text(one.bytes());

    std::size_t roots = 0;

    for (std::size_t at = text.find("<episodedetails>"); at != std::string::npos; at = text.find("<episodedetails>", at + 1)) ++roots;

    same(roots, std::size_t{3});
    ought(text.find("<plot>Drugi.</plot>") == std::string::npos);
    ought(text.find("Twilight Archivist") < text.find("<episodedetails>"));
    same(text.find("Twilight Archivist"), text.rfind("Twilight Archivist"));

    Nfo bare{coded()};

    bare.bytes(talcite::bytes("<episodedetails><title>Bez numeru</title></episodedetails>"));
    bare.aim(5);

    same(bare.title(), std::string{"Bez numeru"});

    // Korzeń innego rodzaju niż odcinek nie przyjmie dopisanego odcinka.
    Nfo show{coded()};

    show.bytes(talcite::bytes("<tvshow><title>Serial</title></tvshow>"));
    show.aim(1);

    threw(show.describe(episode_card(1, 1, "X"), Layout::jellyfin));
}

// Odcinek, którego tytułu źródło nie zna, zostaje przy tytule z dysku — pusty tytuł ze źródła go nie
// zastępuje.
TRIAL("Seriale: pusty tytuł ze źródła zostawia tytuł z dysku") {
    const stdfs::path root = nooked("twa-l9b2-pusty-tytul");

    put(root, "Breaking.Bad.S02E01.Grilled.720p.mkv", "e4");

    const auto source = std::make_shared<Captioned>();

    const Plan ready = readied(chose(shelf_of(root)), searched(source), images()).await();

    ought(carried(chronicle(root), ready, {}, coded()).await().value().missed.empty());

    const Episode one = episode_in(root / "Breaking Bad (2008-2013)" / "Season 02" / "Breaking Bad S02E01 - Grilled.nfo", 1);

    same(one.title, std::string{"Grilled"});
    same(one.plot, std::string{"Zarys 2x1."});
}
