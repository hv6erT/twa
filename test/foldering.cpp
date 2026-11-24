#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/document.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/geometry.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/style.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "said.hpp"

// A folder view: the entries of a folder in order under the way up, going in and out with the
// cursor where it belongs and a history, marks by keys and clicks kept over a new read, a read that
// takes long showing a spinner and stopping, a read that fails leaving the view, the folder read
// again when it changes on disk, letters moving the cursor, and the view's record.

namespace {

using namespace std::chrono_literals;
using tal::Document;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::Spot;
using tal::testing::Scene;
using twa::FolderView;
using twa::Order;
using twa::Sorting;
using twa::trial::Desk;

// A desk with the home of the trials: two folders and three files of different sizes.
void furnished(Desk& desk) {
    desk.folder("/home/b");
    desk.folder("/home/A");
    desk.folder("/home/A/inner");
    desk.file("/home/c.txt", "0123456789");
    desk.file("/home/a10.txt", "0");
    desk.file("/home/a9.txt", "01234");
}

// The names of the marked entries of `view` in order.
std::vector<std::string> marked_names(const FolderView& view) {
    std::vector<std::string> made;

    for (const tal::fs::Entry& one : view.marked()) made.emplace_back(one.where.name());

    return made;
}

// The name under the cursor of `view`, ".." on the way up.
std::string under(const FolderView& view) {
    const std::optional<tal::fs::Entry> one = view.current();

    return one ? std::string{one->where.name()} : "..";
}

}

// Folders come before files, the way up before them, each as people sort names: case aside, numbers
// by their value. By size the files go from the smallest, folders still first by name, whatever
// size a disk gives them; by date alike; the other way reverses each group, the way up staying
// first. The status row counts the entries; a root has no way up.
TRIAL("FolderView: entries in order, folders first, the way up first") {
    Desk desk;
    Scene scene{{.screen = {60, 12}}};
    Document document{scene.time()};

    furnished(desk);

    FolderView& view = document.children().add<FolderView>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"});

    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(view.names(), (std::vector<std::string>{"..", "A", "b", "a9.txt", "a10.txt", "c.txt"}));
    SAME(view.title(), std::string{"home"});
    OUGHT(scene.row(11).find(twa::said::folder::summary(5, "5")) != std::string::npos);

    view.sort(Sorting{Order::size, false});

    SAME(view.names(), (std::vector<std::string>{"..", "A", "b", "a10.txt", "a9.txt", "c.txt"}));

    view.sort(Sorting{Order::size, true});

    SAME(view.names(), (std::vector<std::string>{"..", "b", "A", "c.txt", "a9.txt", "a10.txt"}));

    view.sort(Sorting{Order::name, true});

    SAME(view.names(), (std::vector<std::string>{"..", "b", "A", "c.txt", "a10.txt", "a9.txt"}));

    scene.wait(0ms);

    OUGHT(scene.row(0).find("↓") != std::string::npos);

    FolderView& root = document.children().add<FolderView>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/"});

    QUIETED(desk.loop);

    SAME(root.names(), (std::vector<std::string>{"home"}));

    desk.slow->sizes = {{"A", 5}, {"b", 1}};

    FolderView& sized = document.children().add<FolderView>(tal::Port<tal::fs::Files>{desk.slow}, Path{"/home"}, Sorting{Order::size, false});

    QUIETED(desk.loop);

    SAME(sized.names(), (std::vector<std::string>{"..", "A", "b", "a10.txt", "a9.txt", "c.txt"}));
}

// Enter on a folder goes in, the cursor on the first row; going up puts the cursor on the folder
// left; back and forward walk the history, the cursor where it stood; a new folder after going back
// forgets what lay forward. A folder that cannot be read leaves the view, its history and its title
// as they were, the trouble in the status row.
TRIAL("FolderView: in and out, the cursor on the folder left, back and forward") {
    Desk desk;
    Scene scene{{.screen = {60, 12}}};
    Document document{scene.time()};

    furnished(desk);

    FolderView& view = document.children().add<FolderView>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"});

    scene.show(document);
    QUIETED(desk.loop);
    view.focus_in();
    view.point("A");
    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(view.folder().same(Path{"/home/A"}));
    SAME(view.names(), (std::vector<std::string>{"..", "inner"}));
    SAME(view.title(), std::string{"A"});
    SAME(under(view), std::string{".."});

    view.point("inner");
    view.go(Path{"/home/A/inner"});
    QUIETED(desk.loop);
    view.up();
    QUIETED(desk.loop);

    OUGHT(view.folder().same(Path{"/home/A"}));
    SAME(under(view), std::string{"inner"});

    view.up();
    QUIETED(desk.loop);

    SAME(under(view), std::string{"A"});

    view.back();
    QUIETED(desk.loop);

    OUGHT(view.folder().same(Path{"/home/A"}));
    SAME(under(view), std::string{"inner"});

    view.back();
    QUIETED(desk.loop);

    OUGHT(view.folder().same(Path{"/home/A/inner"}));

    view.forward();
    QUIETED(desk.loop);

    OUGHT(view.folder().same(Path{"/home/A"}));
    SAME(under(view), std::string{"inner"});

    view.go(Path{"/home/b"});
    QUIETED(desk.loop);
    view.forward();
    QUIETED(desk.loop);

    OUGHT(view.folder().same(Path{"/home/b"}));

    view.go(Path{"/home/none"});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(view.folder().same(Path{"/home/b"}));
    SAME(view.title(), std::string{"b"});
    OUGHT(!view.trouble().empty());
    OUGHT(scene.row(11).find("/home/none") != std::string::npos);

    view.back();
    QUIETED(desk.loop);

    OUGHT(view.folder().same(Path{"/home/A"}));
    OUGHT(view.trouble().empty());

    view.up();
    QUIETED(desk.loop);
    view.point("..");
    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);

    OUGHT(view.folder().same(Path{"/"}));
    SAME(under(view), std::string{"home"});

    view.up();
    QUIETED(desk.loop);

    OUGHT(view.folder().same(Path{"/"}));
}

// Space marks the entry under the cursor (or unmarks it) and moves down; marking and stepping goes
// either way; all and none; Ctrl and a click marks one entry, Shift and a click every entry from
// the cursor. The way up is never marked. The status row gives the count and the size of the files.
// A new read keeps the marks and the cursor by name, also when the folder changes on disk, which
// the view notices by itself.
TRIAL("FolderView: marks by keys and clicks, kept over a new read and a change on disk") {
    Desk desk;
    Scene scene{{.screen = {60, 12}}};
    Document document{scene.time()};

    furnished(desk);

    FolderView& view = document.children().add<FolderView>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"});

    scene.show(document);
    document.sheet(tal::StyleSheet::parsed(R"({"rules": [{"select": "table:mark::folder", "style": {"bold": true}}], "glyphs": {}})"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    view.toggle();

    SAME(marked_names(view), std::vector<std::string>{});
    SAME(under(view), std::string{"A"});

    view.toggle();
    view.toggle();
    scene.wait(0ms);

    SAME(marked_names(view), (std::vector<std::string>{"A", "b"}));
    OUGHT(!scene.at({0, 1}).look.bold);
    OUGHT(scene.at({0, 2}).look.bold);

    view.point("b");
    view.toggle();

    SAME(marked_names(view), (std::vector<std::string>{"A"}));

    view.point("c.txt");
    view.stepped(true);
    view.stepped(true);

    SAME(marked_names(view), (std::vector<std::string>{"A", "a10.txt", "c.txt"}));
    SAME(under(view), std::string{"a9.txt"});

    scene.wait(0ms);

    OUGHT(scene.row(11).find(twa::said::folder::marked(3, "3", tal::text::size(11))) != std::string::npos);

    view.select_all(false);

    SAME(marked_names(view), std::vector<std::string>{});

    view.select_all(true);

    SAME(marked_names(view), (std::vector<std::string>{"A", "b", "a9.txt", "a10.txt", "c.txt"}));

    view.select_all(false);
    view.point("A");
    scene.wait(0ms);
    document.mouse(tal::Press::down, tal::MouseButton::left, Spot{2, 5}, Mods{.ctrl = true});
    document.mouse(tal::Press::up, tal::MouseButton::left, Spot{2, 5}, Mods{.ctrl = true});
    scene.wait(1s);

    SAME(marked_names(view), (std::vector<std::string>{"a10.txt"}));

    view.point("b");
    document.mouse(tal::Press::down, tal::MouseButton::left, Spot{2, 6}, Mods{.shift = true});
    document.mouse(tal::Press::up, tal::MouseButton::left, Spot{2, 6}, Mods{.shift = true});
    scene.wait(1s);

    SAME(marked_names(view), (std::vector<std::string>{"b", "a9.txt", "a10.txt", "c.txt"}));
    SAME(under(view), std::string{"c.txt"});

    scene.click({2, 1});
    scene.wait(1s);

    SAME(marked_names(view), (std::vector<std::string>{"b", "a9.txt", "a10.txt", "c.txt"}));
    SAME(under(view), std::string{".."});

    view.point("b");
    view.refresh();
    QUIETED(desk.loop);

    SAME(marked_names(view), (std::vector<std::string>{"b", "a9.txt", "a10.txt", "c.txt"}));
    SAME(under(view), std::string{"b"});

    desk.file("/home/a1.txt", "new");
    QUIETED(desk.loop);

    SAME(view.names(), (std::vector<std::string>{"..", "A", "b", "a1.txt", "a9.txt", "a10.txt", "c.txt"}));
    SAME(marked_names(view), (std::vector<std::string>{"b", "a9.txt", "a10.txt", "c.txt"}));
    SAME(under(view), std::string{"b"});

    desk.gone("/home/b");
    QUIETED(desk.loop);

    SAME(marked_names(view), (std::vector<std::string>{"a9.txt", "a10.txt", "c.txt"}));
    SAME(under(view), std::string{".."});
}

// A read that takes more than 150 ms shows the spinner with the folder and the button "Stop";
// stopping leaves the view where it was, and the read when it comes is not shown. A read that ends
// before 150 ms shows no spinner. A new read gives up the one under way.
TRIAL("FolderView: a long read spins and stops") {
    Desk desk;
    Scene scene{{.screen = {60, 12}}};
    Document document{scene.time()};

    furnished(desk);

    FolderView& view = document.children().add<FolderView>(tal::Port<tal::fs::Files>{desk.slow}, Path{"/home"});

    scene.show(document);
    QUIETED(desk.loop);
    desk.slow->hold();
    view.go(Path{"/home/A"});
    QUIETED(desk.loop);
    scene.wait(100ms);

    OUGHT(view.reading());
    OUGHT(scene.row(11).find(twa::said::folder::reading("/home/A")) == std::string::npos);

    scene.wait(100ms);

    OUGHT(scene.row(11).find(twa::said::folder::reading("/home/A")) != std::string::npos);
    OUGHT(scene.row(11).find(twa::said::folder::stop()) != std::string::npos);

    const std::string first = scene.row(11);

    scene.wait(100ms);

    OUGHT(scene.row(11) != first);

    scene.click({57, 11});
    scene.wait(0ms);

    OUGHT(!view.reading());
    OUGHT(view.folder().same(Path{"/home"}));
    OUGHT(scene.row(11).find(twa::said::folder::stop()) == std::string::npos);

    desk.slow->release();
    QUIETED(desk.loop);

    OUGHT(view.folder().same(Path{"/home"}));

    desk.slow->hold();
    view.go(Path{"/home/A"});
    view.go(Path{"/home/b"});
    QUIETED(desk.loop);

    SAME(desk.slow->waiting(), 2);

    desk.slow->release();
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(view.folder().same(Path{"/home/b"}));
    OUGHT(scene.row(11).find(twa::said::folder::stop()) == std::string::npos);

    view.stop();

    OUGHT(view.folder().same(Path{"/home/b"}));
}

// Letters typed within a second of each other make the start of a name, case aside; the cursor goes
// to the first name from it that starts so. After a second's pause the letters start again.
TRIAL("FolderView: letters move the cursor to a name") {
    Desk desk;
    Scene scene{{.screen = {60, 12}}};
    Document document{scene.time()};

    furnished(desk);

    FolderView& view = document.children().add<FolderView>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"});

    scene.show(document);
    QUIETED(desk.loop);
    view.focus_in();
    scene.type("a1");

    SAME(under(view), std::string{"a10.txt"});

    scene.wait(2s);
    scene.type("C");

    SAME(under(view), std::string{"c.txt"});

    scene.wait(2s);
    scene.type("a");

    SAME(under(view), std::string{"A"});

    scene.type("9");

    SAME(under(view), std::string{"a9.txt"});

    scene.wait(2s);
    scene.type("z");

    SAME(under(view), std::string{"a9.txt"});
}

// The record of a view keeps its folder, order and cursor, and a view made from it shows the same;
// a twin shows the same folder in its own way. A record without a path is malformed.
TRIAL("FolderView: its record and its twin") {
    Desk desk;
    Scene scene{{.screen = {60, 12}}};
    Document document{scene.time()};

    furnished(desk);

    FolderView& view = document.children().add<FolderView>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"}, Sorting{Order::size, true});

    scene.show(document);
    QUIETED(desk.loop);
    view.point("a9.txt");

    const tal::json::Value record = view.saved();

    SAME(tal::json::written(record), std::string{R"({"kind":"folder","path":"/home","sort":"size","down":true,"cursor":"a9.txt"})"});

    const std::shared_ptr<FolderView> again = FolderView::restored(tal::Port<tal::fs::Files>{desk.memory}, record);
    FolderView& shown = static_cast<FolderView&>(document.children().add(again));

    QUIETED(desk.loop);

    SAME(shown.names(), view.names());
    SAME(under(shown), std::string{"a9.txt"});
    OUGHT(shown.sorting() == (Sorting{Order::size, true}));

    FolderView& twin = static_cast<FolderView&>(document.children().add(view.twin()));

    QUIETED(desk.loop);

    SAME(twin.names(), view.names());
    SAME(under(twin), std::string{"a9.txt"});

    THREW((void)FolderView::restored(tal::Port<tal::fs::Files>{desk.memory}, tal::json::parsed(R"({"kind":"folder"})")));
    THREW((void)FolderView::restored(tal::Port<tal::fs::Files>{desk.memory}, tal::json::parsed(R"([1])")));
}
