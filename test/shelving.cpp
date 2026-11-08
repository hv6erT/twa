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
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "talcite/xml.hpp"

#include "journal.hpp"
#include "names.hpp"
#include "probes.hpp"
#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"
#include "twa/codecs.hpp"

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// The path as a string.
std::string text(const stdfs::path& one) { return talcite::fs::to_string(one); }

// The string as a path.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// An identity of this kind, title, years and author.
Identity built(Kind kind, std::string title, Years years = {}, std::string by = {}) {
    Identity one;

    one.kind = kind;
    one.title = std::move(title);
    one.by = std::move(by);
    one.years = years;

    return one;
}

// An identity with a number, lying within the identity `above` (an episode in a season, a track on
// an album).
Identity within(Kind kind, std::string title, int number, Identity above) {
    Identity one = built(kind, std::move(title));

    one.number = number;
    one.parent = std::make_shared<const Identity>(std::move(above));

    return one;
}

// The film Heat (1995).
Identity movie() { return built(Kind::movie, "Heat", {1995, std::nullopt}); }

// The series Show, from 2001 to `to` (open when `to` is empty).
Identity series(std::optional<int> to = 2004) { return built(Kind::series, "Show", {2001, to}); }

// A season of Show with this number.
Identity season(int number = 2) { return within(Kind::season, {}, number, series()); }

// An episode of season 2 of Show.
Identity episode(std::string title = "Pilot", int number = 5) {
    return within(Kind::episode, std::move(title), number, season());
}

// The album Album (1999) by this artist.
Identity album(std::string by = "Band") { return built(Kind::album, "Album", {1999, std::nullopt}, std::move(by)); }

// Track 5, Song, on Album.
Identity track() { return within(Kind::track, "Song", 5, album()); }

// Herbert's Dune cycle, 1965–1985.
Identity cycle() { return built(Kind::cycle, "Dune", {1965, 1985}, "Herbert"); }

// Herbert's novel Dune (1965), on its own.
Identity book() { return built(Kind::book, "Dune", {1965, std::nullopt}, "Herbert"); }

// Dune Messiah, the second volume of the Dune cycle.
Identity volume() { return within(Kind::book, "Dune Messiah", 2, cycle()); }

// A separate temporary folder for each trial; it cleans up after itself.
struct Tree {
    stdfs::path root;

    // Makes a fresh, empty folder with a number unique within the run.
    Tree() {
        static std::atomic<int> counted{0};

        root = stdfs::temp_directory_path() / ("twa-polka-" + std::to_string(counted.fetch_add(1)));

        std::error_code why;

        stdfs::remove_all(root, why);
        stdfs::create_directories(root, why);
    }

    // Removes the folder with everything in it.
    ~Tree() {
        std::error_code why;

        stdfs::remove_all(root, why);
    }

    // Writes a file under the root with this content, creating its folders.
    stdfs::path file(const stdfs::path& relative, const std::string& content = "x") const {
        const stdfs::path where = root / relative;

        std::error_code why;

        stdfs::create_directories(where.parent_path(), why);

        std::ofstream{where, std::ios::binary} << content;

        return where;
    }

    // Creates a folder under the root.
    stdfs::path folder(const stdfs::path& relative) const {
        const stdfs::path where = root / relative;

        std::error_code why;

        stdfs::create_directories(where, why);

        return where;
    }

    // A library rooted in this folder with the given layout and realm.
    [[nodiscard]] Library shelf(Layout layout = Layout::jellyfin, Realm realm = Realm::film) const {
        return Library{root, layout, realm};
    }
};

// A container's weight through the promise, as in the panel: the pool weighs, the loop receives.
// A failed weighing gives zero.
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
                                      .recover([&over](const std::exception&) { over = true; });

    (void)awaited(loop, [&over] { return over; });

    return made.value_or(0);
}

// The item's file where the spelling puts it, with the parents the disk needs to recognize it.
stdfs::path planted(const Tree& tree, const Identity& one, const Library& on, std::string_view ending) {
    const stdfs::path folder = placed(one, on);
    const std::string name = named(one, on, ending);

    if (name.empty()) return tree.folder(folder);

    return tree.file(folder / pathed(name));
}

}

// --- Tables -----------------------------------------------------------------------------------

// A whole file and a piece of it, read on the pool the same way; a file that is not there is
// refused with its path, whatever reads it.
TRIAL("Shelf: a file is read whole or from a place, and a missing one says its path") {
    const Tree tree;
    const stdfs::path file = tree.root / "plik.bin";

    {
        std::ofstream out{file, std::ios::binary};

        out << "abcdefghij";
    }

    SAME(talcite::text(slurped(file)), std::string{"abcdefghij"});
    SAME(talcite::text(glimpsed(file, 3, 4)), std::string{"defg"});
    SAME(talcite::text(glimpsed(file, 8, 5)), std::string{"ij"});

    const stdfs::path missing = tree.root / "brak.nfo";
    const std::string told = "Cannot read the file: " + talcite::fs::to_string(missing) + ".";

    for (const bool whole : {true, false}) {
        std::string said;

        try {
            (void)(whole ? slurped(missing) : glimpsed(missing, 0, 4));
        } catch (const std::exception& why) {
            said = why.what();
        }

        SAME(said, told);
    }
}

TRIAL("Shelf: the convention table knows all five layouts in full") {
    const auto row = [](Layout layout, std::string_view name, bool ranged, std::string_view poster, std::string_view thumb,
                        Seasoned seasons, std::string_view specials) {
        const Convention& one = convention(layout);

        SAME(one.layout, layout);
        SAME(one.name, name);
        SAME(one.ranged, ranged);
        SAME(one.poster, poster);
        SAME(one.thumb, thumb);
        SAME(one.seasons, seasons);
        SAME(one.specials, specials);
    };

    SAME(conventions().size(), std::size_t{5});

    // Season zero: Plex accepts `Season 00` and `Specials`, Jellyfin documents only `Season 00`,
    // Emby three names, and Kodi requires none (it recognizes the episodes by S00Exx); we write
    // what each system documents, and without a system we use the word, not digits.
    row(Layout::plex, "plex", false, "", "", Seasoned::stamped, "Season 00");
    row(Layout::jellyfin, "jellyfin", true, "-poster", "-thumb", Seasoned::inside, "Season 00");
    row(Layout::emby, "emby", true, "-poster", "-thumb", Seasoned::inside, "Season 00");
    row(Layout::kodi, "kodi", false, "-poster", "-thumb", Seasoned::above, "Specials");
    row(Layout::neutral, "neutral", false, "-poster", "-thumb", Seasoned::inside, "Specials");
}

TRIAL("Shelf: the realm determines the kinds") {
    OUGHT(has(kinds(Realm::film), Kind::movie));
    OUGHT(has(kinds(Realm::film), Kind::episode));
    OUGHT(!has(kinds(Realm::film), Kind::album));
    OUGHT(has(kinds(Realm::music), Kind::album));
    OUGHT(has(kinds(Realm::music), Kind::track));
    OUGHT(!has(kinds(Realm::music), Kind::book));
    OUGHT(has(kinds(Realm::book), Kind::book));
    OUGHT(has(kinds(Realm::book), Kind::cycle));
    OUGHT(!has(kinds(Realm::book), Kind::movie));
}

// The extension is the one `path::extension` gives: after the last dot of the name, not in the
// folders above; a name that starts with its only dot has none.
TRIAL("Shelf: media by extension, regardless of letter case") {
    SAME(media(pathed("a.mkv")), Media::video);
    SAME(media(pathed("a.MP4")), Media::video);
    SAME(media(pathed("a.flac")), Media::audio);
    SAME(media(pathed("a.epub")), Media::book);
    SAME(media(pathed("a.Jpg")), Media::image);
    SAME(media(pathed("a.srt")), Media::subtitle);
    SAME(media(pathed("a.nfo")), Media::nfo);
    SAME(media(pathed("a.txt")), Media::other);
    SAME(media(pathed("a")), Media::other);
    SAME(media(pathed("Heat (1995).MKV")), Media::video);
    SAME(media(pathed("a.txt.mkv")), Media::video);
    SAME(media(pathed("a.mkv.txt")), Media::other);
    SAME(media(pathed("Filmy.mkv/a")), Media::other);
    SAME(media(pathed("Filmy.2020/a.Webm")), Media::video);
    SAME(media(pathed(".mkv")), Media::other);
    SAME(media(pathed("a.")), Media::other);
    SAME(media(pathed("a.mk")), Media::other);
    SAME(media(pathed("a.mkvv")), Media::other);
    SAME(media(pathed("a.mkvmkvmkv")), Media::other);
    SAME(media(pathed("a.mk\xc5\x82")), Media::other);
}

// --- Spelling ---------------------------------------------------------------------------------

TRIAL("Shelf: film and series according to the layout") {
    const Tree tree;

    SAME(text(placed(movie(), tree.shelf())), std::string{"Heat (1995)"});
    SAME(named(movie(), tree.shelf(), ".mkv"), std::string{"Heat (1995).mkv"});
    SAME(text(placed(series(), tree.shelf(Layout::jellyfin))), std::string{"Show (2001-2004)"});
    SAME(text(placed(series(), tree.shelf(Layout::emby))), std::string{"Show (2001-2004)"});
    SAME(text(placed(series(), tree.shelf(Layout::kodi))), std::string{"Show (2001)"});
    SAME(text(placed(series(), tree.shelf(Layout::plex))), std::string{"Show (2001)"});
    // An open range is not written: without an end the series has the start year alone.
    SAME(text(placed(series(std::nullopt), tree.shelf(Layout::jellyfin))), std::string{"Show (2001)"});
    SAME(named(series(), tree.shelf(), ".mkv"), std::string{});

    const Identity dateless = built(Kind::movie, "Heat");

    SAME(text(placed(dateless, tree.shelf())), std::string{"Heat"});
}

TRIAL("Shelf: a season within the series, an episode within the season with code and title") {
    const Tree tree;

    SAME(text(placed(season(), tree.shelf())), text(pathed("Show (2001-2004)") / "Season 02"));
    SAME(text(placed(episode(), tree.shelf())), text(pathed("Show (2001-2004)") / "Season 02"));
    SAME(named(episode(), tree.shelf(), ".mkv"), std::string{"Show S02E05 - Pilot.mkv"});
    SAME(named(episode({}), tree.shelf(), ".mkv"), std::string{"Show S02E05.mkv"});
    SAME(named(season(), tree.shelf(), ".mkv"), std::string{});

    // Season zero is named the way the layout wants; an episode in it has the code S00Exx.
    SAME(text(placed(season(0), tree.shelf(Layout::jellyfin))), text(pathed("Show (2001-2004)") / "Season 00"));
    SAME(text(placed(season(0), tree.shelf(Layout::plex))), text(pathed("Show (2001)") / "Season 00"));
    SAME(text(placed(season(0), tree.shelf(Layout::emby))), text(pathed("Show (2001-2004)") / "Season 00"));
    SAME(text(placed(season(0), tree.shelf(Layout::kodi))), text(pathed("Show (2001)") / "Specials"));
    SAME(text(placed(season(0), tree.shelf(Layout::neutral))), text(pathed("Show (2001)") / "Specials"));

    const Identity special = within(Kind::episode, "Bloopers", 1, season(0));

    SAME(named(special, tree.shelf(), ".mkv"), std::string{"Show S00E01 - Bloopers.mkv"});
}

TRIAL("Shelf: an album under the artist, a track with its number") {
    const Tree tree;

    SAME(text(placed(album(), tree.shelf())), text(pathed("Band") / "Album (1999)"));
    SAME(text(placed(album({}), tree.shelf())), std::string{"Album (1999)"});
    SAME(text(placed(track(), tree.shelf())), text(pathed("Band") / "Album (1999)"));
    SAME(named(track(), tree.shelf(), ".flac"), std::string{"05 - Song.flac"});
    SAME(named(album(), tree.shelf(), ".flac"), std::string{});
}

TRIAL("Shelf: a book under the author, alone or in a cycle") {
    const Tree tree;

    SAME(text(placed(book(), tree.shelf())), std::string{"Herbert"});
    SAME(named(book(), tree.shelf(), ".epub"), std::string{"Dune (1965).epub"});
    SAME(text(placed(cycle(), tree.shelf())), text(pathed("Herbert") / "Dune (1965-1985)"));
    SAME(text(placed(volume(), tree.shelf())), text(pathed("Herbert") / "Dune (1965-1985)"));
    SAME(named(volume(), tree.shelf(), ".epub"), std::string{"02 - Dune Messiah.epub"});

    const Identity nameless = built(Kind::book, "Dune", {1965, std::nullopt});

    SAME(text(placed(nameless, tree.shelf())), std::string{});
}

// A name has to get through three file systems: characters forbidden on Windows, DOS device names,
// a trailing dot, 250 bytes, cut at a character boundary, not a byte one.
TRIAL("Shelf: spelling gets around Windows restrictions and does not cut a character in half") {
    const Tree tree;

    SAME(named(built(Kind::movie, "A: B/C?", {2000, std::nullopt}), tree.shelf(), ".mkv"),
         std::string{"A - B_C_ (2000).mkv"});
    SAME(named(built(Kind::movie, "con", {2000, std::nullopt}), tree.shelf(), ".mkv"),
         std::string{"con_ (2000).mkv"});
    SAME(text(placed(built(Kind::movie, "Ends..."), tree.shelf())), std::string{"Ends"});
    SAME(text(placed(built(Kind::movie, "   "), tree.shelf())), std::string{"_"});

    std::string wide;

    for (int at = 0; at < 200; ++at) wide += "ą";

    const std::string made = named(built(Kind::movie, wide, {2000, std::nullopt}), tree.shelf(), ".mkv");

    OUGHT(made.size() <= 250);
    OUGHT(made.ends_with(" (2000).mkv"));
    SAME(made.size() % 2, std::size_t{1});

    // Nor a letter from its accent: a title with its accents written after the letters (as macOS
    // writes them) is cut between letters, three bytes at a time.
    std::string apart;

    for (int at = 0; at < 200; ++at) apart += "a\xcc\x81";

    const std::string cut = named(built(Kind::movie, apart, {2000, std::nullopt}), tree.shelf(), ".mkv");

    OUGHT(cut.size() <= 250);
    SAME((cut.size() - std::string{" (2000).mkv"}.size()) % 3, std::size_t{0});
}

// A colon followed by a space is a subtitle and becomes a spaced dash, as with Plex and Jellyfin,
// also with a space before it, French style; a colon without a space after it (a time of day) is an
// ordinary forbidden character.
TRIAL("Shelf: a subtitle after a colon gets a dash") {
    const Tree tree;

    SAME(named(built(Kind::movie, "Star Wars: A New Hope", {1977, std::nullopt}), tree.shelf(), ".mkv"),
         std::string{"Star Wars - A New Hope (1977).mkv"});
    SAME(text(placed(built(Kind::movie, "Mission : Impossible"), tree.shelf())), std::string{"Mission - Impossible"});
    SAME(text(placed(built(Kind::movie, "10:30 Express"), tree.shelf())), std::string{"10_30 Express"});
    SAME(text(placed(built(Kind::movie, "Koniec:"), tree.shelf())), std::string{"Koniec_"});
    SAME(named(within(Kind::episode, "Część: druga", 5, season()), tree.shelf(), ".mkv"),
         std::string{"Show S02E05 - Część - druga.mkv"});
}

// Device names that Windows will not give to a file (COM0, LPT0, ports with a superscript
// index, `CONIN$` and `CONOUT$` next to the classic ones), also before a dot and before a space;
// the underscore goes right after the device name, because one added at the end would leave
// con.txt_, which is still a device.
TRIAL("Shelf: Windows device names get an underscore right after them") {
    const Tree tree;

    const auto spelt = [&tree](const std::string& title) { return text(placed(built(Kind::movie, title), tree.shelf())); };

    for (const std::string device : {"COM0", "lpt0", "com\xC2\xB9", "LPT\xC2\xB3", "CONIN$", "conout$", "Nul", "aux"})
        SAME(spelt(device), device + "_");

    SAME(spelt("con.txt"), std::string{"con_.txt"});
    SAME(spelt("nul .x"), std::string{"nul_ .x"});
    SAME(spelt("COM10"), std::string{"COM10"});
    SAME(spelt("console"), std::string{"console"});
    SAME(spelt("conin"), std::string{"conin"});
}

// --- Recognition ------------------------------------------------------------------------------

// Spelling and recognition are inverses of each other, for every kind in every layout.
TRIAL("Shelf: what is written can be read back, film and series in every layout") {
    for (const Layout layout : {Layout::plex, Layout::jellyfin, Layout::emby, Layout::kodi,
                                Layout::neutral}) {
        const Tree tree;
        const Library on = tree.shelf(layout);

        const stdfs::path film = planted(tree, movie(), on, ".mkv");
        const stdfs::path show = planted(tree, series(), on, "");
        const stdfs::path part = planted(tree, season(), on, "");
        const stdfs::path one = planted(tree, episode(), on, ".mkv");

        OUGHT(guessed(film, on) == movie());
        OUGHT(guessed(film.parent_path(), on) == movie());

        const std::optional<Identity> told = guessed(show, on);

        OUGHT(told.has_value());
        SAME(told->kind, Kind::series);
        SAME(told->title, std::string{"Show"});
        SAME(told->years.from, 2001);
        SAME(told->years.to, convention(layout).ranged ? std::optional{2004} : std::nullopt);

        const std::optional<Identity> counted = guessed(part, on);

        OUGHT(counted.has_value());
        SAME(counted->kind, Kind::season);
        SAME(counted->number, 2);
        OUGHT(*counted->parent == *told);

        const std::optional<Identity> found = guessed(one, on);

        OUGHT(found.has_value());
        SAME(found->kind, Kind::episode);
        SAME(found->number, 5);
        SAME(found->title, std::string{"Pilot"});
        OUGHT(*found->parent == *counted);

        // Season zero in every layout: as we wrote it, and under each of the other names.
        const stdfs::path zero = planted(tree, season(0), on, "");
        const stdfs::path bonus = planted(tree, within(Kind::episode, "Bloopers", 1, season(0)), on, ".mkv");

        const std::optional<Identity> specials = guessed(zero, on);

        OUGHT(specials.has_value());
        SAME(specials->kind, Kind::season);
        SAME(specials->number, 0);
        OUGHT(*specials->parent == *told);
        OUGHT(guessed(bonus, on) == within(Kind::episode, "Bloopers", 1, *specials));

        for (const char* other : {"Specials", "Season 00", "Season 0"}) {
            const stdfs::path alias = tree.folder(show.lexically_relative(tree.root) / other);
            const std::optional<Identity> seen = guessed(alias, on);

            OUGHT(seen.has_value());
            SAME(seen->number, 0);
        }
    }
}

TRIAL("Shelf: what is written can be read back, music and books") {
    const Tree tree;
    const Library music = tree.shelf(Layout::jellyfin, Realm::music);

    const stdfs::path song = planted(tree, track(), music, ".flac");

    OUGHT(guessed(song, music) == track());
    OUGHT(guessed(song.parent_path(), music) == album());
    OUGHT(!guessed(song.parent_path().parent_path(), music));

    const Tree other;
    const Library books = other.shelf(Layout::jellyfin, Realm::book);

    const stdfs::path lone = planted(other, book(), books, ".epub");
    const stdfs::path tome = planted(other, volume(), books, ".epub");

    OUGHT(guessed(lone, books) == book());
    OUGHT(guessed(tome, books) == volume());
    OUGHT(guessed(tome.parent_path(), books) == cycle());
    OUGHT(!guessed(lone.parent_path(), books));
}

TRIAL("Shelf: an album without an artist lies in the root and is recognized by its audio files") {
    const Tree tree;
    const Library music = tree.shelf(Layout::jellyfin, Realm::music);

    const stdfs::path folder = tree.folder(pathed("Album (1999)"));

    OUGHT(!guessed(folder, music));

    tree.file(pathed("Album (1999)") / "01 - Song.flac");

    OUGHT(guessed(folder, music) == album({}));
}

TRIAL("Shelf: a film folder needs video or NFO, a series a season, NFO or an episode code") {
    const Tree tree;
    const Library on = tree.shelf();

    const stdfs::path empty = tree.folder(pathed("Heat (1995)"));

    OUGHT(!guessed(empty, on));

    tree.file(pathed("Heat (1995)") / "Heat (1995).nfo");

    OUGHT(guessed(empty, on) == movie());

    const stdfs::path show = tree.folder(pathed("Show (2001)"));

    OUGHT(!guessed(show, on));

    tree.file(pathed("Show (2001)") / "tvshow.nfo");

    OUGHT(guessed(show, on).has_value());
    SAME(guessed(show, on)->kind, Kind::series);

    const stdfs::path other = tree.folder(pathed("Other (2001)"));

    tree.file(pathed("Other (2001)") / "Other S01E01.mkv");

    SAME(guessed(other, on)->kind, Kind::series);
}

TRIAL("Shelf: an episode without a season folder takes the season from its code, and in a folder from the folder") {
    const Tree tree;
    const Library on = tree.shelf();

    const stdfs::path flat = tree.file(pathed("Show (2001-2004)") / "Show S02E05 - Pilot.mkv");

    OUGHT(guessed(flat, on) == episode());

    const stdfs::path odd = tree.file(pathed("Show (2001-2004)") / "Season 03" / "Show S02E05 - Pilot.mkv");
    const std::optional<Identity> found = guessed(odd, on);

    OUGHT(found.has_value());
    SAME(found->parent->number, 3);

    const stdfs::path alternate = tree.file(pathed("Show (2001-2004)") / "Season 02" / "Show 2x05 Pilot.mkv");

    OUGHT(guessed(alternate, on) == episode());
}

TRIAL("Shelf: brackets with foreign identifiers come off the name") {
    const Tree tree;

    tree.file(pathed("Heat (1995) {tmdb-949}") / "Heat (1995) {tmdb-949}.mkv");
    tree.file(pathed("Show (2001-2004) [tmdbid=1396]") / "tvshow.nfo");

    OUGHT(guessed(tree.root / pathed("Heat (1995) {tmdb-949}"), tree.shelf(Layout::plex)) == movie());
    OUGHT(guessed(tree.root / pathed("Show (2001-2004) [tmdbid=1396]"), tree.shelf()) == series());

    tree.file(pathed("Show [tmdbid=1396] Extra (2001-2004)") / "tvshow.nfo");

    SAME(guessed(tree.root / pathed("Show [tmdbid=1396] Extra (2001-2004)"), tree.shelf())->title,
         std::string{"Show Extra"});
}

// A year is four digits; parentheses with anything else stay in the title. A track number is at
// most three digits, so that a leading year does not pass for a number. A resolution in the name is
// not an episode code, even though it looks like `2x05`.
TRIAL("Shelf: parentheses without a year, a year instead of a number and a resolution do not confuse recognition") {
    const Tree tree;

    tree.file(pathed("Heat (99)") / "Heat (99).mkv");

    const std::optional<Identity> odd = guessed(tree.root / pathed("Heat (99)"), tree.shelf());

    OUGHT(odd.has_value());
    SAME(odd->title, std::string{"Heat (99)"});
    OUGHT(!odd->years.from.has_value());

    tree.file(pathed("Show (2001)") / "Season 02" / "Show S02E01.mkv");

    const stdfs::path sized = tree.file(pathed("Show (2001)") / "Season 02" / "Show 720x480.mkv");

    OUGHT(!guessed(sized, tree.shelf()));

    const Library music = tree.shelf(Layout::jellyfin, Realm::music);
    const stdfs::path dated = tree.file(pathed("Band") / "Album (1999)" / "1999 - Song.flac");
    const stdfs::path counted = tree.file(pathed("Band") / "Album (1999)" / "05 - Song.flac");

    OUGHT(!guessed(dated, music));
    OUGHT(guessed(counted, music) == track());
}

// A season's name in another language is a season in every layout: the layout says how twa names a
// season, not which names it understands, and the Polish "Sezon 02" is renamed to the layout's
// "Season 02" only once it is read as a season.
TRIAL("Shelf: the Polish word Sezon makes a season in every layout") {
    const Tree tree;

    tree.file(pathed("Show (2001)") / "Sezon 02" / "Show S02E01.mkv");

    const stdfs::path part = tree.root / pathed("Show (2001)") / "Sezon 02";

    for (const Layout layout : {Layout::kodi, Layout::plex, Layout::neutral, Layout::jellyfin, Layout::emby}) {
        const std::optional<Identity> found = guessed(part, tree.shelf(layout));

        OUGHT(found.has_value() && found->kind == Kind::season && found->number == std::optional<int>{2});
    }
}

// The name of a season in the languages of twa, with its word before the number or after it, and
// the Chinese form; a name that only begins like one is no season.
TRIAL("Shelf: season names in every language of twa") {
    for (const auto& [name, number] : std::vector<std::pair<std::string, int>>{
             {"Season 02", 2},
             {"season.3", 3},
             {"Sezon 1", 1},
             {"SEZON_10", 10},
             {"2. Sezon", 2},
             {"Staffel 4", 4},
             {"Saison 5", 5},
             {"Temporada 6", 6},
             {"Stagione 7", 7},
             {"Seizoen 8", 8},
             {"S\xC3\xA9rie 2", 2},
             {"1. \xC5\x99" "ada", 1},
             {"\xD0\xA1\xD0\xB5\xD0\xB7\xD0\xBE\xD0\xBD 3", 3},
             {"3 \xD1\x81\xD0\xB5\xD0\xB7\xD0\xBE\xD0\xBD", 3},
             {"\xE3\x82\xB7\xE3\x83\xBC\xE3\x82\xBA\xE3\x83\xB3 2", 2},
             {"\xEC\x8B\x9C\xEC\xA6\x8C 4", 4},
             {"\xE7\xAC\xAC" "5" "\xE5\xAD\xA3", 5},
             {"Specials", 0},
             {"Sezon 2 (1990)", 2},
             {"Season 1 [1080p]", 1},
         })
        SAME(seasoned(name), std::optional<int>{number});

    for (const std::string name : {"Seasoned", "Sezony", "Season", "Season 2008 extras", "Staffel", "Season (2008)"})
        OUGHT(!seasoned(name).has_value());
}

// A letter from a to d right after the episode number names a part of one episode in several
// files; a letter that begins a word is no part, and a file of several episodes has none.
TRIAL("Shelf: an episode in several files has its parts by letters") {
    const auto part = [](std::string_view stem) {
        const std::optional<Episodic> made = episodic(stem);

        return made ? made->part : std::optional<int>{-1};
    };

    SAME(part("S02E01a - Samotny Dom"), std::optional<int>{1});
    SAME(part("S02E01B - Samotny Dom"), std::optional<int>{2});
    SAME(part("Show.2x05d"), std::optional<int>{4});
    SAME(part("S02E01 - Samotny Dom"), std::optional<int>{});
    SAME(part("S02E01E02"), std::optional<int>{});
    SAME(part("S02E01ab"), std::optional<int>{-1});
    SAME(part("S02E01e"), std::optional<int>{-1});

    const std::optional<Episodic> first = episodic("S02E01a - Samotny Dom [cz\xC4\x99\xC5\x9B\xC4\x87 I, HD]");

    OUGHT(first.has_value());
    SAME(first ? first->number : 0, 1);
    SAME(first ? first->title : std::string{}, std::string{"Samotny Dom"});
}

// A code glued to the series before it counts in capitals: the series is what precedes it, and
// what follows is the title as anywhere else. In small letters, or in the 2x05 form, a code glued
// to a word is none.
TRIAL("Shelf: an episode code glued to the series' name counts in capitals") {
    const std::optional<Episodic> numbered = episodic("1670S03E02-copy");

    OUGHT(numbered.has_value());

    if (numbered) {
        SAME(numbered->season, 3);
        SAME(numbered->number, 2);
        SAME(numbered->before, std::string{"1670"});
        SAME(numbered->title, std::string{"copy"});
    }

    const std::optional<Episodic> named = episodic("PoirotS07E01");

    OUGHT(named.has_value() && named->before == "Poirot" && named->season == 7 && named->number == 1);

    for (const std::string_view stem : {"Grasss03e02", "PoirotS07e01", "Poirot7x01", "Glass2E1x", "1920x1080"}) OUGHT(!episodic(stem).has_value());
}

// An episode's name as twa writes it reads back as written: in the spaced form the title after the
// " - " keeps its dots, also at its start, and a " - part2" at its end is the file's part of an
// episode in several files, with no title or with one. A release name still has dots for spaces,
// and a tidy name loses only its brackets with tags.
TRIAL("Shelf: an episode name twa writes reads back as written") {
    const Library on{stdfs::path{"/"}, Layout::jellyfin, Realm::film};

    for (const std::string title : {"...And the Bag's in the River", "I.F.T", "Pilot", "Mr. Robot", "Peril at End House", "Część - druga"}) {
        for (const std::optional<int> piece : {std::optional<int>{}, std::optional<int>{1}, std::optional<int>{2}}) {
            const std::string ending = (piece ? " - part" + std::to_string(*piece) : std::string{}) + ".mkv";
            const std::string name = named(episode(title), on, ending);
            const std::optional<Episodic> read = episodic(name.substr(0, name.size() - 4));

            OUGHT(read.has_value());

            if (!read) continue;

            SAME(read->title, title);
            SAME(read->part, piece);
            SAME(read->number, 5);
            SAME(read->before, std::string{"Show "});
        }
    }

    const std::optional<Episodic> untitled = episodic("Show S02E05 - part2");

    OUGHT(untitled.has_value() && untitled->title.empty() && untitled->part == std::optional<int>{2});

    SAME(episodic("Show.S01E03.I.F.T.720p.HDTV")->title, std::string{"I F T"});
    SAME(episodic("S01E03 - I nie ma ptaszka [720p]")->title, std::string{"I nie ma ptaszka"});
    SAME(episodic("Show S01E03 - The Department, part2")->part, std::optional<int>{});
}

// A folder inside a series whose videos are all episodes of one season by their codes is that
// season, whatever it is called, when the episodes name no series or the series above; a folder of
// bonus material, one whose episodes name another series or several, and one of mixed seasons or
// of other videos are none.
TRIAL("Shelf: a folder of the episodes of one season is a season, whatever its name") {
    const Tree tree;

    tree.file(pathed("Serial") / "Pierwsza seria" / "S01E01 - Pilot.mkv");
    tree.file(pathed("Serial") / "Pierwsza seria" / "S01E02 - Drugi.mkv");
    tree.file(pathed("Serial") / "Pierwsza seria" / "S01E02 - Drugi.srt");
    tree.file(pathed("Mixed") / "Odcinki" / "S01E01.mkv");
    tree.file(pathed("Mixed") / "Odcinki" / "S02E01.mkv");
    tree.file(pathed("TV") / "Breaking Bad" / "Breaking.Bad.S01E01.mkv");
    tree.file(pathed("Heat (1995)") / "Featurettes" / "Making of.mkv");
    tree.file(pathed("Breaking Bad (2008)") / "Pierwszy" / "Breaking.Bad.S01E01.mkv");
    tree.file(pathed("Tale (2010)") / "Extras" / "Tale.S00E01.mkv");
    tree.file(pathed("Paczka") / "Mieszane" / "Dark.S01E01.mkv");
    tree.file(pathed("Paczka") / "Mieszane" / "Lost.S01E01.mkv");

    SAME(season_of(tree.root / pathed("Serial") / "Pierwsza seria"), std::optional<int>{1});
    SAME(season_of(tree.root / pathed("Breaking Bad (2008)") / "Pierwszy"), std::optional<int>{1});
    OUGHT(!season_of(tree.root / pathed("Mixed") / "Odcinki").has_value());
    OUGHT(!season_of(tree.root / pathed("TV") / "Breaking Bad").has_value());
    OUGHT(!season_of(tree.root / pathed("Heat (1995)") / "Featurettes").has_value());
    OUGHT(!season_of(tree.root / pathed("Tale (2010)") / "Extras").has_value());
    OUGHT(!season_of(tree.root / pathed("Paczka") / "Mieszane").has_value());
}

// One rule says whether a folder looks like a series, for the scan and for the drop alike: a season
// inside, tvshow.nfo, or an episode's code on a video of the work itself. A trailer named after an
// episode is a bonus and makes no series, and "Specials" counts only with an episode inside.
TRIAL("Shelf: a folder looks like a series by one rule, and a bonus makes none") {
    const Tree tree;

    tree.file(pathed("A") / "Season 1" / "x.mkv");
    tree.file(pathed("B") / "tvshow.nfo");
    tree.file(pathed("C") / "Show.S01E01.mkv");
    tree.file(pathed("D") / "Show.S01E01-trailer.mkv");
    tree.file(pathed("E") / "Heat (1995).mkv");
    tree.file(pathed("E") / "Specials" / "featurette.mkv");
    tree.file(pathed("F") / "Specials" / "Show.S00E01.mkv");

    const auto looks = [&tree](const char* name) {
        const stdfs::path folder = tree.root / pathed(name);

        std::vector<stdfs::path> files;
        std::vector<stdfs::path> folders;

        for (const stdfs::directory_entry& one : stdfs::directory_iterator{folder})
            (one.is_directory() ? folders : files).push_back(one.path());

        return serieslike(folder, files, folders);
    };

    OUGHT(looks("A"));
    OUGHT(looks("B"));
    OUGHT(looks("C"));
    OUGHT(!looks("D"));
    OUGHT(!looks("E"));
    OUGHT(looks("F"));
}

// Season zero (`Specials`) has an identity (see the spelling inverse trial above); what remains
// here is `Extras` inside a season, which is too deep.
TRIAL("Shelf: off the shelf, in the root, too deep, hidden or without an extension gives nothing") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Show (2001-2004)") / "Season 02" / "Extras" / "Show S02E05.mkv");
    tree.file(pathed(".hidden (1995)") / "x.mkv");
    tree.file(pathed("Notes (1995)") / "notes.txt");
    tree.file(pathed("Show (2001-2004)") / "Season 02" / "Show S02E05.srt");

    OUGHT(!guessed(tree.root, on));
    OUGHT(!guessed(tree.root.parent_path(), on));
    OUGHT(!guessed(tree.root / pathed("Show (2001-2004)") / "Season 02" / "Extras" / "Show S02E05.mkv", on));
    OUGHT(!guessed(tree.root / pathed(".hidden (1995)"), on));
    OUGHT(!guessed(tree.root / pathed("Notes (1995)"), on));
    OUGHT(!guessed(tree.root / pathed("Show (2001-2004)") / "Season 02" / "Show S02E05.srt", on));
    OUGHT(!guessed(tree.root / pathed("Missing (1995)"), on));
}

TRIAL("Shelf: the shelf's realm rejects other kinds") {
    const Tree tree;

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv");

    OUGHT(guessed(tree.root / pathed("Heat (1995)"), tree.shelf()).has_value());
    OUGHT(!guessed(tree.root / pathed("Heat (1995)"), tree.shelf(Layout::jellyfin, Realm::music)));
    OUGHT(!guessed(tree.root / pathed("Heat (1995)"), tree.shelf(Layout::jellyfin, Realm::book)));
}

// --- Scan -------------------------------------------------------------------------------------

TRIAL("Shelf: a scan of the root gives films and series in name order, with file, size and artwork") {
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

    // An item's date comes from its content, not its folder: a month-old video in a fresh folder.
    std::error_code why;

    const stdfs::path video = tree.root / pathed("Heat (1995)") / "Heat (1995).mkv";

    stdfs::last_write_time(video, stdfs::last_write_time(video, why) - std::chrono::hours{24 * 30}, why);

    const std::vector<Item> found = scanned(tree.root, on, {});

    SAME(found.size(), std::size_t{3});

    SAME(found[0].card.identity.title, std::string{"Alien"});
    SAME(found[0].path, tree.root / pathed("Alien (1979).mkv"));
    SAME(found[0].content, tree.root / pathed("Alien (1979).mkv"));
    SAME(found[0].size.value_or(0), std::uintmax_t{3});
    SAME(found[0].poster, tree.root / pathed("Alien (1979)-poster.jpg"));
    OUGHT(found[0].fanart.empty());

    SAME(found[1].card.identity.title, std::string{"Heat"});
    SAME(found[1].path, tree.root / pathed("Heat (1995)"));
    SAME(found[1].content, tree.root / pathed("Heat (1995)") / "Heat (1995).mkv");
    OUGHT(!found[1].size);
    SAME(weight(found[1].path), std::uintmax_t{7});
    SAME(found[1].poster, tree.root / pathed("Heat (1995)") / "poster.jpg");
    SAME(found[1].fanart, tree.root / pathed("Heat (1995)") / "fanart.png");
    OUGHT(found[1].added.time_since_epoch().count() > 0);
    OUGHT(found[1].added < std::chrono::system_clock::now() - std::chrono::hours{24 * 20});

    SAME(found[2].card.identity.kind, Kind::series);
    SAME(found[2].path, tree.root / pathed("Show (2001-2004)"));
    OUGHT(found[2].content.empty());
    OUGHT(!found[2].size);
    SAME(weight(found[2].path), std::uintmax_t{7});
    SAME(found[2].poster, tree.root / pathed("Show (2001-2004)") / "poster.jpg");
    OUGHT(found[2].card.description.empty());
}

// The content of a film in a folder: first the file named after the folder, then the first one
// that is not an extra (`-trailer`, `-sample`, `trailer`, `sample`), in UTF-8 byte order. Plain
// path order would not do: `Heat (1995)-trailer.mkv` sorts before `Heat (1995).mkv`, since `-`
// comes before `.`.
TRIAL("Shelf: a film in a folder takes the file named after the folder as content, not a trailer or sample") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Heat (1995)") / "Heat (1995)-trailer.mkv", "1");
    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv", "12345");
    tree.file(pathed("Heat (1995)") / "Heat (1995)-sample.mkv", "12");
    tree.file(pathed("Heat (1995)") / "Heat (1995) - featurette.mkv", "123");

    // Without a file named after the folder: the first non-extra, even though extras come earlier.
    tree.file(pathed("Alien (1979)") / "Alien (1979)-sample.mkv", "1");
    tree.file(pathed("Alien (1979)") / "trailer.mkv", "12");
    tree.file(pathed("Alien (1979)") / "Alien.1979.1080p.mkv", "123");
    tree.file(pathed("Alien (1979)") / "Alien.1979.extra.mkv", "1234");

    // An extra under a bare name, in any letter case, is not the film either.
    tree.file(pathed("Zodiac (2007)") / "Sample.mkv", "1");
    tree.file(pathed("Zodiac (2007)") / "trailer.mkv", "12");
    tree.file(pathed("Zodiac (2007)") / "zodiac.2007.mkv", "123");

    // Extras only: there is no film here, and the content stays empty.
    tree.file(pathed("Brazil (1985)") / "Brazil (1985)-trailer.mkv", "1");
    tree.file(pathed("Brazil (1985)") / "movie.nfo", "<movie><title>Brazil</title></movie>");

    const std::vector<Item> found = scanned(tree.root, on, {});

    SAME(found.size(), std::size_t{4});

    SAME(found[0].content, tree.root / pathed("Alien (1979)") / "Alien.1979.1080p.mkv");
    OUGHT(found[1].content.empty());
    SAME(found[2].content, tree.root / pathed("Heat (1995)") / "Heat (1995).mkv");
    SAME(weight(found[2].path), std::uintmax_t{11});
    SAME(found[3].content, tree.root / pathed("Zodiac (2007)") / "zodiac.2007.mkv");
}

// A film with only an NFO and no video looks for artwork in its own folder, not in the folder
// above it (usually the shelf's root), even though it has no content file to start from.
TRIAL("Shelf: a film without video takes the poster and backdrop from its own folder") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Brazil (1985)") / "movie.nfo", "<movie><title>Brazil</title></movie>");
    tree.file(pathed("Brazil (1985)") / "poster.jpg");
    tree.file(pathed("Brazil (1985)") / "fanart.jpg");
    tree.file(pathed("poster.jpg"));
    tree.file(pathed("fanart.jpg"));

    const std::vector<Item> found = scanned(tree.root, on, {});

    SAME(found.size(), std::size_t{1});
    OUGHT(found[0].content.empty());
    SAME(found[0].poster, tree.root / pathed("Brazil (1985)") / "poster.jpg");
    SAME(found[0].fanart, tree.root / pathed("Brazil (1985)") / "fanart.jpg");
}

TRIAL("Shelf: a season poster lies where the layout says") {
    const Tree tree;

    tree.file(pathed("Show (2001)") / "Season 02" / "Show S02E01.mkv");
    tree.file(pathed("Show (2001)") / "Season 02" / "poster.jpg");
    tree.file(pathed("Show (2001)") / "Season02.jpg");
    tree.file(pathed("Show (2001)") / "season02-poster.jpg");

    const stdfs::path show = tree.root / pathed("Show (2001)");

    const auto poster = [&](Layout layout) {
        const std::vector<Item> found = scanned(show, tree.shelf(layout), {});

        SAME(found.size(), std::size_t{1});
        SAME(found.front().card.identity.kind, Kind::season);

        return found.front().poster;
    };

    SAME(poster(Layout::jellyfin), show / "Season 02" / "poster.jpg");
    SAME(poster(Layout::plex), show / "Season02.jpg");
    SAME(poster(Layout::kodi), show / "season02-poster.jpg");

    // Season zero: in Plex and Kodi the poster goes under one name, `season-specials-poster`, not
    // under a number.
    const Tree other;

    other.file(pathed("Show (2001)") / "Specials" / "Show S00E01.mkv");
    other.file(pathed("Show (2001)") / "Specials" / "poster.jpg");
    other.file(pathed("Show (2001)") / "season-specials-poster.jpg");

    const stdfs::path zero = other.root / pathed("Show (2001)");

    const auto special = [&](Layout layout) {
        const std::vector<Item> found = scanned(zero, other.shelf(layout), {});

        SAME(found.size(), std::size_t{1});
        SAME(found.front().card.identity.number, 0);

        return found.front().poster;
    };

    SAME(special(Layout::jellyfin), zero / "Specials" / "poster.jpg");
    SAME(special(Layout::plex), zero / "season-specials-poster.jpg");
    SAME(special(Layout::kodi), zero / "season-specials-poster.jpg");
}

TRIAL("Shelf: a season scan gives episodes with the thumbnail beside the file") {
    const Tree tree;

    tree.file(pathed("Show (2001)") / "Season 02" / "Show S02E05 - Pilot.mkv");
    tree.file(pathed("Show (2001)") / "Season 02" / "Show S02E05 - Pilot-thumb.jpg");
    tree.file(pathed("Show (2001)") / "Season 02" / "Show S02E06.mkv");
    tree.file(pathed("Show (2001)") / "Season 02" / "Show S02E06.srt");

    const stdfs::path part = tree.root / pathed("Show (2001)") / "Season 02";
    const std::vector<Item> found = scanned(part, tree.shelf(), {});

    SAME(found.size(), std::size_t{2});
    SAME(found[0].card.identity.number, 5);
    SAME(found[0].thumb, part / "Show S02E05 - Pilot-thumb.jpg");
    SAME(found[1].card.identity.number, 6);
    OUGHT(found[1].thumb.empty());
    OUGHT(found[1].card.identity.title.empty());
}

// A container's weight is all the regular files in its folder, recursively: content, artwork, NFO,
// extras, hidden files too. Links are not counted and not followed: a link to a library next door
// would count someone else's content. The scan does not weigh containers; it leaves their size
// empty and gives a file its own size.
TRIAL("Shelf: a container's weight is all its files recursively, without links") {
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

    SAME(weight(tree.root / pathed("Show (2001-2004)")), std::uintmax_t{15});
    SAME(weight(tree.root / pathed("Show (2001-2004)") / "Season 01"), std::uintmax_t{9});
    SAME(weight(tree.root / "missing"), std::uintmax_t{0});

    const std::vector<Item> found = scanned(tree.root / pathed("Show (2001-2004)") / "Season 01", tree.shelf(), {});

    SAME(found.size(), std::size_t{1});
    SAME(found[0].size.value_or(0), std::uintmax_t{4});
}

TRIAL("Shelf: a music scan goes artist, album, tracks") {
    const Tree tree;
    const Library music = tree.shelf(Layout::jellyfin, Realm::music);

    tree.file(pathed("Band") / "Album (1999)" / "01 - One.flac", "1");
    tree.file(pathed("Band") / "Album (1999)" / "02 - Two.flac", "22");
    tree.file(pathed("Band") / "Album (1999)" / "folder.jpg");
    tree.file(pathed("Band") / "Album (1999)" / "notes.txt");

    OUGHT(scanned(tree.root, music, {}).empty());

    const std::vector<Item> albums = scanned(tree.root / "Band", music, {});

    SAME(albums.size(), std::size_t{1});
    OUGHT(albums.front().card.identity == album());
    OUGHT(!albums.front().size);
    SAME(weight(albums.front().path), std::uintmax_t{5});
    SAME(albums.front().poster, tree.root / "Band" / pathed("Album (1999)") / "folder.jpg");

    tree.file(pathed("Band") / "Album (1999)" / "cover.jpg");

    SAME(scanned(tree.root / "Band", music, {}).front().poster,
         tree.root / "Band" / pathed("Album (1999)") / "cover.jpg");

    const std::vector<Item> tracks = scanned(albums.front().path, music, {});

    SAME(tracks.size(), std::size_t{2});
    SAME(tracks[0].card.identity.title, std::string{"One"});
    SAME(tracks[0].content, tracks[0].path);
    OUGHT(albums.front().content.empty());
    SAME(tracks[1].card.identity.number, 2);
    OUGHT(*tracks[1].card.identity.parent == album());
}

TRIAL("Shelf: a book scan goes author, cycle, volumes") {
    const Tree tree;
    const Library books = tree.shelf(Layout::jellyfin, Realm::book);

    tree.file(pathed("Herbert") / "Dune (1965).epub");
    tree.file(pathed("Herbert") / "Dune (1965-1985)" / "02 - Dune Messiah.epub");
    tree.file(pathed("Herbert") / "Dune (1965-1985)" / "03 - Children of Dune.epub");

    OUGHT(scanned(tree.root, books, {}).empty());

    const std::vector<Item> shelved = scanned(tree.root / "Herbert", books, {});

    SAME(shelved.size(), std::size_t{2});
    OUGHT(shelved[0].card.identity == book());
    OUGHT(shelved[1].card.identity == cycle());

    const std::vector<Item> tomes = scanned(shelved[1].path, books, {});

    SAME(tomes.size(), std::size_t{2});
    OUGHT(tomes[0].card.identity == volume());
    SAME(tomes[1].card.identity.number, 3);
}

// --- List of shelves --------------------------------------------------------------------------

TRIAL("Shelf: names of realms and layouts go both ways") {
    SAME(name_of(Realm::film), std::string_view{"film"});
    SAME(name_of(Realm::music), std::string_view{"music"});
    SAME(name_of(Realm::book), std::string_view{"book"});
    SAME(realm("music"), std::optional{Realm::music});
    SAME(realm("book"), std::optional{Realm::book});
    OUGHT(!realm("Music").has_value());
    OUGHT(!realm("").has_value());
    SAME(layout("kodi"), std::optional{Layout::kodi});
    SAME(layout("neutral"), std::optional{Layout::neutral});
    OUGHT(!layout("xbmc").has_value());

    // The realms in the order of the library window: all three, each coming back from its name.
    const std::span<const Realm> all = realms();

    SAME(all.size(), std::size_t{3});
    SAME(all[0], Realm::film);
    SAME(all[1], Realm::music);
    SAME(all[2], Realm::book);
}

// The shelf a path lies on: a root itself lies on its own shelf; with nested roots the deeper one
// wins; outside all of them, nothing.
TRIAL("Shelf: library finds the shelf of a path, deeper before shallower") {
    const std::vector<Library> shelves{
        {pathed("/media"), Layout::kodi, Realm::film},
        {pathed("/media/music"), Layout::neutral, Realm::music},
        {pathed("/books/"), Layout::jellyfin, Realm::book},
    };

    SAME(library(pathed("/media/films/Heat (1995)"), shelves)->realm, Realm::film);
    SAME(library(pathed("/media/music/Band/Album (1999)"), shelves)->realm, Realm::music);
    SAME(library(pathed("/media/music"), shelves)->realm, Realm::music);
    SAME(library(pathed("/media"), shelves)->realm, Realm::film);
    SAME(library(pathed("/media/./films/../music/x"), shelves)->realm, Realm::music);
    SAME(library(pathed("/books/Herbert"), shelves)->realm, Realm::book);
    OUGHT(!library(pathed("/mediafilms"), shelves).has_value());
    OUGHT(!library(pathed("/home/x"), shelves).has_value());
    OUGHT(!library(pathed("/"), shelves).has_value());
    OUGHT(!library(pathed("/media"), {}).has_value());
}

// --- Scan with NFO and recognition ------------------------------------------------------------

namespace {

// The XML codec of the pugixml adapter.
twa::codecs::Xml coded() {
    return twa::codecs::Xml{talcite::adapters::pugixml::codec()};
}

constexpr const char* heated =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<!--created on 2026-01-01 - Twilight Archivist for jellyfin-->\n"
    "<movie><title>Gorączka</title><year>1995</year><plot>Miasto.</plot></movie>\n";

}

// The description from the NFO is laid over what came from the name: the title and the whole
// description; the kind stays from the name. A broken NFO does not count and does not upset the
// scan; without a codec the scan is as before.
TRIAL("Shelf: the scan reads the NFO beside an item and skips a broken one") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv", "12345");
    tree.file(pathed("Heat (1995)") / "Heat (1995).nfo", heated);
    tree.file(pathed("Alien (1979).mkv"), "123");
    tree.file(pathed("Alien (1979).nfo"), "<movie><title>Obcy</title></movie>");
    tree.file(pathed("Rocky (1976).mkv"), "1");
    tree.file(pathed("Rocky (1976).nfo"), "this is not xml <");

    const std::vector<Item> found = scanned(tree.root, on, coded());

    SAME(found.size(), std::size_t{3});
    SAME(found[0].card.identity.title, std::string{"Obcy"});
    SAME(found[1].card.identity.title, std::string{"Gorączka"});
    SAME(found[1].card.identity.kind, Kind::movie);
    OUGHT(found[1].card.description.has(Trait::plot));
    SAME(found[2].card.identity.title, std::string{"Rocky"});

    const std::vector<Item> plain = scanned(tree.root, on, {});

    SAME(plain[1].card.identity.title, std::string{"Heat"});
    OUGHT(!plain[1].card.description.has(Trait::plot));
}

// A scan with the library's memory: an NFO whose size and date are the same as when it was noted
// comes from the memory, not from the disk (here the memory says something else than the file, to
// tell them apart); a changed one is read from the disk. Every NFO the scan used comes back noted,
// under the folder scanned.
TRIAL("Shelf: a scan takes an unchanged NFO from the memory and reads a changed one from the disk") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv", "12345");
    const stdfs::path nfo = tree.file(pathed("Heat (1995)") / "Heat (1995).nfo", heated);
    tree.file(pathed("Alien (1979).mkv"), "123");

    const std::vector<talcite::fs::Entry> listed = talcite::fs::list(tree.root).get();

    const Scanned first = scanned(tree.root, listed, listed, on, coded(), Recall{});

    SAME(first.items.size(), std::size_t{2});
    SAME(first.items[1].card.identity.title, std::string{"Gorączka"});
    SAME(first.notes.size(), std::size_t{1});

    const stdfs::path relative = relative_to(tree.root, nfo);

    OUGHT(first.notes.contains(relative));
    SAME(first.notes.at(relative).folder, relative_to(tree.root, tree.root));
    SAME(first.notes.at(relative).size, static_cast<std::uintmax_t>(std::string_view{heated}.size()));

    Recall kept;

    kept.notes = first.notes;
    kept.notes.at(relative).bytes = talcite::bytes("<movie><title>Z pamięci</title></movie>");

    const Scanned second = scanned(tree.root, listed, listed, on, coded(), kept);

    SAME(second.items[1].card.identity.title, std::string{"Z pamięci"});
    SAME(second.notes.at(relative).bytes, kept.notes.at(relative).bytes);

    tree.file(pathed("Heat (1995)") / "Heat (1995).nfo", "<movie><title>Z dysku</title></movie>");

    const Scanned third = scanned(tree.root, listed, listed, on, coded(), kept);

    SAME(third.items[1].card.identity.title, std::string{"Z dysku"});
    SAME(third.notes.at(relative).bytes, talcite::bytes("<movie><title>Z dysku</title></movie>"));
}

// The recognition the plan makes reads the NFO through the library's memory, when the readers carry
// it: an NFO the memory knows unchanged is not read again, a series' tvshow.nfo neither.
TRIAL("Shelf: a recognition with the memory takes an unchanged NFO from it") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv", "12345");
    const stdfs::path nfo = tree.file(pathed("Heat (1995)") / "Heat (1995).nfo", heated);

    twa::codecs::Readers readers{coded()};

    SAME(recognition(tree.root / pathed("Heat (1995)"), on, readers)->identity.title, std::string{"Gorączka"});

    std::error_code why;

    auto kept = std::make_shared<Recall>();

    kept->notes[relative_to(tree.root, nfo)] =
        Noted{relative_to(tree.root, tree.root), stdfs::file_size(nfo, why),
              static_cast<std::int64_t>(stdfs::last_write_time(nfo, why).time_since_epoch().count()),
              talcite::bytes("<movie><title>Z pamięci</title><year>1995</year></movie>")};

    readers.recall = kept;

    SAME(recognition(tree.root / pathed("Heat (1995)"), on, readers)->identity.title, std::string{"Z pamięci"});
}

// On a disk that tells case apart, a picture spelled exactly as asked wins over one that differs
// only in case, and of those the first in byte order is taken, whatever order the system lists in.
// A disk that does not tell case apart cannot hold both, and the trial says nothing there.
TRIAL("Shelf: of pictures that differ only in case the exact name wins, then the first in byte order") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv", "12345");
    tree.file(pathed("Heat (1995)") / "Poster.jpg");
    tree.file(pathed("Heat (1995)") / "poster.jpg");
    tree.file(pathed("Heat (1995)") / "FANART.jpg");
    tree.file(pathed("Heat (1995)") / "Fanart.jpg");
    tree.file(pathed("Rocky (1976).mkv"), "1234");
    tree.file(pathed("Rocky (1976)-POSTER.jpg"));
    tree.file(pathed("Rocky (1976)-poster.jpg"));

    std::size_t count = 0;

    for (const auto& one : stdfs::directory_iterator{tree.root / pathed("Heat (1995)")}) {
        (void)one;

        ++count;
    }

    if (count < 5) return;

    const std::vector<Item> found = scanned(tree.root, on, coded());

    SAME(found.size(), std::size_t{2});
    SAME(found[0].poster, tree.root / pathed("Heat (1995)") / "poster.jpg");
    SAME(found[0].fanart, tree.root / pathed("Heat (1995)") / "FANART.jpg");
    SAME(found[1].poster, tree.root / pathed("Rocky (1976)-poster.jpg"));
}

// A portion of the listing is scanned on its own: only its items come, while the pictures and the
// NFO of a loose film are still found in the whole listing.
TRIAL("Shelf: a scan of a portion gives its items and finds what lies beside them in the whole listing") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv", "12345");
    tree.file(pathed("Rocky (1976).mkv"), "1234");
    tree.file(pathed("Rocky (1976)-poster.jpg"));
    tree.file(pathed("Rocky (1976).nfo"), "<movie><title>Rocky</title></movie>");

    const std::vector<talcite::fs::Entry> listed = talcite::fs::list(tree.root).get();

    std::vector<talcite::fs::Entry> these;

    for (const talcite::fs::Entry& one : listed)
        if (one.where.filename() == pathed("Rocky (1976).mkv")) these.push_back(one);

    const Scanned got = scanned(tree.root, listed, these, on, coded(), Recall{});

    SAME(got.items.size(), std::size_t{1});
    SAME(got.items[0].poster, tree.root / pathed("Rocky (1976)-poster.jpg"));
    SAME(got.items[0].nfo, tree.root / pathed("Rocky (1976).nfo"));
    SAME(got.notes.size(), std::size_t{1});
}

// Pictures and NFOs are found in the listing by name without regard to case, as the plan finds the
// companions of a film: on a disk that tells case apart, Poster.JPG is the poster all the same, and
// the path is the one the directory spells.
TRIAL("Shelf: the scan finds pictures and NFOs whatever the case of their names") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv", "12345");
    tree.file(pathed("Heat (1995)") / "Poster.JPG");
    tree.file(pathed("Heat (1995)") / "FANART.png");
    tree.file(pathed("Heat (1995)") / "MOVIE.NFO", heated);
    tree.file(pathed("Alien (1979).mkv"), "123");
    tree.file(pathed("ALIEN (1979).NFO"), "<movie><title>Obcy</title></movie>");
    tree.file(pathed("Show (2001)") / "Season 01" / "Show S01E01.mkv", "1");
    tree.file(pathed("Show (2001)") / "TVShow.nfo", "<tvshow><title>Serial</title></tvshow>");

    const std::vector<Item> found = scanned(tree.root, on, coded());

    SAME(found.size(), std::size_t{3});
    SAME(found[0].card.identity.title, std::string{"Obcy"});
    SAME(found[0].nfo, tree.root / pathed("ALIEN (1979).NFO"));
    SAME(found[1].poster, tree.root / pathed("Heat (1995)") / "Poster.JPG");
    SAME(found[1].fanart, tree.root / pathed("Heat (1995)") / "FANART.png");
    SAME(found[1].nfo, tree.root / pathed("Heat (1995)") / "MOVIE.NFO");
    SAME(found[1].card.identity.title, std::string{"Gorączka"});
    SAME(found[2].card.identity.kind, Kind::series);
    SAME(found[2].card.identity.title, std::string{"Serial"});
}

// Every item knows where its NFO is: the existing one when there is one, and otherwise the first
// candidate, where the card window will create it. A kind without NFO (a track) has no place at
// all.
TRIAL("Shelf: the scan gives the NFO place, existing or the first candidate") {
    const Tree tree;
    const Library on = tree.shelf();

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv", "12345");
    tree.file(pathed("Heat (1995)") / "movie.nfo", heated);
    tree.file(pathed("Alien (1979)") / "Alien (1979).mkv", "123");
    tree.file(pathed("Rocky (1976).mkv"), "1");
    tree.file(pathed("Show (2001)") / "Season 01" / "Show S01E01.mkv", "1");

    const std::vector<Item> found = scanned(tree.root, on, coded());

    SAME(found.size(), std::size_t{4});
    SAME(found[0].nfo, tree.root / pathed("Alien (1979)") / "Alien (1979).nfo");
    SAME(found[1].nfo, tree.root / pathed("Heat (1995)") / "movie.nfo");
    SAME(found[2].nfo, tree.root / pathed("Rocky (1976).nfo"));
    SAME(found[3].nfo, tree.root / pathed("Show (2001)") / "tvshow.nfo");

    const std::vector<Item> plain = scanned(tree.root, on, {});

    SAME(plain[1].nfo, tree.root / pathed("Heat (1995)") / "movie.nfo");

    const Tree music;
    Library tuned = music.shelf();

    tuned.realm = Realm::music;

    music.file(pathed("Band") / "Album (1999)" / "01 - Song.mp3", "1");

    const std::vector<Item> albums = scanned(music.root / "Band", tuned, coded());
    const std::vector<Item> tracks = scanned(music.root / "Band" / "Album (1999)", tuned, coded());

    SAME(albums.size(), std::size_t{1});
    SAME(albums[0].nfo, music.root / "Band" / "Album (1999)" / "album.nfo");
    SAME(tracks.size(), std::size_t{1});
    OUGHT(tracks[0].nfo.empty());
}

// Only layouts that keep a season's things in its own folder (Jellyfin, Emby, neutral) have a
// season NFO. Kodi and Plex have none: the scan then gives no place, and the card has saving
// turned off, rather than offering season.nfo and failing with an internal exception on save.
TRIAL("Shelf: a season has an NFO place only in layouts with a season NFO") {
    for (const Layout layout : {Layout::jellyfin, Layout::emby, Layout::neutral, Layout::kodi, Layout::plex}) {
        const Tree tree;
        const Library on = tree.shelf(layout);

        tree.file(pathed("Show (2001)") / "Season 01" / "Show S01E01.mkv", "1");

        const std::vector<Item> seasons = scanned(tree.root / pathed("Show (2001)"), on, coded());

        SAME(seasons.size(), std::size_t{1});
        SAME(seasons[0].card.identity.kind, Kind::season);

        const bool own = layout == Layout::jellyfin || layout == Layout::emby || layout == Layout::neutral;

        if (own) SAME(seasons[0].nfo, tree.root / pathed("Show (2001)") / "Season 01" / "season.nfo");
        else OUGHT(seasons[0].nfo.empty());
    }
}

// Inspection: the realm from the media, the layout from the signatures in NFO files, the counts
// from the folders. Without NFO the layout is empty; without media the realm is empty; without a
// codec NFO files do not count.
TRIAL("Shelf: inspected guesses the realm and layout, counting folders with NFO") {
    const Tree tree;

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv");
    tree.file(pathed("Heat (1995)") / "Heat (1995).nfo", heated);
    tree.file(pathed("Alien (1979)") / "Alien (1979).mkv");
    tree.file(pathed("Rocky (1976)") / "Rocky (1976).mkv");
    tree.file(pathed("Rocky (1976)") / "movie.nfo", "<movie><title>Rocky</title></movie>");
    tree.file(pathed("readme.txt"));

    const Inspection made = inspected(tree.root, coded());

    OUGHT(made.realm.has_value());
    SAME(*made.realm, Realm::film);
    OUGHT(made.layout.has_value());
    SAME(*made.layout, Layout::jellyfin);
    SAME(made.folders, std::size_t{3});
    SAME(made.described, std::size_t{2});

    const Inspection blind = inspected(tree.root, {});

    SAME(*blind.realm, Realm::film);
    OUGHT(!blind.layout.has_value());
    SAME(blind.described, std::size_t{0});

    const Tree empty;

    empty.file(pathed("notes") / "a.txt");

    const Inspection nothing = inspected(empty.root, coded());

    OUGHT(!nothing.realm.has_value());
    OUGHT(!nothing.layout.has_value());

    const Tree music;

    music.file(pathed("Band") / "Album (2001)" / "01 - One.flac");
    music.file(pathed("Band") / "Album (2001)" / "02 - Two.flac");

    SAME(*inspected(music.root, coded()).realm, Realm::music);
}

// No `.twa` is walked, neither the folder's own nor one lying deeper, so the trash and the memories
// of a library do not sway the guess; a library met below the folder is named (`below`, the first
// one met), for the New library window to warn about.
TRIAL("Shelf: inspected names a library lying below and walks no .twa") {
    const Tree tree;

    tree.file(pathed("Heat (1995)") / "Heat (1995).mkv");
    tree.file(pathed("Muzyka") / ".twa" / "library.json", "{}");
    tree.file(pathed("Muzyka") / ".twa" / "trash" / "1" / "a.flac");
    tree.file(pathed("Muzyka") / ".twa" / "trash" / "1" / "b.flac");
    tree.file(pathed(".twa") / "trash" / "c.flac");
    tree.file(pathed(".twa") / "trash" / "d.flac");

    const Inspection made = inspected(tree.root, coded());

    OUGHT(made.realm.has_value());
    SAME(*made.realm, Realm::film);
    OUGHT(made.below == std::optional{tree.root / pathed("Muzyka")});
    SAME(made.folders, std::size_t{2});

    const Tree plain;

    plain.file(pathed("Heat (1995)") / "Heat (1995).mkv");

    OUGHT(!inspected(plain.root, coded()).below.has_value());
}

// What the shelf does not see is not counted: a NAS snapshot with copies of films, a recycle bin
// and hidden folders sway neither the realm nor the counts, as they never reach the library's scan.
TRIAL("Shelf: inspected counts nothing the shelf does not see") {
    const Tree tree;

    tree.file(pathed("Band") / "Album (2001)" / "01 - One.flac");
    tree.file(pathed("Band") / "Album (2001)" / "02 - Two.flac");
    tree.file(pathed("#snapshot") / "Heat (1995)" / "Heat (1995).mkv");
    tree.file(pathed("#snapshot") / "Alien (1979)" / "Alien (1979).mkv");
    tree.file(pathed("#snapshot") / "Rocky (1976)" / "Rocky (1976).mkv");
    tree.file(pathed("@eaDir") / "Heat.mkv");
    tree.file(pathed(".kopia") / "Heat.mkv");
    tree.file(pathed("Band") / "#recycle" / "Heat.mkv");
    tree.file(pathed("Band") / "#recycle" / "Alien.mkv");
    tree.file(pathed(".film.mkv"));
    tree.file(pathed(".film2.mkv"));
    tree.file(pathed(".film3.mkv"));

    const Inspection made = inspected(tree.root, coded());

    OUGHT(made.realm.has_value());
    SAME(*made.realm, Realm::music);
    SAME(made.folders, std::size_t{1});
}

// --- Scan with a listing of the level -----------------------------------------------------------

namespace {

// A listing of the level as the panel has it: from `talcite::fs::list`, through the pool and the
// loop.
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
                                      .recover([&over](const std::exception&) { over = true; });

    (void)awaited(loop, [&over] { return over; });

    return made;
}

// Checks that two scans give the same items, field by field.
void agreed(const std::vector<Item>& left, const std::vector<Item>& right) {
    SAME(left.size(), right.size());

    for (std::size_t at = 0; at < left.size() && at < right.size(); ++at) {
        OUGHT(left[at].card == right[at].card);
        SAME(left[at].path, right[at].path);
        SAME(left[at].content, right[at].content);
        SAME(left[at].size.has_value(), right[at].size.has_value());
        SAME(left[at].size.value_or(0), right[at].size.value_or(0));
        SAME(left[at].added.time_since_epoch().count(), right[at].added.time_since_epoch().count());
        SAME(left[at].poster, right[at].poster);
        SAME(left[at].fanart, right[at].fanart);
        SAME(left[at].thumb, right[at].thumb);
        SAME(left[at].nfo, right[at].nfo);
    }
}

}

// A scan with the panel's listing answers the same as a scan that reads by itself, on every level
// of every realm: films in folders with extras and without video, loose films with artwork and
// NFO, a series, a season with thumbnails, hidden and foreign files and links (skipped), music and
// books. The panel's listing comes from talcite and the scan's own from `std::filesystem`, so the
// agreement of both routes on kind, size and date is checked here too.
TRIAL("Shelf: a scan with the panel's listing gives the same as a scan reading by itself") {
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

        OUGHT(!own.empty());

        agreed(own, scanned(folder, listed(folder), on, coded()));
    }

    SAME(scanned(tree.root, listed(tree.root), on, coded()).size(), std::size_t{5});

    const Tree music;
    const Library tuned = music.shelf(Layout::jellyfin, Realm::music);

    music.file(pathed("Band") / "Album (1999)" / "01 - Song.flac", "12");
    music.file(pathed("Band") / "Album (1999)" / "cover.jpg");

    for (const stdfs::path& folder : {music.root / "Band", music.root / "Band" / pathed("Album (1999)")}) {
        const std::vector<Item> own = scanned(folder, tuned, coded());

        OUGHT(!own.empty());

        agreed(own, scanned(folder, listed(folder), tuned, coded()));
    }

    const Tree books;
    const Library read = books.shelf(Layout::jellyfin, Realm::book);

    books.file(pathed("Herbert") / "Dune (1965-1985)" / "02 - Dune Messiah.epub", "1");
    books.file(pathed("Herbert") / "Children (1976).epub", "12");

    for (const stdfs::path& folder : {books.root / "Herbert", books.root / "Herbert" / pathed("Dune (1965-1985)")}) {
        const std::vector<Item> own = scanned(folder, read, coded());

        OUGHT(!own.empty());

        agreed(own, scanned(folder, listed(folder), read, coded()));
    }
}

// Kind, size and date come from the listing, not from the disk: a scan with a listing does not ask
// for them a second time. A listing altered in memory therefore shows in the result: the file's
// size and date are those of the listing, and a link and an entry that could not be queried drop
// out. The date of a film in a folder still comes from the video, not from the folder.
TRIAL("Shelf: a scan with a listing takes kind, size and date from the listing") {
    const Tree tree;
    const Library on = tree.shelf();

    const stdfs::path alien = tree.file(pathed("Alien (1979).mkv"), "123");
    const stdfs::path heat = tree.file(pathed("Heat (1995).mkv"), "12345");
    const stdfs::path zodiac = tree.file(pathed("Zodiac (2007).mkv"), "1");
    const stdfs::path rocky = tree.file(pathed("Rocky (1976)") / "Rocky (1976).mkv", "1");

    std::vector<talcite::fs::Entry> made = listed(tree.root);

    SAME(made.size(), std::size_t{4});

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

    SAME(found.size(), std::size_t{2});

    SAME(found[0].path, alien);
    SAME(found[0].size.value_or(0), std::uintmax_t{42});
    SAME(found[0].added.time_since_epoch().count(), std::chrono::seconds::rep{1000});

    SAME(found[1].path, rocky.parent_path());
    SAME(found[1].content, rocky);
    OUGHT(found[1].added.time_since_epoch().count() > 2000);
}
