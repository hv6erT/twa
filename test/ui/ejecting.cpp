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
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "tree.hpp"

// Ejecting a removable medium (Alt+X): from its row in this computer, from a card of a folder on
// it, from its row in the tree; the cards on it go to this computer first and the tree closes its
// branch, so that twa holds nothing there; the foot says it is safe to remove. A medium in use
// stays, the window offering "Try again" and naming what holds it when the system tells; the queue
// working on it keeps it; one that cannot be ejected has the command greyed and its own sign.

namespace {

using namespace std::chrono_literals;
using tal::Key;
using tal::Mods;
using tal::MouseButton;
using tal::Path;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Screen;
using twa::trial::Desk;
using Way = tal::ScriptedDesktop::Way;

// A screen over the slow disk of `desk`, home at /home, shown on `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.slow}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card of the first pane.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[0]->card()); }

    // Whether the command `id` may run now.
    [[nodiscard]] bool enabled(std::string_view id) const {
        screen->refresh_commands();

        return screen->commands().find(id)->enabled();
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;
};

// Settles the loop of `desk` and then the scene.
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
    QUIETED(desk.loop);
}

// A pen drive at /media/stick, labelled "Stick", that can be ejected, a folder and a file on it,
// and a disk at /media/disk that cannot.
void furnish(Desk& desk) {
    desk.make_folder("/media/stick/Zdjęcia");
    desk.write_file("/media/stick/raport.odt", "r");
    desk.make_folder("/media/disk");
    desk.slow->added.push_back(tal::fs::Volume{Path{"/media/stick"}, "", "Stick", "fat", false, true, 1000, 250, true});
    desk.slow->added.push_back(tal::fs::Volume{Path{"/media/disk"}, "", "Dysk", "ext4", false, false, 1000, 250, false});
}

// The ejections asked of the system so far.
std::vector<Path> ejections(const Desk& desk) {
    std::vector<Path> made;

    for (const tal::ScriptedDesktop::Request& one : desk.desktop->requests)
        if (one.way == Way::eject) made.push_back(one.file);

    return made;
}

// The first three words of `text`: a window wraps the rest where it fits.
std::string opening(const std::string& text) {
    std::size_t end = 0;

    for (int words = 0; words < 3 && end != std::string::npos; ++words) end = text.find(' ', end + 1);

    return text.substr(0, end);
}

// The row of the card named `name`, or past the end.
std::size_t row_of(const FolderCard& card, const std::string& name) {
    const std::vector<std::string> names = card.names();
    std::size_t row = 0;

    while (row < names.size() && names[row] != name) ++row;

    return row;
}

}

// In this computer the pen drive has the sign ⏏, the disk its drive; Alt+X on the pen drive's row
// asks the system to eject it and the foot says it is safe to remove. From a card in a folder on
// it, the card first goes to this computer, the cursor on the pen drive.
TRIAL("Eject: from this computer and from a folder on the medium, the card leaving it, the foot") {
    Desk desk;
    Scene scene{{.screen = {130, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    card.go(Path{});
    settle(desk, scene);

    SAME(card.sign_at(row_of(card, "/media/stick")), std::optional<std::string>{"eject"});
    SAME(card.sign_at(row_of(card, "/media/disk")), std::optional<std::string>{"drive"});

    card.point("/media/disk");
    scene.wait(0ms);

    OUGHT(!shown.enabled("eject"));

    scene.press(Key{U'x', Mods{.alt = true}});
    settle(desk, scene);

    OUGHT(ejections(desk).empty());

    card.point("/media/stick");
    scene.wait(0ms);

    OUGHT(shown.enabled("eject"));

    scene.press(Key{U'x', Mods{.alt = true}});
    settle(desk, scene);

    SAME(ejections(desk), std::vector<Path>{Path{"/media/stick"}});
    OUGHT(scene.where(twa::said::forms::ejected("Stick (/media/stick)")).has_value());

    card.go(Path{"/media/stick/Zdjęcia"});
    settle(desk, scene);

    OUGHT(shown.enabled("eject"));

    scene.press(Key{U'x', Mods{.alt = true}});
    settle(desk, scene);

    SAME(ejections(desk).size(), std::size_t{2});
    OUGHT(card.computer());
    SAME(card.cursor(), row_of(card, "/media/stick"));

    card.go(Path{"/home"});
    settle(desk, scene);

    OUGHT(!shown.enabled("eject"));
}

// The system refuses: the window says the medium is in use, "Try again" has the focus and asks once
// more; named by the system, what holds it is said; given in, the foot says it is safe to remove.
TRIAL("Eject: a medium in use, \"Try again\", what holds it named") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);
    desk.desktop->ejected = tal::Ejected{false, {}};

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    card.go(Path{});
    settle(desk, scene);
    card.point("/media/stick");
    scene.press(Key{U'x', Mods{.alt = true}});
    settle(desk, scene);

    SAME(ejections(desk).size(), std::size_t{1});
    OUGHT(scene.where(twa::said::forms::eject_retry()).has_value());
    OUGHT(scene.where(opening(twa::said::forms::eject_busy("Stick (/media/stick)"))).has_value());

    desk.desktop->ejected = tal::Ejected{false, "libreoffice (4312)"};
    scene.press(Key{tal::Code::enter});
    settle(desk, scene);

    SAME(ejections(desk).size(), std::size_t{2});
    OUGHT(scene.where("libreoffice (4312)").has_value());

    desk.desktop->ejected = tal::Ejected{true, {}};
    scene.press(Key{tal::Code::enter});
    settle(desk, scene);

    SAME(ejections(desk).size(), std::size_t{3});
    OUGHT(!scene.where(twa::said::forms::eject_retry()).has_value());
    OUGHT(scene.where(twa::said::forms::ejected("Stick (/media/stick)")).has_value());
}

// While the queue works on something on the medium it is not ejected, and a window says why; the
// system is not asked. A trouble of the system is said.
TRIAL("Eject: the queue working on the medium keeps it, a trouble said") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    desk.slow->freeze();
    card.go(Path{"/media/stick"});
    settle(desk, scene);
    desk.slow->thaw();
    settle(desk, scene);
    desk.slow->freeze();
    card.point("raport.odt");
    scene.press(Key{tal::Code::remove});
    settle(desk, scene);

    scene.press(Key{U'x', Mods{.alt = true}});
    settle(desk, scene);

    OUGHT(ejections(desk).empty());
    OUGHT(scene.where(opening(twa::said::forms::eject_queued("Stick (/media/stick)"))).has_value());
    OUGHT(!card.computer());

    scene.press(Key{tal::Code::enter});
    desk.slow->thaw();
    settle(desk, scene);

    desk.desktop->refusal = tal::Trouble{tal::Kind::unsupported, "No udisksctl here.", "/media/stick"};
    scene.press(Key{U'x', Mods{.alt = true}});
    settle(desk, scene);

    OUGHT(scene.where("No udisksctl here.").has_value());
}

// The menu of the pen drive's row in this computer ends with Eject; the disk's has none. The File
// menu has Eject after Erase.
TRIAL("Eject: the menu of the medium and the File menu") {
    Desk desk;
    Scene scene{{.screen = {130, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    card.go(Path{});
    settle(desk, scene);

    const std::optional<tal::Spot> stick = scene.where("/media/stick");

    OUGHT(stick.has_value());

    if (stick) scene.click(*stick, MouseButton::right);

    settle(desk, scene);

    OUGHT(scene.where(twa::said::commands::eject()).has_value());

    scene.press(Key{tal::Code::escape});
    settle(desk, scene);

    const std::optional<tal::Spot> disk = scene.where("/media/disk");

    OUGHT(disk.has_value());

    if (disk) scene.click(*disk, MouseButton::right);

    settle(desk, scene);

    OUGHT(!scene.where(twa::said::commands::eject()).has_value());

    scene.press(Key{tal::Code::escape});
    settle(desk, scene);
    card.point("/media/stick");
    const std::optional<tal::Spot> title = scene.where(twa::said::mainmenu::file());

    OUGHT(title.has_value());

    if (title) scene.click(*title);

    settle(desk, scene);

    const std::optional<tal::Spot> erase = scene.where(twa::said::commands::erase());
    const std::optional<tal::Spot> eject = scene.where(twa::said::commands::eject());

    OUGHT(erase.has_value() && eject.has_value());

    if (erase && eject) SAME(eject->y, erase->y + 1);
}

// In the tree the pen drive's row takes Eject; before it goes, a cursor on a folder on it moves to
// the drive's row, which closes (its watches with it), not looked up.
TRIAL("Eject: the tree's row of the medium, its branch closed") {
    Desk desk;

    furnish(desk);

    auto tree = std::make_shared<twa::TreeCard>(tal::Port<tal::fs::Files>{desk.slow}, std::vector<Path>{});

    QUIETED(desk.loop);
    tree->reveal(Path{"/media/stick/Zdjęcia"});
    QUIETED(desk.loop);

    SAME(tree->place(), std::optional<Path>{Path{"/media/stick/Zdjęcia"}});
    OUGHT(!tree->volume().has_value());

    tree->leave(Path{"/media/stick"});
    QUIETED(desk.loop);

    SAME(tree->place(), std::optional<Path>{Path{"/media/stick"}});
    OUGHT(tree->volume().has_value() && tree->volume()->ejectable);
    OUGHT(tree->places().branch(tree->current()) == tal::Branch::closed);

    tree->leave(Path{"/media/disk"});
    QUIETED(desk.loop);

    SAME(tree->place(), std::optional<Path>{Path{"/media/stick"}});
}
