#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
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
#include "tal/settings.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "options.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "tree.hpp"
#include "workspace.hpp"

// The tree of the places (Alt+D): a folder card led by its cursor, Enter opening beside, the
// commands on files on the folder under the cursor, favourites pinned, folders weighed, and the
// link kept with the layout.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Screen;
using twa::TreeCard;
using twa::trial::Desk;

// A screen over the disk of `desk`, home at /home, with the settings `settings` kept there and the
// layout `layout`, shown on `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::optional<std::string> layout = std::nullopt, std::string_view settings = "{}") : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::move(layout), twa::trial::settings_of(desk, settings));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        settle(desk, scene);
    }

    // Settles the loop of `desk` and then the scene, twice, so that what one read starts is read.
    static void settle(Desk& desk, Scene& scene) {
        QUIETED(desk.loop);
        scene.wait(0ms);
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The tree of the workspace, or none.
    [[nodiscard]] TreeCard* tree() const {
        for (twa::Card* one : screen->workspace().cards())
            if (auto* found = dynamic_cast<TreeCard*>(one)) return found;

        return nullptr;
    }

    // The folder card shown in the first pane.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[0]->card()); }

    // The window on top of the screen, of the type `W`, or none.
    template <typename W>
    [[nodiscard]] W* top() const {
        return dynamic_cast<W*>(layers->top());
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;
};

// Whether `where` is on the disk of `desk`.
bool there(Desk& desk, const char* where) {
    return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value();
}

}

// Alt+D lays out two panes and shows the tree beside the folder card, open down to its folder,
// which it leads and whose pane its title names ("Tree → 2"), the focus in the tree; a file carried
// onto a folder of the tree, lit, is copied there; the cursor moved shows its folder in the card,
// Enter takes the focus there. Ctrl+N makes a folder in the folder under the cursor and the tree
// goes onto it, F2 renames it, Del puts it in the trash; Ctrl+C there and Ctrl+V on another folder
// copy it. Ctrl+D pins a folder among the favourites at the top, kept in the settings, and again
// takes it off; Alt+S weighs the folders shown. The layout keeps the tree and what it leads.
TRIAL("Tree: a folder card led, files handled, favourites and weights, kept with the layout") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    for (const char* one : {"/home/Dokumenty", "/home/Filmy", "/home/Filmy/Seriale"}) desk.make_folder(one);

    desk.write_file("/home/Filmy/a.mkv", std::string(1000, 'x'));
    desk.write_file("/home/Filmy/Seriale/b.mkv", std::string(500, 'y'));

    Shown shown{desk, scene};

    shown.folder().go(Path{"/home/Filmy"});
    Shown::settle(desk, scene);
    scene.press(Key{U'd', Mods{.alt = true}});
    Shown::settle(desk, scene);

    TreeCard* tree = shown.tree();
    twa::Workspace& space = shown.screen->workspace();

    OUGHT(tree != nullptr);
    SAME(space.panes().size(), std::size_t{2});
    SAME(space.pane_of(*tree), space.active());
    OUGHT(tree->follower() == &shown.folder());
    SAME(tree->title(), twa::said::tree::title() + " → " + std::to_string(space.pane_of(shown.folder())->number()));
    SAME(tree->place(), std::optional<Path>{Path{"/home/Filmy"}});
    OUGHT(scene.where("├─▸ Dokumenty").has_value());
    OUGHT(scene.where("└─▸ Filmy").has_value());

    const std::optional<tal::Spot> file = scene.where("a.mkv");
    const std::optional<tal::Spot> target = scene.where("├─▸ Dokumenty");

    OUGHT(file.has_value() && target.has_value());

    const tal::Spot onto{target->x + 4, target->y};

    shown.document.mouse(tal::Press::down, tal::MouseButton::left, *file);
    shown.document.mouse(tal::Press::move, tal::MouseButton::left, tal::Spot{file->x, file->y + 3});
    shown.document.mouse(tal::Press::move, tal::MouseButton::left, onto);
    scene.wait(0ms);

    OUGHT(dynamic_cast<twa::TreeView&>(*space.pane_of(*tree)->view()).aimed().has_value());

    shown.document.mouse(tal::Press::up, tal::MouseButton::left, onto);
    Shown::settle(desk, scene);
    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);

    OUGHT(there(desk, "/home/Dokumenty/a.mkv"));

    space.activate(*space.pane_of(*tree));
    Shown::settle(desk, scene);

    const twa::PlacesTree& places = tree->places();
    const std::size_t dokumenty = [&] {
        for (std::size_t row = 0; row < places.rows(); ++row)
            if (places.place(row) == std::optional<Path>{Path{"/home/Dokumenty"}}) return row;

        return std::size_t{0};
    }();

    dynamic_cast<twa::TreeView&>(*space.active()->view()).list().current = dokumenty;
    Shown::settle(desk, scene);

    SAME(shown.folder().folder(), Path{"/home/Dokumenty"});

    const auto editor = [&shown] {
        auto* field = dynamic_cast<tal::Field*>(shown.screen->document()->focused());

        return field != nullptr && field->has_class("editor") ? field : nullptr;
    };
    auto& view = dynamic_cast<twa::TreeView&>(*space.active()->view());
    const std::size_t rows = view.list().extent();

    scene.press(Key{U'n', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    OUGHT(editor() != nullptr);
    SAME(view.list().edited(), std::optional<std::size_t>{dokumenty + 1});
    SAME(view.list().extent(), rows + 1);

    scene.press(Key{Code::escape});
    Shown::settle(desk, scene);

    OUGHT(editor() == nullptr);
    SAME(view.list().extent(), rows);

    scene.press(Key{U'n', Mods{.ctrl = true}});
    Shown::settle(desk, scene);
    scene.type("Nowe");
    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);

    OUGHT(there(desk, "/home/Dokumenty/Nowe"));
    SAME(tree->place(), std::optional<Path>{Path{"/home/Dokumenty/Nowe"}});

    scene.press(Key{Code::f2});
    Shown::settle(desk, scene);

    OUGHT(editor() != nullptr);

    if (tal::Field* field = editor()) {
        SAME(*field->text, std::string{"Nowe"});
        field->text = std::string{"Inne"};
    }

    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);

    OUGHT(there(desk, "/home/Dokumenty/Inne"));
    SAME(tree->place(), std::optional<Path>{Path{"/home/Dokumenty/Inne"}});

    scene.press(Key{U'c', Mods{.ctrl = true}});
    Shown::settle(desk, scene);
    tree->reveal(Path{"/home/Filmy"});
    Shown::settle(desk, scene);
    scene.press(Key{U'v', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    OUGHT(there(desk, "/home/Filmy/Inne"));

    tree->reveal(Path{"/home/Filmy/Inne"});
    Shown::settle(desk, scene);
    scene.press(*Key::from_string("Del"));
    Shown::settle(desk, scene);

    OUGHT(!there(desk, "/home/Filmy/Inne"));

    tree->reveal(Path{"/home/Filmy"});
    Shown::settle(desk, scene);
    scene.press(Key{U'd', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    OUGHT(shown.screen->options().favourites() == (std::vector<Path>{Path{"/home/Filmy"}}));
    SAME(tree->places().entry(0, 0).text, twa::said::tree::favourites());
    SAME(tree->places().entry(1, 0).text, twa::said::tree::trash());
    SAME(tree->places().entry(2, 0).text, std::string{"Filmy"});
    OUGHT(scene.where(twa::said::tree::favourites()).has_value());

    scene.press(Key{U's', Mods{.alt = true}});
    Shown::settle(desk, scene);

    SAME(tree->weight(Path{"/home/Filmy"}), (std::optional<std::optional<std::uint64_t>>{std::uint64_t{1500}}));
    OUGHT(scene.where(tal::text::size(1500)).has_value());

    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);

    SAME(space.active(), space.panes()[0]);
    SAME(shown.folder().folder(), Path{"/home/Filmy"});

    const std::optional<std::string> layout = shown.screen->layout();

    OUGHT(layout.has_value() && layout->find("\"tree\"") != std::string::npos);

    space.activate(*space.pane_of(*tree));
    scene.press(Key{U'd', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    OUGHT(shown.screen->options().favourites().empty());

    Scene again{{.screen = {120, 34}}};
    Shown back{desk, again, layout};
    TreeCard* kept = back.tree();

    OUGHT(kept != nullptr);
    OUGHT(kept->follower() != nullptr);
    SAME(kept->follower()->folder(), Path{"/home/Filmy"});
}

// The desktop and the downloads stand first among the favourites, by the names they are known by,
// then the system's trash, before the pinned folders (an empty one skipped, a known one not twice);
// the heading holds no folder and lies as deep as this computer. Ctrl+D leaves a known folder as it
// is and pins another with the cursor kept on it; the cursor stays on its row as folders open and
// close below, a look begun for a folder counts no more once the cursor leaves it, Enter brings the
// folder card back to the folder under the cursor, and Alt+S weighs the folders, not the volumes.
TRIAL("Tree: the known folders among the favourites, the rows kept in step") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    for (const char* one : {"/home/Desktop", "/home/Downloads", "/home/Filmy", "/home/Filmy/Seriale", "/home/Muzyka"}) desk.make_folder(one);

    desk.write_file("/home/Muzyka/a.mp3", std::string(300, 'x'));

    Shown shown{desk, scene, std::nullopt, R"({"tree": {"favourites": ["", "/home/Filmy", "/home/Desktop"]}})"};

    shown.folder().go(Path{"/home/Muzyka"});
    Shown::settle(desk, scene);
    scene.press(Key{U'd', Mods{.alt = true}});
    Shown::settle(desk, scene);

    TreeCard* tree = shown.tree();

    OUGHT(tree != nullptr);

    twa::Workspace& space = shown.screen->workspace();
    const twa::PlacesTree& places = tree->places();
    auto list = [&]() -> twa::PlacesView& { return dynamic_cast<twa::TreeView&>(*space.pane_of(*tree)->view()).list(); };

    OUGHT(shown.screen->options().favourites() == (std::vector<Path>{Path{"/home/Filmy"}, Path{"/home/Desktop"}}));
    SAME(places.first(), std::size_t{5});
    SAME(places.entry(1, 0).text, twa::said::tree::desktop());
    SAME(places.entry(2, 0).text, twa::said::tree::downloads());
    SAME(places.entry(3, 0).text, twa::said::tree::trash());
    SAME(places.place(3), std::optional<Path>{twa::trash_place()});
    SAME(places.entry(4, 0).text, std::string{"Filmy"});
    SAME(places.place(2), std::optional<Path>{Path{"/home/Downloads"}});
    OUGHT(!places.place(0).has_value());
    SAME(tree->place(), std::optional<Path>{Path{"/home/Muzyka"}});

    const std::optional<tal::Spot> heading = scene.where(twa::said::tree::favourites());
    const std::optional<tal::Spot> computer = scene.where(twa::said::folder::computer());

    OUGHT(heading.has_value() && computer.has_value());
    SAME(heading->x, computer->x);

    scene.press(Key{U'd', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    OUGHT(shown.screen->options().favourites() == (std::vector<Path>{Path{"/home/Filmy"}, Path{"/home/Desktop"}, Path{"/home/Muzyka"}}));
    SAME(tree->place(), std::optional<Path>{Path{"/home/Muzyka"}});
    OUGHT(*list().current >= places.first());
    SAME(places.entry(5, 0).text, std::string{"Muzyka"});

    list().current = std::size_t{1};
    Shown::settle(desk, scene);
    scene.press(Key{U'd', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    SAME(tree->place(), std::optional<Path>{Path{"/home/Desktop"}});
    SAME(shown.screen->options().favourites().size(), std::size_t{3});

    list().current = std::size_t{2};
    Shown::settle(desk, scene);
    tree->places_held()->open(places.first(), false);
    Shown::settle(desk, scene);

    SAME(*list().current, std::size_t{2});
    SAME(tree->place(), std::optional<Path>{Path{"/home/Downloads"}});

    tree->reveal(Path{"/home/Filmy"});
    Shown::settle(desk, scene);

    SAME(tree->place(), std::optional<Path>{Path{"/home/Filmy"}});

    const std::size_t filmy = *list().current;

    OUGHT(places.branch(filmy) == tal::Branch::closed);

    scene.press(Key{Code::right});
    Shown::settle(desk, scene);

    OUGHT(places.branch(filmy) == tal::Branch::open);
    SAME(places.place(filmy + 1), std::optional<Path>{Path{"/home/Filmy/Seriale"}});
    OUGHT(tree->entry().has_value());

    list().current = std::size_t{0};
    list().current = filmy;
    list().current = std::size_t{0};
    Shown::settle(desk, scene);

    OUGHT(!tree->entry().has_value());

    list().current = filmy;
    Shown::settle(desk, scene);
    shown.folder().go(Path{"/home/Muzyka"});
    Shown::settle(desk, scene);
    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);

    SAME(shown.folder().folder(), Path{"/home/Filmy"});

    space.activate(*space.pane_of(*tree));
    Shown::settle(desk, scene);
    scene.press(Key{U's', Mods{.alt = true}});
    Shown::settle(desk, scene);

    SAME(tree->weight(Path{"/home/Muzyka"}), (std::optional<std::optional<std::uint64_t>>{std::uint64_t{300}}));
    OUGHT(!tree->weight(Path{"/"}).has_value());
}

// The known folders found late, once the cursor stands on a folder, push its row down and the
// cursor goes with it.
TRIAL("Tree: the known folders found late, the cursor kept on its folder") {
    Desk desk;

    for (const char* one : {"/home/Desktop", "/home/Filmy"}) desk.make_folder(one);

    desk.slow->known_held = true;

    auto tree = std::make_shared<TreeCard>(tal::Port<tal::fs::Files>{desk.slow}, std::vector<Path>{});

    QUIETED(desk.loop);
    tree->reveal(Path{"/home/Filmy"});
    QUIETED(desk.loop);

    SAME(tree->place(), std::optional<Path>{Path{"/home/Filmy"}});
    SAME(tree->places().first(), std::size_t{0});

    desk.slow->thaw();
    QUIETED(desk.loop);

    SAME(tree->places().first(), std::size_t{3});
    SAME(tree->place(), std::optional<Path>{Path{"/home/Filmy"}});
}
