#include "twa/panels.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/desktop.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/promise.hpp"
#include "talcite/view.hpp"
#include "twa/event.hpp"
#include "twa/openwithdialog.hpp"
#include "twa/settings.hpp"

#include "messages.hpp"
#include "proving.hpp"
#include "shells.hpp"
#include "stage.hpp"

// Opening from a panel: Enter and a double click open a file with the desktop of the system, a
// folder is entered, the keys come from the settings, a console program and a script go to the
// terminal (with a question first for a download from the internet), a type without a program
// opens "Open with...", and without a session the viewer and the editor are offered. The desktop
// is a fake that opens nothing and writes down what it was asked.
namespace {

namespace stdfs = std::filesystem;

// A desktop that opens nothing: it writes every question into `asked` ("open plik.txt", "with
// vim plik.txt", ...) and answers as told.
class Fake : public talcite::Desktop {
public:
    std::vector<std::string> asked;
    talcite::Runnable runs = talcite::Runnable::no;
    talcite::Started answer = talcite::Started::opened;
    talcite::Origin from = talcite::Origin::here;
    std::vector<talcite::Application> listed;
    std::optional<talcite::Command> line;

    // The desktop's name.
    [[nodiscard]] std::string_view name() const override { return "fake desktop"; }

    // Writes the question down and answers `answer`.
    [[nodiscard]] talcite::Promise<talcite::Started> open(talcite::fs::path file) override {
        asked.push_back("open " + named(file));

        return talcite::ready(answer);
    }

    // Writes the question down and answers `listed`.
    [[nodiscard]] talcite::Promise<std::vector<talcite::Application>> applications(talcite::fs::path file) override {
        asked.push_back("list " + named(file));

        return talcite::ready(listed);
    }

    // Writes the question down, with the program's id, and answers `answer`.
    [[nodiscard]] talcite::Promise<talcite::Started> open_with(talcite::fs::path file, talcite::Application with) override {
        asked.push_back("with " + with.id + " " + named(file));

        return talcite::ready(answer);
    }

    // Writes the question down, with the program, and answers `answer`.
    [[nodiscard]] talcite::Promise<talcite::Started> open_by(talcite::fs::path file, talcite::fs::path program) override {
        asked.push_back("by " + talcite::fs::to_string(program) + " " + named(file));

        return talcite::ready(answer);
    }

    // Writes the question down and answers `line`.
    [[nodiscard]] talcite::Promise<std::optional<talcite::Command>> command(talcite::fs::path file, talcite::Application with) override {
        asked.push_back("command " + with.id + " " + named(file));

        return talcite::ready(line);
    }

    // Writes the question down and answers `runs`.
    [[nodiscard]] talcite::Promise<talcite::Runnable> runnable(talcite::fs::path file) override {
        asked.push_back("runnable " + named(file));

        return talcite::ready(runs);
    }

    // Writes the question down and answers `from`.
    [[nodiscard]] talcite::Promise<talcite::Origin> origin(talcite::fs::path file) override {
        asked.push_back("origin " + named(file));

        return talcite::ready(from);
    }

    // Writes the question down and answers `answer`.
    [[nodiscard]] talcite::Promise<talcite::Started> chosen(talcite::fs::path file) override {
        asked.push_back("chosen " + named(file));

        return talcite::ready(answer);
    }

private:
    // The file's name, as the questions write it.
    static std::string named(const talcite::fs::path& file) { return talcite::fs::to_string(file.filename()); }
};

// A folder with a file, a script with a space and an apostrophe in its name, and a subfolder.
stdfs::path grounded(std::string_view name) {
    const stdfs::path made = nooked(name);

    std::ofstream{made / "plik.xyz"} << "a";
    std::ofstream{made / talcite::fs::from_string("mój skrypt's.sh")} << "#!/bin/sh\n";

    stdfs::create_directories(made / "podkatalog");

    return made;
}

// The panels behind the fake, with the left one in `where`, drawn once.
void opened(talcite::Loop& loop, twa::ui::Panels& one, const stdfs::path& where) {
    one.visit(one.left(), where);

    ought(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty(); }));

    (void)one.render({{0, 0}, {100, 30}});
}

// The name of the entry under the left panel's cursor.
std::string pointed(const twa::ui::Panels& one) {
    const talcite::fs::Entry* entry = one.left()->current();

    return entry == nullptr ? std::string{} : talcite::fs::to_string(entry->where.filename());
}

// Moves the left panel's cursor to the entry with this name, from the top.
void aimed(twa::ui::Panels& one, const std::string& name) {
    (void)pressed(one, talcite::ui::Code::home);

    for (int step = 0; step < 10 && pointed(one) != name; ++step) (void)pressed(one, talcite::ui::Code::down);

    ought(pointed(one) == name);
}

// The text of the script handed to the terminal (the last argument of the command).
std::string scripted(const talcite::Command& handed) {
    std::ifstream input{stdfs::path{handed.arguments.back()}, std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

}

// Enter on a file asks the desktop how it runs and then opens it in the default program; Enter on
// a folder enters it and asks the desktop nothing. A double click on the file does what Enter does.
TRIAL("Opening: Enter on a file opens it in the default program, on a folder enters it") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-otwieranie-enter");
    const auto fake = std::make_shared<Fake>();

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    opened(loop, one, where);

    aimed(one, "plik.xyz");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&fake] { return fake->asked.size() == 2; }));
    same(fake->asked, (std::vector<std::string>{"runnable plik.xyz", "open plik.xyz"}));
    ought(one.modals()->current() == nullptr);

    // Enter is the key of every step into a folder: it leaves no tip in the hint line.
    ought(!anywhere(one.render({{0, 0}, {100, 30}}), "Open · Enter"));

    const talcite::View shown = one.render({{0, 0}, {100, 30}});

    int row = -1;

    for (int y = 0; y < shown.size().high && row < 0; ++y)
        if (read(shown, y).substr(0, 50).find("plik.xyz") != std::string::npos) row = y;

    ought(row > 0);

    talcite::ui::DoubleClickEvent twice{{5, row}, talcite::ui::Mouse::left};

    (void)one.dispatch(twice);

    ought(awaited(loop, [&fake] { return fake->asked.size() == 4; }));
    same(fake->asked.back(), std::string{"open plik.xyz"});

    aimed(one, "podkatalog");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one, &where] { return one.left()->where() == where / "podkatalog"; }));
    same(fake->asked.size(), std::size_t{4});
}

// Opening is an action like any other: with open on F12 Enter opens nothing, and F12 opens.
TRIAL("Opening: the key comes from the settings, Enter opens nothing once it is moved") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-otwieranie-klawisz");
    const auto fake = std::make_shared<Fake>();

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    settings.set("shortcuts", "panels", "open", std::string{"F12"});
    one.rekeyed();

    opened(loop, one, where);

    aimed(one, "podkatalog");

    (void)pressed(one, talcite::ui::Code::enter);
    settled(loop);

    same(one.left()->where(), where);

    aimed(one, "plik.xyz");

    (void)pressed(one, talcite::ui::Code::enter);
    settled(loop);

    ought(fake->asked.empty());

    ought(pressed(one, talcite::ui::Code::f12));
    ought(awaited(loop, [&fake] { return fake->asked.size() == 2; }));
    same(fake->asked.back(), std::string{"open plik.xyz"});
}

// Opening came after the other actions: a key someone gave to one of them before stays with it, so
// Enter given to Copy copies, and opens nothing.
TRIAL("Opening: Enter given to another action before stays with it") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-otwieranie-zajety");
    const auto fake = std::make_shared<Fake>();

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    settings.set("shortcuts", "panels", "copy", std::string{"F5, Enter"});
    one.rekeyed();

    opened(loop, one, where);

    aimed(one, "plik.xyz");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(one.modals()->current() != nullptr);
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Copy"));
    settled(loop);
    ought(fake->asked.empty());
}

// Open with... works on a file or a folder, never on `..`.
TRIAL("Open with: nothing on .., the list for a folder") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-otwieranie-wyzej");
    const auto fake = std::make_shared<Fake>();

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    opened(loop, one, where);

    (void)pressed(one, talcite::ui::Code::home);

    ought(one.left()->upward());

    (void)pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true});
    settled(loop);

    ought(fake->asked.empty());
    ought(one.modals()->current() == nullptr);

    aimed(one, "podkatalog");

    ought(pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true}));
    ought(awaited(loop, [&fake] { return fake->asked == std::vector<std::string>{"list podkatalog"}; }));
}

// The directory tree beside a panel has its own Enter, and Quick view keeps its keys: opening does
// not reach through them to the panel's file.
TRIAL("Opening: not from the directory tree or Quick view beside the panel") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-otwieranie-drzewo");
    const auto fake = std::make_shared<Fake>();

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    one.visit(one.right(), where);

    ought(awaited(loop, [&one, &where] { return one.right()->where() == where && !one.right()->entries().empty(); }));

    one.right()->table()->focus();

    for (std::size_t at = 0; at < 5; ++at) {
        one.right()->table()->which(at);

        if (one.right()->current() != nullptr && one.right()->current()->where.filename() == "plik.xyz") break;
    }

    ought(one.right()->current() != nullptr && one.right()->current()->where.filename() == "plik.xyz");

    one.look(0, twa::ui::Look::tree);

    (void)pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true});
    settled(loop);

    ought(fake->asked.empty());

    // Nor from Quick view, which has the focus after Tab and follows the panel's file.
    one.look(0, twa::ui::Look::quick);
    one.right()->table()->focus();

    ought(pressed(one, talcite::ui::Code::tab));
    ought(!one.right()->table()->focused());

    (void)pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true});
    (void)pressed(one, talcite::ui::Code::enter);
    settled(loop);

    ought(fake->asked.empty());
}

#ifndef _WIN32

// A name with a line break cannot be typed into a shell as one line: the screen says so and hands
// nothing to the terminal.
TRIAL("Opening: a script with a line break in its name is refused, not typed") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-otwieranie-lamanie");

    std::ofstream{where / "dwa\nwiersze.sh"} << "#!/bin/sh\n";

    const auto fake = std::make_shared<Fake>();

    fake->runs = talcite::Runnable::script;

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    int handed = 0;

    const talcite::ui::Hook heard_hand = one.on<twa::ui::HandEvent>([&handed](twa::ui::HandEvent&) {
        ++handed;

        return true;
    });

    opened(loop, one, where);

    aimed(one, "dwa\nwiersze.sh");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "line break"));
    settled(loop);
    same(handed, 0);
}

#endif

// A console program or a script goes to the terminal in the panel's folder, its path quoted for the
// shell: the trials' screen has no terminal, so it goes the old way, as a script (`HandEvent`).
TRIAL("Opening: a script runs in the terminal, its name quoted for the shell") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-otwieranie-skrypt");
    const auto fake = std::make_shared<Fake>();

    fake->runs = talcite::Runnable::script;

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    std::optional<talcite::Command> handed;
    std::string script;

    const talcite::ui::Hook heard_hand = one.on<twa::ui::HandEvent>([&handed, &script](twa::ui::HandEvent& hand) {
        handed = hand.command();
        script = scripted(hand.command());

        return true;
    });

    opened(loop, one, where);

    aimed(one, "mój skrypt's.sh");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&handed] { return handed.has_value(); }));

    same(fake->asked, (std::vector<std::string>{"runnable mój skrypt's.sh", "origin mój skrypt's.sh"}));
    ought(handed->where == where);

#ifdef _WIN32
    ought(script.find("\"" + talcite::fs::to_string(where / talcite::fs::from_string("mój skrypt's.sh")) + "\"") != std::string::npos);
#else
    ought(script.find("'" + talcite::fs::to_string(where) + "/mój skrypt'\\''s.sh'") != std::string::npos);
#endif
}

// A program downloaded from the internet does not run before the user agrees: Cancel (the focus
// starts there) runs nothing, Run runs it.
TRIAL("Opening: a download from the internet runs only after the question") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-otwieranie-internet");
    const auto fake = std::make_shared<Fake>();

    fake->runs = talcite::Runnable::console;
    fake->from = talcite::Origin::internet;

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    int handed = 0;

    const talcite::ui::Hook heard_hand = one.on<twa::ui::HandEvent>([&handed](twa::ui::HandEvent&) {
        ++handed;

        return true;
    });

    opened(loop, one, where);

    aimed(one, "plik.xyz");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::Confirm*>(one.modals()->current()) != nullptr; }));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "came from the internet"));

    ought(pressed(one, talcite::ui::Code::enter));
    settled(loop);

    ought(one.modals()->current() == nullptr);
    same(handed, 0);

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::Confirm*>(one.modals()->current()) != nullptr; }));

    ought(pressed(one, U'r'));
    ought(awaited(loop, [&handed] { return handed == 1; }));
}

// A type without a program opens "Open with..." by itself, with the sentence why; the program
// picked from the list opens the file.
TRIAL("Opening: a type without a program opens Open with..., and the program picked opens it") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-otwieranie-bez-programu");
    const auto fake = std::make_shared<Fake>();

    fake->answer = talcite::Started::unassociated;
    fake->listed = {{"Notatnik", "notatnik", false, false}, {"Edytor", "edytor", false, false}};

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    opened(loop, one, where);

    aimed(one, "plik.xyz");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));

    const talcite::View shown = one.render({{0, 0}, {100, 30}});

    ought(anywhere(shown, "The system has no default program for .xyz files."));
    ought(anywhere(shown, "Notatnik"));
    ought(anywhere(shown, "Other program…"));

    fake->answer = talcite::Started::opened;

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&fake] { return fake->asked.back() == "with edytor plik.xyz"; }));
    ought(one.modals()->current() == nullptr);
}

// Shift+Enter asks for the list; a program named in the field (a path) is asked how it runs and,
// being a program with windows, opens the file through the desktop.
TRIAL("Open with: Shift+Enter, and a program named in the field") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-otwieranie-za-pomoca");
    const auto fake = std::make_shared<Fake>();

    fake->listed = {{"Edytor", "edytor", true, false}};
    fake->runs = talcite::Runnable::window;

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    opened(loop, one, where);

    aimed(one, "plik.xyz");

    ought(pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true}));
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));

    same(fake->asked, (std::vector<std::string>{"list plik.xyz"}));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Edytor (default)"));

    // Other program... leads to the field.
    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::enter));

    const std::string program = talcite::fs::to_string(where / "program");

    typed(one, program);

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&fake, &program] { return fake->asked.back() == "by " + program + " plik.xyz"; }));
    same(fake->asked[1], std::string{"runnable program"});

    // A path with a folder in it but not from the root is the file's folder's.
    ought(pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true}));
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));
    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::enter));

    typed(one, "bin/narzedzie");

    ought(pressed(one, talcite::ui::Code::enter));

    const std::string tool = talcite::fs::to_string(where / "bin" / "narzedzie");

    ought(awaited(loop, [&fake, &tool] { return fake->asked.back() == "by " + tool + " plik.xyz"; }));
}

// Without a graphical session the screen offers its viewer and editor; View opens the viewer on
// the file.
TRIAL("Opening: without a session the viewer and the editor are offered") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-otwieranie-ssh");
    const auto fake = std::make_shared<Fake>();

    fake->answer = talcite::Started::sessionless;

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    std::vector<stdfs::path> viewed;

    const talcite::ui::Hook heard_view = one.on<twa::ui::ViewEvent>([&viewed](twa::ui::ViewEvent& what) {
        viewed.push_back(what.where());

        return true;
    });

    opened(loop, one, where);

    aimed(one, "plik.xyz");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "no graphical session"));

    ought(pressed(one, U'v'));

    same(viewed, std::vector<stdfs::path>{where / "plik.xyz"});
    ought(one.modals()->current() == nullptr);
}

// A default program that works in a terminal (Terminal=true) runs in twa's, with the command line
// the desktop gives for the program marked as the default.
TRIAL("Opening: a default program for a terminal runs in twa's terminal") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-otwieranie-terminalowy");
    const auto fake = std::make_shared<Fake>();

    fake->answer = talcite::Started::terminal;
    fake->listed = {{"Inny", "inny", false, false}, {"Vim", "vim.desktop", true, true}};
    fake->line = talcite::Command{"vim", {talcite::fs::to_string(where / "plik.xyz")}, where, {}, true, false};

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    std::string script;

    const talcite::ui::Hook heard_hand = one.on<twa::ui::HandEvent>([&script](twa::ui::HandEvent& hand) {
        script = scripted(hand.command());

        return true;
    });

    opened(loop, one, where);

    aimed(one, "plik.xyz");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&script] { return !script.empty(); }));

    same(fake->asked.back(), std::string{"command vim.desktop plik.xyz"});

#ifdef _WIN32
    ought(script.find("\"vim\" ") != std::string::npos);
#else
    ought(script.find("vim ") != std::string::npos);
#endif
}

// Each shell gets the words in its own quotes, so a name with spaces, quotes, a dollar or a percent
// sign reaches the program as it is.
TRIAL("Shells: a program and its arguments are quoted the way each shell reads them") {
    const talcite::Command one{talcite::fs::from_string("/opt/mój program"), {"a'b", "$x", "100%", "plain-name.txt", "c\\d"}, {}, {}, true, false};

    same(twa::ui::invoked(twa::ui::Dialect::bash, one), std::string{"'/opt/mój program' 'a'\\''b' '$x' 100% plain-name.txt 'c\\d'"});
    same(twa::ui::invoked(twa::ui::Dialect::zsh, one), std::string{"'/opt/mój program' 'a'\\''b' '$x' 100% plain-name.txt 'c\\d'"});
    same(twa::ui::invoked(twa::ui::Dialect::fish, one), std::string{"'/opt/mój program' 'a\\'b' '$x' 100% plain-name.txt 'c\\\\d'"});
    same(twa::ui::invoked(twa::ui::Dialect::powershell, one), std::string{"& '/opt/mój program' 'a''b' '$x' '100%' 'plain-name.txt' 'c\\d'"});
    same(twa::ui::invoked(twa::ui::Dialect::cmd, one), std::string{"\"/opt/mój program\" \"a'b\" \"$x\" \"100\"^%\"\" \"plain-name.txt\" \"c\\d\""});

    const talcite::Command quote{"C:\\x\\run.ps1", {"it\xE2\x80\x99s"}, {}, {}, true, false};

    same(twa::ui::invoked(twa::ui::Dialect::powershell, quote), std::string{"& 'C:\\x\\run.ps1' 'it\xE2\x80\x99\xE2\x80\x99s'"});
    same(twa::ui::invoked(twa::ui::Dialect::cmd, quote), std::string{"\"powershell\" \"-File\" \"C:\\x\\run.ps1\" \"it\xE2\x80\x99s\""});

    ought(twa::ui::invokable(one));
    ought(!twa::ui::invokable(talcite::Command{"/a\nb", {}, {}, {}, true, false}));
    ought(!twa::ui::invokable(talcite::Command{"/a", {"x\ry"}, {}, {}, true, false}));
}
