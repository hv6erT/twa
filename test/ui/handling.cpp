#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/style.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "browse.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "journal.hpp"
#include "mainmenu.hpp"
#include "properties.hpp"
#include "queue.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "workspace.hpp"

// T3a on the screen: Copy to and Move to through the window of the target (a pane clicked beside
// it, the window of the folders with a new folder), the questions of an
// operation in short windows, the trash and erasing, renaming and new folders, the view of the
// queue with the summary at the foot, quitting while operations go on, and entries dropped in the
// middle of a folder view or on a folder's row.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::MouseButton;
using tal::Path;
using tal::Press;
using tal::Spot;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Operation;
using twa::Screen;
using twa::Stage;
using twa::trial::Desk;
using twa::trial::button_said;
using twa::trial::spot_of;

// A home of a folder (with a folder inside) and two files.
void furnish(Desk& desk) {
    desk.make_folder("/home/A");
    desk.make_folder("/home/A/inner");
    desk.write_file("/home/b.txt", "bee");
    desk.write_file("/home/c.txt", "sea!");
}

// Whether something stands at `where` on the disk of `desk`.
bool there(Desk& desk, const char* where) {
    return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value();
}

// The text of the file `where` on the disk of `desk`.
std::string text_of(Desk& desk, const char* where) { return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{where})).value()); }

// A screen over `files`, home at /home, shown on `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene, tal::Port<tal::fs::Files> given) : document(scene.time()), files(std::move(given)) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(files, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes}, tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card shown in the pane numbered `number`.
    [[nodiscard]] FolderCard& folder(std::size_t number) const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[number - 1]->card()); }

    // Lays out `many` panes (two side by side, or three columns), each new one with a card of its
    // own of the home folder; the last becomes active.
    void lay_side_by_side(std::size_t many) const {
        twa::Workspace& space = screen->workspace();
        const std::size_t had = space.panes().size();

        space.lay(many == 2 ? "cols2" : "cols3");

        for (twa::Pane* one : space.panes())
            if (one->cards().empty()) (void)space.add(std::make_shared<FolderCard>(files, Path{"/home"}), *one);

        if (space.panes().size() > had) space.activate(*space.panes().back());
    }

    // The window on top of the screen, of the type `W`, or none.
    template <typename W>
    [[nodiscard]] W* top() const {
        return dynamic_cast<W*>(layers->top());
    }

    tal::Document document;
    tal::Port<tal::fs::Files> files;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;
};

// Settles the loop of `desk` and then the scene.
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
    QUIETED(desk.loop);
}

}

// Beside the window of the target, a click on a pane puts its folder in the field and says so, till
// something is typed; a click in the window, or on a pane of this computer, does not. "Browse…"
// opens the window of the folders, where this computer cannot be chosen and Alt+N makes "New
// folder", then "New folder (2)", in the folder of the current row (one gone meanwhile, where no
// watch tells the tree so, says why not); the folder chosen goes into the field.
TRIAL("Copy to: a pane clicked, Browse… and a new folder") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);
    desk.slow->unwatched = true;

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};

    shown.lay_side_by_side(2);
    QUIETED(desk.loop);
    shown.folder(2).go(Path{"/home/A"});
    QUIETED(desk.loop);
    shown.screen->workspace().activate(*shown.screen->workspace().panes()[0]);
    scene.wait(0ms);
    shown.folder(1).point("b.txt");
    scene.press(Key{U'c', Mods{.alt = true}});
    scene.wait(0ms);

    auto* form = shown.top<twa::DestinationForm>();

    OUGHT(form != nullptr);

    form->field().text = std::string{};
    scene.click({90, 27});
    scene.wait(0ms);

    OUGHT(shown.top<twa::DestinationForm>() == form);
    SAME(*form->field().text, std::string{"/home/A"});
    SAME(*form->note().text, twa::said::forms::from_pane("2"));
    OUGHT(scene.where(twa::said::forms::from_pane("2")).has_value());

    scene.type("x");

    SAME(*form->note().text, std::string{});

    scene.wait(1s);
    scene.click({5, 27});
    scene.wait(0ms);

    SAME(*form->field().text, std::string{"/home"});
    SAME(*form->note().text, twa::said::forms::from_pane("1"));

    scene.type("x");
    scene.wait(1s);
    scene.click({form->area().at.x, form->area().at.y + 2});
    scene.wait(0ms);

    SAME(*form->field().text, std::string{"/homex"});
    SAME(*form->note().text, std::string{});

    shown.folder(2).go(Path{});
    settle(desk, scene);
    scene.wait(1s);
    scene.click({90, 27});
    scene.wait(0ms);

    SAME(*form->field().text, std::string{"/homex"});

    form->field().text = std::string{"/home"};

    const std::optional<Spot> browse = scene.where(twa::said::forms::browse());

    OUGHT(browse.has_value());

    scene.wait(1s);
    scene.click({browse->x + 1, browse->y});
    settle(desk, scene);

    auto* folders = shown.top<twa::BrowseForm>();

    OUGHT(folders != nullptr);
    OUGHT(folders->folders().line(*folders->tree().current).where == Path{"/home"});
    OUGHT(scene.where(twa::said::browse::hint()).has_value());

    const tal::Button* chooser = button_said(*folders, twa::said::browse::pick());

    OUGHT(chooser != nullptr && *chooser->primary);

    const Spot choose{spot_of(*chooser).x + 1, spot_of(*chooser).y};
    const tal::Look able = scene.at(choose).look;

    scene.press(Key{Code::home});
    scene.wait(0ms);

    OUGHT(scene.at(choose).look != able);

    scene.press(Key{Code::enter});
    scene.press(Key{U'n', Mods{.alt = true}});
    settle(desk, scene);

    OUGHT(shown.top<twa::BrowseForm>() == folders);
    OUGHT(!there(desk, "/New folder"));
    SAME(*folders->note().text, std::string{});

    folders->tree().current = *folders->folders().row_of(Path{"/home"});
    scene.press(Key{U'n', Mods{.alt = true}});
    settle(desk, scene);

    OUGHT(there(desk, "/home/New folder"));
    OUGHT(folders->folders().line(*folders->tree().current).where == Path{"/home/New folder"});

    folders->tree().current = *folders->folders().row_of(Path{"/home"});
    scene.press(Key{U'n', Mods{.alt = true}});
    settle(desk, scene);

    OUGHT(there(desk, "/home/New folder (2)"));


    folders->tree().current = tal::wait(desk.loop, folders->folders().reveal(Path{"/home/A/inner"})).value_or(0);
    desk.remove("/home/A/inner");
    scene.press(Key{U'n', Mods{.alt = true}});
    settle(desk, scene);

    OUGHT(!folders->note().text->empty());

    folders->tree().current = folders->folders().row_of(Path{"/home/New folder (2)"}).value_or(0);
    scene.wait(0ms);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(shown.top<twa::DestinationForm>() == form);
    SAME(*form->field().text, std::string{"/home/New folder (2)"});

    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(text_of(desk, "/home/New folder (2)/b.txt"), std::string{"bee"});
}

// Alt+C opens the window of the target with the folder of the other pane in the field; the down
// arrow drops the folders down, each after the number of its pane, a choice puts it in the field;
// Enter copies there. A folder that is not there is made once Create is chosen. Alt+M moves.
TRIAL("Copy to and Move to: the window of the target") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.lay_side_by_side(2);
    QUIETED(desk.loop);
    shown.folder(2).go(Path{"/home/A"});
    QUIETED(desk.loop);
    shown.screen->workspace().activate(*shown.screen->workspace().panes()[0]);
    scene.wait(0ms);
    shown.folder(1).point("b.txt");
    scene.press(Key{U'c', Mods{.alt = true}});
    scene.wait(0ms);

    auto* form = shown.top<twa::DestinationForm>();

    OUGHT(form != nullptr);
    SAME(form != nullptr ? *form->field().text : std::string{}, std::string{"/home/A"});
    OUGHT(scene.where(twa::said::forms::copy_to()).has_value());

    form->field().text = std::string{};
    scene.press(Key{Code::down});
    scene.wait(0ms);

    OUGHT(scene.where("2  /home/A").has_value());

    scene.press(Key{Code::enter});
    scene.wait(0ms);

    SAME(*form->field().text, std::string{"/home/A"});
    OUGHT(shown.top<twa::DestinationForm>() == form);

    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(text_of(desk, "/home/A/b.txt"), std::string{"bee"});
    OUGHT(shown.layers->top() == shown.screen.get());

    shown.folder(1).point("c.txt");
    scene.press(Key{U'm', Mods{.alt = true}});
    scene.wait(0ms);
    shown.top<twa::DestinationForm>()->field().text = std::string{"/home/new"};
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(scene.where(twa::said::forms::missing("/home/new")).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(text_of(desk, "/home/new/c.txt"), std::string{"sea!"});
    OUGHT(!there(desk, "/home/c.txt"));
}

// A clash opens a short window: Enter skips, a letter answers, the tick answers the rest. Esc
// waves the question away; Enter on its row in the view of the queue brings it back.
TRIAL("Questions: short windows, letters, the rest, waved away and back") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);
    desk.make_folder("/work");
    desk.write_file("/work/b.txt", "old");
    desk.write_file("/work/c.txt", "old");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const tal::Port<tal::fs::Files> files{desk.memory};
    twa::Operations& queue = shown.screen->operations();
    const auto entry = [&desk](const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).value(); };

    (void)queue.add(Operation::Kind::copy, files, {entry("/home/b.txt")}, Path{"/work"});
    settle(desk, scene);

    auto* question = shown.top<twa::QuestionForm>();

    OUGHT(question != nullptr);
    OUGHT(scene.where(twa::said::forms::clash_file()).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(text_of(desk, "/work/b.txt"), std::string{"old"});
    OUGHT(queue.all()[0]->stage() == Stage::done);

    (void)queue.add(Operation::Kind::copy, files, {entry("/home/b.txt"), entry("/home/c.txt")}, Path{"/work"});
    settle(desk, scene);
    shown.top<twa::QuestionForm>()->always()->ticked = true;
    scene.press(Key{static_cast<char32_t>(twa::said::forms::answers::both::key())});
    settle(desk, scene);

    OUGHT(queue.all()[1]->stage() == Stage::done);
    SAME(text_of(desk, "/work/b (2).txt"), std::string{"bee"});
    SAME(text_of(desk, "/work/c (2).txt"), std::string{"sea!"});

    const std::shared_ptr<Operation> waved = queue.add(Operation::Kind::copy, files, {entry("/home/b.txt")}, Path{"/work"});

    settle(desk, scene);
    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());
    OUGHT(waved->stage() == Stage::asking);

    scene.press(Key{Code::f7});
    settle(desk, scene);

    auto& view = dynamic_cast<twa::QueueView&>(*shown.screen->workspace().active()->view());

    view.table()->current = view.line_of(*waved);
    view.focus_in();
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(shown.top<twa::QuestionForm>() != nullptr);

    scene.press(Key{static_cast<char32_t>(twa::said::forms::answers::replace::key())});
    settle(desk, scene);

    OUGHT(waved->stage() == Stage::done);
    SAME(text_of(desk, "/work/b.txt"), std::string{"bee"});
}

// Del throws the entry under the cursor into the trash at once; Shift+Del asks first, Cancel
// standing, and erases on Delete.
TRIAL("Trash and erase from the keys") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.folder(1).point("b.txt");
    scene.press(Key{Code::remove});
    settle(desk, scene);

    SAME(desk.memory->trashed(), std::vector<Path>{Path{"/home/b.txt"}});

    shown.folder(1).point("c.txt");
    scene.press(Key{Code::remove, Mods{.shift = true}});
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::forms::erase_title()).has_value());
    OUGHT(shown.layers->top()->has_class("error"));

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(there(desk, "/home/c.txt"));

    scene.press(Key{Code::remove, Mods{.shift = true}});
    scene.wait(0ms);
    scene.press(Key{Code::tab, Mods{.shift = true}});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(!there(desk, "/home/c.txt"));
    SAME(desk.memory->trashed().size(), std::size_t{1});
}

// F2 names the entry anew on the spot: a field over its name, the cursor before its extension,
// the foot saying what works. A wrong name (a slash, a name taken) lights the field and the foot
// says why, Enter doing nothing; a name taken on the disk meanwhile, unknown to the card (its read
// waits while the name is given), is refused after Enter and the field stays. Esc gives up, the
// name as it was and the read that waited shown; the same name ends with nothing done. Ctrl+N puts
// an empty row for a new folder under "..", which Esc takes away again, nothing made; named, the
// folder is made and the cursor lands on it. Both go into the journal of changes (a name left as
// it was does not), which Alt+Z shows, and Ctrl+Z undoes them, the newest first; Ctrl+Y does again
// what was undone last. Alt+Z again picks the card there is.
TRIAL("Rename and New folder") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const auto editor = [&shown] {
        auto* field = dynamic_cast<tal::Field*>(shown.screen->document()->focused());

        return field != nullptr && field->has_class("editor") ? field : nullptr;
    };
    const auto listed = [&shown](const std::string& name) {
        const std::vector<std::string> names = shown.folder(1).names();

        return std::find(names.begin(), names.end(), name) != names.end();
    };

    shown.folder(1).point("b.txt");
    scene.press(Key{Code::f2});
    scene.wait(0ms);

    tal::Field* field = editor();

    OUGHT(field != nullptr);

    if (field == nullptr) return;

    SAME(*field->text, std::string{"b.txt"});
    SAME(*field->cursor, std::size_t{1});
    OUGHT(scene.where(twa::said::naming::rename()).has_value());
    OUGHT(scene.where(twa::said::naming::rename_keys()).has_value());

    field->text = std::string{"a/b"};
    scene.wait(0ms);

    OUGHT(field->has_class("wrong"));
    OUGHT(scene.where(*twa::flaw("a/b")).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(editor() == field);
    OUGHT(there(desk, "/home/b.txt"));

    field->text = std::string{"c.txt"};
    scene.wait(0ms);

    OUGHT(field->has_class("wrong"));
    OUGHT(scene.where(twa::said::naming::taken("c.txt")).has_value());

    scene.press(Key{Code::down});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(editor() == field);
    OUGHT(there(desk, "/home/b.txt"));

    desk.write_file("/home/e.txt", "late");
    settle(desk, scene);
    field->text = std::string{"e.txt"};
    scene.wait(0ms);

    OUGHT(field->has_class("wrong"));
    OUGHT(!listed("e.txt"));

    field->text = std::string{"f.txt"};
    scene.wait(0ms);

    OUGHT(!field->has_class("wrong"));

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(editor() == nullptr);
    OUGHT(!scene.where(twa::said::naming::rename()).has_value());
    OUGHT(listed("e.txt"));
    OUGHT(!there(desk, "/home/f.txt"));
    SAME(std::string{shown.folder(1).current()->where.name()}, std::string{"b.txt"});

    shown.folder(1).point("e.txt");
    scene.press(Key{Code::f2});
    scene.wait(0ms);
    desk.remove("/home/e.txt");
    settle(desk, scene);
    editor()->text = std::string{"g.txt"};
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(editor() != nullptr && editor()->has_class("wrong"));
    OUGHT(!there(desk, "/home/g.txt"));

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(!listed("e.txt"));

    shown.folder(1).point("b.txt");
    scene.press(Key{Code::f2});
    scene.wait(0ms);
    editor()->text = std::string{"d.txt"};
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(editor() == nullptr);
    SAME(text_of(desk, "/home/d.txt"), std::string{"bee"});
    SAME(std::string{shown.folder(1).current()->where.name()}, std::string{"d.txt"});

    scene.press(Key{Code::f2});
    scene.wait(0ms);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(editor() == nullptr);

    const std::size_t rows = shown.folder(1).rows()->rows();

    scene.press(Key{U'n', Mods{.ctrl = true}});
    scene.wait(0ms);

    OUGHT(editor() != nullptr);
    SAME(shown.folder(1).rows()->rows(), rows + 1);
    SAME(*editor()->hint, twa::said::browse::new_folder());
    OUGHT(scene.where(twa::said::naming::make_keys(twa::said::browse::new_folder())).has_value());

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(editor() == nullptr);
    SAME(shown.folder(1).rows()->rows(), rows);
    OUGHT(!there(desk, ("/home/" + twa::said::browse::new_folder()).c_str()));

    scene.press(Key{U'n', Mods{.ctrl = true}});
    scene.wait(0ms);
    scene.type("made");
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(there(desk, "/home/made"));
    SAME(std::string{shown.folder(1).current()->where.name()}, std::string{"made"});
    SAME(shown.screen->journal().records().size(), std::size_t{2});

    scene.press(Key{U'z', Mods{.alt = true}});
    settle(desk, scene);

    OUGHT(dynamic_cast<twa::JournalCard*>(shown.screen->workspace().active()->card()) != nullptr);
    OUGHT(scene.where(twa::said::journal::make("/home/made")).has_value());
    OUGHT(scene.where(twa::said::journal::rename("b.txt", "d.txt")).has_value());

    scene.press(Key{U'z', Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(!there(desk, "/home/made"));

    scene.press(Key{U'z', Mods{.ctrl = true}});
    settle(desk, scene);

    SAME(text_of(desk, "/home/b.txt"), std::string{"bee"});
    OUGHT(!there(desk, "/home/d.txt"));

    scene.press(Key{U'y', Mods{.ctrl = true}});
    settle(desk, scene);

    SAME(text_of(desk, "/home/d.txt"), std::string{"bee"});
    OUGHT(!there(desk, "/home/made"));

    scene.press(Key{U'y', Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(there(desk, "/home/made"));

    scene.press(Key{U'z', Mods{.alt = true}});
    settle(desk, scene);

    SAME(shown.screen->workspace().cards().size(), std::size_t{2});
}

// The names refused: everywhere an empty one, "." and "..", a slash; on Windows also the letters
// <>:"|?*\, a dot or a space at the end, and the names of devices even with an extension.
TRIAL("Names: what is refused, here and on Windows") {
    OUGHT(twa::flaw("", false).has_value());
    OUGHT(twa::flaw("..", false).has_value());
    OUGHT(twa::flaw("a/b", false).has_value());
    OUGHT(!twa::flaw("a:b", false).has_value());
    OUGHT(twa::flaw("a:b", true).has_value());
    OUGHT(twa::flaw("a?", true).has_value());
    OUGHT(twa::flaw("name.", true).has_value());
    OUGHT(twa::flaw("name ", true).has_value());
    OUGHT(twa::flaw("con", true).has_value());
    OUGHT(twa::flaw("Lpt1.txt", true).has_value());
    OUGHT(!twa::flaw("console.txt", true).has_value());
    OUGHT(!twa::flaw("zażółć gęślą jaźń.txt", true).has_value());
}

// Ctrl+Q while an operation goes on brings the view of the queue forward and asks shortly: Back
// keeps everything; Quit when done quits once it ends. The summary at the foot tells it (on a
// screen wide enough for it beside the commands there).
TRIAL("Quitting while operations go on, and the summary") {
    Desk desk;
    Scene scene{{.screen = {150, 30}}};

    furnish(desk);
    desk.slow->freeze();

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};
    int quits = 0;
    const tal::Hook quitting = shown.screen->on<twa::Quit>([&quits](twa::Quit&) { ++quits; });

    shown.folder(1).point("b.txt");
    scene.press(Key{Code::remove});
    settle(desk, scene);

    OUGHT(scene.row(29).find(twa::said::operations::trash_named("b.txt")) != std::string::npos);

    const std::optional<Spot> foot = scene.where(twa::said::commands::queue());

    OUGHT(foot.has_value());

    scene.point(*foot);
    settle(desk, scene);

    OUGHT(dynamic_cast<twa::QueueView*>(shown.screen->workspace().active()->view()) == nullptr);

    scene.click(*foot);
    settle(desk, scene);

    OUGHT(dynamic_cast<twa::QueueView*>(shown.screen->workspace().active()->view()) != nullptr);
    OUGHT(scene.where("── " + twa::said::operations::group_running() + " ──").has_value());

    shown.screen->workspace().activate(*shown.screen->workspace().panes()[0]);
    scene.wait(0ms);

    scene.press(Key{U'q', Mods{.ctrl = true}});
    settle(desk, scene);

    SAME(quits, 0);
    OUGHT(scene.where(twa::said::forms::running(1, "1")).has_value());
    OUGHT(dynamic_cast<twa::QueueView*>(shown.screen->workspace().active()->view()) != nullptr);

    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(quits, 0);
    OUGHT(shown.layers->top() == shown.screen.get());

    scene.press(Key{U'q', Mods{.ctrl = true}});
    scene.wait(0ms);
    scene.press(Key{Code::tab, Mods{.shift = true}});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(quits, 0);

    desk.slow->thaw();
    settle(desk, scene);

    SAME(quits, 1);
    OUGHT(scene.row(29).find(twa::said::operations::trash_named("b.txt")) == std::string::npos);
    OUGHT(scene.row(29).find(twa::said::operations::ended_trash_named("b.txt")) != std::string::npos);
}

// Entries carried to the middle of a folder view of another folder open a small menu there; Copy
// here copies them in. Neither their own folder nor a folder inside one of them takes them, nor
// this computer, which "Copy to…" does not offer either.
TRIAL("Entries dropped in the middle of a folder view") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.lay_side_by_side(2);
    QUIETED(desk.loop);
    shown.folder(2).go(Path{"/home/A"});
    settle(desk, scene);

    const std::optional<Spot> b = scene.where("b.txt");

    OUGHT(b.has_value());

    shown.document.mouse(Press::down, MouseButton::left, *b);
    shown.document.mouse(Press::move, MouseButton::left, Spot{b->x + 3, b->y + 2});
    shown.document.mouse(Press::move, MouseButton::left, Spot{25, 15});

    OUGHT(!shown.screen->workspace().panes()[0]->states().has(tal::State::drag));

    shown.document.mouse(Press::move, MouseButton::left, Spot{75, 15});

    OUGHT(shown.screen->workspace().panes()[1]->states().has(tal::State::drag));

    shown.document.mouse(Press::up, MouseButton::left, Spot{75, 15});
    settle(desk, scene);

    OUGHT(scene.where(twa::said::forms::here_copy::text()).has_value());

    scene.press(Key{static_cast<char32_t>(twa::said::forms::here_copy::key())});
    settle(desk, scene);

    SAME(text_of(desk, "/home/A/b.txt"), std::string{"bee"});

    shown.folder(1).point("A");
    scene.wait(0ms);

    const int folder_row = b->y - 1;

    shown.document.mouse(Press::down, MouseButton::left, Spot{2, folder_row});
    shown.document.mouse(Press::move, MouseButton::left, Spot{5, folder_row + 2});
    shown.document.mouse(Press::move, MouseButton::left, Spot{75, 15});

    OUGHT(shown.document.carried() != nullptr);
    OUGHT(!shown.screen->workspace().panes()[1]->states().has(tal::State::drag));

    shown.document.mouse(Press::up, MouseButton::left, Spot{75, 15});
    settle(desk, scene);

    OUGHT(!scene.where(twa::said::forms::here_copy::text()).has_value());
    shown.folder(2).go(Path{});
    settle(desk, scene);
    shown.folder(1).point("b.txt");
    scene.wait(0ms);

    const std::optional<Spot> again = scene.where("b.txt");

    OUGHT(again.has_value());

    shown.document.mouse(Press::down, MouseButton::left, *again);
    shown.document.mouse(Press::move, MouseButton::left, Spot{again->x + 3, again->y + 2});
    shown.document.mouse(Press::move, MouseButton::left, Spot{75, 15});

    OUGHT(shown.document.carried() != nullptr);
    OUGHT(!shown.screen->workspace().panes()[1]->states().has(tal::State::drag));

    shown.document.mouse(Press::up, MouseButton::left, Spot{75, 15});
    settle(desk, scene);

    OUGHT(!scene.where(twa::said::forms::here_copy::text()).has_value());

    shown.screen->workspace().activate(*shown.screen->workspace().panes()[0]);
    scene.press(Key{U'c', Mods{.alt = true}});
    settle(desk, scene);

    const auto* going = shown.top<twa::DestinationForm>();

    OUGHT(going != nullptr);

    for (const twa::Offer& one : going->offered()) OUGHT(!one.path.empty());
}

// Entries carried over the row of a folder light it green and, dropped there, open the small menu
// with that folder as the target: a folder in the pane's own view, a link to a folder going where
// it leads, ".." the folder above. Neither the folder the entries lie in, nor one of them or a
// folder inside one, takes them: such a row stays dark and takes nothing, and a drop there does
// nothing; nor does a view of other files. Off the rows the pane takes them as before; Escape ends
// the carrying with no row lit and no pane veiled. Rows read anew while carrying put the light out,
// and a drop then does nothing.
TRIAL("Entries dropped on a folder's row") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);
    (void)tal::wait(desk.loop, desk.memory->link(Path{"/home/near"}, Path{"A/inner"}));

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    twa::Workspace& space = shown.screen->workspace();

    shown.lay_side_by_side(2);
    QUIETED(desk.loop);
    shown.folder(2).go(Path{"/home/A"});
    settle(desk, scene);

    auto& left = dynamic_cast<twa::FolderView&>(*space.panes()[0]->view());
    auto& right = dynamic_cast<twa::FolderView&>(*space.panes()[1]->view());
    const std::optional<Spot> up = scene.where("..");

    OUGHT(up.has_value());

    const auto at = [&shown, &up](std::size_t pane, std::string_view name) {
        const std::vector<std::string> names = shown.folder(pane).names();
        const auto row = static_cast<int>(std::find(names.begin(), names.end(), name) - names.begin());

        return Spot{pane == 1 ? 2 : 52, up->y + row};
    };
    const auto carry = [&shown, &scene](Spot from, Spot to) {
        scene.wait(1s);
        shown.document.mouse(Press::down, MouseButton::left, from);
        shown.document.mouse(Press::move, MouseButton::left, Spot{from.x + 3, from.y + 2});
        shown.document.mouse(Press::move, MouseButton::left, to);
    };
    const std::optional<tal::Color> green{tal::Color{0x1e, 0x3a, 0x2c}};
    const Spot a = at(1, "A");

    carry(at(1, "b.txt"), a);
    scene.wait(0ms);

    SAME(left.aimed(), std::optional<std::size_t>{1});
    OUGHT(!right.aimed().has_value());
    OUGHT(scene.at(a).look.bold);
    OUGHT(!space.panes()[0]->receiving());
    OUGHT(space.panes()[0]->states().has(tal::State::drag));

    for (int x = 1; x < 49; ++x) SAME(scene.at(Spot{x, a.y}).look.paper, green);

    shown.document.mouse(Press::move, MouseButton::left, at(1, "near"));
    scene.wait(0ms);

    SAME(left.aimed(), std::optional<std::size_t>{2});
    SAME(scene.at(at(1, "near")).look.paper, green);
    OUGHT(scene.at(a).look.paper != green);

    shown.document.mouse(Press::move, MouseButton::left, at(2, "inner"));
    scene.wait(0ms);

    SAME(right.aimed(), std::optional<std::size_t>{1});
    OUGHT(!left.aimed().has_value());
    OUGHT(!space.panes()[1]->receiving());
    OUGHT(scene.at(at(1, "near")).look.paper != green);

    shown.document.mouse(Press::move, MouseButton::left, a);
    scene.wait(0ms);

    OUGHT(!right.aimed().has_value());
    SAME(scene.at(a).look.paper, green);

    shown.document.mouse(Press::up, MouseButton::left, a);
    settle(desk, scene);

    OUGHT(!left.aimed().has_value());
    OUGHT(scene.at(a).look.paper != green);
    OUGHT(scene.where(twa::said::forms::here_copy::text()).has_value());

    scene.press(Key{static_cast<char32_t>(twa::said::forms::here_copy::key())});
    settle(desk, scene);

    SAME(text_of(desk, "/home/A/b.txt"), std::string{"bee"});

    carry(at(1, "c.txt"), at(1, "near"));

    SAME(left.aimed(), std::optional<std::size_t>{2});

    shown.document.mouse(Press::up, MouseButton::left, at(1, "near"));
    settle(desk, scene);
    scene.press(Key{static_cast<char32_t>(twa::said::forms::here_move::key())});
    settle(desk, scene);

    SAME(text_of(desk, "/home/A/inner/c.txt"), std::string{"sea!"});
    OUGHT(!there(desk, "/home/c.txt"));

    carry(at(1, "b.txt"), at(2, ".."));

    OUGHT(shown.document.carried() != nullptr);
    OUGHT(!right.aimed().has_value());
    OUGHT(!space.panes()[1]->receiving());
    OUGHT(!space.panes()[1]->states().has(tal::State::drag));

    shown.document.mouse(Press::move, MouseButton::left, Spot{75, 15});

    OUGHT(space.panes()[1]->receiving());
    OUGHT(!right.aimed().has_value());

    shown.document.mouse(Press::move, MouseButton::left, a);

    OUGHT(!space.panes()[1]->receiving());
    SAME(left.aimed(), std::optional<std::size_t>{1});

    scene.press(Key{Code::escape});

    OUGHT(shown.document.carried() == nullptr);
    OUGHT(!left.aimed().has_value());

    carry(at(1, "b.txt"), Spot{75, 15});

    OUGHT(space.panes()[1]->receiving());

    scene.press(Key{Code::escape});

    OUGHT(!space.panes()[1]->receiving());

    carry(a, a);

    OUGHT(shown.document.carried() != nullptr);
    OUGHT(!left.aimed().has_value());
    OUGHT(!space.panes()[0]->states().has(tal::State::drag));

    shown.document.mouse(Press::move, MouseButton::left, at(2, "inner"));

    OUGHT(!right.aimed().has_value());
    OUGHT(!space.panes()[1]->states().has(tal::State::drag));

    shown.document.mouse(Press::move, MouseButton::left, at(2, ".."));

    OUGHT(!right.aimed().has_value());
    OUGHT(!space.panes()[1]->states().has(tal::State::drag));

    shown.document.mouse(Press::up, MouseButton::left, at(2, ".."));
    settle(desk, scene);

    OUGHT(!scene.where(twa::said::forms::here_copy::text()).has_value());

    carry(at(2, "inner"), at(2, ".."));

    SAME(right.aimed(), std::optional<std::size_t>{0});

    shown.document.mouse(Press::up, MouseButton::left, at(2, ".."));
    settle(desk, scene);
    scene.press(Key{static_cast<char32_t>(twa::said::forms::here_move::key())});
    settle(desk, scene);

    SAME(text_of(desk, "/home/inner/c.txt"), std::string{"sea!"});
    OUGHT(!there(desk, "/home/A/inner"));

    (void)space.add(std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.slow}, Path{"/home"}), *space.panes()[1]);
    settle(desk, scene);
    carry(at(1, "b.txt"), at(2, "A"));

    OUGHT(shown.document.carried() != nullptr);
    OUGHT(!dynamic_cast<twa::FolderView&>(*space.panes()[1]->view()).aimed().has_value());
    OUGHT(!space.panes()[1]->states().has(tal::State::drag));

    scene.press(Key{Code::escape});
    carry(at(1, "b.txt"), at(1, ".."));

    SAME(left.aimed(), std::optional<std::size_t>{0});

    shown.folder(1).go(Path{"/home/A"});
    QUIETED(desk.loop);

    OUGHT(!left.aimed().has_value());

    shown.document.mouse(Press::up, MouseButton::left, at(1, ".."));
    settle(desk, scene);

    OUGHT(!scene.where(twa::said::forms::here_copy::text()).has_value());
}

// An entry carried away unmarked becomes the only one marked, its name by the pointer, its row in
// the part "source" while it is carried. While it is carried the foot of the screen is the trash
// ("To the trash"); the words by the pointer say where a drop sends it: over a folder's row, or a
// pane that takes the entry, that folder (in the tone "target"); over the trash, the trash and how
// large (in the tone "remove"); over nothing that takes it, the name alone. Dropped on the trash it
// goes there as by Del, and the foot of the screen comes back, as it does after Esc. Carried
// straight onto the foot and dropped in the same frame, it goes to the trash too (W8m).
TRIAL("Entries carried: marked, named, offered, and thrown to the trash at the foot") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.lay_side_by_side(2);
    QUIETED(desk.loop);
    shown.folder(2).go(Path{"/home/A"});
    settle(desk, scene);

    const auto carried = [&shown] { return shown.document.carried() != nullptr ? shown.document.carried()->said() : std::string{}; };
    const auto tone = [&shown] { return shown.document.carried() != nullptr ? shown.document.carried()->tone() : std::string{}; };
    const auto part_of = [&shown](std::string_view name) {
        const twa::FolderCard& card = shown.folder(1);
        const std::vector<std::string> names = card.names();
        const auto row = static_cast<std::size_t>(std::find(names.begin(), names.end(), name) - names.begin());

        return card.rows()->entry(row, 0).part;
    };
    const auto marked = [&shown] {
        std::vector<std::string> made;

        for (const tal::fs::Entry& one : shown.folder(1).marked()) made.emplace_back(one.where.name());

        return made;
    };

    shown.folder(1).point("c.txt");
    shown.folder(1).toggle();

    const std::optional<Spot> b = scene.where("b.txt");

    OUGHT(b.has_value());

    const std::optional<Spot> a = Spot{b->x, b->y - 1};

    shown.document.mouse(Press::down, MouseButton::left, *b);
    shown.document.mouse(Press::move, MouseButton::left, Spot{b->x + 3, b->y + 2});
    scene.wait(0ms);

    SAME(marked(), std::vector<std::string>{"b.txt"});
    OUGHT(scene.row(b->y + 2).find(" b.txt ") != std::string::npos);
    OUGHT(scene.row(29).find(twa::said::bin::trash()) != std::string::npos);
    OUGHT(scene.row(29).find("F8") == std::string::npos);

    shown.document.mouse(Press::move, MouseButton::left, *a);

    SAME(carried(), twa::said::drag::toward("b.txt", "A"));
    SAME(tone(), std::string{"target"});

    shown.document.mouse(Press::move, MouseButton::left, Spot{75, 15});

    SAME(carried(), twa::said::drag::toward("b.txt", "A"));

    shown.document.mouse(Press::move, MouseButton::left, Spot{5, 29});
    scene.wait(0ms);

    OUGHT(scene.row(29).find(twa::said::bin::trash()) != std::string::npos);
    SAME(carried(), twa::said::drag::toward("b.txt", twa::said::drag::sized(twa::said::drag::trash(), tal::text::size(3))));
    SAME(tone(), std::string{"remove"});

    shown.document.mouse(Press::move, MouseButton::left, Spot{5, 0});

    SAME(carried(), std::string{"b.txt"});
    SAME(tone(), std::string{});

    shown.document.mouse(Press::move, MouseButton::left, Spot{5, 29});

    shown.document.mouse(Press::up, MouseButton::left, Spot{5, 29});
    settle(desk, scene);

    SAME(desk.memory->trashed(), std::vector<Path>{Path{"/home/b.txt"}});
    OUGHT(scene.row(29).find("F8") != std::string::npos);
    OUGHT(scene.row(29).find(twa::said::bin::trash()) == std::string::npos);

    const std::optional<Spot> c = scene.where("c.txt");

    scene.wait(1s);
    shown.document.mouse(Press::down, MouseButton::left, *c);
    shown.document.mouse(Press::move, MouseButton::left, Spot{c->x + 3, c->y + 2});
    scene.wait(0ms);

    OUGHT(scene.row(29).find(twa::said::bin::trash()) != std::string::npos);
    SAME(part_of("c.txt"), std::string{"source"});

    scene.press(Key{Code::escape});
    scene.wait(0ms);

    OUGHT(scene.row(29).find("F8") != std::string::npos);
    OUGHT(there(desk, "/home/c.txt"));
    SAME(part_of("c.txt"), std::string{});

    // Carried straight onto the foot and dropped there in the same frame: the foot is the bin
    // already, though the screen was not drawn since.
    scene.wait(1s);
    shown.document.mouse(Press::down, MouseButton::left, *c);
    shown.document.mouse(Press::move, MouseButton::left, Spot{c->x + 3, c->y + 2});
    shown.document.mouse(Press::move, MouseButton::left, Spot{5, 29});
    shown.document.mouse(Press::up, MouseButton::left, Spot{5, 29});
    settle(desk, scene);

    SAME(desk.memory->trashed(), (std::vector<Path>{Path{"/home/b.txt"}, Path{"/home/c.txt"}}));
}

// Entries resting over a folder's row that takes them fill it from the left, the words by the
// pointer saying the folder is about to open (⧗); after 800 ms the view goes into it, the load
// still carried. Moving to another row before that gives the wait up.
TRIAL("Entries carried: a folder opens after a while under them") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const auto carried = [&shown] { return shown.document.carried() != nullptr ? shown.document.carried()->said() : std::string{}; };
    const std::optional<Spot> b = scene.where("b.txt");
    const std::optional<Spot> a = scene.where("A");
    const std::optional<Spot> c = scene.where("c.txt");

    OUGHT(b.has_value() && a.has_value() && c.has_value());

    shown.document.mouse(Press::down, MouseButton::left, *b);
    shown.document.mouse(Press::move, MouseButton::left, Spot{b->x + 3, b->y + 2});
    shown.document.mouse(Press::move, MouseButton::left, *a);
    scene.wait(300ms);

    SAME(carried(), twa::said::drag::held(twa::said::drag::toward("b.txt", "A")));

    shown.document.mouse(Press::move, MouseButton::left, *c);
    scene.wait(1s);

    SAME(shown.folder(1).folder(), Path{"/home"});
    SAME(carried(), std::string{"b.txt"});

    shown.document.mouse(Press::move, MouseButton::left, *a);

    for (int step = 0; step < 4; ++step) scene.wait(100ms);

    SAME(carried(), twa::said::drag::held(twa::said::drag::toward("b.txt", "A")));
    SAME(scene.at(Spot{2, a->y}).look.paper, scene.at(Spot{3, a->y}).look.paper);
    OUGHT(scene.at(Spot{80, a->y}).look.paper != scene.at(Spot{2, a->y}).look.paper);

    for (int step = 0; step < 4; ++step) scene.wait(100ms);

    settle(desk, scene);

    SAME(shown.folder(1).folder(), Path{"/home/A"});
    OUGHT(shown.document.carried() != nullptr);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(shown.document.carried() == nullptr);
}

// Copy, Cut and Paste go through the clipboard of the system: Copy gives the paths (never the way
// up) and the foot of the screen says so, plainly, a click there opening nothing; Paste copies into
// the folder of the active pane, and again; a copy pasted where it lies asks only Keep both, Skip
// or Abort. Cut greys the rows of the paths at once, in every folder card and in one shown later,
// a folder too but never the way up; pasted where they lie it does nothing, pasted elsewhere it
// moves them and empties the clipboard. What another program put there pastes too, and twa forgets
// what it gave; a folder pasted into itself, or a path that is gone, meets the trouble of the
// operation, and the foot then tells of the operations. Showing other cards leaves the rows be.
// This computer takes nothing; the menu of an entry has all three.
TRIAL("Copy, cut and paste through the clipboard") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    twa::Workspace& space = shown.screen->workspace();
    twa::Operations& queue = shown.screen->operations();
    const tal::Port<tal::fs::Files> files{desk.memory};
    const std::optional<tal::Color> accent{tal::Color{0x5c, 0xb8, 0xe0}};
    const auto press = [&desk, &scene](char32_t letter) {
        scene.press(Key{letter, Mods{.ctrl = true}});
        settle(desk, scene);
    };
    const auto part_of = [&shown](std::size_t pane, std::string_view name) {
        const FolderCard& card = shown.folder(pane);
        const std::vector<std::string> names = card.names();
        const auto row = static_cast<std::size_t>(std::find(names.begin(), names.end(), name) - names.begin());

        return card.rows()->entry(row, 0).part;
    };
    const auto queued = [&space] {
        const std::vector<twa::Card*> all = space.cards();

        return std::any_of(all.begin(), all.end(), [](twa::Card* one) { return dynamic_cast<twa::QueueCard*>(one) != nullptr; });
    };

    shown.lay_side_by_side(2);
    QUIETED(desk.loop);
    shown.folder(2).go(Path{"/home/A"});
    space.activate(*space.panes()[0]);
    shown.folder(1).point("..");
    settle(desk, scene);
    press(U'c');

    OUGHT(!desk.clipboard->files.has_value());

    shown.folder(1).point("b.txt");
    scene.wait(0ms);
    press(U'c');

    const std::string one = twa::said::clipboard::items(1, "1");
    const std::optional<Spot> held = scene.where(twa::said::clipboard::copied(one));

    OUGHT(desk.clipboard->files == (tal::Handed{{Path{"/home/b.txt"}}, tal::Handing::copy}));
    OUGHT(held.has_value());
    OUGHT(scene.at(*held).look.ink != accent);
    SAME(part_of(1, "b.txt"), std::string{});

    scene.click(*held);
    settle(desk, scene);

    OUGHT(!queued());

    space.activate(*space.panes()[1]);
    press(U'v');

    SAME(text_of(desk, "/home/A/b.txt"), std::string{"bee"});
    OUGHT(scene.where(twa::said::operations::ended_copy_named("b.txt", "/home/A")).has_value());

    scene.wait(std::chrono::seconds{10});
    settle(desk, scene);

    OUGHT(scene.where(twa::said::clipboard::copied(one)).has_value());

    space.activate(*space.panes()[0]);
    press(U'v');

    OUGHT(queue.all().back()->question().has_value());
    OUGHT(queue.all().back()->question()->offered == (std::vector<twa::Answer>{twa::Answer::both, twa::Answer::skip, twa::Answer::abort}));

    scene.press(Key{static_cast<char32_t>(twa::said::forms::answers::both::key())});
    settle(desk, scene);

    SAME(text_of(desk, "/home/b (2).txt"), std::string{"bee"});

    shown.folder(1).point("c.txt");
    scene.wait(0ms);
    press(U'x');

    const std::optional<Spot> c = scene.where("c.txt");

    OUGHT(c.has_value());
    OUGHT(desk.clipboard->files == (tal::Handed{{Path{"/home/c.txt"}}, tal::Handing::cut}));
    OUGHT(scene.where(twa::said::clipboard::cut(one)).has_value());
    OUGHT(scene.at(*c).look.ink == (std::optional<tal::Color>{tal::Color{0x9a, 0xa3, 0xb2}}));
    SAME(part_of(1, "c.txt"), std::string{"cut"});
    SAME(part_of(1, "b.txt"), std::string{});
    SAME(part_of(1, "A"), std::string{"folder"});

    int told = 0;
    const tal::Hook heard = shown.folder(1).rows()->on<tal::Changes>([&told](tal::Changes&) { ++told; });

    space.activate(*space.panes()[1]);
    space.activate(*space.panes()[0]);
    settle(desk, scene);

    SAME(told, 0);

    const auto later = std::make_shared<FolderCard>(files, Path{"/home"});

    (void)space.add(later, *space.panes()[1]);
    settle(desk, scene);

    SAME(part_of(2, "c.txt"), std::string{"cut"});

    (void)space.close(*later);
    space.activate(*space.panes()[0]);
    shown.folder(1).point("b.txt");
    scene.wait(0ms);

    OUGHT(scene.at(*c).look.ink == (std::optional<tal::Color>{tal::Color{0x6f, 0x76, 0x84}}));

    const std::size_t had = queue.all().size();

    press(U'v');

    SAME(queue.all().size(), had);
    OUGHT(there(desk, "/home/c.txt"));
    OUGHT(desk.clipboard->files == (tal::Handed{{Path{"/home/c.txt"}}, tal::Handing::cut}));

    space.activate(*space.panes()[1]);
    press(U'v');

    SAME(text_of(desk, "/home/A/c.txt"), std::string{"sea!"});
    OUGHT(!there(desk, "/home/c.txt"));
    OUGHT(desk.clipboard->files == tal::Handed{});
    OUGHT(!scene.where(twa::said::clipboard::cut(one)).has_value());
    SAME(part_of(2, "c.txt"), std::string{});

    shown.folder(2).point("c.txt");
    scene.wait(0ms);
    press(U'c');

    OUGHT(scene.where(twa::said::clipboard::copied(one)).has_value());

    desk.clipboard->files = tal::Handed{{Path{"/home/A/inner"}}, tal::Handing::copy};
    space.activate(*space.panes()[0]);
    press(U'v');

    OUGHT(there(desk, "/home/inner"));
    OUGHT(!scene.where(twa::said::clipboard::copied(one)).has_value());

    shown.folder(1).point("A");
    scene.wait(0ms);
    press(U'x');

    SAME(part_of(1, "A"), std::string{"cut"});

    shown.folder(2).go(Path{"/home/A/inner"});
    settle(desk, scene);

    SAME(part_of(2, ".."), std::string{"folder"});

    shown.folder(2).go(Path{"/home/A"});
    desk.clipboard->files = tal::Handed{{Path{"/home/A"}}, tal::Handing::copy};
    space.activate(*space.panes()[1]);
    press(U'v');

    OUGHT(queue.all().back()->question().has_value());
    SAME(queue.all().back()->question()->trouble, twa::said::operations::inside("/home/A"));

    scene.press(Key{static_cast<char32_t>(twa::said::forms::answers::skip::key())});
    settle(desk, scene);
    desk.clipboard->files = tal::Handed{{Path{"/home/none.txt"}}, tal::Handing::copy};
    press(U'v');

    // The foot elides a long summary at its end: its beginning says enough.
    const std::optional<Spot> summary = scene.where(twa::described(*queue.all().back()).substr(0, 16));

    OUGHT(queue.all().back()->question().has_value());
    SAME(queue.all().back()->question()->concern, twa::Question::Concern::trouble);
    OUGHT(summary.has_value());
    OUGHT(summary.has_value() && scene.at(*summary).look.ink == (std::optional<tal::Color>{tal::Color{0xf0, 0xc0, 0x70}}));

    scene.press(Key{static_cast<char32_t>(twa::said::forms::answers::skip::key())});
    settle(desk, scene);
    space.activate(*space.panes()[0]);
    shown.folder(1).go(Path{});
    settle(desk, scene);

    const std::size_t before = queue.all().size();

    press(U'v');

    SAME(queue.all().size(), before);

    shown.folder(1).go(Path{"/home"});
    settle(desk, scene);

    const std::optional<Spot> up = scene.where("..");
    const std::vector<std::string> names = shown.folder(1).names();

    OUGHT(up.has_value());

    const Spot b{2, up->y + static_cast<int>(std::find(names.begin(), names.end(), "b.txt") - names.begin())};

    scene.click(b, MouseButton::right);
    settle(desk, scene);

    OUGHT(scene.where("⎘").has_value());

    scene.press(Key{U'x', Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(desk.clipboard->files == (tal::Handed{{Path{"/home/b.txt"}}, tal::Handing::cut}));
    OUGHT(!scene.where("⎘").has_value());

    scene.wait(1s);
    scene.click(b, MouseButton::right);
    settle(desk, scene);
    scene.press(Key{Code::end});
    scene.press(Key{Code::down});
    scene.press(Key{Code::right});
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(desk.clipboard->files == (tal::Handed{{Path{"/home/b.txt"}}, tal::Handing::copy}));

    scene.wait(1s);
    scene.click(b, MouseButton::right);
    settle(desk, scene);
    scene.wait(1s);
    scene.click(*scene.where("⎘"));
    settle(desk, scene);

    OUGHT(queue.all().back()->question().has_value());
}

// The menu of an entry under the right button holds the commands as the menus of the bar do, each
// with its icon, its key on the right and a letter of its own (no two alike): Open, Open in, Open
// with and Edit (not for a folder), Preview, Properties (a folder Folder sizes after it); Copy to,
// Move to, Make a link, New folder; Copy path, Copy name; Erase with the icon of danger; Select
// shown, Unselect shown, Invert selection. At its foot the strip of icons: Cut, Copy, Paste,
// Rename, To the trash. It opens under the row clicked, which stays in sight, and over it where
// there is no room below. Below the last row the folder's own menu: New folder, New file, Refresh,
// Folder sizes, Copy path (of the folder) and the properties of the folder, which open in the pane
// beside, Paste alone in the strip (greyed while the clipboard holds nothing). A name edited on the
// spot is given as the focus leaves it (a click on the other pane).
TRIAL("Menus under the right button, of an entry and of the folder; a name given as the focus leaves") {
    Desk desk;
    Scene scene{{.screen = {100, 40}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const std::optional<Spot> up = scene.where("..");

    OUGHT(up.has_value());

    if (!up) return;

    const std::vector<std::string> names = shown.folder(1).names();
    const auto row_of = [&](const std::string& name) { return up->y + static_cast<int>(std::find(names.begin(), names.end(), name) - names.begin()); };
    const auto line_of = [&scene](const std::string& said) {
        const std::optional<Spot> at = scene.where(said);

        return at ? scene.row(at->y) : std::string{};
    };

    scene.click(Spot{2, row_of("b.txt")}, MouseButton::right);
    settle(desk, scene);

    SAME(std::string{shown.folder(1).current()->where.name()}, std::string{"b.txt"});
    SAME(scene.where(twa::said::commands::open())->y, row_of("b.txt") + 2);
    OUGHT(line_of(twa::said::commands::copy_to()).find("Alt+C") != std::string::npos);
    OUGHT(line_of(twa::said::commands::copy_to()).find("⇉") != std::string::npos);
    OUGHT(line_of(twa::said::commands::erase()).find("⊘") != std::string::npos);
    OUGHT(scene.where(twa::said::commands::open_with()).has_value());
    OUGHT(scene.where(twa::said::commands::folder_new()).has_value());
    OUGHT(!scene.where(twa::said::commands::rename()).has_value());
    OUGHT(!scene.where(twa::said::commands::trash()).has_value());
    OUGHT(scene.where(twa::said::commands::open())->y < scene.where(twa::said::commands::copy_to())->y);
    OUGHT(scene.where(twa::said::commands::copy_to())->y < scene.where(twa::said::commands::folder_new())->y);
    OUGHT(scene.where(twa::said::commands::folder_new())->y < scene.where(twa::said::commands::erase())->y);
    OUGHT(scene.where(twa::said::commands::erase())->y < scene.where(twa::said::commands::select_shown())->y);
    OUGHT(scene.where(twa::said::commands::select_shown())->y < scene.where(twa::said::commands::unselect_shown())->y);
    OUGHT(scene.where(twa::said::commands::unselect_shown())->y < scene.where(twa::said::commands::select_invert())->y);
    OUGHT(line_of(twa::said::commands::select_invert()).find("⊛") != std::string::npos);

    const std::optional<Spot> cut = scene.where("✂");

    OUGHT(cut.has_value());

    if (cut) {
        const std::string strip = scene.row(cut->y);
        const std::vector<std::string> icons{"✂", "⧉", "⎘", "✎", "✕"};

        for (std::size_t at = 1; at < icons.size(); ++at) OUGHT(strip.find(icons[at - 1]) < strip.find(icons[at]));

        OUGHT(cut->y == scene.where(twa::said::commands::select_invert())->y + 2);
    }

    std::set<char32_t> letters;
    std::size_t lettered = 0;

    for (const char* id : {"open", "open-in", "open-with", "edit", "preview", "properties", "copy-to", "move-to", "link", "pack", "folder-new", "copy-path", "copy-name", "erase",
                           "select-shown", "unselect-shown", "select-invert"})
        if (const char32_t one = twa::trial::menu_letter(id); one != 0) {
            letters.insert(tal::text::lowered(one));
            ++lettered;
        }

    SAME(letters.size(), lettered);
    SAME(lettered, std::size_t{17});

    scene.press(Key{Code::escape});
    settle(desk, scene);
    scene.wait(1s);
    scene.click(Spot{2, row_of("A")}, MouseButton::right);
    settle(desk, scene);

    OUGHT(!scene.where(twa::said::commands::open_with()).has_value());
    OUGHT(scene.where(twa::said::commands::preview()).has_value());
    OUGHT(scene.where(twa::said::commands::properties())->y + 1 == scene.where(twa::said::commands::folder_sizes())->y);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    for (int one = 0; one < 30; ++one) desk.write_file("/home/z" + std::to_string(100 + one) + ".txt", "z");

    settle(desk, scene);
    shown.folder(1).point("z128.txt");
    settle(desk, scene);

    const std::optional<Spot> low = scene.where("z128.txt");

    OUGHT(low.has_value());

    if (low) {
        scene.wait(1s);
        scene.click(Spot{low->x, low->y}, MouseButton::right);
        settle(desk, scene);

        OUGHT(scene.where(twa::said::commands::erase())->y < low->y);
        SAME(scene.row(low->y).find("z128.txt") != std::string::npos, true);

        scene.press(Key{Code::escape});
        settle(desk, scene);
    }

    for (int one = 0; one < 30; ++one) desk.remove("/home/z" + std::to_string(100 + one) + ".txt");

    settle(desk, scene);

    const int below = up->y + static_cast<int>(shown.folder(1).names().size()) + 1;

    scene.wait(1s);
    scene.click(Spot{2, below}, MouseButton::right);
    settle(desk, scene);

    OUGHT(scene.where(twa::said::commands::folder_new()).has_value());
    OUGHT(scene.where(twa::said::commands::folder_refresh()).has_value());
    OUGHT(scene.where(twa::said::commands::folder_sizes()).has_value());
    OUGHT(scene.where(twa::said::menu::folder_info()).has_value());
    OUGHT(!scene.where("✂").has_value());
    OUGHT(scene.where("⎘").has_value());

    const std::vector<std::optional<char32_t>> own = twa::lettered({twa::said::commands::folder_new(), twa::said::commands::file_new(), twa::said::commands::folder_refresh(), twa::said::commands::folder_sizes(),
                                                                     twa::said::commands::select_shown(), twa::said::commands::unselect_shown(), twa::said::commands::select_invert(),
                                                                     twa::said::commands::copy_path(), twa::said::menu::folder_info()});
    const std::size_t had = shown.screen->operations().all().size();

    scene.wait(1s);
    scene.click(*scene.where("⎘"));
    settle(desk, scene);

    SAME(shown.screen->operations().all().size(), had);

    scene.press(Key{*own[8]});
    settle(desk, scene);

    auto* properties = dynamic_cast<twa::PropertiesCard*>(shown.screen->workspace().panes()[1]->card());

    OUGHT(properties != nullptr);
    OUGHT(properties != nullptr && !properties->entries().empty() && properties->entries().front().where.same(Path{"/home"}));
    OUGHT(shown.screen->workspace().active() == shown.screen->workspace().panes()[0]);

    shown.folder(1).point("b.txt");
    scene.press(Key{Code::f2});
    scene.wait(0ms);
    scene.press(Key{Code::end});
    scene.type("2");
    scene.click(Spot{70, 10});
    settle(desk, scene);

    OUGHT(there(desk, "/home/b.txt2"));
    OUGHT(!there(desk, "/home/b.txt"));

    const auto in_strip = [&scene](std::string_view icon) {
        const std::optional<Spot> first = scene.where("✂");

        if (!first) return Spot{0, 0};

        const std::string line = scene.row(first->y);
        const std::size_t at = line.find(icon);
        int x = 0;

        for (std::size_t byte = 0; byte < at; ++byte)
            if ((static_cast<unsigned char>(line[byte]) & 0xC0) != 0x80) ++x;

        return Spot{x, first->y};
    };
    const std::vector<std::string> now = shown.folder(1).names();
    const int c_row = up->y + static_cast<int>(std::find(now.begin(), now.end(), "c.txt") - now.begin());

    shown.screen->workspace().activate(*shown.screen->workspace().panes()[0]);
    scene.wait(1s);
    scene.click(Spot{2, c_row}, MouseButton::right);
    settle(desk, scene);
    scene.wait(1s);
    scene.click(in_strip("✎"));
    settle(desk, scene);

    auto* field = dynamic_cast<tal::Field*>(shown.screen->document()->focused());

    OUGHT(field != nullptr && field->has_class("editor") && *field->text == "c.txt");

    scene.press(Key{Code::escape});
    settle(desk, scene);
    scene.wait(1s);
    scene.click(Spot{2, c_row}, MouseButton::right);
    settle(desk, scene);
    scene.wait(1s);
    scene.click(in_strip("✕"));
    settle(desk, scene);

    OUGHT(!there(desk, "/home/c.txt"));
}

// Where there is no trash, the short window stands on Abort: Enter keeps the file. The view of the
// queue shows its groups, the one under way above the finished; there Shift+Del stops nothing, Del
// asks whether to stop the operation under the cursor (W8h), in a window in the class "error"
// standing on Stop, and Enter stops it.
TRIAL("No trash: Enter aborts; in the view of the queue Del alone asks to stop") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);
    desk.slow->trashless = true;

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};

    shown.folder(1).point("b.txt");
    scene.press(Key{Code::remove});
    settle(desk, scene);

    OUGHT(scene.where(twa::said::forms::trashless()).has_value());
    OUGHT(shown.top<twa::QuestionForm>()->has_class("error"));

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(there(desk, "/home/b.txt"));
    OUGHT(shown.screen->operations().all()[0]->stage() == Stage::cancelled);

    desk.slow->trashless = false;
    desk.slow->freeze();
    shown.folder(1).point("c.txt");
    scene.press(Key{Code::remove});
    scene.press(Key{Code::f7});
    settle(desk, scene);

    auto& view = dynamic_cast<twa::QueueView&>(*shown.screen->workspace().active()->view());
    const std::shared_ptr<Operation> running = shown.screen->operations().all()[1];

    const std::optional<Spot> heading = scene.where("── " + twa::said::operations::group_running() + " ──");
    const std::optional<Spot> ended = scene.where("── " + twa::said::operations::group_ended() + " ──");

    OUGHT(heading.has_value() && ended.has_value() && ended->y > heading->y + 1);

    view.table()->current = view.line_of(*running);
    view.focus_in();
    scene.press(Key{Code::remove, Mods{.shift = true}});
    settle(desk, scene);

    OUGHT(running->stage() == Stage::running);

    scene.press(Key{Code::escape});
    scene.press(Key{Code::remove});
    settle(desk, scene);

    auto* asked = shown.top<tal::Message>();

    OUGHT(asked != nullptr && asked->has_class("error"));
    OUGHT(running->stage() == Stage::running);

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(running->stage() == Stage::cancelled);
}

// The view of the queue says what a finished operation did, in the past, and while some are
// finished its foot holds "Clear finished", which clears them and goes; the line of its keys fits.
TRIAL("The view of the queue: the finished in the past, cleared from its foot") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    scene.press(Key{Code::f7});
    settle(desk, scene);

    OUGHT(!scene.where(twa::said::operations::menu::clear::text()).has_value());

    shown.screen->workspace().activate(*shown.screen->workspace().panes()[0]);
    shown.screen->workspace().pick(*shown.screen->workspace().panes()[0]->cards()[0]);
    settle(desk, scene);
    shown.folder(1).point("b.txt");
    scene.press(Key{Code::remove});
    settle(desk, scene);
    scene.press(Key{Code::f7});
    settle(desk, scene);

    OUGHT(scene.where(twa::said::operations::ended_trash_named("b.txt")).has_value());
    OUGHT(scene.where(twa::said::operations::keys()).has_value());

    const std::optional<Spot> clear = scene.where(twa::said::operations::menu::clear::text());

    OUGHT(clear.has_value());

    if (!clear) return;

    scene.click(*clear);
    settle(desk, scene);

    OUGHT(shown.screen->operations().all().empty());
    OUGHT(!scene.where(twa::said::operations::menu::clear::text()).has_value());
}

// The window of the target offers first the folder of the pane active last before this one.
TRIAL("Copy to: the folder of the pane active last comes first") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    twa::Workspace& space = shown.screen->workspace();

    shown.lay_side_by_side(3);
    QUIETED(desk.loop);
    shown.folder(2).go(Path{"/home/A"});
    shown.folder(3).go(Path{"/home/A/inner"});
    QUIETED(desk.loop);
    space.activate(*space.panes()[2]);
    space.activate(*space.panes()[1]);
    space.activate(*space.panes()[0]);
    scene.wait(0ms);
    shown.folder(1).point("b.txt");
    scene.press(Key{U'c', Mods{.alt = true}});
    scene.wait(0ms);

    SAME(*shown.top<twa::DestinationForm>()->field().text, std::string{"/home/A"});
}

// W7b: a folder moved by twa takes the folder cards in it or below along, those of other panes too,
// the cursor and the history going with them; taken back from the journal, they go back. A copy
// leaves them where they are.
TRIAL("Handling: folder cards go along with the folder twa moves") {
    Desk desk;
    Scene scene{{.screen = {150, 40}}};

    furnish(desk);
    desk.make_folder("/home/A/deep/er");
    desk.write_file("/home/A/deep/er/x.txt", "x");
    desk.make_folder("/work");
    desk.make_folder("/work/B");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const tal::Port<tal::fs::Files> files{desk.memory};
    twa::Operations& queue = shown.screen->operations();
    const auto entry = [&desk](const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).value(); };

    shown.lay_side_by_side(2);
    shown.folder(1).go(Path{"/home/A"});
    settle(desk, scene);
    shown.folder(1).go(Path{"/home/A/deep/er"});
    settle(desk, scene);
    shown.folder(1).point("x.txt");
    settle(desk, scene);

    (void)queue.add(Operation::Kind::copy, files, {entry("/home/A")}, Path{"/work"});
    settle(desk, scene);

    SAME(shown.folder(1).folder().text(), std::string{"/home/A/deep/er"});

    (void)queue.add(Operation::Kind::move, files, {entry("/home/A")}, Path{"/work/B"});
    settle(desk, scene);

    SAME(shown.folder(1).folder().text(), std::string{"/work/B/A/deep/er"});
    SAME(shown.folder(1).current().value_or(tal::fs::Entry{}).where.text(), std::string{"/work/B/A/deep/er/x.txt"});
    SAME(shown.folder(2).folder().text(), std::string{"/home"});

    shown.screen->commands().find("undo")->run();
    settle(desk, scene);

    SAME(shown.folder(1).folder().text(), std::string{"/home/A/deep/er"});

    shown.screen->commands().find("redo")->run();
    settle(desk, scene);
    shown.folder(1).back();
    settle(desk, scene);

    SAME(shown.folder(1).folder().text(), std::string{"/work/B/A"});
}

// W8h. The view of the queue: at the top the operation it is about (its sign, what it does, its
// bar), under it the groups (under way, paused, in the queue numbered, finished), a waiting one
// saying the volume it waits for; at the foot of the screen the bar of the queue with its sign, what
// it does and how many more. Space pauses the one under the cursor, which gives its volume to the
// next, and resumes it, which then waits for the volume; Alt+↑ moves a waiting one, never past one
// it depends on (the line of the keys says which); the right button opens its menu; Del drops a
// waiting one at once; Ctrl+Del clears the finished; Ctrl+Enter shows its target in a folder card.
TRIAL("The view of the queue: the top, the groups, pausing, the order and the menu") {
    Desk desk;
    Scene scene{{.screen = {150, 34}}};

    furnish(desk);
    desk.make_folder("/work");
    desk.slow->freeze();

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};
    const tal::Port<tal::fs::Files> files{desk.slow};
    twa::Operations& queue = shown.screen->operations();
    const auto entry = [&desk](const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).value(); };
    const std::shared_ptr<Operation> going = queue.add(Operation::Kind::copy, files, {entry("/home/b.txt")}, Path{"/work"});
    const std::shared_ptr<Operation> trash = queue.add(Operation::Kind::trash, files, {entry("/home/c.txt")});
    const std::shared_ptr<Operation> copy = queue.add(Operation::Kind::copy, files, {entry("/home/A")}, Path{"/work"});
    const std::shared_ptr<Operation> erase = queue.add(Operation::Kind::erase, files, {entry("/home/A")});
    const std::shared_ptr<Operation> check = queue.add(Operation::Kind::check, files, {entry("/home/b.txt")});

    scene.press(Key{Code::f7});
    settle(desk, scene);

    auto& view = dynamic_cast<twa::QueueView&>(*shown.screen->workspace().active()->view());
    const std::string running = view.sign(Stage::running);
    // The line of the screen that says `text`, or none.
    const auto line_of = [&scene](const std::string& text) -> std::optional<int> {
        const std::optional<Spot> at = scene.where(text);

        return at ? std::optional<int>{at->y} : std::nullopt;
    };

    OUGHT(going->stage() == Stage::running);
    OUGHT(scene.where(running + " " + twa::described(*going)).has_value());
    OUGHT(line_of("── " + twa::said::operations::group_running() + " ──") < line_of("── " + twa::said::operations::group_queued() + " ──"));
    OUGHT(scene.where(twa::said::operations::waits_on(Path{"/"}.text())).has_value());
    OUGHT(scene.row(33).find(running) != std::string::npos);
    OUGHT(scene.row(33).find(twa::described(*going)) != std::string::npos);
    OUGHT(scene.row(33).find(twa::said::operations::more("4")) != std::string::npos);

    view.table()->current = view.line_of(*going);
    view.focus_in();
    scene.press(*tal::Key::from_string("Space"));
    settle(desk, scene);

    OUGHT(going->stage() == Stage::paused);
    OUGHT(trash->stage() == Stage::running);
    OUGHT(scene.where("── " + twa::said::operations::group_paused() + " ──").has_value());

    scene.press(*tal::Key::from_string("Space"));
    settle(desk, scene);

    OUGHT(going->stage() == Stage::paused && going->resuming());
    OUGHT(scene.where(twa::said::operations::resumes_on(Path{"/"}.text())).has_value());

    view.table()->current = view.line_of(*erase);
    scene.press(Key{Code::up, Mods{.alt = true}});
    settle(desk, scene);

    SAME(queue.waiting(), (std::vector<std::shared_ptr<Operation>>{copy, erase, check}));
    OUGHT(scene.where(twa::said::operations::depends_before("1")).has_value());

    view.table()->current = view.line_of(*check);
    scene.press(Key{Code::up, Mods{.alt = true}});
    settle(desk, scene);

    SAME(queue.waiting(), (std::vector<std::shared_ptr<Operation>>{copy, check, erase}));
    OUGHT(!scene.where(twa::said::operations::depends_before("1")).has_value());

    const std::optional<Spot> row = scene.where(twa::described(*check));

    OUGHT(row.has_value());

    if (!row) return;

    scene.click(*row, tal::MouseButton::right);
    settle(desk, scene);

    OUGHT(scene.where(twa::said::operations::menu::first::text()).has_value());

    scene.press(Key{Code::escape});
    settle(desk, scene);
    view.table()->current = view.line_of(*copy);
    view.focus_in();
    scene.press(Key{Code::remove});
    settle(desk, scene);

    OUGHT(copy->stage() == Stage::cancelled);
    OUGHT(shown.layers->top() == shown.screen.get());

    scene.press(Key{Code::remove, Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(std::find(queue.all().begin(), queue.all().end(), copy) == queue.all().end());
    OUGHT(!scene.where("── " + twa::said::operations::group_ended() + " ──").has_value());

    view.table()->current = view.line_of(*check);
    scene.press(Key{Code::enter, Mods{.ctrl = true}});
    settle(desk, scene);

    const auto* shown_folder = dynamic_cast<FolderCard*>(shown.screen->workspace().active()->card());

    OUGHT(shown_folder != nullptr && shown_folder->folder() == Path{"/home"});

    queue.stop_all();
    desk.slow->thaw();
    settle(desk, scene);

    OUGHT(!queue.busy());
}

// W8t. The percent beside a bar keeps four cells, the number on the right ("  9%", " 10%"): when a
// digit comes, the bar at the top of the view of the queue keeps its length and what the bar at the
// foot of the screen says keeps its cells. A sheet without brackets gives the bar the whole room.
TRIAL("The view of the queue: the percent keeps its cells as a digit comes") {
    Desk desk;
    Scene scene{{.screen = {110, 30}}};

    desk.make_folder("/home/S");
    desk.make_folder("/work");
    desk.write_file("/home/S/a.mkv", std::string(9, 'a'));
    desk.write_file("/home/S/b.mkv", std::string(1, 'b'));
    desk.write_file("/home/S/c.mkv", std::string(90, 'c'));
    desk.slow->freeze();

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};
    const tal::Port<tal::fs::Files> files{desk.slow};
    const auto entry = [&desk](const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).value(); };
    const std::shared_ptr<Operation> going = shown.screen->operations().add(Operation::Kind::copy, files, {entry("/home/S/a.mkv"), entry("/home/S/b.mkv"), entry("/home/S/c.mkv")}, Path{"/work"});
    // Lets the copy of one more file through.
    const auto stepped = [&] {
        UNTIL(desk.loop, desk.slow->stalled() > 0);
        desk.slow->thaw();
        desk.slow->freeze();
        settle(desk, scene);
    };
    // The papers of the cells of row `y`, where the bars and the labels stand.
    const auto papers = [&scene](int y) {
        std::vector<std::optional<tal::Color>> made;

        for (int x = 0; x < 110; ++x) made.push_back(scene.at({x, y}).look.paper);

        return made;
    };
    // What row `y` says up to `upto`.
    const auto before = [&scene](int y, const std::string& upto) {
        const std::string row = scene.row(y);

        return row.substr(0, row.find(upto));
    };

    scene.press(Key{Code::f7});
    settle(desk, scene);
    stepped();

    const std::optional<Spot> nine = scene.where("  9%");

    OUGHT(nine.has_value() && going->stage() == Stage::running);

    if (!nine) return;

    const auto top = papers(nine->y);
    const auto foot = papers(29);
    const std::string said = before(29, "/work");

    OUGHT(scene.row(29).find("  9%") != std::string::npos);
    OUGHT(scene.at({nine->x - 1, nine->y}).look.paper != scene.at({nine->x - 2, nine->y}).look.paper);

    // The skin leaves the brackets of a bar empty: its first cell is lit at 9%.
    const std::optional<tal::Color> track = scene.at({nine->x - 2, nine->y}).look.paper;
    int first = 0;

    while (first < nine->x && scene.at({first, nine->y}).look.paper != track) ++first;

    SAME(scene.at({first, nine->y}).cluster, std::string{"\xe2\x96\x88"});

    stepped();

    const std::optional<Spot> ten = scene.where(" 10%");

    OUGHT(ten.has_value() && ten->x == nine->x && ten->y == nine->y);
    OUGHT(papers(nine->y) == top);
    OUGHT(papers(29) == foot);
    SAME(before(29, "/work"), said);

    desk.slow->thaw();
    settle(desk, scene);

    OUGHT(going->stage() == Stage::done);
}

// What the queue works on: the move of b.txt into A, held on its way, and the move of A into Z,
// waiting after it. In the folder card both rows are faint with the sign of the stage of their
// operation, c.txt is not. Neither can be thrown away, renamed, cut or carried with the mouse, and
// nothing carried goes into A; b.txt can still be copied. Once the queue is done, the rows are free.
TRIAL("Occupied: what the queue works on, faint with its stage, left alone") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);
    desk.make_folder("/home/Z");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};
    FolderCard& folder = shown.folder(1);
    twa::Operations& queue = shown.screen->operations();
    const tal::Port<tal::fs::Files> files{desk.slow};
    const auto entry = [&desk](const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).value(); };

    desk.slow->freeze();
    (void)queue.add(Operation::Kind::move, files, {entry("/home/b.txt")}, Path{"/home/A"});
    (void)queue.add(Operation::Kind::move, files, {entry("/home/A")}, Path{"/home/Z"});
    settle(desk, scene);

    auto& view = dynamic_cast<twa::FolderView&>(*shown.screen->workspace().active()->view());
    const auto stage_of = [&folder](const char* name) {
        folder.point(name);

        return folder.occupied_at(folder.cursor());
    };

    OUGHT(stage_of("b.txt").has_value() && stage_of("b.txt") != Stage::waiting);
    SAME(stage_of("A"), std::optional<Stage>{Stage::waiting});
    OUGHT(!stage_of("c.txt").has_value());

    folder.point("b.txt");
    settle(desk, scene);

    SAME(view.table().model().entry(folder.cursor(), 0).part, std::string{"occupied-sign"});
    SAME(view.table().model().entry(folder.cursor(), 1).part, std::string{"occupied"});

    scene.press(Key{Code::remove});
    scene.press(Key{Code::f2});
    settle(desk, scene);

    SAME(queue.all().size(), std::size_t{2});
    OUGHT(!folder.naming().has_value());

    scene.press(Key{U'x', Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(!desk.clipboard->files.has_value());

    scene.press(Key{U'c', Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(desk.clipboard->files == (tal::Handed{{Path{"/home/b.txt"}}, tal::Handing::copy}));

    const std::optional<Spot> b = scene.where("b.txt");
    const std::optional<Spot> a = scene.where(" A ");
    const std::optional<Spot> c = scene.where("c.txt");

    OUGHT(b.has_value() && a.has_value() && c.has_value());

    if (!b || !a || !c) return;

    shown.document.mouse(Press::down, MouseButton::left, *b);
    shown.document.mouse(Press::move, MouseButton::left, Spot{b->x + 3, b->y + 3});
    scene.wait(0ms);

    OUGHT(shown.document.carried() == nullptr);

    shown.document.mouse(Press::up, MouseButton::left, Spot{b->x + 3, b->y + 3});
    shown.document.mouse(Press::down, MouseButton::left, *c);
    shown.document.mouse(Press::move, MouseButton::left, Spot{a->x + 1, a->y});
    scene.wait(0ms);

    OUGHT(shown.document.carried() != nullptr);
    OUGHT(!view.aimed().has_value());

    shown.document.mouse(Press::up, MouseButton::left, Spot{a->x + 1, a->y});
    settle(desk, scene);

    SAME(queue.all().size(), std::size_t{2});

    desk.slow->thaw();
    settle(desk, scene);

    OUGHT(there(desk, "/home/Z/A/b.txt"));
    OUGHT(!stage_of("Z").has_value());
    OUGHT(!stage_of("c.txt").has_value());
}

// Alt+J opens "Make a link" with the folder beside as its target: for one entry the field holds the
// link's whole path, its name changed there; for more, the folder. A symbolic link leads to the
// entry's whole path; a name taken passes its entry over, which the foot says; a folder not there
// is said. Ctrl+Z takes the links back, never what they lead to, and Ctrl+Y makes them again.
TRIAL("Links: Alt+J into the folder beside, the name changed in the field, a name taken passed over") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);
    desk.make_folder("/home/L");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    twa::Workspace& space = shown.screen->workspace();
    const Key linking{U'j', Mods{.alt = true}};
    const auto look = [&desk](const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})); };

    shown.lay_side_by_side(2);
    QUIETED(desk.loop);
    shown.folder(2).go(Path{"/home/L"});
    space.activate(*space.panes()[0]);
    settle(desk, scene);
    shown.folder(1).point("b.txt");
    scene.wait(0ms);
    scene.press(linking);
    settle(desk, scene);

    auto* form = shown.top<twa::DestinationForm>();

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    SAME(*form->field().text, Path{"/home/L/b.txt"}.text());

    form->field().text = Path{"/home/L/bee.txt"}.text();
    scene.press(Key{Code::enter});
    settle(desk, scene);

    const std::optional<tal::fs::Entry> bee = look("/home/L/bee.txt");

    OUGHT(bee.has_value() && bee->type == tal::fs::Type::link && bee->target == std::optional<Path>{Path{"/home/b.txt"}});

    for (const char* one : {"b.txt", "c.txt"}) {
        shown.folder(1).point(one);
        shown.folder(1).toggle();
    }

    scene.press(linking);
    settle(desk, scene);

    OUGHT(shown.top<twa::DestinationForm>() != nullptr && *shown.top<twa::DestinationForm>()->field().text == Path{"/home/L"}.text());

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(look("/home/L/b.txt").has_value() && look("/home/L/c.txt").has_value());

    scene.press(linking);
    settle(desk, scene);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(scene.where(twa::said::forms::linked_skipped(0, "0", "2")).has_value());

    shown.folder(1).select_all(false);
    shown.folder(1).point("b.txt");
    scene.wait(0ms);
    scene.press(linking);
    settle(desk, scene);
    shown.top<twa::DestinationForm>()->field().text = Path{"/home/nie/b.txt"}.text();
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(shown.top<tal::Message>() != nullptr);

    scene.press(Key{Code::escape});
    settle(desk, scene);
    scene.press(Key{U'z', Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(!look("/home/L/c.txt").has_value());
    OUGHT(look("/home/c.txt").has_value());

    scene.press(Key{U'y', Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(look("/home/L/c.txt").has_value());
}

// Entries dropped in another folder offer Link here, which links them there; dropped with Alt held
// they are linked at once, with no menu.
TRIAL("Links: dropped with Link here, or with Alt at once") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnish(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const auto look = [&desk](const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})); };
    const auto carry = [&shown, &scene](const char* name, Mods mods) {
        const std::optional<Spot> at = scene.where(name);

        if (!at) return;

        shown.document.mouse(Press::down, MouseButton::left, *at);
        shown.document.mouse(Press::move, MouseButton::left, Spot{at->x + 3, at->y + 2});
        shown.document.mouse(Press::move, MouseButton::left, Spot{75, 15});
        shown.document.mouse(Press::up, MouseButton::left, Spot{75, 15}, mods);
    };

    shown.lay_side_by_side(2);
    QUIETED(desk.loop);
    shown.folder(2).go(Path{"/home/A"});
    shown.screen->workspace().activate(*shown.screen->workspace().panes()[0]);
    settle(desk, scene);
    carry("b.txt", {});
    settle(desk, scene);

    OUGHT(scene.where(twa::said::forms::here_link::text()).has_value());

    scene.press(Key{static_cast<char32_t>(twa::said::forms::here_link::key())});
    settle(desk, scene);

    OUGHT(look("/home/A/b.txt").has_value() && look("/home/A/b.txt")->type == tal::fs::Type::link);

    carry("c.txt", Mods{.alt = true});
    settle(desk, scene);

    OUGHT(!scene.where(twa::said::forms::here_copy::text()).has_value());
    OUGHT(look("/home/A/c.txt").has_value() && look("/home/A/c.txt")->type == tal::fs::Type::link);
}
