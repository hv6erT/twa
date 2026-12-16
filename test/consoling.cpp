#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>

#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/settings.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "console.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "options.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "workspace.hpp"

// The console of a folder (Ctrl+O): the shell the options name, or the system's, in the folder of
// the active card, run again once it ends, the card closed by Ctrl+W.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::ConsoleCard;
using twa::FolderCard;
using twa::Screen;
using twa::trial::Desk;

// A screen over the disk of `desk`, home at /home, on its scripted programs, with `settings`, shown
// on `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::shared_ptr<tal::Settings> settings) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::nullopt, std::move(settings));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        settle(desk, scene);
    }

    // Settles the loop of `desk` and then the scene.
    static void settle(Desk& desk, Scene& scene) {
        QUIETED(desk.loop);
        scene.wait(0ms);
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card shown in the first pane.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[0]->card()); }

    // The console card of the workspace, or none.
    [[nodiscard]] ConsoleCard* console() const {
        for (twa::Card* one : screen->workspace().cards())
            if (auto* found = dynamic_cast<ConsoleCard*>(one)) return found;

        return nullptr;
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;
};

}

// Ctrl+O runs the shell the options name in a console card of the active pane, in the folder of
// its folder card, the focus on the terminal. Once the shell ends the foot says how and that Enter
// runs it again, which it does on a new terminal that takes the focus; Ctrl+W closes the card. The
// options keep the shell in their part of the console; empty, a new console runs the system's.
TRIAL("Console: the shell of a folder, run again, closed") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};
    int runs = 0;

    desk.make_folder("/home/A");
    desk.processes->add("/opt/shell", [&runs](tal::Running& with) -> tal::Task<int> {
        ++runs;
        co_await with.output.write(tal::bytes("shell " + std::to_string(runs)));

        if (runs == 2) (void)co_await with.input.read(1);

        co_return 0;
    });

    Shown shown{desk, scene, twa::trial::settings_of(desk, R"({"console": {"shell": "/opt/shell"}})")};

    shown.folder().go(Path{"/home/A"});
    Shown::settle(desk, scene);
    scene.press(Key{U'o', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    ConsoleCard* console = shown.console();

    OUGHT(console != nullptr);
    OUGHT(console->shell());
    SAME(shown.screen->workspace().panes().size(), std::size_t{1});
    SAME(shown.screen->workspace().panes()[0]->card(), static_cast<twa::Card*>(console));
    SAME(console->title(), twa::said::console::shell("A"));
    SAME(desk.processes->started().back().program, Path{"/opt/shell"});
    SAME(desk.processes->started().back().folder, Path{"/home/A"});
    OUGHT(desk.processes->started().back().mode == tal::Mode::terminal);
    SAME(shown.document.focused(), static_cast<tal::Node*>(console->terminal().get()));
    OUGHT(scene.where("shell 1").has_value());
    OUGHT(scene.where(twa::said::console::shell_ended("0")).has_value());

    const tal::Terminal* first = console->terminal().get();

    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);

    SAME(desk.processes->started().size(), std::size_t{2});
    OUGHT(console->terminal().get() != first);
    OUGHT(scene.where("shell 2").has_value());
    OUGHT(!scene.where("shell 1").has_value());
    SAME(shown.document.focused(), static_cast<tal::Node*>(console->terminal().get()));
    SAME(shown.console(), console);
    OUGHT(console->busy());
    OUGHT(!scene.where(twa::said::console::shell_ended("0")).has_value());

    console->run_again();
    Shown::settle(desk, scene);

    SAME(desk.processes->started().size(), std::size_t{2});

    scene.type("q");
    Shown::settle(desk, scene);

    OUGHT(!console->busy());
    OUGHT(scene.where(twa::said::console::shell_ended("0")).has_value());

    scene.press(Key{U'w', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    OUGHT(shown.console() == nullptr);

    ConsoleCard plain{tal::Command{Path{"/opt/shell"}, {}, {}, Path{"/home"}, tal::Mode::terminal}, "plain", tal::Port<tal::Processes>{desk.processes}};

    plain.run();
    QUIETED(desk.loop);
    plain.run_again();
    QUIETED(desk.loop);

    SAME(desk.processes->started().size(), std::size_t{3});

    auto shut = std::make_shared<ConsoleCard>(tal::Command{Path{"/opt/shell"}, {}, {}, Path{"/home"}, tal::Mode::terminal}, "shut", tal::Port<tal::Processes>{desk.processes});

    (void)shown.screen->workspace().add(shut, *shown.screen->workspace().panes()[0]);
    shut->run();
    Shown::settle(desk, scene);
    scene.press(Key{U'w', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    SAME(shown.console(), shut.get());

    shown.screen->show_options(twa::OptionsPart::console);
    Shown::settle(desk, scene);

    OUGHT(scene.where(twa::said::options::shell()).has_value());
    OUGHT(scene.where(twa::said::options::shell_hint(twa::system_shell().text()).substr(0, 24)).has_value());

    tal::Field* field = dynamic_cast<tal::Field*>(shown.document.focused());

    OUGHT(field != nullptr);
    SAME(*field->text, std::string{"/opt/shell"});

    shown.screen->options().set_console_shell("/opt/other");
    Shown::settle(desk, scene);

    SAME(*field->text, std::string{"/opt/shell"});

    scene.press(Key{Code::escape});
    Shown::settle(desk, scene);
    shown.screen->options().set_console_shell("/opt/third");
    Shown::settle(desk, scene);

    SAME(*field->text, std::string{"/opt/third"});

    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);

    OUGHT(shown.document.focused() == field);

    field->text = std::string{};
    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);

    SAME(shown.screen->options().console_shell(), std::string{});

    shown.screen->workspace().activate(*shown.screen->workspace().panes()[0]);
    scene.press(Key{U'o', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    SAME(desk.processes->started().back().program, twa::system_shell());
}
