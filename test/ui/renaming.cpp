#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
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

#include "desk.hpp"
#include "facts.hpp"
#include "filter.hpp"
#include "folder.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "renameline.hpp"
#include "renaming.hpp"
#include "said.hpp"
#include "screen.hpp"

// F2 with several entries marked: the line of the card that renames them all by a mask and rules,
// the rows showing the new names as they are typed, wrong ones and why; its fields, the list of the
// fields and of the masks used before; the names given, the marks going with them, taken back by
// one Ctrl+Z; in a narrow card, among entries found in depth, and in an archive.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::FolderCard;
using twa::FolderView;
using twa::RenameLine;
using twa::Screen;
using twa::trial::Desk;

namespace said = twa::said::renaming;

constexpr Key naming{Code::f2};
constexpr Key ruling{U's', Mods{.alt = true}};

// A home with a folder and four files.
void furnish(Desk& desk) {
    desk.make_folder("/home/A");
    desk.write_file("/home/IMG_1.JPG", "one");
    desk.write_file("/home/IMG_2.JPG", "two");
    desk.write_file("/home/IMG_3.JPG", "three");
    desk.write_file("/home/notes.txt", "notes");
}

// What the file `where` on the disk of `desk` holds, or "none".
std::string held(Desk& desk, const char* where) {
    const std::optional<tal::Bytes> bytes = tal::wait(desk.loop, desk.memory->read(Path{where}));

    return bytes ? tal::text::of(*bytes) : std::string{"none"};
}

// A screen over the memory of `desk` seen through the overlay of archives, home at /home, shown on
// `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()), files(std::make_shared<tal::fs::Archives>(tal::Port<tal::fs::Files>{desk.memory})), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(files, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes}, tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        settle();
    }

    // The folder card of the first pane, its view, and the line that renames there.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[0]->card()); }

    [[nodiscard]] FolderView& view() const { return dynamic_cast<FolderView&>(*screen->workspace().panes()[0]->view()); }

    [[nodiscard]] RenameLine& line() const { return *view().rename_line(); }

    // Settles the loop of the desk and then the scene, twice: what is laid out may take the focus.
    void settle() const {
        for (int once = 0; once < 2; ++once) {
            QUIETED(desk_.loop);
            scene_.wait(0ms);
        }
    }

    // Presses `key`, then settles.
    void press(Key key) const {
        scene_.press(key);
        settle();
    }

    // Marks the rows named `names`, and presses F2.
    void rename(const std::vector<std::string>& names) const {
        for (const std::string& name : names) {
            folder().point(name);
            folder().toggle();
        }

        press(naming);
    }

    // The names of the rows marked.
    [[nodiscard]] std::vector<std::string> marked() const {
        std::vector<std::string> made;

        for (const std::size_t row : folder().marks()) made.push_back(folder().rows()->entry(row, 0).text);

        return made;
    }

    // The cell `column` of the row named `name`.
    [[nodiscard]] tal::Entry cell(const std::string& name, std::size_t column) const {
        const std::vector<std::string> names = folder().names();
        const auto found = std::find(names.begin(), names.end(), name);

        return found == names.end() ? tal::Entry{} : folder().rows()->entry(static_cast<std::size_t>(found - names.begin()), column);
    }

    tal::Document document;
    tal::Port<tal::fs::Files> files;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;

private:
    Desk& desk_;
    Scene& scene_;
};

}

// F2 with three entries marked opens the line with the mask that changes nothing; a letter typed
// shows in the rows at once; Enter renames them, the marks and the cursor going with them, and one
// Ctrl+Z takes all back. With one marked, or none, F2 names the one under the cursor on the spot.
TRIAL("Renaming: several marked, by a mask") {
    Desk desk;
    Scene scene{{.screen = {110, 24}}};

    furnish(desk);

    Shown shown{desk, scene};

    shown.rename({"IMG_1.JPG"});

    OUGHT(shown.view().rename_line() == nullptr);
    OUGHT(shown.folder().naming().has_value());

    shown.press(Key{Code::escape});
    shown.rename({"IMG_2.JPG", "IMG_3.JPG"});

    OUGHT(shown.view().rename_line() != nullptr && shown.line().mask().focused());
    SAME(*shown.line().mask().text, std::string{"[N][E]"});
    SAME(shown.line().summed(), said::unchanged());
    OUGHT(scene.where(said::column()).has_value());
    SAME(shown.cell("IMG_1.JPG", 1).text, std::string{"IMG_1.JPG"});
    SAME(shown.cell("IMG_1.JPG", 1).part, std::string{"hint"});
    SAME(shown.cell("notes.txt", 1).text, std::string{});

    shown.press(Key{Code::enter});

    OUGHT(shown.view().rename_line() != nullptr);

    shown.line().mask().text = std::string{"Plaża [C][E]"};
    shown.settle();

    SAME(shown.cell("IMG_3.JPG", 1).text, std::string{"Plaża 3.JPG"});
    SAME(shown.cell("IMG_3.JPG", 1).part, std::string{"fresh"});
    SAME(shown.line().summed(), said::fresh(3, "3"));
    SAME(shown.folder().marks().size(), std::size_t{3});

    shown.folder().point("IMG_3.JPG");
    shown.press(Key{Code::enter});

    OUGHT(shown.view().rename_line() == nullptr);
    SAME(held(desk, "/home/Plaża 1.JPG"), std::string{"one"});
    SAME(held(desk, "/home/Plaża 3.JPG"), std::string{"three"});
    SAME(held(desk, "/home/IMG_1.JPG"), std::string{"none"});
    SAME(shown.marked(), (std::vector<std::string>{"Plaża 1.JPG", "Plaża 2.JPG", "Plaża 3.JPG"}));
    SAME(std::string{shown.folder().current()->where.name()}, std::string{"Plaża 3.JPG"});

    shown.press(Key{U'z', Mods{.ctrl = true}});

    SAME(held(desk, "/home/IMG_1.JPG"), std::string{"one"});
    SAME(held(desk, "/home/IMG_3.JPG"), std::string{"three"});
    SAME(held(desk, "/home/Plaża 1.JPG"), std::string{"none"});
}

// The rules open under the line by "⋯" or its key, and Tab goes round their fields; what is typed
// or chosen shows at once. A name that comes twice or is taken is red and says why, and Enter does
// nothing; a fault of the mask or the expression stands in the line, its field red. Esc leaves all
// as it was.
TRIAL("Renaming: the rules, conflicts and faults") {
    Desk desk;
    Scene scene{{.screen = {110, 24}}};

    furnish(desk);

    Shown shown{desk, scene};

    shown.rename({"IMG_1.JPG", "IMG_2.JPG"});

    OUGHT(shown.line().field(RenameLine::Entry::find) == nullptr);

    shown.press(ruling);

    OUGHT(shown.line().field(RenameLine::Entry::find) != nullptr);

    shown.press(Key{Code::tab});

    OUGHT(shown.line().field(RenameLine::Entry::find)->focused());

    scene.type("img_1");
    shown.settle();

    SAME(shown.folder().renaming()->rules.find, std::string{"img_1"});

    shown.press(Key{Code::tab});
    scene.type("IMG_2");
    shown.settle();

    SAME(shown.cell("IMG_1.JPG", 1).text, "IMG_2.JPG  ✕ " + twa::said::sending::repeated());
    SAME(shown.cell("IMG_1.JPG", 1).part, std::string{"bad"});
    SAME(shown.line().summed(), said::conflicts(2, "2"));

    shown.press(Key{Code::enter});

    OUGHT(shown.view().rename_line() != nullptr);

    shown.line().field(RenameLine::Entry::replacement)->text = std::string{"IMG_3"};
    shown.settle();

    SAME(shown.cell("IMG_1.JPG", 1).text, "IMG_3.JPG  ✕ " + said::taken());

    shown.press(Key{Code::tab});

    OUGHT(shown.line().casing(false)->focused());

    shown.line().field(RenameLine::Entry::find)->text = std::string{"("};
    shown.press(Key{U'x', Mods{.alt = true}});
    shown.line().field(RenameLine::Entry::find)->text = std::string{};
    shown.press(Key{Code::right});

    OUGHT(shown.folder().renaming()->rules.name == twa::Casing::lower);
    SAME(shown.cell("IMG_1.JPG", 1).text, std::string{"img_1.JPG"});

    for (int once = 0; once < 5; ++once) shown.press(Key{Code::tab});

    OUGHT(shown.line().mask().focused());

    shown.line().mask().text = std::string{"[N"};
    shown.settle();

    SAME(shown.line().summed(), said::unclosed());
    OUGHT(shown.line().mask().has_class("wrong"));

    shown.press(ruling);

    OUGHT(shown.line().field(RenameLine::Entry::find) == nullptr);
    OUGHT(shown.folder().renaming()->rules.name == twa::Casing::lower);

    shown.press(Key{Code::escape});

    OUGHT(shown.view().rename_line() == nullptr);
    OUGHT(!shown.folder().renaming().has_value());
    SAME(held(desk, "/home/IMG_1.JPG"), std::string{"one"});
    SAME(shown.folder().marks().size(), std::size_t{2});
}

// ↓ in the mask drops down its fields, each with what it stands for, and the masks used before: a
// field goes in at the cursor, a mask in place of the one typed.
TRIAL("Renaming: the list of fields and masks") {
    Desk desk;
    Scene scene{{.screen = {110, 24}}};

    furnish(desk);

    Shown shown{desk, scene};

    shown.rename({"IMG_1.JPG", "IMG_2.JPG"});
    shown.line().mask().cursor = 0;
    shown.press(Key{Code::down});

    OUGHT(scene.where(said::field_counter()).has_value());
    OUGHT(!scene.where("↶").has_value());

    for (int once = 0; once < 3; ++once) shown.press(Key{Code::down});

    shown.press(Key{Code::enter});

    SAME(*shown.line().mask().text, std::string{"[C][N][E]"});
    SAME(*shown.line().mask().cursor, std::size_t{3});

    shown.press(Key{Code::enter});

    SAME(held(desk, "/home/1IMG_1.JPG"), std::string{"one"});

    shown.press(naming);
    shown.press(Key{Code::down});

    OUGHT(scene.where("↶  [C][N][E]").has_value());

    shown.press(Key{Code::up});
    shown.press(Key{Code::enter});

    SAME(*shown.line().mask().text, std::string{"[C][N][E]"});
}

// In a library, whose rows show what it knows of each, the names stand in the same place as
// elsewhere, and what it knows is back after.
TRIAL("Renaming: in a library") {
    Desk desk;
    Scene scene{{.screen = {110, 24}}};

    furnish(desk);
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"}, twa::Library{}));

    Shown shown{desk, scene};

    UNTIL(desk.loop, shown.folder().recognition() != nullptr);
    shown.rename({"IMG_1.JPG", "IMG_2.JPG"});

    SAME(shown.cell("IMG_2.JPG", 0).text, std::string{"IMG_2.JPG"});
    SAME(shown.cell("IMG_2.JPG", 1).text, std::string{"IMG_2.JPG"});

    shown.press(Key{Code::escape});

    OUGHT(shown.folder().recognition() != nullptr);
}

// A line opened while another waits takes its place, either way round; the filter comes back after
// it.
TRIAL("Renaming: beside the other lines") {
    Desk desk;
    Scene scene{{.screen = {110, 24}}};

    furnish(desk);

    Shown shown{desk, scene};

    shown.press(Key{U'f', Mods{.ctrl = true}});
    scene.type("IMG");
    shown.settle();
    shown.rename({"IMG_1.JPG", "IMG_2.JPG"});

    OUGHT(shown.view().rename_line() != nullptr);

    shown.press(Key{U'c', Mods{.alt = true}});

    OUGHT(shown.view().rename_line() == nullptr && shown.view().target_field() != nullptr);

    shown.press(naming);

    OUGHT(shown.view().rename_line() != nullptr && shown.view().target_field() == nullptr);

    shown.press(Key{Code::escape});

    OUGHT(scene.where(twa::said::filter::sign()).has_value());
}

// A narrow card shows the new names alone, its foot the old one of the entry under the cursor, and
// the rules a row each.
TRIAL("Renaming: in a narrow card") {
    Desk desk;
    Scene scene{{.screen = {40, 24}}};

    furnish(desk);

    Shown shown{desk, scene};

    shown.rename({"IMG_1.JPG", "IMG_2.JPG"});
    shown.line().mask().text = std::string{"[C][E]"};
    shown.folder().point("IMG_2.JPG");
    shown.settle();

    SAME(shown.cell("IMG_2.JPG", 0).text, std::string{"2.JPG"});
    SAME(shown.view().status(), std::string{"IMG_2.JPG"});
    SAME(shown.folder().marks().size(), std::size_t{2});

    shown.press(ruling);

    for (const std::string& each : {said::find(), said::replace(), said::extension(), said::counter_from()}) OUGHT(scene.where(each).has_value());

    shown.press(Key{Code::enter});

    SAME(held(desk, "/home/2.JPG"), std::string{"two"});
}

// Entries found in depth are renamed where they lie: the name another entry of their folder has is
// taken there, and the search shows them under the new names, still marked.
TRIAL("Renaming: entries found in depth") {
    Desk desk;
    Scene scene{{.screen = {110, 24}}};

    desk.make_folder("/home/A");
    desk.make_folder("/home/B");
    desk.write_file("/home/A/film.mkv", "a");
    desk.write_file("/home/A/2.srt", "s");
    desk.write_file("/home/B/film.mkv", "b");
    desk.write_file("/home/B/2.mkv", "c");

    Shown shown{desk, scene};
    twa::Filtering deep;

    deep.deep = true;
    shown.folder().filter(twa::Filter{"film", deep});
    UNTIL(desk.loop, !shown.folder().working());
    shown.settle();
    shown.rename({"A/film.mkv", "B/film.mkv"});
    shown.line().mask().text = std::string{"[C][E]"};
    shown.settle();

    SAME(shown.line().summed(), said::conflicts(1, "1"));

    shown.line().mask().text = std::string{"film [P][E]"};
    shown.settle();
    shown.press(Key{Code::enter});
    UNTIL(desk.loop, !shown.folder().working() && shown.folder().marks().size() == 2);
    shown.settle();

    SAME(held(desk, "/home/A/film A.mkv"), std::string{"a"});
    SAME(held(desk, "/home/B/film B.mkv"), std::string{"b"});
    SAME(shown.folder().names(), (std::vector<std::string>{"..", "A/film A.mkv", "B/film B.mkv"}));
}

// A mask that asks for the tags of sounds has them read, and only then; the names come as they are,
// one that lacks a tag wrong until the mask says what stands in its place. The list offers the
// fields of each kind of file in a list of their own, ← going back from it.
TRIAL("Renaming: by the tags of sounds") {
    Desk desk;
    Scene scene{{.screen = {110, 30}}};

    desk.write_file("/home/x.mp3", twa::trial::mp3({{"TPE1", "Kult"}, {"TIT2", "Arahja"}, {"TRCK", "3"}}));
    desk.write_file("/home/y.mp3", twa::trial::mp3({{"TIT2", "Wódka"}, {"TRCK", "12"}}));

    Shown shown{desk, scene};

    shown.rename({"x.mp3", "y.mp3"});

    const std::vector<std::optional<twa::Facts>>& facts = shown.folder().renaming()->facts;

    OUGHT(!facts[0] && !facts[1]);

    shown.line().mask().text = std::string{};
    shown.settle();
    shown.press(Key{Code::down});

    OUGHT(scene.where(said::music()).has_value() && scene.where(said::films()).has_value());

    for (int once = 0; once < 7; ++once) shown.press(Key{Code::down});

    shown.press(Key{Code::right});

    OUGHT(scene.where("[" + twa::fact_said(twa::Fact::album_artist) + "]").has_value());

    shown.press(Key{Code::enter});

    SAME(*shown.line().mask().text, "[" + twa::fact_said(twa::Fact::track) + "]");

    shown.press(Key{Code::down});

    for (int once = 0; once < 9; ++once) shown.press(Key{Code::down});

    shown.press(Key{Code::enter});

    OUGHT(scene.where("[" + twa::fact_said(twa::Fact::resolution) + "]").has_value());

    shown.press(Key{Code::left});

    OUGHT(scene.where(said::music()).has_value() && !scene.where("[" + twa::fact_said(twa::Fact::resolution) + "]").has_value());

    shown.press(Key{Code::escape});

    OUGHT(!scene.where(said::music()).has_value() && shown.view().rename_line() != nullptr);

    shown.line().mask().text = std::string{"[numer] [wykonawca] - [tytuł][E]"};
    shown.settle();

    SAME(shown.cell("x.mp3", 1).text, std::string{"03 Kult - Arahja.mp3"});
    SAME(shown.cell("y.mp3", 1).part, std::string{"bad"});
    SAME(shown.line().summed(), said::conflicts(1, "1"));

    shown.line().mask().text = std::string{"[numer] [wykonawca|?] - [tytuł][E]"};
    shown.settle();
    shown.line().mask().text = std::string{"[numer] [wykonawca|Ktoś] - [tytuł][E]"};
    shown.settle();
    shown.press(Key{Code::enter});

    OUGHT(shown.view().rename_line() == nullptr);
    OUGHT(tal::wait(desk.loop, desk.memory->look(Path{"/home/03 Kult - Arahja.mp3"})).has_value());
    OUGHT(tal::wait(desk.loop, desk.memory->look(Path{"/home/12 Ktoś - Wódka.mp3"})).has_value());
}

// In an archive twa writes the entries marked are renamed at once by writing it anew, places
// changed and all.
TRIAL("Renaming: in an archive") {
    Desk desk;
    Scene scene{{.screen = {110, 24}}};

    furnish(desk);

    Shown shown{desk, scene};
    const auto entry_at = [&desk](const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).value(); };

    (void)shown.screen->operations().pack(shown.files, {entry_at("/home/IMG_1.JPG"), entry_at("/home/IMG_2.JPG"), entry_at("/home/notes.txt")}, Path{"/home/all.zip"}, tal::archive::Format::zip);
    shown.settle();
    shown.folder().go(Path{"/home/all.zip"});
    shown.settle();
    shown.rename({"IMG_1.JPG", "IMG_2.JPG"});
    shown.press(ruling);
    shown.line().mask().text = std::string{"IMG_[C][E]"};
    shown.line().field(RenameLine::Entry::start)->text = std::string{"2"};
    shown.line().field(RenameLine::Entry::step)->text = std::string{"-1"};
    shown.settle();

    SAME(shown.line().summed(), said::fresh(2, "2"));

    shown.press(Key{Code::enter});

    SAME(twa::ended_said(*shown.screen->operations().all().back()), twa::said::operations::ended_rename(2, "2", "all.zip"));
    SAME(shown.folder().names(), (std::vector<std::string>{"..", "IMG_1.JPG", "IMG_2.JPG", "notes.txt"}));

    const std::optional<tal::Bytes> first = tal::wait(desk.loop, shown.files->read(Path{"/home/all.zip/IMG_1.JPG"}));

    SAME(first ? tal::text::of(*first) : std::string{}, std::string{"two"});
    SAME(shown.folder().marks().size(), std::size_t{2});

    shown.press(naming);
    shown.line().mask().text = std::string{"[tytuł][E]"};
    shown.settle();

    SAME(shown.line().summed(), said::archived());
    OUGHT(shown.line().mask().has_class("wrong"));
}
