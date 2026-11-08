#include "twa/panels.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/desktop.hpp"
#include "talcite/encoding.hpp"
#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/promise.hpp"
#include "talcite/tick.hpp"
#include "talcite/snapshot.hpp"
#include "twa/event.hpp"
#include "twa/openwithdialog.hpp"
#include "twa/preferences.hpp"
#include "twa/programs.hpp"
#include "twa/settings.hpp"
#include "twa/treedialog.hpp"

#include "messages.hpp"
#include "prompts.hpp"
#include "tal/testing.hpp"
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

    // Writes the question down, with the extension, and answers `listed`.
    [[nodiscard]] talcite::Promise<std::vector<talcite::Application>> applications_for(std::string extension) override {
        asked.push_back("kind " + extension);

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

    OUGHT(awaited(loop, [&one, &where] { return one.left()->where() == where && !one.left()->entries().empty(); }));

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

    OUGHT(pointed(one) == name);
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

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&fake] { return fake->asked.size() == 2; }));
    SAME(fake->asked, (std::vector<std::string>{"runnable plik.xyz", "open plik.xyz"}));
    OUGHT(one.modals()->current() == nullptr);

    // Enter is the key of every step into a folder: it leaves no tip in the hint line.
    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "Open · Enter"));

    const talcite::Snapshot shown = one.render({{0, 0}, {100, 30}});

    int row = -1;

    for (int y = 0; y < shown.size().high && row < 0; ++y)
        if (read(shown, y).substr(0, 50).find("plik.xyz") != std::string::npos) row = y;

    OUGHT(row > 0);

    talcite::ui::DoubleClickEvent twice{{5, row}, talcite::ui::Mouse::left};

    (void)one.dispatch(twice);

    OUGHT(awaited(loop, [&fake] { return fake->asked.size() == 4; }));
    SAME(fake->asked.back(), std::string{"open plik.xyz"});

    aimed(one, "podkatalog");

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &where] { return one.left()->where() == where / "podkatalog"; }));
    SAME(fake->asked.size(), std::size_t{4});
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

    SAME(one.left()->where(), where);

    aimed(one, "plik.xyz");

    (void)pressed(one, talcite::ui::Code::enter);
    settled(loop);

    OUGHT(fake->asked.empty());

    OUGHT(pressed(one, talcite::ui::Code::f12));
    OUGHT(awaited(loop, [&fake] { return fake->asked.size() == 2; }));
    SAME(fake->asked.back(), std::string{"open plik.xyz"});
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

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(one.modals()->current() != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Copy"));
    settled(loop);
    OUGHT(fake->asked.empty());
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

    OUGHT(one.left()->upward());

    (void)pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true});
    settled(loop);

    OUGHT(fake->asked.empty());
    OUGHT(one.modals()->current() == nullptr);

    aimed(one, "podkatalog");

    OUGHT(pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true}));
    OUGHT(awaited(loop, [&fake] { return fake->asked == std::vector<std::string>{"list podkatalog"}; }));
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

    OUGHT(awaited(loop, [&one, &where] { return one.right()->where() == where && !one.right()->entries().empty(); }));

    one.right()->table()->focus();

    for (std::size_t at = 0; at < 5; ++at) {
        one.right()->table()->which(at);

        if (one.right()->current() != nullptr && one.right()->current()->where.filename() == "plik.xyz") break;
    }

    OUGHT(one.right()->current() != nullptr && one.right()->current()->where.filename() == "plik.xyz");

    one.look(0, twa::ui::Look::tree);

    (void)pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true});
    settled(loop);

    OUGHT(fake->asked.empty());

    // Nor from Quick view, which has the focus after Tab and follows the panel's file.
    one.look(0, twa::ui::Look::quick);
    one.right()->table()->focus();

    OUGHT(pressed(one, talcite::ui::Code::tab));
    OUGHT(!one.right()->table()->focused());

    (void)pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true});
    (void)pressed(one, talcite::ui::Code::enter);
    settled(loop);

    OUGHT(fake->asked.empty());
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

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "line break"));
    settled(loop);
    SAME(handed, 0);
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

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&handed] { return handed.has_value(); }));

    SAME(fake->asked, (std::vector<std::string>{"runnable mój skrypt's.sh", "origin mój skrypt's.sh"}));
    OUGHT(handed->where == where);

#ifdef _WIN32
    OUGHT(script.find("\"" + talcite::fs::to_string(where / talcite::fs::from_string("mój skrypt's.sh")) + "\"") != std::string::npos);
#else
    OUGHT(script.find("'" + talcite::fs::to_string(where) + "/mój skrypt'\\''s.sh'") != std::string::npos);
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

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::Confirm*>(one.modals()->current()) != nullptr; }));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "came from the internet"));

    OUGHT(pressed(one, talcite::ui::Code::enter));
    settled(loop);

    OUGHT(one.modals()->current() == nullptr);
    SAME(handed, 0);

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::Confirm*>(one.modals()->current()) != nullptr; }));

    OUGHT(pressed(one, U'r'));
    OUGHT(awaited(loop, [&handed] { return handed == 1; }));
}

// A type without a program opens "Open with..." by itself, with the sentence why; the program
// picked from the list opens the file.
TRIAL("Opening: a type without a program opens Open with…, and the program picked opens it") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-otwieranie-bez-programu");
    const auto fake = std::make_shared<Fake>();

    fake->answer = talcite::Started::unassociated;
    fake->listed = {{"Notatnik", "notatnik", false, false}, {"Edytor", "edytor", false, false}};

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    opened(loop, one, where);

    aimed(one, "plik.xyz");

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));

    const talcite::Snapshot shown = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(shown, "The system has no default program for .xyz files."));
    OUGHT(anywhere(shown, "Notatnik"));
    OUGHT(anywhere(shown, "Other program…"));

    fake->answer = talcite::Started::opened;

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&fake] { return fake->asked.back() == "with edytor plik.xyz"; }));
    OUGHT(one.modals()->current() == nullptr);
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

    OUGHT(pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true}));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));

    SAME(fake->asked, (std::vector<std::string>{"list plik.xyz"}));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Edytor (default)"));

    // Other program... leads to the field.
    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::enter));

    const std::string program = talcite::fs::to_string(where / "program");

    typed(one, program);

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&fake, &program] { return fake->asked.back() == "by " + program + " plik.xyz"; }));
    SAME(fake->asked[1], std::string{"runnable program"});

    // Without the tick nothing is kept for the kind.
    OUGHT(twa::programs(settings).empty());

    // A path with a folder in it but not from the root is the file's folder's.
    OUGHT(pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true}));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));
    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::enter));

    typed(one, "bin/narzedzie");

    OUGHT(pressed(one, talcite::ui::Code::enter));

    const std::string tool = talcite::fs::to_string(where / "bin" / "narzedzie");

    OUGHT(awaited(loop, [&fake, &tool] { return fake->asked.back() == "by " + tool + " plik.xyz"; }));
}

namespace {

// The tick of always opening so in the window, or null.
talcite::ui::Tick* always_tick(talcite::ui::Node& under) {
    if (auto* mine = dynamic_cast<talcite::ui::Tick*>(&under)) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Tick* found = always_tick(*under.children()[at]); found != nullptr) return found;

    return nullptr;
}

// The buttons under the node with the text, in the order of the tree.
void buttons_in(talcite::ui::Node& under, std::string_view text, std::vector<talcite::ui::Button*>& into) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) buttons_in(*under.children()[at], text, into);
}

// The `nth` button under the node with the text; nothing when there are fewer.
talcite::ui::Button* button_in(talcite::ui::Node& under, std::string_view text, std::size_t nth = 0) {
    std::vector<talcite::ui::Button*> made;

    buttons_in(under, text, made);

    return nth < made.size() ? made[nth] : nullptr;
}

// The first field under the node.
talcite::ui::Field* field_under(talcite::ui::Node& under) {
    if (auto* mine = dynamic_cast<talcite::ui::Field*>(&under)) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Field* found = field_under(*under.children()[at]); found != nullptr) return found;

    return nullptr;
}

}

// An extension typed for the Programs page reads as the list keys it, with or without its dot or
// a star before it; a word with a dot, a space or a separator inside is none. A program put into a
// list takes the place of the one for its extension or comes last.
TRIAL("Programs: an extension as typed, and a program put into a list") {
    SAME(twa::extension_typed("mkv"), std::string{".mkv"});
    SAME(twa::extension_typed(" .MKV "), std::string{".mkv"});
    SAME(twa::extension_typed("*.mkv"), std::string{".mkv"});

    for (const std::string_view none : {"", " ", ".", "*", "*.", "tar.gz", "a b", "x/y", "x\\y", "**.mkv"}) SAME(twa::extension_typed(none), std::string{});

    std::vector<twa::Program> all{{".mkv", "vlc", "VLC", {}}, {".srt", {}, {}, "edytor"}};

    twa::placed(all, twa::Program{".MKV", "mpv", "mpv", {}});
    twa::placed(all, twa::Program{".nfo", {}, {}, "notatnik"});
    twa::placed(all, twa::Program{"", {}, {}, "nic"});

    SAME(all, (std::vector<twa::Program>{{".mkv", "mpv", "mpv", {}}, {".srt", {}, {}, "edytor"}, {".nfo", {}, {}, "notatnik"}}));
}

// The Programs page of the options: a row for every kind with its program, Change... and Remove.
// Change... asks the system for the programs of the extension, without a file, in "Program for
// files", which has no tick and Choose for Open; Remove and Ctrl+D drop a row; Add... asks for the
// extension first, again when the text is none. All of it is a draft: OK writes it; bringing the
// page back to the settings and Cancel drop it.
TRIAL("Options: the Programs page changes, removes and adds programs, written by OK") {
    const stdfs::path file = nooked("twa-programy-strona") / "settings.json";

    twa::Settings settings{file};

    talcite::Loop loop;

    const auto fake = std::make_shared<Fake>();

    fake->listed = {{"Notatnik", "notatnik", true, false}, {"Edytor", "edytor", false, false}};

    twa::remember_program(settings, twa::Program{".mkv", "vlc", "VLC", {}});
    twa::remember_program(settings, twa::Program{".srt", {}, {}, "/usr/bin/edytor"});

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    (void)one.render({{0, 0}, {100, 30}});

    const auto options = [&one]() { return dynamic_cast<twa::ui::Preferences*>(one.modals()->current()); };

    // Options... from the menu, on the Programs page.
    const auto opened_options = [&one, &options]() {
        if (auto* item = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get())) item->pick();

        if (options() != nullptr) options()->show("programs");
    };

    opened_options();

    OUGHT(options() != nullptr);

    if (options() == nullptr) return;

    SAME(options()->shown(), std::string{"programs"});

    talcite::Snapshot shown = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(shown, ".mkv"));
    OUGHT(anywhere(shown, "VLC"));
    OUGHT(anywhere(shown, "/usr/bin/edytor"));

    // Change... on .mkv: the window for the kind, without a file.
    talcite::ui::Button* change = button_in(*options(), "Change…");

    OUGHT(change != nullptr);

    if (change == nullptr) return;

    change->pick();

    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));
    SAME(fake->asked.back(), std::string{"kind .mkv"});

    shown = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(shown, "Program for files"));
    OUGHT(anywhere(shown, "Files .mkv"));
    OUGHT(anywhere(shown, "Choose"));
    OUGHT(!anywhere(shown, "Always open"));
    OUGHT(always_tick(*one.modals()->current()) == nullptr);

    // Browse... is there too, and Back of its tree returns to the window.
    if (talcite::ui::Button* browse = button_in(*one.modals()->current(), "Browse…")) browse->pick();

    OUGHT(awaited(loop, [&one] {
        auto* tree = dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current());

        return tree != nullptr && tree->view()->filing();
    }));

    if (talcite::ui::Button* back = button_in(*one.modals()->current(), "Back")) back->pick();

    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));

    if (auto* back_in = dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current())) back_in->begin();

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(options() != nullptr);

    shown = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(shown, "Edytor"));
    OUGHT(!anywhere(shown, "VLC"));
    SAME(twa::programs(settings).front().id, std::string{"vlc"});

    // Remove on .srt, then Ctrl+D on the row left.
    talcite::ui::Button* remove = button_in(*options(), "Remove", 1);

    OUGHT(remove != nullptr);

    if (remove != nullptr) remove->pick();

    shown = one.render({{0, 0}, {100, 30}});

    OUGHT(!anywhere(shown, "/usr/bin/edytor"));
    OUGHT(anywhere(shown, ".mkv"));

    if (talcite::ui::Button* left = button_in(*options(), "Change…"); left != nullptr) left->focus();

    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Ctrl+D removes the row"));
    OUGHT(pressed(one, U'd', talcite::ui::Mods{.ctrl = true}));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "No kind of files has a program of its own yet"));
    OUGHT(!twa::programs(settings).empty());

    // Add...: a word that is no extension asks again, with what was typed.
    talcite::ui::Button* add = button_in(*options(), "Add…");

    OUGHT(add != nullptr);

    if (add == nullptr) return;

    add->pick();

    OUGHT(dynamic_cast<twa::ui::Prompt*>(one.modals()->current()) != nullptr);

    typed(one, "tar.gz");

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(dynamic_cast<twa::ui::Prompt*>(one.modals()->current()) != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "That is no extension: tar.gz"));

    if (talcite::ui::Field* field = field_under(*one.modals()->current())) field->text("*.NFO");

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));
    SAME(fake->asked.back(), std::string{"kind .nfo"});

    // A program named in the field.
    if (talcite::ui::Field* field = field_under(*one.modals()->current())) {
        field->focus();
        field->text("moj-edytor");
    }

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(options() != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "moj-edytor"));

    // OK writes the draft.
    if (talcite::ui::Button* ok = button_in(*options(), "OK")) ok->pick();

    OUGHT(one.modals()->current() == nullptr);
    SAME(twa::programs(settings), (std::vector<twa::Program>{{".nfo", {}, {}, "moj-edytor"}}));

    // Bringing the page back to the settings, and Cancel, drop the draft.
    opened_options();

    if (options() != nullptr) {
        if (talcite::ui::Button* gone = button_in(*options(), "Remove")) gone->pick();

        OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "moj-edytor"));

        options()->revert();

        OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "moj-edytor"));

        if (talcite::ui::Button* gone = button_in(*options(), "Remove")) gone->pick();
        if (talcite::ui::Button* cancel = button_in(*options(), "Cancel")) cancel->pick();
    }

    OUGHT(one.modals()->current() == nullptr);
    SAME(twa::programs(settings).size(), std::size_t{1});
}

namespace {

// A folder of programs for Browse...: two programs a tree offers (a script with the execute bit and
// a name Windows runs), a hidden one, a document that is no program, and a subfolder with a
// program of its own.
stdfs::path programmed(std::string_view name) {
    const stdfs::path made = nooked(name);

    stdfs::create_directories(made / "programy" / "podkatalog");

    for (const char* one : {"programy/edytor.bat", "programy/podkatalog/gleboki.cmd", "programy/.ukryty.bat", "programy/notatki.txt"})
        std::ofstream{made / one} << "#!/bin/sh\n";

    for (const char* one : {"programy/edytor.bat", "programy/podkatalog/gleboki.cmd", "programy/.ukryty.bat"})
        stdfs::permissions(made / one, stdfs::perms::owner_all, stdfs::perm_options::add);

#ifdef _WIN32
    // Windows hides by an attribute, not by the dot.
    talcite::fs::Attributes veiled = talcite::fs::attributes(made / "programy" / ".ukryty.bat").get();

    veiled.hidden = true;

    talcite::fs::attributes(made / "programy" / ".ukryty.bat", veiled).get();
#endif

    return made;
}

// The tree window choosing a program, when it is on top.
twa::ui::TreeDialog* program_tree(twa::ui::Panels& one) {
    auto* made = dynamic_cast<twa::ui::TreeDialog*>(one.modals()->current());

    return made != nullptr && made->view()->filing() ? made : nullptr;
}

}

// Browse... beside the field of a program chooses it in a tree that shows programs as leaves under
// the subfolders, and only programs: it starts on the program typed, Up and Down walk folders and
// programs alike, Enter on a folder goes into it and on a program takes it, and the field has the
// program's path; Choose does what Enter does. The static figure keeps them under their folder.
// With the field empty the tree starts in the folder programs are installed in, and a name from
// PATH starts it on that program.
TRIAL("Open with: Browse… chooses a program in a tree of folders and programs") {
    twa::Settings settings{nooked("twa-przegladaj-program-ustawienia") / "settings.json"};

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-przegladaj-program");
    const stdfs::path base = programmed("twa-przegladaj-program-programy");
    const stdfs::path folder = base / "programy";
    const auto fake = std::make_shared<Fake>();

    fake->listed = {{"Notatnik", "notatnik", true, false}};

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    opened(loop, one, where);

    aimed(one, "plik.xyz");

    const auto browsed = [&one, &loop](const std::string& typed) {
        OUGHT(pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true}));
        OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));

        if (one.modals()->current() == nullptr) return;

        if (talcite::ui::Field* field = field_under(*one.modals()->current())) field->text(typed);

        if (talcite::ui::Button* browse = button_in(*one.modals()->current(), "Browse…")) browse->pick();

        // The tree knows the folder it starts in before its programs are read.
        OUGHT(awaited(loop, [&one] { return program_tree(one) != nullptr; }));
        OUGHT(program_tree(one) != nullptr && !program_tree(one)->view()->shown().empty());
    };

    browsed(talcite::fs::to_string(folder / "edytor.bat"));

    twa::ui::TreeDialog* tree = program_tree(one);

    if (tree == nullptr) return;

    OUGHT(awaited(loop, [tree, &folder] { return tree->view()->file() == std::optional<stdfs::path>{folder / "edytor.bat"}; }));

    talcite::Snapshot shown = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(shown, "Choose a program"));
    OUGHT(anywhere(shown, "─podkatalog"));
    OUGHT(anywhere(shown, "└ edytor.bat"));
    OUGHT(!anywhere(shown, "notatki.txt"));
    OUGHT(!anywhere(shown, ".ukryty.bat"));

    // The static figure keeps the programs under their folder.
    OUGHT(pressed(one, talcite::ui::Code::f4));
    OUGHT(!tree->view()->dynamic());
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "└ edytor.bat"));
    SAME(tree->view()->file(), std::optional<stdfs::path>{folder / "edytor.bat"});
    OUGHT(pressed(one, talcite::ui::Code::f4));
    OUGHT(tree->view()->dynamic());

    // Up to the subfolder, Choose goes into it and onto its program, Enter takes it.
    OUGHT(pressed(one, talcite::ui::Code::up));
    SAME(tree->view()->selected(), folder / "podkatalog");
    OUGHT(!tree->view()->file().has_value());

    if (talcite::ui::Button* pick = button_in(*tree, "Choose")) pick->pick();

    OUGHT(program_tree(one) == tree);
    OUGHT(awaited(loop, [tree, &folder] { return tree->view()->file() == std::optional<stdfs::path>{folder / "podkatalog" / "gleboki.cmd"}; }));
    OUGHT(pressed(one, talcite::ui::Code::enter));

    OUGHT(awaited(loop, [&one, &folder] {
        auto* window = dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current());
        talcite::ui::Field* field = window != nullptr ? field_under(*window) : nullptr;

        return field != nullptr && field->focused() && field->text() == talcite::fs::to_string(folder / "podkatalog" / "gleboki.cmd");
    }));

    // Open runs the file with it.
    if (talcite::ui::Button* open = button_in(*one.modals()->current(), "Open")) open->pick();

    OUGHT(awaited(loop, [&fake] { return !fake->asked.empty() && fake->asked.back().starts_with("by "); }));
    SAME(fake->asked.back(), "by " + talcite::fs::to_string(folder / "podkatalog" / "gleboki.cmd") + " plik.xyz");

    // An empty field starts in the folder of programs, Back closes with nothing chosen.
    browsed("");

    if (program_tree(one) == nullptr) return;

    SAME(program_tree(one)->view()->selected(), twa::ui::programs_folder());

    if (talcite::ui::Button* back = button_in(*program_tree(one), "Back")) back->pick();

    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));

    if (talcite::ui::Field* field = field_under(*one.modals()->current())) SAME(field->text(), std::string{});

    one.modals()->close();
    settled(loop);

    // A name from PATH starts the tree on that program.
#ifdef _WIN32
    const std::string named = "cmd";
#else
    const std::string named = "sh";
#endif

    browsed(named);

    if (program_tree(one) != nullptr)
        OUGHT(awaited(loop, [&one, &named] { return program_tree(one)->view()->file() == std::optional<stdfs::path>{twa::ui::searched(named)}; }));

    one.modals()->close();
    settled(loop);
}

// The list of programs chosen for kinds of files: an extension keys it in lower case with its dot,
// the first entry for an extension counts, and an empty list is the built-in one again.
TRIAL("Programs: the list keys by the extension, and forgetting the last empties it") {
    twa::Settings settings{nooked("twa-programy-lista") / "settings.json"};

    SAME(twa::extension_of(talcite::fs::from_string("Film.MKV")), std::string{".mkv"});
    SAME(twa::extension_of(talcite::fs::from_string("bez")), std::string{});

    twa::remember_program(settings, twa::Program{".MKV", "vlc", "VLC", {}});
    twa::remember_program(settings, twa::Program{".srt", {}, {}, "/usr/bin/edytor"});
    twa::remember_program(settings, twa::Program{".mkv", "mpv", "mpv", {}});

    const std::vector<twa::Program> all = twa::programs(settings);

    SAME(all.size(), std::size_t{2});

    if (all.size() == 2) {
        SAME(all[0], (twa::Program{".mkv", "mpv", "mpv", {}}));
        SAME(all[1], (twa::Program{".srt", {}, {}, "/usr/bin/edytor"}));
    }

    OUGHT(twa::program_for(settings, talcite::fs::from_string("x.Mkv")).has_value());
    OUGHT(!twa::program_for(settings, talcite::fs::from_string("x.avi")).has_value());

    twa::forget_program(settings, ".mkv");
    twa::forget_program(settings, ".srt");

    OUGHT(twa::programs(settings).empty());
    OUGHT(!settings.changed("programs"));

    // Written by hand: of two entries for one extension the first counts, one without a program
    // does not count.
    using Listed = std::vector<std::map<std::string, std::string>>;

    settings.set("programs", Listed{{{"extension", ".avi"}, {"program", "pierwszy"}},
                                    {{"extension", ".AVI"}, {"program", "drugi"}},
                                    {{"extension", ".txt"}}});

    const std::vector<twa::Program> hand = twa::programs(settings);

    SAME(hand.size(), std::size_t{1});

    if (!hand.empty()) SAME(hand.front().program, std::string{"pierwszy"});
}

// Ticking "Always open .xyz files with this program" keeps the program picked for the kind and
// saves it: Enter then opens such a file with it, while Open with... still lists every program.
TRIAL("Open with: always opening a kind with the program picked, which Enter then follows") {
    const stdfs::path file = nooked("twa-programy-zawsze-ustawienia") / "settings.json";

    twa::Settings settings{file};

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-programy-zawsze");
    const auto fake = std::make_shared<Fake>();

    fake->listed = {{"Notatnik", "notatnik", true, false}, {"Edytor", "edytor", false, false}};

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    opened(loop, one, where);

    aimed(one, "plik.xyz");

    OUGHT(pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true}));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Always open .xyz files with this program"));

    talcite::ui::Tick* tick = always_tick(*one.modals()->current());

    OUGHT(tick != nullptr && !tick->ticked());

    if (tick == nullptr) return;

    tick->ticked(true);

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&fake] { return fake->asked.back() == "with edytor plik.xyz"; }));

    const std::vector<twa::Program> kept = twa::programs(settings);

    SAME(kept.size(), std::size_t{1});

    if (!kept.empty()) SAME(kept.front(), (twa::Program{".xyz", "edytor", "Edytor", {}}));

    OUGHT(awaited(loop, [&file] { return stdfs::exists(file); }));

    fake->asked.clear();

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&fake] { return !fake->asked.empty() && fake->asked.back() == "with edytor plik.xyz"; }));
    OUGHT(std::find(fake->asked.begin(), fake->asked.end(), "open plik.xyz") == fake->asked.end());

    OUGHT(pressed(one, talcite::ui::Code::enter, talcite::ui::Mods{.shift = true}));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Notatnik"));
}

// A program chosen for the kind that is gone (the system lists it no longer, or the name is found
// nowhere) opens Open with... with the sentence why and the tick on, and nothing opens meanwhile;
// a named program that stands opens the file through the desktop.
TRIAL("Opening: a chosen program that is gone opens Open with… and says so") {
    twa::Settings settings{nooked("twa-programy-brak-ustawienia") / "settings.json"};

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-programy-brak");
    const auto fake = std::make_shared<Fake>();

    fake->listed = {{"Notatnik", "notatnik", true, false}};
    fake->runs = talcite::Runnable::window;

    twa::remember_program(settings, twa::Program{".xyz", "znikniety", "Zniknięty", {}});

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    opened(loop, one, where);

    aimed(one, "plik.xyz");

    const auto asked_again = [&]() {
        OUGHT(pressed(one, talcite::ui::Code::enter));
        OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));

        talcite::ui::Tick* tick = always_tick(*one.modals()->current());

        OUGHT(tick != nullptr && tick->ticked());
        OUGHT(std::none_of(fake->asked.begin(), fake->asked.end(), [](const std::string& each) { return each.starts_with("open ") || each.starts_with("with "); }));
    };

    asked_again();

    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "The program chosen for .xyz files (Zniknięty) is gone"));

    one.modals()->close();
    settled(loop);

    twa::remember_program(settings, twa::Program{".xyz", {}, {}, "nie-ma-takiego-programu-twa"});
    fake->asked.clear();

    asked_again();

    one.modals()->close();
    settled(loop);

    const stdfs::path program = where / "program";

    std::ofstream{program} << "#!/bin/sh\n";

    twa::remember_program(settings, twa::Program{".xyz", {}, {}, talcite::fs::to_string(program)});
    fake->asked.clear();

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&fake, &program] { return !fake->asked.empty() && fake->asked.back() == "by " + talcite::fs::to_string(program) + " plik.xyz"; }));
}

// Info beside the panel has Open and Open with… for the file under the cursor: a click on Open
// opens it as Enter does, following the program chosen for its kind, and Open with… from the keys
// asks for the list; a folder has neither.
TRIAL("Opening: Open and Open with… from Info, by a click and by the keys") {
    twa::Settings settings{nooked("twa-otwieranie-info-ustawienia") / "settings.json"};

    talcite::Loop loop;

    const stdfs::path where = grounded("twa-otwieranie-info");
    const auto fake = std::make_shared<Fake>();

    fake->listed = {{"Notatnik", "notatnik", true, false}};

    twa::ui::Panels one{settings, {}, {}, {}, {}, talcite::Seam<talcite::Desktop>{fake}};

    opened(loop, one, where);

    aimed(one, "plik.xyz");

    one.look(1, twa::ui::Look::info);

    OUGHT(awaited(loop, [&one] { return !one.info()->reading() && one.info()->text().find("[Open]") != std::string::npos; }));

    // The spot of Open on the screen.
    const auto spot = [&one]() {
        const talcite::Snapshot shown = one.render({{0, 0}, {100, 30}});

        for (int y = 0; y < shown.size().high; ++y) {
            const std::string line = read(shown, y);
            const std::size_t at = line.find("[Open]");

            if (at != std::string::npos) return std::optional<talcite::ui::Spot>{talcite::ui::Spot{talcite::width(line.substr(0, at)) + 1, y}};
        }

        return std::optional<talcite::ui::Spot>{};
    };

    const std::optional<talcite::ui::Spot> open = spot();

    OUGHT(open.has_value());

    if (!open) return;

    talcite::ui::ClickEvent click{*open, talcite::ui::Mouse::left};

    (void)one.dispatch(click);

    OUGHT(awaited(loop, [&fake] { return fake->asked.size() == 2; }));
    SAME(fake->asked, (std::vector<std::string>{"runnable plik.xyz", "open plik.xyz"}));

    // With a program chosen for the kind, Open follows it.
    twa::remember_program(settings, twa::Program{".xyz", "notatnik", "Notatnik", {}});
    fake->asked.clear();

    (void)one.dispatch(click);

    OUGHT(awaited(loop, [&fake] { return !fake->asked.empty() && fake->asked.back() == "with notatnik plik.xyz"; }));

    // Open with… from the keys: the click left the choice on Open, the button before it.
    one.info()->enter();

    OUGHT(pressed(one, talcite::ui::Code::down));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::OpenWithDialog*>(one.modals()->current()) != nullptr; }));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Notatnik"));

    one.modals()->close();
    settled(loop);

    // A folder.
    one.left()->table()->focus();

    aimed(one, "podkatalog");

    OUGHT(awaited(loop, [&one] { return !one.info()->reading() && one.info()->text().find("podkatalog") != std::string::npos; }));
    OUGHT(one.info()->text().find("[Open]") == std::string::npos);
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

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "no graphical session"));

    OUGHT(pressed(one, U'v'));

    SAME(viewed, std::vector<stdfs::path>{where / "plik.xyz"});
    OUGHT(one.modals()->current() == nullptr);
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

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&script] { return !script.empty(); }));

    SAME(fake->asked.back(), std::string{"command vim.desktop plik.xyz"});

#ifdef _WIN32
    OUGHT(script.find("\"vim\" ") != std::string::npos);
#else
    OUGHT(script.find("vim ") != std::string::npos);
#endif
}

// Each shell gets the words in its own quotes, so a name with spaces, quotes, a dollar or a percent
// sign reaches the program as it is.
TRIAL("Shells: a program and its arguments are quoted the way each shell reads them") {
    const talcite::Command one{talcite::fs::from_string("/opt/mój program"), {"a'b", "$x", "100%", "plain-name.txt", "c\\d"}, {}, {}, true, false};

    SAME(twa::ui::invoked(twa::ui::Dialect::bash, one), std::string{"'/opt/mój program' 'a'\\''b' '$x' 100% plain-name.txt 'c\\d'"});
    SAME(twa::ui::invoked(twa::ui::Dialect::zsh, one), std::string{"'/opt/mój program' 'a'\\''b' '$x' 100% plain-name.txt 'c\\d'"});
    SAME(twa::ui::invoked(twa::ui::Dialect::fish, one), std::string{"'/opt/mój program' 'a\\'b' '$x' 100% plain-name.txt 'c\\\\d'"});
    SAME(twa::ui::invoked(twa::ui::Dialect::powershell, one), std::string{"& '/opt/mój program' 'a''b' '$x' '100%' 'plain-name.txt' 'c\\d'"});
    SAME(twa::ui::invoked(twa::ui::Dialect::cmd, one), std::string{"\"/opt/mój program\" \"a'b\" \"$x\" \"100\"^%\"\" \"plain-name.txt\" \"c\\d\""});

    const talcite::Command quote{"C:\\x\\run.ps1", {"it\xE2\x80\x99s"}, {}, {}, true, false};

    SAME(twa::ui::invoked(twa::ui::Dialect::powershell, quote), std::string{"& 'C:\\x\\run.ps1' 'it\xE2\x80\x99\xE2\x80\x99s'"});
    SAME(twa::ui::invoked(twa::ui::Dialect::cmd, quote), std::string{"\"powershell\" \"-File\" \"C:\\x\\run.ps1\" \"it\xE2\x80\x99s\""});

    OUGHT(twa::ui::invokable(one));
    OUGHT(!twa::ui::invokable(talcite::Command{"/a\nb", {}, {}, {}, true, false}));
    OUGHT(!twa::ui::invokable(talcite::Command{"/a", {"x\ry"}, {}, {}, true, false}));
}
