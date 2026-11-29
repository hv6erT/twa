#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "duplicates.hpp"
#include "incoming.hpp"
#include "journal.hpp"
#include "library.hpp"
#include "prints.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "shelving.hpp"

// The prints of the films of a library: of samples, and of all the bytes on demand; kept and merged
// by twa writing at once; taken of what twa puts in a library; a film moved or renamed outside twa
// recognized by its print, a film twice in the library marked, the samples read only where a print
// has the same size; the duplicates of the whole library; the same bytes of a film coming in told
// without reading the one there again.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Path;
using tal::testing::Scene;
using twa::Print;
using twa::Printed;
using twa::trial::Desk;

// Files in memory that count the reads of the middle sample of each file (the read a print makes
// and nothing else does), by the path read.
class Counting final : public tal::fs::Memory {
public:
    // Reads as memory does, counting a read of the middle sample.
    tal::Task<tal::Bytes> read(const tal::Path& file, tal::fs::Range part) override {
        const tal::fs::Entry entry = co_await look(file);

        if (entry.size > 3 * twa::sample_bytes && part.from == entry.size / 2 - twa::sample_bytes / 2) ++sampled[file.text()];

        co_return co_await Memory::read(file, part);
    }

    std::map<std::string, int> sampled;
};

// Bytes of a film of `size` bytes, all `fill` but for `mark` in the middle.
std::string film(std::size_t size, char fill, char mark = 'x') {
    std::string made(size, fill);

    made[size / 2] = mark;

    return made;
}

// Writes `text` as the file `where` of `files`, its folders made.
void put(Desk& desk, const tal::Port<tal::fs::Files>& files, const std::string& where, const std::string& text) {
    tal::wait(desk.loop, files->make(Path{where}.parent()));
    tal::wait(desk.loop, files->write(Path{where}, tal::bytes(text)));
}

// A print kept of `place` in a library with the print `print`, of `title` and `year`.
Printed kept(Print print, std::string place, std::string title, int year) { return Printed{std::move(print), std::move(place), std::chrono::system_clock::now(), std::move(title), year, {}, {}}; }

// A screen over the disk of `desk`, home at /Filmy, in two columns, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/Filmy"}, std::nullopt, twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begun();
        settled();
        screen->workspace().lay("cols2");
        settled();
    }

    // Settles the loop of the desk and then the scene, twice.
    void settled() const {
        QUIETED(desk_.loop);
        scene_.wait(0ms);
        QUIETED(desk_.loop);
        scene_.wait(0ms);
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;

private:
    Desk& desk_;
    Scene& scene_;
};

}

// The print of a file of up to three samples is of all of it, that of a larger one of its three
// samples; two files
// apart in a byte outside the samples have one print, until their wholes are printed; a size apart
// is another print.
TRIAL("Prints: of the samples, of all the bytes on demand") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    const std::size_t large = static_cast<std::size_t>(5 * twa::sample_bytes);

    desk.file("/a.mkv", "abc");
    desk.file("/b.mkv", film(large, 'f'));

    std::string other = film(large, 'f');

    other[large / 4] = 'q';
    desk.file("/c.mkv", other);
    desk.file("/d.mkv", film(large + 1, 'f'));

    const Print small = tal::wait(desk.loop, twa::print_of(files, Path{"/a.mkv"}));

    SAME(small.size, std::uint64_t{3});
    SAME(small.samples, std::string{"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"});

    const Print b = tal::wait(desk.loop, twa::print_of(files, Path{"/b.mkv"}));
    const Print c = tal::wait(desk.loop, twa::print_of(files, Path{"/c.mkv"}));

    OUGHT(twa::same_print(b, c));
    OUGHT(!twa::same_print(b, tal::wait(desk.loop, twa::print_of(files, Path{"/d.mkv"}))));

    const Print b_whole = tal::wait(desk.loop, twa::print_of(files, Path{"/b.mkv"}, true));
    const Print c_whole = tal::wait(desk.loop, twa::print_of(files, Path{"/c.mkv"}, true));

    SAME(b_whole.samples, b.samples);
    OUGHT(!b_whole.whole.empty());
    OUGHT(!twa::same_print(b_whole, c_whole));
    OUGHT(twa::same_print(b_whole, c));

    desk.file("/e.mkv", film(static_cast<std::size_t>(5 * twa::sample_bytes / 2), 'e'));

    const Print up_to_three = tal::wait(desk.loop, twa::print_of(files, Path{"/e.mkv"}, true));

    SAME(up_to_three.samples, up_to_three.whole);
}

// Prints kept by two twa at once, each reading before the other wrote, are all in the file once
// both wrote; a print at the place of another replaces it; the whole printed before stays.
TRIAL("Prints: kept and merged by two twa") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    desk.folder("/Filmy");

    twa::Prints one{files, Path{"/Filmy"}};
    twa::Prints other{files, Path{"/Filmy"}};

    tal::wait(desk.loop, one.read());
    tal::wait(desk.loop, other.read());
    one.keep(kept(Print{10, "aa", "whole-a"}, "Heat (1995)/Heat (1995).mkv", "Heat", 1995));
    other.keep(kept(Print{20, "bb", {}}, "Alien (1979)/Alien (1979).mkv", "Alien", 1979));
    tal::wait(desk.loop, one.write());
    tal::wait(desk.loop, other.write());

    twa::Prints read{files, Path{"/Filmy"}};

    tal::wait(desk.loop, read.read());

    SAME(read.all().size(), std::size_t{2});
    SAME(read.at("Heat (1995)/Heat (1995).mkv")->year, std::optional<int>{1995});
    SAME(read.sized(20).size(), std::size_t{1});

    read.keep(kept(Print{10, "aa", {}}, "Gorączka.mkv", "Heat", 1995));
    read.keep(kept(Print{30, "cc", {}}, "Alien (1979)/Alien (1979).mkv", "Alien", 1979));

    SAME(read.all().size(), std::size_t{2});
    SAME(read.of(Print{10, "aa", {}})->place, std::string{"Gorączka.mkv"});
    SAME(read.of(Print{10, "aa", {}})->print.whole, std::string{"whole-a"});
    OUGHT(read.of(Print{20, "bb", {}}) == nullptr);
}

// A film the journal notes as put in a library of films, moved or copied, is printed there, with
// the title, the year and the episode its place names; one put outside every library, or into one
// of music, is not.
TRIAL("Prints: films put in a library printed with what their place says") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    desk.folder("/Filmy/Heat (1995)");
    desk.file("/Filmy/Heat (1995)/Heat (1995).mkv", film(4096, 'h'));
    desk.folder("/Inne");
    desk.file("/Inne/x.mkv", "x");
    desk.file("/Filmy/Alien (1979).mkv", "x");
    desk.folder("/Muzyka");
    desk.file("/Muzyka/x.mkv", "x");
    tal::wait(desk.loop, twa::founded(files, Path{"/Filmy"}, twa::Library{}));
    tal::wait(desk.loop, twa::founded(files, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));

    const auto journal = std::make_shared<twa::Journal>();
    twa::Printer printer{files};

    printer.follow(journal);
    journal->noted(twa::Journal::Act::move, {twa::Operation::Trace{twa::Operation::Deed::moved, Path{"/Inne/Heat.1995.mkv"}, Path{"/Filmy/Heat (1995)/Heat (1995).mkv"}, {}, {}, {}}});
    journal->noted(twa::Journal::Act::move, {twa::Operation::Trace{twa::Operation::Deed::moved, Path{"/Inne/y.mkv"}, Path{"/Inne/x.mkv"}, {}, {}, {}}});
    journal->noted(twa::Journal::Act::copy, {twa::Operation::Trace{twa::Operation::Deed::copied, Path{"/Inne/x.mkv"}, Path{"/Filmy/Alien (1979).mkv"}, {}, {}, {}}});
    journal->noted(twa::Journal::Act::copy, {twa::Operation::Trace{twa::Operation::Deed::copied, Path{"/Inne/x.mkv"}, Path{"/Muzyka/x.mkv"}, {}, {}, {}}});
    QUIETED(desk.loop);

    twa::Prints prints{files, Path{"/Filmy"}};

    tal::wait(desk.loop, prints.read());

    SAME(prints.all().size(), std::size_t{2});
    OUGHT(prints.at("Heat (1995)/Heat (1995).mkv") != nullptr);
    SAME(prints.at("Heat (1995)/Heat (1995).mkv")->title, std::string{"Heat"});
    SAME(prints.at("Heat (1995)/Heat (1995).mkv")->year, std::optional<int>{1995});
    SAME(prints.at("Heat (1995)/Heat (1995).mkv")->print.size, std::uint64_t{4096});
    OUGHT(prints.at("Alien (1979).mkv") != nullptr);

    twa::Prints music{files, Path{"/Muzyka"}};

    tal::wait(desk.loop, music.read());

    OUGHT(music.all().empty());
}

// A film moved and renamed outside twa is recognized by its print as the place it had names it (to
// be moved back there); a film whose print is that of another file still in the library is its
// twin; a film in place stays so, whatever place its print had; the samples of a film are read
// only when some print of another place has its size; a film coming in tells the same bytes by
// the print of the one there, which is not read again.
TRIAL("Prints: a film moved outside twa, a twin, the samples read only by size") {
    Desk desk;
    const auto counting = std::make_shared<Counting>();
    const tal::Port<tal::fs::Files> files{counting};
    const std::size_t large = static_cast<std::size_t>(4 * twa::sample_bytes);

    put(desk, files, "/Filmy/stare/zzz.mkv", film(large, 'h'));
    put(desk, files, "/Filmy/Alien (1979)/Alien (1979).mkv", film(large + 7, 'a'));
    put(desk, files, "/Filmy/kopia.mkv", film(large + 7, 'a'));
    put(desk, files, "/Filmy/inne.mkv", film(large + 99, 'i'));
    put(desk, files, "/Filmy/Diuna (2021)/Diuna (2021).mkv", film(large + 55, 'd'));
    tal::wait(desk.loop, twa::founded(files, Path{"/Filmy"}, twa::Library{}));

    twa::Prints prints{files, Path{"/Filmy"}};

    tal::wait(desk.loop, prints.read());
    prints.keep(kept(tal::wait(desk.loop, twa::print_of(files, Path{"/Filmy/stare/zzz.mkv"})), "Heat (1995)/Heat (1995).mkv", "Heat", 1995));
    prints.keep(kept(tal::wait(desk.loop, twa::print_of(files, Path{"/Filmy/Alien (1979)/Alien (1979).mkv"})), "Alien (1979)/Alien (1979).mkv", "Alien", 1979));
    prints.keep(kept(tal::wait(desk.loop, twa::print_of(files, Path{"/Filmy/Diuna (2021)/Diuna (2021).mkv"})), "Pobrane/diuna.mkv", "Diuna", 2021));
    tal::wait(desk.loop, prints.write());
    counting->sampled.clear();

    twa::Recognition known{files, Path{"/Filmy"}, twa::Library{}};

    known.start(Path{"/Filmy"}, tal::wait(desk.loop, counting->list(Path{"/Filmy"})));
    QUIETED(desk.loop);

    const twa::Recognized* moved = known.of("stare");

    OUGHT(moved != nullptr);

    if (moved == nullptr) return;

    SAME(moved->printed, std::string{"Heat (1995)/Heat (1995).mkv"});
    SAME(moved->target, std::string{"Heat (1995)/Heat (1995).mkv"});
    SAME(moved->standing, twa::Standing::moving);
    SAME(known.of("kopia.mkv")->twin, std::string{"Alien (1979)/Alien (1979).mkv"});
    OUGHT(known.of("Alien (1979)")->twin.empty());
    SAME(counting->sampled.count("/Filmy/inne.mkv"), std::size_t{0});
    SAME(counting->sampled["/Filmy/kopia.mkv"], 1);
    SAME(counting->sampled.count("/Filmy/Alien (1979)/Alien (1979).mkv"), std::size_t{0});
    SAME(known.of("Diuna (2021)")->standing, twa::Standing::placed);
    OUGHT(known.of("Diuna (2021)")->printed.empty());

    counting->sampled.clear();
    put(desk, files, "/Oczekujące/Alien.1979.mkv", film(large + 7, 'a'));

    OUGHT(tal::wait(desk.loop, twa::same_as_there(files, Path{"/Filmy"}, Path{"/Oczekujące/Alien.1979.mkv"}, Path{"/Filmy/Alien (1979)/Alien (1979).mkv"})));
    SAME(counting->sampled.count("/Filmy/Alien (1979)/Alien (1979).mkv"), std::size_t{0});
    OUGHT(!tal::wait(desk.loop, twa::same_as_there(files, Path{"/Filmy"}, Path{"/Filmy/inne.mkv"}, Path{"/Filmy/Alien (1979)/Alien (1979).mkv"})));
}

// The duplicates of a whole library: the films of one size printed, those of the same bytes in a
// group, the largest group first, the library's own `.twa` left out, the samples read only of sizes
// two films have; a twin marked in the folder card; "Print of the whole file" prints all the bytes
// of the film under the cursor and keeps it with what the library knew of it.
TRIAL("Prints: the duplicates of a library, the whole print on demand") {
    Desk desk;
    Scene scene{{.screen = {140, 40}}};
    const tal::Port<tal::fs::Files> files{desk.memory};

    desk.folder("/Filmy/Heat (1995)");
    desk.file("/Filmy/Heat (1995)/Heat (1995).mkv", film(5000, 'h'));
    desk.file("/Filmy/heat-kopia.mkv", film(5000, 'h'));
    desk.file("/Filmy/inny.mkv", film(5000, 'z'));
    desk.file("/Filmy/a.mkv", "aa");
    desk.file("/Filmy/b.mkv", "aa");
    desk.folder("/Filmy/.twa/trash");
    desk.file("/Filmy/.twa/trash/20200101-000000-000-was-c.mkv", "aa");
    tal::wait(desk.loop, twa::founded(files, Path{"/Filmy"}, twa::Library{}));

    const std::vector<twa::Twins> found = tal::wait(desk.loop, twa::twins_in(files, Path{"/Filmy"}));

    SAME(found.size(), std::size_t{2});

    const auto counting = std::make_shared<Counting>();
    const tal::Port<tal::fs::Files> counted{counting};
    const std::size_t large = static_cast<std::size_t>(4 * twa::sample_bytes);

    put(desk, counted, "/Inna/jeden.mkv", film(large, 'j'));
    put(desk, counted, "/Inna/dwa.mkv", film(large + 1, 'k'));
    put(desk, counted, "/Inna/trzy.mkv", film(large + 1, 'k'));

    SAME(tal::wait(desk.loop, twa::twins_in(counted, Path{"/Inna"})).size(), std::size_t{1});
    SAME(counting->sampled.count("/Inna/jeden.mkv"), std::size_t{0});
    SAME(counting->sampled["/Inna/dwa.mkv"], 1);
    SAME(found[0].size, std::uint64_t{5000});
    SAME(found[0].files.size(), std::size_t{2});
    SAME(found[1].files.size(), std::size_t{2});

    Shown shown{desk, scene};
    auto& folder = dynamic_cast<twa::FolderCard&>(*shown.screen->workspace().panes()[0]->card());

    twa::Prints known{files, Path{"/Filmy"}};

    tal::wait(desk.loop, known.read());
    known.keep(kept(tal::wait(desk.loop, twa::print_of(files, Path{"/Filmy/inny.mkv"})), "inny.mkv", "Inny", 2000));
    known.keep(kept(tal::wait(desk.loop, twa::print_of(files, Path{"/Filmy/Heat (1995)/Heat (1995).mkv"})), "Heat (1995)/Heat (1995).mkv", "Heat", 1995));
    tal::wait(desk.loop, known.write());
    folder.reread();
    shown.settled();

    OUGHT(folder.recognition() != nullptr && folder.recognition()->of("heat-kopia.mkv") != nullptr);
    SAME(folder.recognition()->of("heat-kopia.mkv")->twin, std::string{"Heat (1995)/Heat (1995).mkv"});
    OUGHT(scene.where(std::string{twa::twin_sign}).has_value());

    folder.point("inny.mkv");
    scene.press(Key{Code::up});
    scene.press(Key{Code::down});
    shown.settled();
    shown.screen->commands().find("library-print")->run();
    shown.settled();

    twa::Prints prints{files, Path{"/Filmy"}};

    tal::wait(desk.loop, prints.read());

    OUGHT(prints.at("inny.mkv") != nullptr && !prints.at("inny.mkv")->print.whole.empty());
    SAME(prints.at("inny.mkv")->title, std::string{"Inny"});
    SAME(prints.at("inny.mkv")->year, std::optional<int>{2000});

    shown.screen->commands().find("library-duplicates")->run();
    shown.settled();

    auto* card = dynamic_cast<twa::DuplicatesCard*>(shown.screen->workspace().active()->card());

    OUGHT(card != nullptr && card->found().size() == 2);
    OUGHT(scene.where(twa::said::prints::group("2", tal::text::size(5000))).has_value());
}
