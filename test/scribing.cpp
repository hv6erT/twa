#include "twa/editscreen.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/clipboard.hpp"
#include "talcite/editor.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/keybar.hpp"
#include "talcite/keybaritem.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/message.hpp"
#include "talcite/shape.hpp"
#include "talcite/snapshot.hpp"
#include "talcite/tick.hpp"
#include "twa/event.hpp"
#include "talcite/frame.hpp"
#include "talcite/window.hpp"
#include "talcite/windows.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "twa/skins.hpp"
#include "twa/finddialog.hpp"
#include "twa/settings.hpp"

#include "proving.hpp"
#include "stage.hpp"
#include "strokes.hpp"

using talcite::Snapshot;
using twa::ui::EditScreen;

namespace {

// The bar's unfolded menu, or null: the bar tells which menu is current, and the menu whether it is
// unfolded.
talcite::ui::Menu* unfolded(const talcite::ui::Menubar& bar) {
    talcite::ui::Menu* one = bar.current();

    return one != nullptr && one->opened() ? one : nullptr;
}

namespace stdfs = std::filesystem;

// A folder with the file plik.txt holding `abc`, fresh on every call.
stdfs::path nook() {
    const stdfs::path made = nooked("twa-edytor");

    std::ofstream{made / "plik.txt"} << "abc";

    return made;
}

// The raw contents of a file.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    std::ostringstream held;

    held << input.rdbuf();

    return held.str();
}

// Turns the loop and paints until the draft stops waiting; the pool reads the file.
bool edited(talcite::Loop& loop, EditScreen& one) {
    return awaited(loop, [&one] {
        (void)one.render({{0, 0}, {80, 24}});

        return !one.draft()->awaiting();
    });
}

// Collects every node of type `T` in the tree under `under`, the node itself included.
template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* one = dynamic_cast<T*>(&under)) into.push_back(one);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered<T>(*under.children()[at], into);
}

// Every node of type `T` in the tree under `under`.
template <typename T>
std::vector<T*> all(talcite::ui::Node& under) {
    std::vector<T*> made;

    gathered<T>(under, made);

    return made;
}

// Counters of what the editor screen reported, listening to it the way `Program` does.
struct Heard {
    int done = 0;
    int stay = 0;
    std::vector<stdfs::path> saved;
    twa::ui::Hooks hooks;

    // Starts listening to the screen's done, stay and saved events.
    explicit Heard(EditScreen& one) {
        hooks.push_back(one.on<twa::ui::DoneEvent>([this](twa::ui::DoneEvent&) {
            ++done;

            return true;
        }));

        hooks.push_back(one.on<twa::ui::StayEvent>([this](twa::ui::StayEvent&) {
            ++stay;

            return true;
        }));

        hooks.push_back(one.on<twa::ui::SavedEvent>([this](twa::ui::SavedEvent& what) {
            saved.push_back(what.where());

            return true;
        }));
    }
};

}

// --- Opening, saving, leaving ---------------------------------------------------------------------

// `spelled` works out the menu hints from the key in the table of actions, the same key that works.
// The captions are exactly as in mcedit.
TRIAL("Editor: menu hints are the keys from the table of actions") {
    twa::Settings settings;

    EditScreen one{settings};

    std::vector<std::string> hints;

    for (const std::shared_ptr<talcite::ui::Menu>& menu : one.menubar()->menus())
        for (std::size_t at = 0; at < menu->children().many(); ++at)
            if (auto* item = dynamic_cast<talcite::ui::MenuItem*>(menu->children()[at].get()))
                hints.push_back(item->hint());

    same(hints, (std::vector<std::string>{"", "F2", "F10", "C-u", "M-r", "F3", "F5", "F6", "F8", "C-Ins", "S-Del",
                                          "S-Ins", "F7", "S-F7", "F4", "M-l", "", "", "", "", "", "", ""}));
}

// An action comes only for a key the text did not take, so a key never does two things: Help on a
// letter is refused and the letter is typed, Help on Tab, which the text leaves, opens Help and
// changes nothing in the text, and the built-in keys keep working.
TRIAL("Editor: a shortcut comes only for a key the text leaves, and a letter stays the text's") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    twa::Settings settings;

    settings.set("shortcuts", "editor", "help", std::string{"x"});

    {
        EditScreen one{settings};

        one.edit(where / "plik.txt");

        ought(edited(loop, one));

        typed(one, "x");

        ought(one.modals()->current() == nullptr);
        ought(one.draft()->editor()->dirty());
        same(one.draft()->editor()->cursor(), std::size_t{1});

        ought(pressed(one, talcite::ui::Code::f1));
        ought(dynamic_cast<twa::ui::Help*>(one.modals()->current()) != nullptr);
    }

    settings.set("shortcuts", "editor", "help", std::string{"Tab"});

    EditScreen one{settings};

    one.edit(where / "plik.txt");

    ought(edited(loop, one));
    ought(pressed(one, talcite::ui::Code::right));
    ought(pressed(one, talcite::ui::Code::tab));
    ought(dynamic_cast<twa::ui::Help*>(one.modals()->current()) != nullptr);
    same(one.draft()->editor()->cursor(), std::size_t{1});
    ought(!one.draft()->editor()->dirty());
}

TRIAL("Editor: edit reads the file in the background, F2 saves and sends SavedEvent, F10 sends DoneEvent") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    // The pool reads the file: until it arrives, the draft stands as a frame and holds the focus
    // itself, then the focus moves to the document.
    one.edit(where / "plik.txt");

    same(one.draft()->where(), where / "plik.txt");
    ought(one.draft()->awaiting());
    ought(one.draft()->focused());

    // Until the file has arrived, actions on the content do nothing: no search or jump window, and
    // no save starts.
    one.search(twa::ui::FindDialog::Mode::find);
    one.jump();
    one.save();

    ought(one.modals()->current() == nullptr);
    ought(!one.draft()->editor()->busy());

    // Row 0 is the editor's menu bar, with the status row below it.
    ought(read(one.render({{0, 0}, {80, 24}}), 0).find("File  Edit  Search") != std::string::npos);
    ought(read(one.render({{0, 0}, {80, 24}}), 1).starts_with("plik.txt   loading"));

    ought(edited(loop, one));
    ought(one.draft()->editor()->focused());

    Snapshot made = one.render({{0, 0}, {80, 24}});

    ought(read(made, 1).starts_with("plik.txt"));
    same(read(made, 2), std::string{"abc"});
    ought(read(made, 23).find("Save") != std::string::npos);

    // Actions on the content wait while there is no content; here it has arrived.
    typed(one, "X");
    ought(one.draft()->editor()->dirty());

    // F2 saves through the pool: meanwhile the editor is busy and dirty, and the status row speaks
    // of saving; the journal is cleaned once the save is fulfilled, when the file is on disk. Then,
    // and only then, the screen sends `SavedEvent` with the path.
    ought(pressed(one, talcite::ui::Code::f2));

    ought(one.draft()->editor()->busy());
    ought(one.draft()->editor()->dirty());
    ought(heard.saved.empty());
    ought(read(one.render({{0, 0}, {80, 24}}), 1).find("saving") != std::string::npos);

    // A second F2 meanwhile does not start a second save.
    ought(pressed(one, talcite::ui::Code::f2));

    same(one.draft()->where(), where / "plik.txt");

    ought(awaited(loop, [&heard] { return !heard.saved.empty(); }));
    ought(!one.draft()->editor()->dirty());
    ought(!one.draft()->editor()->busy());
    same(inside(where / "plik.txt"), std::string{"Xabc"});
    ought(!stdfs::exists(where / "plik.txt.new"));

    // The loop keeps turning, and there was one event: the second F2 did not start a second save.
    for (int turns = 0; turns < 20; ++turns) (void)loop.turn();

    same(heard.saved.size(), std::size_t{1});
    same(heard.saved[0], where / "plik.txt");

    // F10 without changes leaves without asking: the document is released, `DoneEvent` once.
    ought(pressed(one, talcite::ui::Code::f10));

    ought(one.modals()->current() == nullptr);
    ought(talcite::fs::to_string(one.draft()->where()).empty());
    same(heard.done, 1);
}

TRIAL("Editor: F10 with unsaved changes asks, No leaves, Yes saves and leaves, Esc stays") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    typed(one, "X");

    // Esc stays in the editor.
    ought(pressed(one, talcite::ui::Code::f10));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "File was modified"));

    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);
    same(one.draft()->where(), where / "plik.txt");
    same(heard.done, 0);

    // No leaves without saving.
    ought(pressed(one, talcite::ui::Code::f10));
    ought(pressed(one, U'N'));

    ought(talcite::fs::to_string(one.draft()->where()).empty());
    same(inside(where / "plik.txt"), std::string{"abc"});
    same(heard.done, 1);
    ought(heard.saved.empty());

    // Once more, this time Yes: it saves and leaves, but only once the save is fulfilled, so right
    // after Y the editor is still there, busy, and F10 meanwhile does nothing.
    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    typed(one, "X");

    ought(pressed(one, talcite::ui::Code::f10));
    ought(pressed(one, U'Y'));

    same(one.draft()->where(), where / "plik.txt");
    ought(one.draft()->editor()->busy());
    same(heard.done, 1);

    ought(pressed(one, talcite::ui::Code::f10));
    ought(one.modals()->current() == nullptr);

    ought(awaited(loop, [&one] { return talcite::fs::to_string(one.draft()->where()).empty(); }));
    same(inside(where / "plik.txt"), std::string{"Xabc"});
    same(heard.done, 2);
    same(heard.saved.size(), std::size_t{1});
}

// Every file gets its own window, as in mcedit: the first one goes into the window that is already
// there, each next one opens a new window. A file that is already open comes back to the top
// instead of opening a second time, and each window remembers its own content and changes.
TRIAL("Editor: a second file is a second window, and an open one comes back to the top") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    same(one.many(), std::size_t{1});
    same(one.windows()->many(), std::size_t{1});

    typed(one, "X");

    ought(one.draft()->editor()->dirty());

    // A second file: a second window, on top, with its own content.
    one.edit(where / "drugi.txt");

    same(one.many(), std::size_t{2});
    same(one.windows()->many(), std::size_t{2});
    same(one.draft()->where(), where / "drugi.txt");
    ought(one.modals()->current() == nullptr);
    ought(edited(loop, one));
    same(one.draft()->editor()->text(), std::string{"def"});
    ought(!one.draft()->editor()->dirty());

    // The same file again: it comes back to the top, with no third window and no reading from disk.
    one.edit(where / "plik.txt");

    same(one.many(), std::size_t{2});
    same(one.draft()->where(), where / "plik.txt");
    ought(!one.draft()->awaiting());
    ought(one.draft()->editor()->dirty());
    same(one.draft()->editor()->text(), std::string{"Xabc"});

    // Window → Next and Previous follow the order of opening, both ways and round.
    std::ofstream{where / "trzeci.txt"} << "ghi";

    one.edit(where / "trzeci.txt");
    ought(edited(loop, one));

    same(one.many(), std::size_t{3});

    one.next();
    same(one.draft()->where(), where / "plik.txt");

    one.next();
    same(one.draft()->where(), where / "drugi.txt");

    one.previous();
    same(one.draft()->where(), where / "plik.txt");

    // Window → List...: a window with the file names; choosing one raises that window.
    one.list();

    ought(anywhere(one.render({{0, 0}, {80, 24}}), "drugi.txt"));
    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::enter));

    same(one.draft()->where(), where / "drugi.txt");

    same(heard.done, 0);
}

// Window → Fullscreen turns full screen off and on: a window that is not full gets a frame with the
// file name, a full one has neither border nor title. The editor settings apply to all windows,
// because they belong to the editor, not to the file.
TRIAL("Editor: Fullscreen toggles the frame, and settings go to every window") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    EditScreen one{settings};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    one.edit(where / "drugi.txt");
    ought(edited(loop, one));

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::Window* window = one.windows()->current();

    ought(window != nullptr && window->full());

    one.fullscreen();

    ought(!window->full());

    auto* framed = dynamic_cast<talcite::ui::Frame*>(window->children()[0].get());

    ought(framed != nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    ought(framed->top() && framed->bottom() && framed->left() && framed->right());
    same(framed->title(), std::string{"drugi.txt"});
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "drugi.txt"));

    // And back.
    one.fullscreen();

    ought(window->full());
    (void)one.render({{0, 0}, {80, 24}});
    ought(!framed->top());
    same(framed->title(), std::string{});

    // Wrapping from the settings reaches both windows at once.
    ought(!one.draft(0)->editor()->wrapped());
    ought(!one.draft(1)->editor()->wrapped());

    settings.set("editor", "wrap", true);

    one.tune(one.skin());

    ought(one.draft(0)->editor()->wrapped());
    ought(one.draft(1)->editor()->wrapped());
}

// The cursor of the text takes its shape and its blinking from the settings (`editor.cursor`,
// `editor.blink`), a blinking block by default, and a change reaches every window at once.
TRIAL("Editor: the cursor's shape and blinking come from the settings") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    (void)one.render({{0, 0}, {80, 24}});

    ought(one.caret_shape() == (talcite::ui::CaretShape{talcite::ui::Caret::block, true}));

    settings.set("editor", "cursor", std::string{"underline"});
    settings.set("editor", "blink", false);

    one.tune(one.skin());

    ought(one.caret_shape() == (talcite::ui::CaretShape{talcite::ui::Caret::underline, false}));
    ought(one.draft()->editor()->caret_shape() == (talcite::ui::CaretShape{talcite::ui::Caret::underline, false}));
}

// A click on the text of a window underneath raises it. The window itself does not see that click,
// because the draft takes it, so a handler installed by the screen raises the window.
TRIAL("Editor: a click on the text raises the window") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    EditScreen one{settings};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    one.edit(where / "drugi.txt");
    ought(edited(loop, one));

    (void)one.render({{0, 0}, {80, 24}});

    // The second window on top, but small, so the first one shows from under it.
    one.fullscreen();

    (void)one.render({{0, 0}, {80, 24}});

    same(one.draft()->where(), where / "drugi.txt");

    // A click in the bottom right corner of the screen, outside the small window, hits the draft of
    // the first window.
    talcite::ui::ClickEvent what{{78, 21}, talcite::ui::Mouse::left};

    (void)one.dispatch(what);

    same(one.draft()->where(), where / "plik.txt");
}

// The mouse wheel over the text moves the view three rows a notch and leaves the cursor in place,
// as in the viewer: the event goes from the screen's root through the window to the editor.
TRIAL("Editor: the mouse wheel over the text scrolls it") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    {
        std::ofstream output{where / "dlugi.txt"};

        for (int at = 0; at < 100; ++at) output << "wiersz " << at << "\n";
    }

    EditScreen one{settings};

    one.edit(where / "dlugi.txt");
    ought(edited(loop, one));

    (void)one.render({{0, 0}, {80, 24}});

    const talcite::ui::Editor& editor = *one.draft()->editor();

    same(*editor.first(), std::size_t{0});

    talcite::ui::WheelEvent down{{10, 10}, -1};

    ought(one.dispatch(down));
    (void)one.render({{0, 0}, {80, 24}});
    same(*editor.first(), std::size_t{3});
    same(editor.cursor(), std::size_t{0});

    talcite::ui::WheelEvent up{{10, 10}, 1};

    ought(one.dispatch(up));
    same(*editor.first(), std::size_t{0});
}

// Window → Close closes the current window, asking about unsaved changes; closing the last one is
// leaving the screen, because an editor without a file has nothing to show.
TRIAL("Editor: Close closes the window, and the last one closes the screen") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    one.edit(where / "drugi.txt");
    ought(edited(loop, one));

    typed(one, "Z");

    // A dirty window asks; Cancel keeps it.
    one.close();

    ought(anywhere(one.render({{0, 0}, {80, 24}}), "File was modified"));
    ought(pressed(one, U'C'));
    same(one.many(), std::size_t{2});

    // No closes the window and leaves the screen with the first file.
    one.close();
    ought(pressed(one, U'N'));

    same(one.many(), std::size_t{1});
    same(one.draft()->where(), where / "plik.txt");
    same(heard.done, 0);
    same(inside(where / "drugi.txt"), std::string{"def"});

    // The last window: the screen leaves.
    one.close();

    same(heard.done, 1);
}

// F10 closes all windows one after another, and each asks about its own unsaved changes. Cancel
// breaks off leaving, and the screen says so (`StayEvent`); every attempt to leave ends with
// exactly one of the two events, which is what quitting the program relies on.
TRIAL("Editor: F10 closes the windows one by one, each with its own question") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    typed(one, "X");

    one.edit(where / "drugi.txt");
    ought(edited(loop, one));
    typed(one, "Y");

    same(one.many(), std::size_t{2});

    // The first question is about the last window; Cancel breaks off everything.
    ought(pressed(one, talcite::ui::Code::f10));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "File was modified"));
    ought(pressed(one, U'C'));

    same(one.many(), std::size_t{2});
    same(heard.done, 0);
    same(heard.stay, 1);

    // Now No twice: both windows close, and the screen leaves once.
    ought(pressed(one, talcite::ui::Code::f10));
    ought(pressed(one, U'N'));
    ought(pressed(one, U'N'));

    same(heard.done, 1);
    same(heard.stay, 1);
    same(inside(where / "plik.txt"), std::string{"abc"});
    same(inside(where / "drugi.txt"), std::string{"def"});

    // A screen without changes leaves at once: one `DoneEvent`, no `StayEvent`.
    one.leave();

    same(heard.done, 2);
    same(heard.stay, 1);
}

#ifndef _WIN32

// The editor saves through `Rewrite`: a script keeps its `+x`, a symbolic link stays a link,
// someone else's file name.new is left untouched, and a hard link depends on `editor.save`. Writing
// a file alongside and renaming it straight onto the path would lose all four.
TRIAL("Editor: saving keeps rights, links and a foreign file alongside, and editor.save sets the method") {
    twa::Settings settings;

    const auto saved = [&settings](talcite::Loop& loop, const stdfs::path& file, const std::string& added) {
        EditScreen one{settings};
        Heard heard{one};

        one.edit(file);

        if (!edited(loop, one)) return false;

        typed(one, added);

        (void)pressed(one, talcite::ui::Code::f2);

        return awaited(loop, [&heard] { return !heard.saved.empty(); });
    };

    talcite::Loop loop;

    const stdfs::path where = nook();

    // Rights and someone else's `.new`.
    const stdfs::path script = where / "skrypt.sh";

    std::ofstream{script} << "echo";
    std::ofstream{where / "skrypt.sh.new"} << "cudzy";

    const stdfs::perms wanted = stdfs::perms::owner_all | stdfs::perms::group_read | stdfs::perms::group_exec;

    stdfs::permissions(script, wanted, stdfs::perm_options::replace);

    ought(saved(loop, script, "#"));

    same(inside(script), std::string{"#echo"});
    same(stdfs::status(script).permissions(), wanted);
    same(inside(where / "skrypt.sh.new"), std::string{"cudzy"});

    // A symbolic link.
    stdfs::create_symlink(where / "plik.txt", where / talcite::fs::from_string("skrót.txt"));

    ought(saved(loop, where / talcite::fs::from_string("skrót.txt"), "S"));

    ought(stdfs::is_symlink(where / talcite::fs::from_string("skrót.txt")));
    same(inside(where / "plik.txt"), std::string{"Sabc"});

    // A hard link: by default (`auto`) both names see the save; with `safe` the other one keeps the
    // old content.
    stdfs::create_hard_link(where / "plik.txt", where / "druga.txt");

    ought(saved(loop, where / "plik.txt", "H"));

    same(inside(where / "druga.txt"), std::string{"HSabc"});

    settings.set("editor", "save", "safe");

    ought(saved(loop, where / "plik.txt", "Z"));

    same(inside(where / "plik.txt"), std::string{"ZHSabc"});
    same(inside(where / "druga.txt"), std::string{"HSabc"});

    settings.reset("editor", "save");
}

#endif

// Yes saves the window the question was about, not the one that is current at the moment of the
// answer. The question does not hold the screen in place: F4 in the panels on another file raises
// that file's window before the answer comes.
TRIAL("Editor: Yes saves the window asked about even though another was raised") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    typed(one, "X");

    one.edit(where / "drugi.txt");
    ought(edited(loop, one));
    typed(one, "Y");

    one.close();

    ought(anywhere(one.render({{0, 0}, {80, 24}}), "File was modified"));

    // The question hangs over the second file; the first comes back to the top.
    one.edit(where / "plik.txt");

    same(one.draft()->where(), where / "plik.txt");

    ought(pressed(one, U'Y'));
    ought(awaited(loop, [&heard] { return !heard.saved.empty(); }));

    same(heard.saved.size(), std::size_t{1});
    same(heard.saved.front(), where / "drugi.txt");
    same(inside(where / "drugi.txt"), std::string{"Ydef"});
    same(inside(where / "plik.txt"), std::string{"abc"});

    // The window asked about closed, and the first one stayed with its change.
    same(one.many(), std::size_t{1});
    same(one.draft()->where(), where / "plik.txt");
    ought(one.draft()->editor()->dirty());
}

// No also applies to the window the question was about: it closes that one without saving, and the
// one raised meanwhile stays.
TRIAL("Editor: No closes the window asked about even though another was raised") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    typed(one, "X");

    one.edit(where / "drugi.txt");
    ought(edited(loop, one));
    typed(one, "Y");

    one.close();

    one.edit(where / "plik.txt");

    ought(pressed(one, U'N'));

    same(one.many(), std::size_t{1});
    same(one.draft()->where(), where / "plik.txt");
    ought(one.draft()->editor()->dirty());
    ought(heard.saved.empty());
    same(inside(where / "drugi.txt"), std::string{"def"});
}

// Leaving during a read cuts the read off, as in the preview: a file that arrives after leaving
// must not come back onto the empty draft.
TRIAL("Editor: F10 during a read cuts the read off") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");

    ought(one.draft()->awaiting());

    one.leave();

    same(heard.done, 1);

    settled(loop, 30);

    ought(talcite::fs::to_string(one.draft()->where()).empty());
    ought(!one.draft()->awaiting());

    // A cut-off read is not a failure: there is no "Cannot open" window.
    ought(one.modals()->current() == nullptr);
}

// A second window with a file that cannot be opened goes away by itself; the screen stays with the
// first one.
TRIAL("Editor: a file that cannot be opened in a second window removes only that window") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    one.edit(where / "nie-ma.txt");

    same(one.many(), std::size_t{2});
    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    ought(pressed(one, talcite::ui::Code::escape));

    same(one.many(), std::size_t{1});
    same(one.draft()->where(), where / "plik.txt");
    same(heard.done, 0);
}

// Every attempt to leave ends with `DoneEvent` or `StayEvent`. The screen stays when a save is in
// progress with no intent attached (F10 right after F2) or when the save after Yes failed.
TRIAL("Editor: F10 during a save and a failed save after Yes send StayEvent") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    typed(one, "X");

    ought(pressed(one, talcite::ui::Code::f2));
    ought(one.draft()->editor()->busy());
    ought(pressed(one, talcite::ui::Code::f10));

    same(heard.stay, 1);
    same(heard.done, 0);

    ought(awaited(loop, [&heard] { return !heard.saved.empty(); }));

    // The folder is gone: the save after Yes fails, and the screen stays with the window and the
    // changes.
    typed(one, "Y");

    std::error_code why;

    stdfs::remove_all(where, why);

    ought(pressed(one, talcite::ui::Code::f10));
    ought(pressed(one, U'Y'));
    ought(awaited(loop, [&heard] { return heard.stay == 2; }));

    same(heard.done, 0);
    same(one.many(), std::size_t{1});
    ought(one.draft()->editor()->dirty());
}

// The file cannot be opened: an empty draft, a message, and after the message is closed the screen
// leaves, since an empty editor has nothing to show.
TRIAL("Editor: a file that cannot be opened gives a message, then DoneEvent") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "nie-ma.txt");

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    ought(talcite::fs::to_string(one.draft()->where()).empty());
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "nie-ma.txt"));
    same(heard.done, 0);

    ought(pressed(one, talcite::ui::Code::escape));

    same(heard.done, 1);

    // The last search stays in the screen's memory, but it is not repeated on an empty draft.
    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    ought(pressed(one, talcite::ui::Code::f7));
    typed(one, "zzz");
    ought(pressed(one, talcite::ui::Code::enter));
    ought(dynamic_cast<talcite::ui::Message*>(one.modals()->current()) != nullptr);
    ought(pressed(one, talcite::ui::Code::escape));
    ought(pressed(one, talcite::ui::Code::f10));
    same(heard.done, 2);

    one.repeat();
    ought(one.modals()->current() == nullptr);

    // Actions on an empty draft do nothing; there is nothing to act on.
    ought(pressed(one, talcite::ui::Code::f7));
    ought(one.modals()->current() == nullptr);
    (void)pressed(one, U'l', talcite::ui::Mods{.alt = true});
    ought(one.modals()->current() == nullptr);

    one.save();
    ought(!one.draft()->editor()->busy());
}

// The frame with the length shows between the hop that learns the size and the hop that brings the
// content.
TRIAL("Editor: the length in the frame before the file arrives") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};

    one.edit(where / "plik.txt");
    ought(one.draft()->awaiting());

    Snapshot shown = one.render({{0, 0}, {80, 24}});

    ought(!anywhere(shown, "3 B"));

    bool sized = false;
    bool landed = false;

    for (int tries = 0; tries < 500 && !landed; ++tries) {
        if (loop.turn() == 0) {
            (void)loop.bell().wait(std::chrono::milliseconds{5});

            continue;
        }

        shown = one.render({{0, 0}, {80, 24}});

        if (one.draft()->awaiting()) {
            if (anywhere(shown, "3 B")) sized = true;

            continue;
        }

        landed = true;
    }

    ought(sized);
    ought(landed);
    ought(!anywhere(shown, "3 B"));
    ought(anywhere(shown, "abc"));
}

// --- Block, search, jump -------------------------------------------------------------------------

// The mcedit block from the key bar: F3 starts and ends it, F5 inserts it at the cursor, F6 moves
// it, F8 deletes it; Esc with a block clears it, and the status row says Mark while the block is
// being stretched. The mechanism lives in talcite (`Editor::block`, tested there); here we check
// that the keys reach it, through `dispatch`, as a person presses them. The tips are off, since the
// tip of F3 names the block too and the trial looks for the word of the status row alone.
TRIAL("Editor: F3, F5, F6, F8 are the mcedit block, Esc clears it") {
    twa::Settings settings;

    settings.set("appearance", "tips", false);

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "blok.txt"} << "abcdef";

    EditScreen one{settings};

    one.edit(where / "blok.txt");
    ought(edited(loop, one));

    const std::shared_ptr<talcite::ui::Editor>& page = one.draft()->editor();
    talcite::ui::Editor::Block& block = page->block();

    page->cursor(2);

    ought(pressed(one, talcite::ui::Code::f3));
    ought(block.pending());

    // In the status row (row 1, under the menu bar), not in the key bar, where Mark always stands.
    ought(read(one.render({{0, 0}, {80, 24}}), 1).find("blok.txt   Mark") != std::string::npos);

    ought(pressed(one, talcite::ui::Code::right));
    ought(pressed(one, talcite::ui::Code::right));
    ought(pressed(one, talcite::ui::Code::right));
    ought(pressed(one, talcite::ui::Code::f3));

    ought(!block.pending());
    same(block.text(), std::string{"cde"});
    ought(read(one.render({{0, 0}, {80, 24}}), 1).find("Mark") == std::string::npos);

    page->cursor(0);

    ought(pressed(one, talcite::ui::Code::f5));
    same(page->text(), std::string{"cdeabcdef"});

    page->undo();
    page->cursor(6);

    ought(pressed(one, talcite::ui::Code::f6));
    same(page->text(), std::string{"abfcde"});

    page->undo();
    page->cursor(6);

    ought(pressed(one, talcite::ui::Code::f8));
    same(page->text(), std::string{"abf"});
    ought(block.empty());

    page->undo();

    ought(!block.empty());

    // Esc with a block: the block goes, the draft stays.
    ought(pressed(one, talcite::ui::Code::escape));
    ought(block.empty());
    ought(page->focused());
}

// Search and replace from the key bar: F7 opens the window, Enter searches from the cursor and
// selects the hit, Shift+F7 repeats without the window, and the end of the document says "not
// found" in a message window. F4 replaces: without "all", the first hit from the cursor (or
// whatever is highlighted), then it shows the next one; with "all", every hit, and it says how
// many. The window remembers the last pattern.
TRIAL("Editor: F7 searches, Shift+F7 repeats, F4 replaces one and all") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "igla.txt"} << "siano igla siano igla siano";

    EditScreen one{settings};

    one.edit(where / "igla.txt");
    ought(edited(loop, one));

    const std::shared_ptr<talcite::ui::Editor>& page = one.draft()->editor();

    // Shift+F7 without a last pattern: a window, as with F7, for searching, not replacing.
    ought(pressed(one, talcite::ui::Code::f7, {.shift = true}));

    auto* first = dynamic_cast<twa::ui::FindDialog*>(one.modals()->current());

    ought(first != nullptr);
    ought(first->mode() == twa::ui::FindDialog::Mode::find);
    ought(pressed(one, talcite::ui::Code::escape));

    // F7: the window, the pattern, Enter, and the first hit is selected.
    ought(pressed(one, talcite::ui::Code::f7));

    auto* window = dynamic_cast<twa::ui::FindDialog*>(one.modals()->current());

    ought(window != nullptr);
    ought(window->mode() == twa::ui::FindDialog::Mode::find);

    typed(one, "igla");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(one.modals()->current() == nullptr);
    same(page->selection().text(), std::string{"igla"});
    same(page->selection().anchor(), std::size_t{6});

    // Shift+F7: the next one, without the window.
    ought(pressed(one, talcite::ui::Code::f7, {.shift = true}));
    ought(one.modals()->current() == nullptr);
    same(page->selection().anchor(), std::size_t{17});

    // A third time: the end of the document, a message, and the selection stays.
    ought(pressed(one, talcite::ui::Code::f7, {.shift = true}));

    ought(dynamic_cast<talcite::ui::Message*>(one.modals()->current()) != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Search string not found"));
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);

    // F7 once more: the window holds the last pattern.
    ought(pressed(one, talcite::ui::Code::f7));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "igla"));
    ought(pressed(one, talcite::ui::Code::escape));

    // F4 without "all" and without a selection: first it searches from the cursor, then it replaces
    // what it found and shows the next one.
    page->cursor(0);

    ought(page->selection().empty());
    ought(pressed(one, talcite::ui::Code::f4));

    window = dynamic_cast<twa::ui::FindDialog*>(one.modals()->current());

    ought(window != nullptr);
    ought(window->mode() == twa::ui::FindDialog::Mode::replace);

    // The pattern field holds "igla"; Tab to the replacement field, and we type.
    ought(pressed(one, talcite::ui::Code::tab));
    typed(one, "szpilka");
    ought(pressed(one, talcite::ui::Code::enter));

    // The selection is checked before `text()`, because `text()` clears it.
    same(page->selection().text(), std::string{"igla"});
    same(page->text(), std::string{"siano szpilka siano igla siano"});

    // F4 with "all": from the start, every hit, and the count in a message.
    page->cursor(0);

    ought(pressed(one, talcite::ui::Code::f4));

    window = dynamic_cast<twa::ui::FindDialog*>(one.modals()->current());

    ought(window != nullptr);

    for (talcite::ui::Tick* tick : all<talcite::ui::Tick>(*window))
        if (tick->text() == "Replace all") tick->ticked(true);

    ought(pressed(one, talcite::ui::Code::enter));

    ought(dynamic_cast<talcite::ui::Message*>(one.modals()->current()) != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "1 replacement made"));
    ought(pressed(one, talcite::ui::Code::escape));

    same(page->text(), std::string{"siano szpilka siano szpilka siano"});
}

// Alt+L: a window with the number of the current line (counted from one, as in the status row), and
// Enter jumps; past the end to the last line, a non-number does nothing. Ctrl+U undoes, Alt+R
// redoes, as in mcedit.
TRIAL("Editor: Alt+L jumps to a line, Ctrl+U undoes, Alt+R redoes") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    {
        std::ofstream out{where / "wiersze.txt"};

        for (int line = 1; line <= 50; ++line) out << "w" << line << "\n";
    }

    EditScreen one{settings};

    one.edit(where / "wiersze.txt");
    ought(edited(loop, one));

    const std::shared_ptr<talcite::ui::Editor>& page = one.draft()->editor();

    // The window holds the current line: the first.
    ought(pressed(one, U'l', talcite::ui::Mods{.alt = true}));
    ought(one.modals()->current() != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Go to line"));

    ought(pressed(one, talcite::ui::Code::backspace));
    typed(one, "30");
    ought(pressed(one, talcite::ui::Code::enter));

    ought(one.modals()->current() == nullptr);
    same(page->line(), std::size_t{29});
    ought(read(one.render({{0, 0}, {80, 24}}), 1).find("30:1") != std::string::npos);

    // Past the end: the last line with content (the file ends with a newline, so that is w50).
    ought(pressed(one, U'l', talcite::ui::Mods{.alt = true}));
    ought(pressed(one, talcite::ui::Code::backspace));
    ought(pressed(one, talcite::ui::Code::backspace));
    typed(one, "9999");
    ought(pressed(one, talcite::ui::Code::enter));

    same(page->line(), std::size_t{49});

    // A non-number and zero: nothing. From the middle of the document, because from the end an "x"
    // turned into a number would also land on the last line and the test could not tell.
    page->line(9);

    for (const char* wrong : {"x", "0"}) {
        ought(pressed(one, U'l', talcite::ui::Mods{.alt = true}));
        ought(pressed(one, talcite::ui::Code::backspace));
        ought(pressed(one, talcite::ui::Code::backspace));
        typed(one, wrong);
        ought(pressed(one, talcite::ui::Code::enter));

        same(page->line(), std::size_t{9});
    }

    // Ctrl+U and Alt+R.
    page->line(0);
    typed(one, "Z");

    ought(page->dirty());
    ought(pressed(one, U'u', talcite::ui::Mods{.ctrl = true}));
    ought(!page->dirty());
    ought(pressed(one, U'r', talcite::ui::Mods{.alt = true}));
    ought(page->dirty());
    ought(pressed(one, U'u', talcite::ui::Mods{.ctrl = true}));
    ought(!page->dirty());

    // Keys from the table of actions: with a letter, Shift does not count (a capital letter is the
    // same action), but Ctrl and Alt count exactly: neither Alt+U nor Ctrl+Alt+U undoes.
    typed(one, "Z");

    const std::string before = page->text();

    (void)pressed(one, U'u', talcite::ui::Mods{.alt = true});
    same(page->text(), before);
    (void)pressed(one, U'u', talcite::ui::Mods{.ctrl = true, .alt = true});
    same(page->text(), before);

    ought(pressed(one, U'U', talcite::ui::Mods{.ctrl = true, .shift = true}));
    ought(!page->dirty());
}

// --- Settings and menus --------------------------------------------------------------------------

// Wrapping and the scrollbar reach the talcite page at construction, on every file read and on
// `tune`, which `Program` calls when the panels report confirmed options. Unfolding menus on F9
// works the same way. Everything is off by default.
TRIAL("Editor: settings at construction, on a file read and on tune") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};

    const std::shared_ptr<talcite::ui::Editor>& page = one.draft()->editor();

    ought(!page->wrapped());
    ought(!page->scrollbar());
    ought(!one.menubar()->dropdown());

    // On a file read, from the store.
    settings.set("editor", "wrap", true);

    one.edit(where / "plik.txt");
    ought(edited(loop, one));
    ought(page->wrapped());
    ought(!page->scrollbar());

    // On `tune`, at once, without reading again.
    settings.set("editor", "scrollbar", true);
    settings.set("editor", "wrap", false);
    settings.set("appearance", "dropdown", true);

    std::error_code why;

    std::filesystem::create_directories(twa::skins::where(), why);
    std::ofstream{twa::skins::where() / "proba-edytor.json", std::ios::binary}
        << R"({"styles":{"twa.normal":{"foreground":"brightred"}}})";

    ought(one.skin().style("talcite.normal").foreground.transparent);

    // The program supplies the skin, the same one the panels wear; the editor does not read it.
    one.tune(twa::skins::read("proba-edytor").get());

    ought(page->scrollbar());
    ought(!page->wrapped());
    ought(one.menubar()->dropdown());

    const talcite::Style got = one.skin().style("talcite.normal");

    ought(!got.foreground.transparent);
    same(static_cast<int>(got.foreground.red), 255);

    std::filesystem::remove(twa::skins::where() / "proba-edytor.json", why);

    // Unfolding works: F9 opens the first menu at once.
    ought(pressed(one, talcite::ui::Code::f9));
    ought(unfolded(*one.menubar()) == one.menubar()->menus()[0].get());
    ought(pressed(one, talcite::ui::Code::escape));

    settings.reset();

    // Construction with settings that are already there.
    settings.set("editor", "scrollbar", true);
    settings.set("appearance", "dropdown", true);

    EditScreen other{settings};

    ought(other.draft()->editor()->scrollbar());
    ought(other.menubar()->dropdown());
}

// The editor's menus: its own bar above the draft (File Edit Search). F9 takes the bar, a title's
// letter unfolds its menu, and an item does the same as its key; here undo, jump to line and quit.
// F1 is help, as in mcedit.
TRIAL("Editor: menus, F9, title letters, items call the same actions as keys; F1 help") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    const std::shared_ptr<talcite::ui::Editor>& page = one.draft()->editor();

    ought(read(one.render({{0, 0}, {80, 24}}), 0).find("File  Edit  Search") != std::string::npos);
    same(one.menubar()->menus().size(), std::size_t{4});

    // The Undo item undoes what was typed: F9, E, U.
    page->insert("Z");

    ought(page->dirty());
    ought(pressed(one, talcite::ui::Code::f9));
    ought(one.menubar()->current() != nullptr);
    ought(unfolded(*one.menubar()) == nullptr);
    ought(pressed(one, U'E'));
    ought(unfolded(*one.menubar()) == one.menubar()->menus()[1].get());
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Copy to clipboard"));
    ought(pressed(one, U'U'));
    ought(!page->dirty());
    ought(one.menubar()->current() == nullptr);
    ought(page->focused());

    // Search → Go to line...: the same window as Alt+L.
    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'S'));
    ought(pressed(one, U'G'));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Go to line"));
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);

    // The F1 and F9 fields in the key bar work.
    const auto& items = one.keybar()->items();

    ought(items.size() > 8 && items[0]->enabled() && items[8]->enabled());

    items[8]->pick();
    ought(one.menubar()->current() != nullptr);
    items[8]->pick();
    ought(one.menubar()->current() == nullptr);

    // F1 opens the help at the editor's chapter.
    ought(pressed(one, talcite::ui::Code::f1));
    ought(dynamic_cast<twa::ui::Help*>(one.modals()->current()) != nullptr);
    same(dynamic_cast<twa::ui::Help&>(*one.modals()->current()).shown(), std::string{"editor"});
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);

    // File → Quit: the same as F10.
    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'F'));
    ought(pressed(one, U'Q'));
    same(heard.done, 1);
}

// The editor's draft lives in a window, and the window in a window container; a single full window
// shows no difference on screen.
TRIAL("Editor: the draft sits in a full window") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};

    same(one.windows()->many(), std::size_t{1});

    talcite::ui::Window* window = one.windows()->current();

    ought(window != nullptr);
    ought(window->full());

    // Window, then frame, then draft. A full window draws no frame: the borders are off, so only
    // the text and the status row show, as with a single file.
    ought(window->children().many() == 1);

    auto* framed = dynamic_cast<talcite::ui::Frame*>(window->children()[0].get());

    ought(framed != nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    ought(!framed->top() && !framed->bottom() && !framed->left() && !framed->right());
    ought(framed->children().many() == 1 && framed->children()[0].get() == one.draft().get());

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    // The draft gets the whole room below the menu bar and above the key bar.
    same(read(one.render({{0, 0}, {80, 24}}), 2), std::string{"abc"});
    ought(one.draft()->editor()->focused());
}

// The frame's title appears together with the placeholder, not only once the file arrives: the
// window should say what it is waiting for. This shows in a window that is not full, because a full
// one draws no title. The frame's looks are worked out while drawing, so we check them after a
// render.
TRIAL("Editor: a window that is not full names the file before it arrives") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};

    // The window sits in a room that already knows its size; otherwise it would get the smallest
    // possible size and the title would have nowhere to fit.
    (void)one.render({{0, 0}, {80, 24}});

    // An empty draft in a window that is not full takes the first file in itself.
    one.fullscreen();

    talcite::ui::Window* window = one.windows()->current();

    ought(window != nullptr && !window->full());

    one.edit(where / "plik.txt");

    ought(one.draft()->awaiting());

    auto* framed = dynamic_cast<talcite::ui::Frame*>(window->children()[0].get());

    ought(framed != nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    same(framed->title(), std::string{"plik.txt"});
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "plik.txt"));

    ought(edited(loop, one));
    same(framed->title(), std::string{"plik.txt"});
}

// --- Arrow mode: Window → Move and Window → Resize -----------------------------------------------

namespace {

// A window that is not full, holding a file, on an 80×24 screen: the windows' room is 80×22 (minus
// the menu bar and the key bar), and the window stands in the top left corner over three quarters
// of the room. Returns its frame.
talcite::ui::Frame* seated(talcite::Loop& loop, EditScreen& one) {
    one.edit(nook() / "plik.txt");
    ought(edited(loop, one));

    (void)one.render({{0, 0}, {80, 24}});

    one.fullscreen();

    return dynamic_cast<talcite::ui::Frame*>(one.windows()->current()->children()[0].get());
}

}

// An arrow moves the window by one cell, Enter ends the mode, and while the mode lasts nothing else
// gets through: no typing, no Shift+arrow, no F9, no F10. Meanwhile the frame wears the mode's
// color.
TRIAL("Editor: Move, arrows move the window, everything else is lost, Enter ends") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    talcite::ui::Frame* frame = seated(loop, one);
    talcite::ui::Window* window = one.windows()->current();

    ought(frame != nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    same(frame->role(), std::string{"twa.editor.frame.active"});
    same(window->seat().at.x, 0);
    same(window->seat().size.wide, 60);

    one.move();

    ought(one.modals()->current() != nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    same(frame->role(), std::string{"twa.editor.frame.drag"});

    ought(pressed(one, talcite::ui::Code::right));
    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::down));
    same(window->seat().at.x, 1);
    same(window->seat().at.y, 2);

    ought(pressed(one, talcite::ui::Code::up));
    ought(pressed(one, talcite::ui::Code::left));
    same(window->seat().at.x, 0);
    same(window->seat().at.y, 1);

    // Moving leaves the size alone.
    same(window->seat().size.wide, 60);

    // Shift+arrow, a letter, F9 and F10 are all swallowed.
    ought(pressed(one, talcite::ui::Code::right, {.shift = true}));
    same(window->seat().at.x, 0);

    typed(one, "x");
    ought(!one.draft()->editor()->dirty());

    ought(pressed(one, talcite::ui::Code::f9));
    ought(one.menubar()->current() == nullptr);
    ought(unfolded(*one.menubar()) == nullptr);

    ought(pressed(one, talcite::ui::Code::f10));
    same(one.modals()->many(), std::size_t{1});
    same(one.many(), std::size_t{1});

    // Enter ends the mode: the frame gets its color back, the focus returns to the draft, and an
    // arrow now goes to the text.
    ought(pressed(one, talcite::ui::Code::enter));

    ought(one.modals()->current() == nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    same(frame->role(), std::string{"twa.editor.frame.active"});
    ought(one.draft()->editor()->focused());

    ought(pressed(one, talcite::ui::Code::right));
    same(window->seat().at.x, 0);
    same(one.draft()->editor()->cursor(), std::size_t{1});
}

// Resizing keeps the top left corner and goes no lower than 12×4, the smallest window in mcedit.
// Esc only ends the mode; it does not close the editor.
TRIAL("Editor: Resize, arrows resize down to 12×4, Esc ends and does nothing more") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    talcite::ui::Frame* frame = seated(loop, one);
    talcite::ui::Window* window = one.windows()->current();

    one.resize();

    (void)one.render({{0, 0}, {80, 24}});
    same(frame->role(), std::string{"twa.editor.frame.drag"});

    for (int step = 0; step < 100; ++step) {
        (void)pressed(one, talcite::ui::Code::left);
        (void)pressed(one, talcite::ui::Code::up);
    }

    same(window->seat().size.wide, 12);
    same(window->seat().size.high, 4);

    ought(pressed(one, talcite::ui::Code::right));
    ought(pressed(one, talcite::ui::Code::down));
    same(window->seat().size.wide, 13);
    same(window->seat().size.high, 5);

    // The corner stays put.
    same(window->seat().at.x, 0);
    same(window->seat().at.y, 0);

    ought(pressed(one, talcite::ui::Code::escape));

    ought(one.modals()->current() == nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    same(frame->role(), std::string{"twa.editor.frame.active"});
    same(one.many(), std::size_t{1});
    same(one.draft()->where().filename(), stdfs::path{"plik.txt"});
}

// A full window does not enter the mode, as in mcedit. One that is not full does, and a click
// anywhere ends the mode.
TRIAL("Editor: a full window does not enter the mode, and a click ends it") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    (void)one.render({{0, 0}, {80, 24}});

    one.move();
    one.resize();

    ought(one.modals()->current() == nullptr);

    one.fullscreen();

    auto* frame = dynamic_cast<talcite::ui::Frame*>(one.windows()->current()->children()[0].get());

    one.move();

    ought(one.modals()->current() != nullptr);

    // The mouse hits what is on the screen, so the curtain has to be drawn once.
    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::ClickEvent what{{70, 20}, talcite::ui::Mouse::left};

    (void)one.dispatch(what);

    ought(one.modals()->current() == nullptr);
    (void)one.render({{0, 0}, {80, 24}});
    same(frame->role(), std::string{"twa.editor.frame.active"});
}

// Both items stand in the Window menu, with letters from `Lang`.
TRIAL("Editor: Window → Move and Resize from the menu") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    talcite::ui::Frame* frame = seated(loop, one);
    talcite::ui::Window* window = one.windows()->current();

    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'w'));
    ought(pressed(one, U'm'));

    (void)one.render({{0, 0}, {80, 24}});
    same(frame->role(), std::string{"twa.editor.frame.drag"});

    ought(pressed(one, talcite::ui::Code::right));
    same(window->seat().at.x, 1);
    same(window->seat().size.wide, 60);

    ought(pressed(one, talcite::ui::Code::enter));

    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'w'));
    ought(pressed(one, U'r'));

    ought(pressed(one, talcite::ui::Code::right));
    same(window->seat().at.x, 1);
    same(window->seat().size.wide, 61);

    ought(pressed(one, talcite::ui::Code::enter));
    ought(one.modals()->current() == nullptr);
}

// On a cramped screen three quarters of the room is less than the smallest window; then the window
// takes the smallest size, not less.
TRIAL("Editor: a window that is not full is no smaller than 12×4") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    one.edit(nook() / "plik.txt");
    ought(edited(loop, one));

    (void)one.render({{0, 0}, {14, 8}});

    one.fullscreen();

    same(one.windows()->current()->seat().size.wide, 12);
    same(one.windows()->current()->seat().size.high, 4);
}

// --- The current window and the others ----------------------------------------------------------

namespace {

// The frame around the given window's draft.
talcite::ui::Frame* frame(EditScreen& one, std::size_t which) {
    return dynamic_cast<talcite::ui::Frame*>(one.draft(which)->parent());
}

// Two files, each in a window that is not full; the second one opened is current and stands one
// step lower.
void pair(talcite::Loop& loop, EditScreen& one) {
    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    (void)one.render({{0, 0}, {80, 24}});

    one.fullscreen();
    one.edit(where / "drugi.txt");
    ought(edited(loop, one));
    one.fullscreen();

    (void)one.render({{0, 0}, {80, 24}});
}

}

// As in mcedit: the current window's frame has a double line and the editframeactive color, the
// others a single line and editframe. Changing the current window switches both on the next
// render.
TRIAL("Editor: the current window has a double line and its own color, the others a single line") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    same(frame(one, 0)->role(), std::string{"twa.editor.frame"});
    ought(frame(one, 0)->border() == talcite::ui::Border::thin);
    same(frame(one, 1)->role(), std::string{"twa.editor.frame.active"});
    ought(frame(one, 1)->border() == talcite::ui::Border::twin);

    one.next();

    (void)one.render({{0, 0}, {80, 24}});

    same(frame(one, 0)->role(), std::string{"twa.editor.frame.active"});
    ought(frame(one, 0)->border() == talcite::ui::Border::twin);
    same(frame(one, 1)->role(), std::string{"twa.editor.frame"});
    ought(frame(one, 1)->border() == talcite::ui::Border::thin);

    // In arrow mode the window is current, so the line stays double; the color changes.
    one.move();

    (void)one.render({{0, 0}, {80, 24}});

    same(frame(one, 0)->role(), std::string{"twa.editor.frame.drag"});
    ought(frame(one, 0)->border() == talcite::ui::Border::twin);

    ought(pressed(one, talcite::ui::Code::enter));

    (void)one.render({{0, 0}, {80, 24}});

    same(frame(one, 0)->role(), std::string{"twa.editor.frame.active"});
}

// talcite also changes the current window, without twa knowing: a click on the frame of a lower
// window raises it in `Window::handle`. The frames follow anyway, because they are worked out on
// every render.
TRIAL("Editor: a click on a lower window's frame switches the frames without twa") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    // The left edge of the first window: the second stands two columns further, so it does not
    // cover it.
    talcite::ui::ClickEvent what{{0, 5}, talcite::ui::Mouse::left};

    (void)one.dispatch(what);

    (void)one.render({{0, 0}, {80, 24}});

    ought(one.draft() == one.draft(0));
    same(frame(one, 0)->role(), std::string{"twa.editor.frame.active"});
    ought(frame(one, 0)->border() == talcite::ui::Border::twin);
    same(frame(one, 1)->role(), std::string{"twa.editor.frame"});
    ought(frame(one, 1)->border() == talcite::ui::Border::thin);
}

// A closed window dies together with its draft. The window holds the draft, so the click handler
// on the draft must not hold the window strongly; such a cycle would keep a closed window alive
// until the program ends.
TRIAL("Editor: a closed window dies together with its draft") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    const std::weak_ptr<twa::ui::Draft> gone = one.draft(1);

    one.close();

    for (int turns = 0; turns < 20; ++turns) (void)loop.turn();

    (void)one.render({{0, 0}, {80, 24}});

    same(one.many(), std::size_t{1});
    ought(gone.expired());
}

// The screen dies together with its windows. The curtains hold the window (through the key bar, the
// stack and the window container), so the window must not hold the curtains strongly; such a cycle
// would keep every editor screen alive.
TRIAL("Editor: the screen dies together with its windows") {
    const twa::Settings settings;

    talcite::Loop loop;

    auto one = std::make_shared<EditScreen>(settings);

    pair(loop, *one);

    const std::weak_ptr<twa::ui::Draft> first = one->draft(0);
    const std::weak_ptr<twa::ui::Draft> second = one->draft(1);

    one.reset();

    for (int turns = 0; turns < 20; ++turns) (void)loop.turn();

    ought(first.expired());
    ought(second.expired());
}

// The message about a file that cannot be opened lives on the curtains, not in the window, so the
// window can go before it; here the screen leaves and closes the windows one by one. Closing the
// message then finds nothing and does nothing.
TRIAL("Editor: the message about a file outlives its window") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    EditScreen one{settings};
    Heard heard{one};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    one.edit(where / "nie-ma.txt");

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    same(one.many(), std::size_t{2});

    one.leave();

    same(one.many(), std::size_t{1});

    same(heard.done, 1);

    one.modals()->close();

    ought(one.modals()->current() == nullptr);
    same(one.many(), std::size_t{1});
    same(heard.done, 1);
}

// --- Clipboard -----------------------------------------------------------------------------------

// Ctrl+Ins, Shift+Del and Shift+Ins come from the key table like every action; the talcite editor
// binds none of them. A key pressed in the search window must not reach the draft underneath: it
// would copy its selection and paste into it.
TRIAL("Editor: the draft handles the clipboard keys, and in the search window they leave the draft alone") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    const auto pocket = std::make_shared<Pocket>();

    EditScreen one{settings, talcite::Seam<talcite::Clipboard>{pocket}};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    const std::shared_ptr<talcite::ui::Editor>& page = one.draft()->editor();

    page->selection().set(0, 2);

    ought(pressed(one, talcite::ui::Code::insert, talcite::ui::Mods{.ctrl = true}));
    same(pocket->kept.value_or(""), std::string{"ab"});
    same(pocket->copies, 1);

    page->cursor(3);

    ought(pressed(one, talcite::ui::Code::insert, talcite::ui::Mods{.shift = true}));
    same(page->text(), std::string{"abcab"});

    page->selection().set(0, 1);

    ought(pressed(one, talcite::ui::Code::f7));
    ought(one.modals()->current() != nullptr);

    (void)pressed(one, talcite::ui::Code::insert, talcite::ui::Mods{.ctrl = true});
    (void)pressed(one, talcite::ui::Code::insert, talcite::ui::Mods{.shift = true});
    (void)pressed(one, talcite::ui::Code::remove, talcite::ui::Mods{.shift = true});

    same(pocket->copies, 1);
    same(page->text(), std::string{"abcab"});

    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);
}

// The clipboard keys are only the defaults in the settings: a key moved elsewhere works there, and
// the old one does nothing, also Shift+Del, which the editor no longer turns into a deletion.
TRIAL("Editor: the clipboard keys follow the settings, and a key taken away does nothing") {
    twa::Settings settings;

    settings.set("shortcuts", "editor", "clip", std::string{"Ctrl+K"});
    settings.set("shortcuts", "editor", "cut", std::string{});

    talcite::Loop loop;

    const stdfs::path where = nook();

    const auto pocket = std::make_shared<Pocket>();

    EditScreen one{settings, talcite::Seam<talcite::Clipboard>{pocket}};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    const std::shared_ptr<talcite::ui::Editor>& page = one.draft()->editor();

    page->selection().set(0, 2);

    (void)pressed(one, talcite::ui::Code::insert, talcite::ui::Mods{.ctrl = true});
    same(pocket->copies, 0);

    ought(pressed(one, U'k', talcite::ui::Mods{.ctrl = true}));
    same(pocket->kept.value_or(""), std::string{"ab"});
    same(pocket->copies, 1);

    page->cursor(0);

    (void)pressed(one, talcite::ui::Code::remove, talcite::ui::Mods{.shift = true});
    same(page->text(), std::string{"abc"});

    ought(pressed(one, talcite::ui::Code::insert, talcite::ui::Mods{.shift = true}));
    same(page->text(), std::string{"ababc"});
}

// An editor outside the screen (the plot and the cast in the card) gets the same clipboard keys
// from the settings through `clipping`; other keys stay with the editor.
TRIAL("Editor: an editor outside the screen takes the clipboard keys of the settings") {
    twa::Settings settings;

    settings.set("shortcuts", "editor", "paste", std::string{"Ctrl+B"});

    const auto pocket = std::make_shared<Pocket>();
    const auto editor = std::make_shared<talcite::ui::Editor>(talcite::Seam<talcite::Clipboard>{pocket});

    talcite::ui::Root top;

    top.children().add(editor);
    editor->hold(talcite::bytes("abc"));
    editor->focus();
    (void)top.render({{0, 0}, {20, 3}});

    const talcite::ui::Hook heard_key = twa::ui::clipping(editor, twa::ui::Keys<twa::ui::Deed>::read(settings));

    editor->selection().set(1, 3);

    ought(pressed(top, talcite::ui::Code::remove, talcite::ui::Mods{.shift = true}));
    same(pocket->kept.value_or(""), std::string{"bc"});
    same(editor->text(), std::string{"a"});

    ought(!pressed(top, talcite::ui::Code::insert, talcite::ui::Mods{.shift = true}));
    same(editor->text(), std::string{"a"});

    ought(pressed(top, U'b', talcite::ui::Mods{.ctrl = true}));
    same(editor->text(), std::string{"abc"});

    ought(pressed(top, U'x'));
    same(editor->text(), std::string{"abcx"});
}

// --- The mouse on the frame: icons, double click, dragging ---------------------------------------
//
// The layout from `pair`: the windows' room starts at row 1 (the menu bar is above it). The first
// window stands at (0, 1), the second, current one a step lower at (2, 2); both are 60×16. The
// second one's icons lie in row 2: `[` in column 54, full screen in 55, `][` in 56–57, close in 58,
// `]` in 59.

namespace {

// A left click at the given spot.
void clicked(EditScreen& one, talcite::ui::Spot where) {
    talcite::ui::ClickEvent what{where, talcite::ui::Mouse::left};

    (void)one.dispatch(what);
}

// A left-button press, move or release at the given spot.
void mouse(EditScreen& one, talcite::ui::Spot where, talcite::ui::Press press) {
    talcite::ui::MouseEvent what{where, press, talcite::ui::Mouse::left};

    (void)one.dispatch(what);
}

}

// The icons stand on the top edge of a window that is not full, in its frame's color; the bottom
// right corner carries a marker, a single-line corner in the mode's color. A full window has
// neither.
TRIAL("Editor: icons and a corner marker on a window that is not full, a full one has none") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    const talcite::ui::Skin& look = one.skin();
    const Snapshot made = one.render({{0, 0}, {80, 24}});

    same(made.at({54, 2}).letter, U'[');
    same(made.at({55, 2}).letter, look.glyph("twa.editor.window.full"));
    same(made.at({56, 2}).letter, U']');
    same(made.at({57, 2}).letter, U'[');
    same(made.at({58, 2}).letter, look.glyph("twa.editor.window.close"));
    same(made.at({59, 2}).letter, U']');
    ought(made.at({58, 2}).style == look.style("twa.editor.frame.active"));

    same(made.at({61, 17}).letter, look.glyph("talcite.line.thin.lower.right"));
    ought(made.at({61, 17}).style == look.style("twa.editor.frame.drag"));

    one.fullscreen();

    const Snapshot whole = one.render({{0, 0}, {80, 24}});

    ought(whole.at({55, 2}).letter != look.glyph("twa.editor.window.full") ||
          whole.at({54, 2}).letter != U'[');
    ought(whole.at({79, 22}).letter != look.glyph("talcite.line.thin.lower.right"));
}

// A click on X closes the window (asking first when the file is dirty), and a click on * toggles
// full screen. Each icon also catches the cell next to it on either side, as in mcedit.
TRIAL("Editor: a click on X closes the window, a click on the star toggles full screen") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    // A click on the bottom edge below an icon is not the icon.
    clicked(one, {58, 17});

    ought(one.modals()->current() == nullptr);
    same(one.many(), std::size_t{2});

    // A dirty file: closing asks and closes nothing until the answer comes. The cell before the
    // icon and the cell after it catch the same way.
    typed(one, "Z");
    clicked(one, {57, 2});

    ought(one.modals()->current() != nullptr);
    same(one.many(), std::size_t{2});

    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);

    clicked(one, {59, 2});

    ought(one.modals()->current() != nullptr);

    // "No": leave, losing the changes.
    ought(pressed(one, U'n'));

    same(one.many(), std::size_t{1});

    // The first window is left, at (0, 1): its star lies in column 53 and catches from 52 to 54.
    (void)one.render({{0, 0}, {80, 24}});

    clicked(one, {54, 1});

    ought(one.windows()->current()->full());
}

// A press on an icon does not start moving: the window stays put, and a release elsewhere is not a
// click, so the window stays open.
TRIAL("Editor: a press on an icon does not drag the window") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    talcite::ui::Window* window = one.windows()->current();

    mouse(one, {58, 2}, talcite::ui::Press::down);

    ought(!window->dragged());

    mouse(one, {40, 10}, talcite::ui::Press::move);
    mouse(one, {40, 10}, talcite::ui::Press::up);

    same(window->seat().at.x, 2);
    same(window->seat().at.y, 1);
    same(one.many(), std::size_t{2});
}

// A double click on the top row toggles full screen; a double click in the text belongs to the
// editor.
TRIAL("Editor: a double click on the top row toggles full screen") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    talcite::ui::Window* window = one.windows()->current();

    talcite::ui::DoubleClickEvent inside{{20, 5}, talcite::ui::Mouse::left};

    (void)one.dispatch(inside);

    ought(!window->full());

    // The left edge is part of the frame too, but not the top.
    talcite::ui::DoubleClickEvent edge{{2, 5}, talcite::ui::Mouse::left};

    (void)one.dispatch(edge);

    ought(!window->full());

    talcite::ui::DoubleClickEvent top{{20, 2}, talcite::ui::Mouse::left};

    (void)one.dispatch(top);

    ought(window->full());
}

// Dragging by the top edge moves the window; meanwhile the frame wears the mode's color and there
// is no corner marker, since the whole frame is in that color.
TRIAL("Editor: dragging by the edge moves the window in the mode's color") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    talcite::ui::Window* window = one.windows()->current();

    mouse(one, {20, 2}, talcite::ui::Press::down);

    ought(window->dragged());

    mouse(one, {30, 6}, talcite::ui::Press::move);

    same(window->seat().at.x, 12);
    same(window->seat().at.y, 5);

    (void)one.render({{0, 0}, {80, 24}});

    same(frame(one, 1)->role(), std::string{"twa.editor.frame.drag"});

    mouse(one, {30, 6}, talcite::ui::Press::up);

    (void)one.render({{0, 0}, {80, 24}});

    same(frame(one, 1)->role(), std::string{"twa.editor.frame.active"});
}

// The colors of the icons and the marker on a skin whose frame roles differ: the icons take the
// color of their window's frame, the marker the mode's color, and while dragging there is no
// marker, because the whole frame has that color and the corner is an ordinary corner.
TRIAL("Editor: icons in the frame's color, the marker in the mode's color and not while dragging") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    const auto tinted = [](std::uint8_t red) {
        talcite::Style made;

        made.foreground.transparent = false;
        made.foreground.red = red;

        return made;
    };

    one.skin(talcite::ui::Skin{{{"twa.editor.frame", tinted(10)},
                                {"twa.editor.frame.active", tinted(20)},
                                {"twa.editor.frame.drag", tinted(30)}}});

    Snapshot made = one.render({{0, 0}, {80, 24}});

    ought(made.at({58, 2}).style == tinted(20));
    ought(made.at({61, 17}).style == tinted(30));
    same(made.at({61, 17}).letter, one.skin().glyph("talcite.line.thin.lower.right"));

    // After switching to the first window (at (0, 1), close in column 56), its icons have the
    // current window's color.
    one.previous();

    made = one.render({{0, 0}, {80, 24}});

    ought(made.at({56, 1}).style == tinted(20));

    // Dragging: no marker, and the corner is the current window's frame corner.
    mouse(one, {20, 1}, talcite::ui::Press::down);

    made = one.render({{0, 0}, {80, 24}});

    ought(one.windows()->current()->dragged());
    same(made.at({59, 16}).letter, one.skin().glyph("talcite.line.twin.lower.right"));
    ought(made.at({59, 16}).style == tinted(30));

    mouse(one, {20, 1}, talcite::ui::Press::up);
}

// --- A full window's icons in the menu bar row ---------------------------------------------------
//
// An 80×24 screen: a full window's icons stand in row 0, in columns 74–79: `[` 74, full screen 75,
// `][` 76–77, close 78, `]` 79.

// A full window has its icons in the menu bar, in the status bar's color; a window that is not full
// has them on its frame, and the bar is empty.
TRIAL("Editor: a full window has icons in the menu bar row") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    one.edit(nook() / "plik.txt");
    ought(edited(loop, one));

    talcite::Style tone;

    tone.foreground.transparent = false;
    tone.foreground.blue = 200;

    one.skin(talcite::ui::Skin{{{"twa.status", tone}}});

    const talcite::ui::Skin& look = one.skin();

    Snapshot made = one.render({{0, 0}, {80, 24}});

    same(made.at({74, 0}).letter, U'[');
    same(made.at({75, 0}).letter, look.glyph("twa.editor.window.full"));
    same(made.at({76, 0}).letter, U']');
    same(made.at({77, 0}).letter, U'[');
    same(made.at({78, 0}).letter, look.glyph("twa.editor.window.close"));
    same(made.at({79, 0}).letter, U']');
    ought(made.at({78, 0}).style == tone);

    one.fullscreen();

    made = one.render({{0, 0}, {80, 24}});

    ought(made.at({74, 0}).letter != U'[' || made.at({79, 0}).letter != U']');
}

// A click on the first three cells toggles full screen, on the last three it closes, asking first
// when the file is dirty. A click on the bar outside the icons does nothing new, and without a full
// window the icons catch nothing.
TRIAL("Editor: the icons in the bar toggle full screen and close") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    talcite::ui::Window* two = one.windows()->current();

    // Both windows are not full: nothing in the bar.
    clicked(one, {76, 0});

    ought(!two->full());
    same(one.many(), std::size_t{2});

    one.fullscreen();

    ought(two->full());

    (void)one.render({{0, 0}, {80, 24}});

    clicked(one, {60, 0});

    ought(two->full());
    same(one.many(), std::size_t{2});

    clicked(one, {74, 0});

    ought(!two->full());

    one.fullscreen();

    (void)one.render({{0, 0}, {80, 24}});

    typed(one, "Z");
    clicked(one, {77, 0});

    ought(one.modals()->current() != nullptr);
    same(one.many(), std::size_t{2});

    ought(pressed(one, U'n'));

    same(one.many(), std::size_t{1});
}

// A full window under one that is not full still has its icons in the bar, as in mcedit, and a
// click on them raises it before doing anything.
TRIAL("Editor: the icons in the bar belong to the top full window, even under one that is not full") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    one.previous();
    one.fullscreen();

    talcite::ui::Window* under = one.windows()->current();

    ought(under->full());

    one.next();

    ought(!under->current());

    (void)one.render({{0, 0}, {80, 24}});

    clicked(one, {76, 0});

    ought(under->current());
    ought(!under->full());
}

// Two full windows: the icons belong to the top one. The right button does nothing; a double click
// is a second click, so after the first one took full screen off the top window, the second hits
// the icons of the one still full, as in mcedit, where every press acts.
TRIAL("Editor: the icons in the bar with two full windows, the right button and a double click") {
    twa::Settings settings;

    talcite::Loop loop;

    EditScreen one{settings};

    pair(loop, one);

    talcite::ui::Window* upper = one.windows()->current();

    one.fullscreen();
    one.previous();

    talcite::ui::Window* lower = one.windows()->current();

    one.fullscreen();
    one.next();

    ought(upper->current() && upper->full() && lower->full());

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::ClickEvent right{{74, 0}, talcite::ui::Mouse::right};

    (void)one.dispatch(right);

    ought(upper->full() && lower->full());

    clicked(one, {74, 0});

    ought(!upper->full());
    ought(lower->full());

    talcite::ui::DoubleClickEvent twice{{74, 0}, talcite::ui::Mouse::left};

    (void)one.dispatch(twice);

    ought(lower->current());
    ought(!lower->full());
}

// Live language change: `tune` builds the menu bar and the key bar from the current `Lang`. It does
// not add to them but builds them anew, so there are as many menus and fields as before.
TRIAL("Editor: tune builds the menus and the key bar from the current language") {
    twa::Settings settings;

    talcite::Loop loop;

    std::error_code why;

    std::filesystem::create_directories(twa::Lang::where(), why);
    std::ofstream{twa::Lang::where() / "xx-PL.json", std::ios::binary}
        << R"({"editmenu":{"file":{"text":"Plik"}},"edit":{"quit":"Wyjdź"}})";

    EditScreen one{settings};

    const std::size_t menus = one.menubar()->menus().size();
    const std::size_t fields = one.keybar()->items().size();

    ought(!anywhere(one.render({{0, 0}, {80, 24}}), "Plik"));

    same(outcome(loop, twa::Lang::instance().read("xx-PL")), std::string{});

    one.tune(one.skin());

    const Snapshot shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Plik"));
    ought(anywhere(shown, "Wyjdź"));
    same(one.menubar()->menus().size(), menus);
    same(one.keybar()->items().size(), fields);

    // Menu items still work after the rebuild: F10 from the bar ends the screen as before.
    int done = 0;

    const talcite::ui::Hook heard_done = one.on<twa::ui::DoneEvent>([&done](twa::ui::DoneEvent&) {
        ++done;

        return true;
    });

    one.keybar()->items().back()->pick();

    same(done, 1);

    std::filesystem::remove(twa::Lang::where() / "xx-PL.json", why);

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// After an action the status line of the window says for a while what was done and under which
// key, as the hint line does on the panels: F3 marks the start of a block. Fullscreen from the
// Window menu has no key, so it says only what it did and how it left the window. The setting
// turns the tips off on this screen too.
TRIAL("Editor: the status line says what an action did and under which key") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    {
        twa::Settings settings;

        EditScreen one{settings};

        one.edit(where / "plik.txt");
        ought(edited(loop, one));

        ought(pressed(one, talcite::ui::Code::f3));
        ought(anywhere(one.render({{0, 0}, {80, 24}}), "Mark block · F3"));

        ought(pressed(one, talcite::ui::Code::f9));
        ought(pressed(one, U'W'));
        ought(pressed(one, U'F'));

        const talcite::Snapshot seen = one.render({{0, 0}, {80, 24}});

        ought(anywhere(seen, one.full() ? "Full screen: on" : "Full screen: off"));
        ought(!anywhere(seen, "Full screen: on ·") && !anywhere(seen, "Full screen: off ·"));
    }

    twa::Settings settings;

    settings.set("appearance", "tips", false);

    EditScreen one{settings};

    one.edit(where / "plik.txt");
    ought(edited(loop, one));

    ought(pressed(one, talcite::ui::Code::f3));
    ought(!anywhere(one.render({{0, 0}, {80, 24}}), "Mark block · F3"));
}
