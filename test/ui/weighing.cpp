#include <chrono>
#include <cstdint>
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
#include "tal/scene.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "tree.hpp"

// The sizes of folders in a folder card: Alt+S weighs the folders shown, or the marked ones, each
// "weighing…" until it is; sorted by size they take their order, the foot counts them among the
// marked; what is weighed stays for every card (Ctrl+R, a folder gone into, the tree) till a change
// heard takes it away.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Screen;
using twa::trial::Desk;

using Weight = std::optional<std::optional<std::uint64_t>>;

// A screen over the disk of `desk`, home at /home, shown on `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card of the first pane.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[0]->card()); }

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

// What `card` knows its folder `name` holds.
Weight weight_of(const FolderCard& card, const char* name) {
    tal::fs::Entry one;

    one.where = card.folder() / name;
    one.type = tal::fs::Type::folder;

    return card.weight(one);
}

// The text of the size of the row named `name` of `card`, or none without such a row.
std::optional<std::string> size_shown(const FolderCard& card, const std::string& name) {
    const std::vector<std::string> names = card.names();

    for (std::size_t row = 0; row < names.size(); ++row)
        if (names[row] == name) return card.rows()->entry(row, 1).text;

    return std::nullopt;
}

// A home of three folders and a file: A holds 150 (50 of them in A/Sub), B 1000, C nothing.
void furnish(Desk& desk) {
    for (const char* one : {"/home/A", "/home/A/Sub", "/home/B", "/home/C"}) desk.make_folder(one);

    desk.write_file("/home/A/a.bin", std::string(100, 'a'));
    desk.write_file("/home/A/Sub/s.bin", std::string(50, 's'));
    desk.write_file("/home/B/b.bin", std::string(1000, 'b'));
    desk.write_file("/home/x.txt", std::string(10, 'x'));
}

}

// Nothing is weighed on its own ("<DIR>"); with B marked Alt+S weighs B alone, with nothing marked
// every folder shown. Sorted by size the folders weighed go by what they hold; the foot counts a
// marked folder with what it holds; Ctrl+R keeps the weights.
TRIAL("Folder sizes: Alt+S weighs the folders shown or the marked ones, sorted by size, the foot") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();
    const Key weighing{U's', Mods{.alt = true}};

    SAME(card.names(), (std::vector<std::string>{"..", "A", "B", "C", "x.txt"}));
    SAME(size_shown(card, "A"), std::optional<std::string>{twa::said::folder::dir()});
    OUGHT(!weight_of(card, "A").has_value());

    card.point("B");
    card.toggle();
    scene.press(weighing);

    SAME(weight_of(card, "B"), Weight{std::optional<std::uint64_t>{}});
    SAME(size_shown(card, "B"), std::optional<std::string>{twa::said::tree::weighing()});

    settle(desk, scene);

    SAME(weight_of(card, "B"), Weight{std::uint64_t{1000}});
    SAME(size_shown(card, "B"), std::optional<std::string>{tal::text::size(1000)});
    OUGHT(!weight_of(card, "A").has_value());

    card.select_all(false);
    scene.press(weighing);
    settle(desk, scene);

    SAME(weight_of(card, "A"), Weight{std::uint64_t{150}});
    SAME(weight_of(card, "C"), Weight{std::uint64_t{0}});
    SAME(size_shown(card, "A"), std::optional<std::string>{tal::text::size(150)});

    card.sort(twa::Sorting{twa::Order::size, true});
    settle(desk, scene);

    SAME(card.names(), (std::vector<std::string>{"..", "B", "A", "C", "x.txt"}));

    card.point("A");
    card.toggle();
    card.point("x.txt");
    card.toggle();
    settle(desk, scene);

    OUGHT(scene.where(tal::text::size(160)).has_value());

    scene.press(Key{U'r', Mods{.ctrl = true}});
    settle(desk, scene);

    SAME(weight_of(card, "A"), Weight{std::uint64_t{150}});
    SAME(size_shown(card, "B"), std::optional<std::string>{tal::text::size(1000)});
}

// What one count weighed stays for every card: the folder gone into shows its folders at once, the
// tree shows them too. A change heard in a folder takes away what was weighed of it and of the
// folders it lies in, not of the folders beside it. Leaving a folder stops what waits to be weighed
// there: back in it, nothing says "weighing…".
TRIAL("Folder sizes: kept for every card and the tree, taken away by a change heard") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    scene.press(Key{U's', Mods{.alt = true}});
    settle(desk, scene);

    card.go(Path{"/home/A"});
    settle(desk, scene);

    SAME(weight_of(card, "Sub"), Weight{std::uint64_t{50}});
    SAME(size_shown(card, "Sub"), std::optional<std::string>{tal::text::size(50)});

    scene.press(Key{U'd', Mods{.alt = true}});
    settle(desk, scene);

    twa::TreeCard* tree = nullptr;

    for (twa::Card* one : shown.screen->workspace().cards())
        if (auto* found = dynamic_cast<twa::TreeCard*>(one)) tree = found;

    OUGHT(tree != nullptr);

    if (tree == nullptr) return;

    SAME(tree->weight(Path{"/home/B"}), Weight{std::uint64_t{1000}});

    desk.write_file("/home/A/more.bin", std::string(7, 'm'));
    settle(desk, scene);

    SAME(weight_of(card, "Sub"), Weight{std::uint64_t{50}});
    OUGHT(!tree->weight(Path{"/home/A"}).has_value());
    SAME(tree->weight(Path{"/home/B"}), Weight{std::uint64_t{1000}});

    card.up();
    settle(desk, scene);

    SAME(size_shown(card, "A"), std::optional<std::string>{twa::said::folder::dir()});
    SAME(size_shown(card, "B"), std::optional<std::string>{tal::text::size(1000)});

    card.weigh_folders();
    card.go(Path{"/home/B"});
    settle(desk, scene);
    card.up();
    settle(desk, scene);

    OUGHT(weight_of(card, "A") != Weight{std::optional<std::uint64_t>{}});
    SAME(weight_of(card, "C"), Weight{std::uint64_t{0}});
}
