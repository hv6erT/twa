#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/geometry.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/layouts.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/style.hpp"

#include "tal/testing.hpp"

#include "carried.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "panewords.hpp"
#include "workspace.hpp"
#include "queue.hpp"
#include "said.hpp"

// The parts of the cards and the layouts: a card carried telling how it landed, the shapes of the
// layouts and their cells, a pane's strip of cards (its pieces, scrolling, clicks, the gap a card
// would go into, a pane emptied), a card carried to a pane, and the gallery of layouts (its cursor
// by keys and the mouse, the tile of the current layout, some layouts only).

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Document;
using tal::Key;
using tal::MouseButton;
using tal::Path;
using tal::Press;
using tal::Spot;
using tal::testing::Scene;
using twa::Card;
using twa::FolderCard;
using twa::Pane;
using twa::Workspace;
using twa::trial::Desk;

// The column of the first `text` in the row `y` of `scene`; every character of the row takes a
// cell. -1 when the row has no `text`.
int column_of(Scene& scene, int y, std::string_view text) {
    const std::string row = scene.row(y);
    const std::size_t at = row.find(text);

    if (at == std::string::npos) return -1;

    int column = 0;

    for (std::size_t one = 0; one < at; ++one)
        if ((static_cast<unsigned char>(row[one]) & 0xC0) != 0x80) ++column;

    return column;
}

// A node that carries what it is given at once.
class Lifter : public tal::Node {
public:
    // Begins carrying `one`.
    void lift(std::shared_ptr<tal::Carried> one) { start_carrying(std::move(one)); }
};

// A folder card of `where` on the disk of `desk`.
std::shared_ptr<Card> folder_of(Desk& desk, const char* where) { return std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{where}); }

// The titles of the cards of `pane`, in order.
std::vector<std::string> titles(const Pane& pane) {
    std::vector<std::string> made;

    for (const std::shared_ptr<Card>& one : pane.cards()) made.push_back(one->title());

    return made;
}

// A workspace of two panes side by side on a screen 80 by 12, the first holding folder cards of
// /a, /b and /c, the second of /d, with a sheet that frames the panes, underlines the card a pane
// shows and makes the active pane's bold.
struct Stripped {
    explicit Stripped(Desk& desk) : document(scene.time()) {
        for (const char* one : {"/a", "/b", "/c", "/d"}) desk.make_folder(one);

        space = &document.children().add<Workspace>();
        space->hold({twa::Deck{{folder_of(desk, "/a"), folder_of(desk, "/b"), folder_of(desk, "/c")}, 0}, twa::Deck{{folder_of(desk, "/d")}, 0}}, tal::workspace::layout_of("cols2")->shape);
        document.set_sheet(tal::StyleSheet::parsed(R"({"rules": [{"select": "pane", "style": {"border": "thin"}}, {"select": "pane:mark::card", "style": {"under": true}},
            {"select": "pane:current:mark::card", "style": {"bold": true}}, {"select": "pane:hover::close", "style": {"reverse": true}}, {"select": "target", "style": {"veil": true}},
            {"select": "target:drag", "style": {"reverse": true}}], "glyphs": {}})"));
        scene.show(document);
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The first pane.
    [[nodiscard]] Pane& left() const { return *space->panes()[0]; }

    // The second pane.
    [[nodiscard]] Pane& right() const { return *space->panes()[1]; }

    Scene scene{{.screen = {80, 12}}};
    Document document;
    Workspace* space = nullptr;
};

}

// A card carried tells the pane that lifted it that the carrying ended (`CardLanded`), taken or
// not; without a pane, or once it is gone, it tells nobody.
TRIAL("CardCarried: the end of the carrying told") {
    int ended = 0;
    auto pane = std::make_shared<Pane>(twa::pane_words());
    const tal::Hook heard = pane->on<twa::CardLanded>([&ended](twa::CardLanded&) { ++ended; });
    twa::CardCarried told{std::weak_ptr<Card>{}, pane};
    twa::CardCarried silent{std::weak_ptr<Card>{}, std::weak_ptr<Pane>{}};

    told.land(true);
    told.land(false);
    silent.land(true);

    SAME(ended, 2);

    pane.reset();
    told.land(true);

    SAME(ended, 2);
}

// Each layout has its count of panes; its cells cover the room given, side by side or over each
// other by its parts, each ending where its share of the length ends, rounded; the tree built of it
// holds the panes in order, and too few or too many panes throw. A name twa does not know has no
// layout.
TRIAL("Layouts: shapes, cells and trees") {
    std::vector<std::size_t> counts;

    for (const tal::workspace::Layout& one : tal::workspace::layouts()) counts.push_back(tal::workspace::panes_of(one.shape));

    SAME(counts, (std::vector<std::size_t>{1, 2, 2, 3, 3, 3, 4, 4}));
    OUGHT(tal::workspace::layout_of("nine") == nullptr);
    SAME(tal::workspace::layout_of("grid4")->id, std::string{"grid4"});

    const std::vector<tal::Area> top = tal::workspace::cells(tal::workspace::layout_of("top1")->shape, tal::Area{{2, 1}, {21, 11}});

    SAME(top.size(), std::size_t{3});
    OUGHT(top[0] == (tal::Area{{2, 1}, {21, 7}}));
    OUGHT(top[1] == (tal::Area{{2, 8}, {11, 4}}));
    OUGHT(top[2] == (tal::Area{{13, 8}, {10, 4}}));

    const std::vector<tal::Area> three = tal::workspace::cells(tal::workspace::layout_of("cols3")->shape, tal::Area{{0, 0}, {10, 5}});

    OUGHT(three[0] == (tal::Area{{0, 0}, {3, 5}}));
    OUGHT(three[1] == (tal::Area{{3, 0}, {4, 5}}));
    OUGHT(three[2] == (tal::Area{{7, 0}, {3, 5}}));

    std::vector<std::shared_ptr<tal::Node>> panes;

    for (int one = 0; one < 3; ++one) panes.push_back(std::make_shared<Pane>(twa::pane_words()));

    const std::shared_ptr<tal::Node> tree = tal::workspace::built(tal::workspace::layout_of("left1")->shape, panes);
    auto& split = dynamic_cast<tal::Split&>(*tree);

    SAME(&*split.children().begin(), panes[0].get());
    SAME(split.part(*panes[0]), 1.0);
    SAME(panes[2]->parent(), panes[1]->parent());

    THREW((void)tal::workspace::built(tal::workspace::layout_of("one")->shape, panes));
    THREW((void)tal::workspace::built(tal::workspace::layout_of("grid4")->shape, panes));
    SAME(twa::named_layout("cols2"), twa::said::layouts::names::cols2());
    SAME(twa::named_layout("nine"), std::string{"nine"});
}

// A pane's top edge shows its number, then its cards one after another, each followed by a line
// of the edge, a card of the program after ◆, and "+"; a title longer than 20 columns is cut with
// …, and a new title shows at once. Cards put in, shown and taken away keep the shown one shown
// (taking it shows the one before, taking one before it keeps it); a card from elsewhere cannot be
// taken. The only card taken leaves the pane empty: no card, no view, "Open a card" in the middle,
// which Enter presses (`OpenAsked`) and a click too, "+" alone on the strip. A pane may hold no
// cards; a card missing from what it holds throws.
TRIAL("Pane: the number and the strip of its cards in the edge") {
    Desk desk;
    Scene scene{{.screen = {60, 6}}};
    Document document{scene.time()};

    desk.make_folder("/a-folder-with-a-rather-long-name");
    desk.make_folder("/b");

    Pane& pane = document.children().add<Pane>(twa::pane_words());
    const std::shared_ptr<Card> folder = folder_of(desk, "/b");
    const auto queue = std::make_shared<twa::QueueCard>(std::make_shared<twa::Operations>());

    document.set_sheet(tal::StyleSheet::parsed(R"({"rules": [{"select": "pane", "style": {"border": "thin"}}], "glyphs": {}})"));
    pane.set_number(1);
    pane.hold(twa::Deck{{folder, queue}, 0});
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(scene.row(0).rfind("┌1─ b │ ◆ " + twa::said::operations::title() + " │ + ─", 0) == 0);
    OUGHT(scene.row(1).find(twa::said::folder::name()) != std::string::npos);
    SAME(pane.card(), folder.get());

    dynamic_cast<FolderCard&>(*folder).go(Path{"/a-folder-with-a-rather-long-name"});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(scene.row(0).rfind("┌1─ a-folder-with-a-rat… │ ◆ ", 0) == 0);

    const std::shared_ptr<Card> other = folder_of(desk, "/b");

    pane.put(other, 0);

    SAME(pane.card(), folder.get());
    SAME(pane.place_of(*folder), std::optional<std::size_t>{1});

    pane.show(*queue);

    SAME(pane.card(), static_cast<Card*>(queue.get()));
    SAME(pane.take(*other), other);
    SAME(pane.card(), static_cast<Card*>(queue.get()));
    SAME(pane.take(*queue), std::static_pointer_cast<Card>(queue));
    SAME(pane.card(), folder.get());
    OUGHT(pane.take(*other) == nullptr);
    SAME(pane.take(*folder), folder);
    OUGHT(pane.cards().empty());
    OUGHT(pane.card() == nullptr && pane.view() == nullptr);

    std::vector<Pane*> asked;
    const tal::Hook asking = pane.on<twa::OpenAsked>([&asked](twa::OpenAsked& what) { asked.push_back(&what.pane); });

    scene.wait(0ms);

    const int open = column_of(scene, 2, twa::said::panes::open());

    OUGHT(scene.row(0).rfind("┌1─ + ─", 0) == 0);
    OUGHT(scene.row(1).find(twa::said::folder::name()) == std::string::npos);

    for (tal::Node& child : pane.children()) OUGHT(dynamic_cast<twa::View*>(&child) == nullptr);
    OUGHT(open > 0);

    pane.focus_in();
    scene.press(Key{Code::enter});
    scene.click({open + 1, 2});

    SAME(asked, (std::vector<Pane*>{&pane, &pane}));

    pane.hold(twa::Deck{{folder, other}, 7});

    SAME(pane.card(), other.get());

    pane.hold(twa::Deck{});
    THREW(pane.hold(twa::Deck{{nullptr}}));

    Pane& bare = document.children().add<Pane>(twa::pane_words());

    OUGHT(bare.card() == nullptr);
    OUGHT(bare.view() == nullptr);
}

// Cards past the room of the strip are cut to 8 columns, and when even then they do not fit the
// strip scrolls: "›" past the last it shows, "‹" before the first; the shown card comes into view
// as it changes (either way) or takes a new title, "‹", "›" and the wheel scroll, no further than a
// card past the place from which the last card shows, and "+" keeps its
// place.
TRIAL("Pane: cards past the room of its strip") {
    Desk desk;
    Scene scene{{.screen = {40, 6}}};
    Document document{scene.time()};
    std::vector<std::shared_ptr<Card>> cards;

    for (const char* one : {"/alpha-folder", "/beta-folder", "/gamma-folder", "/delta-folder", "/epsilon-folder", "/zeta-folder"}) {
        desk.make_folder(one);
        cards.push_back(folder_of(desk, one));
    }

    Pane& pane = document.children().add<Pane>(twa::pane_words());

    document.set_sheet(tal::StyleSheet::parsed(R"({"rules": [{"select": "pane", "style": {"border": "thin"}}], "glyphs": {}})"));
    pane.set_number(1);
    pane.hold(twa::Deck{{cards[0], cards[1]}, 0});
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(scene.row(0).rfind("┌1─ alpha-folder │ beta-folder │ + ─", 0) == 0);

    for (std::size_t one = 2; one < cards.size(); ++one) pane.put(cards[one], one);

    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(scene.row(0).rfind("┌1─ alpha-f… │ beta-fo… │ › │ + ─", 0) == 0);
    SAME(pane.first(), std::size_t{0});

    pane.show(*cards[5]);
    scene.wait(0ms);

    OUGHT(scene.row(0).find("zeta-fo…") != std::string::npos);
    OUGHT(scene.row(0).find("‹") != std::string::npos);
    OUGHT(scene.row(0).find("›") == std::string::npos);
    OUGHT(scene.row(0).find(" + ") != std::string::npos);

    const std::size_t shown = pane.first();

    for (int step = 0; step < 4; ++step) scene.wheel({10, 0}, 1);

    SAME(pane.first(), shown + 1);

    scene.wait(0ms);

    SAME(pane.first(), shown + 1);
    OUGHT(scene.row(0).find("zeta-fo…") != std::string::npos);

    scene.wheel({10, 0}, -1);
    scene.wheel({10, 0}, -1);
    scene.wait(0ms);

    SAME(pane.first(), shown - 1);

    scene.click({column_of(scene, 0, "›"), 0});
    scene.wait(0ms);

    SAME(pane.first(), shown);

    scene.click({column_of(scene, 0, "‹"), 0});
    scene.wait(1s);
    scene.click({column_of(scene, 0, "‹"), 0});
    scene.wait(0ms);

    SAME(pane.first(), shown - 2);

    scene.wheel({10, 3}, 1);

    SAME(pane.first(), shown - 2);

    pane.show(*cards[0]);
    scene.wait(0ms);

    SAME(pane.first(), std::size_t{0});

    pane.show(*cards[5]);
    scene.wait(0ms);
    scene.wheel({10, 0}, -1);
    scene.wait(0ms);

    SAME(pane.first(), shown - 1);

    dynamic_cast<FolderCard&>(*cards[5]).go(Path{"/alpha-folder"});
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(pane.first(), shown);
}

// A strip of many cards scrolls no further than a card past the place from which the last card
// shows, by the wheel at once and once laid out; a card taken keeps it so.
TRIAL("Pane: the strip scrolls a card past the last") {
    Desk desk;
    Scene scene{{.screen = {60, 6}}};
    Document document{scene.time()};
    std::vector<std::shared_ptr<Card>> cards;

    for (int one = 0; one < 12; ++one) {
        const std::string where = "/folder-" + std::to_string(one);

        desk.make_folder(where);
        cards.push_back(folder_of(desk, where.c_str()));
    }

    Pane& pane = document.children().add<Pane>(twa::pane_words());

    document.set_sheet(tal::StyleSheet::parsed(R"({"rules": [{"select": "pane", "style": {"border": "thin"}}], "glyphs": {}})"));
    pane.set_number(1);
    pane.hold(twa::Deck{cards, 11});
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    const std::size_t shown = pane.first();

    OUGHT(shown > 0 && shown + 2 < cards.size());

    for (int step = 0; step < 6; ++step) scene.wheel({10, 0}, 1);

    SAME(pane.first(), shown + 1);

    scene.wait(0ms);

    SAME(pane.first(), shown + 1);

    (void)pane.take(*cards[0]);
    scene.wait(0ms);

    SAME(pane.first(), shown);
}

// The strips of the panes: the card a pane shows marked, bold in the active pane; a click on a
// card shows it in its pane and makes that pane active, the middle button closes it, "+" tells
// `CardAsked` with its pane. A card pressed and moved away is carried, the panes chosen meanwhile
// and "+" staying "+"; dropped on the strip of another pane it goes into the gap there, on its own
// gap it stays, on another pane's view it goes to the end of that pane's cards (the view veiled and
// lit meanwhile), on its own pane's view it stays. A pane's only card is closed and carried as any
// other, the pane left empty with "Open a card" and the folder it showed last.
TRIAL("Pane: clicks on the strip, and a card carried off it") {
    Desk desk;
    Stripped here{desk};
    Scene& scene = here.scene;
    Workspace& space = *here.space;
    std::vector<Pane*> asked;
    const tal::Hook asking = space.on<twa::CardAsked>([&asked](twa::CardAsked& what) { asked.push_back(&what.pane); });

    OUGHT(scene.row(0).rfind("┌1─ a │ b │ c │ + ─", 0) == 0);
    OUGHT(scene.at({4, 0}).look.under);
    OUGHT(scene.at({4, 0}).look.bold);
    OUGHT(!scene.at({8, 0}).look.under);
    OUGHT(scene.at({column_of(scene, 0, " d ") + 1, 0}).look.under);
    OUGHT(!scene.at({column_of(scene, 0, " d ") + 1, 0}).look.bold);

    scene.click({8, 0});

    SAME(here.left().card()->title(), std::string{"b"});
    SAME(space.active(), &here.left());

    scene.click({column_of(scene, 0, " d ") + 1, 0});

    SAME(space.active(), &here.right());

    scene.click({column_of(scene, 0, " + ") + 1, 0});
    scene.click({column_of(scene, 0, " d ") + 6, 0});

    SAME(asked, (std::vector<Pane*>{&here.left(), &here.right()}));

    scene.click({12, 0}, MouseButton::middle);
    scene.wait(0ms);

    SAME(titles(here.left()), (std::vector<std::string>{"a", "b"}));

    scene.click({column_of(scene, 0, " d ") + 1, 0}, MouseButton::middle);
    scene.wait(0ms);

    SAME(space.panes().size(), std::size_t{1});
    OUGHT(scene.row(0).find(" d ") == std::string::npos);

    space.lay("cols2");
    (void)space.add(folder_of(desk, "/d"), here.right());
    scene.wait(0ms);

    const Spot a{4, 0};

    here.document.mouse(Press::down, MouseButton::left, a);
    here.document.mouse(Press::move, MouseButton::left, Spot{a.x, 4});
    scene.wait(0ms);

    OUGHT(space.choosing());
    SAME(here.left().holding(), here.left().cards()[0].get());
    OUGHT(scene.row(0).find(" ✕ ") == std::string::npos);
    OUGHT(scene.row(0).rfind("┌1─ a │ b │ + ─", 0) == 0);

    here.document.mouse(Press::move, MouseButton::left, Spot{8, 0});
    scene.wait(0ms);

    OUGHT(here.left().aimed() && !here.left().aimed()->slot);

    here.document.mouse(Press::move, MouseButton::left, Spot{column_of(scene, 0, " d │ + ") + 5, 0});
    scene.wait(0ms);

    OUGHT(here.right().aimed());

    const Spot gap{column_of(scene, 0, " d ") + 1, 0};

    here.document.mouse(Press::move, MouseButton::left, gap);
    scene.wait(0ms);

    SAME(here.right().aimed()->slot, std::optional<std::size_t>{0});
    OUGHT(scene.row(0).find("▌") != std::string::npos);
    OUGHT(!here.left().aimed());

    here.document.mouse(Press::up, MouseButton::left, gap);
    scene.wait(0ms);

    SAME(titles(here.left()), std::vector<std::string>{"b"});
    SAME(titles(here.right()), (std::vector<std::string>{"a", "d"}));
    SAME(here.right().card()->title(), std::string{"a"});
    SAME(space.active(), &here.right());
    OUGHT(!space.choosing());
    OUGHT(here.left().holding() == nullptr);
    OUGHT(scene.row(0).find("▌") == std::string::npos);

    const Spot b{4, 0};

    here.document.mouse(Press::down, MouseButton::left, b);
    here.document.mouse(Press::move, MouseButton::left, Spot{b.x, 4});

    OUGHT(here.document.carried() != nullptr);

    here.document.mouse(Press::up, MouseButton::left, Spot{b.x, 4});
    scene.wait(0ms);

    SAME(titles(here.left()), std::vector<std::string>{"b"});

    const Spot d{column_of(scene, 0, " d ") + 1, 0};

    here.document.mouse(Press::down, MouseButton::left, d);
    here.document.mouse(Press::move, MouseButton::left, Spot{d.x, 4});
    here.document.mouse(Press::move, MouseButton::left, Spot{column_of(scene, 0, " a "), 0});
    here.document.mouse(Press::up, MouseButton::left, Spot{column_of(scene, 0, " a "), 0});
    scene.wait(0ms);

    SAME(titles(here.right()), (std::vector<std::string>{"d", "a"}));

    const Spot again{column_of(scene, 0, " d ") + 1, 0};

    here.document.mouse(Press::down, MouseButton::left, again);
    here.document.mouse(Press::move, MouseButton::left, Spot{again.x, 4});
    here.document.mouse(Press::move, MouseButton::left, Spot{again.x + 1, 0});
    here.document.mouse(Press::up, MouseButton::left, Spot{again.x + 1, 0});

    SAME(titles(here.right()), (std::vector<std::string>{"d", "a"}));

    here.document.mouse(Press::down, MouseButton::left, again);
    here.document.mouse(Press::move, MouseButton::left, Spot{again.x, 4});
    here.document.mouse(Press::move, MouseButton::left, Spot{60, 6});
    here.document.mouse(Press::up, MouseButton::left, Spot{60, 6});
    scene.wait(0ms);

    SAME(titles(here.right()), (std::vector<std::string>{"d", "a"}));

    here.document.mouse(Press::down, MouseButton::left, again);
    here.document.mouse(Press::move, MouseButton::left, Spot{again.x, 4});
    here.document.mouse(Press::move, MouseButton::left, Spot{20, 6});
    scene.wait(0ms);

    OUGHT(scene.at({20, 4}).look.reverse);
    OUGHT(!scene.at({60, 4}).look.reverse);

    here.document.mouse(Press::up, MouseButton::left, Spot{20, 6});
    scene.wait(0ms);

    SAME(titles(here.left()), (std::vector<std::string>{"b", "d"}));
    SAME(here.left().card()->title(), std::string{"d"});

    const Spot last{column_of(scene, 0, " a ") + 1, 0};

    SAME(titles(here.right()), std::vector<std::string>{"a"});

    here.document.mouse(Press::down, MouseButton::left, last);
    here.document.mouse(Press::move, MouseButton::left, Spot{last.x, 4});
    here.document.mouse(Press::move, MouseButton::left, Spot{20, 6});
    here.document.mouse(Press::up, MouseButton::left, Spot{20, 6});
    scene.wait(0ms);

    SAME(titles(here.left()), (std::vector<std::string>{"b", "d", "a"}));
    SAME(space.panes().size(), std::size_t{1});
    SAME(space.active(), &here.left());

    space.lay("cols2");
    scene.wait(0ms);

    OUGHT(here.right().card() == nullptr && here.right().view() == nullptr);
    OUGHT(scene.row(0).find(" a ") < scene.row(0).find("┌2"));
    OUGHT(column_of(scene, 5, twa::said::panes::open()) > 40);

    const Spot first{column_of(scene, 0, " a ") + 1, 0};
    const Spot strip{column_of(scene, 0, "┌2") + 10, 0};

    here.document.mouse(Press::down, MouseButton::left, first);
    here.document.mouse(Press::move, MouseButton::left, Spot{first.x, 4});
    here.document.mouse(Press::move, MouseButton::left, strip);
    scene.wait(0ms);

    SAME(here.right().aimed()->slot, std::optional<std::size_t>{0});
    OUGHT(scene.row(0).find("┌2▌ + ") != std::string::npos);

    here.document.mouse(Press::up, MouseButton::left, strip);
    scene.wait(0ms);

    SAME(titles(here.right()), std::vector<std::string>{"a"});
    SAME(titles(here.left()), (std::vector<std::string>{"b", "d"}));
}

// A card carried over a pane (by anything, no pane being chosen) is taken by it, the words by the
// pointer naming the pane, and dropped on its view goes to the end of that pane's cards, shown, the
// pane made active; over the view of its own pane it is not taken, since a drop there changes
// nothing; a card in no pane is taken but dropped to no effect.
TRIAL("Workspace: a card carried to a pane") {
    Desk desk;
    Scene scene{{.screen = {80, 12}}};
    Document document{scene.time()};

    for (const char* one : {"/a", "/b"}) desk.make_folder(one);

    tal::Row& row = document.children().add<tal::Row>();
    Lifter& lifter = row.children().add<Lifter>();
    Workspace& space = row.children().add<Workspace>();
    const std::shared_ptr<Card> a = folder_of(desk, "/a");
    const std::shared_ptr<Card> b = folder_of(desk, "/b");

    lifter.set_share(tal::Share{0, 4});
    space.hold({twa::Deck{{a, b}, 0}, twa::Deck{{folder_of(desk, "/a")}, 0}}, tal::workspace::layout_of("cols2")->shape);
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);
    lifter.lift(std::make_shared<twa::CardCarried>(b, std::weak_ptr<twa::Pane>{}));
    document.mouse(Press::move, MouseButton::left, Spot{60, 6});
    scene.wait(0ms);

    OUGHT(space.panes()[1]->states().has(tal::State::drag));

    OUGHT(document.carried() != nullptr);

    if (document.carried() != nullptr) {
        SAME(document.carried()->said(), twa::trial::toward(b->title(), twa::said::drag::pane("2")));
        SAME(document.carried()->tone(), std::string{"target"});
    }

    document.mouse(Press::up, MouseButton::left, Spot{60, 6});

    SAME(space.panes()[1]->card(), b.get());
    SAME(space.panes()[1]->cards().size(), std::size_t{2});
    SAME(space.active(), space.panes()[1]);

    lifter.lift(std::make_shared<twa::CardCarried>(a, std::weak_ptr<twa::Pane>{}));
    document.mouse(Press::move, MouseButton::left, Spot{20, 6});
    scene.wait(0ms);

    OUGHT(!space.panes()[0]->states().has(tal::State::drag));
    SAME(document.carried()->said(), a->title());
    SAME(document.carried()->tone(), std::string{});

    scene.press(Key{Code::escape});

    const std::shared_ptr<Card> stranger = folder_of(desk, "/a");

    lifter.lift(std::make_shared<twa::CardCarried>(stranger, std::weak_ptr<twa::Pane>{}));
    document.mouse(Press::move, MouseButton::left, Spot{20, 6});
    document.mouse(Press::up, MouseButton::left, Spot{20, 6});

    SAME(space.panes()[0]->cards().size(), std::size_t{1});
    SAME(space.panes()[0]->card(), a.get());
}

// Entries carried over a card of a strip that is not shown, a folder card that takes them, are
// taken there, the words by the pointer naming its folder: dropped at once, they go into it
// (`Delivered`); held there, the card fills from the left (⧗ by the pointer) and after 800 ms the
// pane shows it, the load still carried. Over the card shown, the pane takes them as ever.
TRIAL("Workspace: entries carried over a card of a strip") {
    Desk desk;
    Scene scene{{.screen = {80, 12}}};
    Document document{scene.time()};

    for (const char* one : {"/a", "/b", "/c"}) desk.make_folder(one);

    desk.write_file("/c/x.txt", "x");

    tal::Row& row = document.children().add<tal::Row>();
    Lifter& lifter = row.children().add<Lifter>();
    Workspace& space = row.children().add<Workspace>();
    const std::shared_ptr<Card> a = folder_of(desk, "/a");
    const std::shared_ptr<Card> b = folder_of(desk, "/b");
    std::vector<Path> delivered;
    const tal::Hook heard = space.on<twa::Delivered>([&delivered](twa::Delivered& what) { delivered.push_back(what.folder); });

    lifter.set_share(tal::Share{0, 4});
    space.hold({twa::Deck{{a, b}, 0}, twa::Deck{{folder_of(desk, "/c")}, 0}}, tal::workspace::layout_of("cols2")->shape);
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    Pane& left = *space.panes()[0];
    std::optional<Spot> tab;

    for (int x = 0; x < 40 && !tab; ++x)
        if (left.card_at(Spot{x, 0}) == std::optional<std::size_t>{1}) tab = Spot{x + 1, 0};

    OUGHT(tab.has_value());

    if (!tab) return;

    const auto carry = [&] {
        const std::vector<tal::fs::Entry> entries = tal::wait(desk.loop, desk.memory->list(Path{"/c"}));

        lifter.lift(std::make_shared<twa::EntriesCarried>(tal::Port<tal::fs::Files>{desk.memory}, entries, std::weak_ptr<FolderCard>{}));
    };

    carry();
    document.mouse(Press::move, MouseButton::left, *tab);
    scene.wait(0ms);

    SAME(document.carried()->said(), twa::trial::toward("x.txt", "b"));
    SAME(document.carried()->tone(), std::string{"target"});

    document.mouse(Press::up, MouseButton::left, *tab);
    scene.wait(0ms);

    SAME(delivered, std::vector<Path>{Path{"/b"}});
    SAME(left.card(), a.get());

    carry();
    document.mouse(Press::move, MouseButton::left, *tab);

    for (int step = 0; step < 3; ++step) scene.wait(100ms);

    SAME(document.carried()->said(), twa::trial::held(twa::trial::toward("x.txt", "b")));
    OUGHT(left.spring().has_value() && left.spring()->card == 1);

    for (int step = 0; step < 5; ++step) scene.wait(100ms);

    SAME(left.card(), b.get());
    OUGHT(!left.spring());
    OUGHT(document.carried() != nullptr);
    SAME(document.carried()->said(), twa::trial::toward("x.txt", "b"));

    scene.press(Key{Code::escape});

    SAME(delivered, std::vector<Path>{Path{"/b"}});
}

// A pane draws the bar of the list its view scrolls on its right edge, along the rows: the thumb
// as long as the window is to all rows, at the top while the list is. A press under the thumb moves
// the list a window, the wheel on the edge turns it, the thumb held and moved drags it. Something
// carried onto the last row shown puts "pane.down" under the bar and moves the list a row every
// 100 ms; on the first, "pane.up" over it.
TRIAL("Pane: the bar on its edge") {
    Desk desk;
    Scene scene{{.screen = {40, 14}}};
    Document document{scene.time()};

    desk.make_folder("/many");

    for (int one = 0; one < 40; ++one) desk.write_file((std::string{"/many/f"} + (one < 10 ? "0" : "") + std::to_string(one) + ".txt").c_str(), "x");

    Workspace& space = document.children().add<Workspace>();

    space.hold({twa::Deck{{folder_of(desk, "/many")}, 0}}, tal::workspace::layout_of("one")->shape);
    scene.show(document);
    document.set_sheet(tal::StyleSheet::parsed(R"({"rules": [{"select": "pane", "style": {"border": "thin"}}], "glyphs": {"pane.thumb": "#", "pane.up": "^", "pane.down": "v"}})"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    auto& view = dynamic_cast<twa::FolderView&>(*space.panes()[0]->view());
    tal::List& list = *view.scroller();
    const tal::Area rows = *view.scrolled_rows();
    const int high = rows.size.high;
    constexpr int x = 39;
    const auto track = [&scene, &rows] {
        std::string made;

        for (int y = rows.at.y; y < rows.at.y + rows.size.high; ++y) made += scene.at({x, y}).cluster == "#" ? "#" : "|";

        return made;
    };
    const tal::Thumb first = *tal::thumb_of(list, high);

    OUGHT(high > 4);
    SAME(list.extent(), std::size_t{41});
    SAME(track(), std::string(static_cast<std::size_t>(first.length), '#') + std::string(static_cast<std::size_t>(high - first.length), '|'));

    document.mouse(Press::down, MouseButton::left, Spot{x, rows.at.y + high - 1});
    document.mouse(Press::up, MouseButton::left, Spot{x, rows.at.y + high - 1});
    scene.wait(0ms);

    SAME(list.top(), list.window());

    document.mouse(Press::wheel, MouseButton::none, Spot{x, rows.at.y}, {}, 1);
    scene.wait(0ms);

    SAME(list.top(), list.window() - 3);

    const tal::Thumb now = *tal::thumb_of(list, high);

    document.mouse(Press::down, MouseButton::left, Spot{x, rows.at.y + now.from});
    document.mouse(Press::move, MouseButton::left, Spot{x, rows.at.y + high + 5});
    document.mouse(Press::up, MouseButton::left, Spot{x, rows.at.y + high + 5});
    scene.wait(0ms);

    SAME(list.top(), list.extent() - list.window());
    SAME(track().substr(static_cast<std::size_t>(high - first.length)), std::string(static_cast<std::size_t>(first.length), '#'));

    list.set_top(0);
    scene.wait(0ms);
    scene.wait(1s);
    document.mouse(Press::down, MouseButton::left, Spot{5, rows.at.y + 2});
    document.mouse(Press::move, MouseButton::left, Spot{5, rows.at.y + 4});
    document.mouse(Press::move, MouseButton::left, Spot{5, rows.at.y + high - 1});
    scene.wait(0ms);

    OUGHT(document.carried() != nullptr);
    SAME(space.panes()[0]->leaning(), std::optional<bool>{true});
    SAME(scene.at({x, rows.at.y + high}).cluster, std::string{"v"});

    scene.wait(100ms);

    SAME(list.top(), std::size_t{1});

    document.mouse(Press::move, MouseButton::left, Spot{5, rows.at.y});
    scene.wait(0ms);

    SAME(space.panes()[0]->leaning(), std::optional<bool>{false});
    SAME(scene.at({x, rows.at.y - 1}).cluster, std::string{"^"});

    scene.press(Key{Code::escape});
    scene.wait(0ms);

    OUGHT(!space.panes()[0]->leaning());
}

// The gallery: the cursor on the current layout, moved by the arrows (a row up and down, never off
// the tiles), a digit picking that tile at once, Enter the tile under the cursor, a click the tile
// under it; between the tiles a click picks nothing. The current layout has ● in its corner. A
// gallery of some layouts shows those it knows, once each, in the order given.
TRIAL("Gallery: the cursor, the keys and the mouse") {
    Scene scene{{.screen = {100, 24}}};
    Document document{scene.time()};
    std::vector<std::string> all;

    for (const tal::workspace::Layout& one : tal::workspace::layouts()) all.push_back(one.id);

    twa::Gallery& gallery = document.children().add<twa::Gallery>(twa::pane_words(), all, "rows2", std::size_t{2});
    std::vector<std::string> picked;
    const tal::Hook hook = gallery.on<twa::LayoutPicked>([&picked](twa::LayoutPicked& what) { picked.push_back(what.layout); });

    scene.show(document);
    gallery.focus();
    scene.wait(0ms);

    SAME(*gallery.at, std::size_t{2});
    SAME(gallery.current(), std::string{"rows2"});
    OUGHT(scene.row(0).find(" 3 ") != std::string::npos);
    OUGHT(scene.row(0).find(" ● ") != std::string::npos);

    scene.press(Key{Code::up});

    SAME(*gallery.at, std::size_t{2});

    scene.press(Key{Code::down});

    SAME(*gallery.at, std::size_t{6});

    scene.press(Key{Code::down});
    scene.press(Key{Code::right});
    scene.press(Key{Code::right});

    SAME(*gallery.at, std::size_t{7});

    scene.press(Key{Code::up});
    scene.press(Key{Code::left});
    scene.press(Key{Code::left});
    scene.press(Key{Code::left});
    scene.press(Key{Code::left});

    SAME(*gallery.at, std::size_t{0});

    scene.press(Key{Code::enter});
    scene.press(Key{U'5'});
    scene.press(Key{U'9'});
    scene.press(Key{U'0'});
    scene.press(Key{U'x'});
    scene.click({30, 5});
    scene.click({22, 5});
    scene.click({23, 5});
    scene.click({30, 9});
    gallery.pick(8);

    SAME(picked, (std::vector<std::string>{"one", "top1", "cols2"}));
    SAME(*gallery.at, std::size_t{1});

    twa::Gallery& some = document.children().add<twa::Gallery>(twa::pane_words(), std::vector<std::string>{"grid4", "nine", "one", "grid4"}, "one", std::size_t{1});

    SAME(some.offered(), (std::vector<std::string>{"grid4", "one"}));
    SAME(*some.at, std::size_t{1});

    some.pick(2);
    some.pick(0);

    OUGHT(some.measured(tal::Limits{{0, 0}, {100, 24}}).wide < 50);
}
