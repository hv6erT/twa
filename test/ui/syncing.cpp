#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <sstream>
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
#include "foldercomparison.hpp"
#include "properties.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "sending.hpp"
#include "synctext.hpp"

// "Compare with…": the folder of a card compared with that of another pane by the line of the card,
// its rows the differences and where each goes; the courses turned by the space bar, the mouse and
// the menu; the options; both versions side by side; and the folders synchronized, asked first when
// something would be lost, and compared again after.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::Course;
using twa::Direction;
using twa::FolderCard;
using twa::FolderView;
using twa::Screen;
using twa::Sending;
using twa::trial::Desk;

namespace said = twa::said::syncing;

// Writes `text` to the file `where` on the disk of `desk`, changed `after` a moment long ago.
void date_file(Desk& desk, const std::string& where, const std::string& text, std::chrono::seconds after) {
    desk.write_file(where, text);

    tal::fs::Changing how;

    how.modified = std::chrono::system_clock::time_point{std::chrono::seconds{1'700'000'000}} + after;
    tal::wait(desk.loop, desk.memory->change(Path{where}, how));
}

// Two folders, "/here" and "/there": a file only here, one only there, one newer here, one newer
// there, one of the same day but another size, and one the same.
void furnish(Desk& desk) {
    desk.make_folder("/home");
    desk.make_folder("/here/A");
    desk.make_folder("/there/A");
    date_file(desk, "/here/A/mine", "m", 0s);
    date_file(desk, "/there/theirs", "t", 0s);
    date_file(desk, "/here/ahead", "new", 100s);
    date_file(desk, "/there/ahead", "old", 0s);
    date_file(desk, "/here/behind", "old", 0s);
    date_file(desk, "/there/behind", "newest", 100s);
    date_file(desk, "/here/odd", "one", 0s);
    date_file(desk, "/there/odd", "three", 0s);
    date_file(desk, "/here/same", "s", 0s);
    date_file(desk, "/there/same", "s", 0s);
}

// What the file `where` on the disk of `desk` holds, or "none".
std::string held(Desk& desk, const char* where) {
    const std::optional<tal::Bytes> bytes = tal::wait(desk.loop, desk.memory->read(Path{where}));

    return bytes ? tal::text::of(*bytes) : std::string{"none"};
}

// Clicks `sign` in the line of `scene` that names `name`.
void click_sign(Scene& scene, const std::string& name, const std::string& sign) {
    std::istringstream text{scene.text()};
    std::string line;

    for (int y = 0; std::getline(text, line); ++y) {
        const std::size_t named = line.find(name);
        const std::size_t at = named == std::string::npos ? named : line.find(sign, named);

        if (at == std::string::npos) continue;

        scene.click(tal::Spot{tal::text::width(line.substr(0, at)), y});

        return;
    }
}

// A screen over the memory of `desk`, home at /home, shown on `scene`, its panes in `layout`.
struct Shown {
    Shown(Desk& desk, Scene& scene, const char* layout = "cols2") : document(scene.time()), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        settle();

        twa::Workspace& space = screen->workspace();

        space.lay(layout);

        for (twa::Pane* one : space.panes())
            if (one->cards().empty()) (void)space.add(std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"}), *one);

        space.activate(*space.panes()[0]);
        settle();
    }

    // The folder card of the pane numbered `pane`, and its view.
    [[nodiscard]] FolderCard& folder(std::size_t pane = 1) const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[pane - 1]->card()); }

    [[nodiscard]] FolderView& view(std::size_t pane = 1) const { return dynamic_cast<FolderView&>(*screen->workspace().panes()[pane - 1]->view()); }

    // Shows `where` in the pane numbered `pane`.
    void go(std::size_t pane, const char* where) const {
        folder(pane).go(Path{where});
        settle();
    }

    // Presses `key`, then settles.
    void press(Key key) const {
        scene_.press(key);
        settle();
    }

    // Settles the loop of the desk and then the scene, twice: what is laid out may take the focus.
    void settle() const {
        for (int once = 0; once < 2; ++once) {
            QUIETED(desk_.loop);
            scene_.wait(0ms);
        }
    }

    // Waits until the first card knows what it is compared with, and is done comparing: a folder
    // typed is read a moment later.
    void compared() const {
        UNTIL(desk_.loop, folder().sending() && folder().sending()->there != Sending::There::reading && (folder().comparison() == nullptr || !folder().comparison()->going()));
        settle();
    }

    // Begins comparing the folder of the first pane by its key, and waits until it is done.
    void compare() const {
        press(Key{Code::f2, Mods{.shift = true}});
        compared();
    }

    // The sign in the row of the difference at `place`, or nothing when there is no such row.
    [[nodiscard]] std::string sign(const std::string& place) const {
        const std::vector<std::string> names = folder().names();

        for (std::size_t row = 0; row < names.size(); ++row)
            if (names[row] == place) return folder().rows()->entry(row, folder().narrow() ? 1 : 3).text;

        return {};
    }

    // Puts the cursor on the difference at `place`.
    void point(const std::string& place) const {
        const std::vector<std::string> names = folder().names();

        for (std::size_t row = 0; row < names.size(); ++row)
            if (names[row] == place) folder().set_cursor(row);

        settle();
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;

private:
    Desk& desk_;
    Scene& scene_;
};

}

// Shift+F2 compares with the folder of the other pane, which says so on its strip; the rows are the
// differences with their signs, the foot counts them, the focus is on them, and what would change
// the entries is disabled. The same files show when asked for. Esc ends it with the folder as it
// was.
TRIAL("Comparing folders: the differences in the card") {
    Desk desk;

    furnish(desk);

    Scene scene{{.screen = {160, 40}}};
    Shown shown{desk, scene};

    shown.go(1, "/here");
    shown.go(2, "/there");
    shown.compare();

    OUGHT(shown.folder().comparison() != nullptr);
    OUGHT(shown.folder().names() == (std::vector<std::string>{"A/mine", "ahead", "behind", "odd", "theirs"}));
    SAME(shown.sign("A/mine"), std::string{"→"});
    SAME(shown.sign("ahead"), std::string{"→"});
    SAME(shown.sign("behind"), std::string{"←"});
    SAME(shown.sign("odd"), std::string{"≠"});
    SAME(shown.sign("theirs"), std::string{"←"});
    SAME(shown.view().status(), std::string{"→ 2 · ← 2 · ≠ 1 · "} + said::alike_count("1"));
    OUGHT(shown.view().table().focused());
    OUGHT(!shown.screen->workspace().panes()[1]->note().empty());
    OUGHT(scene.text().find(said::aimed()) != std::string::npos);
    OUGHT(scene.text().find(said::column_there()) != std::string::npos);

    shown.press(Key{Code::home});

    for (const char* id : {"trash", "erase", "rename", "folder-new", "paste"}) OUGHT(!shown.screen->commands().find(id)->enabled());

    shown.folder().show_alike(true);
    shown.settle();
    SAME(shown.sign("same"), std::string{"="});

    shown.press(Key{Code::escape});
    OUGHT(!shown.folder().sending().has_value());
    OUGHT(shown.folder().names() == (std::vector<std::string>{"..", "A", "ahead", "behind", "odd", "same"}));
    OUGHT(shown.screen->workspace().panes()[1]->note().empty());
    shown.press(Key{Code::end});
    OUGHT(shown.screen->commands().find("trash")->enabled());
}

// The space bar turns where the difference under the cursor goes, for all the marked ones when it
// is marked; a click on its sign does so too; a new direction settles them all anew.
TRIAL("Comparing folders: courses turned") {
    Desk desk;

    furnish(desk);

    Scene scene{{.screen = {160, 40}}};
    Shown shown{desk, scene};

    shown.go(1, "/here");
    shown.go(2, "/there");
    shown.compare();
    shown.point("odd");
    shown.press(Key{U' '});
    SAME(shown.sign("odd"), std::string{"→"});
    shown.press(Key{U' '});
    SAME(shown.sign("odd"), std::string{"←"});
    shown.press(Key{U' '});
    SAME(shown.sign("odd"), std::string{"·"});

    shown.point("theirs");
    shown.press(Key{U' '});
    shown.press(Key{U' '});
    SAME(shown.sign("theirs"), std::string{"✕"});

    shown.folder().select_all(true);
    shown.point("ahead");
    shown.press(Key{U' '});
    SAME(shown.sign("ahead"), std::string{"←"});
    SAME(shown.sign("odd"), std::string{"←"});
    SAME(shown.sign("A/mine"), std::string{"→"});
    shown.folder().select_all(false);
    shown.settle();

    click_sign(scene, "odd", "←");
    shown.settle();
    SAME(shown.sign("odd"), std::string{"·"});

    shown.folder().set_direction(Direction::mirror);
    shown.settle();
    SAME(shown.sign("odd"), std::string{"→"});
    SAME(shown.sign("theirs"), std::string{"✕"});
    SAME(shown.sign("behind"), std::string{"→"});
}

// Both ways nothing is lost, so Enter synchronizes at once; the folders are compared again and are
// the same but for what was not decided. Undone, they are as before.
TRIAL("Comparing folders: synchronized both ways") {
    Desk desk;

    furnish(desk);

    Scene scene{{.screen = {160, 40}}};
    Shown shown{desk, scene};

    shown.go(1, "/here");
    shown.go(2, "/there");
    shown.compare();
    shown.press(Key{Code::enter});
    shown.compared();

    SAME(held(desk, "/there/A/mine"), std::string{"m"});
    SAME(held(desk, "/here/theirs"), std::string{"t"});
    SAME(held(desk, "/there/ahead"), std::string{"new"});
    SAME(held(desk, "/here/behind"), std::string{"newest"});
    OUGHT(shown.folder().names() == (std::vector<std::string>{"odd"}));

    shown.press(Key{U' '});
    shown.press(Key{Code::enter});
    shown.compared();
    SAME(held(desk, "/there/odd"), std::string{"one"});
    OUGHT(shown.folder().names().empty());
    OUGHT(scene.text().find(said::equal()) != std::string::npos);
    OUGHT(!shown.folder().givable());

    shown.press(Key{Code::escape});
    shown.screen->commands().find("undo")->run();
    shown.settle();
    SAME(held(desk, "/there/odd"), std::string{"three"});
    shown.screen->commands().find("undo")->run();
    shown.settle();
    SAME(held(desk, "/there/A/mine"), std::string{"none"});
    SAME(held(desk, "/here/behind"), std::string{"old"});
}

// There as here: what is thrown away and the newer version lost are said in a question first, which
// changes nothing when cancelled.
TRIAL("Comparing folders: asked before something is lost") {
    Desk desk;

    furnish(desk);

    Scene scene{{.screen = {160, 40}}};
    Shown shown{desk, scene};

    shown.go(1, "/here");
    shown.go(2, "/there");
    shown.compare();
    shown.folder().set_direction(Direction::mirror);
    shown.settle();
    shown.press(Key{Code::enter});

    OUGHT(scene.text().find(said::question()) != std::string::npos);
    OUGHT(scene.text().find(said::outdated(1, "1")) != std::string::npos);
    shown.press(Key{Code::escape});
    SAME(held(desk, "/there/theirs"), std::string{"t"});

    shown.press(Key{Code::enter});
    shown.press(Key{Code::tab, Mods{.shift = true}});
    shown.press(Key{Code::enter});
    shown.compared();
    SAME(held(desk, "/there/theirs"), std::string{"none"});
    SAME(held(desk, "/there/behind"), std::string{"old"});
    SAME(held(desk, "/there/odd"), std::string{"one"});
    OUGHT(shown.folder().names().empty());
}

// Without another folder the line waits for one, and says why one will not do: missing, a file, the
// folder itself, one in it. Typed, a folder is compared with, Enter going to the differences.
TRIAL("Comparing folders: the other folder pointed at") {
    Desk desk;

    furnish(desk);

    Scene scene{{.screen = {160, 40}}};
    Shown shown{desk, scene, "one"};

    shown.go(1, "/here");
    shown.press(Key{Code::f2, Mods{.shift = true}});
    OUGHT(shown.view().typing_target());
    SAME(shown.view().status(), said::point());

    for (const auto& [typed, why] : {std::pair{"/nowhere", said::missing()}, std::pair{"/there/odd", said::file()}, std::pair{"/here", said::itself()}, std::pair{"/here/A", said::nested()}}) {
        shown.folder().send_to(typed, true);
        shown.compared();
        SAME(shown.view().status(), why);
        OUGHT(shown.folder().comparison() == nullptr);
    }

    shown.folder().send_to("/there", true);
    shown.compared();
    OUGHT(shown.folder().comparison() != nullptr);
    OUGHT(shown.view().typing_target());
    shown.press(Key{Code::enter});
    OUGHT(shown.view().table().focused());
    shown.press(Key{Code::tab});
    OUGHT(shown.view().typing_target());
}

// The options: the direction, what is compared and the same files, by their choices; Tab goes round
// them. By contents, a file touched without a change is the same.
TRIAL("Comparing folders: the options of the line") {
    Desk desk;

    furnish(desk);
    date_file(desk, "/there/touched", "x", 500s);
    date_file(desk, "/here/touched", "x", 0s);

    Scene scene{{.screen = {160, 40}}};
    Shown shown{desk, scene};

    shown.go(1, "/here");
    shown.go(2, "/there");
    shown.compare();
    SAME(shown.sign("touched"), std::string{"←"});

    shown.folder().open_sending_options(true);
    shown.settle();
    OUGHT(shown.view().direction_choice()->focused());
    shown.press(Key{Code::right});
    OUGHT(shown.folder().sending()->direction == Direction::there);
    SAME(shown.sign("theirs"), std::string{"·"});
    shown.press(Key{Code::tab});
    OUGHT(shown.view().likeness_choice()->focused());
    shown.press(Key{Code::right});
    shown.compared();
    SAME(shown.sign("touched"), std::string{});
    shown.press(Key{Code::tab});
    OUGHT(shown.view().alike_choice()->focused());
    shown.press(Key{Code::right});
    SAME(shown.sign("touched"), std::string{"="});
    shown.press(Key{Code::tab});
    OUGHT(shown.view().target_field()->focused());
}

// Ctrl+D compares both versions of the difference under the cursor by their properties, in a card
// over the comparison; Esc closes it, and the comparison is there again with its line. One missing
// on a side has nothing to compare.
TRIAL("Comparing folders: both versions side by side") {
    Desk desk;

    furnish(desk);

    Scene scene{{.screen = {160, 40}}};
    Shown shown{desk, scene};

    shown.go(1, "/here");
    shown.go(2, "/there");
    shown.compare();
    shown.point("theirs");
    shown.press(Key{U'd', Mods{.ctrl = true}});
    OUGHT(dynamic_cast<twa::PropertiesCard*>(shown.screen->workspace().panes()[0]->card()) == nullptr);

    shown.point("odd");
    shown.press(Key{U'd', Mods{.ctrl = true}});

    const auto* card = dynamic_cast<twa::PropertiesCard*>(shown.screen->workspace().panes()[0]->card());

    OUGHT(card != nullptr);
    SAME(card->entries().size(), std::size_t{2});
    OUGHT(card->entries()[1].where == Path{"/there/odd"});

    shown.press(Key{Code::escape});
    OUGHT(shown.folder().comparison() != nullptr);
    OUGHT(shown.view().target_field() != nullptr);
    OUGHT(shown.view().table().focused());
}

// In a narrow card a row says in words what is on the other side.
TRIAL("Comparing folders: a narrow card") {
    Desk desk;

    furnish(desk);

    Scene scene{{.screen = {80, 30}}};
    Shown shown{desk, scene};

    shown.go(1, "/here");
    shown.go(2, "/there");
    shown.compare();

    OUGHT(shown.folder().narrow());
    OUGHT(scene.text().find(said::none_there()) != std::string::npos);
    SAME(shown.sign("behind"), std::string{"←"});
}
