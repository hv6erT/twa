#include "twa/shelf.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "talcite/xml.hpp"

#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"
#include "twa/codecs.hpp"

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

std::string text(const stdfs::path& one) { return talcite::fs::to_string(one); }

stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

Identity built(Kind kind, std::string title, Years years = {}, std::string by = {}) {
    Identity one;

    one.kind = kind;
    one.title = std::move(title);
    one.by = std::move(by);
    one.years = years;

    return one;
}

Identity within(Kind kind, std::string title, int number, Identity above) {
    Identity one = built(kind, std::move(title));

    one.number = number;
    one.parent = std::make_shared<const Identity>(std::move(above));

    return one;
}

Identity movie() { return built(Kind::movie, "Heat", {1995, std::nullopt}); }

Identity series(std::optional<int> to = 2004) { return built(Kind::series, "Show", {2001, to}); }

Identity season(int number = 2) { return within(Kind::season, {}, number, series()); }

Identity episode(std::string title = "Pilot", int number = 5) {
    return within(Kind::episode, std::move(title), number, season());
}

Identity album(std::string by = "Band") { return built(Kind::album, "Album", {1999, std::nullopt}, std::move(by)); }

Identity track() { return within(Kind::track, "Song", 5, album()); }

Identity cycle() { return built(Kind::cycle, "Dune", {1965, 1985}, "Herbert"); }

Identity book() { return built(Kind::book, "Dune", {1965, std::nullopt}, "Herbert"); }

Identity volume() { return within(Kind::book, "Dune Messiah", 2, cycle()); }

// Osobny katalog tymczasowy na próbę; sprząta się sam.
struct Tree {
    stdfs::path root;

    Tree() {
        static std::atomic<int> counted{0};

        root = stdfs::temp_directory_path() / ("twa-polka-" + std::to_string(counted.fetch_add(1)));

        std::error_code why;

        stdfs::remove_all(root, why);
        stdfs::create_directories(root, why);
    }

    ~Tree() {
        std::error_code why;

        stdfs::remove_all(root, why);
    }

    stdfs::path file(const stdfs::path& relative, const std::string& content = "x") const {
        const stdfs::path where = root / relative;

        std::error_code why;

        stdfs::create_directories(where.parent_path(), why);

        std::ofstream{where, std::ios::binary} << content;

        return where;
    }

    stdfs::path folder(const stdfs::path& relative) const {
        const stdfs::path where = root / relative;

        std::error_code why;

        stdfs::create_directories(where, why);

        return where;
    }

    [[nodiscard]] Library shelf(Layout layout = Layout::jellyfin, Realm realm = Realm::film) const {
        return Library{root, layout, realm};
    }
};

// Waga pojemnika przez obietnicę, jak w panelu: pula waży, pętla odbiera. Nieudana waga to zero.
std::uintmax_t weight(const stdfs::path& folder) {
    talcite::Loop loop;

    std::optional<std::uintmax_t> made;
    bool over = false;

    talcite::Promise<void> kept = weighed(folder)
                                      .here()
                                      .then([&made, &over](std::uintmax_t one) {
                                          made = one;
                                          over = true;
                                      })
                                      .fail([&over](const std::exception&) { over = true; });

    kept.start();

    (void)awaited(loop, [&over] { return over; });

    return made.value_or(0);
}

// Plik pozycji tam, gdzie każe pisownia — z rodzicami, których dysk potrzebuje, żeby ją poznać.
stdfs::path planted(const Tree& tree, const Identity& one, const Library& on, std::string_view ending) {
    const stdfs::path folder = placed(one, on);
    const std::string name = named(one, on, ending);

    if (name.empty()) return tree.folder(folder);

    return tree.file(folder / pathed(name));
}

}

// --- Tabele -----------------------------------------------------------------------------------

TRIAL("Półka: tabela konwencji zna pięć układów w całości") {
    const auto row = [](Layout layout, std::string_view name, bool ranged, bool localized,
                        std::string_view poster, std::string_view thumb, Seasoned seasons,
                        std::string_view specials) {
        const Convention& one = convention(layout);

        same(one.layout, layout);
        same(one.name, name);
        same(one.ranged, ranged);
        same(one.localized, localized);
        same(one.poster, poster);
        same(one.thumb, thumb);
        same(one.seasons, seasons);
        same(one.specials, specials);
    };

    same(conventions().size(), std::size_t{5});

    // Sezon zerowy: Plex dopuszcza `Season 00` i `Specials`, Jellyfin dokumentuje tylko `Season 00`,
    // Emby trzy nazwy, Kodi żadnej nie wymaga (odcinki poznaje po `S00Exx`) — piszemy tak, jak każdy
    // system dokumentuje, a bez systemu słowem, nie cyframi.
    row(Layout::plex, "plex", false, false, "", "", Seasoned::stamped, "Season 00");
    row(Layout::jellyfin, "jellyfin", true, true, "-poster", "-thumb", Seasoned::inside, "Season 00");
    row(Layout::emby, "emby", true, true, "-poster", "-thumb", Seasoned::inside, "Season 00");
    row(Layout::kodi, "kodi", false, true, "-poster", "-thumb", Seasoned::above, "Specials");
    row(Layout::neutral, "neutral", false, false, "-poster", "-thumb", Seasoned::inside, "Specials");
}

TRIAL("Półka: dziedzina wyznacza rodzaje") {
    ought(has(kinds(Realm::film), Kind::movie));
    ought(has(kinds(Realm::film), Kind::episode));
    ought(!has(kinds(Realm::film), Kind::album));
    ought(has(kinds(Realm::music), Kind::album));
    ought(has(kinds(Realm::music), Kind::track));
    ought(!has(kinds(Realm::music), Kind::book));
    ought(has(kinds(Realm::book), Kind::book));
    ought(has(kinds(Realm::book), Kind::cycle));
    ought(!has(kinds(Realm::book), Kind::movie));
}

TRIAL("Półka: media po rozszerzeniu, bez względu na wielkość liter") {
    same(media(pathed("a.mkv")), Media::video);
    same(media(pathed("a.MP4")), Media::video);
    same(media(pathed("a.flac")), Media::audio);
    same(media(pathed("a.epub")), Media::book);
    same(media(pathed("a.Jpg")), Media::image);
    same(media(pathed("a.srt")), Media::subtitle);
    same(media(pathed("a.nfo")), Media::nfo);
    same(media(pathed("a.txt")), Media::other);
    same(media(pathed("a")), Media::other);
}

// --- Pisownia ---------------------------------------------------------------------------------

TRIAL("Półka: film i serial według układu") {
    const Tree tree;

    same(text(placed(movie(), tree.shelf())), std::string{"Heat (1995)"});
    same(named(movie(), tree.shelf(), ".mkv"), std::string{"Heat (1995).mkv"});
    same(text(placed(series(), tree.shelf(Layout::jellyfin))), std::string{"Show (2001-2004)"});
    same(text(placed(series(), tree.shelf(Layout::emby))), std::string{"Show (2001-2004)"});
    same(text(placed(series(), tree.shelf(Layout::kodi))), std::string{"Show (2001)"});
    same(text(placed(series(), tree.shelf(Layout::plex))), std::string{"Show (2001)"});
    // Otwartego zakresu nie piszemy (L9b): bez końca serial ma sam rok.
    same(text(placed(series(std::nullopt), tree.shelf(Layout::jellyfin))), std::string{"Show (2001)"});
    same(named(series(), tree.shelf(), ".mkv"), std::string{});

    const Identity dateless = built(Kind::movie, "Heat");

    same(text(placed(dateless, tree.shelf())), std::string{"Heat"});
}

TRIAL("Półka: sezon w serialu, odcinek w sezonie z kodem i tytułem") {
    const Tree tree;

    same(text(placed(season(), tree.shelf())), text(pathed("Show (2001-2004)") / "Season 02"));
    same(text(placed(episode(), tree.shelf())), text(pathed("Show (2001-2004)") / "Season 02"));
    same(named(episode(), tree.shelf(), ".mkv"), std::string{"Show S02E05 - Pilot.mkv"});
    same(named(episode({}), tree.shelf(), ".mkv"), std::string{"Show S02E05.mkv"});
    same(named(season(), tree.shelf(), ".mkv"), std::string{});

    // Sezon zerowy nazywa się tak, jak chce układ; odcinek w nim ma kod `S00Exx`.
    same(text(placed(season(0), tree.shelf(Layout::jellyfin))), text(pathed("Show (2001-2004)") / "Season 00"));
    same(text(placed(season(0), tree.shelf(Layout::plex))), text(pathed("Show (2001)") / "Season 00"));
    same(text(placed(season(0), tree.shelf(Layout::emby))), text(pathed("Show (2001-2004)") / "Season 00"));
    same(text(placed(season(0), tree.shelf(Layout::kodi))), text(pathed("Show (2001)") / "Specials"));
    same(text(placed(season(0), tree.shelf(Layout::neutral))), text(pathed("Show (2001)") / "Specials"));

    const Identity special = within(Kind::episode, "Bloopers", 1, season(0));

    same(named(special, tree.shelf(), ".mkv"), std::string{"Show S00E01 - Bloopers.mkv"});
}

TRIAL("Półka: album pod wykonawcą, utwór z numerem") {
    const Tree tree;

    same(text(placed(album(), tree.shelf())), text(pathed("Band") / "Album (1999)"));
    same(text(placed(album({}), tree.shelf())), std::string{"Album (1999)"});
    same(text(placed(track(), tree.shelf())), text(pathed("Band") / "Album (1999)"));
    same(named(track(), tree.shelf(), ".flac"), std::string{"05 - Song.flac"});
    same(named(album(), tree.shelf(), ".flac"), std::string{});
}

TRIAL("Półka: książka pod autorem, sama albo w cyklu") {
    const Tree tree;

    same(text(placed(book(), tree.shelf())), std::string{"Herbert"});
    same(named(book(), tree.shelf(), ".epub"), std::string{"Dune (1965).epub"});
    same(text(placed(cycle(), tree.shelf())), text(pathed("Herbert") / "Dune (1965-1985)"));
    same(text(placed(volume(), tree.shelf())), text(pathed("Herbert") / "Dune (1965-1985)"));
    same(named(volume(), tree.shelf(), ".epub"), std::string{"02 - Dune Messiah.epub"});

    const Identity nameless = built(Kind::book, "Dune", {1965, std::nullopt});

    same(text(placed(nameless, tree.shelf())), std::string{});
}

// Nazwa ma przejść przez trzy systemy plików: znaki zabronione na Windows, nazwy urządzeń DOS,
// kropka na końcu, 250 bajtów — cięte na granicy znaku, nie bajtu.
TRIAL("Półka: pisownia obchodzi zakazy Windows i nie tnie znaku w pół") {
    const Tree tree;

    same(named(built(Kind::movie, "A: B/C?", {2000, std::nullopt}), tree.shelf(), ".mkv"),
         std::string{"A - B_C_ (2000).mkv"});
    same(named(built(Kind::movie, "con", {2000, std::nullopt}), tree.shelf(), ".mkv"),
         std::string{"con_ (2000).mkv"});
    same(text(placed(built(Kind::movie, "Ends..."), tree.shelf())), std::string{"Ends"});
    same(text(placed(built(Kind::movie, "   "), tree.shelf())), std::string{"_"});

    std::string wide;

    for (int at = 0; at < 200; ++at) wide += "ą";

    const std::string made = named(built(Kind::movie, wide, {2000, std::nullopt}), tree.shelf(), ".mkv");

    ought(made.size() <= 250);
    ought(made.ends_with(" (2000).mkv"));
    same(made.size() % 2, std::size_t{1});
}

// Dwukropek z odstępem po nim to podtytuł i staje się myślnikiem z odstępami, jak u Plexa
// i Jellyfina — także z odstępem przed nim, po francusku; dwukropek bez odstępu po nim (godzina)
// to zwykły znak zabroniony.
TRIAL("Półka: podtytuł po dwukropku dostaje myślnik") {
    const Tree tree;

    same(named(built(Kind::movie, "Star Wars: A New Hope", {1977, std::nullopt}), tree.shelf(), ".mkv"),
         std::string{"Star Wars - A New Hope (1977).mkv"});
    same(text(placed(built(Kind::movie, "Mission : Impossible"), tree.shelf())), std::string{"Mission - Impossible"});
    same(text(placed(built(Kind::movie, "10:30 Express"), tree.shelf())), std::string{"10_30 Express"});
    same(text(placed(built(Kind::movie, "Koniec:"), tree.shelf())), std::string{"Koniec_"});
    same(named(within(Kind::episode, "Część: druga", 5, season()), tree.shelf(), ".mkv"),
         std::string{"Show S02E05 - Część - druga.mkv"});
}

// Nazwy urządzeń, których Windows nie da plikowi — `COM0`, `LPT0`, porty z indeksem górnym,
// `CONIN$` i `CONOUT$` obok klasycznych — także przed kropką i przed spacją; podkreślenie staje
// zaraz za nazwą urządzenia, bo dopisane na końcu zostawiało `con.txt_`, czyli dalej urządzenie.
TRIAL("Półka: nazwy urządzeń Windows dostają podkreślenie zaraz za sobą") {
    const Tree tree;

    const auto spelt = [&tree](const std::string& title) { return text(placed(built(Kind::movie, title), tree.shelf())); };

    for (const std::string device : {"COM0", "lpt0", "com\xC2\xB9", "LPT\xC2\xB3", "CONIN$", "conout$", "Nul", "aux"})
        same(spelt(device), device + "_");

    same(spelt("con.txt"), std::string{"con_.txt"});
    same(spelt("nul .x"), std::string{"nul_ .x"});
    same(spelt("COM10"), std::string{"COM10"});
    same(spelt("console"), std::string{"console"});
    same(spelt("conin"), std::string{"conin"});
}

// --- Rozpoznawanie ----------------------------------------------------------------------------

// Pisownia i rozpoznawanie są do siebie odwrotne — dla każdego rodzaju w każdym układzie.
TRIAL("Półka: to, co zapisane, daje się odczytać — film i serial w każdym układzie") {
    for (const Layout layout : {Layout::plex, Layout::jellyfin, Layout::emby, Layout::kodi,
                                Layout::neutral}) {
        const Tree tree;
        const Library on = tree.shelf(layout);

        const stdfs::path film = planted(tree, movie(), on, ".mkv");
        const stdfs::path show = planted(tree, series(), on, "");
        const stdfs::path part = planted(tree, season(), on, "");
        const stdfs::path one = planted(tree, episode(), on, ".mkv");

        ought(guessed(film, on) == movie());
        ought(guessed(film.parent_path(), on) == movie());

        const std::optional<Identity> told = guessed(show, on);

        ought(told.has_value());
        same(told->kind, Kind::series);
        same(told->title, std::string{"Show"});
        same(told->years.from, 2001);
        same(told->years.to, convention(layout).ranged ? std::optional{2004} : std::nullopt);

        const std::optional<Identity> counted = guessed(part, on);

        ought(counted.has_value());
        same(counted->kind, Kind::season);
        same(counted->number, 2);
        ought(*counted->parent == *told);

        const std::optional<Identity> found = guessed(one, on);

        ought(found.has_value());
        same(found->kind, Kind::episode);
        same(found->number, 5);
        same(found->title, std::string{"Pilot"});
        ought(*found->parent == *counted);

        // Sezon zerowy w każdym układzie: tak, jak go zapisaliśmy, i pod każdą z cudzych nazw.
        const stdfs::path zero = planted(tree, season(0), on, "");
        const stdfs::path bonus = planted(tree, within(Kind::episode, "Bloopers", 1, season(0)), on, ".mkv");

        const std::optional<Identity> specials = guessed(zero, on);

        ought(specials.has_value());
        same(specials->kind, Kind::season);
        same(specials->number, 0);
        ought(*specials->parent == *told);
        ought(guessed(bonus, on) == within(Kind::episode, "Bloopers", 1, *specials));

        for (const char* other : {"Specials", "Season 00", "Season 0"}) {
            const stdfs::path alias = tree.folder(show.lexically_relative(tree.root) / other);
            const std::optional<Identity> seen = guessed(alias, on);

            ought(seen.has_value());
            same(seen->number, 0);
        }
    }
}

TRIAL("Półka: to, co zapisane, daje się odczytać — muzyka i książki") {
    const Tree tree;
    const Library music = tree.shelf(Layout::jellyfin, Realm::music);

    const stdfs::path song = planted(tree, track(), music, ".flac");

    ought(guessed(song, music) == track());
    ought(guessed(song.parent_path(), music) == album());
    ought(!guessed(song.parent_path().parent_path(), music));

    const Tree other;
    const Library books = other.shelf(Layout::jellyfin, Realm::book);

    const stdfs::path lone = planted(other, book(), books, ".epub");
    const stdfs::path tome = planted(other, volume(), books, ".epub");

    ought(guessed(lone, books) == book());
    ought(guessed(tome, books) == volume());
    ought(guessed(tome.parent_path(), books) == cycle());
    ought(!guessed(lone.parent_path(), books));
}

TRIAL("Półka: album bez wykonawcy leży w korzeniu i poznaje się po plikach audio") {
    const Tree tree;
    const Library music = tree.shelf(Layout::jellyfin, Realm::music);

    const stdfs::path folder = tree.folder(pathed("Album (1999)"));

    ought(!guessed(folder, music));

    tree.file(pathed("Album (1999)") / "01 - Song.flac");

    ought(guessed(folder, music) == album({}));
}

TRIAL("Półka: film w katalogu musi mieć wideo albo NFO, serial sezon, NFO albo kod odcinka") {
    const Tree tree;
    const Library on = tree.shelf();

    const stdfs::path empty = tree.folder(pathed("Heat (1995)"));

    ought(!guessed(empty, on));

    tree.file(pathed("Heat (1995)") / "Heat (1995).nfo");

    ought(guessed(empty, on) == movie());

    const stdfs::path show = tree.folder(pathed("Show (2001)"));

    ought(!guessed(show, on));

    tree.file(pathed("Show (2001)") / "tvshow.nfo");

    ought(guessed(show, on).has_value());
    same(guessed(show, on)->kind, Kind::series);

    const stdfs::path other = tree.folder(pathed("Other (2001)"));

    tree.file(pathed("Other (2001)") / "Other S01E01.mkv");

    same(guessed(other, on)->kind, Kind::series);
}

TRIAL("Półka: odcinek bez katalogu sezonu bierze sezon z kodu, a w katalogu z katalogu") {
    const Tree tree;
    const Library on = tree.shelf();

    const stdfs::path flat = tree.file(pathed("Show (2001-2004)") / "Show S02E05 - Pilot.mkv");

    ought(guessed(flat, on) == episode());

    const stdfs::path odd = tree.file(pathed("Show (2001-2004)") / "Season 03" / "Show S02E05 - Pilot.mkv");
    const std::optional<Identity> found = guessed(odd, on);

    ought(found.has_value());
    same(found->parent->number, 3);

    const stdfs::path alternate = tree.file(pathed("Show (2001-2004)") / "Season 02" / "Show 2x05 Pilot.mkv");

    ought(guessed(alternate, on) == episode());
}

TRIAL("Półka: nawiasy z obcymi identyfikatorami schodzą z nazwy") {
    const Tree tree;

    tree.file(pathed("Heat (1995) {tmdb-949}") / "Heat (1995) {tmdb-949}.mkv");
    tree.file(pathed("Show (2001-2004) [tmdbid=1396]") / "tvshow.nfo");

    ought(guessed(tree.root / pathed("Heat (1995) {tmdb-949}"), tree.shelf(Layout::plex)) == movie());
    ought(guessed(tree.root / pathed("Show (2001-2004) [tmdbid=1396]"), tree.shelf()) == series());

    tree.file(pathed("Show [tmdbid=1396] Extra (2001-2004)") / "tvshow.nfo");

    same(guessed(tree.root / pathed("Show [tmdbid=1396] Extra (2001-2004)"), tree.shelf())->title,
         std::string{"Show Extra"});
}

// Rok to cztery cyfry; nawias z czymkolwiek innym zostaje w tytule. Numer utworu to najwyżej
// trzy cyfry, żeby rok z przodu nie udawał numeru. Rozdzielczość w nazwie nie jest kodem
// odcinka, choć wygląda jak `2x05`.
TRIAL("Półka: nawias bez roku, rok zamiast numeru i rozdzielczość nie mylą rozpoznawania") {
    const Tree tree;

    tree.file(pathed("Heat (99)") / "Heat (99).mkv");

    const std::optional<Identity> odd = guessed(tree.root / pathed("Heat (99)"), tree.shelf());

    ought(odd.has_value());
    same(odd->title, std::string{"Heat (99)"});
    ought(!odd->years.from.has_value());

    tree.file(pathed("Show (2001)") / "Season 02" / "Show S02E01.mkv");

    const stdfs::path sized = tree.file(pathed("Show (2001)") / "Season 02" / "Show 720x480.mkv");

    ought(!guessed(sized, tree.shelf()));

    const Library music = tree.shelf(Layout::jellyfin, Realm::music);
    const stdfs::path dated = tree.file(pathed("Band") / "Album (1999)" / "1999 - Song.flac");
    const stdfs::path counted = tree.file(pathed("Band") / "Album (1999)" / "05 - Song.flac");

    ought(!guessed(dated, music));
    ought(guessed(counted, music) == track());
}

TRIAL("Półka: Sezon po polsku tylko tam, gdzie układ na to pozwala") {
    const Tree tree;

    tree.file(pathed("Show (2001)") / "Sezon 02" / "Show S02E01.mkv");

    const stdfs::path part = tree.root / pathed("Show (2001)") / "Sezon 02";

    ought(guessed(part, tree.shelf(Layout::kodi)).has_value());
    ought(!guessed(part, tree.shelf(Layout::plex)));
    ought(!guessed(part, tree.shelf(Layout::neutral)));
}

// Sezon zerowy (`Specials`) był tu, dopóki zero było wartownikiem braku numeru; dziś ma
// tożsamość (próba odwrotności pisowni wyżej), a tu zostaje `Extras` w sezonie — za głęboko.
TRIAL("Półka: poza półką, w korzeniu, za głęboko, w ukryciu i bez rozszerzenia — nic") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Show (2001-2004)") / "Season 02" / "Extras" / "Show S02E05.mkv");
    tree.file(pathed(".hidden (1995)") / "x.mkv");
    tree.file(pathed("Notes (1995)") / "notes.txt");
    tree.file(pathed("Show (2001-2004)") / "Season 02" / "Show S02E05.srt");

    ought(!guessed(tree.root, on));
    ought(!guessed(tree.root.parent_path(), on));
    ought(!guessed(tree.root / pathed("Show (2001-2004)") / "Season 02" / "Extras" / "Show S02E05.mkv", on));
    ought(!guessed(tree.root / pathed(".hidden (1995)"), on));
    ought(!guessed(tree.root / pathed("Notes (1995)"), on));
    ought(!guessed(tree.root / pathed("Show (2001-2004)") / "Season 02" / "Show S02E05.srt", on));
    ought(!guessed(tree.root / pathed("Missing (1995)"), on));
}

TRIAL("Półka: dziedzina półki odrzuca cudze rodzaje") {
    const Tree tree;

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv");

    ought(guessed(tree.root / pathed("Heat (1995)"), tree.shelf()).has_value());
    ought(!guessed(tree.root / pathed("Heat (1995)"), tree.shelf(Layout::jellyfin, Realm::music)));
    ought(!guessed(tree.root / pathed("Heat (1995)"), tree.shelf(Layout::jellyfin, Realm::book)));
}

// --- Skan -------------------------------------------------------------------------------------

TRIAL("Półka: skan korzenia daje filmy i seriale w porządku nazw, z plikiem, rozmiarem i grafiką") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv", "12345");
    tree.file(pathed("Heat (1995)") / "poster.jpg");
    tree.file(pathed("Heat (1995)") / "fanart.png");
    tree.file(pathed("Alien (1979).mkv"), "123");
    tree.file(pathed("Alien (1979)-poster.jpg"));
    tree.file(pathed("Show (2001-2004)") / "Season 01" / "Show S01E01.mkv", "1234");
    tree.file(pathed("Show (2001-2004)") / "Season 02" / "Show S02E05.mkv", "12");
    tree.file(pathed("Show (2001-2004)") / "poster.jpg");
    tree.file(pathed("readme.txt"));
    tree.file(pathed(".git") / "config");

    // Data pozycji idzie z treści, nie z katalogu: wideo sprzed miesiąca w świeżym katalogu.
    std::error_code why;

    const stdfs::path video = tree.root / pathed("Heat (1995)") / "Heat (1995).mkv";

    stdfs::last_write_time(video, stdfs::last_write_time(video, why) - std::chrono::hours{24 * 30}, why);

    const std::vector<Item> found = scanned(tree.root, on, {});

    same(found.size(), std::size_t{3});

    same(found[0].card.identity.title, std::string{"Alien"});
    same(found[0].path, tree.root / pathed("Alien (1979).mkv"));
    same(found[0].content, tree.root / pathed("Alien (1979).mkv"));
    same(found[0].size.value_or(0), std::uintmax_t{3});
    same(found[0].poster, tree.root / pathed("Alien (1979)-poster.jpg"));
    ought(found[0].fanart.empty());

    same(found[1].card.identity.title, std::string{"Heat"});
    same(found[1].path, tree.root / pathed("Heat (1995)"));
    same(found[1].content, tree.root / pathed("Heat (1995)") / "Heat (1995).mkv");
    ought(!found[1].size);
    same(weight(found[1].path), std::uintmax_t{7});
    same(found[1].poster, tree.root / pathed("Heat (1995)") / "poster.jpg");
    same(found[1].fanart, tree.root / pathed("Heat (1995)") / "fanart.png");
    ought(found[1].added.time_since_epoch().count() > 0);
    ought(found[1].added < std::chrono::system_clock::now() - std::chrono::hours{24 * 20});

    same(found[2].card.identity.kind, Kind::series);
    same(found[2].path, tree.root / pathed("Show (2001-2004)"));
    ought(found[2].content.empty());
    ought(!found[2].size);
    same(weight(found[2].path), std::uintmax_t{7});
    same(found[2].poster, tree.root / pathed("Show (2001-2004)") / "poster.jpg");
    ought(found[2].card.description.empty());
}

// Treść filmu w katalogu: najpierw plik o nazwie katalogu, potem pierwszy, który nie jest dodatkiem
// (`-trailer`, `-sample`, `trailer`, `sample`), w porządku bajtów UTF-8. Dawniej wygrywała najmniejsza
// ścieżka, a `Heat (1995)-trailer.mkv` jest mniejsza od `Heat (1995).mkv` — `-` stoi przed `.`.
TRIAL("Półka: film w katalogu bierze za treść plik o nazwie katalogu, nie zwiastun ani próbkę") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Heat (1995)") / "Heat (1995)-trailer.mkv", "1");
    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv", "12345");
    tree.file(pathed("Heat (1995)") / "Heat (1995)-sample.mkv", "12");
    tree.file(pathed("Heat (1995)") / "Heat (1995) - featurette.mkv", "123");

    // Bez pliku o nazwie katalogu: pierwszy niedodatek, choć dodatki stoją wcześniej.
    tree.file(pathed("Alien (1979)") / "Alien (1979)-sample.mkv", "1");
    tree.file(pathed("Alien (1979)") / "trailer.mkv", "12");
    tree.file(pathed("Alien (1979)") / "Alien.1979.1080p.mkv", "123");
    tree.file(pathed("Alien (1979)") / "Alien.1979.extra.mkv", "1234");

    // Dodatek pod gołą nazwą, bez względu na wielkość liter, też nie jest filmem.
    tree.file(pathed("Zodiac (2007)") / "Sample.mkv", "1");
    tree.file(pathed("Zodiac (2007)") / "trailer.mkv", "12");
    tree.file(pathed("Zodiac (2007)") / "zodiac.2007.mkv", "123");

    // Same dodatki: filmu tu nie ma, treść zostaje pusta.
    tree.file(pathed("Brazil (1985)") / "Brazil (1985)-trailer.mkv", "1");
    tree.file(pathed("Brazil (1985)") / "movie.nfo", "<movie><title>Brazil</title></movie>");

    const std::vector<Item> found = scanned(tree.root, on, {});

    same(found.size(), std::size_t{4});

    same(found[0].content, tree.root / pathed("Alien (1979)") / "Alien.1979.1080p.mkv");
    ought(found[1].content.empty());
    same(found[2].content, tree.root / pathed("Heat (1995)") / "Heat (1995).mkv");
    same(weight(found[2].path), std::uintmax_t{11});
    same(found[3].content, tree.root / pathed("Zodiac (2007)") / "zodiac.2007.mkv");
}

// Film z samym NFO, bez wideo, szuka grafik we własnym katalogu. Dawniej brał katalog pliku treści,
// a bez treści „plikiem" był sam katalog — i grafiki szły z katalogu wyżej, zwykle z korzenia półki.
TRIAL("Półka: film bez wideo bierze plakat i tło z własnego katalogu") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Brazil (1985)") / "movie.nfo", "<movie><title>Brazil</title></movie>");
    tree.file(pathed("Brazil (1985)") / "poster.jpg");
    tree.file(pathed("Brazil (1985)") / "fanart.jpg");
    tree.file(pathed("poster.jpg"));
    tree.file(pathed("fanart.jpg"));

    const std::vector<Item> found = scanned(tree.root, on, {});

    same(found.size(), std::size_t{1});
    ought(found[0].content.empty());
    same(found[0].poster, tree.root / pathed("Brazil (1985)") / "poster.jpg");
    same(found[0].fanart, tree.root / pathed("Brazil (1985)") / "fanart.jpg");
}

TRIAL("Półka: plakat sezonu leży tam, gdzie każe układ") {
    const Tree tree;

    tree.file(pathed("Show (2001)") / "Season 02" / "Show S02E01.mkv");
    tree.file(pathed("Show (2001)") / "Season 02" / "poster.jpg");
    tree.file(pathed("Show (2001)") / "Season02.jpg");
    tree.file(pathed("Show (2001)") / "season02-poster.jpg");

    const stdfs::path show = tree.root / pathed("Show (2001)");

    const auto poster = [&](Layout layout) {
        const std::vector<Item> found = scanned(show, tree.shelf(layout), {});

        same(found.size(), std::size_t{1});
        same(found.front().card.identity.kind, Kind::season);

        return found.front().poster;
    };

    same(poster(Layout::jellyfin), show / "Season 02" / "poster.jpg");
    same(poster(Layout::plex), show / "Season02.jpg");
    same(poster(Layout::kodi), show / "season02-poster.jpg");

    // Sezon zerowy: w Plex i Kodi plakat pod jednym imieniem, `season-specials-poster`, nie pod numerem.
    const Tree other;

    other.file(pathed("Show (2001)") / "Specials" / "Show S00E01.mkv");
    other.file(pathed("Show (2001)") / "Specials" / "poster.jpg");
    other.file(pathed("Show (2001)") / "season-specials-poster.jpg");

    const stdfs::path zero = other.root / pathed("Show (2001)");

    const auto special = [&](Layout layout) {
        const std::vector<Item> found = scanned(zero, other.shelf(layout), {});

        same(found.size(), std::size_t{1});
        same(found.front().card.identity.number, 0);

        return found.front().poster;
    };

    same(special(Layout::jellyfin), zero / "Specials" / "poster.jpg");
    same(special(Layout::plex), zero / "season-specials-poster.jpg");
    same(special(Layout::kodi), zero / "season-specials-poster.jpg");
}

TRIAL("Półka: skan sezonu daje odcinki z miniaturą przy pliku") {
    const Tree tree;

    tree.file(pathed("Show (2001)") / "Season 02" / "Show S02E05 - Pilot.mkv");
    tree.file(pathed("Show (2001)") / "Season 02" / "Show S02E05 - Pilot-thumb.jpg");
    tree.file(pathed("Show (2001)") / "Season 02" / "Show S02E06.mkv");
    tree.file(pathed("Show (2001)") / "Season 02" / "Show S02E06.srt");

    const stdfs::path part = tree.root / pathed("Show (2001)") / "Season 02";
    const std::vector<Item> found = scanned(part, tree.shelf(), {});

    same(found.size(), std::size_t{2});
    same(found[0].card.identity.number, 5);
    same(found[0].thumb, part / "Show S02E05 - Pilot-thumb.jpg");
    same(found[1].card.identity.number, 6);
    ought(found[1].thumb.empty());
    ought(found[1].card.identity.title.empty());
}

// Waga pojemnika to wszystkie zwykłe pliki jego katalogu, w głąb — treść, grafiki, NFO, dodatki,
// także ukryte. Dowiązań nie liczymy i za nimi nie idziemy: dowiązanie do biblioteki obok liczyłoby
// cudzą treść. Skan wagi pojemnika nie liczy — zostawia ją pustą, a plikowi daje jego rozmiar.
TRIAL("Półka: waga pojemnika to wszystkie jego pliki w głąb, bez dowiązań") {
    const Tree tree;

    tree.file(pathed("Show (2001-2004)") / "Season 01" / "Show S01E01.mkv", "1234");
    tree.file(pathed("Show (2001-2004)") / "Season 01" / "Show S01E01-thumb.jpg", "12");
    tree.file(pathed("Show (2001-2004)") / "Season 01" / "Extras" / "making.mkv", "123");
    tree.file(pathed("Show (2001-2004)") / ".hidden", "1");
    tree.file(pathed("Show (2001-2004)") / "tvshow.nfo", "12345");
    tree.file(pathed("Other") / "big.mkv", "1234567890");

    std::error_code why;

    stdfs::create_symlink(tree.root / "Other" / "big.mkv", tree.root / pathed("Show (2001-2004)") / "link.mkv", why);
    stdfs::create_directory_symlink(tree.root / "Other", tree.root / pathed("Show (2001-2004)") / "Other", why);

    same(weight(tree.root / pathed("Show (2001-2004)")), std::uintmax_t{15});
    same(weight(tree.root / pathed("Show (2001-2004)") / "Season 01"), std::uintmax_t{9});
    same(weight(tree.root / "missing"), std::uintmax_t{0});

    const std::vector<Item> found = scanned(tree.root / pathed("Show (2001-2004)") / "Season 01", tree.shelf(), {});

    same(found.size(), std::size_t{1});
    same(found[0].size.value_or(0), std::uintmax_t{4});
}

TRIAL("Półka: skan muzyki idzie wykonawca, album, utwory") {
    const Tree tree;
    const Library music = tree.shelf(Layout::jellyfin, Realm::music);

    tree.file(pathed("Band") / "Album (1999)" / "01 - One.flac", "1");
    tree.file(pathed("Band") / "Album (1999)" / "02 - Two.flac", "22");
    tree.file(pathed("Band") / "Album (1999)" / "folder.jpg");
    tree.file(pathed("Band") / "Album (1999)" / "notes.txt");

    ought(scanned(tree.root, music, {}).empty());

    const std::vector<Item> albums = scanned(tree.root / "Band", music, {});

    same(albums.size(), std::size_t{1});
    ought(albums.front().card.identity == album());
    ought(!albums.front().size);
    same(weight(albums.front().path), std::uintmax_t{5});
    same(albums.front().poster, tree.root / "Band" / pathed("Album (1999)") / "folder.jpg");

    tree.file(pathed("Band") / "Album (1999)" / "cover.jpg");

    same(scanned(tree.root / "Band", music, {}).front().poster,
         tree.root / "Band" / pathed("Album (1999)") / "cover.jpg");

    const std::vector<Item> tracks = scanned(albums.front().path, music, {});

    same(tracks.size(), std::size_t{2});
    same(tracks[0].card.identity.title, std::string{"One"});
    same(tracks[0].content, tracks[0].path);
    ought(albums.front().content.empty());
    same(tracks[1].card.identity.number, 2);
    ought(*tracks[1].card.identity.parent == album());
}

TRIAL("Półka: skan książek idzie autor, cykl, tomy") {
    const Tree tree;
    const Library books = tree.shelf(Layout::jellyfin, Realm::book);

    tree.file(pathed("Herbert") / "Dune (1965).epub");
    tree.file(pathed("Herbert") / "Dune (1965-1985)" / "02 - Dune Messiah.epub");
    tree.file(pathed("Herbert") / "Dune (1965-1985)" / "03 - Children of Dune.epub");

    ought(scanned(tree.root, books, {}).empty());

    const std::vector<Item> shelved = scanned(tree.root / "Herbert", books, {});

    same(shelved.size(), std::size_t{2});
    ought(shelved[0].card.identity == book());
    ought(shelved[1].card.identity == cycle());

    const std::vector<Item> tomes = scanned(shelved[1].path, books, {});

    same(tomes.size(), std::size_t{2});
    ought(tomes[0].card.identity == volume());
    same(tomes[1].card.identity.number, 3);
}

// --- Lista półek ------------------------------------------------------------------------------

TRIAL("Półka: nazwy dziedzin i układów idą w obie strony") {
    same(name_of(Realm::film), std::string_view{"film"});
    same(name_of(Realm::music), std::string_view{"music"});
    same(name_of(Realm::book), std::string_view{"book"});
    same(realm("music"), std::optional{Realm::music});
    same(realm("book"), std::optional{Realm::book});
    ought(!realm("Music").has_value());
    ought(!realm("").has_value());
    same(layout("kodi"), std::optional{Layout::kodi});
    same(layout("neutral"), std::optional{Layout::neutral});
    ought(!layout("xbmc").has_value());

    // Dziedziny w porządku okna biblioteki: wszystkie trzy, każda wraca ze swojej nazwy.
    const std::span<const Realm> all = realms();

    same(all.size(), std::size_t{3});
    same(all[0], Realm::film);
    same(all[1], Realm::music);
    same(all[2], Realm::book);
}

// Lista z ustawień: wpis zepsuty jest pomijany, nie zabiera reszty; wpis dobry wraca w całości.
TRIAL("Półka: lista z ustawień pomija zepsute wpisy i wraca w obie strony") {
    const std::vector<std::map<std::string, std::string>> given{
        {{"root", "/media/films"}, {"layout", "jellyfin"}, {"realm", "film"}},
        {{"root", ""}, {"layout", "jellyfin"}, {"realm", "film"}},
        {{"root", "/media/x"}, {"layout", "xbmc"}, {"realm", "film"}},
        {{"root", "/media/x"}, {"layout", "kodi"}, {"realm", "games"}},
        {{"root", "/media/x"}, {"layout", "kodi"}},
        {{"root", "/media/music"}, {"layout", "neutral"}, {"realm", "music"}},
    };

    const std::vector<Library> made = libraries(given);

    same(made.size(), std::size_t{2});
    same(text(made[0].root), std::string{"/media/films"});
    same(made[0].layout, Layout::jellyfin);
    same(made[0].realm, Realm::film);
    same(text(made[1].root), std::string{"/media/music"});
    same(made[1].layout, Layout::neutral);
    same(made[1].realm, Realm::music);

    const std::vector<std::map<std::string, std::string>> back = listed(made);

    same(back.size(), std::size_t{2});
    same(back[0].at("root"), std::string{"/media/films"});
    same(back[0].at("layout"), std::string{"jellyfin"});
    same(back[0].at("realm"), std::string{"film"});
    same(back[1].at("layout"), std::string{"neutral"});
    same(back[1].at("realm"), std::string{"music"});
    ought(libraries(back).size() == 2);
    ought(libraries({}).empty());

    // Korzeń o nazwie spoza UTF-8 idzie do ustawień postacią przechowaną i wraca tą samą ścieżką.
#ifndef _WIN32
    const Library odd{stdfs::path{std::string{"/media/Am\xE9lie"}}, Layout::jellyfin, Realm::film};
    const std::vector<std::map<std::string, std::string>> kept = listed(std::vector<Library>{odd});

    same(kept[0].at("root"), std::string{"\xEF\xBF\xBF/media/Am%E9lie"});
    ought(libraries(kept).front().root == odd.root);
#endif
}

// Półka, na której leży ścieżka: korzeń sam też leży na swojej półce; przy zagnieżdżonych
// korzeniach wygrywa głębszy; poza wszystkimi — nic.
TRIAL("Półka: around znajduje półkę ścieżki, głębszą przed płytszą") {
    const std::vector<Library> shelves{
        {pathed("/media"), Layout::kodi, Realm::film},
        {pathed("/media/music"), Layout::neutral, Realm::music},
        {pathed("/books/"), Layout::jellyfin, Realm::book},
    };

    same(library(pathed("/media/films/Heat (1995)"), shelves)->realm, Realm::film);
    same(library(pathed("/media/music/Band/Album (1999)"), shelves)->realm, Realm::music);
    same(library(pathed("/media/music"), shelves)->realm, Realm::music);
    same(library(pathed("/media"), shelves)->realm, Realm::film);
    same(library(pathed("/media/./films/../music/x"), shelves)->realm, Realm::music);
    same(library(pathed("/books/Herbert"), shelves)->realm, Realm::book);
    ought(!library(pathed("/mediafilms"), shelves).has_value());
    ought(!library(pathed("/home/x"), shelves).has_value());
    ought(!library(pathed("/"), shelves).has_value());
    ought(!library(pathed("/media"), {}).has_value());
}

// --- Skan z NFO i rozpoznanie ------------------------------------------------------------------

namespace {

twa::codecs::Xml coded() {
    return twa::codecs::Xml{talcite::adapters::pugixml::codec()};
}

constexpr const char* heated =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<!--created on 2026-01-01 - Twilight Archivist for jellyfin-->\n"
    "<movie><title>Gorączka</title><year>1995</year><plot>Miasto.</plot></movie>\n";

}

// Opis z NFO nakłada się na to, co wyszło z nazwy: tytuł i cały opis; rodzaj zostaje z nazwy.
// Zepsute NFO nie liczy się i nie wywraca skanu; bez dostawcy skan jest taki, jak dotąd.
TRIAL("Półka: skan czyta NFO obok pozycji, a zepsute pomija") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv", "12345");
    tree.file(pathed("Heat (1995)") / "Heat (1995).nfo", heated);
    tree.file(pathed("Alien (1979).mkv"), "123");
    tree.file(pathed("Alien (1979).nfo"), "<movie><title>Obcy</title></movie>");
    tree.file(pathed("Rocky (1976).mkv"), "1");
    tree.file(pathed("Rocky (1976).nfo"), "this is not xml <");

    const std::vector<Item> found = scanned(tree.root, on, coded());

    same(found.size(), std::size_t{3});
    same(found[0].card.identity.title, std::string{"Obcy"});
    same(found[1].card.identity.title, std::string{"Gorączka"});
    same(found[1].card.identity.kind, Kind::movie);
    ought(found[1].card.description.has(Trait::plot));
    same(found[2].card.identity.title, std::string{"Rocky"});

    const std::vector<Item> plain = scanned(tree.root, on, {});

    same(plain[1].card.identity.title, std::string{"Heat"});
    ought(!plain[1].card.description.has(Trait::plot));
}

// Każda pozycja zna miejsce swojego NFO: istniejące, gdy jest, a bez niego pierwszego kandydata —
// tam okno karty je założy. Rodzaj bez NFO (utwór) nie ma miejsca wcale.
TRIAL("Półka: skan podaje miejsce NFO — istniejące albo pierwszego kandydata") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv", "12345");
    tree.file(pathed("Heat (1995)") / "movie.nfo", heated);
    tree.file(pathed("Alien (1979)") / "Alien (1979).mkv", "123");
    tree.file(pathed("Rocky (1976).mkv"), "1");
    tree.file(pathed("Show (2001)") / "Season 01" / "Show S01E01.mkv", "1");

    const std::vector<Item> found = scanned(tree.root, on, coded());

    same(found.size(), std::size_t{4});
    same(found[0].nfo, tree.root / pathed("Alien (1979)") / "Alien (1979).nfo");
    same(found[1].nfo, tree.root / pathed("Heat (1995)") / "movie.nfo");
    same(found[2].nfo, tree.root / pathed("Rocky (1976).nfo"));
    same(found[3].nfo, tree.root / pathed("Show (2001)") / "tvshow.nfo");

    const std::vector<Item> plain = scanned(tree.root, on, {});

    same(plain[1].nfo, tree.root / pathed("Heat (1995)") / "movie.nfo");

    const Tree music;
    Library tuned = music.shelf();

    tuned.realm = Realm::music;

    music.file(pathed("Band") / "Album (1999)" / "01 - Song.mp3", "1");

    const std::vector<Item> albums = scanned(music.root / "Band", tuned, coded());
    const std::vector<Item> tracks = scanned(music.root / "Band" / "Album (1999)", tuned, coded());

    same(albums.size(), std::size_t{1});
    same(albums[0].nfo, music.root / "Band" / "Album (1999)" / "album.nfo");
    same(tracks.size(), std::size_t{1});
    ought(tracks[0].nfo.empty());
}

// NFO sezonu mają tylko układy, które trzymają rzeczy sezonu w jego katalogu (Jellyfin, Emby,
// neutralny). Kodi i Plex go nie mają — skan nie podaje wtedy miejsca, a karta ma zapis wyłączony.
// Dawniej podawał `season.nfo` i zapis rzucał wewnętrznym wyjątkiem prosto do wiersza stanu.
TRIAL("Półka: sezon ma miejsce na NFO tylko w układach z NFO sezonu") {
    for (const Layout layout : {Layout::jellyfin, Layout::emby, Layout::neutral, Layout::kodi, Layout::plex}) {
        const Tree tree;
        const Library on = tree.shelf(layout);

        tree.file(pathed("Show (2001)") / "Season 01" / "Show S01E01.mkv", "1");

        const std::vector<Item> seasons = scanned(tree.root / pathed("Show (2001)"), on, coded());

        same(seasons.size(), std::size_t{1});
        same(seasons[0].card.identity.kind, Kind::season);

        const bool own = layout == Layout::jellyfin || layout == Layout::emby || layout == Layout::neutral;

        if (own) same(seasons[0].nfo, tree.root / pathed("Show (2001)") / "Season 01" / "season.nfo");
        else ought(seasons[0].nfo.empty());
    }
}

// Rozpoznanie: dziedzina z mediów, układ z podpisów w NFO, statystyka z katalogów. Bez NFO układ
// jest pusty; bez mediów dziedzina jest pusta; bez dostawcy NFO się nie liczą.
TRIAL("Półka: inspected zgaduje dziedzinę i układ, licząc katalogi z NFO") {
    const Tree tree;

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv");
    tree.file(pathed("Heat (1995)") / "Heat (1995).nfo", heated);
    tree.file(pathed("Alien (1979)") / "Alien (1979).mkv");
    tree.file(pathed("Rocky (1976)") / "Rocky (1976).mkv");
    tree.file(pathed("Rocky (1976)") / "movie.nfo", "<movie><title>Rocky</title></movie>");
    tree.file(pathed("readme.txt"));

    const Inspection made = inspected(tree.root, coded());

    ought(made.realm.has_value());
    same(*made.realm, Realm::film);
    ought(made.layout.has_value());
    same(*made.layout, Layout::jellyfin);
    same(made.folders, std::size_t{3});
    same(made.described, std::size_t{2});

    const Inspection blind = inspected(tree.root, {});

    same(*blind.realm, Realm::film);
    ought(!blind.layout.has_value());
    same(blind.described, std::size_t{0});

    const Tree empty;

    empty.file(pathed("notes") / "a.txt");

    const Inspection nothing = inspected(empty.root, coded());

    ought(!nothing.realm.has_value());
    ought(!nothing.layout.has_value());

    const Tree music;

    music.file(pathed("Band") / "Album (2001)" / "01 - One.flac");
    music.file(pathed("Band") / "Album (2001)" / "02 - Two.flac");

    same(*inspected(music.root, coded()).realm, Realm::music);
}

// --- Skan ze spisem poziomu ----------------------------------------------------------------------

namespace {

// Spis poziomu tak, jak ma go panel: z `talcite::fs::list`, przez pulę i pętlę.
std::vector<talcite::fs::Entry> listed(const stdfs::path& folder) {
    talcite::Loop loop;

    std::vector<talcite::fs::Entry> made;
    bool over = false;

    talcite::Promise<void> kept = talcite::fs::list(folder)
                                      .here()
                                      .then([&made, &over](std::vector<talcite::fs::Entry> got) {
                                          made = std::move(got);
                                          over = true;
                                      })
                                      .fail([&over](const std::exception&) { over = true; });

    kept.start();

    (void)awaited(loop, [&over] { return over; });

    return made;
}

void agreed(const std::vector<Item>& left, const std::vector<Item>& right) {
    same(left.size(), right.size());

    for (std::size_t at = 0; at < left.size() && at < right.size(); ++at) {
        ought(left[at].card == right[at].card);
        same(left[at].path, right[at].path);
        same(left[at].content, right[at].content);
        same(left[at].size.has_value(), right[at].size.has_value());
        same(left[at].size.value_or(0), right[at].size.value_or(0));
        same(left[at].added.time_since_epoch().count(), right[at].added.time_since_epoch().count());
        same(left[at].poster, right[at].poster);
        same(left[at].fanart, right[at].fanart);
        same(left[at].thumb, right[at].thumb);
        same(left[at].nfo, right[at].nfo);
    }
}

}

// **Skan ze spisem panelu odpowiada tym samym, co skan, który czyta sam** — na każdym poziomie
// każdej dziedziny: filmy w katalogach z dodatkami i bez wideo, filmy luzem z grafiką i NFO, serial,
// sezon z miniaturami, ukryte, obce pliki i dowiązania (pomijane), muzyka i książki. Spis panelu
// idzie z talcite, a spis skanu z `std::filesystem` — zgodność rodzaju, rozmiaru i daty obu dróg
// też jest tu sprawdzana.
TRIAL("Półka: skan ze spisem panelu daje to samo, co skan czytający sam") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv", "12345");
    tree.file(pathed("Heat (1995)") / "Heat (1995)-trailer.mkv", "1");
    tree.file(pathed("Heat (1995)") / "poster.jpg");
    tree.file(pathed("Heat (1995)") / "fanart.png");
    tree.file(pathed("Heat (1995)") / "movie.nfo", heated);
    tree.file(pathed("Alien (1979)") / "Alien (1979)-sample.mkv", "1");
    tree.file(pathed("Alien (1979)") / "Alien.1979.1080p.mkv", "123");
    tree.file(pathed("Brazil (1985)") / "movie.nfo", "<movie><title>Brazil</title></movie>");
    tree.file(pathed("Brazil (1985)") / "poster.jpg");
    tree.file(pathed("Rocky (1976).mkv"), "1234");
    tree.file(pathed("Rocky (1976)-poster.jpg"));
    tree.file(pathed("Rocky (1976).nfo"), "<movie><title>Rocky</title></movie>");
    tree.file(pathed("Show (2001-2004)") / "Season 01" / "Show S01E01.mkv", "1234");
    tree.file(pathed("Show (2001-2004)") / "Season 01" / "Show S01E01-thumb.jpg");
    tree.file(pathed("Show (2001-2004)") / "Season 02" / "Show S02E05.mkv", "12");
    tree.file(pathed("Show (2001-2004)") / "poster.jpg");
    tree.file(pathed("readme.txt"));
    tree.file(pathed(".git") / "config");

    std::error_code why;

    stdfs::create_directory_symlink(tree.root / pathed("Heat (1995)"), tree.root / pathed("Skrót (1995)"), why);
    stdfs::create_symlink(tree.root / pathed("Rocky (1976).mkv"), tree.root / pathed("Rocky II (1979).mkv"), why);

    for (const stdfs::path& folder :
         {tree.root, tree.root / pathed("Show (2001-2004)"), tree.root / pathed("Show (2001-2004)") / "Season 01"}) {
        const std::vector<Item> own = scanned(folder, on, coded());

        ought(!own.empty());

        agreed(own, scanned(folder, listed(folder), on, coded()));
    }

    same(scanned(tree.root, listed(tree.root), on, coded()).size(), std::size_t{5});

    const Tree music;
    const Library tuned = music.shelf(Layout::jellyfin, Realm::music);

    music.file(pathed("Band") / "Album (1999)" / "01 - Song.flac", "12");
    music.file(pathed("Band") / "Album (1999)" / "cover.jpg");

    for (const stdfs::path& folder : {music.root / "Band", music.root / "Band" / pathed("Album (1999)")}) {
        const std::vector<Item> own = scanned(folder, tuned, coded());

        ought(!own.empty());

        agreed(own, scanned(folder, listed(folder), tuned, coded()));
    }

    const Tree books;
    const Library read = books.shelf(Layout::jellyfin, Realm::book);

    books.file(pathed("Herbert") / "Dune (1965-1985)" / "02 - Dune Messiah.epub", "1");
    books.file(pathed("Herbert") / "Children (1976).epub", "12");

    for (const stdfs::path& folder : {books.root / "Herbert", books.root / "Herbert" / pathed("Dune (1965-1985)")}) {
        const std::vector<Item> own = scanned(folder, read, coded());

        ought(!own.empty());

        agreed(own, scanned(folder, listed(folder), read, coded()));
    }
}

// **Rodzaj, rozmiar i data idą ze spisu, a nie z dysku** — skan ze spisem nie pyta o nie drugi raz.
// Spis podmieniony w pamięci widać więc w wyniku: rozmiar i data pliku są te ze spisu, dowiązanie
// i wpis, o który nie dało się zapytać, odpadają. Data filmu w katalogu idzie dalej z wideo, nie
// z katalogu.
TRIAL("Półka: skan ze spisem bierze rodzaj, rozmiar i datę ze spisu") {
    const Tree tree;
    const Library on = tree.shelf();

    const stdfs::path alien = tree.file(pathed("Alien (1979).mkv"), "123");
    const stdfs::path heat = tree.file(pathed("Heat (1995).mkv"), "12345");
    const stdfs::path zodiac = tree.file(pathed("Zodiac (2007).mkv"), "1");
    const stdfs::path rocky = tree.file(pathed("Rocky (1976)") / "Rocky (1976).mkv", "1");

    std::vector<talcite::fs::Entry> made = listed(tree.root);

    same(made.size(), std::size_t{4});

    for (talcite::fs::Entry& one : made) {
        if (one.where == alien) {
            one.size = 42;
            one.modified = std::chrono::sys_seconds{std::chrono::seconds{1000}};
        }

        if (one.where == heat) one.kind = talcite::fs::Kind::link;
        if (one.where == zodiac) one.kind = talcite::fs::Kind::none;
        if (one.where == rocky.parent_path()) one.modified = std::chrono::sys_seconds{std::chrono::seconds{2000}};
    }

    const std::vector<Item> found = scanned(tree.root, made, on, {});

    same(found.size(), std::size_t{2});

    same(found[0].path, alien);
    same(found[0].size.value_or(0), std::uintmax_t{42});
    same(found[0].added.time_since_epoch().count(), std::chrono::seconds::rep{1000});

    same(found[1].path, rocky.parent_path());
    same(found[1].content, rocky);
    ought(found[1].added.time_since_epoch().count() > 2000);
}
