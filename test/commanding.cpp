#include "twa/panels.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/snapshot.hpp"
#include "twa/event.hpp"
#include "twa/handbook.hpp"
#include "twa/settings.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The command line under the panels: what is typed over a panel goes into it, Enter runs it in the
// active panel's folder in the terminal, `cd` moves the panel, Alt+P and Alt+N walk the commands run
// before, Alt+Enter and Ctrl+X P put in the name and the path, and the quick search starts with its
// own key.
namespace {

namespace stdfs = std::filesystem;

constexpr talcite::ui::Mods alt{.alt = true};
constexpr talcite::ui::Mods ctrl{.ctrl = true};

// A folder with two files and a subfolder with a space in its name.
stdfs::path grounded(std::string_view name) {
    const stdfs::path made = nooked(name);

    std::ofstream{made / "a.txt"} << "a";
    std::ofstream{made / "b c.txt"} << "b";

    stdfs::create_directories(made / "pod katalog");

    return made;
}

// Turns the loop until the panel stands in `until` and has read its entries.
bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty(); });
}

// The panels with the left one in `where`, drawn once.
void opened(talcite::Loop& loop, twa::ui::Panels& one, const stdfs::path& where) {
    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});
}

// The name of the entry under the left panel's cursor.
std::string pointed(const twa::ui::Panels& one) {
    const talcite::fs::Entry* entry = one.left()->current();

    return entry == nullptr ? std::string{} : talcite::fs::to_string(entry->where.filename());
}

// Moves the left panel's cursor to the entry with this name.
void aimed(twa::ui::Panels& one, const std::string& name) {
    for (int step = 0; step < 10 && pointed(one) != name; ++step) (void)pressed(one, talcite::ui::Code::down);
}

}

// Letters typed over a panel go to the command line, and the panel keeps its cursor. With an empty
// line, + marks by a pattern as before and a space starts nothing; with a written line + is typed.
// Backspace edits the line, and a line emptied by it gives the keys back to the panel. Esc clears
// the line.
TRIAL("Command line: letters go to the line, + marks only when the line is empty, Esc clears it") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-wiersz-litery");

    twa::ui::Panels one{settings};

    opened(loop, one, where);

    const std::string before = pointed(one);

    typed(one, "ls");

    SAME(one.command()->text(), std::string{"ls"});
    OUGHT(one.command()->focused());
    SAME(pointed(one), before);

    OUGHT(pressed(one, U'+'));
    SAME(one.command()->text(), std::string{"ls+"});
    OUGHT(one.modals()->current() == nullptr);

    for (int step = 0; step < 3; ++step) OUGHT(pressed(one, talcite::ui::Code::backspace));

    OUGHT(one.command()->text().empty());
    OUGHT(one.left()->table()->focused());

    (void)pressed(one, U' ');
    OUGHT(one.command()->text().empty());

    // The empty line leaves + to the screen: marking by a pattern.
    OUGHT(pressed(one, U'+'));
    OUGHT(one.modals()->current() != nullptr);
    OUGHT(one.command()->text().empty());

    one.modals()->close();

    typed(one, "echo");
    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(one.command()->text().empty());
    OUGHT(one.left()->table()->focused());
}

// While a line is written the up and down arrows still walk the panel, and Enter, wherever the
// focus is, runs the line: in a script with a pause after it, handed to the terminal, in the active
// panel's folder. The line empties, the command goes to the history, and the panel is read again.
// The prompt shows the folder.
TRIAL("Command line: the arrows walk the panel, and Enter runs the line in the panel's folder") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-wiersz-uruchom");

    twa::ui::Panels one{settings};

    std::optional<talcite::Command> handed;
    std::string script;

    const talcite::ui::Hook heard_hand = one.on<twa::ui::HandEvent>([&handed, &script](twa::ui::HandEvent& hand) {
        handed = hand.command();

        std::ifstream input{stdfs::path{hand.command().arguments.back()}, std::ios::binary};

        script.assign(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});

        return true;
    });

    opened(loop, one, where);

    typed(one, "echo hi");

    const talcite::Snapshot shown = one.render({{0, 0}, {80, 24}});

    OUGHT(row(shown, "echo hi").find(talcite::fs::to_string(where.filename()) + "> echo hi") != std::string::npos);

    const std::string before = pointed(one);

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pointed(one) != before);
    SAME(one.command()->text(), std::string{"echo hi"});
    OUGHT(one.left()->table()->focused());

    OUGHT(pressed(one, talcite::ui::Code::enter));

    OUGHT(awaited(loop, [&handed] { return handed.has_value(); }));
    OUGHT(handed->where == where);
    OUGHT(script.find("echo hi") != std::string::npos);
    OUGHT(script.find("Press Enter to return") != std::string::npos);

    OUGHT(one.command()->text().empty());
    OUGHT(one.left()->table()->focused());
    OUGHT(one.commands() == std::vector<std::string>{"echo hi"});

    // The same command again stands once in the history, at the top.
    typed(one, "pwd");
    OUGHT(pressed(one, talcite::ui::Code::enter));
    typed(one, "echo hi");
    OUGHT(pressed(one, talcite::ui::Code::enter));

    settled(loop);

    OUGHT(one.commands() == (std::vector<std::string>{"echo hi", "pwd"}));
}

// `cd` is the screen's own: it moves the active panel into a folder relative to its own, in quotes
// too, back up with .., back along the trail with -, and home without an argument. On This computer
// it works as well, while any other command says that it needs a folder.
TRIAL("Command line: cd moves the panel, and This computer takes only cd") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-wiersz-cd");

    twa::ui::Panels one{settings};

    std::optional<talcite::Command> handed;

    const talcite::ui::Hook heard_hand = one.on<twa::ui::HandEvent>([&handed](twa::ui::HandEvent& hand) {
        handed = hand.command();

        return true;
    });

    opened(loop, one, where);

    typed(one, "cd \"pod katalog\"");
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &where] { return one.left()->where() == where / "pod katalog"; }));

    typed(one, "cd ..");
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(turned(loop, *one.left(), where));

    typed(one, "cd -");
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &where] { return one.left()->where() == where / "pod katalog"; }));

    typed(one, "cd");
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return one.left()->where() == talcite::fs::home(); }));

    OUGHT(!handed.has_value());

    // This computer: a command has no folder to run in, cd goes on working.
    OUGHT(pressed(one, talcite::ui::Code::f1, alt));
    OUGHT(awaited(loop, [&one] { return one.left()->computer(); }));

    typed(one, "ls");
    OUGHT(pressed(one, talcite::ui::Code::enter));
    settled(loop);
    OUGHT(!handed.has_value());
    SAME(one.hint()->text(), std::string{"A command runs in a folder; here only cd works."});

    typed(one, "cd " + talcite::fs::to_string(where));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(turned(loop, *one.left(), where));
}

// Alt+P and Alt+N walk the commands run before, newest first; Ctrl+Up and Ctrl+Down do the same. The
// first step back keeps what was being typed, and stepping past the newest brings it back.
TRIAL("Command line: Alt+P and Alt+N walk earlier commands and bring back what was typed") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-wiersz-historia");

    twa::ui::Panels one{settings};

    one.commands({"third", "second", "first"});

    opened(loop, one, where);

    typed(one, "x");

    OUGHT(pressed(one, U'p', alt));
    SAME(one.command()->text(), std::string{"third"});
    OUGHT(pressed(one, U'p', alt));
    SAME(one.command()->text(), std::string{"second"});
    OUGHT(pressed(one, talcite::ui::Code::up, ctrl));
    SAME(one.command()->text(), std::string{"first"});

    // There is nothing older: the line stays.
    OUGHT(pressed(one, U'p', alt));
    SAME(one.command()->text(), std::string{"first"});

    OUGHT(pressed(one, U'n', alt));
    SAME(one.command()->text(), std::string{"second"});
    OUGHT(pressed(one, talcite::ui::Code::down, ctrl));
    SAME(one.command()->text(), std::string{"third"});
    OUGHT(pressed(one, U'n', alt));
    SAME(one.command()->text(), std::string{"x"});

    // After Esc the walk starts again from the newest.
    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(pressed(one, U'p', alt));
    OUGHT(pressed(one, U'p', alt));
    SAME(one.command()->text(), std::string{"second"});
}

// Alt+Enter and Ctrl+Enter put the name under the cursor into the line with a space after it, quoted
// for the shell when it needs it, and Ctrl+X P puts the panel's folder.
TRIAL("Command line: Alt+Enter puts the name under the cursor, Ctrl+X P the panel's folder") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-wiersz-nazwy");

    twa::ui::Panels one{settings};

    opened(loop, one, where);

    typed(one, "cat ");

    aimed(one, "a.txt");
    OUGHT(pressed(one, talcite::ui::Code::enter, alt));
    SAME(one.command()->text(), std::string{"cat a.txt "});

    // Ctrl+Enter does the same, for Windows Terminal, which keeps Alt+Enter for full screen.
    aimed(one, "b c.txt");
    OUGHT(pressed(one, talcite::ui::Code::enter, ctrl));
    SAME(one.command()->text(), "cat a.txt " + twa::quoted("b c.txt") + " ");

    // The folder goes in quoted only when something in it needs the quotes; for `cmd` a backslash and
    // a colon do not, for `sh` a slash does not.
    const std::string path = talcite::fs::to_string(where);

#ifdef _WIN32
    constexpr std::string_view usual{"._-+@\\:"};
#else
    constexpr std::string_view usual{"._-+,/@="};
#endif

    const bool plain = std::all_of(path.begin(), path.end(), [usual](char one) {
        const auto code = static_cast<unsigned char>(one);

        return code >= 0x80 || std::isalnum(code) != 0 || usual.find(one) != std::string_view::npos;
    });

    const std::string folder = plain ? path : twa::quoted(path);

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'p'));
    SAME(one.command()->text(), "cat a.txt " + twa::quoted("b c.txt") + " " + folder + " ");
    OUGHT(one.command()->focused());
}

// The quick search starts with Ctrl+S, as in Midnight Commander, since the letters belong to the
// command line: they extend the search, a second Ctrl+S goes to the next match, and Esc ends it,
// after which a letter goes to the line again.
TRIAL("Command line: Ctrl+S starts the quick search, and after Esc the letters go to the line") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-wiersz-szukanie");

    for (const char* name : {"abc.txt", "abd.txt", "zz.txt"}) std::ofstream{where / name} << "x";

    twa::ui::Panels one{settings};

    opened(loop, one, where);

    OUGHT(pressed(one, U's', ctrl));
    OUGHT(one.left()->seeking());

    typed(one, "ab");
    SAME(one.left()->search(), std::string{"ab"});
    SAME(pointed(one), std::string{"abc.txt"});
    OUGHT(one.command()->text().empty());

    OUGHT(pressed(one, U's', ctrl));
    SAME(pointed(one), std::string{"abd.txt"});

    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(!one.left()->seeking());

    typed(one, "z");
    SAME(one.command()->text(), std::string{"z"});
    OUGHT(one.left()->search().empty());

    // From a written line Ctrl+S takes the letters to the search, and the line keeps its text.
    OUGHT(pressed(one, U's', ctrl));
    typed(one, "ab");
    SAME(one.left()->search(), std::string{"ab"});
    SAME(one.command()->text(), std::string{"z"});
}
