#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/geometry.hpp"
#include "tal/json.hpp"
#include "tal/layout.hpp"
#include "tal/layouts.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/style.hpp"

#include "tal/testing.hpp"

#include "arrangement.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "workspace.hpp"
#include "preview.hpp"
#include "options.hpp"
#include "said.hpp"

// The workspace: panes laid out as one of eight layouts, numbered in order, each holding its own
// cards; the layout changed with the cards kept; cards added, closed, moved, picked and turned; the
// active pane by number, by side and in turn; a pane chosen; the whole saved and read back, the
// layouts of the times before too; the cards that follow others pointing at their panes.

namespace {

using namespace std::chrono_literals;
using tal::Document;
using tal::Path;
using tal::testing::Scene;
using twa::Card;
using twa::Choice;
using twa::Deck;
using twa::FolderCard;
using twa::Pane;
using twa::Side;
using twa::Workspace;
using twa::trial::Desk;

// A card of `folder` on the disk of `desk`.
std::shared_ptr<Card> carded(Desk& desk, const char* folder) { return std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{folder}); }

// A deck of cards of `folders` on the disk of `desk`, showing the one numbered `shown`.
Deck decked(Desk& desk, std::vector<const char*> folders, std::size_t shown = 0) {
    Deck made;

    for (const char* one : folders) made.cards.push_back(carded(desk, one));

    made.shown = shown;

    return made;
}

// The cards of the panes of `space`, a pane's titles joined by commas, the shown one after *.
std::vector<std::string> piles(const Workspace& space) {
    std::vector<std::string> made;

    for (const Pane* pane : space.panes()) {
        std::string one;

        for (const std::shared_ptr<Card>& card : pane->cards()) one += (one.empty() ? "" : ",") + std::string{card.get() == pane->card() ? "*" : ""} + card->title();

        made.push_back(one);
    }

    return made;
}

// Whether `one` is `view` or lies inside it.
bool within(const tal::Node* one, const tal::Node& view) {
    for (; one != nullptr; one = one->parent())
        if (one == &view) return true;

    return false;
}

// The title of the card the active pane of `space` shows.
std::string active(const Workspace& space) { return space.active()->card()->title(); }

// Counts the `Shown` told by a workspace.
struct Counted {
    explicit Counted(Workspace& space) : hook(space.on<twa::Shown>([this](twa::Shown&) { ++told; })) {}

    int told = 0;
    tal::Hook hook;
};

}

// Every layout holds its panes, numbered in order, where its shape lays them: two side by side, two
// over each other, a large one beside two. Changing the layout seats the panes there were as
// `seated` says, the cell chosen (or the last): with more cells the chosen one and the last ones
// hold new empty panes, the panes there were taking the rest in order; with fewer, the chosen
// cell's pane takes in the cards of the panes past the layout's. The active pane stays active while
// it stays; when it goes, the pane its cards joined is, showing the card it showed. Turned, a pane
// shows the card before or after its own, round the ends. A count of decks other than the layout's
// panes, or a layout twa does not know throw, leaving the panes as they were; a deck without cards
// leaves its pane empty.
TRIAL("Workspace: the layouts, the cards kept as they change") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};
    Document document{scene.time()};

    for (const char* one : {"/a", "/b", "/c", "/d", "/e"}) desk.make_folder(one);

    Workspace& space = document.children().add<Workspace>();
    const auto pane_at = [](const std::vector<tal::workspace::Seat>& seats) {
        std::vector<int> made;

        for (const tal::workspace::Seat& one : seats) made.push_back(one.pane ? static_cast<int>(*one.pane) : -1);

        return made;
    };

    SAME(pane_at(tal::workspace::seated(2, 4, 1)), (std::vector<int>{0, -1, 1, -1}));
    SAME(pane_at(tal::workspace::seated(2, 4, std::nullopt)), (std::vector<int>{0, 1, -1, -1}));
    SAME(pane_at(tal::workspace::seated(1, 3, 0)), (std::vector<int>{-1, 0, -1}));
    SAME(pane_at(tal::workspace::seated(3, 3, 9)), (std::vector<int>{0, 1, 2}));
    SAME(tal::workspace::seated(4, 2, 0)[0].joined, (std::vector<std::size_t>{2, 3}));
    OUGHT(tal::workspace::seated(4, 2, 0)[1].joined.empty());
    SAME(tal::workspace::seated(3, 1, std::nullopt)[0].joined, (std::vector<std::size_t>{1, 2}));
    OUGHT(tal::workspace::seated(3, 0, 0).empty());

    space.hold({decked(desk, {"/a", "/b", "/c"}, 2), decked(desk, {"/d"})}, tal::workspace::layout_of("cols2")->shape);
    document.set_sheet(tal::StyleSheet::parsed(R"({"rules": [{"select": "pane", "style": {"border": "thin"}}], "glyphs": {}})"));
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(space.layout(), std::string{"cols2"});
    SAME(piles(space), (std::vector<std::string>{"a,b,*c", "*d"}));
    SAME(space.panes()[1]->number(), std::size_t{2});
    SAME(space.panes()[0]->area().size.wide, 40);
    SAME(space.panes()[1]->area().at.x, 40);
    OUGHT(space.panes()[0]->states().has(tal::State::current));
    OUGHT(scene.row(0).rfind("┌1─ a │ b │ c │ + ─", 0) == 0);

    (void)space.focus(2);
    space.lay("left1", 0);
    scene.wait(0ms);

    SAME(piles(space), (std::vector<std::string>{"", "a,b,*c", "*d"}));
    SAME(active(space), std::string{"d"});
    SAME(space.panes()[2]->area().at.y, 12);
    SAME(space.panes()[2]->number(), std::size_t{3});

    space.lay("left3");

    SAME(piles(space), (std::vector<std::string>{"", "a,b,*c", "*d", ""}));

    space.lay("rows2", 0);
    scene.wait(0ms);

    SAME(piles(space), (std::vector<std::string>{"*d", "a,b,*c"}));
    SAME(active(space), std::string{"d"});
    SAME(space.panes()[1]->area().at.y, 12);

    space.lay("one");

    SAME(piles(space), std::vector<std::string>{"*d,a,b,c"});
    SAME(active(space), std::string{"d"});

    space.cycle(true);

    SAME(piles(space), std::vector<std::string>{"d,a,b,*c"});

    space.cycle(false);

    SAME(piles(space), std::vector<std::string>{"*d,a,b,c"});

    space.lay("nowhere");

    SAME(space.layout(), std::string{"one"});

    for (const tal::workspace::Layout& one : tal::workspace::layouts()) {
        space.lay(one.id, 7);

        SAME(space.panes().size(), tal::workspace::panes_of(one.shape));
        SAME(space.layout(), one.id);
    }

    space.hold({decked(desk, {"/a", "/b"}, 1), decked(desk, {"/c"})}, tal::workspace::layout_of("cols2")->shape);
    (void)space.focus(2);
    space.lay("one");

    SAME(piles(space), std::vector<std::string>{"a,b,*c"});

    THREW(space.hold({decked(desk, {"/a"}), decked(desk, {"/b"})}, tal::workspace::Shape{}));
    SAME(piles(space), std::vector<std::string>{"a,b,*c"});

    space.hold({Deck{}}, tal::workspace::layout_of("one")->shape);

    SAME(piles(space), std::vector<std::string>{""});
    OUGHT(space.panes()[0]->view() == nullptr);

    space.lay("cols2");

    SAME(piles(space), (std::vector<std::string>{"", ""}));
}

// By number, by side (the nearest pane beyond that edge which shares some of it; of equal ones, the
// one sharing more, then the one whose middle lies nearer), and in turn round the ends; a number
// or side without a pane changes nothing. A press in a pane makes it active.
TRIAL("Workspace: the active pane by number, by side and in turn") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};
    Document document{scene.time()};

    for (const char* one : {"/a", "/b", "/c", "/d"}) desk.make_folder(one);

    Workspace& space = document.children().add<Workspace>();

    space.hold({decked(desk, {"/a"}), decked(desk, {"/b"}), decked(desk, {"/d"}), decked(desk, {"/c"})}, tal::workspace::layout_of("grid4")->shape);
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(piles(space), (std::vector<std::string>{"*a", "*b", "*d", "*c"}));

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

    space.activate_next(false);
    SAME(active(space), std::string{"b"});

    space.activate_next(true);
    SAME(active(space), std::string{"a"});

    space.activate_next(true);
    SAME(active(space), std::string{"c"});

    space.activate_next(false);
    SAME(active(space), std::string{"a"});

    OUGHT(space.panes()[0]->states().has(tal::State::current));
    OUGHT(!space.panes()[1]->states().has(tal::State::current));

    scene.click({70, 18});

    SAME(active(space), std::string{"c"});
    OUGHT(space.panes()[3]->states().has(tal::State::current));

    space.lay("left3");

    for (twa::Pane* one : space.panes())
        if (one->cards().empty()) (void)space.add(carded(desk, "/a"), *one);

    scene.wait(0ms);
    (void)space.focus(1);

    OUGHT(space.focus(Side::right));
    SAME(active(space), std::string{"d"});
    OUGHT(within(document.focused(), *space.active()->view()));
}

// A card added goes to the end of the cards of the pane given, shown there, the pane made active. A
// card moved to another pane goes into the gap given (none: at the end), shown there, the pane made
// active; its own pane shows the card before it when it showed it. Moved within its pane it changes
// places only; to the gaps on either side of it, nowhere. A card closed leaves its pane, which
// shows the card before it (after it, for the first), the focus going into its view when the pane
// is active; a pane's only card closed or moved away leaves it empty, with the folder it showed
// last and the focus on "Open a card"; a card in no pane does nothing. Picked, a card shows in its
// pane, made active; turned, the active pane shows its next card or the one before, round the ends.
// Each change tells `Shown`.
TRIAL("Workspace: cards added, closed, moved, picked and turned") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};
    Document document{scene.time()};

    for (const char* one : {"/a", "/b", "/c", "/d", "/e"}) desk.make_folder(one);

    Workspace& space = document.children().add<Workspace>();
    Counted counted{space};

    space.hold({decked(desk, {"/a", "/b"}), decked(desk, {"/c"})}, tal::workspace::layout_of("cols2")->shape);
    scene.show(document);
    QUIETED(desk.loop);

    const int before = counted.told;
    Pane& left = *space.panes()[0];
    Pane& right = *space.panes()[1];
    Card& d = space.add(carded(desk, "/d"), right);

    QUIETED(desk.loop);

    SAME(piles(space), (std::vector<std::string>{"*a,b", "c,*d"}));
    SAME(space.active(), &right);
    OUGHT(counted.told > before);

    OUGHT(space.move(d, left, 1));

    SAME(piles(space), (std::vector<std::string>{"a,*d,b", "*c"}));
    SAME(space.active(), &left);

    OUGHT(space.move(d, left, 0));

    SAME(piles(space), (std::vector<std::string>{"*d,a,b", "*c"}));

    OUGHT(space.move(d, left, 2));

    SAME(piles(space), (std::vector<std::string>{"a,*d,b", "*c"}));

    OUGHT(space.move(d, left, 3));

    SAME(piles(space), (std::vector<std::string>{"a,b,*d", "*c"}));

    OUGHT(!space.move(d, left, 2));
    OUGHT(!space.move(d, left, 3));

    space.pick(*left.cards()[0]);
    OUGHT(space.close(*left.cards()[0]));

    SAME(piles(space), (std::vector<std::string>{"*b,d", "*c"}));

    space.pick(d);
    scene.wait(0ms);
    OUGHT(space.close(d));
    scene.wait(0ms);

    SAME(piles(space), (std::vector<std::string>{"*b", "*c"}));
    OUGHT(within(document.focused(), *left.view()));

    const std::shared_ptr<Card> stranger = carded(desk, "/a");

    OUGHT(!space.close(*stranger));
    OUGHT(!space.move(*stranger, left, 0));
    space.pick(*stranger);

    SAME(piles(space), (std::vector<std::string>{"*b", "*c"}));

    Card& e = space.add(carded(desk, "/e"), right);

    (void)space.focus(1);
    space.pick(*right.cards()[0]);

    SAME(piles(space), (std::vector<std::string>{"*b", "*c,e"}));
    SAME(space.active(), &right);

    space.cycle(false);

    SAME(active(space), std::string{"e"});

    space.cycle(false);

    SAME(active(space), std::string{"c"});

    space.cycle(true);

    SAME(active(space), std::string{"e"});

    OUGHT(space.move(e, left, std::nullopt));

    SAME(piles(space), (std::vector<std::string>{"b,*e", "*c"}));
    SAME(space.active(), &left);

    OUGHT(space.move(*right.cards()[0], left, std::nullopt));

    SAME(piles(space), std::vector<std::string>{"b,e,*c"});
    SAME(space.active(), &left);

    while (!left.cards().empty()) OUGHT(space.close(*left.cards()[0]));

    scene.wait(0ms);

    SAME(piles(space), std::vector<std::string>{""});
    SAME(space.last_folder(left), std::optional<tal::Path>{tal::Path{"/c"}});
    OUGHT(within(document.focused(), left));
    OUGHT(document.focused() != &left);

    (void)space.add(carded(desk, "/a"), left);

    SAME(piles(space), std::vector<std::string>{"*a"});
}

// A choice of panes veils every pane with what choosing it does: opening a folder the active pane
// keeps it "here", a file there goes to a new card; the others take a new card; a card carried
// moves to a pane, or is there already; the views stay readable under the veils. Chosen, the veils
// go and the choice is told (`PaneChosen`) with the pane, and whether "+" on its strip was chosen;
// given up, nothing happens. A press in a pane chooses it, one on "+" of its strip anew. Choosing
// with no choice under way does nothing.
TRIAL("Workspace: a pane chosen") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};
    Document document{scene.time()};

    for (const char* one : {"/a", "/b"}) desk.make_folder(one);

    Workspace& space = document.children().add<Workspace>();

    space.hold({decked(desk, {"/a"}), decked(desk, {"/b"})}, tal::workspace::layout_of("cols2")->shape);
    document.set_sheet(tal::StyleSheet::parsed(R"({"rules": [{"select": "pane", "style": {"border": "thin"}}, {"select": "target", "style": {"veil": true}},
        {"select": "target:hover", "style": {"reverse": true}}], "glyphs": {}})"));
    scene.show(document);
    QUIETED(desk.loop);

    std::vector<std::pair<Pane*, bool>> got;
    const tal::Hook heard = space.on<twa::PaneChosen>([&got](twa::PaneChosen& what) { got.emplace_back(&what.pane, what.anew); });

    OUGHT(!space.choose_pane(*space.panes()[0]));

    space.choose(Choice{Choice::Kind::open, true});

    OUGHT(space.choosing());
    OUGHT(space.chosen_kind() == Choice::Kind::open);
    SAME(space.panes()[0]->target()->words, twa::said::choose::here());
    OUGHT(space.panes()[0]->target()->here);
    SAME(space.panes()[1]->target()->words, twa::said::choose::new_card());
    OUGHT(!space.panes()[1]->target()->here);

    scene.wait(0ms);

    bool said = false;

    for (int y = 0; y < 24; ++y) said = said || scene.row(y).find(twa::said::choose::new_card()) != std::string::npos;

    OUGHT(said);
    OUGHT(scene.row(1).find(twa::said::folder::name()) != std::string::npos);

    OUGHT(space.choose_pane(*space.panes()[1]));
    OUGHT(!space.choosing());
    OUGHT(!space.panes()[0]->target());
    SAME(got.size(), std::size_t{1});
    OUGHT(got.back() == std::make_pair(space.panes()[1], false));

    space.choose(Choice{Choice::Kind::open, false});

    SAME(space.panes()[0]->target()->words, twa::said::choose::new_card());
    OUGHT(space.panes()[0]->target()->here);

    space.give_up_choice();

    SAME(got.size(), std::size_t{1});
    OUGHT(!space.panes()[1]->target());

    space.choose(Choice{Choice::Kind::open, true});
    scene.wait(0ms);
    scene.click({60, 10});

    OUGHT(got.back() == std::make_pair(space.panes()[1], false));
    SAME(active(space), std::string{"a"});

    space.choose(Choice{Choice::Kind::open, true});
    scene.wait(0ms);
    scene.click({8, 0});

    OUGHT(got.back() == std::make_pair(space.panes()[0], true));

    space.choose(Choice{Choice::Kind::open, true});
    scene.wait(0ms);
    document.mouse(tal::Press::move, tal::MouseButton::none, tal::Spot{45, 3});
    scene.wait(0ms);

    OUGHT(scene.at({45, 3}).look.reverse);
    OUGHT(!scene.at({5, 3}).look.reverse);

    space.give_up_choice();
    space.choose(Choice{Choice::Kind::card, false, space.panes()[1]->card()->weak_from_this()});

    SAME(space.panes()[0]->target()->words, twa::said::choose::move_here());
    SAME(space.panes()[1]->target()->words, twa::said::choose::already());

    OUGHT(space.choose_pane(*space.panes()[0]));
    SAME(got.size(), std::size_t{4});
}

// Saved, the workspace gives the layout, pane after pane its cards and the one it shows, the active
// pane by number and the parts of the splits; read back it gives the same. The layout of the time
// one bar of cards served all panes reads too: a card goes to the first pane that showed it, a pane
// that showed it again gets its own card read again under a new id, the cards no pane showed go to
// the active pane. A layout of the old kind (a tree of panes with tabs) reads as well: each pane's
// tabs become its cards, its panes the layout of as many, by the first split's axis, the panes past
// four joining the fourth. Panes past the layout's join its last; a pane without cards is saved and
// read back so; anything else is malformed.
TRIAL("Workspace: saved and read back, the layouts of the times before too") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};
    Document document{scene.time()};
    const auto options = std::make_shared<twa::Options>();
    const tal::Port<tal::fs::Files> files{desk.memory};

    for (const char* one : {"/a", "/b", "/c"}) desk.make_folder(one);

    Workspace& space = document.children().add<Workspace>();

    space.hold({decked(desk, {"/a", "/b"}, 1), decked(desk, {"/c"}), decked(desk, {"/a"})}, tal::workspace::layout_of("left1")->shape);
    scene.show(document);
    QUIETED(desk.loop);
    (void)space.focus(3);
    dynamic_cast<tal::Split&>(*space.panes()[0]->parent()).move_border(0, 10);
    scene.wait(0ms);

    const std::string first = tal::json::written(space.saved());
    const tal::json::Value record = tal::json::parsed(first);

    SAME(record.find("panes")->size(), std::size_t{3});
    SAME(record.find("panes")->at(0).find("shown")->integer(), std::int64_t{1});
    SAME(record.find("panes")->at(0).find("cards")->size(), std::size_t{2});
    SAME(record.find("active")->integer(), std::int64_t{3});
    SAME(record.find("layout")->string(), std::string{"left1"});
    OUGHT(record.find("cards") == nullptr);

    twa::Arrangement made = twa::arranged(record, files, options);
    Workspace& other = document.children().add<Workspace>();

    SAME(made.active, std::size_t{3});
    other.hold(std::move(made.decks), made.shape);
    QUIETED(desk.loop);

    SAME(tal::json::written(other.saved()).substr(0, first.find("\"active\"")), first.substr(0, first.find("\"active\"")));
    SAME(tal::json::written(*other.saved().find("parts")), tal::json::written(*record.find("parts")));

    const twa::Arrangement shared = twa::arranged(tal::json::parsed(R"({"cards": [{"kind": "folder", "path": "/a", "id": "v91"}, {"kind": "folder", "path": "/b"}, {"kind": "folder", "path": "/c", "id": "v93"}],
        "layout": "cols2", "panes": [2, 2], "active": 2, "click": "go", "saved": []})"), files, options);

    SAME(shared.decks.size(), std::size_t{2});
    SAME(shared.decks[0].cards.size(), std::size_t{1});
    SAME(shared.decks[0].cards[0]->id(), std::string{"v93"});
    SAME(shared.decks[1].cards.size(), std::size_t{3});
    SAME(shared.decks[1].cards[0]->id(), std::string{"v91"});
    SAME(shared.decks[1].shown, std::size_t{2});
    SAME(shared.decks[1].cards[2]->title(), std::string{"c"});
    OUGHT(shared.decks[1].cards[2]->id() != std::string{"v93"});

    // The second card of the pane beside is read before the card whose id comes next.
    const twa::Arrangement twice = twa::arranged(tal::json::parsed(R"({"cards": [{"kind": "folder", "path": "/a", "id": "v1001"}, {"kind": "folder", "path": "/b", "id": "v1002"}],
        "layout": "cols2", "panes": [0, 0], "active": 2})"), files, options);

    SAME(twice.decks[1].cards.size(), std::size_t{2});
    SAME(twice.decks[1].cards[1]->id(), std::string{"v1002"});
    OUGHT(twice.decks[1].cards[0]->id() != std::string{"v1002"});

    const twa::Arrangement fewer = twa::arranged(tal::json::parsed(R"({"cards": [{"kind": "folder", "path": "/a"}, {"kind": "folder", "path": "/b"}], "layout": "cols2", "panes": [1]})"), files, options);

    SAME(fewer.decks[0].cards[0]->title(), std::string{"b"});
    SAME(fewer.decks[1].cards[0]->title(), std::string{"a"});

    const tal::json::Value old = tal::json::parsed(
        R"({"root": {"split": {"axis": "down", "parts": [0, "x"], "children": [{"pane": {"tabs": [{"kind": "folder", "path": "/a"}, {"kind": "folder", "path": "/c"}], "shown": 8}}, {"pane": {"tabs": [{"kind": "folder", "path": "/b"}]}}]}}, "active": 2})");
    const twa::Arrangement converted = twa::arranged(old, files, options);

    SAME(tal::workspace::layout_of(converted.shape)->id, std::string{"rows2"});
    SAME(converted.decks.size(), std::size_t{2});
    SAME(converted.decks[0].cards.size(), std::size_t{2});
    SAME(converted.decks[0].shown, std::size_t{1});
    SAME(converted.active, std::size_t{2});

    const tal::json::Value five = tal::json::parsed(
        R"({"root": {"split": {"axis": "across", "children": [{"pane": {"tabs": [{"kind": "folder", "path": "/a"}]}}, {"pane": {"tabs": [{"kind": "folder", "path": "/a"}]}}, {"pane": {"tabs": [{"kind": "folder", "path": "/a"}]}}, {"pane": {"tabs": [{"kind": "folder", "path": "/a"}]}}, {"pane": {"tabs": [{"kind": "folder", "path": "/a"}]}}]}}})");
    const twa::Arrangement wide = twa::arranged(five, files, options);

    SAME(tal::workspace::layout_of(wide.shape)->id, std::string{"grid4"});
    SAME(wide.decks.size(), std::size_t{4});
    SAME(wide.decks[3].cards.size(), std::size_t{2});

    for (const char* shape : {R"({"root": {"pane": {"tabs": [{"kind": "folder", "path": "/a"}]}}})", R"({"root": {"split": {"axis": "across", "children": [{"pane": {"tabs": [{"kind": "folder", "path": "/a"}]}}, {"pane": {"tabs": [{"kind": "folder", "path": "/a"}]}}, {"pane": {"tabs": [{"kind": "folder", "path": "/a"}]}}]}}})",
                              R"({"root": {"split": {"axis": "down", "children": [{"pane": {"tabs": [{"kind": "folder", "path": "/a"}]}}, {"pane": {"tabs": [{"kind": "folder", "path": "/a"}]}}, {"pane": {"tabs": [{"kind": "folder", "path": "/a"}]}}]}}})"}) {
        const twa::Arrangement one = twa::arranged(tal::json::parsed(shape), files, options);

        const std::string laid = tal::workspace::layout_of(one.shape)->id;

        OUGHT(laid == "one" || laid == "left1" || laid == "top1");
    }

    const twa::Arrangement past = twa::arranged(tal::json::parsed(R"({"layout": "one", "panes": [{"cards": [{"kind": "folder", "path": "/a"}]}, {"cards": [{"kind": "folder", "path": "/b"}], "shown": 5}]})"), files, options);

    SAME(past.decks.size(), std::size_t{1});
    SAME(past.decks[0].cards.size(), std::size_t{2});

    const twa::Arrangement chosen = twa::arranged(tal::json::parsed(R"({"layout": "one", "panes": [{"cards": [{"kind": "options"}, {"kind": "folder", "path": "/a"}], "shown": 9}]})"), files, options);

    SAME(&dynamic_cast<twa::OptionsCard&>(*chosen.decks[0].cards[0]).options(), options.get());
    SAME(chosen.decks[0].shown, std::size_t{1});

    for (const char* bad : {R"([])", R"({"cards": [], "layout": "one"})", R"({"cards": [{"kind": "folder", "path": "/a"}], "layout": "nine"})",
                            R"({"cards": [{"kind": "folder", "path": "/a"}]})", R"({"cards": [{"kind": "folder", "path": "/a"}], "layout": "one", "panes": [3]})",
                            R"({"cards": [{"kind": "folder", "path": "/a"}], "layout": "one", "panes": [-1]})", R"({"cards": [{"kind": "music"}], "layout": "one"})",
                            R"({"cards": [7], "layout": "one"})", R"({"root": {"pane": {"tabs": []}}})", R"({"root": {"split": {"axis": "sideways", "children": []}}})",
                            R"({"root": {"other": 1}})", R"({"root": {"split": {"axis": "across", "children": [{"pane": {"tabs": [{"kind": "folder", "path": "/a"}]}}]}}})",
                            R"({"layout": "one"})", R"({"layout": "cols2", "panes": [{"cards": [{"kind": "folder", "path": "/a"}]}]})",
                            R"({"layout": "one", "panes": [7]})", R"({"layout": "one", "panes": [{"shown": 0}]})"})
        THREW((void)twa::arranged(tal::json::parsed(bad), files, options));

    const twa::Arrangement odd = twa::arranged(tal::json::parsed(R"({"layout": "one", "panes": [{"cards": [{"kind": "folder", "path": "/a"}]}], "parts": [0, "x", 2]})"), files, options);

    OUGHT(odd.shape.parts.empty());

    const twa::Arrangement empty = twa::arranged(tal::json::parsed(R"({"layout": "cols2", "panes": [{"cards": [], "shown": 3}, {"cards": [{"kind": "folder", "path": "/a"}]}]})"), files, options);

    OUGHT(empty.decks[0].cards.empty());
    SAME(empty.decks[0].shown, std::size_t{0});
    other.hold({Deck{}, decked(desk, {"/b"})}, tal::workspace::layout_of("cols2")->shape);
    SAME(other.saved().find("panes")->at(0).find("cards")->size(), std::size_t{0});
}

// A card that follows a folder card shows the number of the pane holding that card in its title,
// and none when no pane holds it.
TRIAL("Workspace: cards that follow point at their panes") {
    Desk desk;
    Scene scene{{.screen = {80, 24}}};
    Document document{scene.time()};

    desk.make_folder("/a");
    desk.make_folder("/b");

    Workspace& space = document.children().add<Workspace>();
    const auto source = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/a"});
    const auto preview = std::make_shared<twa::PreviewCard>(tal::Port<tal::fs::Files>{desk.memory});

    preview->follow(*source);
    space.hold({decked(desk, {"/b"}), Deck{{source, preview}, 1}}, tal::workspace::layout_of("cols2")->shape);
    scene.show(document);
    QUIETED(desk.loop);

    OUGHT(preview->programmed());
    SAME(preview->arrow(), std::optional<std::size_t>{2});

    OUGHT(space.move(*source, *space.panes()[0], std::nullopt));

    SAME(preview->arrow(), std::optional<std::size_t>{1});

    space.lay("rows2");

    SAME(preview->arrow(), std::optional<std::size_t>{1});

    OUGHT(space.close(*source));

    SAME(preview->arrow(), std::nullopt);
}
