#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "browse.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "sending.hpp"

// The line of a card that sends entries somewhere: "Copy to…", "Move to…" and "Unpack to…" give
// their target in a line at the foot of the card, the rows saying what becomes of each entry there;
// the target offered, pointed at in another pane, browsed, typed, or walked to in the card itself;
// clashes settled ahead; and "Paste link", which links in the folder shown what the clipboard
// holds.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::Spot;
using tal::testing::Scene;
using twa::FolderCard;
using twa::FolderView;
using twa::Outcome;
using twa::Screen;
using twa::Sending;
using twa::Sent;
using twa::Tone;
using twa::trial::Desk;

namespace said = twa::said::sending;

constexpr Key copying{U'c', Mods{.alt = true}};
constexpr Key moving{U'm', Mods{.alt = true}};
constexpr Key options{U's', Mods{.alt = true}};

// A home with a folder in a folder, and files, one of which the folder A holds too.
void furnish(Desk& desk) {
    desk.make_folder("/home/A/inner");
    desk.make_folder("/home/B");
    desk.write_file("/home/A/b.txt", "old");
    desk.write_file("/home/b.txt", "bee");
    desk.write_file("/home/c.txt", "sea!");
}

// What the file `where` on the disk of `desk` holds, or "none".
std::string held(Desk& desk, const char* where) {
    const std::optional<tal::Bytes> bytes = tal::wait(desk.loop, desk.memory->read(Path{where}));

    return bytes ? tal::text::of(*bytes) : std::string{"none"};
}

// A screen over the memory of `desk`, home at /home, shown on `scene`, its panes in `layout`.
struct Shown {
    Shown(Desk& desk, Scene& scene, const char* layout = "cols2") : document(scene.time()), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        settle();

        twa::Workspace& space = screen->workspace();

        space.lay(layout);

        for (twa::Pane* one : space.panes())
            if (one->cards().empty()) (void)space.add(std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"}), *one);

        space.activate(*space.panes()[0]);
        settle();
    }

    // The folder card of the pane numbered `pane`, and its view.
    [[nodiscard]] FolderCard& folder(std::size_t pane = 1) const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[pane - 1]->card()); }

    [[nodiscard]] FolderView& view(std::size_t pane = 1) const { return dynamic_cast<FolderView&>(*screen->workspace().panes()[pane - 1]->view()); }

    // Shows `where` in the pane numbered `pane`.
    void go(std::size_t pane, const char* where) const {
        folder(pane).go(Path{where});
        settle();
    }

    // Presses `key`, then settles.
    void press(Key key) const {
        scene_.press(key);
        settle();
    }

    // Settles the loop of the desk and then the scene, twice: what is laid out may take the focus.
    void settle() const {
        for (int once = 0; once < 2; ++once) {
            QUIETED(desk_.loop);
            scene_.wait(0ms);
        }
    }

    // Waits until what the target of the first card's sending holds is known, then settles: a
    // target typed is read a moment later.
    void known() const {
        UNTIL(desk_.loop, folder().sending() && folder().sending()->there != Sending::There::reading);
        settle();
    }

    // What the row named `name` says becomes of it.
    [[nodiscard]] tal::Entry outcome(const char* name) const {
        const std::vector<std::string> names = folder().names();

        for (std::size_t row = 0; row < names.size(); ++row)
            if (names[row] == name) return folder().rows()->entry(row, 1);

        return tal::Entry{};
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;

private:
    Desk& desk_;
    Scene& scene_;
};

// An entry at `where` of `type`, of `size` bytes, changed `days` days after the epoch.
tal::fs::Entry entry_at(const char* where, tal::fs::Type type, std::uint64_t size = 0, int days = 0) {
    tal::fs::Entry made;

    made.where = Path{where};
    made.type = type;
    made.size = size;
    made.modified = std::chrono::system_clock::time_point{std::chrono::hours{24 * days}};

    return made;
}

}

// What becomes of each entry: older, newer or the same as the one of its name in the target, merged
// with a folder, met by another kind, new, twice the same name; as the choice made settles it; and
// what cannot go: a folder into itself or below, a move to where the entry is, a target that is a
// file. While the target is read nothing is known, which keeps nothing from going.
TRIAL("Sending: what becomes of each entry is foreseen") {
    using tal::fs::Type;

    Sending one;

    one.target = "/to";
    one.entries = {entry_at("/from/older", Type::file, 5, 10), entry_at("/from/newer", Type::file, 5, 10), entry_at("/from/alike", Type::file, 5, 10), entry_at("/from/folder", Type::folder),
                   entry_at("/from/mixed", Type::file), entry_at("/from/fresh", Type::file), entry_at("/other/fresh", Type::file)};
    one.held = {entry_at("/to/older", Type::file, 7, 9), entry_at("/to/newer", Type::file, 7, 11), entry_at("/to/alike", Type::file, 5, 10), entry_at("/to/folder", Type::folder), entry_at("/to/mixed", Type::folder)};

    OUGHT(!twa::blocked(twa::foreseen(one)));
    SAME(twa::foreseen(one)[0].said, said::checking());

    one.there = Sending::There::folder;

    const std::string seven = tal::text::size(7);
    const std::vector<Outcome> asked = twa::foreseen(one);

    SAME(asked[0].said, said::exists() + " · " + said::older(seven));
    SAME(asked[1].said, said::exists() + " · " + said::newer(seven));
    SAME(asked[2].said, said::exists() + " · " + said::alike());
    SAME(asked[3].said, said::exists() + " · " + said::merges());
    SAME(asked[4].said, said::exists() + " · " + said::other_kind());
    SAME(asked[5].said, said::fresh());
    SAME(asked[6].said, said::repeated());
    OUGHT(asked[0].tone == Tone::warn && asked[5].tone == Tone::plain && !twa::blocked(asked));

    one.clashing = twa::Clashing::replace;

    SAME(twa::foreseen(one)[0].said, said::replaces() + " · " + said::older(seven));
    SAME(twa::foreseen(one)[3].said, said::exists() + " · " + said::merges());
    SAME(twa::foreseen(one)[4].said, said::asks() + " · " + said::other_kind());

    one.clashing = twa::Clashing::skip;

    SAME(twa::foreseen(one)[1].said, said::skips() + " · " + said::newer(seven));

    one.clashing = twa::Clashing::both;

    SAME(twa::foreseen(one)[1].said, said::keeps_both());

    one.entries = {entry_at("/to", Type::folder)};

    SAME(twa::foreseen(one)[0].said, said::itself());
    OUGHT(twa::blocked(twa::foreseen(one)));

    one.target = "/to/below";

    SAME(twa::foreseen(one)[0].said, said::inside());

    one.what = Sent::move;
    one.target = "/from";
    one.entries = {entry_at("/from/fresh", Type::file)};

    SAME(twa::foreseen(one)[0].said, said::here());

    one.what = Sent::copy;
    one.target = "/to";
    one.there = Sending::There::file;

    SAME(twa::foreseen(one)[0].said, said::file_target());
    OUGHT(twa::blocked(twa::foreseen(one)));

    one.target.clear();

    OUGHT(twa::blocked(twa::foreseen(one)));
}

// Alt+C opens the line with the folder of the other pane, which says it is the target; the rows say
// what becomes of each entry and the foot counts them. A click on another pane sends there, ↓ drops
// the folders offered, and Enter copies; no window opens but the question of the clash. Alt+M
// moves, into a folder that is made when it is not there.
TRIAL("Sending: Copy to and Move to in the line of the card") {
    Desk desk;
    Scene scene{{.screen = {150, 30}}};

    furnish(desk);

    Shown shown{desk, scene, "cols3"};

    shown.go(2, "/home/A");
    shown.go(3, "/home/B");

    for (const char* name : {"b.txt", "c.txt"}) {
        shown.folder().point(name);
        shown.folder().toggle();
    }

    twa::Workspace& space = shown.screen->workspace();

    space.activate(*space.panes()[1]);
    space.activate(*space.panes()[0]);
    shown.press(copying);

    OUGHT(shown.view().target_field() != nullptr && shown.view().target_field()->focused());
    SAME(*shown.view().target_field()->text, std::string{"/home/A"});
    OUGHT(shown.layers->top() == shown.screen.get());
    OUGHT(shown.outcome("b.txt").text.starts_with(said::exists()));
    SAME(shown.outcome("b.txt").part, std::string{"clash"});
    SAME(shown.outcome("c.txt").text, said::fresh());
    SAME(shown.outcome("A").text, std::string{});
    OUGHT(scene.where(said::column()).has_value());
    OUGHT(scene.where(said::aimed()).has_value());
    OUGHT(!space.panes()[1]->note().empty() && space.panes()[2]->note().empty());
    OUGHT(shown.view().status().find(said::clashes(1, "1")) != std::string::npos);

    scene.wait(1s);
    scene.click({140, 20});
    shown.settle();

    SAME(*shown.view().target_field()->text, std::string{"/home/B"});
    OUGHT(space.active() == space.panes()[0]);
    OUGHT(space.panes()[1]->note().empty() && !space.panes()[2]->note().empty());
    SAME(shown.outcome("b.txt").text, said::fresh());

    shown.press(Key{Code::down});

    OUGHT(scene.where("2  /home/A").has_value());

    shown.press(Key{Code::enter});

    SAME(*shown.view().target_field()->text, std::string{"/home/A"});

    shown.press(Key{Code::enter});

    OUGHT(shown.view().target_field() == nullptr);
    OUGHT(space.panes()[1]->note().empty());
    SAME(held(desk, "/home/A/c.txt"), std::string{"none"});

    shown.press(Key{static_cast<char32_t>(twa::said::forms::answers::replace::key())});

    SAME(held(desk, "/home/A/b.txt"), std::string{"bee"});
    SAME(held(desk, "/home/A/c.txt"), std::string{"sea!"});

    shown.folder().select_all(false);
    shown.folder().point("c.txt");
    shown.press(moving);
    shown.view().target_field()->text = std::string{"/home/new"};
    shown.known();

    OUGHT(shown.view().status().ends_with(said::creates()));
    SAME(shown.outcome("c.txt").text, said::fresh());

    shown.press(Key{Code::enter});

    SAME(held(desk, "/home/new/c.txt"), std::string{"sea!"});
    SAME(held(desk, "/home/c.txt"), std::string{"none"});
}

// F3 in the line opens the window of the folders, where this computer cannot be chosen; the folder
// chosen is the target. A folder sent into itself keeps the line open, Enter doing nothing; Esc
// closes it with nothing done.
TRIAL("Sending: a target browsed, and one nothing can go to") {
    Desk desk;
    Scene scene{{.screen = {110, 30}}};

    furnish(desk);

    Shown shown{desk, scene};

    shown.go(2, "/home/B");
    shown.folder().point("A");
    shown.press(moving);
    shown.press(Key{Code::f3});

    auto* folders = dynamic_cast<twa::BrowseForm*>(shown.layers->top());

    OUGHT(folders != nullptr);

    if (folders == nullptr) return;

    folders->tree().current = tal::wait(desk.loop, folders->folders().reveal(Path{"/home/A/inner"})).value_or(0);
    shown.settle();
    shown.press(Key{Code::enter});

    SAME(*shown.view().target_field()->text, std::string{"/home/A/inner"});
    SAME(shown.outcome("A").text, said::inside());
    SAME(shown.outcome("A").part, std::string{"bad"});

    shown.press(Key{Code::enter});

    OUGHT(shown.view().target_field() != nullptr);
    OUGHT(shown.screen->operations().all().empty());

    shown.press(Key{Code::escape});

    OUGHT(shown.view().target_field() == nullptr);
    OUGHT(!shown.folder().sending().has_value());
    OUGHT(shown.view().table().focused());
}

// "⋯" (Alt+S) opens the choice of what becomes of what is already there: chosen Skip, the rows say
// so and the copy asks nothing; the next line asks again.
TRIAL("Sending: clashes settled ahead for the one sending") {
    Desk desk;
    Scene scene{{.screen = {110, 30}}};

    furnish(desk);

    Shown shown{desk, scene};

    shown.go(2, "/home/A");

    for (const char* name : {"b.txt", "c.txt"}) {
        shown.folder().point(name);
        shown.folder().toggle();
    }

    shown.press(copying);
    shown.press(options);

    OUGHT(shown.view().clashing_choice() != nullptr && shown.view().clashing_choice()->focused());

    shown.view().clashing_choice()->chosen = static_cast<std::size_t>(twa::Clashing::skip);
    shown.settle();

    OUGHT(shown.outcome("b.txt").text.starts_with(said::skips()));

    shown.press(Key{Code::tab});

    OUGHT(shown.view().target_field()->focused());

    shown.press(Key{Code::enter});

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(held(desk, "/home/A/b.txt"), std::string{"old"});
    SAME(held(desk, "/home/A/c.txt"), std::string{"sea!"});

    shown.press(copying);

    OUGHT(shown.view().clashing_choice() == nullptr);
    OUGHT(shown.outcome("b.txt").text.starts_with(said::exists()));
}

// With one pane the line starts with the target before; Tab shows the target in the card itself,
// what comes over it, and the target follows the card about the folders; Tab goes back, the marks
// as they were; Ctrl+Enter copies into the folder shown, and the card is back home.
TRIAL("Sending: one pane, the target walked to in the card") {
    Desk desk;
    Scene scene{{.screen = {90, 30}}};

    furnish(desk);

    Shown shown{desk, scene, "one"};

    shown.folder().point("b.txt");
    shown.press(copying);

    SAME(*shown.view().target_field()->text, std::string{"/home"});

    shown.view().target_field()->text = std::string{"/home/B"};
    shown.known();

    SAME(shown.outcome("b.txt").text, said::fresh());

    shown.press(Key{Code::enter});

    SAME(held(desk, "/home/B/b.txt"), std::string{"bee"});

    for (const char* name : {"b.txt", "c.txt"}) {
        shown.folder().point(name);
        shown.folder().toggle();
    }

    shown.press(copying);

    SAME(*shown.view().target_field()->text, std::string{"/home/B"});

    shown.press(Key{Code::tab});

    SAME(shown.folder().folder(), Path{"/home/B"});
    SAME(shown.folder().title(), said::viewing("home", "B"));
    OUGHT(shown.view().table().focused());
    OUGHT(scene.where("c.txt · " + said::fresh()).has_value());

    shown.press(Key{Code::tab});

    SAME(shown.folder().folder(), Path{"/home"});
    SAME(shown.folder().marks().size(), std::size_t{2});
    OUGHT(shown.view().target_field() != nullptr && shown.view().target_field()->focused());
    SAME(shown.outcome("c.txt").text, said::fresh());

    shown.press(Key{Code::tab});
    shown.folder().up();
    shown.settle();
    shown.folder().point("A");
    shown.press(Key{Code::enter});

    SAME(*shown.view().target_field()->text, std::string{"/home/A"});

    shown.folder().point("inner");
    shown.press(Key{Code::enter});

    SAME(*shown.view().target_field()->text, std::string{"/home/A/inner"});

    shown.press(Key{Code::enter, Mods{.ctrl = true}});

    SAME(held(desk, "/home/A/inner/b.txt"), std::string{"bee"});
    SAME(held(desk, "/home/A/inner/c.txt"), std::string{"sea!"});
    SAME(shown.folder().folder(), Path{"/home"});
    OUGHT(shown.view().target_field() == nullptr);

    shown.press(copying);
    shown.press(Key{Code::tab});
    shown.press(Key{Code::escape});

    SAME(shown.folder().folder(), Path{"/home"});
    OUGHT(!shown.folder().sending().has_value());
}

// In a narrow card a word says what becomes of an entry, and the foot the whole of it for the one
// under the cursor, which Ctrl+↓ moves. The line takes the place of the filter's, which keeps its
// field in so narrow a card (its conditions theirs, a row each) and comes back as it was.
TRIAL("Sending: a narrow card, and the filter back after") {
    Desk desk;
    Scene scene{{.screen = {80, 30}}};

    furnish(desk);

    Shown shown{desk, scene};

    shown.go(2, "/home/A");
    shown.press(Key{U'f', Mods{.ctrl = true}});

    OUGHT(shown.view().filter_field() != nullptr && shown.view().filter_field()->focused());
    OUGHT(scene.where("⤓").has_value());

    shown.press(options);

    for (const tal::Field* one : shown.view().condition_fields()) OUGHT(one != nullptr && one->area().size.wide >= 6);

    shown.press(options);
    scene.type(".txt");
    shown.settle();

    const std::size_t passed = shown.folder().count();

    for (const char* name : {"b.txt", "c.txt"}) {
        shown.folder().point(name);
        shown.folder().toggle();
    }

    shown.folder().point("b.txt");
    shown.screen->refresh_commands();
    shown.screen->commands().find("copy-to")->run();
    shown.settle();

    OUGHT(shown.view().filter_field() == nullptr);
    SAME(shown.folder().count(), passed);
    SAME(shown.outcome("b.txt").text, said::brief_exists());
    OUGHT(shown.view().status().starts_with(said::exists()));

    shown.press(Key{Code::down, Mods{.ctrl = true}});

    SAME(shown.view().status(), said::fresh());

    shown.press(Key{Code::escape});

    OUGHT(shown.view().filter_field() != nullptr && *shown.view().filter_field()->text == ".txt");
    SAME(shown.folder().count(), passed);

    shown.press(Key{Code::enter});
    shown.press(copying);
    shown.view().table().focus();
    shown.press(Key{Code::tab});

    OUGHT(shown.view().target_field()->focused());

    shown.view().table().focus();
    shown.press(Key{Code::escape});

    OUGHT(shown.view().target_field() == nullptr);
    SAME(shown.folder().count(), passed);

    shown.press(copying);
    shown.view().table().focus();
    shown.press(Key{U'f', Mods{.ctrl = true}});

    OUGHT(shown.view().target_field() == nullptr && shown.view().filter_field() != nullptr);
}

// In a library the rows show what becomes of each entry in place of what the recognition gives, and
// that again after.
TRIAL("Sending: from a library") {
    Desk desk;
    Scene scene{{.screen = {110, 30}}};

    furnish(desk);
    desk.make_folder("/home/Filmy/Heat (1995)");
    desk.write_file("/home/Filmy/Heat (1995)/Heat (1995).mkv", "h");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home/Filmy"}, twa::Library{}));

    Shown shown{desk, scene};

    shown.go(1, "/home/Filmy");
    shown.go(2, "/home/B");

    OUGHT(shown.folder().recognition() != nullptr);

    shown.folder().point("Heat (1995)");
    shown.press(copying);

    OUGHT(shown.folder().recognition() == nullptr);
    SAME(shown.outcome("Heat (1995)").text, said::fresh());

    shown.press(Key{Code::escape});

    OUGHT(shown.folder().recognition() != nullptr);
}

// A sending begun while the line of another is open takes its place, the line made anew as the new
// one has it: packing has the format and no options, a copy the other way round.
TRIAL("Sending: one begun while another waits takes its place") {
    Desk desk;
    Scene scene{{.screen = {150, 30}}};

    furnish(desk);

    Shown shown{desk, scene};

    shown.go(2, "/home/A");
    shown.folder().point("c.txt");
    shown.press(copying);
    shown.press(options);

    OUGHT(shown.view().clashing_choice() != nullptr && shown.view().format_choice() == nullptr);

    shown.screen->commands().find("pack")->run();
    shown.known();

    OUGHT(shown.view().clashing_choice() == nullptr && shown.view().format_choice() != nullptr);
    SAME(*shown.view().target_field()->text, std::string{"c"});
    SAME(shown.outcome("c.txt").text, std::string{"c.txt"});
    OUGHT(scene.where(said::keys_packing().substr(0, 20)).has_value());

    shown.press(moving);
    shown.known();

    OUGHT(shown.view().format_choice() == nullptr);
    SAME(*shown.view().target_field()->text, std::string{"/home/A"});
    OUGHT(shown.folder().sending()->what == Sent::move);
}

// Ctrl+C, then "Paste link" (Alt+J) in another folder makes links there to what the
// clipboard holds, each leading to its whole path; pasted again, the names are taken and passed
// over, which the foot says. Ctrl+Z takes the links back, never what they lead to.
TRIAL("Links: Paste link, a name taken passed over, taken back") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    const Key linking{U'j', Mods{.alt = true}};
    const auto look = [&desk](const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})); };

    shown.go(2, "/home/B");

    for (const char* name : {"b.txt", "c.txt"}) {
        shown.folder().point(name);
        shown.folder().toggle();
    }

    shown.press(Key{U'c', Mods{.ctrl = true}});
    shown.screen->workspace().activate(*shown.screen->workspace().panes()[1]);
    shown.settle();
    shown.press(linking);

    const std::optional<tal::fs::Entry> bee = look("/home/B/b.txt");

    OUGHT(bee.has_value() && bee->type == tal::fs::Type::link && bee->target == std::optional<Path>{Path{"/home/b.txt"}});
    OUGHT(look("/home/B/c.txt").has_value());

    shown.press(linking);

    OUGHT(scene.where(twa::said::forms::linked_skipped(0, "0", "2")).has_value());

    shown.press(Key{U'z', Mods{.ctrl = true}});

    OUGHT(!look("/home/B/c.txt").has_value());
    OUGHT(look("/home/c.txt").has_value());

    shown.press(Key{U'y', Mods{.ctrl = true}});

    OUGHT(look("/home/B/c.txt").has_value());
}
