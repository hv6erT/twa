#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/elevation.hpp"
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

// "As administrator" for a name given on the spot: a new folder or a new name refused for want of
// rights ends the naming and opens a window with why, its "As administrator" focused; chosen, the
// name is given through the helper with those rights and the mark at the foot shows that it runs,
// until a click on it ends it. Cancel leaves things as they were; a refusal in the system's window
// is said in a window; without a way to the rights the name waits with why.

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

// A screen over the slow disk of `desk`, home at /home, its operations and namings lifted through
// `elevation`, shown on `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::shared_ptr<tal::fs::Elevation> elevation) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.slow}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        screen->set_elevation(tal::Port<tal::fs::Elevation>{std::move(elevation)});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card of the first pane.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[0]->card()); }

    // The field of a name given on the spot, when it has the focus.
    [[nodiscard]] tal::Field* editor() const {
        auto* field = dynamic_cast<tal::Field*>(screen->document()->focused());

        return field != nullptr && field->has_class("editor") ? field : nullptr;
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

// A folder of the system's, where the person's account changes nothing, with a file in it.
void furnish(Desk& desk) {
    desk.make_folder("/home/Systemowy");
    desk.write_file("/home/Systemowy/hosts", "h");
    desk.slow->guarded = {"/home/Systemowy"};
}

// Whether something stands at `where` on the disk of `desk`.
bool there(Desk& desk, const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value(); }

// The first three words of `text`: a window wraps the rest where it fits.
std::string opening(const std::string& text) {
    std::size_t end = 0;

    for (int words = 0; words < 3 && end != std::string::npos; ++words) end = text.find(' ', end + 1);

    return text.substr(0, end);
}

}

// A new folder refused opens the window with why and "As administrator" focused; Enter makes the
// folder through the helper, which the foot then marks; a click on the mark ends it.
TRIAL("As administrator: a new folder made through the helper, its mark at the foot") {
    Desk desk;
    Scene scene{{.screen = {130, 30}}};

    furnish(desk);

    const auto elevation = std::make_shared<tal::fs::ScriptedElevation>(desk.memory);
    Shown shown{desk, scene, elevation};

    shown.folder().go(Path{"/home/Systemowy"});
    settle(desk, scene);

    OUGHT(!scene.where(twa::said::commands::elevation_end()).has_value());

    scene.press(Key{U'n', Mods{.ctrl = true}});
    scene.wait(0ms);

    OUGHT(shown.editor() != nullptr);

    if (shown.editor() == nullptr) return;

    shown.editor()->text = std::string{"Nowy"};
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(!there(desk, "/home/Systemowy/Nowy"));
    OUGHT(scene.where(opening(twa::said::operations::no_rights_lift("/home/Systemowy"))).has_value());
    OUGHT(scene.where(twa::said::forms::answers::elevate::text()).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(there(desk, "/home/Systemowy/Nowy"));
    OUGHT(shown.editor() == nullptr);
    SAME(elevation->started, std::size_t{1});

    const std::optional<tal::Spot> mark = scene.where(twa::said::commands::elevation_end());

    OUGHT(mark.has_value() && mark->y == 29);

    if (mark) scene.click(*mark);

    settle(desk, scene);

    OUGHT(!elevation->running());
    OUGHT(!scene.where(twa::said::commands::elevation_end()).has_value());
}

// Cancel leaves things as they were, the naming over, as in Explorer; refused in the system's
// window, a window says so; without a way to the rights, no window comes and the name waits with
// why.
TRIAL("As administrator: cancelled, refused by the person, impossible") {
    Desk desk;
    Scene scene{{.screen = {130, 30}}};

    furnish(desk);

    const auto elevation = std::make_shared<tal::fs::ScriptedElevation>(desk.memory);
    Shown shown{desk, scene, elevation};
    const auto rename_to = [&](const std::string& name) {
        shown.folder().point("hosts");
        scene.press(Key{Code::f2});
        scene.wait(0ms);

        if (shown.editor() == nullptr) return false;

        shown.editor()->text = name;
        scene.press(Key{Code::enter});
        settle(desk, scene);

        return true;
    };

    shown.folder().go(Path{"/home/Systemowy"});
    settle(desk, scene);

    OUGHT(rename_to("hosts.bak"));
    OUGHT(scene.where(twa::said::forms::answers::elevate::text()).has_value());
    OUGHT(!shown.folder().naming().has_value());

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(!scene.where(twa::said::forms::answers::elevate::text()).has_value());
    OUGHT(there(desk, "/home/Systemowy/hosts"));
    OUGHT(!there(desk, "/home/Systemowy/hosts.bak"));

    elevation->refusal = tal::Trouble{tal::Kind::refused, "No."};

    OUGHT(rename_to("hosts.bak"));

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(scene.where(opening(twa::said::operations::lift_refused())).has_value());
    SAME(elevation->started, std::size_t{0});
    OUGHT(there(desk, "/home/Systemowy/hosts"));

    scene.press(Key{Code::enter});
    settle(desk, scene);
    elevation->possible = false;

    OUGHT(rename_to("hosts.bak"));
    OUGHT(!scene.where(twa::said::forms::answers::elevate::text()).has_value());
    OUGHT(shown.folder().naming().has_value() && shown.folder().naming()->flaw == twa::said::operations::no_rights("/home/Systemowy"));
}
