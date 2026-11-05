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

#include "proving.hpp"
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

    ought(turned(loop, *one.left(), where));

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

    same(one.command()->text(), std::string{"ls"});
    ought(one.command()->focused());
    same(pointed(one), before);

    ought(pressed(one, U'+'));
    same(one.command()->text(), std::string{"ls+"});
    ought(one.modals()->current() == nullptr);

    for (int step = 0; step < 3; ++step) ought(pressed(one, talcite::ui::Code::backspace));

    ought(one.command()->text().empty());
    ought(one.left()->table()->focused());

    (void)pressed(one, U' ');
    ought(one.command()->text().empty());

    // The empty line leaves + to the screen: marking by a pattern.
    ought(pressed(one, U'+'));
    ought(one.modals()->current() != nullptr);
    ought(one.command()->text().empty());

    one.modals()->close();

    typed(one, "echo");
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.command()->text().empty());
    ought(one.left()->table()->focused());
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

    ought(row(shown, "echo hi").find(talcite::fs::to_string(where.filename()) + "> echo hi") != std::string::npos);

    const std::string before = pointed(one);

    ought(pressed(one, talcite::ui::Code::down));
    ought(pointed(one) != before);
    same(one.command()->text(), std::string{"echo hi"});
    ought(one.left()->table()->focused());

    ought(pressed(one, talcite::ui::Code::enter));

    ought(awaited(loop, [&handed] { return handed.has_value(); }));
    ought(handed->where == where);
    ought(script.find("echo hi") != std::string::npos);
    ought(script.find("Press Enter to return") != std::string::npos);

    ought(one.command()->text().empty());
    ought(one.left()->table()->focused());
    ought(one.commands() == std::vector<std::string>{"echo hi"});

    // The same command again stands once in the history, at the top.
    typed(one, "pwd");
    ought(pressed(one, talcite::ui::Code::enter));
    typed(one, "echo hi");
    ought(pressed(one, talcite::ui::Code::enter));

    settled(loop);

    ought(one.commands() == (std::vector<std::string>{"echo hi", "pwd"}));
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
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one, &where] { return one.left()->where() == where / "pod katalog"; }));

    typed(one, "cd ..");
    ought(pressed(one, talcite::ui::Code::enter));
    ought(turned(loop, *one.left(), where));

    typed(one, "cd -");
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one, &where] { return one.left()->where() == where / "pod katalog"; }));

    typed(one, "cd");
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return one.left()->where() == talcite::fs::home(); }));

    ought(!handed.has_value());

    // This computer: a command has no folder to run in, cd goes on working.
    ought(pressed(one, talcite::ui::Code::f1, alt));
    ought(awaited(loop, [&one] { return one.left()->computer(); }));

    typed(one, "ls");
    ought(pressed(one, talcite::ui::Code::enter));
    settled(loop);
    ought(!handed.has_value());
    same(one.hint()->text(), std::string{"A command runs in a folder; here only cd works."});

    typed(one, "cd " + talcite::fs::to_string(where));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(turned(loop, *one.left(), where));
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

    ought(pressed(one, U'p', alt));
    same(one.command()->text(), std::string{"third"});
    ought(pressed(one, U'p', alt));
    same(one.command()->text(), std::string{"second"});
    ought(pressed(one, talcite::ui::Code::up, ctrl));
    same(one.command()->text(), std::string{"first"});

    // There is nothing older: the line stays.
    ought(pressed(one, U'p', alt));
    same(one.command()->text(), std::string{"first"});

    ought(pressed(one, U'n', alt));
    same(one.command()->text(), std::string{"second"});
    ought(pressed(one, talcite::ui::Code::down, ctrl));
    same(one.command()->text(), std::string{"third"});
    ought(pressed(one, U'n', alt));
    same(one.command()->text(), std::string{"x"});

    // After Esc the walk starts again from the newest.
    ought(pressed(one, talcite::ui::Code::escape));
    ought(pressed(one, U'p', alt));
    ought(pressed(one, U'p', alt));
    same(one.command()->text(), std::string{"second"});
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
    ought(pressed(one, talcite::ui::Code::enter, alt));
    same(one.command()->text(), std::string{"cat a.txt "});

    // Ctrl+Enter does the same, for Windows Terminal, which keeps Alt+Enter for full screen.
    aimed(one, "b c.txt");
    ought(pressed(one, talcite::ui::Code::enter, ctrl));
    same(one.command()->text(), "cat a.txt " + twa::quoted("b c.txt") + " ");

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

    ought(pressed(one, U'x', ctrl));
    ought(pressed(one, U'p'));
    same(one.command()->text(), "cat a.txt " + twa::quoted("b c.txt") + " " + folder + " ");
    ought(one.command()->focused());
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

    ought(pressed(one, U's', ctrl));
    ought(one.left()->seeking());

    typed(one, "ab");
    same(one.left()->search(), std::string{"ab"});
    same(pointed(one), std::string{"abc.txt"});
    ought(one.command()->text().empty());

    ought(pressed(one, U's', ctrl));
    same(pointed(one), std::string{"abd.txt"});

    ought(pressed(one, talcite::ui::Code::escape));
    ought(!one.left()->seeking());

    typed(one, "z");
    same(one.command()->text(), std::string{"z"});
    ought(one.left()->search().empty());

    // From a written line Ctrl+S takes the letters to the search, and the line keeps its text.
    ought(pressed(one, U's', ctrl));
    typed(one, "ab");
    same(one.left()->search(), std::string{"ab"});
    same(one.command()->text(), std::string{"z"});
}
