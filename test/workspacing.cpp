#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/geometry.hpp"
#include "tal/json.hpp"
#include "tal/layout.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"

#include "tal/testing.hpp"

#include "arrangement.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "pane.hpp"
#include "workspace.hpp"

// The workspace: panes split to any side, numbered in the order of the tree, closed with their
// splits folding, the active one found by number, by side and in turn; a pane closes with its last
// tab, but the only pane keeps its last; the tree saved and read back.

namespace {

using namespace std::chrono_literals;
using tal::Document;
using tal::Path;
using tal::testing::Scene;
using twa::FolderView;
using twa::Pane;
using twa::Side;
using twa::Workspace;
using twa::trial::Desk;

// A view of `folder` on the disk of `desk`.
std::shared_ptr<FolderView> viewed(Desk& desk, const char* folder) { return std::make_shared<FolderView>(tal::Port<tal::fs::Files>{desk.memory}, Path{folder}); }

// A pane showing `folder`.
std::shared_ptr<Pane> paned(Desk& desk, const char* folder) {
    auto made = std::make_shared<Pane>();

    (void)made->open(viewed(desk, folder));

    return made;
}

// The titles of the shown tabs of the panes of `space` in order.
std::vector<std::string> titles(const Workspace& space) {
    std::vector<std::string> made;

    for (const Pane* one : space.panes()) made.push_back(one->shown_view()->title());

    return made;
}

// The numbers the panes of `space` show, in order.
std::vector<std::string> numbers(const Workspace& space) {
    std::vector<std::string> made;

    for (const Pane* one : space.panes()) made.push_back(*one->heading);

    return made;
}

// The title of the shown tab of the active pane of `space`.
std::string active(const Workspace& space) { return space.active()->shown_view()->title(); }

}

// A pane split to the right stands beside it, halving its room; split down inside a split across, a
// split down takes its place; split again across inside the split across, the new pane stands
// beside it in that split. The numbers follow the tree. Closing a pane gives its room to its
// neighbours, and a split left with one pane gives that pane its place and part; the only pane
// stays. A pane split to the left or up has the new pane before it.
TRIAL("Workspace: panes split to any side, numbered, closed with their splits folding") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};
    Document document{scene.time()};

    desk.folder("/a");
    desk.folder("/b");
    desk.folder("/c");
    desk.folder("/d");

    Workspace& space = document.children().add<Workspace>();

    space.hold(paned(desk, "/a"));
    scene.show(document);
    QUIETED(desk.loop);

    Pane& a = *space.panes()[0];
    Pane& b = space.split(a, Side::right, viewed(desk, "/b"));

    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(titles(space), (std::vector<std::string>{"a", "b"}));
    SAME(numbers(space), (std::vector<std::string>{"1", "2"}));
    SAME(a.area().size.wide, 40);
    SAME(active(space), std::string{"b"});

    Pane& c = space.split(b, Side::down, viewed(desk, "/c"));

    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(titles(space), (std::vector<std::string>{"a", "b", "c"}));
    SAME(c.area().size.high, 12);
    SAME(b.area().size.wide, 40);

    Pane& d = space.split(a, Side::right, viewed(desk, "/d"));

    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(titles(space), (std::vector<std::string>{"a", "d", "b", "c"}));
    SAME(numbers(space), (std::vector<std::string>{"1", "2", "3", "4"}));
    SAME(a.area().size.wide, 20);
    SAME(d.area().size.wide, 20);

    (void)space.split(a, Side::left, viewed(desk, "/b"));
    QUIETED(desk.loop);

    SAME(titles(space), (std::vector<std::string>{"b", "a", "d", "b", "c"}));

    OUGHT(space.close(*space.panes()[0]));
    OUGHT(space.close(b));
    scene.wait(0ms);

    SAME(titles(space), (std::vector<std::string>{"a", "d", "c"}));
    SAME(numbers(space), (std::vector<std::string>{"1", "2", "3"}));
    SAME(active(space), std::string{"d"});
    SAME(c.area().size.high, 24);
    OUGHT(dynamic_cast<tal::Split*>(c.parent()) != nullptr && (*dynamic_cast<tal::Split*>(c.parent())->axis == tal::Axis::horizontal));

    Pane& e = space.split(c, Side::down, viewed(desk, "/b"));
    auto& root = dynamic_cast<tal::Split&>(*a.parent());

    root.part(a, 1);
    root.part(d, 1);
    root.part(*c.parent(), 3);
    scene.wait(0ms);

    const int wide = c.area().size.wide;

    SAME(wide, 48);

    OUGHT(space.close(e));
    scene.wait(0ms);

    SAME(c.area().size.wide, wide);
    SAME(c.area().size.high, 24);

    OUGHT(space.close(d));
    OUGHT(space.close(a));

    SAME(titles(space), (std::vector<std::string>{"c"}));
    OUGHT(c.parent() == &space);
    OUGHT(!space.close(c));
    OUGHT(!space.close(a));

    (void)space.split(c, Side::left, viewed(desk, "/a"));
    (void)space.split(c, Side::up, viewed(desk, "/b"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(titles(space), (std::vector<std::string>{"a", "b", "c"}));
    SAME(c.area().size.high, 12);

    THREW(space.hold(nullptr));
    THREW(space.hold(std::make_shared<tal::Split>(tal::Axis::horizontal)));
}

// By number, by side (the nearest pane beyond that edge which shares some of it; of equal ones, the
// one sharing more, then the one whose middle lies nearer), and in turn round the ends; a number
// or side without a pane changes nothing.
TRIAL("Workspace: the active pane by number, by side and in turn") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};
    Document document{scene.time()};

    for (const char* one : {"/a", "/b", "/c", "/d"}) desk.folder(one);

    Workspace& space = document.children().add<Workspace>();

    space.hold(paned(desk, "/a"));
    scene.show(document);

    Pane& a = *space.panes()[0];
    Pane& b = space.split(a, Side::right, viewed(desk, "/b"));

    (void)space.split(b, Side::down, viewed(desk, "/c"));
    (void)space.split(a, Side::down, viewed(desk, "/d"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(titles(space), (std::vector<std::string>{"a", "d", "b", "c"}));

    OUGHT(space.focus(1));
    SAME(active(space), std::string{"a"});

    OUGHT(space.focus(Side::right));
    SAME(active(space), std::string{"b"});

    OUGHT(space.focus(Side::down));
    SAME(active(space), std::string{"c"});

    OUGHT(!space.focus(Side::down));
    OUGHT(!space.focus(Side::right));
    OUGHT(space.focus(Side::left));
    SAME(active(space), std::string{"d"});

    OUGHT(space.focus(Side::up));
    SAME(active(space), std::string{"a"});

    OUGHT(!space.focus(std::size_t{5}));
    OUGHT(!space.focus(std::size_t{0}));
    SAME(active(space), std::string{"a"});

    space.next(false);
    SAME(active(space), std::string{"d"});

    space.next(true);
    SAME(active(space), std::string{"a"});

    space.next(true);
    SAME(active(space), std::string{"c"});

    space.next(false);
    SAME(active(space), std::string{"a"});

    OUGHT(space.panes()[0]->states().has(tal::State::current));
    OUGHT(!space.panes()[1]->states().has(tal::State::current));

    scene.click({70, 18});

    SAME(active(space), std::string{"c"});
    OUGHT(space.panes()[3]->states().has(tal::State::current));

    auto& right = dynamic_cast<tal::Split&>(*b.parent());

    right.moved(0, 6);
    scene.wait(0ms);
    (void)space.focus(2);

    OUGHT(space.focus(Side::right));
    SAME(active(space), std::string{"c"});

    right.moved(0, 2);
    scene.wait(0ms);
    (void)space.focus(2);

    OUGHT(space.focus(Side::right));
    SAME(active(space), std::string{"b"});
}

// A pane's tabs: opened after the shown one, closed by the middle button on a name; a pane whose
// last tab closes goes, but the only pane keeps its last tab.
TRIAL("Workspace: a pane goes with its last tab, the only pane keeps its last") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};
    Document document{scene.time()};

    for (const char* one : {"/a", "/b", "/c"}) desk.folder(one);

    Workspace& space = document.children().add<Workspace>();

    space.hold(paned(desk, "/a"));
    scene.show(document);

    Pane& a = *space.panes()[0];
    Pane& b = space.split(a, Side::right, viewed(desk, "/b"));

    (void)b.open(viewed(desk, "/c"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(b.count(), std::size_t{2});
    SAME(b.shown_view()->title(), std::string{"c"});
    OUGHT(scene.row(0).find(" c ") != std::string::npos);

    b.current = 0;
    (void)b.open(viewed(desk, "/a"));

    SAME(b.title(1), std::string{"a"});
    SAME(*b.current, std::size_t{1});

    b.close(1);
    b.close(1);

    SAME(b.count(), std::size_t{1});

    b.close(0);

    SAME(titles(space), (std::vector<std::string>{"a"}));
    OUGHT(space.panes()[0]->kept.operator*());

    space.panes()[0]->close(0);

    SAME(titles(space), (std::vector<std::string>{"a"}));

    Pane& again = space.split(*space.panes()[0], Side::down, viewed(desk, "/b"));

    (void)again;
    QUIETED(desk.loop);
    scene.wait(0ms);
    scene.click({4, 12}, tal::MouseButton::middle);
    scene.wait(0ms);

    SAME(titles(space), (std::vector<std::string>{"a"}));
}

// The tree saved and read back gives the same panes, splits, parts, tabs and shown tabs, the active
// pane by its number; records that are not a layout are malformed.
TRIAL("Workspace: the tree saved and read back") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};
    Document document{scene.time()};

    for (const char* one : {"/a", "/b", "/c"}) desk.folder(one);

    Workspace& space = document.children().add<Workspace>();

    space.hold(paned(desk, "/a"));
    scene.show(document);

    Pane& a = *space.panes()[0];
    Pane& b = space.split(a, Side::right, viewed(desk, "/b"));

    (void)space.split(b, Side::down, viewed(desk, "/c"));
    (void)b.open(viewed(desk, "/a"));
    b.current = 0;
    dynamic_cast<tal::Split&>(*a.parent()).moved(0, 10);
    QUIETED(desk.loop);
    scene.wait(0ms);

    const std::string first = tal::json::written(space.saved());
    Workspace& other = document.children().add<Workspace>();
    const tal::json::Value record = tal::json::parsed(first);

    other.hold(twa::arranged(*record.find("root"), tal::Port<tal::fs::Files>{desk.memory}));
    (void)other.focus(static_cast<std::size_t>(record.find("active")->integer()));
    QUIETED(desk.loop);

    SAME(tal::json::written(other.saved()), first);

    for (const char* bad : {R"([])", R"({"pane": {"tabs": []}})", R"({"split": {"axis": "across", "children": [{"pane": {"tabs": [{"kind": "folder", "path": "/a"}]}}]}})",
                            R"({"split": {"axis": "sideways", "children": []}})", R"({"other": 1})", R"({"pane": {"tabs": [{"kind": "music"}]}})",
                            R"({"pane": {"tabs": [{"kind": 3}]}})", R"({"pane": {"tabs": [7]}})"})
        THREW((void)twa::arranged(tal::json::parsed(bad), tal::Port<tal::fs::Files>{desk.memory}));

    const tal::json::Value odd = tal::json::parsed(
        R"({"split": {"axis": "down", "parts": [0, "x"], "children": [{"pane": {"tabs": [{"kind": "folder", "path": "/a"}], "shown": 9}}, {"pane": {"tabs": [{"kind": "folder", "path": "/b"}]}}]}})");
    Workspace& third = document.children().add<Workspace>();

    third.hold(twa::arranged(odd, tal::Port<tal::fs::Files>{desk.memory}));
    QUIETED(desk.loop);

    SAME(titles(third), (std::vector<std::string>{"a", "b"}));
    SAME(dynamic_cast<tal::Split&>(*third.panes()[0]->parent()).part(*third.panes()[0]), 1.0);
}
