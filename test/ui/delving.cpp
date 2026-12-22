#include <chrono>
#include <cstddef>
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
#include "filter.hpp"
#include "folder.hpp"
#include "said.hpp"
#include "screen.hpp"

// The filter in depth: "⤓" (Alt+D) searches the whole tree below the folder of the card by the
// filter's text, what it finds shown in the card as it comes, with the folder each lies in; the
// `.twa` of libraries passed by; the search stopped, searched anew (Ctrl+R) and given up (Esc);
// what the queue takes away leaves the list; "Go to the file" (Ctrl+Enter) takes the card there.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::Filter;
using twa::Filtering;
using twa::FolderCard;
using twa::Screen;
using twa::trial::Desk;

// A home with films in it and below it, a text beside them and the `.twa` of a library.
void furnish(Desk& desk) {
    desk.make_folder("/home/A/inner");
    desk.make_folder("/home/B");
    desk.make_folder("/home/.twa/trash");
    desk.write_file("/home/top.mkv", "t");
    desk.write_file("/home/A/x.mkv", "xx");
    desk.write_file("/home/A/inner/y.mkv", "yyy");
    desk.write_file("/home/B/z.txt", "z");
    desk.write_file("/home/.twa/trash/w.mkv", "w");
}

// Whether something stands at `where` on the disk of `desk`.
bool there(Desk& desk, const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value(); }

// A screen over the memory of `desk`, home at /home, shown on `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        settle();
    }

    // The folder card of the first pane.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[0]->card()); }

    // Settles the loop of the desk and then the scene.
    void settle() const {
        QUIETED(desk_.loop);
        scene_.wait(0ms);
    }

    // Waits for the search in depth of the card to end, then settles.
    void searched() const {
        UNTIL(desk_.loop, !folder().working());
        settle();
    }

    // The text of the cell `column` of the row named `name` of the card.
    [[nodiscard]] std::string cell(const std::string& name, std::size_t column) const {
        const std::vector<std::string> names = folder().names();

        for (std::size_t row = 0; row < names.size(); ++row)
            if (names[row] == name) return folder().rows()->entry(row, column).text;

        return "(none)";
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;

private:
    Desk& desk_;
    Scene& scene_;
};

}

// The filter's text in depth finds names in the whole tree below the folder, each row named by its
// place under it and showing the folder it lies in ("" for the folder itself), the `.twa` of a
// library passed by; the row of state says what was searched, how much was found and its size.
// Without depth the same text finds only the folder's own entries again.
TRIAL("Delving: the filter in depth finds names in the whole tree") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();
    Filtering deep;

    deep.deep = true;
    card.filter(Filter{"mkv", deep});

    OUGHT(card.working());

    shown.searched();
    SAME(card.names(), (std::vector<std::string>{"..", "top.mkv", "A/x.mkv", "A/inner/y.mkv"}));
    SAME(shown.cell("A/x.mkv", 1), std::string{"A"});
    SAME(shown.cell("A/inner/y.mkv", 1), std::string{"A/inner"});
    SAME(shown.cell("top.mkv", 1), std::string{});
    SAME(card.delve()->folders, std::size_t{4});
    OUGHT(!card.changeable());
    OUGHT(scene.where(twa::said::filter::delved("mkv") + " " + twa::said::filter::hits(3, "3") + " · " + tal::text::size(6)).has_value());
    OUGHT(scene.where(twa::said::filter::place()).has_value());

    card.filter(Filter{"mkv", Filtering{}});
    shown.settle();

    OUGHT(!card.delve().has_value());
    SAME(card.names(), (std::vector<std::string>{"..", "top.mkv"}));
}

// Ctrl+F, Alt+D and the text typed search in depth; what the queue throws away leaves the list, and
// Ctrl+R searches anew, finding what came since. Ctrl+Enter on a find takes the card to its
// folder, the cursor on it, the search given up; the next filter starts without depth. Esc gives
// up a search back in the folder. A search stopped keeps what it found.
TRIAL("Delving: typed in the line, followed, searched anew, gone to") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    scene.press(Key{U'f', Mods{.ctrl = true}});
    shown.settle();
    scene.press(Key{U'd', Mods{.alt = true}});
    scene.type("mkv");
    shown.searched();

    SAME(card.names().size(), std::size_t{4});

    scene.press(Key{Code::enter});
    shown.settle();
    card.point("A/x.mkv");
    shown.settle();
    scene.press(Key{Code::remove});
    shown.settle();

    OUGHT(!there(desk, "/home/A/x.mkv"));
    SAME(card.names(), (std::vector<std::string>{"..", "top.mkv", "A/inner/y.mkv"}));

    desk.write_file("/home/B/new.mkv", "n");
    scene.press(Key{U'r', Mods{.ctrl = true}});
    shown.searched();

    SAME(card.names(), (std::vector<std::string>{"..", "B/new.mkv", "top.mkv", "A/inner/y.mkv"}));

    card.point("A/inner/y.mkv");
    shown.settle();
    scene.press(Key{Code::enter, Mods{.ctrl = true}});
    shown.settle();

    OUGHT(card.folder().same(Path{"/home/A/inner"}));
    OUGHT(!card.delve().has_value());
    OUGHT(card.filter().empty());
    SAME(card.names()[card.cursor()], std::string{"y.mkv"});

    card.go(Path{"/home"});
    shown.settle();
    scene.press(Key{U'f', Mods{.ctrl = true}});
    shown.settle();
    scene.press(Key{U'd', Mods{.alt = true}});
    scene.type("txt");
    shown.searched();

    SAME(card.names(), (std::vector<std::string>{"..", "B/z.txt"}));

    scene.press(Key{Code::escape});
    shown.settle();

    OUGHT(!card.delve().has_value());
    SAME(card.names(), (std::vector<std::string>{"..", ".twa", "A", "B", "top.mkv"}));

    Filtering deep;

    deep.deep = true;
    card.filter(Filter{"mkv", deep});
    card.stop();
    shown.settle();

    OUGHT(!card.working());
    OUGHT(card.delve().has_value());
}
