#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/menu.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "said.hpp"
#include "screen.hpp"

// How the screen gives way as it gets small: the main menu folded under one title, the commands at
// the foot down to their keys, the columns of a folder from the right, the panes to the active one
// and, lowest of all, the bars over and under the panes.

namespace {

using namespace std::chrono_literals;
using tal::Path;
using tal::Size;
using tal::testing::Scene;
using twa::trial::Desk;

// A screen over the disk of `desk`, home at /home, laid out in two columns, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::nullopt, twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        screen->workspace().lay("cols2");
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The size of the pane numbered `number` (from 1).
    [[nodiscard]] Size pane(std::size_t number) const { return screen->workspace().panes().at(number - 1)->area().size; }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
};

}

// Wide, everything shows. Under 80 columns the commands at the foot show their keys alone, and in
// a pane too narrow for all its columns the modified time goes before the size. When the two
// panes no longer have 24 columns each, the active one takes the screen, the other none, and the
// main menu folds under "Menu"; another pane made active takes it. With fewer than 12 rows the
// bar over the panes goes, under 11 the foot too.
TRIAL("Narrowing: the menu, the shortcuts, the columns, the panes and the bars give way") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    desk.make_folder("/home/A");
    desk.write_file("/home/a.txt", "a");

    Shown shown{desk, scene};
    const std::string palette = shown.screen->commands().find("palette")->text();

    OUGHT(scene.where(palette).has_value());
    OUGHT(scene.where(twa::said::folder::modified()).has_value());
    OUGHT(!shown.screen->menubar().folding());

    scene.resize({80, 34});
    scene.wait(0ms);

    OUGHT(scene.where(palette).has_value());

    scene.resize({79, 34});
    scene.wait(0ms);

    OUGHT(!scene.where(palette).has_value());
    OUGHT(scene.where("Ctrl+P").has_value());

    scene.resize({76, 24});
    scene.wait(0ms);

    OUGHT(!scene.where(palette).has_value());
    OUGHT(scene.where("Ctrl+P").has_value());
    OUGHT(!scene.where(twa::said::folder::modified()).has_value());
    OUGHT(scene.where(twa::said::folder::size()).has_value());
    OUGHT(!shown.screen->menubar().folding());
    OUGHT(scene.where(twa::said::mainmenu::help()).has_value());
    SAME(shown.pane(1).wide + shown.pane(2).wide, 76);

    scene.resize({44, 14});
    scene.wait(0ms);

    SAME(shown.pane(1), (Size{44, 12}));
    SAME(shown.pane(2), (Size{0, 0}));
    OUGHT(shown.screen->menubar().folding());
    OUGHT(scene.where(twa::said::top::menu()).has_value());
    OUGHT(!scene.where(twa::said::mainmenu::help()).has_value());

    OUGHT(shown.screen->workspace().focus(2));
    scene.wait(0ms);

    SAME(shown.pane(1), (Size{0, 0}));
    SAME(shown.pane(2), (Size{44, 12}));

    scene.resize({44, 11});
    scene.wait(0ms);

    SAME(shown.pane(2), (Size{44, 10}));
    SAME(shown.screen->menubar().area().size, (Size{0, 0}));
    OUGHT(scene.where("Ctrl+P").has_value());

    scene.resize({44, 10});
    scene.wait(0ms);

    SAME(shown.pane(2), (Size{44, 10}));
    OUGHT(!scene.where("Ctrl+P").has_value());

    scene.resize({120, 34});
    scene.wait(0ms);

    SAME(shown.pane(1).wide + shown.pane(2).wide, 120);
    OUGHT(scene.where(palette).has_value());
    OUGHT(!shown.screen->menubar().folding());
}
