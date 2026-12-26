#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/elevation.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "codepages.hpp"
#include "decisions.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "founding.hpp"
#include "library.hpp"
#include "evidence.hpp"
#include "shelving.hpp"
#include "music.hpp"
#include "options.hpp"
#include "said.hpp"
#include "suggestions.hpp"
#include "screen.hpp"

// A library: library.json written and read back, the old twa's and a broken one told apart; the
// founding of `.twa` with the markers that keep the media servers out and library.json last, the
// old `.twa` set aside and a library within a library refused; what a folder holds guessed; the
// names of films and episodes as the servers lay them out; the card that founds a library on
// Alt+B and the part of the options that changes it.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Path;
using tal::testing::Scene;
using twa::Census;
using twa::Found;
using twa::FoundingCard;
using twa::FoundingView;
using twa::Holding;
using twa::Library;
using twa::Named;
using twa::Server;
using twa::Shelf;
using twa::trial::Desk;
using twa::trial::button_said;
using twa::trial::spot_of;

// A disk in memory that keeps the names of the files written, in order, and refuses to write
// the file named `refused`.
class Kept : public tal::fs::Memory {
public:
    // Keeps the name of `file` and writes it, or refuses it.
    [[nodiscard]] tal::Task<void> write(const Path& file, tal::Bytes what, tal::fs::Writing how = {}) override {
        written.emplace_back(file.name());

        return write_or_refuse(file, std::move(what), how, file.name() == refused);
    }

    std::vector<std::string> written;
    std::string refused;

private:
    // Writes `what` as `file`, or refuses it with `refusing`.
    tal::Task<void> write_or_refuse(Path file, tal::Bytes what, tal::fs::Writing how, bool refusing) {
        if (refusing) throw tal::Trouble{tal::Kind::denied, "refused", file.text()};

        tal::Task<void> writing = tal::fs::Memory::write(file, std::move(what), how);

        co_await std::move(writing);
    }
};

// The text of `file` in `files`, or nothing when there is no such file.
std::optional<std::string> text_at(Desk& desk, tal::fs::Files& files, std::string_view file) {
    const std::optional<tal::Bytes> got = tal::wait(desk.loop, files.read(Path{std::string{file}}));

    if (!got) return std::nullopt;

    return tal::text::of(*got);
}

// What `.twa` at `root` of the memory of `desk` says.
Shelf shelf_in(Desk& desk, std::string_view root) { return tal::wait(desk.loop, twa::shelf_at(tal::Port<tal::fs::Files>{desk.memory}, Path{std::string{root}})); }

// A screen over the disk of `desk` (else over `files`), home at /home, shown on `scene` with the
// focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::shared_ptr<tal::fs::Files> files = nullptr) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(files != nullptr ? tal::Port<tal::fs::Files>{files} : tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The card of the active pane.
    [[nodiscard]] twa::Card* card() const { return screen->workspace().active()->card(); }

    // The folder card of the active pane.
    [[nodiscard]] twa::FolderCard& folder() const { return dynamic_cast<twa::FolderCard&>(*card()); }

    // The founding card of the active pane, or none.
    [[nodiscard]] FoundingCard* founding() const { return dynamic_cast<FoundingCard*>(card()); }

    // The view of the founding card of the active pane.
    [[nodiscard]] FoundingView& founding_view() const { return dynamic_cast<FoundingView&>(*screen->workspace().active()->view()); }

    // The window on top of the screen, or none.
    [[nodiscard]] tal::Window* top() const { return dynamic_cast<tal::Window*>(layers->top()); }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
};

// Settles the loop of `desk` and then the scene.
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
}

// The text of the row `row` of the choices `choices`.
std::string choice(const twa::LibraryChoices& choices, std::size_t row) { return choices.list().model().entry(row, 0).text; }

// A desk with a library of films not founded yet at /home/Filmy: a film named as released, one
// named as Jellyfin names it with its NFO, an episode of a series and a poster.
void stock_films(Desk& desk) {
    desk.make_folder("/home/Filmy/Heat (1995)");
    desk.write_file("/home/Filmy/Heat (1995)/Heat.1995.1080p.BluRay.x264.mkv", "");
    desk.make_folder("/home/Filmy/Dług (1999)");
    desk.write_file("/home/Filmy/Dług (1999)/Dług (1999).mp4", "");
    desk.write_file("/home/Filmy/Dług (1999)/Dług (1999).nfo", "");
    desk.write_file("/home/Filmy/Dług (1999)/poster.jpg", "");
    desk.make_folder("/home/Filmy/07 zgłoś się (1976-1987)/Season 01");
    desk.write_file("/home/Filmy/07 zgłoś się (1976-1987)/Season 01/07 zgłoś się S01E01 - Major opóźnia akcję.mp4", "");
}

}

namespace twa {

// `one` for the trials that differ: its title, years, season, episode and the episode's title.
std::ostream& operator<<(std::ostream& into, const Named& one) {
    const auto number = [](std::optional<int> given) { return given ? std::to_string(*given) : std::string{"-"}; };

    return into << one.title << " | " << number(one.year) << "-" << number(one.last_year) << " | S" << number(one.season) << "E" << number(one.episode) << " | " << one.episode_title << " | part " << number(one.part);
}

}

// library.json: its version first, then what it holds, its server, NFO and "certain", read back
// as it was for every choice. No version, or one before this twa's, is the old twa's; a newer one,
// a text that is not JSON or not an object, and a field missing or unknown are broken, with why
// and where.
TRIAL("Library: library.json written and read back, the old and the broken told apart") {
    for (const Holding holding : {Holding::films, Holding::music, Holding::memories})
        for (const Server server : {Server::jellyfin, Server::plex, Server::kodi})
            for (const bool nfo : {false, true})
                for (const bool certain : {false, true}) {
                    const Library one{holding, server, nfo, certain};
                    const Shelf read = twa::read_shelf(twa::written(one));

                    OUGHT(read.found == Found::library);
                    OUGHT(read.library == one);
                    SAME(read.trouble, std::string{});
                }

    Library tagging{Holding::music, Server::kodi, false, true};

    tagging.retag = true;
    tagging.choosing = 90;
    OUGHT(twa::read_shelf(twa::written(tagging)).library == tagging);

    for (const twa::Titling titling : {twa::Titling::original_latin, twa::Titling::own, twa::Titling::original}) {
        Library titled{Holding::films, Server::plex, true, true};

        titled.titling = titling;
        OUGHT(twa::read_shelf(twa::written(titled)).library == titled);
    }

    SAME(twa::read_shelf(R"({"version": 2, "kind": "films", "server": "plex", "nfo": true, "certain": true})").library.titling, twa::Titling::original_latin);
    SAME(twa::read_shelf(R"({"version": 2, "kind": "films", "server": "plex", "nfo": true, "certain": true, "titling": "polish"})").trouble,
         twa::said::library::broken(twa::said::library::field("titling") + twa::said::library::place("1", "92")));
    SAME(twa::read_shelf(R"({"version": 2, "kind": "films", "server": "plex", "nfo": true, "certain": true, "choosing": 75})").trouble,
         twa::said::library::broken(twa::said::library::field("choosing") + twa::said::library::place("1", "93")));
    SAME(twa::read_shelf(R"({"version": 2, "kind": "films", "server": "plex", "nfo": true, "certain": true, "retag": 1})").trouble,
         twa::said::library::broken(twa::said::library::field("retag") + twa::said::library::place("1", "90")));

    for (const twa::MemoryLayout layout : {twa::MemoryLayout::days, twa::MemoryLayout::months, twa::MemoryLayout::events, twa::MemoryLayout::kept})
        for (const bool dated : {false, true}) {
            Library memories{Holding::memories};

            memories.layout = layout;
            memories.dated_names = dated;
            memories.write_dates = !dated;
            OUGHT(twa::read_shelf(twa::written(memories)).library == memories);
        }

    const Library bare = twa::read_shelf(R"({"version": 2, "kind": "memories", "server": "jellyfin", "nfo": false, "certain": false})").library;

    OUGHT(bare.holding == Holding::memories && bare.layout == twa::MemoryLayout::days && bare.dated_names);
    SAME(twa::read_shelf(R"({"version": 2, "kind": "memories", "server": "plex", "nfo": true, "certain": true, "layout": "weeks"})").trouble,
         twa::said::library::broken(twa::said::library::field("layout") + twa::said::library::place("1", "94")));
    SAME(twa::read_shelf(R"({"version": 2, "kind": "memories", "server": "plex", "nfo": true, "certain": true, "dated_names": "yes"})").trouble,
         twa::said::library::broken(twa::said::library::field("dated_names") + twa::said::library::place("1", "99")));

    const std::string text = twa::written(Library{Holding::music, Server::kodi, false, true});

    OUGHT(text.find(R"("version": 2)") < text.find(R"("kind": "music")"));
    OUGHT(text.find(R"("server": "kodi")") != std::string::npos);
    OUGHT(text.ends_with("}\n"));

    for (const std::string_view old : {R"({"realm": "films"})", R"({"version": 1, "realm": "films", "layout": "jellyfin"})", R"({"version": "2"})"}) {
        const Shelf read = twa::read_shelf(old);

        OUGHT(read.found == Found::old);
        SAME(read.trouble, std::string{});
    }

    const Shelf newer = twa::read_shelf(R"({"version": 3, "kind": "films"})");

    OUGHT(newer.found == Found::broken);
    SAME(newer.trouble, twa::said::library::broken(twa::said::library::newer("3")));
    OUGHT(twa::read_shelf("{\"version\": 2,").found == Found::broken);
    SAME(twa::read_shelf("[2]").trouble, twa::said::library::broken(twa::said::library::not_object()));

    const Shelf server = twa::read_shelf("{\n  \"version\": 2,\n  \"kind\": \"films\",\n  \"server\": \"emby\",\n  \"nfo\": true,\n  \"certain\": false\n}");

    OUGHT(server.found == Found::broken);
    SAME(server.trouble, twa::said::library::broken(twa::said::library::field("server") + twa::said::library::place("4", "13")));

    const Shelf missing = twa::read_shelf(R"({"version": 2, "kind": "films", "server": "plex", "nfo": true})");

    SAME(missing.trouble, twa::said::library::broken(twa::said::library::field("certain")));
    SAME(twa::read_shelf(R"({"version": 2, "kind": "films", "server": "plex", "certain": true})").trouble, twa::said::library::broken(twa::said::library::field("nfo")));
    SAME(twa::read_shelf(R"({"version": 2, "kind": "both", "server": "plex", "nfo": true, "certain": true})").trouble,
         twa::said::library::broken(twa::said::library::field("kind") + twa::said::library::place("1", "24")));
    SAME(twa::read_shelf(R"({"version": 2, "kind": "films", "nfo": true, "certain": true})").trouble, twa::said::library::broken(twa::said::library::field("server")));
    SAME(twa::read_shelf(R"({"version": 2, "kind": "films", "server": "plex", "nfo": 1, "certain": true})").trouble,
         twa::said::library::broken(twa::said::library::field("nfo") + twa::said::library::place("1", "58")));
}

// Asked for many files, the library of each is found by asking every folder on the way once.
TRIAL("Library: a finder asks a folder once") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.slow};

    tal::wait(desk.loop, twa::found_library(files, Path{"/Filmy"}, Library{Holding::films, Server::plex, true, false}));
    desk.slow->reads.clear();

    twa::ShelfFinder finder{files};

    for (int once = 0; once < 3; ++once) {
        OUGHT(tal::wait(desk.loop, finder.of(Path{"/Filmy/Heat (1995)"}))->first.same(Path{"/Filmy"}));
        OUGHT(tal::wait(desk.loop, finder.of(Path{"/Filmy/Obcy (1979)"}))->first.same(Path{"/Filmy"}));
        OUGHT(!tal::wait(desk.loop, finder.of(Path{"/Inne/A/B"})).has_value());
    }

    SAME(desk.slow->reads.size(), std::size_t{7});
}

// Founding: `.twa` with .plexignore and .embyignore keeping everything out, an empty .ignore and
// .nomedia, hidden on Windows, then library.json, last; the folder reads as a library after it, and
// the library above a folder is found from any depth in it. Founding again writes the choices anew.
// A write refused on the way leaves no library.json. A folder within a library is refused; one
// beside it is not.
TRIAL("Library: founded with the markers and library.json last, within a library refused") {
    Desk desk;
    auto kept = std::make_shared<Kept>();
    const tal::Port<tal::fs::Files> files{kept};
    const Library one{Holding::films, Server::plex, true, false};

    tal::wait(desk.loop, kept->make(Path{"/Filmy/Heat (1995)"}));
    tal::wait(desk.loop, twa::found_library(files, Path{"/Filmy"}, one));

    SAME(kept->written, (std::vector<std::string>{".plexignore", ".embyignore", ".ignore", ".nomedia", "library.json"}));
    SAME(text_at(desk, *kept, "/Filmy/.twa/.plexignore"), std::optional<std::string>{"*\n"});
    SAME(text_at(desk, *kept, "/Filmy/.twa/.embyignore"), std::optional<std::string>{"*\n"});
    SAME(text_at(desk, *kept, "/Filmy/.twa/.ignore"), std::optional<std::string>{""});
    SAME(text_at(desk, *kept, "/Filmy/.twa/.nomedia"), std::optional<std::string>{""});
    SAME(text_at(desk, *kept, "/Filmy/.twa/library.json"), std::optional<std::string>{twa::written(one)});

#ifdef _WIN32
    OUGHT(tal::wait(desk.loop, kept->look(Path{"/Filmy/.twa"})).value().attributes.hidden);
#endif

    const auto found = tal::wait(desk.loop, twa::shelf_of(files, Path{"/Filmy/Heat (1995)"}));

    OUGHT(found && found->first.same(Path{"/Filmy"}) && found->second.found == Found::library && found->second.library == one);
    OUGHT(!tal::wait(desk.loop, twa::shelf_of(files, Path{"/"})));

    const Library other{Holding::music, Server::kodi, false, true};

    tal::wait(desk.loop, twa::found_library(files, Path{"/Filmy"}, other));

    SAME(tal::wait(desk.loop, twa::shelf_at(files, Path{"/Filmy"})).library, other);

    try {
        tal::wait(desk.loop, twa::found_library(files, Path{"/Filmy/Heat (1995)"}, one));
        OUGHT(false);
    } catch (const tal::Trouble& why) {
        OUGHT(why.kind() == tal::Kind::exists);
        SAME(std::string{why.what()}, twa::said::library::within("/Filmy"));
    }

    OUGHT(!text_at(desk, *kept, "/Filmy/Heat (1995)/.twa/library.json"));

    tal::wait(desk.loop, kept->make(Path{"/Muzyka"}));
    kept->refused = ".nomedia";
    THREW(tal::wait(desk.loop, twa::found_library(files, Path{"/Muzyka"}, one)));
    OUGHT(!text_at(desk, *kept, "/Muzyka/.twa/library.json"));
    OUGHT(tal::wait(desk.loop, twa::shelf_at(files, Path{"/Muzyka"})).found == Found::none);

    kept->refused.clear();
    tal::wait(desk.loop, twa::found_library(files, Path{"/Muzyka"}, other));
    OUGHT(tal::wait(desk.loop, twa::shelf_at(files, Path{"/Muzyka"})).found == Found::library);
}

// The old `.twa` goes aside as `.twa-stara` with all it holds, and the next as `.twa-stara-2`;
// nothing is deleted. A library.json that cannot be read is broken with the reason; none, or no
// `.twa`, is no library.
TRIAL("Library: the old .twa set aside whole, an unreadable library.json broken") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    desk.make_folder("/Filmy/.twa/history");
    desk.write_file("/Filmy/.twa/library.json", R"({"version": 1, "realm": "films"})");
    desk.write_file("/Filmy/.twa/history/00000001.json", "{}");

    OUGHT(shelf_in(desk, "/Filmy").found == Found::old);
    SAME(tal::wait(desk.loop, twa::set_aside(files, Path{"/Filmy"})).text(), std::string{"/Filmy/.twa-stara"});
    SAME(text_at(desk, *desk.memory, "/Filmy/.twa-stara/history/00000001.json"), std::optional<std::string>{"{}"});
    OUGHT(shelf_in(desk, "/Filmy").found == Found::none);

    desk.make_folder("/Filmy/.twa");
    desk.write_file("/Filmy/.twa/library.json", "{}");

    SAME(tal::wait(desk.loop, twa::set_aside(files, Path{"/Filmy"})).text(), std::string{"/Filmy/.twa-stara-2"});
    SAME(text_at(desk, *desk.memory, "/Filmy/.twa-stara/library.json"), std::optional<std::string>{R"({"version": 1, "realm": "films"})"});
    SAME(text_at(desk, *desk.memory, "/Filmy/.twa-stara-2/library.json"), std::optional<std::string>{"{}"});

    desk.make_folder("/Puste/.twa");

    OUGHT(shelf_in(desk, "/Puste").found == Found::none);
    OUGHT(shelf_in(desk, "/Nigdzie").found == Found::none);

    desk.make_folder("/Zepsute/.twa/library.json");

    const Shelf broken = shelf_in(desk, "/Zepsute");

    OUGHT(broken.found == Found::broken);
    const std::string said = twa::said::library::broken({});

    OUGHT(broken.trouble.size() > said.size() && broken.trouble.starts_with(said));
}

// Films and sound by their endings, case aside; music is guessed where sound outnumbers films and
// is at least as much as the memories (photos, and videos whose names say when they were taken,
// which are no films), memories where they outnumber films.
TRIAL("Library: films and sound by their endings, what a folder holds guessed") {
    for (const std::string_view one : {"a.mkv", "a.MP4", "a.avi", "a.m4v", "a.ts", "a.webm"}) OUGHT(twa::video(one) && !twa::sound(one));
    for (const std::string_view one : {"a.mp3", "a.FLAC", "a.m4a", "a.opus", "a.wv"}) OUGHT(twa::sound(one) && !twa::video(one));
    for (const std::string_view one : {"a.nfo", "a.jpg", "mkv", "a.mkv.part", "a."}) OUGHT(!twa::sound(one) && !twa::video(one));

    OUGHT(twa::guessed(Census{}) == Holding::films);
    OUGHT(twa::guessed(Census{0, 2, 2, 0, {}}) == Holding::films);
    OUGHT(twa::guessed(Census{0, 2, 3, 0, {}}) == Holding::music);
    OUGHT(twa::guessed(Census{0, 3, 2, 0, {}}) == Holding::films);

    const auto counted = [](std::size_t videos, std::size_t sounds, std::size_t photos, std::size_t dated) {
        Census made{0, videos, sounds, 0, {}};

        made.photos = photos;
        made.dated = dated;

        return twa::guessed(made);
    };

    OUGHT(counted(0, 0, 5, 0) == Holding::memories);
    OUGHT(counted(3, 0, 2, 0) == Holding::films);
    OUGHT(counted(3, 0, 2, 2) == Holding::memories);
    OUGHT(counted(3, 0, 0, 3) == Holding::memories);
    OUGHT(counted(0, 4, 4, 0) == Holding::music);
    OUGHT(counted(0, 4, 5, 0) == Holding::memories);
    OUGHT(counted(1, 0, 1, 0) == Holding::films);
}

// The names: a release with its tags ("Heat.1995.1080p.BluRay", "[YTS]"), a title that is a year
// ("1917.2019"), a number that is no year a film can have (after this year, before 1888) kept in
// the title, a year in parentheses, the years a series ran, the year from the folder where the
// file has none, a part at the end; episodes as S01E05 or 1x05 with their titles after " - ", the
// series from the folder above "Season 01" or from their own. Where each server puts them: films
// alike, the series with the years it ran on Jellyfin and the year it began elsewhere, season 0 as
// Specials on Kodi. A title with a colon, a slash or what Windows refuses is made safe first.
TRIAL("Library: the names of films and episodes, laid out for each server") {
    SAME(twa::named(Path{"/F/x/Heat.1995.1080p.BluRay.x264.mkv"}, 2026), (Named{"Heat", 1995, {}, {}, {}, {}, {}}));
    SAME(twa::named(Path{"/F/x/1917.2019.2160p.mkv"}, 2026), (Named{"1917", 2019, {}, {}, {}, {}, {}}));
    SAME(twa::named(Path{"/F/x/Blade Runner 2049 2017 [YTS].mkv"}, 2026), (Named{"Blade Runner 2049", 2017, {}, {}, {}, {}, {}}));
    SAME(twa::named(Path{"/F/x/2001 A Space Odyssey (1968).mkv"}, 2026), (Named{"2001 A Space Odyssey", 1968, {}, {}, {}, {}, {}}));
    SAME(twa::named(Path{"/F/x/Blade.Runner.2049.2017.1080p.mkv"}, 2026), (Named{"Blade Runner 2049", 2017, {}, {}, {}, {}, {}}));
    SAME(twa::named(Path{"/F/x/Blade Runner 2049.mkv"}, 2026), (Named{"Blade Runner 2049", {}, {}, {}, {}, {}, {}}));
    SAME(twa::named(Path{"/F/x/Kosmos (2056).mkv"}, 2026), (Named{"Kosmos (2056)", {}, {}, {}, {}, {}, {}}));
    SAME(twa::named(Path{"/F/x/Kosmos (2056).mkv"}, 2056), (Named{"Kosmos", 2056, {}, {}, {}, {}, {}}));
    SAME(twa::named(Path{"/F/x/Wjazd pociągu 1896.mkv"}, 2026), (Named{"Wjazd pociągu", 1896, {}, {}, {}, {}, {}}));
    SAME(twa::named(Path{"/F/x/Liczby 1887.mkv"}, 2026), (Named{"Liczby 1887", {}, {}, {}, {}, {}, {}}));
    SAME(twa::named(Path{"/F/x/[YTS] Diuna (2021) [1080p].mkv"}, 2026), (Named{"Diuna", 2021, {}, {}, {}, {}, {}}));
    SAME(twa::named(Path{"/F/Dług (1999)/dlug.mp4"}, 2026), (Named{"Dług", 1999, {}, {}, {}, {}, {}}));
    SAME(twa::named(Path{"/F/x/Gorączka \t  Miasta  (1995).mkv"}, 2026), (Named{"Gorączka Miasta", 1995, {}, {}, {}, {}, {}}));
    SAME(twa::named(Path{"/F/Nowe/Rejs.mp4"}, 2026), (Named{"Rejs", {}, {}, {}, {}, {}, {}}));
    SAME(twa::named(Path{"/F/Potop (1974)/Potop (1974) - part2.mp4"}, 2026), (Named{"Potop", 1974, {}, {}, {}, {}, 2}));
    SAME(twa::named(Path{"/F/x/Potop.1974.CD1.avi"}, 2026), (Named{"Potop", 1974, {}, {}, {}, {}, 1}));
    SAME(twa::named(Path{"/F/x/Harry Potter and the Deathly Hallows - Part 1 (2010) - part1.mp4"}, 2026), (Named{"Harry Potter and the Deathly Hallows - Part 1", 2010, {}, {}, {}, {}, 1}));
    SAME(twa::named(Path{"/F/x/Harry Potter and the Deathly Hallows Part 2.mp4"}, 2026), (Named{"Harry Potter and the Deathly Hallows Part 2", {}, {}, {}, {}, {}, {}}));

    const Named first{"07 zgłoś się", 1976, 1987, 1, 1, "Major opóźnia akcję", {}};

    SAME(twa::named(Path{"/F/07 zgłoś się (1976-1987)/Season 01/07 zgłoś się S01E01 - Major opóźnia akcję.mp4"}, 2026), first);
    SAME(twa::named(Path{"/F/07 zgłoś się (1976–1987)/S01/07 zgłoś się 1x01 - Major opóźnia akcję.mp4"}, 2026), first);
    SAME(twa::named(Path{"/F/Poirot (1989)/Poirot s02e10.mkv"}, 2026), (Named{"Poirot", 1989, {}, 2, 10, {}, {}}));
    SAME(twa::named(Path{"/F/Seriale/Sherlock.2010.S01E01.mkv"}, 2026), (Named{"Sherlock", 2010, {}, 1, 1, {}, {}}));
    SAME(twa::named(Path{"/F/Poirot (1989)/Specials/Poirot S00E01.mkv"}, 2026), (Named{"Poirot", 1989, {}, 0, 1, {}, {}}));
    SAME(twa::named(Path{"/F/Poirot (1989)/Season 01/Poirot S01E01 - The Clapham Cook - part2.mkv"}, 2026), (Named{"Poirot", 1989, {}, 1, 1, "The Clapham Cook", 2}));

    for (const Server server : {Server::jellyfin, Server::plex, Server::kodi}) {
        SAME(twa::placed(Named{"Heat", 1995, {}, {}, {}, {}, {}}, server, "mkv"), std::string{"Heat (1995)/Heat (1995).mkv"});
        SAME(twa::placed(Named{"Rejs", {}, {}, {}, {}, {}, {}}, server, "mp4"), std::string{"Rejs/Rejs.mp4"});
        SAME(twa::placed(Named{"Potop", 1974, {}, {}, {}, {}, 2}, server, "mp4"), std::string{"Potop (1974)/Potop (1974) - part2.mp4"});
    }

    SAME(twa::placed(first, Server::jellyfin, "mp4"), std::string{"07 zgłoś się (1976-1987)/Season 01/07 zgłoś się S01E01 - Major opóźnia akcję.mp4"});
    SAME(twa::placed(first, Server::plex, "mp4"), std::string{"07 zgłoś się (1976)/Season 01/07 zgłoś się S01E01 - Major opóźnia akcję.mp4"});
    SAME(twa::placed(first, Server::kodi, "mp4"), std::string{"07 zgłoś się (1976)/Season 01/07 zgłoś się S01E01 - Major opóźnia akcję.mp4"});

    const Named special{"Poirot", 1989, {}, 0, 1, {}, {}};

    SAME(twa::placed(special, Server::kodi, "mkv"), std::string{"Poirot (1989)/Specials/Poirot S00E01.mkv"});
    SAME(twa::placed(special, Server::jellyfin, "mkv"), std::string{"Poirot (1989)/Season 00/Poirot S00E01.mkv"});
    SAME(twa::placed(Named{"Poirot", {}, {}, 12, 105, {}, {}}, Server::plex, ""), std::string{"Poirot/Season 12/Poirot S12E105"});

    SAME(twa::file_safe("Mission: Impossible"), std::string{"Mission - Impossible"});
    SAME(twa::file_safe("Face/Off"), std::string{"Face-Off"});
    SAME(twa::file_safe("Who? \"Me\" <*> |x|..."), std::string{"Who Me x"});
    SAME(twa::file_safe("10:30 PM"), std::string{"10-30 PM"});
    SAME(twa::placed(Named{"2001: A Space Odyssey", 1968, {}, {}, {}, {}, {}}, Server::jellyfin, "mkv"), std::string{"2001 - A Space Odyssey (1968)/2001 - A Space Odyssey (1968).mkv"});
    SAME(twa::placed(Named{"Poirot", 1989, {}, 1, 2, "Murder in the Mews?", {}}, Server::plex, "mkv"), std::string{"Poirot (1989)/Season 01/Poirot S01E02 - Murder in the Mews.mkv"});

    // W10a: the numbers of the sources a name gives in brackets stay where they were.
    SAME(twa::marks_kept("Heat (1995)/Heat (1995).mkv", "Heat [tmdbid-949]/heat.mkv"), std::string{"Heat (1995) [tmdbid-949]/Heat (1995).mkv"});
    SAME(twa::marks_kept("Heat (1995)/Heat (1995).mkv", "Heat {imdb-tt0113277} {tmdb-949}.mkv"), std::string{"Heat (1995)/Heat (1995) {imdb-tt0113277} {tmdb-949}.mkv"});
    SAME(twa::marks_kept("Poirot (1989)/Season 01/Poirot S01E02.mkv", "Poirot [tvdbid-76133]/S1/Poirot S01E02 [imdbid-tt0676133].mkv"),
         std::string{"Poirot (1989) [tvdbid-76133]/Season 01/Poirot S01E02 [imdbid-tt0676133].mkv"});
    SAME(twa::marks_kept("Mr. Robot (2015)/Season 01", "Mr. Robot [tvdbid-289590]/S1"), std::string{"Mr. Robot (2015) [tvdbid-289590]/Season 01"});
    SAME(twa::marks_kept("Heat (1995)/Heat (1995).mkv", "Heat [1080p]/Heat.mkv"), std::string{"Heat (1995)/Heat (1995).mkv"});
    SAME(twa::marks_kept("", "Heat [tmdbid-949]/heat.mkv"), std::string{});
}

// W10c. A name read past what a release adds to it: a part in parentheses after the title is another
// title ("Obsesja (Obsession)") or tags alone ("(Lektor PL)"), as is a title after " aka "; a
// parenthesis that starts the name stays; a name without a year ends before its tags when one of
// them marks a release beyond doubt ("1080p", "x264"), not before a word a title may hold ("The
// Web", "Heat Lektor PL"); a year in square brackets is a year; the address of a site before the
// name goes; an edition past the title is kept apart, one in the title ("The Final Cut") is none.
// Episodes as "S01 E05", "S01.E05", "Season 1 Episode 5", "sezon 1 odcinek 5", two at once
// ("S01E05E06", "S01E05-E06", placed as "S01E05-E06"), of a miniseries "1of6" or "Part 2 of 6".
// W10a: what curly brackets hold goes as what square ones hold.
TRIAL("Library: names past their tags, other titles and editions, more episodes") {
    const auto read = [](const char* where) { return twa::named(Path{where}, 2026); };
    const auto titled = [&read](const char* where, const char* title, std::optional<int> year, std::vector<std::string> also = {}, const char* edition = "") {
        const Named made = read(where);

        SAME(made.title, std::string{title});
        SAME(made.year, year);
        SAME(made.also, also);
        SAME(made.edition, std::string{edition});
    };

    titled("/F/x/Obsesja (Obsession) 1976.mkv", "Obsesja", 1976, {"Obsession"});
    titled("/F/x/Obsesja (Obsession) (1976).mkv", "Obsesja", 1976, {"Obsession"});
    titled("/F/x/Film (Lektor PL).mkv", "Film", std::nullopt);
    titled("/F/x/Heat 1080p BluRay x264-GRUPA.mkv", "Heat", std::nullopt);
    titled("/F/x/Heat.1080p.WEB-DL.mkv", "Heat", std::nullopt);
    titled("/F/x/Heat [1995].mkv", "Heat", 1995);
    titled("/F/x/Heat (1995) {tmdb-949}.mkv", "Heat", 1995);
    titled("/F/x/Heat {imdb-tt0113277} 1080p.mkv", "Heat", std::nullopt);
    titled("/F/x/www.example.pl - Heat (1995).mkv", "Heat", 1995);
    titled("/F/x/[www.example.com] Heat (1995).mkv", "Heat", 1995);
    titled("/F/x/Heat aka Gorączka (1995).mkv", "Heat", 1995, {"Gorączka"});
    titled("/F/x/(500) Days of Summer (2009).mkv", "(500) Days of Summer", 2009);
    titled("/F/x/The Web.mkv", "The Web", std::nullopt);
    titled("/F/x/Heat Lektor PL.mkv", "Heat Lektor PL", std::nullopt);
    titled("/F/x/Lektor (2008).mkv", "Lektor", 2008);
    titled("/F/x/Solaris (1972) Director's Cut 1080p.mkv", "Solaris", 1972, {}, "Director's Cut");
    titled("/F/x/Blade.Runner.1982.Final.Cut.1080p.mkv", "Blade Runner", 1982, {}, "Final Cut");
    titled("/F/x/Solaris (Director's Cut) (1972).mkv", "Solaris", 1972, {}, "Director's Cut");
    titled("/F/x/The Final Cut (1995).mkv", "The Final Cut", 1995);
    titled("/F/x/Dr. Strangelove or - How I Learned to Stop Worrying and Love the Bomb (1964).mkv", "Dr. Strangelove or - How I Learned to Stop Worrying and Love the Bomb", 1964);

    for (const char* one : {"/F/x/Poirot S01 E05.mkv", "/F/x/Poirot.S01.E05.mkv", "/F/x/Poirot Season 1 Episode 5.mkv", "/F/x/Poirot sezon 1 odcinek 5.mkv"}) {
        const Named made = read(one);

        SAME(made.title, std::string{"Poirot"});
        SAME(made.season, std::optional<int>{1});
        SAME(made.episode, std::optional<int>{5});
        SAME(made.last_episode, std::optional<int>{});
    }

    for (const char* one : {"/F/x/Poirot S01E05E06.mkv", "/F/x/Poirot S01E05-E06 - Dwa.mkv"}) {
        const Named made = read(one);

        SAME(made.episode, std::optional<int>{5});
        SAME(made.last_episode, std::optional<int>{6});
    }

    SAME(read("/F/x/Mini 1of6.mkv").episode, std::optional<int>{1});
    SAME(read("/F/x/Mini Part 2 of 6.mkv").episode, std::optional<int>{2});
    SAME(read("/F/x/Mini Part 2 of 6.mkv").title, std::string{"Mini"});

    Named two{"Poirot", 1989, {}, 1, 5, "Dwa", {}};

    two.last_episode = 6;

    SAME(twa::placed(two, Server::plex, "mkv"), std::string{"Poirot (1989)/Season 01/Poirot S01E05-E06 - Dwa.mkv"});
    OUGHT(twa::edition_marked("Solaris.Directors.Cut") && twa::edition_marked("Film DC") && twa::edition_marked("Film.Extended.1080p"));
    OUGHT(!twa::edition_marked("Film.Remastered") && !twa::edition_marked("Film.IMAX") && !twa::edition_marked("Heat 1995"));
}

// W10c. What the name of a track says where its tags say nothing: a disc before the title of a tag
// ("CD1 - Title") or of the name ("CD1 - Title", "1-01 Title"), a number ("01 - Title", "01.
// Title"), the artist before the title ("Band - Song") when the tags have none, or the title alone
// when the artist is the one of the tags; a disc or a number of the tags stays. A folder of a disc
// named "CD1 - Live", "Dysk 2" or "Płyta 3"; an album folder "Artist - Year - Album", or "Year -
// Album" in its artist's folder.
TRIAL("Library: tracks and albums named past their numbers and discs") {
    const auto track = [](const char* where, const char* title = "", std::optional<int> number = std::nullopt, const char* artist = "") {
        twa::Track made;

        made.where = Path{where};
        made.title = title;
        made.number = number;
        made.artist = artist;

        return twa::track_tidied(made);
    };

    const twa::Track first = track("/M/A/CD1 - Title.mp3");

    SAME(first.title, std::string{"Title"});
    SAME(first.disc, std::optional<int>{1});

    const twa::Track tagged = track("/M/A/x.mp3", "CD 2 - Title");

    SAME(tagged.title, std::string{"Title"});
    SAME(tagged.disc, std::optional<int>{2});

    const twa::Track both = track("/M/A/1-07 Title.flac");

    SAME(both.disc, std::optional<int>{1});
    SAME(both.number, std::optional<int>{7});
    SAME(both.title, std::string{"Title"});

    const twa::Track credited = track("/M/A/01 - Band - Song.mp3");

    SAME(credited.number, std::optional<int>{1});
    SAME(credited.artist, std::string{"Band"});
    SAME(credited.title, std::string{"Song"});
    SAME(track("/M/A/01. Band - Song.mp3", "", std::nullopt, "Band").title, std::string{"Song"});
    SAME(track("/M/A/01. Other - Song.mp3", "", std::nullopt, "Band").title, std::string{"Other - Song"});
    SAME(track("/M/A/01 - Song.mp3", "", 3).number, std::optional<int>{3});
    SAME(track("/M/A/x.mp3", "Real - Title").title, std::string{"Real - Title"});

    SAME(twa::disc_named("CD1 - Live"), std::optional<int>{1});
    SAME(twa::disc_named("CD 1"), std::optional<int>{1});
    SAME(twa::disc_named("Dysk 2"), std::optional<int>{2});
    SAME(twa::disc_named("Płyta 3"), std::optional<int>{3});
    SAME(twa::disc_named("Disc 0"), std::optional<int>{});
    SAME(twa::disc_named("CDs"), std::optional<int>{});
    SAME(twa::disc_named("Cdrom 1"), std::optional<int>{});

    const auto album = [](const char* folder) {
        twa::Track one;

        one.where = Path{folder} / "a.mp3";
        one.title = "a";
        one.number = 1;

        return twa::album_named(Path{"/M"}, Path{folder}, {one}, {}, 2026);
    };

    SAME(album("/M/Band - 2003 - Jeden").target, std::string{"Band/Jeden (2003)"});
    SAME(album("/M/Band/2003 - Jeden").target, std::string{"Band/Jeden (2003)"});
    SAME(album("/M/Band - Jeden (2003) [FLAC]").target, std::string{"Band/Jeden (2003)"});
}

// W10d. A title of a track as its tags mean it: without its number ("01 - Title", "1. Title", "01
// Title" of track 1, not "3 Libras" of track 3), without the artist of the tags before it, without
// an ending of sound, its underscores as spaces and its spaces single; a real dash in it stays. Its
// tags put right where UTF-8 was read as Windows-1252 or -1250; a name of letters of either page
// that is no such thing stays.
TRIAL("Library: titles of tracks as their tags mean them, the code pages put right") {
    const auto cleaned = [](const char* title, std::optional<int> number = std::nullopt, const char* artist = "") {
        twa::Track made;

        made.where = Path{"/M/A/x.mp3"};
        made.title = title;
        made.number = number;
        made.artist = artist;

        return twa::track_tidied(made).title;
    };

    SAME(cleaned("01 - Title", 1), std::string{"Title"});
    SAME(cleaned("1. Title", 1), std::string{"Title"});
    SAME(cleaned("01 Title", 1), std::string{"Title"});
    SAME(cleaned("02 - Title", 1), std::string{"02 - Title"});
    SAME(cleaned("3 Libras", 3), std::string{"3 Libras"});
    SAME(cleaned("Band - Title", 1, "Band"), std::string{"Title"});
    SAME(cleaned("band - Title", std::nullopt, "Band"), std::string{"Title"});
    SAME(cleaned("Other - Title", 1, "Band"), std::string{"Other - Title"});
    SAME(cleaned("Title.mp3"), std::string{"Title"});
    SAME(cleaned("Some_Title"), std::string{"Some Title"});
    SAME(cleaned("Some_Title  Two"), std::string{"Some_Title Two"});
    SAME(cleaned("01"), std::string{"01"});

    SAME(twa::unmangled("KrakÃ³w"), std::string{"Kraków"});
    SAME(twa::unmangled("KrakĂłw"), std::string{"Kraków"});
    SAME(twa::unmangled("Å‚Ã³dÅº"), std::string{"łódź"});
    SAME(twa::unmangled("Mötley Crüe"), std::string{"Mötley Crüe"});
    SAME(twa::unmangled("Łódź"), std::string{"Łódź"});
    SAME(twa::unmangled("plain"), std::string{"plain"});
    SAME(twa::decoded_1250("\xA3\xF3\x64\x9F"), std::string{"Łódź"});

    twa::Track mangled;

    mangled.where = Path{"/M/A/x.mp3"};
    mangled.title = "Ä†ma";
    mangled.album = "ZÅ‚oto";

    const twa::Track repaired = twa::track_tidied(mangled);

    SAME(repaired.title, std::string{"Ćma"});
    SAME(repaired.album, std::string{"Złoto"});
}

// An episode named without its season, as Polish names and plain ones say it ("odc. 5",
// "odcinek 05", "E05", "Ep05", "EP 5"), takes the title before the number and the season of a
// folder "Season 02" above it; "odc" or "odcinek" with no number (a copy's "(1)" after it too) is an
// episode whose number is unknown. Such episodes are of a series and have nowhere to go; a film
// stays a film, and so does a number alone after its title.
TRIAL("Library: episodes without their seasons, and episodes without their numbers") {
    const auto episode = [](const char* where) { return twa::named(Path{where}, 2026); };

    for (const char* one : {"/F/x/Lalka odc. 5.avi", "/F/x/Lalka - odcinek 05.avi", "/F/x/Lalka E05.avi", "/F/x/Lalka.Ep05.avi", "/F/x/Lalka EP 5.avi", "/F/x/Lalka.odc.5.avi"}) {
        const Named made = episode(one);

        SAME(made.title, std::string{"Lalka"});
        SAME(made.episode, std::optional<int>{5});
        OUGHT(!made.season.has_value());
        OUGHT(!made.episodic);
        OUGHT(made.serial() && !made.numbered());
        SAME(twa::placed(made, Server::jellyfin, "avi"), std::string{});
    }

    const Named titled = episode("/F/x/Lalka odc. 3 - Wokulski.avi");

    SAME(titled.episode, std::optional<int>{3});
    SAME(titled.episode_title, std::string{"Wokulski"});

    const Named seasoned = episode("/F/Lalka (1978)/Season 02/Lalka odc. 3.avi");

    SAME(seasoned.title, std::string{"Lalka"});
    SAME(seasoned.year, std::optional<int>{1978});
    SAME(seasoned.season, std::optional<int>{2});
    SAME(seasoned.episode, std::optional<int>{3});
    SAME(twa::placed(seasoned, Server::plex, "avi"), std::string{"Lalka (1978)/Season 02/Lalka S02E03.avi"});

    for (const char* one : {"/F/x/Lalka - odc.avi", "/F/x/Lalka - odc(1).avi", "/F/x/Lalka - odc (12).avi", "/F/x/Lalka odcinek.avi"}) {
        const Named made = episode(one);

        SAME(made.title, std::string{"Lalka"});
        OUGHT(made.episodic);
        OUGHT(!made.episode.has_value());
        OUGHT(made.serial() && !made.numbered());
        SAME(twa::placed(made, Server::kodi, "avi"), std::string{});
    }

    for (const char* one : {"/F/x/Odcinek z Lalki.avi", "/F/x/Lalka - 05.avi", "/F/x/Heat.1995.mkv", "/F/x/Se7en (1995).mkv"}) {
        OUGHT(!episode(one).serial());
        OUGHT(!twa::placed(episode(one), Server::kodi, "mkv").empty());
    }
}

// A recording of a service goes without what the service adds to its name: the tail with the
// phrase of the table, from the last " - " before it, and the date of the recording at the end,
// with or without its time; the name says what went. A name without either stays as it was, its
// dashes too.
TRIAL("Library: the tail of a service and the date of a recording left out of a name") {
    const Named tvp = twa::named(Path{"/F/Obsesja - filmy fabularne, Oglądaj na TVP VOD_2026-11-26_18-56-24.mp4"}, 2026);

    SAME(tvp.title, std::string{"Obsesja"});
    SAME(tvp.tail, std::string{"filmy fabularne, Oglądaj na TVP VOD"});
    OUGHT(tvp.dated);
    SAME(tvp.year, std::optional<int>{});

    const Named bare = twa::named(Path{"/F/Oglądaj na TVP VOD Rejs 2026-01-02.mp4"}, 2026);

    SAME(bare.title, std::string{"Rejs"});
    SAME(bare.tail, std::string{"Oglądaj na TVP VOD"});
    OUGHT(bare.dated);

    const Named day = twa::named(Path{"/F/nagranie_z_konferencji_2026-03-14.mp4"}, 2026);

    SAME(day.title, std::string{"nagranie z konferencji"});
    SAME(day.tail, std::string{});
    OUGHT(day.dated);

    const Named plain = twa::named(Path{"/F/Mission - Impossible (1996).mkv"}, 2026);

    SAME(plain.title, std::string{"Mission - Impossible"});
    SAME(plain.year, std::optional<int>{1996});
    OUGHT(!plain.dated);
    SAME(plain.tail, std::string{});
    SAME(twa::named(Path{"/F/Pan Kleks Jr..mkv"}, 2026).title, std::string{"Pan Kleks Jr."});

    const Named episode = twa::named(Path{"/F/Ranczo S01E02 - Spadek - Oglądaj na TVP VOD_2026-11-26_18-56.mp4"}, 2026);

    SAME(episode.title, std::string{"Ranczo"});
    SAME(episode.episode_title, std::string{"Spadek"});
    SAME(episode.tail, std::string{"Oglądaj na TVP VOD"});
    OUGHT(episode.dated);
}

// Alt+B on a folder founds a library on it: the card counts what lies under it, `.twa` and hidden
// files aside, and guesses films; the examples show where the names go, those that move first.
// Music chosen by hand stays chosen and has no examples; Kodi changes where the series goes; Found
// writes `.twa` and closes the card. On the library then, and inside it, the command is greyed
// (W8f; an old or a broken `.twa` may still be founded anew); a card opened there anyway refuses
// to found. The menu Library has the command; on this
// computer nothing comes.
TRIAL("Library: founded on Alt+B, counted, guessed, chosen and written") {
    Desk desk;
    Scene scene{{.screen = {120, 46}}};

    stock_films(desk);
    desk.make_folder("/home/Filmy/.ukryte");
    desk.write_file("/home/Filmy/.ukryte/stary.mkv", "");

    Shown shown{desk, scene};

    OUGHT(shown.screen->menu().position("library-new") != nullptr);
    OUGHT(shown.screen->menu().position("library-options") != nullptr);
    OUGHT(shown.screen->commands().find("library-new")->key() && tal::alike(*shown.screen->commands().find("library-new")->key(), *tal::Key::from_string("Alt+B")));

    shown.folder().go(Path{"/home/Filmy"});
    settle(desk, scene);
    scene.press(*tal::Key::from_string("Alt+B"));
    settle(desk, scene);

    FoundingCard* card = shown.founding();

    OUGHT(card != nullptr);
    SAME(card->title(), twa::said::library::new_title("Filmy"));
    OUGHT(!card->lasting() && !card->counting() && !card->busy());
    OUGHT(card->shelf().found == Found::none);
    SAME(card->census().folders, std::size_t{5});
    SAME(card->census().videos, std::size_t{3});
    SAME(card->census().sounds, std::size_t{0});
    SAME(card->census().nfos, std::size_t{1});
    OUGHT(card->library() == Library{});

    FoundingView& view = shown.founding_view();

    SAME(shown.document.focused(), static_cast<tal::Node*>(&view.choices().list()));
    OUGHT(scene.where("/home/Filmy").has_value());
    OUGHT(scene.where(twa::said::library::counted("3", "0", "0", "0", "0", "1")).has_value());
    OUGHT(scene.where(twa::said::library::nfo_seen()).has_value());
    OUGHT(scene.where("→ Heat (1995)/Heat (1995).mkv").has_value());
    OUGHT(scene.where("✔ Dług (1999)/Dług (1999).mp4").has_value());

    const auto examples = card->examples();

    SAME(examples.size(), std::size_t{3});
    SAME(examples[0].first, std::string{"Heat (1995)/Heat.1995.1080p.BluRay.x264.mkv"});
    SAME(choice(view.choices(), 1), "  ◉ " + twa::said::library::films());
    SAME(choice(view.choices(), 2), "  ○ " + twa::said::library::music());
    SAME(choice(view.choices(), 6), "  ○ " + twa::said::library::memories());
    SAME(view.choices().list().model().rows(), std::size_t{34});
    SAME(choice(view.choices(), 20), twa::said::library::titling());
    SAME(choice(view.choices(), 21), "  ◉ " + twa::said::library::titling_latin());
    SAME(choice(view.choices(), 31), "  ◉ " + twa::said::library::days("30"));

    scene.press(Key{Code::down});
    scene.press(*tal::Key::from_string("Space"));
    settle(desk, scene);

    OUGHT(card->library().holding == Holding::music);
    SAME(choice(view.choices(), 2), "  ◉ " + twa::said::library::music());
    OUGHT(card->examples().empty());
    OUGHT(scene.where(twa::said::library::no_music()).has_value());

    scene.press(Key{Code::up});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(card->library().holding == Holding::films);

    for (int step = 0; step < 9; ++step) scene.press(Key{Code::down});

    scene.press(*tal::Key::from_string("Space"));
    settle(desk, scene);

    OUGHT(card->library().server == Server::kodi);
    OUGHT(scene.where("→ 07 zgłoś się (1976)/Season 01/07 zgłoś się S01E01 - Major opóźnia akcję.mp4").has_value());

    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    scene.press(*tal::Key::from_string("Space"));
    settle(desk, scene);

    OUGHT(!card->library().nfo);

    view.choices().list().current = std::size_t{33};
    scene.press(Key{Code::down});
    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(&view.found()));

    scene.press(Key{Code::right});
    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(&view.cancel()));

    scene.press(Key{Code::left});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(shown.founding() == nullptr);
    OUGHT(dynamic_cast<twa::FolderCard*>(shown.card()) != nullptr);

    const Shelf founded = shelf_in(desk, "/home/Filmy");

    OUGHT(founded.found == Found::library);
    OUGHT(founded.library == (Library{Holding::films, Server::kodi, false, false}));
    OUGHT(text_at(desk, *desk.memory, "/home/Filmy/Heat (1995)/Heat.1995.1080p.BluRay.x264.mkv").has_value());

    OUGHT(!shown.screen->commands().find("library-new")->enabled());

    scene.press(*tal::Key::from_string("Alt+B"));
    settle(desk, scene);

    OUGHT(shown.founding() == nullptr);

    twa::Pane& pane = *shown.screen->workspace().active();

    (void)shown.screen->workspace().add(std::make_shared<FoundingCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home/Filmy"}), pane);
    settle(desk, scene);

    OUGHT(shown.founding() != nullptr && shown.founding()->shelf().found == Found::library);
    OUGHT(!shown.founding_view().found().action().enabled());
    OUGHT(scene.where(twa::said::library::already()).has_value());
    OUGHT(shown.founding()->library() == founded.library);

    desk.write_file("/home/Filmy/.twa/.nomedia", "x");
    shown.founding()->found_as_chosen();
    settle(desk, scene);

    OUGHT(shown.founding() != nullptr);
    SAME(text_at(desk, *desk.memory, "/home/Filmy/.twa/.nomedia"), std::optional<std::string>{"x"});

    shown.founding_view().cancel().action().run();
    settle(desk, scene);

    OUGHT(shown.founding() == nullptr);

    shown.folder().go(Path{"/home/Filmy/Heat (1995)"});
    settle(desk, scene);

    OUGHT(!shown.screen->commands().find("library-new")->enabled());

    (void)shown.screen->workspace().add(std::make_shared<FoundingCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home/Filmy/Heat (1995)"}), pane);
    settle(desk, scene);
    shown.founding()->found_as_chosen();
    settle(desk, scene);

    OUGHT(shown.founding() != nullptr);
    SAME(shown.founding()->trouble(), twa::said::library::within("/home/Filmy"));
    OUGHT(scene.where(twa::said::library::unfounded(twa::said::library::within("/home/Filmy"))).has_value());
    OUGHT(shelf_in(desk, "/home/Filmy/Heat (1995)").found == Found::none);

    shown.founding()->cancel();
    settle(desk, scene);
    shown.folder().go(Path{"/"});
    settle(desk, scene);
    shown.folder().up();
    settle(desk, scene);

    OUGHT(shown.folder().computer());

    scene.press(*tal::Key::from_string("Alt+B"));
    settle(desk, scene);

    OUGHT(shown.founding() == nullptr);
}

// A folder of photos is guessed memories, artwork aside: one founding card for every kind, with the
// layout of folders, the names and the dates of memories in place of the server and NFO, and no
// choosing alone; the examples show where the first photos go by the layout chosen, a photo nothing
// dates staying. Films chosen show their own groups, the layout kept for when memories come back.
// Found, the library is written as chosen, and its folder card shows when each memory was taken.
TRIAL("Library: memories guessed, laid out and founded on the one founding card") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    desk.make_folder("/home/Zdjęcia/DCIM");
    desk.make_folder("/home/Zdjęcia/Skany");
    desk.write_file("/home/Zdjęcia/IMG-20240715-WA0003.jpg", "");
    desk.write_file("/home/Zdjęcia/folder.jpg", "");
    desk.write_file("/home/Zdjęcia/DCIM/IMG_20240714_183205.jpg", "");
    desk.write_file("/home/Zdjęcia/Skany/babcia 1985.jpg", "");

    Shown shown{desk, scene};

    shown.folder().go(Path{"/home/Zdjęcia"});
    settle(desk, scene);
    scene.press(*tal::Key::from_string("Alt+B"));
    settle(desk, scene);

    FoundingCard* card = shown.founding();

    OUGHT(card != nullptr);
    SAME(card->census().photos, std::size_t{3});
    OUGHT(card->library().holding == Holding::memories);

    FoundingView& view = shown.founding_view();

    OUGHT(scene.where(twa::said::library::counted("0", "0", "0", "0", "3", "0")).has_value());
    SAME(view.choices().list().model().rows(), std::size_t{23});
    SAME(choice(view.choices(), 6), "  ◉ " + twa::said::library::memories());
    SAME(choice(view.choices(), 7), twa::said::library::layout());
    SAME(choice(view.choices(), 8), "  ◉ " + twa::said::library::by_days());
    SAME(choice(view.choices(), 13), "  ■ " + twa::said::library::dated_names());
    SAME(choice(view.choices(), 14), twa::said::library::dates());
    SAME(choice(view.choices(), 15), "  ■ " + twa::said::library::write_dates());
    SAME(choice(view.choices(), 16), twa::said::library::tidying());
    OUGHT(!scene.where(twa::said::library::choosing()).has_value());
    OUGHT(!scene.where(twa::said::library::server()).has_value());
    OUGHT(scene.where("→ 2024/2024-07-15/2024-07-15 WA0003.jpg").has_value());
    OUGHT(scene.where("→ 2024/2024-07-14/2024-07-14 18.32.05.jpg").has_value());
    OUGHT(scene.where("· " + twa::said::library::undated()).has_value());

    view.choices().list().current = std::size_t{9};
    scene.press(*tal::Key::from_string("Space"));
    settle(desk, scene);

    OUGHT(card->library().layout == twa::MemoryLayout::months);
    OUGHT(scene.where("→ 2024/07/2024-07-14 18.32.05.jpg").has_value());

    view.choices().list().current = std::size_t{1};
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(card->library().holding == Holding::films);
    OUGHT(scene.where(twa::said::library::server()).has_value());
    OUGHT(!scene.where(twa::said::library::layout()).has_value());
    OUGHT(scene.where(twa::said::library::no_films()).has_value());

    view.choices().list().current = std::size_t{6};
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(choice(view.choices(), 9), "  ◉ " + twa::said::library::by_months());

    view.found().action().run();
    settle(desk, scene);

    Library wanted{Holding::memories};

    wanted.layout = twa::MemoryLayout::months;

    OUGHT(shown.founding() == nullptr);
    OUGHT(shelf_in(desk, "/home/Zdjęcia").library == wanted);
    OUGHT(scene.where(twa::said::shelf::taken()).has_value());
}

// A folder of music is guessed music. The old twa's `.twa` is told, and the button that founds says
// it sets that aside; founding then keeps it as `.twa-stara`. A broken library.json is said with
// why and written anew.
TRIAL("Library: music guessed, the old .twa set aside on founding, a broken one written anew") {
    Desk desk;
    Scene scene{{.screen = {120, 46}}};

    desk.make_folder("/home/Muzyka/Album");
    desk.write_file("/home/Muzyka/Album/01.flac", "");
    desk.write_file("/home/Muzyka/Album/02.flac", "");
    desk.write_file("/home/Muzyka/Album/klip.mp4", "");
    desk.make_folder("/home/Filmy/.twa");
    desk.write_file("/home/Filmy/.twa/library.json", R"({"version": 1, "realm": "films"})");
    desk.make_folder("/home/Inne/.twa");
    desk.write_file("/home/Inne/.twa/library.json", "[]");

    Shown shown{desk, scene};

    shown.folder().go(Path{"/home/Muzyka"});
    settle(desk, scene);
    scene.press(*tal::Key::from_string("Alt+B"));
    settle(desk, scene);

    OUGHT(shown.founding()->library().holding == Holding::music);
    SAME(shown.founding()->census().sounds, std::size_t{2});

    shown.founding()->cancel();
    settle(desk, scene);
    shown.folder().go(Path{"/home/Filmy"});
    settle(desk, scene);
    scene.press(*tal::Key::from_string("Alt+B"));
    settle(desk, scene);

    OUGHT(shown.founding()->shelf().found == Found::old);
    SAME(shown.founding_view().found().action().text(), twa::said::library::set_aside_and_found());
    OUGHT(scene.where(twa::said::library::set_aside_and_found()).has_value());
    OUGHT(scene.where(twa::said::library::old().substr(0, 30)).has_value());

    shown.founding_view().found().action().run();
    settle(desk, scene);

    OUGHT(shown.founding() == nullptr);
    OUGHT(shelf_in(desk, "/home/Filmy").found == Found::library);
    SAME(text_at(desk, *desk.memory, "/home/Filmy/.twa-stara/library.json"), std::optional<std::string>{R"({"version": 1, "realm": "films"})"});

    shown.folder().go(Path{"/home/Inne"});
    settle(desk, scene);
    scene.press(*tal::Key::from_string("Alt+B"));
    settle(desk, scene);

    OUGHT(shown.founding()->shelf().found == Found::broken);
    SAME(shown.founding_view().found().action().text(), twa::said::library::found());

    shown.founding()->found_as_chosen();
    settle(desk, scene);

    OUGHT(shelf_in(desk, "/home/Inne").found == Found::library);
    OUGHT(!text_at(desk, *desk.memory, "/home/Inne/.twa-stara/library.json"));
}

// What is chosen by hand before the count ends stays chosen; the guess follows the count only
// until then.
TRIAL("Library: a choice made while counting outlasts the guess") {
    Desk desk;

    desk.make_folder("/home/Filmy/Heat (1995)");
    desk.write_file("/home/Filmy/Heat (1995)/Heat (1995).mkv", "");
    desk.slow->hold();

    for (const bool choosing : {false, true}) {
        auto card = std::make_shared<FoundingCard>(tal::Port<tal::fs::Files>{desk.slow}, Path{"/home/Filmy"});

        UNTIL(desk.loop, desk.slow->waiting() > 0);
        OUGHT(card->counting());

        if (choosing) card->set_library(Library{Holding::music, Server::jellyfin, true, false});

        desk.slow->release();
        QUIETED(desk.loop);
        desk.slow->hold();

        OUGHT(!card->counting());
        OUGHT(card->library().holding == (choosing ? Holding::music : Holding::films));
    }

    desk.slow->release();
}

// Options → Library of films: under the reports, how many lessons the review learned of keeping
// and removing, and the row that forgets them. Enter asks in the row, Esc takes the question back,
// Enter twice forgets: suggestions.json keeps its marks, without the lessons, and the line says
// the weights are the starting ones; the row is grey then and does nothing.
TRIAL("Library: the lessons of the review forgotten from its options") {
    Desk desk;
    Scene scene{{.screen = {120, 40}}};

    stock_films(desk);
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home/Filmy"}, Library{}));

    const tal::Port<tal::fs::Files> files{desk.memory};
    const twa::ReviewMemory memory{{twa::Marked{"Heat (1995)", twa::Mark::keep, {}, {}, "Heat"}},
                                   {twa::KeepLesson{twa::KeepFeatures{}, true, "Heat (1995)", "Heat"}, twa::KeepLesson{twa::KeepFeatures{}, false, "Upał (1995)", "Upał"}}};

    tal::wait(desk.loop, twa::keep_review_memory(files, Path{"/home/Filmy"}, memory));

    Shown shown{desk, scene};

    shown.folder().go(Path{"/home/Filmy/Heat (1995)"});
    settle(desk, scene);
    shown.screen->commands().find("menu")->run();
    settle(desk, scene);
    scene.press(Key{Code::escape});
    settle(desk, scene);
    shown.screen->commands().find("library-options")->run();
    settle(desk, scene);

    auto& view = dynamic_cast<twa::OptionsView&>(*shown.screen->workspace().active()->view());
    const auto row_of = [&view](const std::string& text) -> std::optional<std::size_t> {
        for (std::size_t at = 0; at < view.list()->model().rows(); ++at)
            if (view.list()->model().entry(at, 0).text == text) return at;

        return std::nullopt;
    };
    const std::optional<std::size_t> lessons = row_of("  " + twa::said::library::lessons());
    const std::optional<std::size_t> forget = row_of("  ↺ " + twa::said::library::forget());

    OUGHT(lessons.has_value() && forget.has_value() && *forget == *lessons + 1);

    if (!forget) return;

    SAME(view.list()->model().entry(*lessons, 1).text, twa::said::library::lessons_hint(2, "2", "1", "1"));
    SAME(view.list()->model().entry(*forget, 1).text, twa::said::library::forget_hint());

    view.list()->focus();
    view.list()->current = *forget;
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(view.list()->model().entry(*forget, 0).text, "  ↺ " + twa::said::library::forget_sure(2, "2"));
    SAME(view.list()->model().entry(*forget, 1).text, twa::said::library::forget_sure_hint());

    scene.press(Key{Code::escape});
    settle(desk, scene);

    SAME(view.list()->model().entry(*forget, 0).text, "  ↺ " + twa::said::library::forget());
    SAME(tal::wait(desk.loop, twa::review_memory_at(files, Path{"/home/Filmy"})), memory);

    scene.press(Key{Code::enter});
    settle(desk, scene);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    const twa::ReviewMemory kept = tal::wait(desk.loop, twa::review_memory_at(files, Path{"/home/Filmy"}));

    SAME(kept.marks, memory.marks);
    OUGHT(kept.lessons.empty());
    SAME(view.list()->model().entry(*lessons, 1).text, twa::said::library::lessons_none());
    SAME(view.list()->model().entry(*forget, 0).text, "  ↺ " + twa::said::library::forget());

    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(view.list()->model().entry(*forget, 0).text, "  ↺ " + twa::said::library::forget());
}

// Options → Library: of the folder of the active pane, from any depth in the library; "certain"
// among the choices there; a change written at once. Without a library, with the old twa's or a
// broken one, a line says so; the card already open follows the folder it is opened from. Library
// → Options of the library is grey, and does nothing, outside a library, Library → Tidy outside
// one of films that has recognized everything. W10f: the threshold of choosing alone among the
// choices; of music, the switch that corrects tags. W12a: what the review reports among the
// choices, under its own line, kept in library.json; the albums only of music. W12g: of films,
// the weights learned under the reports, the starting ones in a library that learned none.
TRIAL("Library: the options of the library of the active folder") {
    Desk desk;
    Scene scene{{.screen = {120, 40}}};

    stock_films(desk);
    desk.make_folder("/home/Stare/.twa");
    desk.write_file("/home/Stare/.twa/library.json", "[]");
    desk.make_folder("/home/Dawne/.twa");
    desk.write_file("/home/Dawne/.twa/library.json", "{}");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home/Filmy"}, Library{}));

    Shown shown{desk, scene};

    shown.folder().go(Path{"/home/Filmy/Heat (1995)"});
    settle(desk, scene);
    shown.screen->commands().find("menu")->run();
    settle(desk, scene);

    OUGHT(shown.screen->menu().position("library-options")->enabled());
    OUGHT(shown.screen->menu().position("library-tidy")->enabled());

    scene.press(Key{Code::escape});
    settle(desk, scene);
    shown.screen->commands().find("library-options")->run();
    settle(desk, scene);

    auto& view = dynamic_cast<twa::OptionsView&>(*shown.screen->workspace().active()->view());

    OUGHT(dynamic_cast<twa::OptionsCard&>(*shown.card()).part() == twa::OptionsPart::library);
    OUGHT(scene.where(twa::said::library::options_heading("/home/Filmy")).has_value());
    OUGHT(view.list() != nullptr);
    SAME(view.list()->model().rows(), std::size_t{36});
    SAME(view.list()->model().entry(14, 0).text, "  □ " + twa::said::library::certain());

    view.list()->focus();
    view.list()->current = std::size_t{14};
    scene.press(*tal::Key::from_string("Space"));
    settle(desk, scene);

    OUGHT(shelf_in(desk, "/home/Filmy").library == (Library{Holding::films, Server::jellyfin, true, true}));

    view.list()->current = std::size_t{9};
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(shelf_in(desk, "/home/Filmy").library == (Library{Holding::films, Server::plex, true, true}));

    view.list()->current = std::size_t{35};
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(shelf_in(desk, "/home/Filmy").library.trash_days, 0);
    SAME(view.list()->model().entry(15, 0).text, "  " + twa::said::library::reports());
    SAME(view.list()->model().entry(19, 0).text, "  ■ " + twa::said::library::report_junk());
    SAME(view.list()->model().entry(20, 0).text, "  " + twa::said::library::lessons());
    SAME(view.list()->model().entry(20, 1).text, twa::said::library::lessons_none());
    SAME(view.list()->model().entry(21, 0).text, "  ↺ " + twa::said::library::forget());
    SAME(view.list()->model().entry(22, 0).text, twa::said::library::titling());
    SAME(view.list()->model().entry(26, 0).text, twa::said::library::choosing());

    view.list()->current = std::size_t{19};
    scene.press(*tal::Key::from_string("Space"));
    settle(desk, scene);

    OUGHT(!shelf_in(desk, "/home/Filmy").library.reports.junk);
    OUGHT(shelf_in(desk, "/home/Filmy").library.reports.misplaced);
    SAME(view.list()->model().entry(19, 0).text, "  □ " + twa::said::library::report_junk());

    view.list()->current = std::size_t{24};
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(shelf_in(desk, "/home/Filmy").library.titling, twa::Titling::own);
    SAME(view.list()->model().entry(23, 0).text, "  ○ " + twa::said::library::titling_latin());
    SAME(view.list()->model().entry(24, 0).text, "  ◉ " + twa::said::library::titling_own());

    view.list()->current = std::size_t{29};
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(shelf_in(desk, "/home/Filmy").library.choosing, 80);

    view.list()->current = std::size_t{2};
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(view.list()->model().rows(), std::size_t{33});
    SAME(view.list()->model().entry(15, 0).text, "  □ " + twa::said::library::retag());
    SAME(view.list()->model().entry(21, 0).text, "  ■ " + twa::said::library::report_albums());
    SAME(view.list()->model().entry(22, 0).text, "  ■ " + twa::said::library::report_lossless());

    view.list()->current = std::size_t{15};
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(shelf_in(desk, "/home/Filmy").library.retag);

    shown.screen->commands().find("card-previous")->run();
    settle(desk, scene);
    shown.folder().go(Path{"/home/Dawne"});
    settle(desk, scene);
    shown.screen->commands().find("menu")->run();
    scene.press(Key{Code::escape});
    shown.screen->commands().find("library-options")->run();
    settle(desk, scene);

    OUGHT(scene.where(twa::said::library::options_old().substr(0, 30)).has_value());

    for (const auto& [folder, note] : {std::pair{"/home/Stare", twa::said::library::options_broken(twa::said::library::broken(twa::said::library::not_object()))},
                                       std::pair{"/home/Dawne", twa::said::library::options_old()}, std::pair{"/home", twa::said::library::options_none()}}) {
        Scene other{{.screen = {160, 40}}};
        Shown again{desk, other};

        again.folder().go(Path{folder});
        settle(desk, other);
        again.screen->commands().find("menu")->run();
        settle(desk, other);

        const bool none = std::string_view{folder} == "/home";

        SAME(again.screen->menu().position("library-options")->enabled(), !none);
        OUGHT(!again.screen->menu().position("library-tidy")->enabled());

        other.press(Key{Code::escape});
        settle(desk, other);
        again.screen->commands().find("library-options")->run();
        settle(desk, other);

        if (none) {
            OUGHT(dynamic_cast<twa::FolderCard*>(again.card()) != nullptr);

            again.screen->commands().find("options")->run();
            settle(desk, other);
            dynamic_cast<twa::OptionsCard&>(*again.card()).set_part(twa::OptionsPart::library);
            settle(desk, other);
        }

        auto& part = dynamic_cast<twa::OptionsView&>(*again.screen->workspace().active()->view());

        OUGHT(part.list() == nullptr);
        OUGHT(other.where(note).has_value());
    }
}

// W8f, K: "Remove the library…" in the options of a library (a button of the class "error") asks
// last, in a window of an error with a field for the library's name in focus: the files stay,
// `.twa` goes whole into the trash of the system, what the library's trash holds said. Remove (the
// primary button) stays off until the name is typed; Esc leaves it all; with the name, Remove takes
// it, the folder card no longer shows a library and the options say there is none. On the network
// the window says `.twa` goes for good, and it does; where the system's trash refuses, a window
// says why and `.twa` stays.
TRIAL("Library: removed from its options by its name, the files kept, .twa to the system's trash or for good") {
    for (const int place : {0, 1, 2}) {
        Desk desk;
        Scene scene{{.screen = {140, 44}}};

        stock_films(desk);
        tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home/Filmy"}, Library{}));
        desk.make_folder("/home/Filmy/.twa/trash/20200101-000000-000-was-Sample/Sample");
        desk.write_file("/home/Filmy/.twa/trash/20200101-000000-000-was-a.mkv", "aaaa");
        desk.write_file("/home/Filmy/.twa/trash/20200101-000000-000-was-Sample/Sample/s.mkv", "ss");
        desk.slow->remote = place == 1;
        desk.slow->trashless = place == 2;

        Shown shown{desk, scene, desk.slow};

        shown.folder().go(Path{"/home/Filmy/Heat (1995)"});
        settle(desk, scene);
        shown.screen->commands().find("menu")->run();
        scene.press(Key{Code::escape});
        shown.screen->commands().find("library-options")->run();
        settle(desk, scene);

        const tal::Button* removing = button_said(*shown.screen->workspace().active()->view(), twa::said::library::remove());

        OUGHT(removing != nullptr && removing->has_class("error"));

        if (removing == nullptr) return;

        const std::string held = twa::said::library::remove_held(twa::said::aged::count(2, "2"), tal::text::size(6));
        const std::string said = place == 1 ? twa::said::library::remove_erase() : twa::said::library::remove_trash();

        for (const bool taking : {false, true}) {
            removing->action().run();
            settle(desk, scene);

            auto* asking = dynamic_cast<twa::RemovalForm*>(shown.top());

            OUGHT(asking != nullptr && asking->has_class("error"));

            if (asking == nullptr) return;

            OUGHT(scene.where(twa::said::library::remove_title()).has_value());
            OUGHT(scene.where(held).has_value());
            OUGHT(scene.where(said.substr(0, 24)).has_value());
            OUGHT(asking->field().focused() && !asking->removing().enabled());

            if (!taking) {
                scene.type("Film");
                settle(desk, scene);
                OUGHT(!asking->removing().enabled());
                scene.press(Key{Code::enter});
                settle(desk, scene);
                OUGHT(shown.top() == asking);
                scene.press(Key{Code::escape});
                settle(desk, scene);
                OUGHT(shelf_in(desk, "/home/Filmy").found == Found::library);

                continue;
            }

            scene.type("Filmy");
            settle(desk, scene);
            OUGHT(asking->removing().enabled());
            scene.press(Key{Code::enter});
            settle(desk, scene);
        }

        OUGHT(text_at(desk, *desk.memory, "/home/Filmy/Heat (1995)/Heat.1995.1080p.BluRay.x264.mkv").has_value());

        if (place == 2) {
            OUGHT(shown.top() != nullptr && shown.top()->has_class("error"));
            OUGHT(shelf_in(desk, "/home/Filmy").found == Found::library);
            OUGHT(desk.memory->trashed().empty());

            continue;
        }

        OUGHT(shelf_in(desk, "/home/Filmy").found == Found::none);
        OUGHT(!text_at(desk, *desk.memory, "/home/Filmy/.twa/library.json").has_value());
        SAME(desk.memory->trashed().size(), static_cast<std::size_t>(place == 0 ? 1 : 0));
        OUGHT(scene.where(twa::said::library::options_none()).has_value());

        shown.screen->commands().find("card-previous")->run();
        settle(desk, scene);

        OUGHT(shown.folder().shelf() == Found::none);

        shown.screen->commands().find("menu")->run();
        settle(desk, scene);

        OUGHT(shown.screen->menu().position("library-new")->enabled());

        scene.press(Key{Code::escape});
    }
}

// A folder the person may not change: founding asks in a window, "As administrator" with the focus.
// Cancel leaves the card with why and nothing on the disk; agreed to, the library is founded
// through the helper and the card closes. A change of its options asks the same way.
TRIAL("Library: founded and its options changed as administrator") {
    Desk desk;
    Scene scene{{.screen = {120, 46}}};

    stock_films(desk);
    desk.slow->guarded = {"/home/Filmy"};

    const auto elevation = std::make_shared<tal::fs::ScriptedElevation>(desk.memory);
    Shown shown{desk, scene, desk.slow};

    shown.screen->set_elevation(tal::Port<tal::fs::Elevation>{elevation});
    shown.folder().go(Path{"/home/Filmy"});
    settle(desk, scene);
    scene.press(*tal::Key::from_string("Alt+B"));
    settle(desk, scene);

    OUGHT(shown.founding() != nullptr);

    if (shown.founding() == nullptr) return;

    shown.founding()->found_as_chosen();
    settle(desk, scene);
    settle(desk, scene);

    OUGHT(scene.where(twa::said::forms::answers::elevate::text()).has_value());

    scene.press(Key{Code::escape});
    settle(desk, scene);
    settle(desk, scene);

    OUGHT(shown.founding() != nullptr && !shown.founding()->busy());
    SAME(shown.founding()->trouble(), twa::said::operations::no_rights("/home/Filmy"));
    OUGHT(shelf_in(desk, "/home/Filmy").found == Found::none);
    SAME(elevation->started, std::size_t{0});

    shown.founding()->found_as_chosen();
    settle(desk, scene);
    settle(desk, scene);
    scene.press(Key{Code::enter});
    settle(desk, scene);
    settle(desk, scene);

    OUGHT(shown.founding() == nullptr);
    OUGHT(shelf_in(desk, "/home/Filmy").found == Found::library);
    SAME(elevation->started, std::size_t{1});

    shown.folder().go(Path{"/home/Filmy/Heat (1995)"});
    settle(desk, scene);
    shown.screen->commands().find("menu")->run();
    settle(desk, scene);
    scene.press(Key{Code::escape});
    settle(desk, scene);
    shown.screen->commands().find("library-options")->run();
    settle(desk, scene);

    auto& view = dynamic_cast<twa::OptionsView&>(*shown.screen->workspace().active()->view());

    view.list()->focus();
    view.list()->current = std::size_t{14};
    scene.press(*tal::Key::from_string("Space"));
    settle(desk, scene);
    settle(desk, scene);

    OUGHT(!shelf_in(desk, "/home/Filmy").library.certain);
    OUGHT(scene.where(twa::said::forms::answers::elevate::text()).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);
    settle(desk, scene);

    OUGHT(shelf_in(desk, "/home/Filmy").library.certain);
}

// K. `.twa` among entries: the first folder (or link to one) of that name, a file of it no; the
// name typed to remove a library: exact, spaces around it aside, an empty name never.
TRIAL("Library: the den among entries and the name that confirms a removal") {
    const auto entry = [](std::string where, tal::fs::Type type) {
        tal::fs::Entry made;

        made.where = Path{std::move(where)};
        made.type = type;

        return made;
    };

    SAME(twa::den_of({}), std::optional<std::size_t>{});
    SAME(twa::den_of({entry("/a/.twa", tal::fs::Type::file), entry("/a/b", tal::fs::Type::folder)}), std::optional<std::size_t>{});
    SAME(twa::den_of({entry("/a/Thumbs.db", tal::fs::Type::file), entry("/a/.twa", tal::fs::Type::folder)}), std::optional<std::size_t>{1});
    SAME(twa::den_of({entry("/a/.twa", tal::fs::Type::link)}), std::optional<std::size_t>{});

    tal::fs::Entry linked = entry("/a/.twa", tal::fs::Type::link);

    linked.reach = tal::fs::Type::folder;

    SAME(twa::den_of({linked}), std::optional<std::size_t>{0});
    OUGHT(twa::removal_confirmed("Filmy", "Filmy"));
    OUGHT(twa::removal_confirmed("  Filmy ", "Filmy"));
    OUGHT(!twa::removal_confirmed("filmy", "Filmy"));
    OUGHT(!twa::removal_confirmed("Film", "Filmy"));
    OUGHT(!twa::removal_confirmed("", ""));
}

// K. Del on `.twa` alone in a library: a window of an error says what it is and asks; "No, keep
// it" stands first, and Enter on it lets nothing go. Among other entries "No, remove the rest (1)"
// stands first and lets the rest go without `.twa`. "Yes, go on to removing it…" shows the part of
// the library in the options, its note warned and its button in focus. Outside a library `.twa` is
// any folder.
TRIAL("Library: Del on its .twa asks, keeps it, lets the rest go or goes on to the removal") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    stock_films(desk);
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home/Filmy"}, Library{}));
    desk.write_file("/home/Filmy/Thumbs.db", "");
    desk.make_folder("/home/Inne/.twa");
    desk.write_file("/home/Inne/.twa/x.txt", "x");

    Shown shown{desk, scene};

    shown.folder().go(Path{"/home/Filmy"});
    settle(desk, scene);
    shown.folder().point(".twa");
    scene.press(Key{Code::remove});
    settle(desk, scene);

    tal::Window* asking = shown.top();

    OUGHT(asking != nullptr && asking->has_class("error"));
    OUGHT(scene.where(twa::said::library::den_title()).has_value());
    OUGHT(scene.where(twa::said::library::den_asked("Filmy")).has_value());

    if (asking == nullptr) return;

    const tal::Button* keep = button_said(*asking, twa::said::library::den_keep());

    OUGHT(keep != nullptr && *keep->primary && keep->focused());
    OUGHT(button_said(*asking, twa::said::forms::cancel()) == nullptr);

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(desk.memory->trashed().empty());
    OUGHT(shelf_in(desk, "/home/Filmy").found == Found::library);

    shown.folder().point(".twa");
    shown.folder().toggle();
    shown.folder().point("Thumbs.db");
    shown.folder().toggle();
    scene.press(Key{Code::remove});
    settle(desk, scene);

    asking = shown.top();

    OUGHT(asking != nullptr && scene.where(twa::said::library::den_rest_removed("1")).has_value());

    if (asking == nullptr) return;

    OUGHT(button_said(*asking, twa::said::forms::cancel()) != nullptr);

    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(desk.memory->trashed(), std::vector<Path>{Path{"/home/Filmy/Thumbs.db"}});
    OUGHT(shown.folder().marked().empty());
    OUGHT(shelf_in(desk, "/home/Filmy").found == Found::library);

    shown.folder().point(".twa");
    scene.press(Key{Code::remove});
    settle(desk, scene);

    asking = shown.top();

    const tal::Button* removal = asking != nullptr ? button_said(*asking, twa::said::library::den_remove()) : nullptr;

    OUGHT(removal != nullptr);

    if (removal == nullptr) return;

    scene.click(spot_of(*removal));
    settle(desk, scene);

    auto* options = dynamic_cast<twa::OptionsCard*>(shown.screen->workspace().active()->card());

    OUGHT(options != nullptr && options->part() == twa::OptionsPart::library && options->removal());
    OUGHT(scene.where(twa::said::library::options_removal()).has_value());

    const tal::Button* removing = button_said(*shown.screen->workspace().active()->view(), twa::said::library::remove());

    OUGHT(removing != nullptr && removing->focused());

    if (removing != nullptr) scene.press(Key{Code::enter});

    settle(desk, scene);

    OUGHT(dynamic_cast<twa::RemovalForm*>(shown.top()) != nullptr);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    if (options != nullptr) options->set_part(twa::OptionsPart::look);

    OUGHT(options == nullptr || !options->removal());
    OUGHT(shelf_in(desk, "/home/Filmy").found == Found::library);

    shown.screen->commands().find("card-previous")->run();
    settle(desk, scene);
    shown.folder().go(Path{"/home/Inne"});
    settle(desk, scene);
    shown.folder().point(".twa");
    scene.press(Key{Code::remove});
    settle(desk, scene);

    OUGHT(shown.top() == shown.screen.get());
    SAME(desk.memory->trashed().size(), std::size_t{2});
}

// K. `.twa` cut and pasted elsewhere asks as Del does; with Thumbs.db beside it, "No, move the rest
// (1)" moves Thumbs.db alone and `.twa` stays.
TRIAL("Library: its .twa cut and pasted asks first, the rest moved without it") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    stock_films(desk);
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home/Filmy"}, Library{}));
    desk.write_file("/home/Filmy/Thumbs.db", "");
    desk.make_folder("/home/Inne");

    Shown shown{desk, scene};

    shown.folder().go(Path{"/home/Filmy"});
    settle(desk, scene);
    shown.folder().point(".twa");
    shown.folder().toggle();
    shown.folder().point("Thumbs.db");
    shown.folder().toggle();
    shown.screen->commands().find("cut")->run();
    shown.folder().go(Path{"/home/Inne"});
    settle(desk, scene);
    shown.screen->commands().find("paste")->run();
    settle(desk, scene);

    tal::Window* asking = shown.top();

    OUGHT(asking != nullptr && asking->has_class("error"));
    OUGHT(scene.where(twa::said::library::den_rest_moved("1")).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(text_at(desk, *desk.memory, "/home/Inne/Thumbs.db").has_value());
    OUGHT(!text_at(desk, *desk.memory, "/home/Filmy/Thumbs.db").has_value());
    OUGHT(shelf_in(desk, "/home/Filmy").found == Found::library);
    OUGHT(!text_at(desk, *desk.memory, "/home/Inne/.twa/library.json").has_value());
}

// W10f. A decision is kept by what the name says past its tags and tails, with how much there is
// of it; decisions.json written and read back, one of another version or broken read as none.
TRIAL("Library: decisions kept by the name and the size, written and read back") {
    SAME(twa::decision_key(Path{"/x/Heat.1995.1080p.BluRay.mkv"}, false, 1234, 2026), std::string{"heat|1995#1234"});
    SAME(twa::decision_key(Path{"/x/Heat (1995) [1080p]"}, true, 12, 2026), std::string{"heat|1995#12"});
    SAME(twa::decision_key(Path{"/x/Poirot S01E02.mkv"}, false, 7, 2026), std::string{"poirot||1x2#7"});

    const twa::Decisions all{{"heat|1995#1234", twa::Decision{"tmdb", "949", {}, false, {}}},
                             {"nagranie|2026#5", twa::Decision{{}, {}, "Nagranie (2026)", true, {}}},
                             {"ok computer|1997#12", twa::Decision{{}, {}, {}, false, "r-gb"}}};

    SAME(twa::decisions_read(twa::decisions_written(all)), all);
    OUGHT(twa::decisions_read(R"({"version": 2, "decisions": {"a#1": {"id": "1"}}})").empty());
    OUGHT(twa::decisions_read("{").empty());
}
