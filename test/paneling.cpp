#include "twa/carddialog.hpp"
#include "twa/codecs.hpp"
#include "twa/foundingdialog.hpp"
#include "twa/history.hpp"
#include "twa/librarydialog.hpp"
#include "twa/plan.hpp"
#include "twa/removaldialog.hpp"
#include "twa/preferences.hpp"
#include "twa/setting.hpp"
#include "twa/panels.hpp"
#include "twa/finddialog.hpp"
#include "talcite/fs.hpp"
#include "twa/event.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <string>
#include <tuple>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/keybaritem.hpp"
#include "talcite/keybar.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/menuseparator.hpp"
#include "talcite/select.hpp"
#include "talcite/submenu.hpp"
#include "talcite/message.hpp"
#include "talcite/tick.hpp"
#include "talcite/meta.hpp"
#include "talcite/seam.hpp"
#include "xml.hpp"
#include <filesystem>
#include <fstream>
#include <system_error>
#include <thread>

#include "talcite/shape.hpp"
#include "twa/lang.hpp"
#include "twa/skins.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include <optional>

#include "journal.hpp"
#include "librarymenu.hpp"
#include "proving.hpp"
#include "stage.hpp"

namespace {

// The unfolded menu of the bar: the bar says which menu is current, and the menu whether it is
// unfolded.
talcite::ui::Menu* unfolded(const talcite::ui::Menubar& bar) {
    talcite::ui::Menu* one = bar.current();

    return one != nullptr && one->opened() ? one : nullptr;
}

using talcite::Snapshot;

// Writes a skin file `name` with the given content to the folder of user skins.
void planted(const std::string& name, const std::string& what) {
    std::error_code why;

    std::filesystem::create_directories(twa::skins::where(), why);

    std::ofstream output{twa::skins::where() / (name + ".json"), std::ios::binary};

    output << what;
}

namespace stdfs = std::filesystem;

// A folder with a file and a subfolder, fresh on every call, as in the browsing trials.
stdfs::path nook() {
    const stdfs::path made = nooked("twa-ekran");

    stdfs::create_directories(made / "podkatalog");

    std::ofstream{made / "plik.txt"} << "abc";

    return made;
}

// Whether the panel has reached the folder `until` and read its entries (in a library also its
// shelf items), turning the loop meanwhile.
bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty() && !one.shelving(); });
}

// A button by its text, anywhere under the node, the way a person sees it.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text)
        return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// A press through the root, the way a person makes it: focus on the button and Enter. `Root` keeps
// removed nodes alive until the end of the event, and Add and Edit in the options close the window
// they stand in; calling `pick()` directly would bypass the root, and the event would travel up
// through a window already released.
void pressed(talcite::ui::Root& top, talcite::ui::Button& one) {
    one.focus();

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    (void)top.dispatch(enter);
}

// Collects every node of type `T` under the node, depth first.
template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* one = dynamic_cast<T*>(&under)) into.push_back(one);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered<T>(*under.children()[at], into);
}

// Every node of type `T` under the node, depth first.
template <typename T>
std::vector<T*> all(talcite::ui::Node& under) {
    std::vector<T*> made;

    gathered<T>(under, made);

    return made;
}

// The text of a key-bar field, or "<none>" when there is no such field.
std::string labeled(const twa::ui::Panels& one, std::size_t which) {
    const auto& items = one.keybar()->items();

    return which < items.size() ? items[which]->text() : std::string{"<none>"};
}

// Whether the key-bar field exists and is enabled.
bool abled(const twa::ui::Panels& one, std::size_t which) {
    const auto& items = one.keybar()->items();

    return which < items.size() && items[which]->enabled();
}

// The library window opens after recognition on the pool, and the message about a failed write
// after the disk refuses, so the loop has to turn before the curtain shows anything.
bool opened(talcite::Loop& loop, const twa::ui::Panels& one) {
    return awaited(loop, [&one] { return one.modals()->current() != nullptr; });
}

}

TRIAL("Screen: menu bar at the top, panels in the middle, command line, key bar at the bottom") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    one.left()->hold("/lewy", {});
    one.right()->hold("/prawy", {});

    const Snapshot made = one.render({{0, 0}, {80, 24}});

    // Row 0: menu titles.
    const std::string top = read(made, 0);

    ought(top.find("Left") != std::string::npos);
    ought(top.find("File") != std::string::npos);
    ought(top.find("Right") != std::string::npos);

    // Row 1: the top edges of both panels, each half the width, with the path as the title.
    const std::string edge = read(made, 1);

    same(made.at({0, 1}).letter, U'┌');
    same(made.at({39, 1}).letter, U'┐');
    same(made.at({40, 1}).letter, U'┌');
    same(made.at({79, 1}).letter, U'┐');
    ought(edge.find("/lewy") != std::string::npos);
    ought(edge.find("/prawy") != std::string::npos);

    // Row 2: the column headers in both panels.
    const std::string head = read(made, 2);

    ought(head.find("Name") != std::string::npos);
    ought(head.find("Size") != std::string::npos);
    ought(head.find("Modify time") != std::string::npos);

    // Row 20: the bottom edges; 21: the hint line; 22: the command line; 23: the key bar. As in
    // layout.c of MC: the panels' height is `lines - menubar - message - command - keybar`.
    same(made.at({0, 20}).letter, U'└');
    same(made.at({79, 20}).letter, U'┘');
    same(read(made, 21), std::string{});

    const std::string bottom = read(made, 23);

    ought(bottom.find("1") != std::string::npos && bottom.find("Help") != std::string::npos);
    ought(bottom.find("10") != std::string::npos && bottom.find("Quit") != std::string::npos);
}

TRIAL("Screen: the left panel has the focus from the start") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    ought(one.left()->table()->focused());
}

TRIAL("Screen: F10 quits with the focus in a panel and in the command line") {
    twa::Settings settings;

    int ended = 0;

    twa::ui::Panels one{settings};

    const talcite::ui::Hook heard_quit = one.on<twa::ui::QuitEvent>([&ended](twa::ui::QuitEvent&) {
        ++ended;

        return true;
    });

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent first{talcite::ui::Key{talcite::ui::Code::f10}};

    ought(one.dispatch(first));
    same(ended, 1);

    one.command()->focus();

    talcite::ui::KeyEvent second{talcite::ui::Key{talcite::ui::Code::f10}};

    ought(one.dispatch(second));
    same(ended, 2);
}

TRIAL("Screen: the panel's path is its title") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    one.left()->hold("/home/user", {});

    same(talcite::fs::to_string(one.left()->where()), std::string{"/home/user"});
    same(one.left()->title(), std::string{"/home/user"});
}

TRIAL("Screen: Tab moves to the other panel and back") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    ought(one.left()->table()->focused());

    talcite::ui::KeyEvent first{talcite::ui::Key{talcite::ui::Code::tab}};

    ought(one.dispatch(first));
    ought(one.right()->table()->focused());
    same(one.right()->role(), std::string{"twa.panel.focus"});
    same(one.left()->role(), std::string{"twa.panel"});

    talcite::ui::KeyEvent second{talcite::ui::Key{talcite::ui::Code::tab}};

    ought(one.dispatch(second));
    ought(one.left()->table()->focused());

    // From the command line Tab also goes to a panel: to the one that is not the right one, the
    // left.
    one.command()->focus();

    talcite::ui::KeyEvent third{talcite::ui::Key{talcite::ui::Code::tab}};

    ought(one.dispatch(third));
    ought(one.right()->table()->focused());
}

// Entering the bar from the keyboard, fully and not halfway. F9 takes the bar folded, and the
// letter of a title unfolds its menu with one press. If F9 unfolded the first menu at once, an open
// `Left` would swallow L, F and R for its own items, so three title letters out of five would be
// out of reach.
//
// The trial first asks about a letter with the bar idle, because that half of the mechanism is the
// easiest one to lose while fixing the other: F over a panel must not unfold `File`; it goes to the
// command line, and Esc takes it away again.
TRIAL("Screen: F9 enters the bar, and a title's letter unfolds its menu") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent early{talcite::ui::Key{U'F'}};

    (void)one.dispatch(early);

    ought(unfolded(*one.menubar()) == nullptr);
    same(one.command()->text(), std::string{"F"});

    talcite::ui::KeyEvent cleared{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(cleared));
    ought(one.command()->text().empty());
    ought(one.left()->table()->focused());

    talcite::ui::KeyEvent pull{talcite::ui::Key{talcite::ui::Code::f9}};

    ought(one.dispatch(pull));

    // The bar is active but nothing is unfolded: this is the state in between.
    same(one.menubar()->current(), one.menubar()->menus()[0].get());
    ought(unfolded(*one.menubar()) == nullptr);
    ought(!one.menubar()->expanded());

    // `File` stands second, and its letter now reaches the title, because no item swallows it.
    talcite::ui::KeyEvent letter{talcite::ui::Key{U'F'}};

    ought(one.dispatch(letter));
    same(unfolded(*one.menubar()), one.menubar()->menus()[1].get());
    ought(one.menubar()->expanded());

    // Every title has its own letter, and none repeats.
    const std::vector<talcite::ui::Key> these{
        talcite::ui::Key{U'L'}, talcite::ui::Key{U'F'}, talcite::ui::Key{U'C'},
        talcite::ui::Key{U'O'}, talcite::ui::Key{U'R'}};

    for (std::size_t which = 0; which < these.size(); ++which)
        ought(one.menubar()->menus()[which]->keys().contains(these[which]));

    // F9 again closes, as in MC.
    talcite::ui::KeyEvent again{talcite::ui::Key{talcite::ui::Code::f9}};

    ought(one.dispatch(again));
    ought(unfolded(*one.menubar()) == nullptr);
    ought(one.left()->table()->focused());
}

// The F9 field in the key bar and the F9 key are one way in. Both take the bar folded; clicking the
// field must not unfold `Left`. The trials press keys rather than click fields, so this one checks
// the field separately.
TRIAL("Screen: the F9 field of the key bar takes the bar folded and closes it, like the key") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    const auto& fields = one.keybar()->items();

    ought(fields.size() >= 9);

    const std::shared_ptr<talcite::ui::KeyBarItem> pull = fields[8];

    ought(pull->keys().contains(talcite::ui::Key{talcite::ui::Code::f9}));

    pull->pick();

    same(one.menubar()->current(), one.menubar()->menus()[0].get());
    ought(unfolded(*one.menubar()) == nullptr);
    ought(!one.menubar()->expanded());
    ought(!one.left()->table()->focused());

    pull->pick();

    ought(one.menubar()->current() == nullptr);
    ought(one.left()->table()->focused());
}

// Items take precedence over titles; what matters is when the titles get a say at all. With a menu
// unfolded, F belongs to Filter… rather than to the title `File`; with it folded, it belongs to the
// title. Midnight Commander separates the same thing with a single variable, is_dropped:
// menubar_try_exec_menu asks the items, menubar_try_drop_menu asks the titles, never both at once.
TRIAL("Screen: with a menu unfolded a letter belongs to an item, not to a title") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent pull{talcite::ui::Key{talcite::ui::Code::f9}};

    ought(one.dispatch(pull));

    talcite::ui::KeyEvent drop{talcite::ui::Key{talcite::ui::Code::down}};

    ought(one.dispatch(drop));
    same(unfolded(*one.menubar()), one.menubar()->menus()[0].get());

    // `Left` has an item on F (Filter…), so the letter does not move to the title `File`.
    talcite::ui::KeyEvent letter{talcite::ui::Key{U'F'}};

    ought(one.dispatch(letter));
    ought(unfolded(*one.menubar()) != one.menubar()->menus()[1].get());
}

// The `Left` and `Right` menus as in MC: five modes, a separator, Library as a folder and four
// settings, a separator, three
// connections, a separator, and before Rescan the items of twa's own, This computer and Go to...,
// with a separator. Above them all stands the Library submenu of that panel, with a separator. The
// active letter from a separate `Lang` entry goes into the item's keys, and the hint tells the
// page's key.
TRIAL("Screen: Left and Right have items as in MC, with the active letter in the keys") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    const std::vector<std::shared_ptr<talcite::ui::Menu>>& menus = one.menubar()->menus();

    same(menus.size(), std::size_t{5});

    for (const std::size_t which : {std::size_t{0}, std::size_t{4}}) {
        const talcite::ui::Menu& menu = *menus[which];

        same(menu.children().many(), std::size_t{22});

        const auto* deeper = dynamic_cast<const talcite::ui::Submenu*>(menu.children()[0].get());
        const auto* first = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[2].get());
        const auto* bare = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[8].get());
        const auto* computer = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[18].get());
        const auto* destination = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[19].get());
        const auto* last = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[21].get());

        ought(deeper != nullptr && first != nullptr && last != nullptr && computer != nullptr && destination != nullptr);

        if (deeper == nullptr || computer == nullptr || destination == nullptr) continue;

        same(deeper->text(), std::string{"Library"});
        ought(deeper->keys().contains(talcite::ui::Key{U'b'}));
        same(first->text(), std::string{"File listing"});
        same(last->text(), std::string{"Rescan"});
        ought(first->keys().contains(talcite::ui::Key{U'g'}));
        ought(dynamic_cast<const talcite::ui::MenuSeparator*>(menu.children()[1].get()) != nullptr);
        ought(dynamic_cast<const talcite::ui::MenuSeparator*>(menu.children()[7].get()) != nullptr);
        ought(dynamic_cast<const talcite::ui::MenuSeparator*>(menu.children()[20].get()) != nullptr);

        // Library as a folder carries its mark of the state, unchecked to start with.
        ought(bare != nullptr && bare->text() == "Library as a folder" && bare->checked() == std::optional<bool>{false});

        same(computer->text(), std::string{"This computer"});
        same(computer->hint(), std::string{which == 0 ? "Alt+F1" : "Alt+F2"});
        ought(computer->keys().contains(talcite::ui::Key{U'c'}));
        same(destination->text(), std::string{"Go to…"});
        same(destination->hint(), std::string{"Ctrl+G"});
        ought(destination->keys().contains(talcite::ui::Key{U'o'}));

        // Panelize, Listing format, Encoding and the three connections do nothing yet, so they
        // stand dimmed; the working items, Tree among them, stay live.
        for (const std::size_t at : {6, 9, 12, 14, 15, 16}) {
            const auto* dead = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[at].get());

            ought(dead != nullptr && !dead->enabled());
        }

        for (const std::size_t at : {0, 2, 3, 4, 5, 10, 11, 18, 19, 21}) {
            const auto* working = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[at].get());

            ought(working != nullptr && working->enabled());
        }

        // The Library submenu: founding, settings, history and the trash; tidying up, recognizing
        // and the card; undo and redo; removal; each with its letter and, where it has one, its
        // key.
        const talcite::ui::Menu& list = deeper->menu();

        same(list.children().many(), std::size_t{13});

        for (const std::size_t at : {4, 8, 11})
            ought(dynamic_cast<const talcite::ui::MenuSeparator*>(list.children()[at].get()) != nullptr);

        for (const auto& [at, text, key, hint] :
             {std::tuple{0, "New library…", U'e', ""}, std::tuple{1, "Library settings…", U'L', ""},
              std::tuple{2, "Library history…", U'h', ""}, std::tuple{3, "Library trash…", U'a', ""},
              std::tuple{5, "Tidy up…", U'T', "Alt+T"}, std::tuple{6, "Recognize as…", U'g', ""},
              std::tuple{7, "Card…", U'C', "Alt+C"}, std::tuple{9, "Undo", U'n', "Ctrl+Z"},
              std::tuple{10, "Redo", U'R', "Ctrl+Y"}, std::tuple{12, "Remove library…", U'm', ""}}) {
            const auto* item = dynamic_cast<const talcite::ui::MenuItem*>(list.children()[static_cast<std::size_t>(at)].get());

            ought(item != nullptr);

            if (item == nullptr) continue;

            same(item->text(), std::string{text});
            same(item->hint(), std::string{hint});
            ought(item->keys().contains(talcite::ui::Key{key}));
        }
    }

    // `Command` has seven items: User menu (a second way to F2), Directory tree, Mailboxes...,
    // Share..., Accept invitation..., Sharing... and Screen list (Alt and the backquote),
    // because only these have something to do: swapping panels, finding a file and comparing
    // folders do not exist yet, and the commands of a library live in the Library submenu.
    same(menus[2]->children().many(), std::size_t{7});

    const auto* user = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[0].get());

    ought(user != nullptr);
    same(user->text(), std::string{"User menu"});
    same(user->hint(), std::string{"F2"});
    ought(user->keys().contains(talcite::ui::Key{U'U'}));

    const auto* tree = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[1].get());

    ought(tree != nullptr && tree->enabled());
    same(tree->text(), std::string{"Directory tree"});
    ought(tree->keys().contains(talcite::ui::Key{U'D'}));

    const auto* mailed = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[2].get());

    ought(mailed != nullptr);
    same(mailed->text(), std::string{"Mailboxes…"});
    ought(mailed->keys().contains(talcite::ui::Key{U'M'}));

    for (const auto& [at, text, key] : {std::tuple{3, "Share…", U'a'}, std::tuple{4, "Accept invitation…", U'c'},
                                         std::tuple{5, "Sharing…", U'h'}}) {
        const auto* shared = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[static_cast<std::size_t>(at)].get());

        ought(shared != nullptr);

        if (shared == nullptr) continue;

        same(shared->text(), std::string{text});
        ought(shared->keys().contains(talcite::ui::Key{key}));
    }

    const auto* listed = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[6].get());

    ought(listed != nullptr);
    same(listed->text(), std::string{"Screen list"});
    same(listed->hint(), std::string{"Alt+`"});
    ought(listed->keys().contains(talcite::ui::Key{U'S'}));

    same(menus[3]->children().many(), std::size_t{2});

    const auto* about = dynamic_cast<const talcite::ui::MenuItem*>(menus[3]->children()[1].get());

    ought(about != nullptr);
    same(about->text(), std::string{"About…"});
    ought(about->keys().contains(talcite::ui::Key{U'A'}));
}

// The `File` menu as in MC, with opening first: Open and Open with..., a separator, six actions
// from the key bar with pasting files among them, stopping the file operations, a separator, three
// selections, a separator, quit. Not one of them is new: each works under its own key, and the menu
// is a second way into the same action, which is why the hint column carries exactly that key.
// Stopping is live only while something runs.
TRIAL("Screen: File has the key bar's actions, and the hint carries their key") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    const talcite::ui::Menu& menu = *one.menubar()->menus()[1];

    same(menu.children().many(), std::size_t{18});

    const auto* open = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[0].get());
    const auto* with = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[1].get());
    const auto* first = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[3].get());
    const auto* last = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[17].get());

    ought(open != nullptr && with != nullptr && first != nullptr && last != nullptr);
    same(open->text(), std::string{"Open"});
    same(open->hint(), std::string{"Enter"});
    same(with->text(), std::string{"Open with…"});
    same(with->hint(), std::string{"Shift+Enter"});
    same(first->text(), std::string{"View"});
    same(last->text(), std::string{"Quit"});

    ought(open->keys().contains(talcite::ui::Key{U'O'}));
    ought(first->keys().contains(talcite::ui::Key{U'V'}));

    // The separators stand after opening, after the key-bar actions and after the selections.
    ought(dynamic_cast<const talcite::ui::MenuSeparator*>(menu.children()[2].get()) != nullptr);
    ought(dynamic_cast<const talcite::ui::MenuSeparator*>(menu.children()[12].get()) != nullptr);
    ought(dynamic_cast<const talcite::ui::MenuSeparator*>(menu.children()[16].get()) != nullptr);

    const auto* unpack = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[7].get());

    ought(unpack != nullptr);
    same(unpack->text(), std::string{"Unpack…"});
    same(unpack->hint(), std::string{});

    const auto* stop = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[11].get());

    ought(stop != nullptr);
    same(stop->text(), std::string{"Stop file operations"});
    same(stop->hint(), std::string{"Ctrl+X A"});
    ought(!stop->enabled());

    const auto* paste = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[8].get());

    ought(paste != nullptr);
    same(paste->text(), std::string{"Paste files"});
    same(paste->hint(), std::string{"Ctrl+V"});

    const auto* mkdir = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[9].get());

    ought(mkdir != nullptr);
    same(mkdir->text(), std::string{"Mkdir"});
    same(mkdir->hint(), std::string{"F7"});
}

// A menu item has to lead to the action, not announce it, so we ask what happens after it is
// picked, not about the text alone. Mkdir opens the same window as F7.
TRIAL("Screen: Mkdir from the File menu opens the folder name window") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    auto* mkdir =
        dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[1]->children()[9].get());

    ought(mkdir != nullptr);

    mkdir->pick();

    ought(one.modals()->current() != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "directory"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);
}

// View and Edit in the menu open the viewer and the editor, not just switch the key bar. A
// trial that checked only the texts would not notice items that promise a viewer they never open.
TRIAL("Screen: View and Edit from the File menu open the viewer and the editor") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    // Row 2 is plik.txt (after .. and podkatalog).
    one.left()->table()->which(2);

    auto* view = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[1]->children()[3].get());
    auto* edit = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[1]->children()[4].get());

    ought(view != nullptr && edit != nullptr);

    // The viewer and the editor are separate screens: the items only say which file.
    std::vector<stdfs::path> viewed;
    std::vector<stdfs::path> asked;

    const talcite::ui::Hook heard_view = one.on<twa::ui::ViewEvent>([&viewed](twa::ui::ViewEvent& what) {
        viewed.push_back(what.where());

        return true;
    });

    const talcite::ui::Hook heard_edit = one.on<twa::ui::EditEvent>([&asked](twa::ui::EditEvent& what) {
        asked.push_back(what.where());

        return true;
    });

    view->pick();

    same(viewed.size(), std::size_t{1});
    same(viewed[0], where / "plik.txt");
    ought(asked.empty());

    edit->pick();

    same(viewed.size(), std::size_t{1});
    same(asked.size(), std::size_t{1});
    same(asked[0], where / "plik.txt");
}

// The same from the other side: `Quit` in the menu announces the end just like F10, because it
// calls the same `Panels::quit`.
TRIAL("Screen: Quit from the File menu announces the end of the program") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    int ended = 0;

    const talcite::ui::Hook heard_quit = one.on<twa::ui::QuitEvent>([&ended](twa::ui::QuitEvent&) {
        ++ended;

        return true;
    });

    (void)one.render({{0, 0}, {80, 24}});

    auto* leaving =
        dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[1]->children()[17].get());

    ought(leaving != nullptr);

    leaving->pick();

    same(ended, 1);
}

// The `Preferences` window from the `Options` menu: one window with a list of sections, open on
// `appearance`. Esc closes it without a trace in the settings. OK without changes leaves no trace
// either: the file keeps only departures from the defaults, and "I deliberately set what was there
// anyway" is not a departure. Color depth and characters live in the library's `Setup`, so
// `SetupEvent` goes out only when they have changed.
TRIAL("Screen: Options from the menu opens the window on appearance, Esc and OK without changes leave no trace") {
    twa::Settings settings;

    shipped("twilight-dark");

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    const auto& menu = *one.menubar()->menus()[3];

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(menu.children()[0].get());

    ought(wanted != nullptr);
    same(wanted->text(), std::string{"Options…"});
    ought(wanted->keys().contains(talcite::ui::Key{U'O'}));

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    ought(one.modals()->current() != nullptr);

    const Snapshot shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Options"));
    ought(anywhere(shown, "Appearance"));
    ought(anywhere(shown, "Skin"));
    ought(anywhere(shown, "Colors"));
    ought(anywhere(shown, "Characters"));
    ought(anywhere(shown, "Find…"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);
    ought(!settings.changed("appearance", "skin"));

    int heard = 0;

    const talcite::ui::Hook heard_setup = one.on<twa::ui::SetupEvent>([&heard](twa::ui::SetupEvent&) {
        ++heard;

        return true;
    });

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    // Enter in the Find field is OK: the focus stands there on opening, so the letter O would go
    // into the search.
    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(ok));
    ought(one.modals()->current() == nullptr);

    ought(!settings.changed("appearance", "skin"));
    ought(!settings.changed("appearance", "colors"));
    same(heard, 0);

    // A change of color depth through the window: `SetupEvent` goes out once, and the value lands
    // in the file.
    wanted->pick();
    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    settings.set("appearance", "colors", "rgb");
    window->revert();

    ought(one.dispatch(ok));

    same(settings.get<std::string>("appearance", "colors"), std::string{"rgb"});
    same(heard, 1);

    // Images also live in `Setup`: a change retunes the terminal at once.
    wanted->pick();
    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    settings.set("appearance", "pictures", "sextants");
    window->revert();

    ought(one.dispatch(ok));

    same(settings.get<std::string>("appearance", "pictures"), std::string{"sextants"});
    same(heard, 2);
}

// Columns from the options window reach the panels after OK, without a restart, like `hidden` and
// `only`: the panels visit their folders again, and the sieve counts the columns from the settings.
TRIAL("Screen: OK in Options with new columns changes the panel's header") {
    twa::Settings settings;

    shipped("twilight-dark");

    talcite::Loop loop;

    const stdfs::path where = nook();

    twa::ui::Panels one{settings};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    // The header of the left panel: the row under the frame, the left half of the screen.
    const auto header = [&one] { return read(one.render({{0, 0}, {80, 24}}), 2).substr(0, 40); };

    ought(header().find("Size") != std::string::npos);
    ought(header().find("Year") == std::string::npos);

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    settings.set("panel", "columns", std::vector<std::string>{"name", "year"});
    window->revert();

    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(ok));

    // The visits go through the pool: we turn the loop until the header changes.
    ought(awaited(loop, [&] { return header().find("Year") != std::string::npos; }));
    ought(header().find("Size") == std::string::npos);
}

// The default order in Options is a decision about both panels: a new one replaces the order each
// panel kept, while OK with the default unchanged leaves the order of each panel as it was.
TRIAL("Screen: a new default order in Options sorts both panels, an unchanged one leaves them") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    one.left()->sort(twa::ui::Sort{twa::ui::Order::size, true, false, false});

    // Opens Options from the menu and confirms them, after `changed` has its say on the draft.
    const auto confirmed = [&](const std::function<void()>& changed) {
        auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

        ought(wanted != nullptr);

        wanted->pick();

        ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

        auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

        ought(window != nullptr);

        changed();
        window->revert();

        talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

        ought(one.dispatch(ok));
        ought(one.modals()->current() == nullptr);
    };

    confirmed([] {});

    ought(one.left()->sort().order == twa::ui::Order::size);
    ought(one.left()->sort().reverse);
    ought(one.right()->sort().order == twa::ui::Order::name);

    confirmed([&settings] { settings.set("panel", "sort", std::string{"written"}); });

    ought(one.left()->sort().order == twa::ui::Order::modified);
    ought(!one.left()->sort().reverse);
    ought(one.right()->sort().order == twa::ui::Order::modified);
}

// "Drop down menus" as in MC: by default F9 takes the bar with the title alone; with the flag it
// unfolds the first menu at once, and the flag takes effect after OK in the options, without a
// restart.
TRIAL("Screen: appearance.dropdown unfolds the menu on F9 and takes effect after OK in Options") {
    twa::Settings settings;

    shipped("twilight-dark");

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    ought(!one.menubar()->dropdown());

    talcite::ui::KeyEvent pull{talcite::ui::Key{talcite::ui::Code::f9}};
    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(pull));
    ought(one.menubar()->current() != nullptr);
    ought(unfolded(*one.menubar()) == nullptr);
    ought(one.dispatch(escape));

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    settings.set("appearance", "dropdown", true);
    window->revert();

    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(ok));
    ought(one.menubar()->dropdown());

    ought(one.dispatch(pull));
    ought(unfolded(*one.menubar()) == one.menubar()->menus()[0].get());
    ought(one.dispatch(escape));

    settings.reset();

    // From the start too: a new screen reads the flag from the store.
    settings.set("appearance", "dropdown", true);

    twa::ui::Panels other{settings};

    (void)other.render({{0, 0}, {80, 24}});

    ought(other.menubar()->dropdown());
}

// Saving a choice is not the same as putting it on, and the latter has to be asked about
// separately, because that is what is visible. The skin goes onto the root after OK, even before
// the settings file touches the disk. The value enters the window behind its back through
// `revert()`, because the window takes its values from the store, just as a choice from the list
// would.
TRIAL("Screen: OK in Options puts the chosen skin on the root, not only saves it") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    planted("proba", R"({"styles":{"twa.normal":{"foreground":"brightred"}}})");

    (void)one.render({{0, 0}, {80, 24}});

    ought(one.skin().style("talcite.normal").foreground.transparent);

    auto* wanted =
        dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    settings.set("appearance", "skin", "proba");
    window->revert();

    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(ok));

    // The pool reads the skin; it goes on when it arrives.
    ought(awaited(loop, [&one] { return !one.skin().style("talcite.normal").foreground.transparent; }));

    const talcite::Style got = one.skin().style("talcite.normal");

    ought(!got.foreground.transparent);
    same(static_cast<int>(got.foreground.red), 255);
    same(static_cast<int>(got.foreground.green), 0);

    std::error_code why;

    std::filesystem::remove(twa::skins::where() / "proba.json", why);
}

// The list in the window shows what stands in the settings even when that skin's file is missing;
// otherwise the window would quietly switch the user to the first one at hand, and OK would make it
// stick. OK on a skin without a file saves it (that is what the user decided) and says in a message
// with the file name that it could not be put on.
TRIAL("Screen: Options shows the chosen skin even when its file is missing") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    settings.set("appearance", "skin", "nie-ma-takiej");

    (void)one.render({{0, 0}, {80, 24}});

    auto* wanted =
        dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    ought(anywhere(one.render({{0, 0}, {80, 24}}), "nie-ma-takiej"));

    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(ok));

    same(settings.get<std::string>("appearance", "skin"), std::string{"nie-ma-takiej"});
    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "Cannot read the skin file"); }));
}

// --- Shelf --------------------------------------------------------------------------------------

// A folder on a shelf gets its lens together with its content, in one `hold`, through the loop.
// Without a shelf in the settings the same folder is an ordinary folder and `item()` is silent.
TRIAL("Screen: visit on a shelf gives the panel items, outside a shelf it does not") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "x";

    twa::ui::Panels one{settings};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));
    ought(one.left()->items().empty());
    ought(!one.left()->shelved());

    twa::shelf::founded(twa::shelf::Library{where, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}, twa::codecs::json()).get();

    one.visit(one.left(), where / "podkatalog");

    ought(turned(loop, *one.left(), where / "podkatalog"));
    ought(one.left()->shelved());
    ought(one.left()->items().empty());

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));
    ought(one.left()->shelved());
    same(one.left()->items().size(), std::size_t{1});
    same(one.left()->items().front().card.identity.title, std::string{"Heat"});
}

namespace {

// An XML codec that lets the first `allowed` readings through and holds the rest until it is let
// through (`open`), so that a trial sees the panel while the shelf scan is still under way.
class Gated final : public talcite::Codec<talcite::xml::Document> {
public:
    std::atomic<bool> open{false};
    std::atomic<int> allowed{0};

    // The codec's name.
    [[nodiscard]] std::string_view name() const override { return "gated pugixml"; }

    // Reads as pugixml does, the first `allowed` times at once and afterwards once let through.
    [[nodiscard]] std::string decode(const talcite::Bytes& given, talcite::xml::Document& into) override {
        if (allowed.fetch_sub(1) <= 0)
            while (!open) std::this_thread::sleep_for(std::chrono::milliseconds{1});

        return real_->decode(given, into);
    }

    // Writes as pugixml does.
    [[nodiscard]] std::string encode(const talcite::xml::Document& given, talcite::Bytes& into) override {
        return real_->encode(given, into);
    }

private:
    std::shared_ptr<talcite::Codec<talcite::xml::Document>> real_ = talcite::adapters::pugixml::codec();
};

// Lets the gate through when it goes out of scope, however the trial ends.
struct Opened {
    Gated& gate;

    // Opens the gate.
    ~Opened() { gate.open = true; }
};

}

// The memory of a library: a visit leaves in it the rows and the NFOs read, in the file under the
// folder given; the next session shows the titles from it at once, while the scan, held here by the
// codec, has not brought a single item yet, and the scan then confirms them. Without a folder for
// the memory nothing is written.
TRIAL("Screen: the memory of a library gives the titles at once, and the scan confirms them") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();
    const stdfs::path memory = nooked("pamiec");

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "x";
    std::ofstream{where / "Heat (1995)" / "Heat (1995).nfo"} << "<movie><title>Gorączka</title><year>1995</year></movie>";
    std::ofstream{where / "Alien (1979).mkv"} << "x";

    stdfs::create_directories(where / "Show (2001)" / "Season 01", why);

    std::ofstream{where / "Show (2001)" / "Season 01" / "Show S01E01.mkv"} << "x";

    twa::shelf::founded(twa::shelf::Library{where, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}, twa::codecs::json()).get();

    const stdfs::path file = twa::shelf::recall_file(memory, where);

    {
        twa::ui::Panels first{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

        first.visit(first.left(), where);

        ought(turned(loop, *first.left(), where));
        same(first.left()->items().size(), std::size_t{3});
        ought(!stdfs::exists(file));
    }

    {
        twa::ui::Panels first{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

        first.recall_at(memory);
        first.visit(first.left(), where);

        ought(turned(loop, *first.left(), where));
        ought(awaited(loop, [&file] { return stdfs::exists(file); }));
    }

    const twa::shelf::Recall kept = twa::shelf::read_recall(file, twa::codecs::json());

    ought(kept.rows.contains(twa::shelf::relative_to(where, where)));
    same(kept.notes.size(), std::size_t{1});

    // An entry whose date or size has changed since gets nothing from the memory.
    stdfs::last_write_time(where / "Show (2001)", stdfs::last_write_time(where / "Show (2001)", why) + std::chrono::hours{1}, why);

    std::ofstream{where / "Alien (1979).mkv", std::ios::app} << "more";

    const auto gate = std::make_shared<Gated>();

    // Should the trial end early, the gate opens on the way out, before the pool is joined.
    const Opened opened{*gate};

    twa::ui::Panels next{settings, twa::codecs::Xml{gate}};

    next.recall_at(memory);
    next.visit(next.left(), where);

    ought(awaited(loop, [&next, &where] { return next.left()->where() == where && !next.left()->entries().empty(); }));

    const Snapshot held = next.render({{0, 0}, {120, 20}});

    ought(next.left()->shelving());
    ought(next.left()->items().empty());
    ought(next.left()->remembered(where / "Heat (1995)") != nullptr);
    same(next.left()->remembered(where / "Heat (1995)")->title, std::string{"Gorączka"});
    ought(next.left()->remembered(where / "Show (2001)") == nullptr);
    ought(next.left()->remembered(where / "Alien (1979).mkv") == nullptr);
    ought(anywhere(held, "Gorączka"));

    gate->open = true;

    ought(turned(loop, *next.left(), where));
    same(next.left()->items().size(), std::size_t{3});
    ought(anywhere(next.render({{0, 0}, {120, 20}}), "Gorączka"));

    // A folder inside keeps its own rows; once it is gone from the library, the next scan of the
    // folder above takes them out of the memory.
    const stdfs::path show = twa::shelf::relative_to(where, where / "Show (2001)");

    next.visit(next.left(), where / "Show (2001)");

    ought(turned(loop, *next.left(), where / "Show (2001)"));
    ought(awaited(loop, [&file, &show] { return twa::shelf::read_recall(file, twa::codecs::json()).rows.contains(show); }));

    stdfs::remove_all(where / "Show (2001)", why);

    next.visit(next.left(), where);

    ought(turned(loop, *next.left(), where));
    ought(awaited(loop, [&file, &show] { return !twa::shelf::read_recall(file, twa::codecs::json()).rows.contains(show); }));
}

// An NFO the memory knows with the size and date the file has stands in for the file, in the scan
// and in the lens alike, so the panel shows what the memory says; Ctrl+R wants what the disk says
// now, and the memory's NFOs of the folder are not taken.
TRIAL("Screen: the memory's NFO stands in for an unchanged file, and Ctrl+R reads the disk") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();
    const stdfs::path memory = nooked("pamiec-nfo");

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "x";
    std::ofstream{where / "Heat (1995)" / "Heat (1995).nfo"} << "<movie><title>Gorączka</title><year>1995</year></movie>";

    twa::shelf::founded(twa::shelf::Library{where, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}, twa::codecs::json()).get();

    const stdfs::path nfo = where / "Heat (1995)" / "Heat (1995).nfo";

    twa::shelf::Recall kept;

    kept.notes[twa::shelf::relative_to(where, nfo)] =
        twa::shelf::Noted{twa::shelf::relative_to(where, where), stdfs::file_size(nfo, why),
                          static_cast<std::int64_t>(stdfs::last_write_time(nfo, why).time_since_epoch().count()),
                          talcite::bytes("<movie><title>Z pamięci</title><year>1995</year></movie>")};

    twa::shelf::written_recall(twa::shelf::recall_file(memory, where), std::make_shared<const twa::shelf::Recall>(kept), twa::codecs::json()).get();

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.recall_at(memory);
    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));
    ought(awaited(loop, [&one] { return !one.left()->lens_due(); }));
    same(one.left()->items().size(), std::size_t{1});
    same(one.left()->items().front().card.identity.title, std::string{"Z pamięci"});

    one.rescan(one.left());

    ought(awaited(loop, [&one] { return !one.left()->items().empty() && one.left()->items().front().card.identity.title == "Gorączka"; }));
    ought(turned(loop, *one.left(), where));
    ought(awaited(loop, [&one] { return !one.left()->lens_due(); }));
    ought(anywhere(one.render({{0, 0}, {120, 20}}), "Gorączka"));
    ought(!anywhere(one.render({{0, 0}, {120, 20}}), "Z pamięci"));
}

// The first portion of the scan is the whole screen: on a screen of sixty rows forty films come in
// one portion, so the first items the panel gets are all forty. A portion comes to the panel on a
// turn of the loop and the next starts only after it, so the first items seen are the first
// portion.
TRIAL("Screen: the first portion of the scan is the whole screen") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::error_code why;

    for (int at = 0; at < 40; ++at) {
        const std::string name = "Film " + std::to_string(10 + at) + " (19" + std::to_string(50 + at) + ")";

        stdfs::create_directories(where / name, why);

        std::ofstream{where / name / (name + ".mkv")} << "x";
    }

    twa::shelf::founded(twa::shelf::Library{where, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}, twa::codecs::json()).get();

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {120, 70}});

    one.visit(one.left(), where);

    ought(awaited(loop, [&one] { return !one.left()->items().empty(); }));
    ought(one.left()->high() > 40);
    same(one.left()->items().size(), std::size_t{40});
}

// New library... from the Library submenu: the folder is looked at on the pool, then the New
// library window asks what is here and which program plays it, with where each guess came from and
// the names tidying up will give. Esc leaves nothing on the disk; Create founds the library with
// the tidying mode and the trash period the options give new libraries, and after the write the
// folder is read again, so the lens shows at once, the library is among the known ones and the hint
// line says what to do next. Inside the library the submenu offers its settings, not a new one, and
// its hint names the library.
TRIAL("Screen: New library from the Library submenu founds the library, and nothing before Create") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "Alien (1979).mkv"} << "x";

    twa::ui::Panels one{settings};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));
    ought(one.left()->items().empty());

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::MenuItem* found = library_item(one, LibraryItem::found);
    talcite::ui::MenuItem* initialize = library_item(one, LibraryItem::settings);

    ought(found != nullptr && initialize != nullptr);

    if (found == nullptr || initialize == nullptr) return;

    ought(found->enabled());
    ought(!initialize->enabled());
    same(library_submenu(one)->hint(), std::string{});

    found->pick();

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::FoundingDialog*>(one.modals()->current()) != nullptr; }));

    const Snapshot shown = one.render({{0, 0}, {100, 40}});

    ought(anywhere(shown, "New library"));
    ought(anywhere(shown, "What is here"));
    ought(anywhere(shown, "Played by"));
    ought(anywhere(shown, "Films"));
    ought(anywhere(shown, "No server"));
    ought(anywhere(shown, "guessed from content"));
    ought(anywhere(shown, "no NFO files found"));
    ought(anywhere(shown, "Heat (1995)"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);

    settled(loop);

    ought(!stdfs::exists(where / ".twa"));
    ought(one.libraries().empty());

    found->pick();

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::FoundingDialog*>(one.modals()->current()) != nullptr; }));

    talcite::ui::Button* create = button(*one.modals()->current(), "Create");

    ought(create != nullptr);

    if (create == nullptr) return;

    pressed(one, *create);

    ought(one.modals()->current() == nullptr);
    ought(awaited(loop, [&one] { return !one.left()->items().empty(); }));

    const std::optional<twa::shelf::Library> made = twa::shelf::found(where, twa::codecs::json()).get();

    ought(made.has_value());

    if (!made) return;

    same(made->root, where);
    same(made->layout, twa::shelf::Layout::neutral);
    same(made->realm, twa::shelf::Realm::film);
    ought(made->tidy == std::optional{twa::shelf::Tidy::plan});
    ought(made->trash_days == std::optional{30});
    ought(made->recheck_days == std::optional{30});
    same(one.libraries(), std::vector<stdfs::path>{where});
    ought(one.hint()->text().find("Library twa-ekran created. Alt+T tidies it up") != std::string::npos);

    ought(!found->enabled());
    ought(initialize->enabled());
    same(library_submenu(one)->hint(), std::string{"twa-ekran"});
}

// Library settings... shows what the library is and since when, and changes its own values: another
// program written into the description, with the history kept. Remove library... then offers the
// two ways out: Forget leaves `.twa` with a marker, the lens goes out and the library leaves the
// known ones; New library... in the same folder is then the Restore library window, with the old
// choices and what comes back, and Restore brings the library back with its history. Delete takes
// the library's part of `.twa` for good and leaves the media files where they are.
TRIAL("Screen: Library settings change the library, Forget and Restore keep its history, Delete erases it") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "Alien (1979).mkv"} << "x";

    twa::shelf::founded(twa::shelf::Library{where, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film, true,
                                            twa::shelf::Tidy::plan, false, 30},
                        twa::codecs::json())
        .get();

    std::error_code why;

    stdfs::create_directories(where / ".twa" / "history", why);
    std::ofstream{where / ".twa" / "history" / "00000001.json"} << "{}";

    twa::ui::Panels one{settings};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::MenuItem* found = library_item(one, LibraryItem::found);
    talcite::ui::MenuItem* initialize = library_item(one, LibraryItem::settings);
    talcite::ui::MenuItem* remove = library_item(one, LibraryItem::remove);

    ought(found != nullptr && initialize != nullptr && remove != nullptr);

    if (found == nullptr || initialize == nullptr || remove == nullptr) return;

    initialize->pick();

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::LibraryDialog*>(one.modals()->current()) != nullptr; }));

    const Snapshot shown = one.render({{0, 0}, {100, 40}});

    ought(anywhere(shown, "Library settings"));
    ought(anywhere(shown, "Films · founded "));
    ought(anywhere(shown, "1 history entry"));
    ought(anywhere(shown, "Played by"));
    ought(anywhere(shown, "Jellyfin"));
    ought(anywhere(shown, "Keep in trash"));
    ought(anywhere(shown, "in the trash now: 0 files"));

    std::vector<talcite::ui::Select*> choices = all<talcite::ui::Select>(*one.modals()->current());

    ought(!choices.empty());

    if (choices.empty()) return;

    choices.front()->value("Kodi");

    talcite::ui::Button* ok = button(*one.modals()->current(), "OK");

    ought(ok != nullptr);

    if (ok == nullptr) return;

    pressed(one, *ok);

    ought(awaited(loop, [&where] { return peeked(where / ".twa" / "library.json").find("\"kodi\"") != std::string::npos; }));
    ought(stdfs::exists(where / ".twa" / "history" / "00000001.json"));

    // Forget: the marker in the description, the lens out, the library no longer known.
    remove->pick();

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::RemovalDialog*>(one.modals()->current()) != nullptr; }));
    ought(anywhere(one.render({{0, 0}, {100, 40}}), "Your media files, NFO files and pictures stay where they are."));

    talcite::ui::Button* forget = button(*one.modals()->current(), "Forget");

    ought(forget != nullptr);

    if (forget == nullptr) return;

    pressed(one, *forget);

    ought(awaited(loop, [&where] { return peeked(where / ".twa" / "library.json").find("\"forgotten\": true") != std::string::npos; }));
    ought(awaited(loop, [&one] { return one.left()->items().empty(); }));
    ought(one.libraries().empty());
    ought(one.hint()->text().find("Library twa-ekran forgotten.") != std::string::npos);
    ought(found->enabled());
    ought(!initialize->enabled());

    // Restore: the old program, the history counted, and back with it.
    found->pick();

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::FoundingDialog*>(one.modals()->current()) != nullptr; }));

    const Snapshot restoring = one.render({{0, 0}, {100, 40}});

    ought(anywhere(restoring, "Restore library"));
    ought(anywhere(restoring, "A forgotten library is here. History entries: 1."));
    ought(anywhere(restoring, "Kodi"));

    talcite::ui::Button* restore = button(*one.modals()->current(), "Restore");

    ought(restore != nullptr);

    if (restore == nullptr) return;

    pressed(one, *restore);

    ought(awaited(loop, [&one] { return !one.left()->items().empty(); }));

    const std::optional<twa::shelf::Library> back = twa::shelf::found(where, twa::codecs::json()).get();

    ought(back.has_value() && back->layout == twa::shelf::Layout::kodi);
    ought(stdfs::exists(where / ".twa" / "history" / "00000001.json"));
    same(one.libraries(), std::vector<stdfs::path>{where});

    // Delete: the library's part of `.twa` goes, and with nothing else in it `.twa` itself; the
    // media file stays.
    remove->pick();

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::RemovalDialog*>(one.modals()->current()) != nullptr; }));

    talcite::ui::Button* erase = button(*one.modals()->current(), "Delete");

    ought(erase != nullptr && erase->enabled());

    if (erase == nullptr) return;

    pressed(one, *erase);

    // The library leaves the list in the continuation after the erasing, together with the hint;
    // the panel changes in turns of its own, so each is awaited.
    ought(awaited(loop, [&where] { return !stdfs::exists(where / ".twa"); }));
    ought(stdfs::exists(where / "Alien (1979).mkv"));
    ought(awaited(loop, [&one] { return one.libraries().empty(); }));
    ought(one.hint()->text().find("Library twa-ekran deleted.") != std::string::npos);
    ought(awaited(loop, [&one] { return one.left()->items().empty(); }));
}

// Delete with files in the trash waits for the tick that they cannot be brought back, and Cancel
// leaves everything. A library in which a plan is being carried out is not removed: the window does
// not open, and a message says why.
TRIAL("Screen: Delete waits for the tick over a full trash, and a running plan keeps the library") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "Alien (1979).mkv"} << "x";

    twa::shelf::founded(twa::shelf::Library{where}, twa::codecs::json()).get();

    std::error_code why;

    stdfs::create_directories(where / ".twa" / "trash" / "1", why);
    std::ofstream{where / ".twa" / "trash" / "1" / "Heat.mkv"} << "wideo";

    twa::ui::Panels one{settings};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::MenuItem* remove = library_item(one, LibraryItem::remove);

    ought(remove != nullptr);

    if (remove == nullptr) return;

    remove->pick();

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::RemovalDialog*>(one.modals()->current()) != nullptr; }));
    ought(anywhere(one.render({{0, 0}, {100, 40}}), "1 file"));

    talcite::ui::Button* erase = button(*one.modals()->current(), "Delete");
    std::vector<talcite::ui::Tick*> ticks = all<talcite::ui::Tick>(*one.modals()->current());

    ought(erase != nullptr && !erase->enabled());
    same(ticks.size(), std::size_t{1});

    if (erase == nullptr || ticks.size() != 1) return;

    same(ticks.front()->text(), std::string{"The files in the trash cannot be brought back"});

    ticks.front()->pick();

    ought(erase->enabled());

    talcite::ui::Button* cancel = button(*one.modals()->current(), "Cancel");

    ought(cancel != nullptr);

    if (cancel == nullptr) return;

    pressed(one, *cancel);
    settled(loop);

    ought(one.modals()->current() == nullptr);
    ought(stdfs::exists(where / ".twa" / "library.json"));
    ought(stdfs::exists(where / ".twa" / "trash" / "1" / "Heat.mkv"));

    // An entry open in the history, its owner alive: the removal waits.
    twa::shelf::History history{where, twa::codecs::json()};
    twa::shelf::History::Writing writing =
        history.opened(twa::shelf::Cause::tidy, std::nullopt, {{twa::shelf::Moved{"Alien (1979).mkv", "Alien.mkv"}}}).get();

    writing.started(0).get();

    remove->pick();

    ought(awaited(loop, [&one] {
        return one.modals()->current() != nullptr &&
               anywhere(one.render({{0, 0}, {100, 40}}), "A plan is being carried out in this library.");
    }));
    ought(dynamic_cast<twa::ui::RemovalDialog*>(one.modals()->current()) == nullptr);
}

// Each panel has its own Library submenu: the Right one acts on the right panel's library, makes
// that panel the active one, and names that library in its hint, while the Left one follows its
// own panel, which stands outside any library.
TRIAL("Screen: the Library submenu of each side acts on that side's library") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "Alien (1979).mkv"} << "x";

    twa::shelf::founded(twa::shelf::Library{where}, twa::codecs::json()).get();

    twa::ui::Panels one{settings};

    const stdfs::path beside = nooked("twa-ekran-obok");

    std::ofstream{beside / "notatka.txt"} << "x";

    one.visit(one.left(), beside);
    one.visit(one.right(), where);

    ought(turned(loop, *one.right(), where));
    ought(turned(loop, *one.left(), beside));

    (void)one.render({{0, 0}, {80, 24}});

    ought(one.active() == one.left());
    same(library_submenu(one, 1)->hint(), std::string{"twa-ekran"});
    same(library_submenu(one, 0)->hint(), std::string{});
    ought(!library_item(one, LibraryItem::settings, 0)->enabled());

    talcite::ui::MenuItem* initialize = library_item(one, LibraryItem::settings, 1);

    ought(initialize != nullptr);

    if (initialize == nullptr) return;

    initialize->pick();

    ought(one.active() == one.right());
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::LibraryDialog*>(one.modals()->current()) != nullptr; }));
    ought(anywhere(one.render({{0, 0}, {100, 40}}), talcite::fs::to_string(where)));
}

// The card window: Library → Card... and Alt+C on the item under the cursor open it without reading
// the disk; on .. and outside a shelf nothing opens. `Write` goes through the loop, and after the
// window closes the screen reads the folder again, so the panel shows the title from the NFO, not
// from the name.
TRIAL("Screen: Card from the Command menu and Alt+C open the item's card, and after writing the panel sees the NFO") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "x";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent carded{talcite::ui::Key{U'c', talcite::ui::Mods{.alt = true}}};

    // Outside a shelf and on .. nothing opens.
    ought(one.dispatch(carded));
    ought(one.modals()->current() == nullptr);

    twa::shelf::founded(twa::shelf::Library{where, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}, twa::codecs::json()).get();

    one.visit(one.left(), where / "podkatalog");

    ought(turned(loop, *one.left(), where / "podkatalog"));

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));
    same(one.left()->items().size(), std::size_t{1});

    ought(one.dispatch(carded));
    ought(one.modals()->current() == nullptr);

    for (std::size_t at = 0; at < one.left()->entries().size(); ++at)
        if (one.left()->entries()[at].where.filename() == "Heat (1995)") one.left()->table()->which(at);

    ought(one.left()->item() != nullptr);

    talcite::ui::MenuItem* wanted = library_item(one, LibraryItem::card);

    ought(wanted != nullptr);
    same(wanted->text(), std::string{"Card…"});

    wanted->pick();

    ought(one.modals()->current() != nullptr);

    Snapshot shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Card"));
    ought(anywhere(shown, "Movie"));
    ought(anywhere(shown, "Heat"));
    ought(anywhere(shown, "Write"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);
    ought(!stdfs::exists(where / "Heat (1995)" / "Heat (1995).nfo"));

    ought(one.dispatch(carded));
    ought(one.modals()->current() != nullptr);

    auto* card = dynamic_cast<twa::ui::CardDialog*>(one.modals()->current());

    ought(card != nullptr);

    // The title from the field goes into the NFO; after the write the panel reads the folder again
    // and shows it instead of the name.
    std::vector<talcite::ui::Field*> fields;

    const std::function<void(talcite::ui::Node&)> gathered = [&](talcite::ui::Node& under) {
        if (auto* mine = dynamic_cast<talcite::ui::Field*>(&under); mine != nullptr) fields.push_back(mine);

        for (std::size_t at = 0; at < under.children().many(); ++at) gathered(*under.children()[at]);
    };

    gathered(*card);

    ought(!fields.empty());

    fields[0]->text("Gorączka");

    // The focus stands in the title field, so the active letter would go into the text, as in the
    // options with the Find field; `Write` is pressed as a button (Tab to it, or the mouse).
    talcite::ui::Button* write = nullptr;

    const std::function<void(talcite::ui::Node&)> sought = [&](talcite::ui::Node& under) {
        if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == "Write")
            write = mine;

        for (std::size_t at = 0; at < under.children().many(); ++at) sought(*under.children()[at]);
    };

    sought(*card);

    ought(write != nullptr);

    write->pick();

    ought(card->busy());

    ought(awaited(loop, [&] { return one.modals()->current() == nullptr; }));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).nfo"));

    (void)awaited(loop, [&] { return one.left()->items().front().card.identity.title == "Gorączka"; });

    same(one.left()->items().front().card.identity.title, std::string{"Gorączka"});
}

// F4 on a file: the editor is a separate screen the panels do not know, so the screen announces
// `EditEvent` with the path, and whoever holds the screens makes the editor screen. On a folder,
// nothing. The panels stay in the tree and keep taking keys.
TRIAL("Screen: F4 on a file announces EditEvent with the path, on a folder nothing") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    std::vector<stdfs::path> asked;

    const talcite::ui::Hook heard_edit = one.on<twa::ui::EditEvent>([&asked](twa::ui::EditEvent& what) {
        asked.push_back(what.where());

        return true;
    });

    talcite::ui::KeyEvent edit{talcite::ui::Key{talcite::ui::Code::f4}};

    // Row 1 is `podkatalog`.
    one.left()->table()->which(1);

    ought(one.dispatch(edit));
    ought(asked.empty());

    // Row 2 is plik.txt.
    one.left()->table()->which(2);

    ought(one.dispatch(edit));
    same(asked.size(), std::size_t{1});
    same(asked[0], where / "plik.txt");
    ought(one.left()->table()->focused());
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Left"));
}

// After OK in the options the screen announces `PreferencesEvent`, since the options also concern
// the editor, which the panels do not know. Cancel announces nothing.
TRIAL("Screen: OK in Options announces PreferencesEvent, Cancel nothing") {
    twa::Settings settings;

    shipped("twilight-dark");

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    int told = 0;

    const talcite::ui::Hook heard_preferences = one.on<twa::ui::PreferencesEvent>([&told](twa::ui::PreferencesEvent&) {
        ++told;

        return true;
    });

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    ought(dynamic_cast<twa::ui::Preferences*>(one.modals()->current()) != nullptr);

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);
    same(told, 0);

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(ok));
    ought(one.modals()->current() == nullptr);

    // `PreferencesEvent` goes out once the skin after the options has arrived, so the screens are
    // tuned with the same one.
    ought(awaited(loop, [&told] { return told == 1; }));
    same(told, 1);

    // A skin that cannot be read: a message, and the options are confirmed anyway; the screens are
    // tuned with the rest of the settings, and the skin stays as it was.
    settings.set("appearance", "skin", "nie-ma-takiej");

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    ought(one.dispatch(ok));
    ought(awaited(loop, [&told] { return told == 2; }));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Cannot read the skin file"));
}

// Language live: OK with another language reads it on the pool, and once it speaks, the screen
// rebuilds the menu bar, the key bar and the panels' sieve (headers, `UP--DIR` in the row and in
// the status line). `PreferencesEvent` goes out after that, so the screens tuned by `Program` build
// their bars from the new one. A language that cannot be read (without English): a message, the
// old words stay, and the options are confirmed anyway.
TRIAL("Screen: OK with another language rebuilds the menu, the key bar and the panels") {
    twa::Settings settings;

    // OK puts on the skin from the settings, so its file has to exist; without it, a trial run on
    // its own would get an error window instead of the options.
    shipped("twilight-dark");

    talcite::Loop loop;

    std::error_code why;

    stdfs::create_directories(twa::Lang::where(), why);
    std::ofstream{twa::Lang::where() / "xx-PL.json", std::ios::binary}
        << R"({"menu":{"left":{"text":"Lewy"}},"keybar":{"quit":"Wyjdź"},"panel":{"name":"Nazwa","updir":"W-GÓRĘ"}})";

    const stdfs::path where = nook();

    twa::ui::Panels one{settings};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    one.left()->table()->which(0);

    int told = 0;

    const talcite::ui::Hook heard_preferences = one.on<twa::ui::PreferencesEvent>([&told](twa::ui::PreferencesEvent&) {
        ++told;

        return true;
    });

    const auto opened = [&one, &loop] {
        auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

        ought(wanted != nullptr);

        wanted->pick();

        ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

        auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

        ought(window != nullptr);

        return window;
    };

    ought(!anywhere(one.render({{0, 0}, {80, 24}}), "Lewy"));

    twa::ui::Preferences* window = opened();

    settings.set("appearance", "language", "xx-PL");
    window->revert();

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&told] { return told == 1; }));

    same(twa::Lang::instance().code(), std::string{"xx-PL"});

    Snapshot shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Lewy"));
    ought(anywhere(shown, "Wyjdź"));
    ought(anywhere(shown, "Nazwa"));
    ought(anywhere(shown, "W-GÓRĘ"));

    // Rebuilt, not added to: as many menus and fields as at the start.
    same(one.menubar()->menus().size(), std::size_t{5});
    same(one.keybar()->items().size(), std::size_t{10});

    // Without English: `Lang` refuses and keeps the old words, and the screen says so. The file
    // goes away after the window opens, because otherwise English would not be on the list of
    // choices.
    window = opened();

    stdfs::rename(twa::Lang::where() / "en-US.json", twa::Lang::where() / "en-US.json.odlozony", why);

    settings.set("appearance", "language", "en-US");
    window->revert();

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&told] { return told == 2; }));

    shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Cannot load the language file"));
    ought(anywhere(shown, "Lewy"));
    same(twa::Lang::instance().code(), std::string{"xx-PL"});

    stdfs::rename(twa::Lang::where() / "en-US.json.odlozony", twa::Lang::where() / "en-US.json", why);
    stdfs::remove(twa::Lang::where() / "xx-PL.json", why);

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// The card has a shortcut of twa's own, so it is in the user's language: in Polish Alt+K, and Alt+C
// does nothing. The menu and the help show the same key. A shortcut that hit one of MC's keys would
// lose to it and the card would not open, so this trial is also a collision check for Polish.
TRIAL("Screen: in Polish the card is under Alt+K, and the menu and the help say the same") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "x";

    twa::shelf::founded(twa::shelf::Library{where, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}, twa::codecs::json()).get();

    const Bundled tongue{"pl-PL"};

    same(outcome(loop, twa::Lang::instance().read("pl-PL")), std::string{});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    for (std::size_t at = 0; at < one.left()->entries().size(); ++at)
        if (one.left()->entries()[at].where.filename() == "Heat (1995)") one.left()->table()->which(at);

    ought(one.left()->item() != nullptr);

    talcite::ui::MenuItem* wanted = library_item(one, LibraryItem::card);

    ought(wanted != nullptr);
    same(wanted->text(), std::string{"Karta…"});
    same(wanted->hint(), std::string{"Alt+K"});

    talcite::ui::KeyEvent latin{talcite::ui::Key{U'c', talcite::ui::Mods{.alt = true}}};

    (void)one.dispatch(latin);

    ought(one.modals()->current() == nullptr);

    talcite::ui::KeyEvent polish{talcite::ui::Key{U'k', talcite::ui::Mods{.alt = true}}};

    ought(one.dispatch(polish));
    ought(dynamic_cast<twa::ui::CardDialog*>(one.modals()->current()) != nullptr);

    one.modals()->close();

    // The help's chapter of the panels, on a screen where every description stands whole on the row
    // of its key.
    ought(pressed(one, talcite::ui::Code::f1));
    ought(anywhere(one.render({{0, 0}, {132, 80}}), "Alt+K"));
    ought(anywhere(one.render({{0, 0}, {132, 80}}), "Karta pozycji pod wskazaniem"));

    one.modals()->close();

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// Every shipped language from the start to the card. The screen comes up, the menu and the help
// open, and the card is under the shortcut from the language file; a shortcut that hit one of MC's
// keys would lose to it and the card would not open. This is the same collision check as for
// Polish, for every language at once; one that comes with a new file goes through it by itself.
TRIAL("Screen: in every shipped language the screen comes up, and the card is under the shortcut from the file") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "x";

    twa::shelf::founded(twa::shelf::Library{where, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}, twa::codecs::json()).get();

    std::vector<std::string> tongues;

    for (const auto& file : stdfs::directory_iterator{stdfs::path{__FILE__}.parent_path().parent_path() / "lang", why})
        if (file.path().extension() == ".json") tongues.push_back(talcite::fs::to_string(file.path().stem()));

    ought(tongues.size() >= 14);

    for (const std::string& code : tongues) {
        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        same(outcome(loop, twa::Lang::instance().read(code)), std::string{});
        same(twa::Lang::instance().code(), code);

        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

        one.visit(one.left(), where);

        ought(turned(loop, *one.left(), where));

        for (std::size_t at = 0; at < one.left()->entries().size(); ++at)
            if (one.left()->entries()[at].where.filename() == "Heat (1995)") one.left()->table()->which(at);

        ought(one.left()->item() != nullptr);

        // Every key of the card, which by default is the language's own; in Russian and Ukrainian
        // the second one is the Cyrillic letter on the same physical key.
        const std::vector<talcite::ui::Key> cards = one.shortcuts().keys(twa::ui::Act::card);

        ought(!cards.empty());

        for (const talcite::ui::Key card : cards) {
            talcite::ui::KeyEvent asked{card};

            if (!one.dispatch(asked) || dynamic_cast<twa::ui::CardDialog*>(one.modals()->current()) == nullptr)
                ::proving::fell(__FILE__, __LINE__, code + ": the card does not open under " + to_string(card));

            one.modals()->close();
        }

        ought(pressed(one, talcite::ui::Code::f1));
        ought(anywhere(one.render({{0, 0}, {80, 40}}), twa::Lang::instance().get("help", "title")));

        one.modals()->close();

        // F9 takes the bar, the down arrow unfolds the first menu, the left panel's, and the file
        // listing stands in it.
        ought(!anywhere(one.render({{0, 0}, {80, 24}}), twa::Lang::instance().get("panel", "listing", "text")));
        ought(pressed(one, talcite::ui::Code::f9));
        ought(pressed(one, talcite::ui::Code::down));
        ought(anywhere(one.render({{0, 0}, {80, 24}}), twa::Lang::instance().get("panel", "listing", "text")));
    }

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// Column headers and the texts in the size column fit in every language. The columns other than
// name and title have a fixed width (size 7, time 12, year 9, genre 16, minutes 5, rating 7), and a
// header that is too long is cut with an ellipsis, as "Änderungszeit" and "Dimensione" would be.
// All columns at once, in a panel wide enough for the name and the title to have room, with the
// parent folder and a subfolder in the listing, because their texts stand in the size column. The
// free space column in This computer has the width of the size column.
TRIAL("Screen: in every shipped language the column headers fit") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook() / "plain";

    std::error_code why;

    stdfs::create_directories(where / "inside", why);

    std::ofstream{where / "file.txt"} << "x";

    settings.set("panel", "columns",
                 std::vector<std::string>{"state", "name", "size", "written", "title", "year", "genre", "runtime", "rated"});

    std::vector<std::string> tongues;

    for (const auto& file : stdfs::directory_iterator{stdfs::path{__FILE__}.parent_path().parent_path() / "lang", why})
        if (file.path().extension() == ".json") tongues.push_back(talcite::fs::to_string(file.path().stem()));

    ought(tongues.size() >= 14);

    for (const std::string& code : tongues) {
        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        same(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

        one.visit(one.left(), where);

        ought(turned(loop, *one.left(), where));

        const Snapshot shown = one.render({{0, 0}, {240, 24}});

        if (anywhere(shown, "…")) ::proving::fell(__FILE__, __LINE__, code + ": " + row(shown, "…"));

        for (const char* key : {"name", "size", "time", "title", "year", "genre", "runtime", "rated", "updir", "subdir"})
            if (!anywhere(shown, twa::Lang::instance().get("panel", key)))
                ::proving::fell(__FILE__, __LINE__, code + ": " + twa::Lang::instance().get("panel", key));

        if (talcite::measured(twa::Lang::instance().get("places", "free")).wide > 7)
            ::proving::fell(__FILE__, __LINE__, code + ": " + twa::Lang::instance().get("places", "free"));
    }

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// A header with the sort order, and the gap between columns. The sort column carries a direction
// mark before its title, so the header of a fixed-width column that can be sorted by (size, time)
// leaves a cell for it; otherwise it would be cut with an ellipsis. The same cell keeps the gap:
// two right-aligned columns would otherwise touch with a single space, and "Размер Время правки"
// would read as one text. Every language, sorted by size and by time, both ways.
TRIAL("Screen: a header with the sort order fits and does not touch its neighbor in every language") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook() / "sorted";

    std::error_code why;

    stdfs::create_directories(where / "inside", why);

    std::ofstream{where / "file.txt"} << "x";

    std::vector<std::string> tongues;

    for (const auto& file : stdfs::directory_iterator{stdfs::path{__FILE__}.parent_path().parent_path() / "lang", why})
        if (file.path().extension() == ".json") tongues.push_back(talcite::fs::to_string(file.path().stem()));

    ought(tongues.size() >= 14);

    for (const std::string& code : tongues) {
        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        same(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        for (const char* key : {"size", "time"}) {
            const int wide = std::string_view{key} == "size" ? 7 : 12;

            if (talcite::measured(twa::Lang::instance().get("panel", key)).wide > wide - 1)
                ::proving::fell(__FILE__, __LINE__, code + ": " + twa::Lang::instance().get("panel", key));
        }

        for (const twa::ui::Order order : {twa::ui::Order::size, twa::ui::Order::modified})
            for (const bool reverse : {false, true}) {
                twa::ui::Panels one{settings};

                twa::ui::Sort sort;

                sort.order = order;
                sort.reverse = reverse;

                one.left()->sort(sort);
                one.visit(one.left(), where);

                ought(turned(loop, *one.left(), where));

                const Snapshot shown = one.render({{0, 0}, {120, 24}});

                if (anywhere(shown, "…")) ::proving::fell(__FILE__, __LINE__, code + ": " + row(shown, "…"));
            }
    }

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// Each panel has its own library: the card from the right panel comes from the right panel's
// library, even when the left one stands outside any shelf.
TRIAL("Screen: the card from the right panel takes the right panel's library") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();
    const stdfs::path outside = nooked("twa-ekran-poza");

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "x";
    std::ofstream{outside / "plik.txt"} << "x";

    twa::shelf::founded(twa::shelf::Library{where, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film},
                        twa::codecs::json())
        .get();

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), outside);
    one.visit(one.right(), where);

    ought(turned(loop, *one.left(), outside));
    ought(turned(loop, *one.right(), where));

    (void)one.render({{0, 0}, {80, 24}});

    ought(pressed(one, talcite::ui::Code::tab));
    ought(one.active() == one.right());

    for (std::size_t at = 0; at < one.right()->entries().size(); ++at)
        if (one.right()->entries()[at].where.filename() == "Heat (1995)") one.right()->table()->which(at);

    ought(one.right()->item() != nullptr);

    talcite::ui::KeyEvent carded{talcite::ui::Key{U'c', talcite::ui::Mods{.alt = true}}};

    ought(one.dispatch(carded));
    ought(dynamic_cast<twa::ui::CardDialog*>(one.modals()->current()) != nullptr);
}

// A folder deep inside a library gets no library of its own: a library inside a library would take
// items from the one it lies in, so New library... stands dimmed there. Library settings... opens
// the settings of the library the panel stands in, from its root.
TRIAL("Screen: in a library's subfolder New library is dimmed and the settings are the library's") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "Seriale", why);

    std::ofstream{where / "Seriale" / "plik.txt"} << "x";

    twa::shelf::founded(twa::shelf::Library{where, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film},
                        twa::codecs::json())
        .get();

    twa::ui::Panels one{settings};

    one.visit(one.left(), where / "Seriale");

    ought(turned(loop, *one.left(), where / "Seriale"));

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::MenuItem* found = library_item(one, LibraryItem::found);
    talcite::ui::MenuItem* initialize = library_item(one, LibraryItem::settings);

    ought(found != nullptr && !found->enabled());
    ought(initialize != nullptr && initialize->enabled());

    if (initialize == nullptr) return;

    initialize->pick();

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::LibraryDialog*>(one.modals()->current()) != nullptr; }));

    const Snapshot shown = one.render({{0, 0}, {100, 40}});

    ought(anywhere(shown, talcite::fs::to_string(where)));
    ought(!stdfs::exists(where / "Seriale" / ".twa"));
}

// Columns from the settings from the start: the screen passes them to the panels before anything
// comes in, so the header stands at the first frame, without reading a folder.
TRIAL("Screen: columns from the settings from the start, before the first folder") {
    twa::Settings settings;

    settings.set("panel", "columns", std::vector<std::string>{"name", "year"});

    twa::ui::Panels one{settings};

    const Snapshot shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Year"));
    ought(!anywhere(shown, "Size"));
}

// The options window does not write settings: a change in the window reaches the store only when
// the screen, after OK, tells the window to apply it to its `Settings&`; after Cancel it does not
// reach it at all.
TRIAL("Screen: the screen applies a change from the options window after OK, after Cancel nothing") {
    twa::Settings settings;

    shipped("twilight-dark");

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    const auto flipped = [&one](talcite::ui::Code code) {
        auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

        ought(window != nullptr);

        for (twa::ui::Setting<bool>* node : all<twa::ui::Setting<bool>>(*window))
            if (node->road() == std::vector<std::string>{"appearance", "dropdown"}) node->value(true);

        talcite::ui::KeyEvent closed{talcite::ui::Key{code}};

        ought(one.dispatch(closed));
        ought(one.modals()->current() == nullptr);
    };

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    flipped(talcite::ui::Code::escape);

    ought(!settings.get<bool>("appearance", "dropdown"));
    ought(!one.menubar()->dropdown());

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    flipped(talcite::ui::Code::enter);

    ought(settings.get<bool>("appearance", "dropdown"));
    ought(one.menubar()->dropdown());

    // The write after OK goes through the pool. The trial waits until the file has it; a late write
    // would land in the settings file of the next trial.
    ought(awaited(loop, [&settings] {
        const std::string text = peeked(settings.where());

        return text.find("\"dropdown\"") != std::string::npos;
    }));
}

// Changing settings from the screen with a damaged file: the file stays untouched, and the user
// gets a message instead of learning at the next start that the change was lost.
TRIAL("Screen: writing settings with a damaged file ends with a message") {
    twa::Settings settings;

    talcite::Loop loop;

    const std::string broken = "{\"panel\": {\"hidden\": tru";

    std::error_code why;

    stdfs::create_directories(settings.where().parent_path(), why);
    std::ofstream{settings.where(), std::ios::binary | std::ios::trunc} << broken;

    same(outcome(loop, settings.read()), std::string{});
    ought(settings.damaged());

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    // Alt+period toggles hidden files and saves.
    talcite::ui::KeyEvent hide{talcite::ui::Key{U'.', talcite::ui::Mods{.alt = true}}};

    ought(one.dispatch(hide));

    ought(opened(loop, one));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Cannot write"));

    const std::string kept = peeked(settings.where());

    same(kept, broken);

    stdfs::remove(settings.where(), why);
}

namespace {

// A reader of tags that holds every file until the trial lets it go, so that a shelf scan can be
// caught in the middle.
class Held final : public talcite::MetaProvider {
public:
    // The name the seam reports.
    [[nodiscard]] std::string_view name() const override { return "held"; }

    // Waits until released, then describes nothing.
    [[nodiscard]] std::string describe(talcite::meta::Reader&, talcite::meta::Description&) override {
        while (!released.load()) std::this_thread::sleep_for(std::chrono::milliseconds{1});

        return {};
    }

    // No pictures.
    [[nodiscard]] std::string picture(talcite::meta::Reader&, std::size_t, talcite::Bytes&) override { return "No pictures here."; }

    std::atomic<bool> released{false};
};

}

// In a library the panel shows the listing at once, and the shelf scan, which on a network share
// takes many times longer, fills in the items after it: here the scan waits on the tags of the
// tracks, and the entries are there all the same.
TRIAL("Screen: a library folder shows its entries before the shelf scan ends") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path root = nooked("twa-ekran-skan-po");

    std::error_code why;

    stdfs::create_directories(root / "Artysta" / "Album (1999)", why);

    std::ofstream{root / "Artysta" / "Album (1999)" / "01 - Jeden.mp3"} << "x";

    founded(twa::shelf::Library{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::music}, twa::codecs::json()).get();

    const auto held = std::make_shared<Held>();

    twa::ui::Panels one{settings, twa::codecs::Readers{{}, twa::codecs::Meta{held}}};

    one.visit(one.left(), root / "Artysta");

    ought(awaited(loop, [&one, &root] { return one.left()->where() == root / "Artysta" && !one.left()->entries().empty(); }));
    ought(one.left()->shelving());
    ought(one.left()->items().empty());

    held->released.store(true);

    ought(awaited(loop, [&one] { return !one.left()->shelving(); }));
    same(one.left()->items().size(), std::size_t{1});
}

namespace {

// A reader of tags that counts the files it is asked about and holds them until the trial lets
// them go, unless the scan asking is stopped meanwhile, which it notes.
class Counted final : public talcite::MetaProvider {
public:
    // The name the seam reports.
    [[nodiscard]] std::string_view name() const override { return "counted"; }

    // Counts the question, then waits until released or stopped, and describes nothing.
    [[nodiscard]] std::string describe(talcite::meta::Reader&, talcite::meta::Description&) override {
        ++asked;

        while (!released.load()) {
            if (const talcite::Stop* stop = talcite::Stop::current(); stop != nullptr && stop->stopped()) {
                stopped.store(true);

                return "Stopped.";
            }

            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }

        return {};
    }

    // No pictures.
    [[nodiscard]] std::string picture(talcite::meta::Reader&, std::size_t, talcite::Bytes&) override { return "No pictures here."; }

    std::atomic<int> asked{0};
    std::atomic<bool> released{false};
    std::atomic<bool> stopped{false};
};

// A music library under `root` with one artist and one album of one track.
void artisted(const stdfs::path& root) {
    std::error_code why;

    stdfs::create_directories(root / "Artysta" / "Album (1999)", why);

    std::ofstream{root / "Artysta" / "Album (1999)" / "01 - Jeden.mp3"} << "x";

    founded(twa::shelf::Library{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::music}, twa::codecs::json()).get();
}

}

// A folder that cannot be entered leaves the panel where it was, and the folder there keeps its
// shelf scan: the items still arrive, and `only` does not hide everything behind `..`.
TRIAL("Screen: a failed entry leaves the library's scan running") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path root = nooked("twa-ekran-skan-zostaje");

    artisted(root);

    const auto held = std::make_shared<Counted>();

    twa::ui::Panels one{settings, twa::codecs::Readers{{}, twa::codecs::Meta{held}}};

    one.visit(one.left(), root / "Artysta");

    ought(awaited(loop, [&one, &held] { return one.left()->shelving() && held->asked.load() == 1; }));

    one.visit(one.left(), root / "Artysta" / "brak");

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    same(one.left()->where(), root / "Artysta");
    ought(one.left()->shelving());

    held->released.store(true);

    ought(awaited(loop, [&one] { return !one.left()->shelving(); }));
    same(one.left()->items().size(), std::size_t{1});
    ought(!held->stopped.load());
}

// Refreshes asked for while the shelf scan of a library folder runs read only the listing, so a new
// entry shows at once, and the scan goes on; one full reading goes after it: copying many films
// into a library would otherwise restart the scan after every film, and no scan would finish.
TRIAL("Screen: refreshes during a shelf scan read the listing and leave the scan going") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path root = nooked("twa-ekran-skan-odswiezenia");

    artisted(root);

    const auto held = std::make_shared<Counted>();

    twa::ui::Panels one{settings, twa::codecs::Readers{{}, twa::codecs::Meta{held}}};

    one.visit(one.left(), root / "Artysta");

    ought(awaited(loop, [&one, &held] { return one.left()->shelving() && held->asked.load() == 1; }));

    std::ofstream{root / "Artysta" / "folder.jpg"} << "x";

    for (int step = 0; step < 5; ++step) {
        one.revisit(root / "Artysta");

        settled(loop);
    }

    ought(awaited(loop, [&one, &root] {
        for (const talcite::fs::Entry& each : one.left()->entries())
            if (each.where == root / "Artysta" / "folder.jpg") return true;

        return false;
    }));
    ought(one.left()->shelving());
    same(held->asked.load(), 1);
    ought(!held->stopped.load());

    held->released.store(true);

    ought(awaited(loop, [&held] { return held->asked.load() == 2; }));
    ought(awaited(loop, [&one] { return !one.left()->shelving(); }));

    settled(loop);

    same(held->asked.load(), 2);
    same(one.left()->items().size(), std::size_t{1});
}

// A job that has ended earns a folder its owed full reading at once, even while the next job is
// still at work (here it waits on a question): a chain of jobs does not leave the scan of a library
// folder waiting for the end of the whole queue (`Panels::hauling`).
TRIAL("Screen: a job ended gives a folder the full reading while the next job runs") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path root = nooked("twa-ekran-skan-po-zadaniu");
    const stdfs::path into = nooked("twa-ekran-skan-po-zadaniu-cel");

    artisted(root);

    std::ofstream{root / "Artysta" / "a.txt"} << "nowy a";
    std::ofstream{root / "Artysta" / "b.txt"} << "nowy b";
    std::ofstream{into / "a.txt"} << "stary a";
    std::ofstream{into / "b.txt"} << "stary b";

    const auto held = std::make_shared<Counted>();

    held->released.store(true);

    twa::ui::Panels one{settings, twa::codecs::Readers{{}, twa::codecs::Meta{held}}};

    one.visit(one.right(), into);
    one.visit(one.left(), root / "Artysta");

    ought(awaited(loop, [&one] { return !one.left()->shelving() && one.left()->items().size() == 1 && !one.right()->entries().empty(); }));

    const auto pointed = [&one](const char* name) {
        for (std::size_t at = 0; at < one.left()->entries().size(); ++at)
            if (one.left()->entries()[at].where.filename() == name) one.left()->table()->which(at);
    };

    // Two jobs out of the library, both asking about the file they would replace.
    pointed("a.txt");
    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);
    pointed("b.txt");
    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr && !one.left()->shelving(); }));

    // While the first job waits, a new album comes and the library folder is refreshed: in the
    // middle of a job that reads the listing alone, and the full reading is owed.
    std::error_code why;

    stdfs::create_directories(root / "Artysta" / "Nowy (2001)", why);
    std::ofstream{root / "Artysta" / "Nowy (2001)" / "01 - Dwa.mp3"} << "x";

    one.revisit(root / "Artysta");

    ought(awaited(loop, [&one, &root] {
        for (const talcite::fs::Entry& each : one.left()->entries())
            if (each.where == root / "Artysta" / "Nowy (2001)") return true;

        return false;
    }));
    same(one.left()->items().size(), std::size_t{1});

    // The first job ends; the second asks at once, and the folder gets its full reading meanwhile.
    pressed(one, U'S');

    ought(awaited(loop, [&one] { return one.left()->items().size() == 2; }));
    ought(one.modals()->current() != nullptr && one.hauling());

    pressed(one, U'S');

    ought(awaited(loop, [&one] { return !one.hauling(); }));
}

// Leaving a library folder for "This computer" stops its shelf scan, as entering another folder
// does.
TRIAL("Screen: This computer stops the shelf scan of the folder left") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path root = nooked("twa-ekran-skan-komputer");

    artisted(root);

    const auto held = std::make_shared<Counted>();

    twa::ui::Panels one{settings, twa::codecs::Readers{{}, twa::codecs::Meta{held}}};

    one.visit(one.left(), root / "Artysta");

    ought(awaited(loop, [&one, &held] { return one.left()->shelving() && held->asked.load() == 1; }));

    one.visit(one.left(), {});

    ought(awaited(loop, [&one] { return one.left()->computer(); }));
    ought(awaited(loop, [&held] { return held->stopped.load(); }));
    ought(!one.left()->shelving());
}

// In a library F8 can go without the question (shelf.confirm_erase off); outside a library, and in
// a library with the option on, it asks as always.
TRIAL("Screen: F8 in a library asks only with confirm_erase on") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path root = nooked("twa-ekran-f8-biblioteka");

    std::ofstream{root / "notatki.txt"} << "x";
    std::ofstream{root / "lista.txt"} << "x";

    founded(twa::shelf::Library{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}, twa::codecs::json()).get();

    twa::ui::Panels one{settings};

    one.visit(one.left(), root);

    ought(awaited(loop, [&one, &root] { return one.left()->where() == root && !one.left()->entries().empty() && !one.left()->shelving(); }));
    ought(one.left()->shelved());

    const auto pointed = [&one](const char* name) {
        for (std::size_t at = 0; at < one.left()->entries().size(); ++at)
            if (one.left()->entries()[at].where.filename() == name) one.left()->table()->which(at);
    };

    pointed("notatki.txt");

    ought(pressed(one, talcite::ui::Code::f8));
    ought(one.modals()->current() != nullptr);

    one.modals()->close();

    settings.set("shelf", "confirm_erase", false);

    pointed("notatki.txt");

    ought(pressed(one, talcite::ui::Code::f8));
    ought(one.modals()->current() == nullptr);
    // On Windows a file being deleted answers "access denied" until the last handle on it is
    // closed; it is gone only when the question has an answer and the answer is no.
    ought(awaited(loop, [&root] {
        std::error_code why;

        return !stdfs::exists(root / "notatki.txt", why) && !why;
    }));
    ought(stdfs::exists(root / "lista.txt"));
}
