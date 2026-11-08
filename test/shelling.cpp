#include "twa/panels.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/child.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/pty.hpp"
#include "talcite/snapshot.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/settings.hpp"

#include "dock.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"

// The terminal under the panels with a real shell in a pseudoterminal: the command line sends its
// line to the shell and the output shows under the panels; the keys go to a running command and
// come back at the prompt; Ctrl+O shows the whole screen, Ctrl+X O lends the keys; a program on the
// alternate screen gets the whole screen by itself; the panel and the shell walk together; a shell
// that ended starts again with the next command; and with `terminal.shell` set to "none" a command
// takes the whole screen as before. The shells are the ones of this system: bash, zsh and fish
// where they are installed, which is why these trials run on POSIX only.
namespace {

namespace stdfs = std::filesystem;

constexpr talcite::ui::Mods ctrl{.ctrl = true};

constexpr talcite::ui::Size screen{80, 24};

// The screen drawn once, as the terminal would show it.
talcite::Snapshot drawn(twa::ui::Panels& one) { return one.render({{0, 0}, screen}); }

// Turns the loop, drawing the screen, until the text appears on it.
bool shows(talcite::Loop& loop, twa::ui::Panels& one, std::string_view said) {
    return awaited(loop, [&one, said] { return anywhere(drawn(one), said); });
}

// Turns the loop, drawing the screen, until the keys are back on the left panel.
bool returned(talcite::Loop& loop, twa::ui::Panels& one) {
    return awaited(loop, [&one] {
        (void)drawn(one);

        return one.left()->table()->focused();
    });
}

// The panels with the left one in `where`, drawn once.
void opened(talcite::Loop& loop, twa::ui::Panels& one, const stdfs::path& where) {
    one.visit(one.left(), where);

    OUGHT(awaited(loop, [&one, &where] { return one.left()->where() == where; }));

    (void)drawn(one);
}

// A command typed on the command line and Enter.
void entered(twa::ui::Panels& one, std::string_view line) {
    typed(one, line);

    (void)pressed(one, talcite::ui::Code::enter);
}

#ifndef _WIN32

// Whether a program of this name is in PATH.
bool installed(const std::string& name) {
    const char* path = std::getenv("PATH");

    if (path == nullptr) return false;

    const std::string all{path};

    std::size_t from = 0;

    while (from <= all.size()) {
        const std::size_t to = std::min(all.find(':', from), all.size());

        std::error_code why;

        if (to > from && stdfs::is_regular_file(stdfs::path{all.substr(from, to - from)} / name, why)) return true;

        from = to + 1;
    }

    return false;
}

// The settings of a trial: the shell named, the guard off.
void shelled(twa::Settings& made, const std::string& shell) {
    made.set("terminal", "shell", shell);
    made.set("panel", "guard", 0);
}

// The user's own zsh files in `where` for the life of the trial (`ZDOTDIR`), then as they were.
class Zdotted {
public:
    // Points ZDOTDIR at `where`, keeping what it was.
    explicit Zdotted(const stdfs::path& where) {
        if (const char* had = std::getenv("ZDOTDIR"); had != nullptr) was_ = had;

        ::setenv("ZDOTDIR", talcite::fs::to_string(where).c_str(), 1);
    }

    // Gives ZDOTDIR back.
    ~Zdotted() {
        if (was_) ::setenv("ZDOTDIR", was_->c_str(), 1);
        else ::unsetenv("ZDOTDIR");
    }

    Zdotted(const Zdotted&) = delete;
    Zdotted& operator=(const Zdotted&) = delete;

private:
    std::optional<std::string> was_;
};

#endif

}

#ifndef _WIN32

// Enter sends the line to the shell under the panels: the output stands in the three rows right
// above the command line, under the hint line, which stays by the panels; the shell's own prompt is
// not drawn there, since the command line shows the one prompt, and once the shell waits at its
// prompt again the keys are back on the panel. The output and the prompt stand together, as in any
// terminal: nothing parts the last row of the terminal from the command line.
TRIAL("Terminal: a command goes to the shell under the panels, and the keys come back at the prompt") {
    if (!talcite::Pty::supported() || !installed("bash")) return;

    twa::Settings settings;

    shelled(settings, "bash");

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-terminal-pane");

    twa::ui::Panels one{settings};

    opened(loop, one, where);

    one.start_shell();

    entered(one, "echo twa-$((6*7))");

    OUGHT(shows(loop, one, "twa-42"));
    OUGHT(returned(loop, one));

    const talcite::Snapshot seen = drawn(one);

    // At 24 rows: the panels end on row 17, the hint line is row 18, the terminal rows 19 to 21, the
    // command line row 22 and the key bar row 23.
    OUGHT(seen.at({0, 17}).letter >= 0x2500 && seen.at({0, 17}).letter < 0x2580);
    OUGHT(read(seen, 18).find("twa-42") == std::string::npos);
    SAME(read(seen, 21), std::string{"twa-42"});
    OUGHT(read(seen, 22).ends_with(talcite::fs::to_string(where.filename()) + ">"));
    OUGHT(one.command()->text().empty());

    (void)outcome(loop, one.parted());
}

// The panel and the shell walk together: a panel that enters a folder sends the shell there without
// a cd on the screen, and a shell that changes its folder takes the active panel along.
TRIAL("Terminal: the shell follows the panel without a word, and the panel follows the shell") {
    if (!talcite::Pty::supported()) return;

    for (const std::string shell : {"bash", "zsh", "fish"}) {
        if (!installed(shell)) continue;

        twa::Settings settings;

        shelled(settings, shell);

        talcite::Loop loop;

        const stdfs::path where = nooked("twa-terminal-walk-" + shell);

        stdfs::create_directories(where / "inner");

        twa::ui::Panels one{settings};

        opened(loop, one, where);

        one.start_shell();

        // Quotes glued to a word are the same in all three shells, and the echo of the line does
        // not show what the command writes.
        entered(one, "echo ready''-five");

        OUGHT(shows(loop, one, "ready-five"));
        OUGHT(returned(loop, one));

        one.visit(one.left(), where / "inner");

        OUGHT(awaited(loop, [&one, &where] { return one.left()->where() == where / "inner"; }));

        // The panel's title shows the folder too, so the trial waits for a word after it and reads
        // the folder in the row above that word, in the terminal.
        entered(one, "pwd; echo walked''-in");

        OUGHT(shows(loop, one, "walked-in"));
        OUGHT(returned(loop, one));

        const talcite::Snapshot seen = drawn(one);

        SAME(read(seen, 20), talcite::fs::to_string(where / "inner"));
        SAME(read(seen, 21), std::string{"walked-in"});
        OUGHT(!anywhere(seen, "cd "));

        // A move of the shell's own: the command does not start with cd, so it goes to the shell.
        entered(one, "true; cd ..");

        if (!awaited(loop, [&one, &where] {
                (void)drawn(one);

                return one.left()->where() == where;
            }))
            ::tal::testing::fell(__FILE__, __LINE__, shell + ": the panel stays in " + talcite::fs::to_string(one.left()->where()));

        (void)outcome(loop, one.parted());
    }
}

// A command typed while the shell still takes the step after the panel waits until the shell has
// drawn its prompt again: that prompt is the end of the step, not of the command, so the keys stay
// with the command while it runs. The user's own hook on a change of folder (zsh's `chpwd`) makes
// the step take a second here, as a slow hook does.
TRIAL("Terminal: a command typed while the shell takes the panel's step waits for the step") {
    if (!talcite::Pty::supported() || !installed("zsh")) return;

    const stdfs::path own = nooked("twa-terminal-slow-step-home");

    std::ofstream{own / ".zshrc"} << "chpwd() { sleep 1 }\n";

    const Zdotted dotted{own};

    twa::Settings settings;

    shelled(settings, "zsh");

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-terminal-slow-step");

    stdfs::create_directories(where / "inner");

    twa::ui::Panels one{settings};

    opened(loop, one, where);

    one.start_shell();

    entered(one, "echo ready''-five");

    OUGHT(shows(loop, one, "ready-five"));
    OUGHT(returned(loop, one));

    one.visit(one.left(), where / "inner");

    OUGHT(awaited(loop, [&one, &where] { return one.left()->where() == where / "inner"; }));

    entered(one, "echo began''-here; sleep 1; pwd; echo walked''-in");

    OUGHT(shows(loop, one, "began-here"));
    OUGHT(!one.left()->table()->focused());
    OUGHT(returned(loop, one));

    const talcite::Snapshot seen = drawn(one);

    SAME(read(seen, 20), talcite::fs::to_string(where / "inner"));
    SAME(read(seen, 21), std::string{"walked-in"});

    (void)outcome(loop, one.parted());
}

// Ctrl+O shows the terminal over the whole screen with the shell's prompt, and back; Ctrl+X O gives
// the keys to the terminal under the panels, where a typed line runs, and takes them back.
TRIAL("Terminal: Ctrl+O shows the whole screen and back, Ctrl+X O lends the keys and takes them back") {
    if (!talcite::Pty::supported() || !installed("bash")) return;

    twa::Settings settings;

    shelled(settings, "bash");

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-terminal-keys");

    twa::ui::Panels one{settings};

    opened(loop, one, where);

    one.start_shell();

    entered(one, "echo first-$((1+1))");

    OUGHT(shows(loop, one, "first-2"));
    OUGHT(returned(loop, one));

    OUGHT(pressed(one, U'o', ctrl));
    OUGHT(one.modals()->current() != nullptr);
    OUGHT(!one.left()->table()->focused());
    OUGHT(anywhere(drawn(one), "first-2"));

    OUGHT(pressed(one, U'o', ctrl));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(one.left()->table()->focused());

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'o'));
    OUGHT(!one.left()->table()->focused());
    OUGHT(!one.command()->focused());

    typed(one, "echo typed-$((3+4))");

    (void)pressed(one, talcite::ui::Code::enter);

    OUGHT(shows(loop, one, "typed-7"));

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'o'));
    OUGHT(one.left()->table()->focused());

    (void)outcome(loop, one.parted());
}

// The cursor of the terminal under the panels takes its shape and its blinking from the settings
// (`terminal.cursor`, `terminal.blink`) while it has the keys; the panels' cursor stays the
// terminal's usual one.
TRIAL("Terminal: the cursor's shape and blinking come from the settings") {
    if (!talcite::Pty::supported() || !installed("bash")) return;

    twa::Settings settings;

    shelled(settings, "bash");

    settings.set("terminal", "cursor", std::string{"bar"});
    settings.set("terminal", "blink", false);

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-terminal-caret");

    twa::ui::Panels one{settings};

    opened(loop, one, where);

    one.start_shell();

    entered(one, "echo shaped-$((2*4))");

    OUGHT(shows(loop, one, "shaped-8"));
    OUGHT(returned(loop, one));
    OUGHT(one.caret_shape() == talcite::ui::CaretShape{});

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'o'));
    OUGHT(!one.left()->table()->focused());
    OUGHT(one.caret_shape() == (talcite::ui::CaretShape{talcite::ui::Caret::bar, false}));

    (void)outcome(loop, one.parted());
}

// A program that turns to the alternate screen gets the whole screen and the keys by itself, and
// gives both back when it leaves it and the shell waits at its prompt again.
TRIAL("Terminal: a program on the alternate screen gets the whole screen by itself and gives it back") {
    if (!talcite::Pty::supported() || !installed("bash")) return;

    twa::Settings settings;

    shelled(settings, "bash");

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-terminal-alternate");

    twa::ui::Panels one{settings};

    opened(loop, one, where);

    one.start_shell();

    entered(one, "printf '\\033[?1049h'; sleep 1; printf '\\033[?1049l'");

    OUGHT(awaited(loop, [&one] {
        (void)drawn(one);

        return one.modals()->current() != nullptr;
    }));

    OUGHT(awaited(loop, [&one] {
        (void)drawn(one);

        return one.modals()->current() == nullptr && one.left()->table()->focused();
    }));

    (void)outcome(loop, one.parted());
}

// While a command runs, its keys can go back to the panels; Enter on the command line then keeps
// the line and says where the command is, and quitting asks first, naming the command. With
// nothing in the queue, Stop and quit quits at once.
TRIAL("Terminal: while a command runs, a new line waits on the command line and quitting asks") {
    if (!talcite::Pty::supported() || !installed("bash")) return;

    twa::Settings settings;

    shelled(settings, "bash");

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-terminal-busy");

    twa::ui::Panels one{settings};

    opened(loop, one, where);

    one.start_shell();

    entered(one, "echo up-$((4+4))");

    OUGHT(shows(loop, one, "up-8"));
    OUGHT(returned(loop, one));

    entered(one, "sleep 3");

    OUGHT(awaited(loop, [&one] {
        (void)drawn(one);

        return !one.left()->table()->focused();
    }));

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'o'));
    OUGHT(one.left()->table()->focused());

    entered(one, "echo later");

    SAME(one.command()->text(), std::string{"echo later"});
    OUGHT(one.hint()->text().find(twa::Lang::instance().get("terminal", "busy").substr(0, 8)) != std::string::npos);

    one.command()->text({});
    one.left()->table()->focus();

    bool quitted = false;

    const talcite::ui::Hook heard = one.on<twa::ui::QuitEvent>([&quitted](twa::ui::QuitEvent&) {
        quitted = true;

        return true;
    });

    OUGHT(pressed(one, talcite::ui::Code::f10));
    OUGHT(one.modals()->current() != nullptr);
    OUGHT(!quitted);

    const talcite::Snapshot asked = drawn(one);

    OUGHT(anywhere(asked, "• a command in the terminal"));
    OUGHT(anywhere(asked, "The command in the terminal ends."));
    OUGHT(!anywhere(asked, "Quitting stops them safely"));

    OUGHT(pressed(one, U'S'));
    OUGHT(quitted);
    OUGHT(one.modals()->current() == nullptr);

    (void)outcome(loop, one.parted());
}

// A shell that ended is said in the hint line, and the next command starts a new one and runs in
// it.
TRIAL("Terminal: an ended shell is said, and the next command starts a new one") {
    if (!talcite::Pty::supported() || !installed("bash")) return;

    twa::Settings settings;

    shelled(settings, "bash");

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-terminal-again");

    twa::ui::Panels one{settings};

    opened(loop, one, where);

    one.start_shell();

    entered(one, "exit");

    OUGHT(awaited(loop, [&one] {
        (void)drawn(one);

        return one.hint()->text() == twa::Lang::instance().get("terminal", "ended");
    }));

    entered(one, "echo again-$((1+1))");

    OUGHT(shows(loop, one, "again-2"));

    (void)outcome(loop, one.parted());
}

// Without following, the shell keeps its own folder, and the prompt of the command line shows it,
// not the panel's.
TRIAL("Terminal: without following the panel, the prompt shows the shell's folder") {
    if (!talcite::Pty::supported() || !installed("bash")) return;

    twa::Settings settings;

    shelled(settings, "bash");

    settings.set("terminal", "follow", false);

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-terminal-alone");

    stdfs::create_directories(where / "inner");

    twa::ui::Panels one{settings};

    opened(loop, one, where);

    one.start_shell();

    entered(one, "echo alone-$((5+5))");

    OUGHT(shows(loop, one, "alone-10"));

    one.visit(one.left(), where / "inner");

    OUGHT(awaited(loop, [&one, &where] { return one.left()->where() == where / "inner"; }));

    SAME(one.command_folder(), where);

    (void)outcome(loop, one.parted());
}

#endif

// With `terminal.shell` set to "none" there is no terminal under the panels: a command takes the
// whole screen, handed over as before.
TRIAL("Terminal: with the shell set to none, a command takes the whole screen as before") {
    twa::Settings settings;

    settings.set("terminal", "shell", std::string{"none"});

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-terminal-none");

    twa::ui::Panels one{settings};

    std::optional<talcite::Command> handed;

    const talcite::ui::Hook heard = one.on<twa::ui::HandEvent>([&handed](twa::ui::HandEvent& hand) {
        handed = hand.command();

        return true;
    });

    opened(loop, one, where);

    one.start_shell();

    entered(one, "echo none");

    OUGHT(awaited(loop, [&handed] { return handed.has_value(); }));
    OUGHT(handed->where == where);
    OUGHT(one.modals()->current() == nullptr);
}

// The rows of the terminal come from the settings at every frame: three by default, as many as set
// up to half the screen, none when the terminal is not to be shown, and none when half the screen
// holds fewer than three rows.
TRIAL("Terminal: its rows follow the settings, at most half the screen, none on a tiny one") {
    twa::Settings settings;

    SAME(twa::ui::docked(settings, 24), 3);

    settings.set("terminal", "lines", 8);

    SAME(twa::ui::docked(settings, 24), 8);

    settings.set("terminal", "lines", 1000);

    SAME(twa::ui::docked(settings, 24), 12);
    SAME(twa::ui::docked(settings, 61), 30);
    SAME(twa::ui::docked(settings, 6), 3);
    SAME(twa::ui::docked(settings, 5), 0);

    settings.set("terminal", "lines", 1);

    SAME(twa::ui::docked(settings, 24), 3);

    settings.set("terminal", "shown", false);

    SAME(twa::ui::docked(settings, 24), 0);
}
