#include "console.hpp"

#include <cstdlib>
#include <string>
#include <utility>

#include "tal/document.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"

#include "said.hpp"

namespace twa {

// A card running `command` on a pseudoterminal, named `name`, through `processes`, with
// `clipboard` for copying from its screen; it keeps the last 5000 lines. It runs once `run` says.
// The card of a `shell` can run it again once it ended (`run_again`).
ConsoleCard::ConsoleCard(tal::Command command, std::string name, tal::Port<tal::Processes> processes, tal::Port<tal::Clipboard> clipboard, bool shell)
    : command_(std::move(command)), name_(std::move(name)), processes_(std::move(processes)), clipboard_(std::move(clipboard)), shell_(shell) {
    take_terminal();
}

// A terminal of the command, heard to end: then how it ended is kept and the views hear
// `Restated`.
void ConsoleCard::take_terminal() {
    terminal_ = std::make_shared<tal::Terminal>(command_, 5000, processes_, clipboard_);
    finished_ = terminal_->on<tal::Finished>([this](tal::Finished& what) {
        exit_ = what.exit;

        Restated told_on;

        tell(told_on);
    });
}

// The terminal goes with the card; a program still running is hung up then.
ConsoleCard::~ConsoleCard() = default;

// The card as a layout would keep it; a layout keeps no console (`lasting`).
tal::json::Value ConsoleCard::saved() const { return recorded(); }

// A view of the card for a pane.
std::shared_ptr<View> ConsoleCard::viewed() { return std::make_shared<ConsoleView>(std::static_pointer_cast<ConsoleCard>(shared_from_this())); }

// Whether the program has not ended.
bool ConsoleCard::busy() const { return !exit_; }

// Starts the program, once.
void ConsoleCard::run() { terminal_->run(); }

// Runs the shell again on a new terminal, once it ended (`Restated`, so that the views take the new
// terminal); nothing while it runs, nor for a card of another program.
void ConsoleCard::run_again() {
    if (!shell_ || !exit_) return;

    exit_.reset();
    take_terminal();

    Restated told_on;

    tell(told_on);
    run();
}

// Asks to close the card (`CloseAsked`).
void ConsoleCard::close() {
    CloseAsked asked{*this};

    tell(asked);
}

// How the program ended, for the line under its screen; of a `shell`, with how to run it again.
std::string described(const tal::Exit& exit, bool shell) {
    switch (exit.ended) {
        case tal::Exit::Ended::normal: return shell ? said::console::shell_ended(std::to_string(exit.code)) : said::console::ended(std::to_string(exit.code));
        case tal::Exit::Ended::killed: return shell ? said::console::shell_killed() : said::console::killed();
        case tal::Exit::Ended::lost: break;
    }

    return shell ? said::console::shell_lost() : said::console::lost();
}

// The system's shell: COMSPEC on Windows (cmd.exe when it names none), SHELL elsewhere (/bin/sh
// when it names none).
tal::Path system_shell() {
#ifdef _WIN32
    const char* named = std::getenv("COMSPEC");

    return tal::Path{named != nullptr && *named != '\0' ? named : "C:\\Windows\\System32\\cmd.exe"};
#else
    const char* named = std::getenv("SHELL");

    return tal::Path{named != nullptr && *named != '\0' ? named : "/bin/sh"};
#endif
}

// A view of the console, in the class "console": the terminal of the card, and once the program
// has ended a line of how it ended under it; Enter then closes the card, or runs a shell again on a
// new terminal, the focus on it when the view held it; Ctrl+W closes the card of a shell. A pane
// drops the view of a card before another view of it is made, so the terminal is in one view at a
// time.
ConsoleView::ConsoleView(std::shared_ptr<ConsoleCard> card) : View(card) {
    add_class("console");

    column_ = &children().add<tal::Column>();

    hooks_.add(card->on<Restated>([this](Restated&) { show_state(); }));
    hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) { answer_key(what); }, tal::Phase::capture));

    show_state();
}

// The card shown.
ConsoleCard& ConsoleView::console() const { return static_cast<ConsoleCard&>(card()); }

// The focus goes to the terminal; a terminal not laid out yet takes it once it is (`place`).
void ConsoleView::focus_in() {
    const std::shared_ptr<tal::Terminal>& terminal = console().terminal();

    terminal->focus();
    focusing_ = document() == nullptr || document()->focused() != terminal.get();
}

// The terminal of the card, and once the program has ended the line of how it ended under it, cut
// short with "…" when it is too long. A new terminal of the card (`ConsoleCard::run_again`) takes the
// place of the one before, and the focus when the view held it.
void ConsoleView::show_state() {
    const std::shared_ptr<tal::Terminal>& terminal = console().terminal();

    if (status_ != nullptr) {
        (void)column_->children().remove(*status_);
        status_ = nullptr;
    }

    if (terminal->parent() != column_) {
        bool focused = false;

        for (const tal::Node* at = document() != nullptr ? document()->focused() : nullptr; at != nullptr; at = at->parent()) focused = focused || at == this;

        column_->children().clear();
        column_->children().add(terminal).set_share(tal::Share{1, 0});
        placed_ = terminal->on<tal::Arranged>([this](tal::Arranged&) {
            if (!focusing_) return;

            focusing_ = false;
            console().terminal()->focus();
        });

        if (focused) focus_in();
    }

    if (console().exit()) {
        status_ = &column_->children().add<tal::Label>(twa::described(*console().exit(), console().shell()));
        status_->elide = tal::Elide::end;
        status_->add_class("status");
    }
}

// Once the program has ended: Enter closes the card, or runs the shell again; Ctrl+W closes the
// card of a shell.
void ConsoleView::answer_key(tal::KeyEvent& what) {
    if (!console().exit()) return;

    if (what.key == tal::Key{tal::Code::enter}) {
        what.take();

        if (console().shell()) console().run_again();
        else console().close();
    } else if (console().shell() && what.key == tal::Key{U'w', tal::Mods{.ctrl = true}}) {
        what.take();
        console().close();
    }
}

}
