#include <chrono>
#include <ctime>
#include <cstdint>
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
#include "filter.hpp"
#include "contents.hpp"
#include "folder.hpp"
#include "said.hpp"
#include "screen.hpp"

// The filter in depth: "⤓" (Alt+D) searches the whole tree below the folder of the card by the
// filter's text, what it finds shown in the card as it comes, with the folder each lies in; the
// `.twa` of libraries passed by; the search stopped, searched anew (Ctrl+R) and given up (Esc);
// what the queue takes away leaves the list; "Go to the file" (Ctrl+Enter) takes the card there.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::Conditions;
using twa::Filter;
using twa::Filtering;
using twa::FolderCard;
using twa::FolderView;
using twa::Matching;
using twa::Screen;
using twa::trial::Desk;

// A home with films in it and below it, a text beside them and the `.twa` of a library.
void furnish(Desk& desk) {
    desk.make_folder("/home/A/inner");
    desk.make_folder("/home/B");
    desk.make_folder("/home/.twa/trash");
    desk.write_file("/home/top.mkv", "t");
    desk.write_file("/home/A/x.mkv", "xx");
    desk.write_file("/home/A/inner/y.mkv", "yyy");
    desk.write_file("/home/B/z.txt", "z");
    desk.write_file("/home/.twa/trash/w.mkv", "w");
}

// Whether something stands at `where` on the disk of `desk`.
bool there(Desk& desk, const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value(); }

// A screen over the memory of `desk`, home at /home, shown on `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        settle();
    }

    // The folder card of the first pane, and its view.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[0]->card()); }

    [[nodiscard]] FolderView& view() const { return dynamic_cast<FolderView&>(*screen->workspace().panes()[0]->view()); }

    // Settles the loop of the desk and then the scene.
    void settle() const {
        QUIETED(desk_.loop);
        scene_.wait(0ms);
    }

    // Waits for the search in depth of the card to end, then settles.
    void searched() const {
        UNTIL(desk_.loop, !folder().working());
        settle();
    }

    // The text of the cell `column` of the row named `name` of the card.
    [[nodiscard]] std::string cell(const std::string& name, std::size_t column) const {
        const std::vector<std::string> names = folder().names();

        for (std::size_t row = 0; row < names.size(); ++row)
            if (names[row] == name) return folder().rows()->entry(row, column).text;

        return "(none)";
    }

    // The entry of the cell `column` of the row named `name` of the card.
    [[nodiscard]] tal::Entry entry(const std::string& name, std::size_t column) const {
        const std::vector<std::string> names = folder().names();

        for (std::size_t row = 0; row < names.size(); ++row)
            if (names[row] == name) return folder().rows()->entry(row, column);

        return tal::Entry{};
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;

private:
    Desk& desk_;
    Scene& scene_;
};

}

// The filter's text in depth finds names in the whole tree below the folder, each row named by its
// place under it and showing the folder it lies in ("" for the folder itself), the `.twa` of a
// library passed by; the row of state says what was searched, how much was found and its size.
// Without depth the same text finds only the folder's own entries again.
TRIAL("Delving: the filter in depth finds names in the whole tree") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();
    Filtering deep;

    deep.deep = true;
    card.filter(Filter{"mkv", deep});

    OUGHT(card.working());

    shown.searched();
    SAME(card.names(), (std::vector<std::string>{"..", "top.mkv", "A/x.mkv", "A/inner/y.mkv"}));
    SAME(shown.cell("A/x.mkv", 1), std::string{"A"});
    SAME(shown.cell("A/inner/y.mkv", 1), std::string{"A/inner"});
    SAME(shown.cell("top.mkv", 1), std::string{});
    SAME(card.delve()->folders, std::size_t{4});
    OUGHT(!card.changeable());
    OUGHT(scene.where(twa::said::filter::delved("mkv") + " " + twa::said::filter::hits(3, "3") + " · " + tal::text::size(6)).has_value());
    OUGHT(scene.where(twa::said::filter::place()).has_value());

    card.filter(Filter{"mkv", Filtering{}});
    shown.settle();

    OUGHT(!card.delve().has_value());
    SAME(card.names(), (std::vector<std::string>{"..", "top.mkv"}));
}

// Ctrl+F, Alt+D and the text typed search in depth; what the queue throws away leaves the list, and
// Ctrl+R searches anew, finding what came since. Ctrl+Enter on a find takes the card to its
// folder, the cursor on it, the search given up; the next filter starts without depth. Esc gives
// up a search back in the folder. A search stopped keeps what it found.
TRIAL("Delving: typed in the line, followed, searched anew, gone to") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    scene.press(Key{U'f', Mods{.ctrl = true}});
    shown.settle();
    scene.press(Key{U'd', Mods{.alt = true}});
    scene.type("mkv");
    shown.searched();

    SAME(card.names().size(), std::size_t{4});

    scene.press(Key{Code::enter});
    shown.settle();
    card.point("A/x.mkv");
    shown.settle();
    scene.press(Key{Code::remove});
    shown.settle();

    OUGHT(!there(desk, "/home/A/x.mkv"));
    SAME(card.names(), (std::vector<std::string>{"..", "top.mkv", "A/inner/y.mkv"}));

    desk.write_file("/home/B/new.mkv", "n");
    scene.press(Key{U'r', Mods{.ctrl = true}});
    shown.searched();

    SAME(card.names(), (std::vector<std::string>{"..", "B/new.mkv", "top.mkv", "A/inner/y.mkv"}));

    card.point("A/inner/y.mkv");
    shown.settle();
    scene.press(Key{Code::enter, Mods{.ctrl = true}});
    shown.settle();

    OUGHT(card.folder().same(Path{"/home/A/inner"}));
    OUGHT(!card.delve().has_value());
    OUGHT(card.filter().empty());
    SAME(card.names()[card.cursor()], std::string{"y.mkv"});

    card.go(Path{"/home"});
    shown.settle();
    scene.press(Key{U'f', Mods{.ctrl = true}});
    shown.settle();
    scene.press(Key{U'd', Mods{.alt = true}});
    scene.type("txt");
    shown.searched();

    SAME(card.names(), (std::vector<std::string>{"..", "B/z.txt"}));

    scene.press(Key{Code::escape});
    shown.settle();

    OUGHT(!card.delve().has_value());
    SAME(card.names(), (std::vector<std::string>{"..", ".twa", "A", "B", "top.mkv"}));

    Filtering deep;

    deep.deep = true;
    card.filter(Filter{"mkv", deep});
    card.stop();
    shown.settle();

    OUGHT(!card.working());
    OUGHT(card.delve().has_value());
}

// Sizes are read with units of 1024 and a decimal comma or point; days as a day of the calendar
// (from its midnight here, through its last moment) or as days back; anything else is not read.
TRIAL("Delving: sizes and days of the conditions read") {
    using namespace std::chrono;

    SAME(twa::size_given("700 MB"), std::optional<std::uint64_t>{700ULL << 20});
    SAME(twa::size_given(" 1,5 GB "), std::optional<std::uint64_t>{3ULL << 29});
    SAME(twa::size_given("1.5gb"), std::optional<std::uint64_t>{3ULL << 29});
    SAME(twa::size_given("3k"), std::optional<std::uint64_t>{3072});
    SAME(twa::size_given("12"), std::optional<std::uint64_t>{12});
    SAME(twa::size_given("12 B"), std::optional<std::uint64_t>{12});
    OUGHT(!twa::size_given("MB"));
    OUGHT(!twa::size_given("7 xb"));
    OUGHT(!twa::size_given("1,2,3"));

    const system_clock::time_point now = sys_days{year{2026} / 12 / 22} + 15h;

    SAME(twa::moment_given("7 dni", now, false), std::optional{now - days{7}});
    SAME(twa::moment_given("7 days", now, true), std::optional{now - days{7}});
    SAME(twa::moment_given("1 d", now, false), std::optional{now - days{1}});

    std::tm fields{};

    fields.tm_year = 126;
    fields.tm_mon = 11;
    fields.tm_mday = 1;
    fields.tm_isdst = -1;

    const system_clock::time_point midnight = system_clock::from_time_t(std::mktime(&fields));

    SAME(twa::moment_given("1.12.2026", now, false), std::optional{midnight});
    SAME(twa::moment_given("2026-12-01", now, false), std::optional{midnight});
    OUGHT(*twa::moment_given("1.12.2026", now, true) > midnight + hours{22});
    OUGHT(*twa::moment_given("1.12.2026", now, true) < midnight + hours{26});
    OUGHT(!twa::moment_given("32.1.2026", now, false));
    OUGHT(!twa::moment_given("1.12", now, false));
    OUGHT(!twa::moment_given("1-12.2026", now, false));
    OUGHT(!twa::moment_given("7 lat", now, false));
}

// The content of files found as the text is, without case: in UTF-8, in UTF-16 by its mark of
// order, in the code page of Windows 1250; a binary file passed by unless a mask names files; the
// line shown with the find marked, a long one cut around it.
TRIAL("Delving: the content of files found as the text is") {
    Desk desk;
    Scene scene{{.screen = {140, 30}}};

    furnish(desk);
    desk.write_file("/home/A/a.nfo", "<title>Shining</title>\n  <director>Stanley Kubrick</director>\n");
    desk.write_file("/home/B/b.nfo", std::string{"\xFF\xFE", 2} + std::string{"K\0u\0b\0r\0i\0c\0k\0 \0h\0e\0r\0e\0", 24});
    desk.write_file("/home/c.bin", std::string{"\0\1Kubrick", 9});
    desk.write_file("/home/d.txt", "\xAF\xF3\xB3w Kubrick");
    desk.write_file("/home/e.txt", "nothing here");

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();
    Filtering deep;

    deep.deep = true;
    card.filter(Filter{{}, deep, Conditions{"kubrick"}});
    shown.searched();

    SAME(card.names(), (std::vector<std::string>{"..", "A/a.nfo", "B/b.nfo", "d.txt"}));
    SAME(shown.cell("A/a.nfo", 2), std::string{"<director>Stanley Kubrick</director>"});
    SAME(shown.entry("A/a.nfo", 2).marks, (std::vector<tal::Mark>{tal::Mark{18, 25, "hit", {}}}));
    SAME(shown.cell("B/b.nfo", 2), std::string{"Kubrick here"});
    SAME(shown.cell("d.txt", 2), std::string{"Żółw Kubrick"});
    OUGHT(scene.where(twa::said::filter::hit()).has_value());

    Filtering masked = deep;

    masked.matching = Matching::mask;
    card.filter(Filter{"*.bin", masked, Conditions{"kubrick"}});
    shown.searched();

    SAME(card.names(), (std::vector<std::string>{"..", "c.bin"}));

    card.filter(Filter{{}, Filtering{}, Conditions{"kubrick"}});
    shown.searched();

    SAME(card.names(), (std::vector<std::string>{"..", "d.txt"}));
    OUGHT(scene.where(twa::said::filter::sought("kubrick") + " " + twa::said::filter::hits(1, "1")).has_value());

    const twa::Hit far = twa::hit_shown(std::string(100, 'a') + "Kubrick" + std::string(300, 'b'), {tal::Mark{100, 107, "hit", {}}});

    SAME(far.line.substr(0, 3), std::string{"…"});
    SAME(far.line.substr(far.line.size() - 3), std::string{"…"});
    SAME(far.line.substr(far.marks.front().from, 7), std::string{"Kubrick"});
}

// Alt+S opens the line of conditions under the filter's line, Tab going round its fields: a bound
// of size keeps the files it fits (folders stay in a folder, not in a search); one that cannot be
// read turns red and says how to write it, the card keeping what it showed; in depth the bound
// alone searches the tree for files. Alt+S again closes the line and its conditions.
TRIAL("Delving: conditions in their line, a wrong bound said") {
    Desk desk;
    Scene scene{{.screen = {140, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    scene.press(Key{U'f', Mods{.ctrl = true}});
    shown.settle();
    scene.press(Key{U's', Mods{.alt = true}});
    shown.settle();

    OUGHT(shown.view().condition_fields()[1] != nullptr);
    OUGHT(scene.where(twa::said::filter::contains()).has_value());

    scene.press(Key{Code::tab});
    scene.press(Key{Code::tab});
    scene.type("2");
    shown.settle();

    SAME(card.names(), (std::vector<std::string>{"..", ".twa", "A", "B"}));

    scene.type("x");
    shown.settle();

    OUGHT(shown.view().condition_fields()[1]->has_class("wrong"));
    OUGHT(scene.where(twa::said::filter::size_unread()).has_value());
    SAME(card.names(), (std::vector<std::string>{"..", ".twa", "A", "B"}));

    scene.press(Key{Code::backspace});
    scene.press(Key{U'd', Mods{.alt = true}});
    shown.searched();

    SAME(card.names(), (std::vector<std::string>{"..", "A/x.mkv", "A/inner/y.mkv"}));

    scene.press(Key{U's', Mods{.alt = true}});
    shown.settle();

    OUGHT(shown.view().condition_fields()[1] == nullptr);
    OUGHT(!card.delve().has_value());
}
