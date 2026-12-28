#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/layouts.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/task.hpp"
#include "tal/terminal.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "browse.hpp"
#include "console.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "options.hpp"
#include "said.hpp"
#include "screen.hpp"

// T4: Enter on a file and "Open with". A program runs, one of windows on its own and one of the
// console in a card beside, which takes the focus, keeps what it wrote once it ends and closes on
// Enter then; closing it while it runs asks first; a program from the internet runs only when the
// window asking says so. Any other file opens by the rule of twa for its extension, or in the
// program the system gives its type; the system's answer is carried out. "Open with" offers the
// programs of the file, another program chosen in the window of the folders and, ticked, keeps the
// choice as the rule. The desktop is a scripted one.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::Spot;
using tal::testing::Scene;
using twa::ConsoleCard;
using twa::FolderCard;
using twa::Screen;
using twa::trial::Desk;
using twa::trial::button_said;
using twa::trial::spot_of;
using Way = tal::ScriptedDesktop::Way;

// The rows of "Open with" for two programs: theirs, "Other program…" and on Windows the system's
// window.
#ifdef _WIN32
constexpr std::size_t windows_rows = 4;
#else
constexpr std::size_t windows_rows = 3;
#endif

// A screen over the disk of `desk`, home at /home, on its scripted programs and desktop, with
// `settings`, shown on `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::shared_ptr<tal::Settings> settings = nullptr) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::nullopt, std::move(settings));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card shown in the first pane.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[0]->card()); }

    // The window on top of the screen, of the type `W`, or none.
    template <typename W>
    [[nodiscard]] W* top() const {
        return dynamic_cast<W*>(layers->top());
    }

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

// Settles the loop of `desk` and then the scene.
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
    QUIETED(desk.loop);
    scene.wait(0ms);
}

// Writes a file at `where` on the disk of `desk` that its desktop takes for a program running
// `mode`, in the file's folder.
void write_program(Desk& desk, const char* where, tal::Mode mode) {
    desk.write_file(where, "MZ");

    tal::Command made;

    made.program = Path{where};
    made.folder = Path{where}.parent();
    made.mode = mode;
    desk.desktop->programs[Path{where}] = made;
}

// Points at `name` in the first pane and presses `key` (Enter).
void enter(Shown& shown, Desk& desk, Scene& scene, const char* name, Key key = Key{Code::enter}) {
    shown.folder().point(name);
    scene.wait(0ms);
    scene.press(key);
    settle(desk, scene);
}

}

// Enter on a text opens it through the desktop, no card made. Enter on a program of the console
// makes its card in the pane beside, laid out for it, which takes the focus; the card shows what
// the program wrote and, once it ends, how, at its foot; a layout keeps no console; moved to
// another pane, or laid out anew, it shows the same; Enter then closes the card. A program that
// cannot start says so in its card.
TRIAL("Opening: Enter on a file opens it, and a program of the console runs in a card beside") {
    Desk desk;
    Scene scene{{.screen = {130, 30}}};

    desk.write_file("/home/notes.txt", "x");
    write_program(desk, "/home/run.exe", tal::Mode::terminal);
    write_program(desk, "/home/none.exe", tal::Mode::terminal);
    desk.processes->add("/home/run.exe", [](tal::Running& with) -> tal::Task<int> {
        co_await with.output.write(tal::bytes("hello from run"));

        co_return 3;
    });

    Shown shown{desk, scene};

    enter(shown, desk, scene, "notes.txt");

    OUGHT(desk.processes->started().empty());
    SAME(desk.desktop->requests.size(), std::size_t{1});
    OUGHT(desk.desktop->requests[0].way == Way::open);
    SAME(desk.desktop->requests[0].file, Path{"/home/notes.txt"});
    SAME(shown.screen->workspace().panes().size(), std::size_t{1});
    OUGHT(shown.console() == nullptr);

    enter(shown, desk, scene, "run.exe");

    ConsoleCard* console = shown.console();
    twa::Workspace& space = shown.screen->workspace();

    OUGHT(console != nullptr);
    SAME(space.panes().size(), std::size_t{2});
    SAME(space.panes()[1]->card(), static_cast<twa::Card*>(console));
    SAME(space.active(), space.panes()[1]);
    SAME(console->title(), std::string{"run.exe"});
    SAME(shown.document.focused(), static_cast<tal::Node*>(console->terminal().get()));
    OUGHT(desk.processes->started()[0].mode == tal::Mode::terminal);
    SAME(desk.processes->started()[0].folder, Path{"/home"});
    OUGHT(scene.where("hello from run").has_value());
    SAME(scene.where(twa::said::console::ended("3")).value_or(Spot{}).y, 27);
    OUGHT(!console->busy());
    OUGHT(!console->lasting());
    OUGHT(shown.screen->layout().value_or("").find("console") == std::string::npos);

    OUGHT(space.move(*console, *space.panes()[0], std::nullopt));
    settle(desk, scene);

    OUGHT(scene.where("hello from run").value_or(Spot{80, 0}).x < 50);
    SAME(shown.document.focused(), static_cast<tal::Node*>(console->terminal().get()));

    SAME(space.panes().size(), std::size_t{1});
    space.lay("cols2");
    OUGHT(space.move(*console, *space.panes()[1], std::nullopt));
    settle(desk, scene);

    OUGHT(scene.where("hello from run").value_or(Spot{}).x > 50);
    SAME(space.active(), space.panes()[1]);
    SAME(shown.document.focused(), static_cast<tal::Node*>(console->terminal().get()));

    space.lay("rows2");
    settle(desk, scene);

    OUGHT(scene.where("hello from run").has_value());

    space.lay("cols2");
    settle(desk, scene);

    OUGHT(scene.where("hello from run").value_or(Spot{}).x > 50);

    space.lay("one");
    settle(desk, scene);

    OUGHT(scene.where("hello from run").has_value());
    SAME(shown.document.focused(), static_cast<tal::Node*>(console->terminal().get()));

    scene.press(Key{U'x'});
    settle(desk, scene);

    OUGHT(shown.console() != nullptr);

    scene.press(Key{Code::enter, Mods{.shift = true}});
    settle(desk, scene);

    OUGHT(shown.console() != nullptr);

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(shown.console() == nullptr);

    space.activate(*space.panes()[0]);
    enter(shown, desk, scene, "none.exe");

    OUGHT(shown.console() != nullptr);
    OUGHT(scene.where(twa::said::console::lost()).has_value());
    SAME(space.pane_of(*shown.console()), space.panes()[1]);
}

// Closing a console whose program still runs asks first, Back standing first: Back keeps it, End
// ends the program with its card. The keys F1–F20 stay the screen's while the program runs (F9
// shows the layouts), and none goes to the program. A program hung up says it was stopped, and
// closes without asking. A line of the end too long for the pane is cut short with "…". A file the
// system cannot open says why in a window.
TRIAL("Opening: closing a running console asks; a file that will not open says why") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    write_program(desk, "/home/wait.exe", tal::Mode::terminal);
    write_program(desk, "/home/long.exe", tal::Mode::terminal);
    desk.processes->add("/home/long.exe", [](tal::Running&) -> tal::Task<int> { co_return 12345; });
    desk.processes->add("/home/wait.exe", [](tal::Running& with) -> tal::Task<int> {
        (void)co_await with.input.read(1);

        co_return 0;
    });

    {
        Shown shown{desk, scene};

        enter(shown, desk, scene, "wait.exe");

        ConsoleCard* console = shown.console();

        OUGHT(console != nullptr);
        OUGHT(console->busy());

        twa::Workspace& space = shown.screen->workspace();

        OUGHT(!space.close(*console));
        scene.wait(0ms);
        OUGHT(scene.where(twa::said::forms::busy_title()).has_value());
        OUGHT(scene.where(twa::said::forms::busy("wait.exe")).has_value());

        scene.press(Key{Code::enter});
        settle(desk, scene);

        OUGHT(!scene.where(twa::said::forms::busy_title()).has_value());
        OUGHT(shown.console() == console);

        scene.press(Key{Code::f9});
        settle(desk, scene);

        OUGHT(shown.top<twa::LayoutsForm>() != nullptr);
        OUGHT(console->busy());

        scene.press(Key{Code::escape});
        scene.press(Key{Code::f20, Mods{.shift = true}});
        scene.press(Key{Code::f1, Mods{.ctrl = true}});
        settle(desk, scene);

        OUGHT(shown.top<twa::LayoutsForm>() == nullptr);
        OUGHT(console->busy());

        console->terminal()->hang_up();
        settle(desk, scene);

        OUGHT(scene.where(twa::said::console::killed()).has_value());
        OUGHT(!console->busy());
        OUGHT(space.close(*console));
        OUGHT(shown.console() == nullptr);

        space.activate(*space.panes()[0]);
        enter(shown, desk, scene, "wait.exe");
        console = shown.console();

        OUGHT(!space.close(*console));
        scene.wait(0ms);
        scene.press(Key{Code::tab, Mods{.shift = true}});
        scene.press(Key{Code::enter});
        settle(desk, scene);

        OUGHT(shown.console() == nullptr);
        SAME(space.panes().size(), std::size_t{1});

        space.activate(*space.panes()[0]);
        enter(shown, desk, scene, "long.exe");

        const std::string said = twa::said::console::ended("12345");
        const std::string row = scene.row(27);

        OUGHT(row.find(said.substr(0, 30)) != std::string::npos);
        OUGHT(row.find("…") != std::string::npos);
    }

    desk.write_file("/home/notes.txt", "x");
    desk.desktop->refusal = tal::Trouble{tal::Kind::denied, "Not here."};

    Shown refused{desk, scene};

    enter(refused, desk, scene, "notes.txt");

    OUGHT(scene.where(twa::said::forms::unopened("notes.txt", "Not here.")).has_value());
    OUGHT(refused.layers->top()->has_class("error"));
}

// A program from the internet runs only when the window asking says so, Cancel standing first; one
// that is not runs at once, a program of windows on its own.
TRIAL("Opening: a program from the internet asks before it runs") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    write_program(desk, "/home/app.exe", tal::Mode::terminal);
    write_program(desk, "/home/gui.exe", tal::Mode::detached);
    desk.desktop->downloaded.insert(Path{"/home/app.exe"});
    desk.processes->add("/home/app.exe", [](tal::Running&) -> tal::Task<int> { co_return 0; });
    desk.processes->add("/home/gui.exe", [](tal::Running&) -> tal::Task<int> { co_return 0; });

    Shown shown{desk, scene};

    enter(shown, desk, scene, "app.exe");

    OUGHT(scene.where(twa::said::forms::internet("app.exe")).has_value());
    OUGHT(shown.layers->top()->has_class("error"));

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(desk.processes->started().empty());
    OUGHT(shown.console() == nullptr);

    enter(shown, desk, scene, "app.exe");
    scene.press(Key{Code::tab, Mods{.shift = true}});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(shown.console() != nullptr);
    SAME(desk.processes->started().size(), std::size_t{1});

    shown.screen->workspace().activate(*shown.screen->workspace().panes()[0]);
    enter(shown, desk, scene, "gui.exe");

    SAME(desk.processes->started().size(), std::size_t{2});
    OUGHT(desk.processes->started()[1].mode == tal::Mode::detached);
    SAME(shown.screen->workspace().cards().size(), std::size_t{2});
    OUGHT(desk.desktop->requests.empty());
}

// What the desktop answers is carried out: a type no program opens shows "Open with", no
// graphical session says so, a program for a terminal runs in a console card.
TRIAL("Opening: the desktop's answer carried out") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    desk.write_file("/home/notes.txt", "x");
    desk.desktop->offered[".txt"] = {tal::Application{"Edytor", "edytor", true, false}};
    desk.desktop->answer = tal::Opened{tal::Started::unassociated, {}};

    Shown shown{desk, scene};

    enter(shown, desk, scene, "notes.txt");

    OUGHT(shown.top<twa::OpenWithForm>() != nullptr);
    OUGHT(scene.where(twa::said::forms::open_with("notes.txt")).has_value());
    OUGHT(scene.where("★ Edytor").has_value());

    scene.press(Key{Code::escape});
    settle(desk, scene);

    desk.desktop->answer = tal::Opened{tal::Started::sessionless, {}};
    enter(shown, desk, scene, "notes.txt");

    OUGHT(scene.where(twa::said::forms::sessionless_title()).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);

    tal::Command vim;

    vim.program = Path{"vim"};
    vim.arguments = {"/home/notes.txt"};
    vim.folder = Path{"/home"};
    vim.mode = tal::Mode::terminal;
    desk.desktop->answer = tal::Opened{tal::Started::terminal, vim};
    desk.processes->add("vim", [](tal::Running& with) -> tal::Task<int> {
        co_await with.output.write(tal::bytes("vim here"));

        co_return 0;
    });
    enter(shown, desk, scene, "notes.txt");

    OUGHT(shown.console() != nullptr);
    SAME(shown.console()->title(), std::string{"notes.txt"});
    OUGHT(scene.where("vim here").has_value());
    SAME(desk.processes->started().at(0).program, Path{"vim"});
    SAME(desk.desktop->requests.size(), std::size_t{3});
}

// Shift+Enter shows the programs of the file, the default one marked ★, one for a terminal said
// so, then "Other program…" (and on Windows the system's window); a program taken opens the file
// with it. Ticked, the choice becomes the rule for the extension, in any case of letters: Enter on
// such a file opens it with that program, and the settings keep the rule. A folder has no "Open
// with", and a file without an extension no box. "Other program…" chooses a file in the window of
// the folders, open at the file's folder, its folders first, no new folder there, and only a file
// can be chosen; the file opens by the program chosen, which, ticked, becomes the rule. The menu of
// a file has Open and Open with.
TRIAL("Open with: the programs, the rule kept, another program") {
    std::string settings;

    {
        Desk desk;
        Scene scene{{.screen = {100, 30}}};

        desk.make_folder("/home/bin");
        desk.write_file("/home/bin/ed", "#!");
        desk.write_file("/home/notes.txt", "x");
        desk.write_file("/home/more.TXT", "y");
        desk.write_file("/home/plan.md", "z");
        desk.write_file("/home/README", "r");
        desk.desktop->offered[".txt"] = {tal::Application{"Edytor", "edytor", true, false}, tal::Application{"Vim", "vim", false, true}};

        Shown shown{desk, scene, twa::trial::settings_of(desk)};

        enter(shown, desk, scene, "bin", Key{Code::enter, Mods{.shift = true}});

        OUGHT(shown.top<twa::OpenWithForm>() == nullptr);

        enter(shown, desk, scene, "README", Key{Code::enter, Mods{.shift = true}});

        OUGHT(shown.top<twa::OpenWithForm>() != nullptr);
        OUGHT(shown.top<twa::OpenWithForm>()->always() == nullptr);

        scene.press(Key{Code::escape});
        settle(desk, scene);
        enter(shown, desk, scene, "notes.txt", Key{Code::enter, Mods{.shift = true}});

        twa::OpenWithForm* form = shown.top<twa::OpenWithForm>();

        OUGHT(form != nullptr);
        OUGHT(scene.where("★ Edytor").has_value());
        OUGHT(scene.where(twa::said::forms::on_terminal("Vim")).has_value());
        OUGHT(scene.where(twa::said::forms::other_program()).has_value());
        SAME(form->list().model().rows(), std::size_t{windows_rows});
        OUGHT(form->always() != nullptr);
        SAME(shown.document.focused(), static_cast<tal::Node*>(&form->list()));

        scene.press(Key{Code::down});
        scene.press(Key{Code::enter});
        settle(desk, scene);

        OUGHT(shown.top<twa::OpenWithForm>() == nullptr);
        SAME(desk.desktop->requests.size(), std::size_t{1});
        OUGHT(desk.desktop->requests[0].way == Way::with);
        SAME(desk.desktop->requests[0].with, std::string{"vim"});
        OUGHT(!shown.screen->options().rule_for("txt"));

        enter(shown, desk, scene, "notes.txt", Key{Code::enter, Mods{.shift = true}});
        form = shown.top<twa::OpenWithForm>();
        form->always()->ticked = true;
        scene.press(Key{Code::enter});
        settle(desk, scene);

        SAME(shown.screen->options().rule_for("TXT"), (std::optional<twa::Rule>{twa::Rule{"Edytor", "edytor", {}}}));

        enter(shown, desk, scene, "more.TXT");

        SAME(desk.desktop->requests.size(), std::size_t{3});
        OUGHT(desk.desktop->requests[2].way == Way::with);
        SAME(desk.desktop->requests[2].with, std::string{"edytor"});
        SAME(desk.desktop->requests[2].file, Path{"/home/more.TXT"});

        settings = twa::trial::keep_settings(desk, shown.screen->options().settings());

        OUGHT(settings.find("edytor") != std::string::npos);

        enter(shown, desk, scene, "plan.md", Key{Code::enter, Mods{.shift = true}});
        form = shown.top<twa::OpenWithForm>();

        OUGHT(form != nullptr);
        SAME(form->list().model().rows(), std::size_t{windows_rows - 2});

        form->always()->ticked = true;
        scene.press(Key{Code::enter});
        settle(desk, scene);

        auto* browse = shown.top<twa::BrowseForm>();

        OUGHT(browse != nullptr);
        OUGHT(scene.where(twa::said::browse::program_title()).has_value());
        OUGHT(button_said(*browse, twa::said::browse::new_folder()) == nullptr);

        const std::optional<std::size_t> bin = browse->folders().row_of(Path{"/home/bin"});
        const std::optional<std::size_t> home = browse->folders().row_of(Path{"/home"});

        OUGHT(bin.has_value() && home.has_value());
        SAME(*bin, *home + 1);
        SAME(browse->folders().line(*bin + 1).where, Path{"/home/README"});

        const tal::Button* chooser = button_said(*browse, twa::said::browse::pick());

        OUGHT(chooser != nullptr);

        const Spot choose{spot_of(*chooser).x + 1, spot_of(*chooser).y};

        browse->tree().current = *bin + 1;
        scene.wait(0ms);

        const tal::Look able = scene.at(choose).look;

        browse->tree().current = *bin;
        scene.wait(0ms);

        OUGHT(scene.at(choose).look != able);

        scene.press(Key{Code::enter});
        settle(desk, scene);

        OUGHT(shown.top<twa::BrowseForm>() == browse);

        browse->tree().current = *bin + 1;
        scene.wait(0ms);

        OUGHT(browse->folders().line(*bin + 1).file);
        SAME(browse->folders().line(*bin + 1).where, Path{"/home/bin/ed"});

        scene.press(Key{Code::enter});
        settle(desk, scene);

        OUGHT(shown.top<twa::BrowseForm>() == nullptr);
        SAME(desk.desktop->requests.size(), std::size_t{4});
        OUGHT(desk.desktop->requests[3].way == Way::by);
        SAME(desk.desktop->requests[3].with, std::string{"/home/bin/ed"});
        SAME(shown.screen->options().rule_for("md"), (std::optional<twa::Rule>{twa::Rule{"ed", {}, "/home/bin/ed"}}));

        enter(shown, desk, scene, "plan.md");

        SAME(desk.desktop->requests.size(), std::size_t{5});
        OUGHT(desk.desktop->requests[4].way == Way::by);

        scene.wait(1s);
        scene.click(scene.where("notes.txt").value_or(Spot{}), tal::MouseButton::right);
        scene.wait(0ms);
        scene.press(Key{twa::trial::menu_letter("open")});
        settle(desk, scene);

        SAME(desk.desktop->requests.size(), std::size_t{6});
        SAME(desk.desktop->requests[5].file, Path{"/home/notes.txt"});

        scene.wait(1s);
        scene.click(scene.where("notes.txt").value_or(Spot{}), tal::MouseButton::right);
        scene.wait(0ms);
        scene.press(Key{twa::trial::menu_letter("open-with")});
        settle(desk, scene);

        OUGHT(shown.top<twa::OpenWithForm>() != nullptr);
    }

    Desk again;
    Scene other{{.screen = {100, 30}}};

    again.write_file("/home/x.txt", "x");

    Shown read{again, other, twa::trial::settings_of(again, settings)};

    enter(read, again, other, "x.txt");

    OUGHT(again.desktop->requests.at(0).way == Way::with);
    SAME(again.desktop->requests.at(0).with, std::string{"edytor"});
}

// The rules as the settings keep them, read back; one without an extension, a name, or exactly one
// of an application and a program is passed over, a list with something else than records gives
// way whole, and a file without an extension has no rule.
TRIAL("Options: the rules kept and read back") {
    Desk desk;
    twa::Options options{twa::trial::settings_of(desk)};

    options.rule("Txt", twa::Rule{"Edytor", "edytor", {}});
    options.rule("md", twa::Rule{"ed", {}, "/bin/ed"});
    options.rule("", twa::Rule{"Nic", "nic", {}});

    SAME(options.rules().size(), std::size_t{2});

    const std::string file = twa::trial::keep_settings(desk, options.settings());

    OUGHT(file.find("Nic") == std::string::npos);
    OUGHT(file.find(R"("application": "")") == std::string::npos);
    OUGHT(file.find(R"("program": "")") == std::string::npos);

    const twa::Options read{twa::trial::settings_of(desk)};

    SAME(read.rule_for("TXT"), (std::optional<twa::Rule>{twa::Rule{"Edytor", "edytor", {}}}));
    SAME(read.rule_for("md"), (std::optional<twa::Rule>{twa::Rule{"ed", {}, "/bin/ed"}}));
    OUGHT(!read.rule_for("png"));

    const twa::Options broken{twa::trial::settings_of(desk, R"({"rules": [{"extension": "a", "name": "A", "application": "a", "program": "/a"},
        {"extension": "b", "name": "B"}, {"extension": "", "name": "C", "application": "c"}, {"extension": "d", "application": "d"},
        {"extension": "e", "name": "E", "program": "/e"}]})")};

    SAME(broken.rules().size(), std::size_t{1});
    OUGHT(broken.rule_for("e").has_value());
    OUGHT(twa::Options{twa::trial::settings_of(desk, R"({"rules": [{"extension": "e", "name": "E", "program": "/e"}, 7]})")}.rules().empty());
    OUGHT(twa::Options{twa::trial::settings_of(desk, R"({"rules": [{"extension": "PNG", "name": "P", "program": "/p"}]})")}.rule_for("png").has_value());
}

// F4 opens the marked files (a folder among them passed over) in the editor of the options, all in
// one command, as the system writes their paths, in the folder of the first; with "In a twa
// console" it runs in a console card.
TRIAL("Edit: F4 in the editor chosen, the marked files at once, or in a console card") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.make_folder("/home/bin");
    desk.make_folder("/home/D");
    desk.write_file("/home/bin/ed", "#!");
    desk.write_file("/home/a.txt", "a");
    desk.write_file("/home/b.txt", "b");
    desk.processes->add("/home/bin/ed", [](tal::Running&) -> tal::Task<int> { co_return 0; });

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    shown.screen->options().set_editor(twa::Editor{Path{"/home/bin/ed"}, false});

    for (const char* one : {"a.txt", "b.txt", "D"}) {
        card.point(one);
        card.toggle();
    }

    scene.press(Key{Code::f4});
    settle(desk, scene);

    OUGHT(!desk.processes->started().empty());

    if (desk.processes->started().empty()) return;

    const tal::Command edited = desk.processes->started().back();

    SAME(edited.program, Path{"/home/bin/ed"});
    SAME(edited.arguments, (std::vector<std::string>{Path{"/home/a.txt"}.system_text(), Path{"/home/b.txt"}.system_text()}));
    SAME(edited.folder, Path{"/home"});
    OUGHT(edited.mode == tal::Mode::detached);
    OUGHT(desk.desktop->requests.empty());

    shown.screen->options().set_editor(twa::Editor{Path{"/home/bin/ed"}, true});
    card.select_all(false);
    enter(shown, desk, scene, "a.txt", Key{Code::f4});

    OUGHT(shown.console() != nullptr);
    OUGHT(desk.processes->started().back().mode == tal::Mode::terminal);
}

// Without an editor of its own F4 asks the system's: one that opens is all; one that runs on a
// terminal does so in a console card; when the system has none the window "Editor" asks for a
// program, chosen in the window of the folders, which becomes the editor and edits the file.
TRIAL("Edit: F4 in the system's editor, a terminal one in a console card, none asks for a program") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.make_folder("/home/bin");
    desk.write_file("/home/bin/ed", "#!");
    desk.write_file("/home/a.txt", "a");
    desk.processes->add("/home/bin/ed", [](tal::Running&) -> tal::Task<int> { co_return 0; });
    desk.processes->add("nano", [](tal::Running&) -> tal::Task<int> { co_return 0; });

    Shown shown{desk, scene};
    twa::Workspace& space = shown.screen->workspace();

    desk.desktop->answer = tal::Opened{tal::Started::opened, {}};
    enter(shown, desk, scene, "a.txt", Key{Code::f4});

    SAME(desk.desktop->requests.size(), std::size_t{1});
    OUGHT(desk.desktop->requests[0].way == Way::edit);
    SAME(desk.desktop->requests[0].file, Path{"/home/a.txt"});
    OUGHT(shown.console() == nullptr);

    tal::Command nano;

    nano.program = Path{"nano"};
    nano.arguments = {"/home/a.txt"};
    nano.folder = Path{"/home"};
    nano.mode = tal::Mode::terminal;
    desk.desktop->answer = tal::Opened{tal::Started::terminal, nano};
    enter(shown, desk, scene, "a.txt", Key{Code::f4});

    OUGHT(shown.console() != nullptr);

    space.activate(*space.panes().front());
    desk.desktop->answer = tal::Opened{tal::Started::unassociated, {}};
    enter(shown, desk, scene, "a.txt", Key{Code::f4});

    OUGHT(scene.where(twa::said::forms::editor_title()).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);

    auto* browse = shown.top<twa::BrowseForm>();

    OUGHT(browse != nullptr);

    if (browse == nullptr) return;

    const std::optional<std::size_t> bin = browse->folders().row_of(Path{"/home/bin"});

    OUGHT(bin.has_value());

    if (!bin) return;

    browse->tree().current = *bin;
    scene.wait(0ms);
    scene.press(Key{Code::enter});
    settle(desk, scene);
    browse->tree().current = *bin + 1;
    scene.wait(0ms);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(shown.screen->options().editor(), (twa::Editor{Path{"/home/bin/ed"}, false}));
    SAME(desk.processes->started().back().program, Path{"/home/bin/ed"});
    SAME(desk.processes->started().back().arguments, (std::vector<std::string>{Path{"/home/a.txt"}.system_text()}));
}

// Shift+F4 gives a row under ".." a name on the spot (the foot says so); Enter makes the file empty
// and opens it in the editor; Esc leaves nothing; a taken name lights the field; an empty name
// takes "New file.txt". Ctrl+Z takes back a file made while it is empty, not one written since.
TRIAL("New file: Shift+F4 named on the spot, made empty and edited; Ctrl+Z while it is empty") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.make_folder("/home/bin");
    desk.write_file("/home/bin/ed", "#!");
    desk.write_file("/home/a.txt", "a");
    desk.processes->add("/home/bin/ed", [](tal::Running&) -> tal::Task<int> { co_return 0; });

    Shown shown{desk, scene};
    const Key making{Code::f4, Mods{.shift = true}};
    const auto there = [&desk](const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})); };

    shown.screen->options().set_editor(twa::Editor{Path{"/home/bin/ed"}, false});
    scene.press(making);
    settle(desk, scene);

    OUGHT(scene.where(twa::said::naming::create()).has_value());

    scene.type("notatki.txt");
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(there("/home/notatki.txt").has_value() && there("/home/notatki.txt")->size == 0);
    SAME(desk.processes->started().back().arguments, (std::vector<std::string>{Path{"/home/notatki.txt"}.system_text()}));

    scene.press(making);
    settle(desk, scene);
    scene.press(Key{Code::escape});
    settle(desk, scene);

    SAME(shown.folder().names(), (std::vector<std::string>{"..", "bin", "a.txt", "notatki.txt"}));

    scene.press(making);
    settle(desk, scene);
    scene.type("a.txt");
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(scene.where(twa::said::naming::taken("a.txt")).has_value());

    scene.press(Key{Code::escape});
    settle(desk, scene);
    scene.press(making);
    settle(desk, scene);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    const std::string fresh = "/home/" + twa::said::naming::new_file() + ".txt";

    OUGHT(there(fresh.c_str()).has_value());

    desk.write_file("/home/notatki.txt", "written");
    scene.press(Key{U'z', Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(!there(fresh.c_str()).has_value());

    scene.press(Key{U'z', Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(there("/home/notatki.txt").has_value());
}
