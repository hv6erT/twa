#include "twa/handbook.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "twa/codecs.hpp"
#include "twa/lang.hpp"
#include "twa/panels.hpp"
#include "twa/paths.hpp"
#include "twa/settings.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

namespace {

namespace stdfs = std::filesystem;

using talcite::Snapshot;
using talcite::fs::Entry;
using talcite::fs::Kind;
using twa::Handbook;
using twa::Scene;

// A folder with one file and one subfolder, fresh on every call.
stdfs::path nook() {
    const stdfs::path made = nooked("twa-podrecznik");

    stdfs::create_directories(made / "sub");

    std::ofstream{made / "plik.txt"} << "abc";

    return made;
}

// Turns the loop until the panel stands in `until` and has read its entries (in a library also its
// shelf items).
bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty() && !one.shelving(); });
}

// The handbook at the path the screen asks for, in the substituted settings folder.
void booked(const std::string& json) {
    std::error_code why;

    stdfs::create_directories(twa::paths::user(), why);

    std::ofstream{Handbook::where(), std::ios::binary} << json;
}

// Removes the handbook file, if there is one.
void unbooked() {
    std::error_code why;

    stdfs::remove(Handbook::where(), why);
}

// The output of a command: the panels do not show it themselves (the viewer is a separate screen);
// they raise `OutputEvent` with a title and bytes. We listen the way `Program` does.
struct Shown {
    std::string title;
    std::string text;
};

// Every output the panels raise, collected for as long as the listener lives.
struct Listened {
    std::vector<Shown> shown;
    talcite::ui::Hook hook;

    // Starts collecting the outputs of the panels.
    explicit Listened(twa::ui::Panels& one) {
        hook = one.on<twa::ui::OutputEvent>([this](twa::ui::OutputEvent& what) {
            shown.push_back(Shown{what.title(), talcite::text(what.what())});

            return true;
        });
    }

    Listened(const Listened&) = delete;
    Listened& operator=(const Listened&) = delete;
    Listened(Listened&&) = delete;
    Listened& operator=(Listened&&) = delete;
};

// The command runs in the background and its output comes back through the loop, so we turn it
// until the output arrives.
bool outputted(talcite::Loop& loop, const std::vector<Shown>& got) {
    return awaited(loop, [&got] { return !got.empty(); });
}

// F2, then waiting until the window stands.
bool menued(talcite::Loop& loop, twa::ui::Panels& one) {
    talcite::ui::KeyEvent menu{talcite::ui::Key{talcite::ui::Code::f2}};

    if (!one.dispatch(menu)) return false;

    return awaited(loop, [&one] { return one.modals()->current() != nullptr; });
}

// How many command scripts lie in the temporary folder. We count rather than ask "is there any",
// because an unfinished run of someone else may have left its own, and the trial must ask only
// about its own.
std::size_t scripted() {
    std::error_code why;

    std::size_t many = 0;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{stdfs::temp_directory_path(), why}) {
        const std::string name = talcite::fs::to_string(one.path().filename());

        if (name.starts_with("twa-") && (name.ends_with(".sh") || name.ends_with(".cmd"))) ++many;
    }

    return many;
}

// A panel entry with the given name, kind and run permission.
Entry made(const char* name, Kind kind = Kind::file, bool runnable = false) {
    Entry one;

    one.where = stdfs::path{name};
    one.kind = kind;
    one.rights = runnable ? stdfs::perms::owner_all : stdfs::perms::owner_read;

    return one;
}

// Quoting depends on the system's shell, so the trials check the content inside the quotes rather
// than the quotes themselves: apostrophes on POSIX, double quotes in cmd. This is our own function,
// not `twa::quoted`, so that the quoting trial has something to compare with and the other trials
// do not depend on what it checks.
std::string quoted(const std::string& said) {
#ifdef _WIN32
    return "\"" + said + "\"";
#else
    return "'" + said + "'";
#endif
}

constexpr std::string_view sample = R"({
  "commands": [
    {"key": "c", "text": "Compile", "when": "file *.c & !marked", "chosen": "file *.c",
     "run": ["cc -o {name} {file}"]},
    {"key": "t", "text": "Pack", "when": "marked", "run": ["tar cf {ask:Archive} {marked}"]},
    {"text": "Always", "run": ["echo always"]}
  ]
})";

// A handbook from a string, through the program's seam, as the program builds the user menu.
// Malformed text throws the adapter's `Refused` here before `Handbook` sees anything; a wrong shape
// throws in `Handbook`.
Handbook handbooked(std::string_view text) {
    return Handbook{twa::codecs::json().decoded(talcite::bytes(text))};
}

}

TRIAL("Handbook: the file reads into commands with a key, conditions and lines") {
    const Handbook one = handbooked(sample);

    SAME(one.commands().size(), std::size_t{3});
    SAME(one.commands()[0].key, std::string{"c"});
    SAME(one.commands()[0].text, std::string{"Compile"});
    SAME(one.commands()[0].when, std::string{"file *.c & !marked"});
    SAME(one.commands()[0].chosen, std::string{"file *.c"});
    SAME(one.commands()[0].run.size(), std::size_t{1});
    SAME(one.commands()[1].run[0], std::string{"tar cf {ask:Archive} {marked}"});
    OUGHT(one.commands()[2].key.empty());
    OUGHT(one.commands()[2].when.empty());

    // `view` is false by default, so the program gets the terminal, as in Midnight Commander; true
    // sends it to the viewer.
    OUGHT(!one.commands()[0].view);

    const Handbook viewing = handbooked(R"({"commands": [{"text": "x", "run": ["y"], "view": true}]})");

    OUGHT(viewing.commands()[0].view);
}

// A wrong shape tells about itself when read, not when used, and in English, like every error.
TRIAL("Handbook: a bad file throws when read") {
    THREW((void)handbooked("not json"));
    THREW((void)handbooked("[]"));
    THREW((void)handbooked(R"({"commands": 5})"));
    THREW((void)handbooked(R"({"commands": [{"run": ["x"]}]})"));
    THREW((void)handbooked(R"({"commands": [{"text": "x"}]})"));
    THREW((void)handbooked(R"({"commands": [{"text": "x", "run": []}]})"));
    THREW((void)handbooked(R"({"commands": [{"text": "x", "run": "one line"}]})"));
    THREW((void)handbooked(R"({"commands": [{"text": 7, "run": ["x"]}]})"));
    THREW((void)handbooked(R"({"commands": [{"text": "x", "run": ["y"], "view": "yes"}]})"));

    const Handbook none = handbooked(R"({"commands": []})");

    OUGHT(none.commands().empty());
}

TRIAL("Handbook: conditions file, folder, kind, marked and empty") {
    const Entry source = made("main.c");
    const Entry folder = made("src", Kind::folder);
    const Entry tool = made("run.sh", Kind::file, true);

    Scene scene;

    scene.entry = &source;
    scene.where = stdfs::path{"/home/one/project"};

    OUGHT(twa::fits("", scene));
    OUGHT(twa::fits("file *.c", scene));
    OUGHT(!twa::fits("file *.h", scene));
    OUGHT(twa::fits("file ma??.c", scene));
    OUGHT(twa::fits("folder */project", scene));
    OUGHT(!twa::fits("folder */other", scene));
    OUGHT(twa::fits("kind file", scene));
    OUGHT(!twa::fits("kind folder", scene));
    OUGHT(!twa::fits("kind exec", scene));
    OUGHT(!twa::fits("marked", scene));

    scene.entry = &folder;

    OUGHT(twa::fits("kind folder", scene));
    OUGHT(!twa::fits("kind file", scene));

    scene.entry = &tool;

    OUGHT(twa::fits("kind exec", scene));
    OUGHT(twa::fits("kind file", scene));

    scene.marked.push_back(&source);

    OUGHT(twa::fits("marked", scene));

    scene.entry = nullptr;

    OUGHT(!twa::fits("file *", scene));
    OUGHT(!twa::fits("kind file", scene));
}

// Conjunctions go from the left, without precedence; a separate and an attached ! mean the same.
TRIAL("Handbook: conjunctions go from the left, negation works separate and attached") {
    const Entry source = made("main.c");

    Scene scene;

    scene.entry = &source;

    OUGHT(twa::fits("file *.c & !marked", scene));
    OUGHT(twa::fits("file *.c & ! marked", scene));
    OUGHT(!twa::fits("file *.c & marked", scene));
    OUGHT(twa::fits("file *.h | file *.c", scene));
    OUGHT(twa::fits("!!file *.c", scene));

    // "a | b & c" is "(a | b) & c": true | true & false = false.
    OUGHT(!twa::fits("file *.c | file *.c & marked", scene));

    // "a & b | c" is "(a & b) | c": true & false | true = true.
    OUGHT(twa::fits("file *.c & marked | file *.c", scene));
}

TRIAL("Handbook: the other prefix asks about the other panel") {
    const Entry mine = made("a.txt");
    const Entry theirs = made("b.log");

    Scene scene;

    scene.entry = &mine;
    scene.other = &theirs;
    scene.where = stdfs::path{"/left"};
    scene.other_where = stdfs::path{"/right"};
    scene.other_marked.push_back(&theirs);

    OUGHT(twa::fits("file *.txt", scene));
    OUGHT(twa::fits("other.file *.log", scene));
    OUGHT(!twa::fits("other.file *.txt", scene));
    OUGHT(twa::fits("other.folder /right", scene));
    OUGHT(twa::fits("other.marked & !marked", scene));
    OUGHT(twa::fits("other.kind file", scene));
}

TRIAL("Handbook: a bad condition throws instead of staying silent") {
    Scene scene;

    THREW((void)twa::fits("nonsense", scene));
    THREW((void)twa::fits("file", scene));
    THREW((void)twa::fits("kind rock", scene));
    THREW((void)twa::fits("marked &", scene));
    THREW((void)twa::fits("marked marked", scene));
    THREW((void)twa::fits("!", scene));
    THREW((void)twa::fits("other.nonsense", scene));
}

// One word for the shell: a closing character inside must not close it. On POSIX an apostrophe
// comes out as '\'', in cmd a double quote as "".
TRIAL("Handbook: quoted makes one shell word out of a string") {
    SAME(twa::quoted("plain"), quoted("plain"));
    SAME(twa::quoted("with space"), quoted("with space"));
    SAME(twa::quoted(""), quoted(""));
    SAME(twa::quoted("a*b?"), quoted("a*b?"));

#ifdef _WIN32
    SAME(twa::quoted("say \"hi\""), std::string{"\"say \"\"hi\"\"\""});
    SAME(twa::quoted("it's"), std::string{"\"it's\""});
    SAME(twa::quoted("100% %PATH%"), std::string{"\"100%% %%PATH%%\""});
#else
    SAME(twa::quoted("it's"), std::string{"'it'\\''s'"});
    SAME(twa::quoted("say \"hi\""), std::string{"'say \"hi\"'"});
#endif
}

TRIAL("Handbook: macros substitute quoted names") {
    const Entry source = made("my file.c");
    const Entry second = made("two.c");

    Scene scene;

    scene.entry = &source;
    scene.where = stdfs::path{"/home/one"};

    const twa::Answers nobody;

    SAME(twa::expanded("cc {file}", scene, nobody), "cc " + quoted("my file.c"));
    SAME(twa::expanded("{name}|{ext}", scene, nobody), quoted("my file") + "|" + quoted(".c"));
    SAME(twa::expanded("cd {folder}", scene, nobody), "cd " + quoted("/home/one"));
    SAME(twa::expanded("{chosen}", scene, nobody), quoted("my file.c"));
    SAME(twa::expanded("[{marked}]", scene, nobody), std::string{"[]"});
    SAME(twa::expanded("{{literal}}", scene, nobody), std::string{"{literal}"});
    SAME(twa::expanded("plain text", scene, nobody), std::string{"plain text"});

    scene.marked.push_back(&source);
    scene.marked.push_back(&second);

    SAME(twa::expanded("{marked}", scene, nobody), quoted("my file.c") + " " + quoted("two.c"));
    SAME(twa::expanded("{chosen}", scene, nobody), quoted("my file.c") + " " + quoted("two.c"));

    scene.other = &second;

    SAME(twa::expanded("{other.file}", scene, nobody), quoted("two.c"));

    scene.entry = nullptr;

    SAME(twa::expanded("{file}", scene, nobody), quoted(""));
}

// {ask:...} takes a ready answer: the caller asks the questions before substituting, and
// `questions` says which: in order, each once, without double braces. A macro without an answer
// throws, like an unclosed macro when gathering questions.
TRIAL("Handbook: questions gathers the questions, ask takes a ready answer, without one it throws") {
    Scene scene;

    const std::vector<std::string> asked =
        twa::questions("tar cf {ask:Archive name} {{ask:Not}} {ask:Where} {ask:Archive name} {{{ask:Inner}}}");

    SAME(asked.size(), std::size_t{3});
    SAME(asked[0], std::string{"Archive name"});
    SAME(asked[1], std::string{"Where"});
    SAME(asked[2], std::string{"Inner"});
    OUGHT(twa::questions("plain {file}").empty());

    THREW((void)twa::questions("{ask:What"));

    SAME(twa::expanded("tar cf {ask:Archive name} x", scene, twa::Answers{{"Archive name", "answer"}}),
         "tar cf " + quoted("answer") + " x");

    THREW((void)twa::expanded("rm {ask:What}", scene, twa::Answers{}));
}

TRIAL("Handbook: an unknown macro and an unclosed brace throw") {
    Scene scene;

    THREW((void)twa::expanded("{nonsense}", scene, twa::Answers{}));
    THREW((void)twa::expanded("{file", scene, twa::Answers{}));
    THREW((void)twa::expanded("{other.nonsense}", scene, twa::Answers{}));
}

// `shown` filters by `when`; `preferred` picks the first with a matching `chosen`, and without such
// the first shown. Empty gives nothing.
TRIAL("Handbook: shown filters by condition, preferred points to the default") {
    const Handbook one = handbooked(sample);
    const Entry source = made("main.c");
    const Entry text = made("notes.txt");

    Scene scene;

    scene.entry = &source;

    std::vector<const Handbook::Command*> these = one.shown(scene);

    SAME(these.size(), std::size_t{2});
    SAME(these[0]->text, std::string{"Compile"});
    SAME(these[1]->text, std::string{"Always"});
    SAME(one.preferred(scene)->text, std::string{"Compile"});

    scene.entry = &text;

    these = one.shown(scene);

    SAME(these.size(), std::size_t{1});
    SAME(these[0]->text, std::string{"Always"});
    SAME(one.preferred(scene)->text, std::string{"Always"});

    scene.marked.push_back(&text);

    these = one.shown(scene);

    SAME(these.size(), std::size_t{2});
    SAME(these[0]->text, std::string{"Pack"});
    SAME(one.preferred(scene)->text, std::string{"Pack"});

    const Handbook none = handbooked(R"({"commands": []})");

    OUGHT(none.shown(scene).empty());
    OUGHT(none.preferred(scene) == nullptr);

    // `chosen` points to the default also when it does not stand first, and only when its condition
    // passes.
    const Handbook later = handbooked(R"({"commands": [
        {"text": "First", "run": ["x"]},
        {"text": "Second", "chosen": "file *.c", "run": ["x"]},
        {"text": "Third", "chosen": "file *.txt", "run": ["x"]}
    ]})");

    scene.entry = &source;

    SAME(later.preferred(scene)->text, std::string{"Second"});

    scene.entry = &text;

    SAME(later.preferred(scene)->text, std::string{"Third"});

    scene.entry = nullptr;

    SAME(later.preferred(scene)->text, std::string{"First"});
}

TRIAL("Handbook: the file lies beside the settings under its own name") {
    SAME(Handbook::where().filename(), stdfs::path{"handbook.json"});
}

// Without a file F2 says what is missing and where, in English in the part the path carries.
TRIAL("Screen: F2 without a handbook shows a message with the path") {
    twa::Settings settings;

    unbooked();

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    Listened heard{one};

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(menued(loop, one));

    const Snapshot made = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(made, "Cannot read the user menu"));
    OUGHT(anywhere(made, "handbook.json"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    OUGHT(one.dispatch(escape));
    OUGHT(one.modals()->current() == nullptr);
}

TRIAL("Screen: a broken handbook says what is wrong with it") {
    twa::Settings settings;

    booked(R"({"commands": [{"text": "x"}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    Listened heard{one};

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(menued(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "has no 'run' list"));

    unbooked();
}

// The window shows only the commands that fit the scene, with the key before the text, and stands
// on the default one.
TRIAL("Screen: F2 opens the list of commands that fit the scene and stands on the default") {
    twa::Settings settings;

    booked(R"({"commands": [
        {"key": "a", "text": "Always", "run": ["echo always"]},
        {"key": "p", "text": "Pack marked", "when": "marked", "run": ["echo pack"]},
        {"key": "s", "text": "Show text", "when": "file *.txt", "chosen": "file *.txt",
         "run": ["echo show"], "view": true},
        {"key": "o", "text": "Other in sub", "when": "other.folder */sub & !folder */sub",
         "run": ["echo other"]}
    ]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    Listened heard{one};

    const stdfs::path where = nook();

    // The left panel in the folder, the right one in its subfolder: the scene has two sides and the
    // trial asks about both.
    one.visit(one.left(), where);
    one.visit(one.right(), where / "sub");

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(turned(loop, *one.right(), where / "sub"));

    (void)one.render({{0, 0}, {80, 24}});

    // Row 2 is plik.txt (after .. and sub).
    one.left()->table()->which(2);

    OUGHT(menued(loop, one));

    const Snapshot made = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(made, "User menu"));
    OUGHT(anywhere(made, "a  Always"));
    OUGHT(anywhere(made, "s  Show text"));
    OUGHT(anywhere(made, "o  Other in sub"));
    OUGHT(!anywhere(made, "Pack marked"));

    // Esc closes and gives the focus back to the table.
    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    OUGHT(one.dispatch(escape));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(one.left()->table()->focused());

    // The default stands second in the window, and Enter runs exactly that one, so the window
    // really stood on it and not on the first one at hand.
    OUGHT(menued(loop, one));

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(one.dispatch(enter));
    OUGHT(outputted(loop, heard.shown));
    OUGHT(heard.shown.front().text.find("show") != std::string::npos);
    OUGHT(heard.shown.front().text.find("always") == std::string::npos);

    unbooked();
}

TRIAL("Screen: when nothing fits, F2 says so in a window") {
    twa::Settings settings;

    booked(R"({"commands": [{"text": "Only marked", "when": "marked", "run": ["echo x"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    Listened heard{one};

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(menued(loop, one));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "No command fits here"));

    unbooked();
}

// A letter picks at once; the command runs in the background, and its output (with the file name
// substituted for {file}, and the exit code when it was not zero) goes to the viewer under the
// command's title.
TRIAL("Screen: a letter runs the command, and the output with the exit code goes to the viewer") {
    twa::Settings settings;

    booked(R"({"commands": [
        {"key": "e", "text": "Echo file", "view": true,
         "run": ["echo hello {file}", "echo oops 1>&2", "exit 3"]}
    ]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    Listened heard{one};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    one.left()->table()->which(2);

    const std::size_t before = scripted();

    OUGHT(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'e');

    OUGHT(one.dispatch(letter));
    OUGHT(one.modals()->current() == nullptr);

    OUGHT(outputted(loop, heard.shown));

    const std::string& made = heard.shown.front().text;

    SAME(heard.shown.front().title, std::string{"Echo file"});
    OUGHT(made.find("hello") != std::string::npos);
    OUGHT(made.find("plik.txt") != std::string::npos);

    // The error stream goes along with the output, as on a terminal screen.
    OUGHT(made.find("oops") != std::string::npos);
    OUGHT(made.find("Exit code: 3") != std::string::npos);

    // The temporary script disappears after the run.
    OUGHT(awaited(loop, [before] { return scripted() == before; }));

    unbooked();
}

// Enter on an item does the same as a letter, and {ask:...} first asks in a window; only the answer
// goes into the script.
TRIAL("Screen: Enter runs the current command, and ask asks in a window before the run") {
    twa::Settings settings;

    booked(R"({"commands": [
        {"key": "g", "text": "Greet", "view": true,
         "run": ["echo got {ask:Whom}", "echo again {ask:Whom}"]}
    ]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    Listened heard{one};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(menued(loop, one));

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(one.dispatch(enter));

    // The question window, titled Parameter, with the text from the macro.
    OUGHT(one.modals()->current() != nullptr);

    Snapshot made = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(made, "Parameter"));
    OUGHT(anywhere(made, "Whom"));

    for (const char32_t sign : std::u32string{U"you"}) {
        talcite::ui::KeyEvent typed = keyed(sign);

        OUGHT(one.dispatch(typed));
    }

    // The same question in two lines is asked once: after Enter there is no second window.
    OUGHT(one.dispatch(enter));
    OUGHT(one.modals()->current() == nullptr);

    OUGHT(outputted(loop, heard.shown));

    const std::string& got = heard.shown.front().text;

    OUGHT(got.find("got") != std::string::npos);
    OUGHT(got.find("again") != std::string::npos);
    OUGHT(got.find("you") != std::string::npos);
    OUGHT(got.find("Exit code") == std::string::npos);

    unbooked();
}

// A cancelled question cancels the command: nothing runs, the panels stay.
TRIAL("Screen: Esc in a question cancels the command") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "g", "text": "Greet", "run": ["echo {ask:Whom}"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    Listened heard{one};

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'g');

    OUGHT(one.dispatch(letter));
    OUGHT(one.modals()->current() != nullptr);

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    OUGHT(one.dispatch(escape));
    OUGHT(one.modals()->current() == nullptr);

    settled(loop);

    OUGHT(heard.shown.empty());
    OUGHT(one.left()->table()->focused());

    unbooked();
}

TRIAL("Screen: User menu from the Command menu opens the same window as F2") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "a", "text": "Always", "run": ["echo x"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    Listened heard{one};

    (void)one.render({{0, 0}, {80, 24}});

    auto* user =
        dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[0].get());

    OUGHT(user != nullptr);

    user->pick();

    OUGHT(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "a  Always"));

    unbooked();
}

// When nobody takes `HandEvent`, a terminal command ends with an error window (it does not fall
// back to the viewer quietly), and the script, already written by the pool, disappears.
TRIAL("Screen: HandEvent without a listener says in a window there is no terminal, and cleans up the script") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "a", "text": "Always", "run": ["echo x"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    Listened heard{one};

    (void)one.render({{0, 0}, {80, 24}});

    const std::size_t before = scripted();

    OUGHT(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'a');

    OUGHT(one.dispatch(letter));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "no terminal"); }));
    OUGHT(awaited(loop, [before] { return scripted() == before; }));
    OUGHT(heard.shown.empty());

    unbooked();
}

// The message about a missing terminal is the program's own, in its language, as for the command
// line: the user menu hands its commands over the same way.
TRIAL("Screen: without a terminal the user menu says so in the program's language") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "a", "text": "Always", "run": ["echo x"]}]})");

    talcite::Loop loop;

    const Bundled polish{"pl-PL"};

    SAME(outcome(loop, twa::Lang::instance().read("pl-PL")), std::string{});

    {
        twa::ui::Panels one{settings};

        (void)one.render({{0, 0}, {80, 24}});

        OUGHT(menued(loop, one));

        talcite::ui::KeyEvent letter = keyed(U'a');

        OUGHT(one.dispatch(letter));
        OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "Ekran nie ma terminala"); }));
    }

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});

    unbooked();
}

// A command without `view` goes to handing over the terminal: the same script as for the viewer,
// with a pause at the end, in the active panel's folder; the call lasts, and after it the script is
// gone.
TRIAL("Screen: a terminal command hands over a script with a pause in the panel's folder") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "e", "text": "Echo file", "run": ["echo hello {file}"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    Listened heard{one};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    one.left()->table()->which(2);

    std::vector<talcite::Command> handed;
    std::string script;
    bool existed = false;
    bool owned = false;

    // The fake reads the script while it still exists and leaves a new file in the folder, like a
    // program that did something: the panel must see it without a manual refresh.
    const talcite::ui::Hook heard_hand = one.on<twa::ui::HandEvent>([&handed, &script, &existed, &owned, where](twa::ui::HandEvent& hand) {
        const talcite::Command& what = hand.command();

        handed.push_back(what);

        const stdfs::path file{what.arguments.back()};

        existed = stdfs::exists(file);

#ifndef _WIN32
        // Only the owner reads the script: the permissions are set before the first byte, `Rewrite`
        // with `owner_all`.
        const stdfs::perms rights = stdfs::status(file).permissions();

        owned = (rights & (stdfs::perms::group_all | stdfs::perms::others_all)) == stdfs::perms::none;
#else
        owned = true;
#endif

        std::ifstream input{file, std::ios::binary};

        script.assign(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});

        std::ofstream{where / "nowy.txt"} << "made";

        return true;
    });

    const std::size_t before = scripted();

    OUGHT(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'e');

    OUGHT(one.dispatch(letter));

    // The pool writes the script; the terminal gets it after a turn of the loop, ready on disk.
    OUGHT(awaited(loop, [&handed] { return !handed.empty(); }));

    SAME(handed.size(), std::size_t{1});
    SAME(handed[0].where, where);
    // On Windows it is cmd.exe from the system folder, with its full path, not a bare "cmd" looked
    // up on PATH.
    OUGHT(handed[0].program == stdfs::path{"sh"} || handed[0].program.stem() == stdfs::path{"cmd"});
    OUGHT(existed);
    OUGHT(owned);
    OUGHT(script.find("echo hello " + quoted("plik.txt")) != std::string::npos);
    OUGHT(script.find("Press Enter to return") != std::string::npos);

    // The viewer did not start, there is no window, and the script disappeared after the run.
    OUGHT(heard.shown.empty());
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(awaited(loop, [before] { return scripted() == before; }));

    // The panel in the command's folder was read anew and sees the file the program left.
    OUGHT(awaited(loop, [&one] {
        for (const Entry& each : one.left()->entries())
            if (each.where.filename() == stdfs::path{"nowy.txt"}) return true;

        return false;
    }));

    unbooked();
}

// An exception from handing over (the program does not exist, the shell did not start) gives an
// error window and a cleaned-up script, not the end of the program.
TRIAL("Screen: a failed terminal handover says so in a window and cleans up the script") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "e", "text": "Echo", "run": ["echo x"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    Listened heard{one};

    (void)one.render({{0, 0}, {80, 24}});

    const talcite::ui::Hook heard_hand = one.on<twa::ui::HandEvent>([](twa::ui::HandEvent&) -> bool { throw std::runtime_error{"No shell today."}; });

    const std::size_t before = scripted();

    OUGHT(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'e');

    OUGHT(one.dispatch(letter));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "No shell today."); }));
    OUGHT(awaited(loop, [before] { return scripted() == before; }));

    unbooked();
}

// {ask} works before a terminal run too, and the answer goes into the script the same way. The loop
// is needed here, although the trial waits for nothing. After the run the screen rereads the panels
// standing in the command's folder; without a `Loop` the continuation of `visit` after `here()`
// runs on a pool thread, and there, on the empty path of a panel without a folder, it would open an
// error window in parallel with this trial's check of `opened()`. That is a race, not part of the
// mechanism.
TRIAL("Screen: ask before a terminal run") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "g", "text": "Greet", "run": ["echo {ask:Whom}"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    Listened heard{one};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    std::string script;

    const talcite::ui::Hook heard_hand = one.on<twa::ui::HandEvent>([&script](twa::ui::HandEvent& hand) {
        std::ifstream input{stdfs::path{hand.command().arguments.back()}, std::ios::binary};

        script.assign(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});

        return true;
    });

    OUGHT(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'g');

    OUGHT(one.dispatch(letter));
    OUGHT(one.modals()->current() != nullptr);
    OUGHT(script.empty());

    for (const char32_t sign : std::u32string{U"me"}) {
        talcite::ui::KeyEvent typed = keyed(sign);

        OUGHT(one.dispatch(typed));
    }

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(one.dispatch(enter));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(awaited(loop, [&script] { return !script.empty(); }));
    OUGHT(script.find("echo " + quoted("me")) != std::string::npos);

    unbooked();
}

// The questions come one after another, one window at a time, the next only after the previous one
// closes with an answer. Esc on the second cancels the whole command: nobody gets the terminal,
// there is no script, and a question shared by two lines is asked once.
TRIAL("Screen: two questions in turn, Esc on the second cancels the command") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "g", "text": "Greet", "run": ["echo {ask:Whom} {ask:How}", "echo {ask:Whom}"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    Listened heard{one};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    std::size_t handed = 0;

    const talcite::ui::Hook heard_hand = one.on<twa::ui::HandEvent>([&handed](twa::ui::HandEvent&) {
        ++handed;

        return true;
    });

    const std::size_t before = scripted();

    OUGHT(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'g');

    OUGHT(one.dispatch(letter));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Whom"));

    for (const char32_t sign : std::u32string{U"me"}) {
        talcite::ui::KeyEvent typed = keyed(sign);

        OUGHT(one.dispatch(typed));
    }

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(one.dispatch(enter));
    OUGHT(one.modals()->current() != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "How"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    OUGHT(one.dispatch(escape));
    OUGHT(one.modals()->current() == nullptr);

    settled(loop, 30);

    SAME(handed, std::size_t{0});
    SAME(scripted(), before);
    OUGHT(one.modals()->current() == nullptr);

    // An empty string is not an answer: Enter without text on the first question cancels too.
    OUGHT(menued(loop, one));
    OUGHT(one.dispatch(letter));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Whom"));
    OUGHT(one.dispatch(enter));
    OUGHT(one.modals()->current() == nullptr);

    settled(loop, 30);

    SAME(handed, std::size_t{0});
    SAME(scripted(), before);

    unbooked();
}

// Before anyone starts answering, a trial run with empty answers checks the other macros: a command
// with an unknown macro says so at once, without asking.
TRIAL("Screen: a broken macro beside a question tells at once, without asking") {
    twa::Settings settings;

    booked(R"({"commands": [{"key": "b", "text": "Broken", "run": ["echo {ask:Whom} {nonsense}"]}]})");

    talcite::Loop loop;

    twa::ui::Panels one{settings};
    Listened heard{one};

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(menued(loop, one));

    talcite::ui::KeyEvent letter = keyed(U'b');

    OUGHT(one.dispatch(letter));
    OUGHT(one.modals()->current() != nullptr);
    OUGHT(!anywhere(one.render({{0, 0}, {80, 24}}), "Whom"));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "nonsense"));

    unbooked();
}
