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

// Paths and names as text on the clipboard: Alt+K and "Copy name" for the entry under the cursor,
// the marked ones one for each line, ".." for the folder shown, the tree's row; the foot says what
// went there, the entries given the clipboard before are no longer held; a clipboard that does not
// take the text says so.

namespace {

using namespace std::chrono_literals;
using tal::Key;
using tal::Mods;
using tal::MouseButton;
using tal::Path;
using tal::Spot;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Screen;
using twa::trial::Desk;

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

    // Runs the command `id`, as its key or a menu would.
    void run(std::string_view id) const { screen->commands().find(id)->run(); }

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

// A home of a folder of films and two files.
void furnish(Desk& desk) {
    desk.make_folder("/home/Filmy");
    desk.write_file("/home/Filmy/wesele.mp4", "w");
    desk.write_file("/home/a.txt", "a");
    desk.write_file("/home/b.txt", "b");
}

// What the clipboard of `desk` holds as text, or nothing.
std::string held(const Desk& desk) { return desk.clipboard->held.value_or(std::string{}); }

}

// Alt+K puts the path of the entry under the cursor, "Copy name" its name; the marked entries go
// one for each line, and the foot counts them; on ".." the folder shown. Text copied takes the
// place of entries cut: their rows are no longer shown cut.
TRIAL("Copy path and name: the entry under the cursor, the marked ones, \"..\", the foot") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    card.point("a.txt");
    scene.wait(0ms);
    scene.press(Key{U'x', Mods{.ctrl = true}});
    settle(desk, scene);

    const auto part_of = [&card](const std::string& name) {
        const std::vector<std::string> names = card.names();

        for (std::size_t row = 0; row < names.size(); ++row)
            if (names[row] == name) return card.rows()->entry(row, 0).part;

        return std::string{};
    };

    SAME(part_of("a.txt"), std::string{"cut"});

    card.point("b.txt");
    scene.wait(0ms);
    scene.press(Key{U'k', Mods{.alt = true}});
    settle(desk, scene);

    SAME(held(desk), Path{"/home/b.txt"}.system_text());
    OUGHT(scene.where(twa::said::clipboard::text(Path{"/home/b.txt"}.system_text())).has_value());
    SAME(part_of("a.txt"), std::string{});

    shown.run("copy-name");
    settle(desk, scene);

    SAME(held(desk), std::string{"b.txt"});

    card.point("Filmy");
    card.toggle();
    card.point("a.txt");
    card.toggle();
    shown.run("copy-path");
    settle(desk, scene);

    SAME(held(desk), Path{"/home/Filmy"}.system_text() + "\n" + Path{"/home/a.txt"}.system_text());
    OUGHT(scene.where(twa::said::clipboard::lines(twa::said::clipboard::paths(2, "2"))).has_value());

    shown.run("copy-name");
    settle(desk, scene);

    SAME(held(desk), std::string{"Filmy\na.txt"});

    card.select_all(false);
    card.point("..");
    scene.wait(0ms);
    shown.run("copy-path");
    settle(desk, scene);

    SAME(held(desk), Path{"/home"}.system_text());
}

// The folder's own menu (below the last row) copies the folder's path; the menu of an entry has
// both. The tree copies the path of its row. A clipboard that does not take the text says so, and
// what it held stays.
TRIAL("Copy path and name: the menus, the tree, a clipboard that refuses") {
    Desk desk;
    Scene scene{{.screen = {130, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();
    const auto below = [&scene] {
        const std::optional<Spot> last = scene.where("wesele.mp4");

        return Spot{2, last ? last->y + 2 : 10};
    };

    card.go(Path{"/home/Filmy"});
    settle(desk, scene);
    scene.wait(1s);
    scene.click(below(), MouseButton::right);
    settle(desk, scene);

    OUGHT(scene.where(twa::said::commands::copy_path()).has_value());
    OUGHT(!scene.where(twa::said::commands::copy_name()).has_value());

    scene.click(*scene.where(twa::said::commands::copy_path()));
    settle(desk, scene);

    SAME(held(desk), Path{"/home/Filmy"}.system_text());

    const std::optional<Spot> film = scene.where("wesele.mp4");

    OUGHT(film.has_value());

    if (!film) return;

    scene.wait(1s);
    scene.click(*film, MouseButton::right);
    settle(desk, scene);

    OUGHT(scene.where(twa::said::commands::copy_path()).has_value());
    OUGHT(scene.where(twa::said::commands::copy_name()).has_value());

    scene.click(*scene.where(twa::said::commands::copy_name()));
    settle(desk, scene);

    SAME(held(desk), std::string{"wesele.mp4"});

    scene.press(Key{U'd', Mods{.alt = true}});
    settle(desk, scene);

    twa::TreeCard* tree = nullptr;

    for (twa::Card* one : shown.screen->workspace().cards())
        if (auto* found = dynamic_cast<twa::TreeCard*>(one)) tree = found;

    OUGHT(tree != nullptr);

    if (tree == nullptr) return;

    tree->reveal(Path{"/home/Filmy"});
    settle(desk, scene);
    shown.run("copy-path");
    settle(desk, scene);

    SAME(held(desk), Path{"/home/Filmy"}.system_text());

    desk.clipboard->takes = false;
    shown.run("copy-name");
    settle(desk, scene);

    SAME(held(desk), Path{"/home/Filmy"}.system_text());
    OUGHT(scene.where(twa::said::clipboard::refused()).has_value());

}
