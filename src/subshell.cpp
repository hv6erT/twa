#include "subshell.hpp"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "talcite/pty.hpp"
#include "talcite/shape.hpp"
#include "twa/lang.hpp"
#include "twa/places.hpp"
#include "caret.hpp"
#include "commandline.hpp"
#include "menus.hpp"

// The terminal under the panels, as the subshell of Midnight Commander: one shell for the whole run
// of the program, so export, aliases and the shell's own history stay. Its last rows stand under
// the panels (`Dock`); Ctrl+O shows it over the whole screen and back. The command line stays
// twa's: Enter sends the line to the shell, and while the command runs the keys go to it, since it
// may ask something; when the shell marks its prompt again, the keys come back to the panels. A
// program that turns to the alternate screen (vim, less, htop) gets the whole screen by itself and
// gives it back when it leaves it. Ctrl+X O gives the keys to the panels while a command runs, and
// gives them back to it.
//
// The active panel and the shell walk the folders together (`terminal.follow`): a folder the shell
// tells (OSC 7) moves the panel, and a panel that moves sends the shell after it without a word on
// the screen, through the key of its startup script (`shells.cpp`). While a command runs, the panel
// walks alone and the shell catches up at its next prompt. The steps twa sends are remembered, so
// the folder the shell then tells is not taken for the shell's own move.
//
// Where there is no pseudoterminal, with `terminal.shell` set to "none", or with a shell that does
// not start, commands take the whole screen as before (`Commands::handed`), and the hint line says
// why, except for "none", which is asked for.
namespace twa::ui {

namespace {

// The shell that runs commands without a terminal (`Commands::handed`): cmd on Windows, sh
// elsewhere, which quotes as POSIX shells do.
#ifdef _WIN32
constexpr Dialect fallen = Dialect::cmd;
#else
constexpr Dialect fallen = Dialect::other;
#endif

}

// The place under the panels, empty until the shell starts, and the listeners of the terminal's
// events, which travel up to the screen.
Panels::Subshell::Subshell(Panels& panels) : panels_(panels), dock_(std::make_shared<Dock>(panels.settings_)) {
    heard_.push_back(panels_.on<talcite::ui::MarkEvent>([this](talcite::ui::MarkEvent& what) {
        if (!ours(what)) return false;

        marked(what.mark());

        return true;
    }));

    heard_.push_back(panels_.on<talcite::ui::FolderEvent>([this](talcite::ui::FolderEvent& what) {
        if (!ours(what)) return false;

        moved(what.folder());

        return true;
    }));

    heard_.push_back(panels_.on<talcite::ui::SwitchEvent>([this](talcite::ui::SwitchEvent& what) {
        if (!ours(what)) return false;

        switched(what.alternate());

        return true;
    }));

    heard_.push_back(panels_.on<talcite::ui::EndEvent>([this](talcite::ui::EndEvent& what) {
        if (!ours(what)) return false;

        ended(what.exit());

        return true;
    }));
}

// The terminal hangs its shell up as it goes; the folder of the startup files goes with `parted`.
Panels::Subshell::~Subshell() = default;

// Starts the shell in the folder, or at home without one. Its startup files are written on the pool
// (`prepared`); until it runs, commands wait for it.
void Panels::Subshell::open(std::filesystem::path where) {
    if (fallback_ || (preparing_ && !preparing_->ready()) || (terminal_ && terminal_->running())) return;

    const Lang& said = Lang::instance();

    if (!talcite::Pty::supported()) {
        fallback_ = true;

        panels_.announce(said.get("terminal", "unsupported"));

        return;
    }

    const std::string chosen = panels_.settings_.get<std::string>("terminal", "shell");

    if (chosen == "none") {
        fallback_ = true;

        return;
    }

    if (where.empty()) where = talcite::fs::home();

    preparing_ = prepared(chosen, std::move(where))
                     .here()
                     .then([this, alive = std::weak_ptr<int>{life_}](Shell made) {
                         if (!alive.expired()) started(std::move(made));
                     })
                     .recover([this, alive = std::weak_ptr<int>{life_}, chosen](const std::exception&) {
                         if (alive.expired()) return;

                         fallback_ = true;

                         panels_.announce(filled(Lang::instance().get("terminal", "unstarted"), {chosen}));
                     });
}

// Whether commands go to the shell: it runs, starts, or has ended and starts again with the next
// command.
bool Panels::Subshell::here() const { return !fallback_ && (terminal_ != nullptr || (preparing_ && !preparing_->ready())); }

// Whether a command of the user runs in the shell: one sent from the command line, one waiting to
// go, or one typed into the terminal, which the shell marked. Only a shell that marks its prompt
// can tell; of any other the answer is no.
bool Panels::Subshell::busy() const {
    if (!here() || !integrated()) return false;

    if (lent_ || ran_) return true;

    return std::any_of(inbox_.begin(), inbox_.end(), [](const Input& one) { return !one.step(); });
}

// Whether the terminal has the keys, under the panels or over the whole screen.
bool Panels::Subshell::holds() const { return terminal_ != nullptr && terminal_->focused(); }

// The folder a command runs in when it is not the active panel's: the shell's own, when it does not
// follow the panel; empty when the shell has not told it.
std::optional<std::filesystem::path> Panels::Subshell::folder() const {
    if (!here() || !shell_ || (following() && integrated())) return std::nullopt;

    return folder_;
}

// A command from the command line, sent as it was typed (`sent`).
void Panels::Subshell::run(std::string line, std::filesystem::path where) { sent(Input{std::move(line), std::move(where), std::nullopt}); }

// A program opened from a panel (Enter on a console program or a script, or one that needs a
// terminal), sent in its folder. Its line is written only when it goes, in the words of the shell
// that takes it (`invoked`), since which shell that is may not be known yet. Without a shell under
// the panels it runs the old way, as the command line does then (`Commands::ran`).
void Panels::Subshell::launch(talcite::Command what) {
    if (!here()) {
        Commands::handed(panels_, invoked(fallen, what), what.where);

        return;
    }

    std::filesystem::path where = what.where;

    sent(Input{{}, std::move(where), std::move(what)});
}

// A command for the shell. A shell that has ended starts again with it; one that follows the panel
// first goes to the panel's folder; then the command goes, once the shell waits at its prompt.
// Without a terminal it runs the old way, over the whole screen, in the system's shell (cmd on
// Windows, sh elsewhere).
void Panels::Subshell::sent(Input one) {
    if (fallback_) {
        Commands::handed(panels_, one.command ? invoked(fallen, *one.command) : one.line, one.folder);

        return;
    }

    if (!terminal_ || !terminal_->running()) {
        const std::filesystem::path where = one.folder;

        inbox_.push_back(std::move(one));

        open(following() || folder_.empty() ? where : folder_);

        return;
    }

    if (following() && integrated() && !same(one.folder, aimed_) && steerable(one.folder)) {
        std::erase_if(inbox_, [](const Input& each) { return each.step(); });

        inbox_.push_back({{}, one.folder, std::nullopt});

        aimed_ = one.folder;
    }

    inbox_.push_back(std::move(one));

    pump();
}

// Ctrl+O: the terminal over the whole screen, and back. Back under the panels, the keys stay with a
// command that still runs there; otherwise they go where they were before.
void Panels::Subshell::toggle() {
    if (!terminal_) return;

    if (!whole()) {
        widen(false);

        return;
    }

    narrow();

    if (lent_ && pane()) terminal_->focus();
    else if (holds() && !pane()) panels_.active_->table()->focus();
}

// Ctrl+X O: the keys from the terminal under the panels to the panels, and back. With no rows under
// the panels the terminal comes over the whole screen instead, since keys for a terminal nobody
// sees would be lost.
void Panels::Subshell::lend() {
    if (!terminal_ || whole()) return;

    if (holds()) {
        panels_.active_->table()->focus();

        return;
    }

    if (pane()) terminal_->focus();
    else widen(false);
}

// The active panel stands in another folder, or another panel became active: the shell goes after
// it, when it follows and waits at its prompt; otherwise it is owed the step until its next prompt.
// This computer and a folder whose name a shell cannot read leave it where it is. In an archive it
// goes to the folder that holds the archive's file (`folder_of`).
void Panels::Subshell::followed() {
    if (!here() || !following()) return;

    const std::shared_ptr<Panel>& one = panels_.active_;

    const std::filesystem::path want = folder_of(*one);

    if (want.empty()) return;

    if (!terminal_ || !terminal_->running() || !ready_) {
        owed_ = true;

        return;
    }

    if (!integrated() || same(want, aimed_) || !steerable(want)) return;

    if (lent_ || ran_ || !terminal_->idle() ||
        std::any_of(inbox_.begin(), inbox_.end(), [](const Input& each) { return !each.step(); })) {
        owed_ = true;

        return;
    }

    std::erase_if(inbox_, [](const Input& each) { return each.step(); });

    inbox_.push_back({{}, want, std::nullopt});

    aimed_ = want;

    pump();
}

// The settings of the terminal again, at its start and after OK in the options: the shape of its
// cursor (`terminal.cursor`, `terminal.blink`), which a program in it may change for itself.
void Panels::Subshell::tuned() {
    if (terminal_) terminal_->caret_shape(caret_of(panels_.settings_, "terminal"));
}

// Keys taken before the terminal sees them, while it has them: the key of Ctrl+O, and under the
// panels also the key of Ctrl+X O. A chord's prefix waits for the next key, as on the panels; when
// the next key makes no chord of the two, both go to the program, so Ctrl+X Ctrl+E still reaches
// the shell. Over the whole screen every other key is the program's, Ctrl+X too, which nano and
// emacs need at once.
bool Panels::Subshell::foreseen(const talcite::ui::KeyEvent& what) {
    if (!holds()) return false;

    const talcite::ui::Key key = what.key();
    const bool wide = whole();

    if (panels_.prefixed_) {
        panels_.unprefixed();

        const std::optional<Act> act = panels_.shortcuts_.after(panels_.prefix_, key);

        if (act == Act::terminal || (act == Act::lend && !wide)) {
            Menus::did(panels_, *act);

            return true;
        }

        pressed(panels_.prefix_);
        pressed(key);

        return true;
    }

    for (const Act act : {Act::terminal, Act::lend}) {
        if (act == Act::lend && wide) continue;

        if (caught(act, key, true)) {
            Menus::did(panels_, act);

            return true;
        }
    }

    for (const Act act : {Act::terminal, Act::lend}) {
        if (act == Act::lend && wide) continue;

        if (caught(act, key, false)) {
            panels_.prefixing(key);

            return true;
        }
    }

    return false;
}

// At every frame: a terminal under the panels that has the keys while the panels give it no rows
// (the setting turned it off, the screen got smaller) gives them up, to the panels, or, with a
// command running, comes over the whole screen.
void Panels::Subshell::framed() {
    if (!terminal_ || whole() || !holds() || pane()) return;

    if (lent_) widen(true);
    else panels_.active_->table()->focus();
}

// Before the program ends: the shell is hung up and the folders of its startup files go, on the
// pool.
talcite::Promise<void> Panels::Subshell::parted() {
    if (terminal_) terminal_->hang_up();

    std::vector<talcite::Promise<void>> all;

    for (talcite::Promise<void>& one : dismissals_) all.push_back(std::move(one));

    dismissals_.clear();

    if (shell_ && !shell_->den.empty()) {
        all.push_back(dismissed(shell_->den));

        shell_->den.clear();
    }

    return talcite::all(std::move(all));
}

// The shell is ready to start: a new terminal for it under the panels, in place of one whose shell
// has ended. A shell that marks its prompt takes commands from its first prompt on; any other at
// once, and the hint line says once that it does not follow the panel.
void Panels::Subshell::started(Shell made) {
    if (terminal_) {
        narrow();

        (void)dock_->children().remove(terminal_.get());
    }

    shell_ = std::move(made);

    const talcite::ui::Size room = panels_.area().size;
    const int rows = docked(panels_.settings_, room.high);

    talcite::ui::Size size{80, 24};

    if (room.wide > 0 && rows > 0) size = {room.wide, rows};
    else if (room.wide > 0 && room.high > 0) size = room;

    terminal_ = std::make_shared<talcite::ui::Terminal>(shell_->command, size);
    terminal_->prompt_shown(false);

    tuned();

    dock_->children().add(terminal_);

    folder_ = shell_->command.where;
    aimed_ = folder_;
    ready_ = !integrated();
    stepped_ = false;
    prompting_ = false;
    lent_ = false;
    ran_ = false;
    automatic_ = false;

    // The first folder the shell tells is the one it starts in, not a move of its own; the panel
    // may have gone elsewhere while the shell was being prepared, so at its first prompt the shell
    // goes after it.
    expected_.clear();
    expected_.push_back(folder_);

    owed_ = true;

    std::erase_if(inbox_, [](const Input& one) { return one.step(); });

    terminal_->run();

    if (!integrated())
        panels_.announce(filled(Lang::instance().get("terminal", "unknown"), {talcite::fs::to_string(shell_->command.program.filename())}));

    pump();
}

// The shell has ended. Its terminal stays under the panels with its last rows, and the next command
// starts a new shell. A shell that could not start at all leaves the commands to the old way, the
// whole screen for each, with those that waited for it.
void Panels::Subshell::ended(const talcite::Exit& exit) {
    narrow();

    if (holds()) panels_.active_->table()->focus();

    lent_ = false;
    ran_ = false;
    ready_ = false;
    stepped_ = false;
    prompting_ = false;
    owed_ = false;
    automatic_ = false;

    expected_.clear();

    std::vector<Input> waiting;

    for (Input& one : inbox_)
        if (!one.step()) waiting.push_back(std::move(one));

    inbox_.clear();

    if (shell_ && !shell_->den.empty()) {
        std::erase_if(dismissals_, [](const talcite::Promise<void>& one) { return one.ready(); });

        dismissals_.push_back(dismissed(shell_->den));

        shell_->den.clear();
    }

    const Lang& said = Lang::instance();

    if (exit.ended != talcite::Ended::lost) {
        panels_.announce(said.get("terminal", "ended"));

        for (Input& one : waiting) inbox_.push_back(std::move(one));

        if (!inbox_.empty()) open(inbox_.front().folder);

        return;
    }

    fallback_ = true;

    (void)dock_->children().remove(terminal_.get());

    const std::string program = shell_ ? talcite::fs::to_string(shell_->command.program) : std::string{};

    terminal_.reset();

    panels_.announce(filled(said.get("terminal", "unstarted"), {program}));

    for (const Input& one : waiting) Commands::handed(panels_, one.command ? invoked(fallen, *one.command) : one.line, one.folder);
}

// A mark of the shell. The start of a command's output means a command runs. The prompt means it
// has ended: the panels are read again after a command, since it may have changed them, the keys
// of a command sent from the command line come back to the panels, the whole screen it got by
// itself goes back under them, and the shell gets what waited for it: the step after the panel, the
// next command, once the prompt is drawn to its end (the place of the input). That end after the
// key of a step also means the step is over: the shell has drawn its prompt again, which every
// shell with the key does, and what waited behind the step goes now.
void Panels::Subshell::marked(const talcite::ui::ShellMark& mark) {
    if (mark.kind == talcite::ui::Marked::output) {
        ran_ = true;

        return;
    }

    if (mark.kind == talcite::ui::Marked::input) {
        prompting_ = false;
        stepped_ = false;

        pump();

        return;
    }

    if (mark.kind != talcite::ui::Marked::prompt) return;

    ready_ = true;
    prompting_ = true;

    const bool returned = lent_;

    lent_ = false;

    if (ran_) {
        ran_ = false;

        expected_.clear();

        const std::filesystem::path here = panels_.active_->where();
        const std::filesystem::path there = panels_.opposite(panels_.active_)->where();

        if (!here.empty()) panels_.revisit(here);

        if (!there.empty() && there != here) panels_.revisit(there);
    }

    settled();

    if (returned && holds() && !whole()) panels_.active_->table()->focus();

    if (owed_) {
        owed_ = false;

        followed();
    }

    pump();
}

// The shell tells its folder. A folder twa sent it to is only the step arriving; any other is the
// shell's own move, which the active panel follows.
void Panels::Subshell::moved(const std::string& folder) {
    const std::filesystem::path at = talcite::fs::from_string(folder);

    folder_ = at;

    const auto sent = std::find_if(expected_.begin(), expected_.end(), [&at](const std::filesystem::path& one) { return same(one, at); });

    if (sent != expected_.end()) {
        expected_.erase(expected_.begin(), sent + 1);

        return;
    }

    aimed_ = at;

    if (!following() || !integrated()) return;

    owed_ = false;

    const std::shared_ptr<Panel>& one = panels_.active_;

    if (const std::filesystem::path held = folder_of(*one); !held.empty() && same(held, at)) return;

    panels_.visit(one, at);
}

// The program turned to the alternate screen, or back: it gets the whole screen and the keys, and
// gives them back when it leaves it.
void Panels::Subshell::switched(bool alternate) {
    if (alternate) widen(true);
    else settled();
}

// Gives the shell what waits for it, in order, as far as it can take it now: a step to a folder
// only at its prompt, a command when it waits at its prompt with nothing else running. A step
// writes its folder on the pool first, and what comes after it waits until the key has gone and
// the shell has drawn its prompt again (`stepped_`). A command sent while the shell still takes
// the step would have the prompt of the step taken for its own end, and its keys would come back
// to the panels while it runs. Nothing goes while a prompt is being drawn (`prompting_`), so the
// end of the prompt that follows a key is always the shell's answer to it.
void Panels::Subshell::pump() {
    while (!inbox_.empty() && terminal_ && terminal_->running() && !steering_) {
        Input& next = inbox_.front();

        if (integrated() && (!ready_ || prompting_ || lent_ || stepped_ || !terminal_->idle())) return;

        if (!next.step()) {
            const std::string line = next.command ? invoked(shell_ ? shell_->dialect : Dialect::other, *next.command) : std::move(next.line);

            inbox_.pop_front();

            terminal_->submit(line);

            ran_ = integrated();
            lent_ = integrated();

            lent();

            continue;
        }

        std::filesystem::path where = std::move(next.folder);

        inbox_.pop_front();

        aim(std::move(where));
    }
}

// Sends the shell to the folder. cmd gets an ordinary `cd /d`; the shells with a key of twa's read
// the folder from a file, written on the pool, and the key goes once it is written. Until the shell
// draws its prompt again after the key (`marked`), nothing else goes to it.
void Panels::Subshell::aim(std::filesystem::path where) {
    if (!shell_ || !terminal_) return;

    if (shell_->dialect == Dialect::cmd) {
        expected_.push_back(where);

        terminal_->submit(changing(shell_->dialect, where));

        return;
    }

    const std::string key = stepping(shell_->dialect);

    if (key.empty() || shell_->going.empty()) return;

    expected_.push_back(where);

    steering_ = true;

    std::erase_if(aims_, [](const talcite::Promise<void>& one) { return one.ready(); });

    aims_.push_back(aimed(shell_->going, std::move(where))
                        .here()
                        .then([this, alive = std::weak_ptr<int>{life_}, key] {
                            if (alive.expired()) return;

                            if (!terminal_ || !terminal_->running()) return;

                            terminal_->send(key);

                            stepped_ = true;
                        })
                        .recover([this, alive = std::weak_ptr<int>{life_}](const std::exception&) {
                            if (alive.expired() || expected_.empty()) return;

                            expected_.pop_back();
                        })
                        .finally([this, alive = std::weak_ptr<int>{life_}] {
                            if (alive.expired()) return;

                            steering_ = false;

                            pump();
                        }));
}

// A command went to the shell: the keys go to it, under the panels, or over the whole screen when
// the panels give it no rows.
void Panels::Subshell::lent() {
    if (whole()) return;

    if (pane()) terminal_->focus();
    else widen(true);
}

// The terminal over the whole screen, as a curtain over everything, with the shell's prompt shown.
// `automatic` when a command or the alternate screen asked for it, not the user, so it goes back by
// itself (`settled`).
void Panels::Subshell::widen(bool automatic) {
    if (!terminal_) return;

    if (whole()) {
        if (!automatic) automatic_ = false;

        return;
    }

    automatic_ = automatic;

    whole_ = std::make_shared<talcite::ui::Modal>(talcite::ui::ModalShape{false});

    (void)dock_->children().remove(terminal_.get());

    terminal_->prompt_shown(true);

    whole_->children().add(terminal_);

    panels_.modals_->open(whole_);
}

// The terminal back under the panels. It comes into the dock before the curtain closes, so the
// focus the curtain gives back finds the terminal in the tree when that is where it was.
void Panels::Subshell::narrow() {
    if (!whole()) return;

    const std::shared_ptr<talcite::ui::Modal> one = std::move(whole_);

    whole_.reset();

    automatic_ = false;

    (void)one->children().remove(terminal_.get());

    terminal_->prompt_shown(false);

    dock_->children().add(terminal_);

    one->close();
}

// The whole screen the terminal got by itself goes back under the panels once nothing holds it
// there: no alternate screen, and no command that needs it because the panels give it no rows.
void Panels::Subshell::settled() {
    if (!whole() || !automatic_ || !terminal_) return;

    if (terminal_->screen().modes().alternate || (lent_ && !pane())) return;

    narrow();

    if (lent_) terminal_->focus();
}

// A key for the program, as the terminal would write it.
void Panels::Subshell::pressed(talcite::ui::Key key) {
    const talcite::Bytes made = talcite::ui::Terminal::keyed(key, terminal_->screen().modes());

    std::string text;

    for (const std::byte one : made) text.push_back(static_cast<char>(one));

    if (!text.empty()) terminal_->send(text);
}

// Whether the panels give the terminal rows on this screen.
bool Panels::Subshell::pane() const { return docked(panels_.settings_, panels_.area().size.high) > 0; }

// Whether the terminal stands over the whole screen.
bool Panels::Subshell::whole() const { return whole_ != nullptr; }

// Whether the shell marks its folder and its prompt.
bool Panels::Subshell::integrated() const { return shell_.has_value() && ui::integrated(shell_->dialect); }

// Whether the active panel and the shell walk together (`terminal.follow`).
bool Panels::Subshell::following() const { return panels_.settings_.get<bool>("terminal", "follow"); }

// Whether the event comes from this subshell's terminal and not from another one in the tree.
bool Panels::Subshell::ours(const talcite::ui::Event& what) const { return terminal_ != nullptr && what.target() == terminal_.get(); }

// Whether the key is the key of the action, alone (`first`), or the first key of one of its chords.
bool Panels::Subshell::caught(Act act, talcite::ui::Key key, bool first) const {
    for (const Chord& one : panels_.shortcuts_.chords(act))
        if (talcite::ui::alike(one.first, key) && one.then.has_value() != first) return true;

    return false;
}

}
