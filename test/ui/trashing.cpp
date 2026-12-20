#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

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

#include "desk.hpp"
#include "folder.hpp"
#include "operations.hpp"
#include "properties.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "workspace.hpp"

// The system's trash on the screen: reached from this computer, the tree and the foot; what it
// holds, by the names the entries had, where they were and when they were thrown away; entries
// given back where they were or elsewhere, copied out, removed for good and the trash emptied;
// entries carried into it thrown away.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::MouseButton;
using tal::Path;
using tal::Press;
using tal::Spot;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Operation;
using twa::Screen;
using twa::trial::Desk;

// A home of a folder (with a folder inside) and two files.
void furnish(Desk& desk) {
    desk.make_folder("/home/A");
    desk.make_folder("/home/A/inner");
    desk.write_file("/home/b.txt", "bee");
    desk.write_file("/home/c.txt", "sea!");
}

// Whether something stands at `where` on the disk of `desk`.
bool there(Desk& desk, const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value(); }

// A screen over the memory of `desk`, home at /home, shown on `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()), files(desk.memory) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(files, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes}, tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card shown in the pane numbered `number`.
    [[nodiscard]] FolderCard& folder(std::size_t number) const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[number - 1]->card()); }

    // Two panes side by side, the new one with a card of the home folder, the first active.
    void lay_side_by_side() const {
        twa::Workspace& space = screen->workspace();

        space.lay("cols2");

        for (twa::Pane* one : space.panes())
            if (one->cards().empty()) (void)space.add(std::make_shared<FolderCard>(files, Path{"/home"}), *one);

        space.activate(*space.panes().front());
    }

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

// Throws the entry named `name` of the folder card `card` into the trash with Del.
void throw_away(Desk& desk, Scene& scene, FolderCard& card, std::string_view name) {
    card.point(name);
    scene.wait(0ms);
    scene.press(Key{Code::remove});
    settle(desk, scene);
}

// The row of `card` named `name` (`FolderCard::names`), or none.
std::optional<std::size_t> row_named(const FolderCard& card, const std::string& name) {
    const std::vector<std::string> names = card.names();
    const auto found = std::find(names.begin(), names.end(), name);

    return found == names.end() ? std::nullopt : std::optional<std::size_t>{static_cast<std::size_t>(found - names.begin())};
}

// The text of the cell `column` of the row `row` of `card`.
std::string cell(const FolderCard& card, std::size_t row, std::size_t column) { return card.rows()->entry(row, column).text; }

}

// This computer shows the trash among the system's folders, with how much it holds; Enter goes in.
// The trash shows the entries the newest first, by the names they had, with where they were, when
// they were thrown away and their size (a folder's whole), "Restore" and "Empty the trash" at the
// foot of the card; an entry's path as text is where it was, its name the one it had; ".." leads
// back to this computer, the cursor on the trash. The icon at the foot of the screen takes the
// active folder card there, and the tree shows it among the favourites.
TRIAL("Trash: reached from this computer, the foot and the tree; what it holds, where from, when") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);
    desk.write_file("/home/A/inner/d.txt", "dd");

    Shown shown{desk, scene};
    FolderCard& card = shown.folder(1);

    throw_away(desk, scene, card, "b.txt");
    throw_away(desk, scene, card, "A");
    card.go(Path{});
    settle(desk, scene);

    const std::optional<std::size_t> place = row_named(card, twa::trash_place().text());

    OUGHT(place.has_value());
    SAME(cell(card, *place, 0), twa::said::computer::trash());
    SAME(cell(card, *place, 1), tal::text::size(5));

    card.pick(*place);
    settle(desk, scene);

    OUGHT(card.in_trash());
    SAME(card.title(), twa::said::folder::trash());
    SAME(card.rows()->rows(), std::size_t{3});
    SAME(cell(card, 1, 0), std::string{"A"});
    SAME(cell(card, 2, 0), std::string{"b.txt"});
    SAME(cell(card, 2, 1), Path{"/home"}.text());
    OUGHT(!cell(card, 2, 2).empty());
    SAME(cell(card, 1, 3), tal::text::size(2));
    SAME(cell(card, 2, 3), tal::text::size(3));
    OUGHT(scene.where(twa::said::folder::restore()).has_value());
    OUGHT(scene.where(twa::said::folder::empty_trash()).has_value());
    OUGHT(!card.rename());
    OUGHT(!card.make_folder());

    card.set_cursor(2);
    shown.screen->commands().find("copy-path")->run();
    settle(desk, scene);

    SAME(desk.clipboard->held, std::optional<std::string>{Path{"/home/b.txt"}.system_text()});

    shown.screen->commands().find("copy-name")->run();
    settle(desk, scene);

    SAME(desk.clipboard->held, std::optional<std::string>{"b.txt"});

    card.up();
    settle(desk, scene);

    OUGHT(card.computer());
    SAME(card.cursor(), *place);

    card.go(Path{"/home"});
    settle(desk, scene);

    const std::optional<Spot> icon = scene.where("✕ " + twa::said::commands::trash_go());

    OUGHT(icon.has_value());

    scene.click(*icon);
    settle(desk, scene);

    OUGHT(card.in_trash());

    scene.press(Key{U'd', Mods{.alt = true}});
    settle(desk, scene);

    OUGHT(scene.where(twa::said::tree::trash()).has_value());
}

// Enter gives an entry of the trash back where it was, into a folder made again when it is gone;
// Ctrl+Z throws it back into the trash and Ctrl+Y gives it back again, the trash shown following.
TRIAL("Trash: an entry given back where it was, taken back and given back again") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder(1);

    throw_away(desk, scene, card, "b.txt");
    card.go(Path{"/home/A"});
    settle(desk, scene);
    throw_away(desk, scene, card, "inner");
    desk.remove("/home/A");
    card.go(twa::trash_place());
    settle(desk, scene);

    card.point("b.txt");
    scene.wait(0ms);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(there(desk, "/home/b.txt"));
    SAME(desk.memory->trashed(), std::vector<Path>{Path{"/home/A/inner"}});
    SAME(card.rows()->rows(), std::size_t{2});

    card.point("inner");
    scene.wait(0ms);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(there(desk, "/home/A/inner"));
    OUGHT(desk.memory->trashed().empty());
    SAME(card.rows()->rows(), std::size_t{1});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(!there(desk, "/home/A/inner"));
    SAME(desk.memory->trashed(), std::vector<Path>{Path{"/home/A/inner"}});
    SAME(card.rows()->rows(), std::size_t{2});

    scene.press(Key{U'y', Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(there(desk, "/home/A/inner"));
    SAME(card.rows()->rows(), std::size_t{1});
}

// The properties of an entry of the trash name it and place it as it was before it was thrown away,
// not as the trash keeps it, tell when it was thrown away, and are only read: nothing in the trash
// changes, and nothing can be done to it from them.
TRIAL("Trash: the properties of an entry, as it was, only read") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder(1);

    throw_away(desk, scene, card, "b.txt");
    card.go(twa::trash_place());
    settle(desk, scene);
    card.point("b.txt");
    scene.wait(0ms);

    OUGHT(card.current().has_value() && !card.current()->where.parent().same(Path{"/home"}));

    shown.screen->commands().find("properties")->run();
    settle(desk, scene);

    twa::PropertiesCard* shown_card = nullptr;

    for (twa::Card* one : shown.screen->workspace().cards())
        if (auto* properties = dynamic_cast<twa::PropertiesCard*>(one)) shown_card = properties;

    OUGHT(shown_card != nullptr);

    if (shown_card == nullptr) return;

    const twa::PropertySheet& sheet = shown_card->sheet();
    const twa::SheetRow* name = twa::row_in(sheet, "file.name");
    const twa::SheetRow* where = twa::row_in(sheet, "file.where");
    const twa::SheetRow* thrown = twa::row_in(sheet, "file.thrown");

    OUGHT(name != nullptr && where != nullptr && thrown != nullptr);

    if (name == nullptr || where == nullptr || thrown == nullptr) return;

    SAME(name->value, std::string{"b.txt"});
    SAME(where->value, std::string{"/home"});
    OUGHT(!thrown->value.empty());
    SAME(sheet.head.title, std::string{"b.txt"});

    for (const twa::SheetSection& section : sheet.sections)
        for (const twa::SheetGroup& group : section.groups)
            for (const twa::SheetRow& row : group.rows) {
                OUGHT(row.kind == twa::RowKind::read);
                SAME(shown_card->state_of(row), twa::RowState::read);
            }

    card.go(Path{"/home"});
    settle(desk, scene);
    card.point("c.txt");
    settle(desk, scene);

    OUGHT(twa::row_in(shown_card->sheet(), "file.thrown") == nullptr);
    SAME(twa::row_in(shown_card->sheet(), "file.name")->kind, twa::RowKind::text);
}

// Del in the trash removes an entry for good, asking first in the class "error" with Cancel
// standing first; "Empty the trash" asks how many go and how much they hold, then removes all.
// Neither can be taken back.
TRIAL("Trash: an entry removed for good, and the trash emptied, each after asking") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder(1);

    throw_away(desk, scene, card, "b.txt");
    throw_away(desk, scene, card, "c.txt");
    throw_away(desk, scene, card, "A");
    card.go(twa::trash_place());
    settle(desk, scene);

    card.point("c.txt");
    scene.wait(0ms);
    scene.press(Key{Code::remove});
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::forms::erase_title()).has_value());
    OUGHT(shown.layers->top()->has_class("error"));

    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(desk.memory->trashed().size(), std::size_t{3});

    scene.press(Key{Code::remove});
    scene.wait(0ms);
    scene.press(Key{Code::tab, Mods{.shift = true}});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(desk.memory->trashed(), (std::vector<Path>{Path{"/home/b.txt"}, Path{"/home/A"}}));
    SAME(card.rows()->rows(), std::size_t{3});

    const std::optional<Spot> emptying = scene.where(twa::said::folder::empty_trash());

    OUGHT(emptying.has_value());

    scene.click(*emptying);
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::forms::empty_title()).has_value());
    OUGHT(scene.where(twa::said::forms::empty_said(2, "2", tal::text::size(3))).has_value());

    scene.press(Key{Code::tab, Mods{.shift = true}});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(desk.memory->trashed().empty());
    SAME(card.rows()->rows(), std::size_t{1});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(desk.memory->trashed().empty());
    OUGHT(!there(desk, "/home/b.txt"));
}

// An entry of the trash cut and pasted into a folder comes back there; one carried out of the trash
// onto another folder and moved there too. Entries carried onto the trash are thrown away, the
// words by the pointer naming the trash. One copied and pasted is copied under the name it had,
// the trash keeping it (the trash of the memory keeps its entries off its tree, so the copy itself
// is not tried here).
TRIAL("Trash: entries given back elsewhere, thrown in by carrying, copied out") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);

    Shown shown{desk, scene};

    shown.lay_side_by_side();
    settle(desk, scene);
    throw_away(desk, scene, shown.folder(1), "b.txt");
    throw_away(desk, scene, shown.folder(1), "c.txt");
    shown.folder(1).go(twa::trash_place());
    shown.folder(2).go(Path{"/home/A"});
    settle(desk, scene);

    twa::Workspace& space = shown.screen->workspace();

    shown.folder(1).point("b.txt");
    scene.wait(0ms);
    scene.press(Key{U'x', Mods{.ctrl = true}});
    space.activate(*space.panes()[1]);
    scene.press(Key{U'v', Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(there(desk, "/home/A/b.txt"));
    SAME(desk.memory->trashed(), std::vector<Path>{Path{"/home/c.txt"}});

    const std::optional<Spot> b = scene.where("b.txt");

    OUGHT(b.has_value());

    shown.document.mouse(Press::down, MouseButton::left, *b);
    shown.document.mouse(Press::move, MouseButton::left, Spot{b->x + 3, b->y + 2});
    shown.document.mouse(Press::move, MouseButton::left, Spot{25, 15});

    OUGHT(scene.where(twa::said::folder::trash()).has_value());

    shown.document.mouse(Press::up, MouseButton::left, Spot{25, 15});
    settle(desk, scene);

    OUGHT(!there(desk, "/home/A/b.txt"));
    SAME(desk.memory->trashed(), (std::vector<Path>{Path{"/home/c.txt"}, Path{"/home/A/b.txt"}}));

    space.activate(*space.panes()[0]);
    shown.folder(1).point("c.txt");
    scene.wait(0ms);

    const std::optional<Spot> c = scene.where("c.txt");

    OUGHT(c.has_value());

    shown.document.mouse(Press::down, MouseButton::left, *c);
    shown.document.mouse(Press::move, MouseButton::left, Spot{c->x + 3, c->y + 2});
    shown.document.mouse(Press::move, MouseButton::left, Spot{75, 15});
    shown.document.mouse(Press::up, MouseButton::left, Spot{75, 15});
    settle(desk, scene);
    scene.press(Key{static_cast<char32_t>(twa::said::forms::here_move::key())});
    settle(desk, scene);

    OUGHT(there(desk, "/home/A/c.txt"));
    SAME(desk.memory->trashed(), std::vector<Path>{Path{"/home/A/b.txt"}});

    shown.folder(1).point("b.txt");
    scene.wait(0ms);
    scene.press(Key{U'c', Mods{.ctrl = true}});
    space.activate(*space.panes()[1]);
    shown.folder(2).go(Path{"/home"});
    settle(desk, scene);
    scene.press(Key{U'v', Mods{.ctrl = true}});
    settle(desk, scene);

    const std::shared_ptr<Operation> copying = shown.screen->operations().all().back();

    OUGHT(copying->kind() == Operation::Kind::copy);
    OUGHT(copying->binned());
    SAME(copying->named(0), std::string{"b.txt"});
    OUGHT(copying->target() == std::optional<Path>{Path{"/home"}});
    SAME(desk.memory->trashed(), std::vector<Path>{Path{"/home/A/b.txt"}});
}
