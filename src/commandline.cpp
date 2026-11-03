#include "commandline.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "twa/event.hpp"
#include "twa/handbook.hpp"
#include "twa/lang.hpp"
#include "menus.hpp"
#include "messages.hpp"
#include "shell.hpp"
#include "subshell.hpp"

// The command line under the panels, as in Midnight Commander. Typing over a panel goes into it, and
// the panel keeps its cursor: the arrows still walk the panel, and Enter runs the line in the
// active panel's folder, in the terminal, with a pause after it. `cd` is the screen's own: it moves
// the active panel, and so works on This computer too, where nothing else can run. The line keeps
// the commands it ran (`commands_`, newest first), which the program's state carries between runs,
// and takes the name under the cursor and the panel's path at its cursor.
namespace twa::ui {

namespace {

// The most commands the line remembers.
constexpr std::size_t remembered = 50;

// The text without the blanks at its ends.
std::string trimmed(std::string_view said) {
    const auto blank = [](char one) { return one == ' ' || one == '\t'; };

    while (!said.empty() && blank(said.front())) said.remove_prefix(1);

    while (!said.empty() && blank(said.back())) said.remove_suffix(1);

    return std::string{said};
}

// The number of characters in UTF-8 text, for the field's cursor, which counts characters.
std::size_t counted(const std::string& said) {
    return static_cast<std::size_t>(
        std::count_if(said.begin(), said.end(), [](char one) { return (static_cast<unsigned char>(one) & 0xc0) != 0x80; }));
}

// One word for the shell, quoted only when it needs it: a name of letters, digits and the usual
// punctuation of file names goes in as it is, the way a person types it, and anything else in the
// shell's quotes (`quoted`), so that a space or an asterisk does not split or expand it. The usual
// punctuation differs: for `cmd` a comma and an equals sign split arguments, while a backslash and
// a colon belong to every path.
std::string shelled(std::string_view said) {
#ifdef _WIN32
    constexpr std::string_view usual{"._-+@\\:"};
#else
    constexpr std::string_view usual{"._-+,/@="};
#endif

    const auto plain = [usual](char one) {
        const auto code = static_cast<unsigned char>(one);

        return code >= 0x80 || (code < 128 && std::isalnum(code) != 0) || usual.find(one) != std::string_view::npos;
    };

    if (!said.empty() && std::all_of(said.begin(), said.end(), plain)) return std::string{said};

    return twa::quoted(said);
}

// A path the way the prompt shows it: under the home folder from ~, elsewhere in full.
std::string homed(const std::filesystem::path& where) {
    const std::filesystem::path home = talcite::fs::home();

    if (home.empty()) return talcite::fs::to_string(where);

    const std::filesystem::path relative = where.lexically_normal().lexically_relative(home.lexically_normal());

    if (relative.empty() || *relative.begin() == "..") return talcite::fs::to_string(where);

    if (relative == ".") return "~";

    return talcite::fs::to_string(std::filesystem::path{"~"} / relative);
}

}

// The field of the command line. It belongs to the screen, which gives it the keys typed over a
// panel.
CommandField::CommandField(Panels& owner) : talcite::ui::Field(0), owner_(owner) { role("twa.command"); }

// The field's own editing. A line emptied by it gives the keys back to the panel, so that +, - and *
// mark again and Enter enters, as in Midnight Commander with an empty command line.
bool CommandField::handle(talcite::ui::KeyEvent& what) {
    const bool took = talcite::ui::Field::handle(what);

    if (took && focused() && text().empty()) owner_.active()->table()->focus();

    return took;
}

// The prompt before the line: where a command would run.
CommandPrompt::CommandPrompt(const Panels& owner) : talcite::ui::Span(std::string{}), owner_(owner) { role("twa.command"); }

// As wide as its text as the last layout composed it, which never takes more than a third of the
// screen. A new text found in the layout is a change, so the row asks again in the next pass.
talcite::ui::Size CommandPrompt::wants(talcite::ui::Size room) const {
    if (room.high <= 0) return {};

    return {std::min(talcite::measured(text()).wide, room.wide), 1};
}

// The text is taken anew at every frame: the active panel and its folder change without telling the
// prompt. The folder with the home shortened (`homed`) is found again only when the folder is
// another one, because that asks the system for the home and walks the paths.
void CommandPrompt::layout(talcite::ui::Size given) {
    if (std::filesystem::path folder = owner_.command_folder(); folder.native() != folder_.native()) {
        homed_ = folder.empty() ? std::string{} : homed(folder);
        folder_ = std::move(folder);
    }

    text(said());

    talcite::ui::Span::layout(given);
}

// The folder a command runs in and "> ": the active panel's, or the shell's when the terminal does
// not follow the panel (`command_folder`); nothing but "> " on This computer. A long folder loses
// its beginning, so that the end, the part that tells folders apart, stays; the limit is a third of
// the screen, not of the room the row offers, so the text is the same when the row asks and when it
// paints.
std::string CommandPrompt::said() const {
    const std::string made = homed_ + "> ";

    const int most = std::max(owner_.area().size.wide / 3, 8);

    if (talcite::measured(made).wide <= most) return made;

    std::size_t at = 0;

    while (at < made.size() && talcite::measured(std::string_view{made}.substr(at)).wide + 1 > most)
        at = talcite::cluster_after(made, at);

    return "…" + made.substr(at);
}

// Keys typed over the active panel, taken before the panel sees them. A character goes to the line
// (the focus moves there, and the key follows it); with an empty line a key of the screen keeps its
// action, so +, - and * mark, and a space starts nothing. With a line already written, Enter runs it
// and Backspace, Delete and the left and right arrows edit it, while the up and down arrows still
// walk the panel. During a quick search or a quick filter the letters belong to it. Nothing is
// taken: the key goes on to the focus, wherever it now is.
bool Panels::Commands::typed(Panels& panels, const talcite::ui::KeyEvent& what) {
    if (panels.modals_->current() != nullptr) return false;

    // Over the directory tree beside a panel too, as in Midnight Commander, but not while its
    // search takes the letters.
    const bool treed = panels.tree_view_->entered() && !panels.tree_view_->searching();

    if (!treed && (!panels.active_->table()->focused() || panels.active_->seeking() || panels.active_->narrowing())) return false;

    if (what.mods().ctrl || what.mods().alt) return false;

    const bool empty = panels.command_->text().empty();
    const talcite::ui::Code code = what.key().code();

    if (!empty && (code == talcite::ui::Code::enter || code == talcite::ui::Code::backspace || code == talcite::ui::Code::remove ||
                   code == talcite::ui::Code::left || code == talcite::ui::Code::right)) {
        panels.command_->focus();

        return false;
    }

    const char32_t letter = what.key().letter();

    if (letter == 0) return false;

    if (empty && (letter == U' ' || panels.shortcuts_.struck(what.key()).has_value())) return false;

    panels.command_->focus();

    return false;
}

// Keys the line does not take while it has the focus: Esc clears it and gives the focus back to the
// panel, and the keys that walk a list, and Insert, which marks, work on the panel, which takes the
// focus back for them.
bool Panels::Commands::steered(Panels& panels, const talcite::ui::KeyEvent& what) {
    if (!panels.command_->focused() || what.mods().ctrl || what.mods().alt) return false;

    const talcite::ui::Code code = what.key().code();

    if (code == talcite::ui::Code::escape) {
        panels.command_->text({});
        panels.recalled_.reset();
        panels.active_->table()->focus();

        return true;
    }

    if (code == talcite::ui::Code::up || code == talcite::ui::Code::down || code == talcite::ui::Code::pageup ||
        code == talcite::ui::Code::pagedown || code == talcite::ui::Code::insert) {
        panels.active_->table()->focus();

        talcite::ui::KeyEvent again{what.key()};

        (void)panels.dispatch(again);

        return true;
    }

    return false;
}

// Enter on the line: the line goes empty and the focus back to the panel, the command joins the
// history (newest first, without repeats), and it runs: `cd` in the screen, anything else in the
// shell, in the folder of the prompt (`command_folder`). On This computer there is no folder to run
// in. While the terminal under the panels still runs a command, the line stays as it is, and the
// hint line says where the command is.
void Panels::Commands::submitted(Panels& panels) {
    const std::string line = trimmed(panels.command_->text());
    const bool changing = line == "cd" || line.starts_with("cd ") || line.starts_with("cd\t");

    if (!line.empty() && !changing && panels.subshell_->busy()) {
        panels.tell(panels.active_ == panels.right_ ? 1 : 0,
                    filled(Lang::instance().get("terminal", "busy"), {panels.shortcuts_.shown(Act::terminal)}));

        return;
    }

    panels.command_->text({});
    panels.recalled_.reset();
    panels.active_->table()->focus();

    if (line.empty()) return;

    std::erase(panels.commands_, line);
    panels.commands_.insert(panels.commands_.begin(), line);

    if (panels.commands_.size() > remembered) panels.commands_.resize(remembered);

    panels.placed();

    if (changing) {
        changed(panels, std::string_view{line}.substr(2));

        return;
    }

    if (panels.command_folder().empty()) {
        panels.tell(panels.active_ == panels.right_ ? 1 : 0, Lang::instance().get("line", "folderless"));

        return;
    }

    ran(panels, line);
}

// Alt+P and Alt+N: the commands run before, older and newer. The first step back keeps what was
// being typed, and stepping past the newest brings it back.
void Panels::Commands::recalled(Panels& panels, bool older) {
    std::vector<std::string>& all = panels.commands_;

    if (all.empty()) return;

    std::string now;

    if (!panels.recalled_) {
        if (!older) return;

        panels.draft_ = panels.command_->text();
        panels.recalled_ = 0;
        now = all.front();
    } else if (older) {
        if (*panels.recalled_ + 1 >= all.size()) return;

        now = all[++*panels.recalled_];
    } else if (*panels.recalled_ == 0) {
        panels.recalled_.reset();
        now = panels.draft_;
    } else {
        now = all[--*panels.recalled_];
    }

    panels.command_->text(now);
    panels.command_->cursor(counted(now));

    if (now.empty()) panels.active_->table()->focus();
    else panels.command_->focus();
}

// Puts the text into the line at its cursor, the way a paste does, and gives the line the focus.
void Panels::Commands::inserted(Panels& panels, const std::string& text) {
    if (text.empty()) return;

    panels.command_->focus();

    talcite::ui::PasteEvent put{text};

    (void)panels.dispatch(put);
}

// Alt+Enter: the name under the cursor into the line, with a space after it, as in Midnight
// Commander. This computer has no names to give.
void Panels::Commands::named(Panels& panels) {
    if (panels.active_->computer()) return;

    const talcite::fs::Entry* one = panels.active_->current();

    if (one == nullptr) return;

    inserted(panels, shelled(talcite::fs::to_string(one->where.filename())) + " ");
}

// Ctrl+X P: the active panel's folder into the line, with a space after it.
void Panels::Commands::pathed(Panels& panels) {
    if (panels.active_->computer() || panels.active_->where().empty()) return;

    inserted(panels, shelled(talcite::fs::to_string(panels.active_->where())) + " ");
}

// `cd` moves the active panel, the way "Go to..." does (`steer_to`): without an argument home, with
// `-` back along the trail, with ~ from home, and with a relative path from the panel's folder, or
// from home on This computer. A path in quotes loses them, as the shell would take them off. On
// Windows the /d of cmd, which lets cd change the drive too, is taken off: the panel changes drives
// anyway.
void Panels::Commands::changed(Panels& panels, std::string_view where) {
    std::string wanted = trimmed(where);

#ifdef _WIN32
    if (wanted.size() >= 2 && wanted[0] == '/' && (wanted[1] == 'd' || wanted[1] == 'D') &&
        (wanted.size() == 2 || wanted[2] == ' ' || wanted[2] == '\t'))
        wanted = trimmed(std::string_view{wanted}.substr(2));
#endif

    if (wanted.size() >= 2 && (wanted.front() == '"' || wanted.front() == '\'') && wanted.back() == wanted.front())
        wanted = wanted.substr(1, wanted.size() - 2);

    if (wanted == "-") {
        Menus::did(panels, Act::back);

        return;
    }

    const std::filesystem::path home = talcite::fs::home();

    std::filesystem::path path;

    if (wanted.empty() || wanted == "~") path = home;
    else if (wanted.starts_with("~/") || wanted.starts_with("~\\")) path = home / talcite::fs::from_string(wanted.substr(2));
    else path = talcite::fs::from_string(wanted);

    if (path.is_relative() && (panels.active_->computer() || panels.active_->where().empty())) path = home / path;

    panels.steer_to(talcite::fs::to_string(path));
}

// A command for the shell: to the terminal under the panels while it has a shell, otherwise the old
// way (`handed`).
void Panels::Commands::ran(Panels& panels, const std::string& line) {
    const std::filesystem::path where = panels.command_folder();

    if (panels.subshell_->here()) panels.subshell_->run(line, where);
    else handed(panels, line, where);
}

// A command without the terminal under the panels: written into a script with a pause after it, run
// in the folder with the terminal handed over (`HandEvent`), as the user menu runs its commands,
// and followed by reading both panels again, since a command may have changed either of them.
void Panels::Commands::handed(Panels& panels, const std::string& line, const std::filesystem::path& where) {
    const Lang& said = Lang::instance();

    const std::filesystem::path there = (panels.active_ == panels.left_ ? panels.right_ : panels.left_)->where();

    panels.tend(scripted(line + "\n" + paused(said.get("handbook", "pause")))
                    .here()
                    .then([&panels, where, there](std::filesystem::path script) {
                        HandEvent handed{cooked(script, where)};

                        bool taken = false;

                        try {
                            taken = panels.trigger(handed);
                        } catch (const std::exception& why) {
                            cleared(script);

                            failed(*panels.modals_, why.what());

                            return;
                        }

                        cleared(script);

                        if (!taken) {
                            failed(*panels.modals_, Lang::instance().get("line", "terminal"));

                            return;
                        }

                        panels.revisit(where);

                        if (!there.empty() && there != where) panels.revisit(there);
                    })
                    .recover([&panels](const std::exception& why) { failed(*panels.modals_, why.what()); }),
                {});
}

}
