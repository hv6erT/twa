#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/archive.hpp"
#include "tal/clipboard.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "archiving.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "operations.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "workspace.hpp"

// Archives on the screen: a tar (which tal reads itself) entered from its folder as a folder, its
// members with their sizes and the reason one cannot be unpacked, nothing changed inside it; copied
// out through the queue in one pass, said as unpacking; unpacked whole from the menu of the archive,
// here and into a folder of its name; and a file of it opened from the folder aside.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Path;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Operation;
using twa::Screen;
using twa::trial::Desk;

// One entry of a tar: its name (a folder's ends with "/") and what it holds.
struct Stored {
    std::string name;
    std::string text;
};

// A tar of `entries`, ustar headers written here byte by byte, each changed at the same second.
std::string tarred(const std::vector<Stored>& entries) {
    std::string made;

    const auto octal = [](std::string& header, std::size_t at, std::size_t width, unsigned long long value) {
        std::string digits(width - 1, '0');

        for (std::size_t place = width - 1; place-- > 0 && value > 0; value /= 8) digits[place] = static_cast<char>('0' + value % 8);

        header.replace(at, width - 1, digits);
    };

    for (const Stored& one : entries) {
        const bool folder = !one.name.empty() && one.name.back() == '/';
        std::string header(512, '\0');

        header.replace(0, one.name.size(), one.name);
        octal(header, 100, 8, folder ? 0755 : 0644);
        octal(header, 108, 8, 0);
        octal(header, 116, 8, 0);
        octal(header, 124, 12, one.text.size());
        octal(header, 136, 12, 1700000000);
        header[156] = folder ? '5' : '0';
        header.replace(257, 6, std::string{"ustar\0", 6});
        header.replace(263, 2, "00");
        header.replace(148, 8, "        ");

        unsigned long long sum = 0;

        for (const char byte : header) sum += static_cast<unsigned char>(byte);

        octal(header, 148, 7, sum);
        made += header + one.text + std::string((512 - one.text.size() % 512) % 512, '\0');
    }

    return made + std::string(1024, '\0');
}

// A home with a tar of a folder with a file, a file, and a file named to climb out of it.
void furnish(Desk& desk) {
    desk.write_file("/home/pack.tar", tarred({{"films/", ""}, {"films/kino.txt", "Poirot"}, {"notes.txt", "Hastings"}, {"../evil.txt", "e"}}));
    desk.write_file("/home/b.txt", "bee");
    desk.make_folder("/tmp");
}

// A screen over the memory of `desk` seen through the overlay of archives, home at /home, shown on
// `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()), files(std::make_shared<tal::fs::Archives>(tal::Port<tal::fs::Files>{desk.memory})) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(files, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes}, tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card shown in the first pane.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes().front()->card()); }

    tal::Document document;
    tal::Port<tal::fs::Files> files;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;
};

// Settles the loop of `desk` and then the scene.
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
    QUIETED(desk.loop);
}

// The row of `card` named `name`, or none.
std::optional<std::size_t> row_named(const FolderCard& card, const std::string& name) {
    const std::vector<std::string> names = card.names();
    const auto found = std::find(names.begin(), names.end(), name);

    return found == names.end() ? std::nullopt : std::optional<std::size_t>{static_cast<std::size_t>(found - names.begin())};
}

// The text of the cell `column` of the row `row` of `card`.
std::string cell(const FolderCard& card, std::size_t row, std::size_t column) { return card.rows()->entry(row, column).text; }

// The text of the file `where` on the disk of `desk`, or none.
std::optional<std::string> text_at(Desk& desk, const char* where) {
    const std::optional<tal::Bytes> read = tal::wait(desk.loop, desk.memory->read(Path{where}));

    return read ? std::optional<std::string>{tal::text::of(*read)} : std::nullopt;
}

}

// Enter on a tar goes in as into a folder: the archive's members with their sizes, the day of the
// change and, for the one whose name climbs out of it, why it cannot be unpacked (its name in the
// part "cut"); "Unpack…" at the foot. Nothing is named or made inside, and ".." leads back to its
// folder, the cursor on the archive.
TRIAL("Archives: a tar entered like a folder, its members and what cannot be unpacked") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    OUGHT(twa::archive_named(Path{"/home/pack.tar"}));
    OUGHT(twa::within_archive(Path{"/home/pack.tar/films"}));
    OUGHT(!twa::within_archive(Path{"/home/pack.tar"}));
    SAME(twa::archive_stem(Path{"/home/Pack.Tar.GZ"}), std::string{"Pack"});

    card.point("pack.tar");
    scene.wait(0ms);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(card.in_archive());
    OUGHT(!card.in_folder());
    SAME(card.folder(), Path{"/home/pack.tar"});

    const std::optional<std::size_t> notes = row_named(card, "notes.txt");
    const std::optional<std::size_t> evil = row_named(card, "evil.txt");

    OUGHT(notes.has_value() && evil.has_value() && row_named(card, "films").has_value());
    SAME(cell(card, *notes, 1), tal::text::size(8));
    SAME(cell(card, *notes, 4), std::string{});
    SAME(cell(card, *evil, 4), "⊘ " + twa::said::archive::unsafe());
    SAME(card.rows()->entry(*evil, 0).part, std::string{"cut"});
    SAME(card.refused_count(), std::size_t{1});
    SAME(card.unpacked_size(), std::uint64_t{15});
    OUGHT(scene.where(twa::said::archive::unpack()).has_value());
    OUGHT(scene.where(twa::said::archive::packed()).has_value());
    OUGHT(!card.rename());
    OUGHT(!card.make_folder());

    shown.screen->refresh_commands();

    OUGHT(shown.screen->commands().find("unpack-to")->enabled());
    OUGHT(!shown.screen->commands().find("unpack-here")->enabled());
    OUGHT(!shown.screen->commands().find("trash")->enabled());
    OUGHT(!shown.screen->commands().find("move-to")->enabled());
    OUGHT(shown.screen->commands().find("copy-to")->enabled());

    card.up();
    settle(desk, scene);

    SAME(card.folder(), Path{"/home"});
    OUGHT(!card.in_archive());
    SAME(card.names()[card.cursor()], std::string{"pack.tar"});
    OUGHT(!scene.where(twa::said::archive::unpack()).has_value());
}

// Entries of an archive copied out go through the queue as unpacking, in one pass through the
// archive: a folder with what it holds and a file, the member that cannot be unpacked skipped and
// said so; Ctrl+Z takes the copies back.
TRIAL("Archives: copied out through the queue as unpacking, a refused member skipped") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);
    desk.make_folder("/home/out");

    Shown shown{desk, scene};
    const std::vector<tal::fs::Entry> inside = tal::wait(desk.loop, shown.files->list(Path{"/home/pack.tar"}));
    const std::shared_ptr<Operation> unpacking = shown.screen->operations().add(Operation::Kind::copy, shown.files, inside, Path{"/home/out"});

    OUGHT(unpacking->unpacking());
    SAME(twa::described(*unpacking), twa::said::operations::unpack(3, "3", Path{"/home/out"}.text()));

    settle(desk, scene);

    SAME(unpacking->stage(), twa::Stage::done);
    SAME(text_at(desk, "/home/out/films/kino.txt"), std::optional<std::string>{"Poirot"});
    SAME(text_at(desk, "/home/out/notes.txt"), std::optional<std::string>{"Hastings"});
    OUGHT(!text_at(desk, "/home/out/evil.txt").has_value());
    SAME(unpacking->skipped().size(), std::size_t{1});
    SAME(unpacking->traces().size(), std::size_t{2});
    SAME(unpacking->bytes(), unpacking->size());

    scene.press(Key{U'z', tal::Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(!text_at(desk, "/home/out/notes.txt").has_value());
    OUGHT(!text_at(desk, "/home/out/films/kino.txt").has_value());
}

// "Unpack here" puts everything the archive holds into its folder, and "Unpack to its folder"
// into a folder of its name, made there.
TRIAL("Archives: unpacked here and into a folder of its name from the menu of the archive") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    card.point("b.txt");
    settle(desk, scene);
    shown.screen->refresh_commands();

    OUGHT(!shown.screen->commands().find("unpack-named")->enabled());

    card.point("pack.tar");
    settle(desk, scene);
    shown.screen->refresh_commands();

    OUGHT(shown.screen->commands().find("unpack-named")->enabled());
    OUGHT(shown.screen->commands().find("unpack-to")->enabled());

    shown.screen->commands().find("unpack-named")->run();
    settle(desk, scene);

    SAME(text_at(desk, "/home/pack/notes.txt"), std::optional<std::string>{"Hastings"});
    SAME(text_at(desk, "/home/pack/films/kino.txt"), std::optional<std::string>{"Poirot"});

    card.point("pack.tar");
    settle(desk, scene);
    shown.screen->refresh_commands();
    shown.screen->commands().find("unpack-here")->run();
    settle(desk, scene);

    SAME(text_at(desk, "/home/notes.txt"), std::optional<std::string>{"Hastings"});
    SAME(text_at(desk, "/home/films/kino.txt"), std::optional<std::string>{"Poirot"});

}

// A file of an archive opened is unpacked first into twa's folder aside, and the copy opens.
TRIAL("Archives: a file of an archive opened from the folder aside") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    const Path copy = tal::wait(desk.loop, twa::unpacked_aside(shown.files, Path{"/home/pack.tar/films/kino.txt"}));

    SAME(std::string{copy.name()}, std::string{"kino.txt"});
    SAME(tal::text::of(tal::wait(desk.loop, desk.memory->read(copy)).value()), std::string{"Poirot"});

    tal::wait(desk.loop, twa::clear_aside(shown.files));

    OUGHT(!tal::wait(desk.loop, desk.memory->look(copy)).has_value());
}
