#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "screen.hpp"
#include "said.hpp"

// The screen: the commands on their keys (panes, tabs, the folder, the palette, quitting), the
// split waiting for an arrow, and the layout kept and read back, a broken one kept until something
// changes.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Document;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::Screen;
using twa::trial::Desk;

// A screen of `layout` (none for the first time) over the disk of `desk`, home at /home, shown on
// `scene` with the focus in its active pane.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::optional<std::string> layout = std::nullopt) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"}, std::move(layout));
        (void)layers->open(screen);
        scene.show(document);
        screen->begun();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;
};

// The titles of the shown tabs of the panes in order.
std::vector<std::string> titles(const Screen& screen) {
    std::vector<std::string> made;

    for (const twa::Pane* one : screen.workspace().panes()) made.push_back(one->shown_view()->title());

    return made;
}

}

// Alt+D then an arrow splits the active pane to that side, a twin of its view in the new pane, and
// the arrow goes no further; any other key after Alt+D splits nothing and goes nowhere either. Tab
// and Shift+Tab go round the panes, Alt with a number to that pane; Ctrl+T opens a twin tab, Ctrl+W
// closes it; Backspace goes up in the active pane; Ctrl+P opens the palette, which runs a command;
// Ctrl+Q tells `Quit`.
TRIAL("Screen: the commands on their keys") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    desk.folder("/home/A");

    Shown shown{desk, scene};
    Screen& screen = *shown.screen;
    twa::Workspace& space = screen.workspace();
    int quits = 0;
    const tal::Hook quitting = screen.on<twa::Quit>([&quits](twa::Quit&) { ++quits; });

    SAME(titles(screen), (std::vector<std::string>{"home"}));

    const auto under = [&space](std::size_t pane) {
        const std::optional<tal::fs::Entry> one = dynamic_cast<twa::FolderView&>(*space.panes()[pane]->shown_view()).current();

        return one ? std::string{one->where.name()} : std::string{".."};
    };

    scene.press(Key{U'd', Mods{.alt = true}});
    scene.press(Key{U'a'});
    scene.press(Key{U'd', Mods{.alt = true}});
    scene.press(Key{Code::down});
    QUIETED(desk.loop);

    SAME(space.panes().size(), std::size_t{2});
    SAME(under(0), std::string{".."});

    scene.press(Key{U'w', Mods{.ctrl = true}});
    scene.press(Key{U'd', Mods{.alt = true}});
    scene.wait(0ms);

    OUGHT(scene.row(29).find(twa::said::split_hint()) != std::string::npos);

    scene.press(Key{Code::right});
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(titles(screen), (std::vector<std::string>{"home", "home"}));
    SAME(space.active(), space.panes()[1]);
    OUGHT(scene.row(29).find(twa::said::split_hint()) == std::string::npos);

    scene.press(Key{U'd', Mods{.alt = true}});
    scene.press(Key{U'x'});
    QUIETED(desk.loop);

    SAME(space.panes().size(), std::size_t{2});

    scene.press(Key{Code::tab});

    SAME(space.active(), space.panes()[0]);

    scene.press(Key{Code::tab, Mods{.shift = true}});

    SAME(space.active(), space.panes()[1]);

    scene.press(Key{U'1', Mods{.alt = true}});

    SAME(space.active(), space.panes()[0]);

    scene.type("a");
    scene.press(Key{Code::enter});
    QUIETED(desk.loop);

    SAME(titles(screen), (std::vector<std::string>{"A", "home"}));

    scene.press(Key{U't', Mods{.ctrl = true}});
    QUIETED(desk.loop);

    SAME(space.panes()[0]->count(), std::size_t{2});
    SAME(space.panes()[0]->shown_view()->title(), std::string{"A"});

    scene.press(Key{Code::backspace});
    QUIETED(desk.loop);

    SAME(titles(screen), (std::vector<std::string>{"home", "home"}));

    scene.press(Key{U'w', Mods{.ctrl = true}});
    scene.press(Key{U'w', Mods{.ctrl = true}});

    SAME(space.panes().size(), std::size_t{1});

    scene.press(Key{U'w', Mods{.ctrl = true}});

    SAME(space.panes().size(), std::size_t{1});
    SAME(space.panes()[0]->count(), std::size_t{1});

    scene.press(Key{U'p', Mods{.ctrl = true}});
    scene.wait(0ms);

    OUGHT(shown.layers->top() != shown.screen.get());

    scene.type(twa::said::commands::split_down());
    scene.press(Key{Code::enter});
    QUIETED(desk.loop);

    SAME(space.panes().size(), std::size_t{2});
    OUGHT(shown.layers->top() == shown.screen.get());

    scene.press(Key{U'q', Mods{.ctrl = true}});

    SAME(quits, 1);
}

// The layout of a screen read into another gives the same workspace; a layout that does not read is
// said in a message, the screen starts with one pane on the home folder, and the broken text stays
// unwritten until the layout changes.
TRIAL("Screen: the layout kept and read back, a broken one kept until it changes") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    desk.folder("/home/A");

    std::optional<std::string> kept;

    {
        Shown shown{desk, scene};

        scene.press(Key{U'd', Mods{.alt = true}});
        scene.press(Key{Code::down});
        QUIETED(desk.loop);
        scene.press(Key{U't', Mods{.ctrl = true}});
        QUIETED(desk.loop);

        kept = shown.screen->layout();
    }

    OUGHT(kept.has_value());

    {
        Shown shown{desk, scene, kept};

        OUGHT(shown.screen->broken().empty());
        SAME(shown.screen->layout(), kept);
        SAME(shown.screen->workspace().panes()[1]->count(), std::size_t{2});
        OUGHT(shown.layers->top() == shown.screen.get());
    }

    for (const char* broken : {"{", R"({"root": 3})", R"({"active": 1})", R"([1, 2])"}) {
        Shown shown{desk, scene, std::string{broken}};

        OUGHT(!shown.screen->broken().empty());
        SAME(titles(*shown.screen), (std::vector<std::string>{"home"}));
        OUGHT(shown.layers->top() != shown.screen.get());
        OUGHT(!shown.screen->layout().has_value());

        scene.press(Key{Code::enter});
        scene.wait(0ms);

        OUGHT(shown.layers->top() == shown.screen.get());

        scene.press(Key{U't', Mods{.ctrl = true}});
        QUIETED(desk.loop);

        OUGHT(shown.screen->layout().has_value());
    }
}
