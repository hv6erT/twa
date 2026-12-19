#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/document.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/geometry.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/style.hpp"
#include "tal/text.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "habits.hpp"
#include "shelving.hpp"
#include "said.hpp"

// A folder view: the entries of a folder in order under the way up, going in and out with the
// cursor where it belongs and a history, marks by keys and clicks kept over a new read, a read that
// takes long showing a spinner and stopping, a read that fails leaving the view, the folder read
// again when it changes on disk, letters moving the cursor, the view's record, and this computer
// with its volumes.

namespace {

using namespace std::chrono_literals;
using tal::Document;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::Spot;
using tal::testing::Scene;
using twa::FolderCard;
using twa::FolderView;
using twa::Order;
using twa::Sorting;
using twa::trial::Desk;

// A desk with the home of the trials: two folders and three files of different sizes.
void furnish(Desk& desk) {
    desk.make_folder("/home/b");
    desk.make_folder("/home/A");
    desk.make_folder("/home/A/inner");
    desk.write_file("/home/c.txt", "0123456789");
    desk.write_file("/home/a10.txt", "0");
    desk.write_file("/home/a9.txt", "01234");
}

// The names of the marked entries of `folder` in order.
std::vector<std::string> marked_names(const FolderCard& folder) {
    std::vector<std::string> made;

    for (const tal::fs::Entry& one : folder.marked()) made.emplace_back(one.where.name());

    return made;
}

// The name under the cursor of `folder`, ".." on the way up.
std::string under(const FolderCard& folder) {
    const std::optional<tal::fs::Entry> one = folder.current();

    return one ? std::string{one->where.name()} : "..";
}

// A view of `card` put in `document`.
FolderView& viewed(Document& document, const std::shared_ptr<FolderCard>& card) { return static_cast<FolderView&>(document.children().add(card->viewed())); }

// Files in memory that count the folders they list and the entries they look at.
class Counting final : public tal::fs::Memory {
public:
    // Lists as memory does, counted.
    tal::Task<std::vector<tal::fs::Entry>> list(const Path& folder) override {
        ++lists[folder.text()];

        return Memory::list(folder);
    }

    // Looks as memory does, counted.
    tal::Task<std::optional<tal::fs::Entry>> look(const Path& one) override {
        ++looks[one.text()];

        return Memory::look(one);
    }

    std::map<std::string, std::size_t> lists;
    std::map<std::string, std::size_t> looks;
};

}

// Folders come before files, the way up before them, each as people sort names: case aside, numbers
// by their value. By size the files go from the smallest, folders still first by name, whatever
// size a disk gives them; by date alike; the other way reverses each group, the way up staying
// first. The status row counts the entries; a root has no way up.
TRIAL("FolderView: entries in order, folders first, the way up first") {
    Desk desk;
    Scene scene{{.screen = {60, 12}}};
    Document document{scene.time()};

    furnish(desk);

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"});
    FolderCard& folder = *card;
    (void)viewed(document, card);

    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(folder.names(), (std::vector<std::string>{"..", "A", "b", "a9.txt", "a10.txt", "c.txt"}));
    SAME(folder.title(), std::string{"home"});
    OUGHT(scene.row(11).find(twa::said::folder::summary(5, "5")) != std::string::npos);

    folder.sort(Sorting{Order::size, false});

    SAME(folder.names(), (std::vector<std::string>{"..", "A", "b", "a10.txt", "a9.txt", "c.txt"}));

    folder.sort(Sorting{Order::size, true});

    SAME(folder.names(), (std::vector<std::string>{"..", "b", "A", "c.txt", "a9.txt", "a10.txt"}));

    folder.sort(Sorting{Order::name, true});

    SAME(folder.names(), (std::vector<std::string>{"..", "b", "A", "c.txt", "a10.txt", "a9.txt"}));

    scene.wait(0ms);

    OUGHT(scene.row(0).find("↓") != std::string::npos);

    const auto root = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/"});

    QUIETED(desk.loop);

    SAME(root->names(), (std::vector<std::string>{"..", "home"}));

    root->pick(0);
    QUIETED(desk.loop);

    OUGHT(root->computer());

    desk.slow->sizes = {{"A", 5}, {"b", 1}};

    const auto sized = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.slow}, Path{"/home"}, Sorting{Order::size, false});

    QUIETED(desk.loop);

    SAME(sized->names(), (std::vector<std::string>{"..", "A", "b", "a10.txt", "a9.txt", "c.txt"}));
}

// What each column sorts by: in a library what the recognition gives, among files the size and the
// days shown (the attributes do not sort); the next column passes those that sort alike and comes
// round; the orders keep their names. A column's text sorts with the clocks first, aligned from the
// right, then the rest with numbers by value, an empty text having no key. The day of birth puts
// the entries without one last either way, and the path bar tells an order other than the usual.
TRIAL("FolderView: every column sorts, the next one in turn") {
    using twa::Holding;

    SAME(twa::column_orders(Holding::films, {}), (std::vector<Order>{Order::name, Order::name, Order::title, Order::year, Order::extent}));
    SAME(twa::column_orders(Holding::memories, {}), (std::vector<Order>{Order::name, Order::name, Order::title, Order::extent, Order::format}));
    SAME(twa::column_orders(std::nullopt, twa::Columns{true, false, true, true}), (std::vector<Order>{Order::name, Order::name, Order::size, Order::created}));
    SAME(twa::order_after({Order::name, Order::name, Order::size, Order::created}, Order::name), Order::size);
    SAME(twa::order_after({Order::name, Order::name, Order::size, Order::created}, Order::created), Order::name);
    SAME(twa::order_after({Order::name, Order::name, Order::title}, Order::modified), Order::name);
    SAME(twa::order_title(Order::title, Holding::music), twa::said::shelf::album());
    SAME(twa::order_title(Order::extent, Holding::films), twa::said::shelf::length());

    for (const Order one : {Order::name, Order::size, Order::modified, Order::created, Order::title, Order::year, Order::extent, Order::format})
        SAME(twa::order_named(twa::order_name(one)), std::optional<Order>{one});

    OUGHT(!twa::order_named("rating"));

    twa::Recognized album;

    album.name.title = "Kind of Blue";
    album.name.year = 1959;
    album.artist = "Miles Davis";
    album.length = "5 tracks";
    album.format = "FLAC";

    SAME(twa::shelf_text(album, Holding::music, Order::title), std::string{"Miles Davis – Kind of Blue"});
    SAME(twa::shelf_text(album, Holding::films, Order::title), std::string{"Kind of Blue"});
    SAME(twa::shelf_text(album, Holding::music, Order::extent), std::string{"5 tracks"});
    OUGHT(twa::shelf_text(album, Holding::music, Order::size).empty());

    album.name.last_year = 1961;

    SAME(twa::shelf_text(album, Holding::music, Order::year), std::string{"1959–1961"});

    const tal::text::Collation collation{tal::text::Language{"en-US"}};
    const auto before = [&collation](std::string_view one, std::string_view two) { return twa::shown_key(one, collation) < twa::shown_key(two, collation); };

    OUGHT(before("58:00", "1:02:03"));
    OUGHT(before("1:57", "2:05"));
    OUGHT(before("9:59", "10:00"));
    OUGHT(before("2:15", "2 episodes"));
    OUGHT(before("9 tracks", "12 tracks"));
    OUGHT(before("alien", "Blade"));
    OUGHT(before("1989", "1989–2013"));
    OUGHT(twa::shown_key("", collation).empty());
    OUGHT(!twa::shown_key("1:", collation).empty());

    Desk desk;
    Scene scene{{.screen = {72, 12}}};
    Document document{scene.time()};

    desk.write_file("/home/a.txt", "a");
    desk.write_file("/home/b.txt", "b");
    desk.write_file("/home/c.txt", "c");
    desk.slow->born = {{"a.txt", std::chrono::system_clock::time_point{2h}}, {"b.txt", std::nullopt}, {"c.txt", std::chrono::system_clock::time_point{1h}}};

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.slow}, Path{"/home"});
    FolderCard& folder = *card;

    (void)viewed(document, card);
    twa::Listing listing;

    listing.columns = twa::Columns{true, true, true, false};
    folder.set_listing(listing);
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(folder.sortable(), (std::vector<Order>{Order::name, Order::name, Order::size, Order::modified, Order::created}));
    OUGHT(scene.row(11).find(twa::said::folder::ordered("")) == std::string::npos);

    folder.sort(Sorting{Order::created, false});
    scene.wait(0ms);

    SAME(folder.names(), (std::vector<std::string>{"..", "c.txt", "a.txt", "b.txt"}));
    OUGHT(scene.row(0).find(twa::said::folder::created() + " ↑") != std::string::npos);
    OUGHT(scene.row(11).find(twa::said::folder::ordered(twa::said::folder::created() + " ↑")) != std::string::npos);

    folder.sort(Sorting{Order::created, true});

    SAME(folder.names(), (std::vector<std::string>{"..", "a.txt", "c.txt", "b.txt"}));

    folder.set_usual(Sorting{Order::created, true});
    scene.wait(0ms);

    OUGHT(scene.row(11).find(twa::said::folder::ordered(twa::said::folder::created() + " ↓")) == std::string::npos);
}

// Enter on a folder goes in, the cursor on the first row; going up puts the cursor on the folder
// left; back and forward walk the history, the cursor where it stood; a new folder after going back
// forgets what lay forward. A folder that cannot be read leaves the view, its history and its title
// as they were, the trouble in the status row. Up from a root is this computer: its volumes with
// their labels, nothing marked, carried or sorted, nothing above it; Enter goes into a volume, and
// it comes back with the history and with the layout.
TRIAL("FolderView: in and out, the cursor on the folder left, back and forward") {
    Desk desk;
    Scene scene{{.screen = {60, 12}}};
    Document document{scene.time()};

    furnish(desk);

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"});
    FolderCard& folder = *card;
    FolderView& view = viewed(document, card);

    scene.show(document);
    QUIETED(desk.loop);
    view.focus_in();
    folder.point("A");
    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(folder.folder().same(Path{"/home/A"}));
    SAME(folder.names(), (std::vector<std::string>{"..", "inner"}));
    SAME(folder.title(), std::string{"A"});
    SAME(under(folder), std::string{".."});

    folder.point("inner");
    folder.go(Path{"/home/A/inner"});
    QUIETED(desk.loop);
    folder.up();
    QUIETED(desk.loop);

    OUGHT(folder.folder().same(Path{"/home/A"}));
    SAME(under(folder), std::string{"inner"});

    folder.up();
    QUIETED(desk.loop);

    SAME(under(folder), std::string{"A"});

    folder.back();
    QUIETED(desk.loop);

    OUGHT(folder.folder().same(Path{"/home/A"}));
    SAME(under(folder), std::string{"inner"});

    folder.back();
    QUIETED(desk.loop);

    OUGHT(folder.folder().same(Path{"/home/A/inner"}));

    folder.forward();
    QUIETED(desk.loop);

    OUGHT(folder.folder().same(Path{"/home/A"}));
    SAME(under(folder), std::string{"inner"});

    folder.go(Path{"/home/b"});
    QUIETED(desk.loop);
    folder.forward();
    QUIETED(desk.loop);

    OUGHT(folder.folder().same(Path{"/home/b"}));

    folder.go(Path{"/home/none"});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(folder.folder().same(Path{"/home/b"}));
    SAME(folder.title(), std::string{"b"});
    OUGHT(!folder.trouble().empty());
    OUGHT(scene.row(11).find("/home/none") != std::string::npos);

    folder.back();
    QUIETED(desk.loop);

    OUGHT(folder.folder().same(Path{"/home/A"}));
    OUGHT(folder.trouble().empty());

    folder.up();
    QUIETED(desk.loop);
    folder.point("..");
    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);

    OUGHT(folder.folder().same(Path{"/"}));
    SAME(under(folder), std::string{"home"});

    folder.up();
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(folder.computer());
    SAME(folder.title(), twa::said::folder::computer());
    SAME(folder.names(), (std::vector<std::string>{twa::said::folder::drives(), "/", twa::said::folder::network(), twa::said::folder::place_add()}));
    SAME(folder.cursor(), std::size_t{1});
    OUGHT(!folder.current());
    OUGHT(scene.row(11).find(twa::said::folder::computer()) != std::string::npos);
    OUGHT(scene.row(0).find(twa::said::folder::name()) != std::string::npos);
    OUGHT(scene.row(0).find(twa::said::folder::where()) != std::string::npos);
    OUGHT(scene.row(2).find("Memory") != std::string::npos);
    SAME(view.status(), twa::said::folder::volumes(1, "1"));

    folder.toggle();
    folder.select_all(true);
    folder.click_row(0, tal::Mods{.ctrl = true}, 0);

    OUGHT(folder.marks().empty());
    OUGHT(folder.lift(0).empty());

    folder.up();
    folder.sort(twa::Sorting{twa::Order::size, true});
    QUIETED(desk.loop);

    OUGHT(folder.computer());
    SAME(folder.sorting(), twa::Sorting{});

    folder.point("/");
    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);

    OUGHT(folder.folder().same(Path{"/"}));

    folder.back();
    QUIETED(desk.loop);

    OUGHT(folder.computer());

    const auto again = FolderCard::restored(tal::Port<tal::fs::Files>{desk.memory}, folder.saved());

    QUIETED(desk.loop);

    OUGHT(again->computer());
    SAME(again->names(), (std::vector<std::string>{twa::said::folder::drives(), "/", twa::said::folder::network(), twa::said::folder::place_add()}));
}

// Space marks the entry under the cursor (or unmarks it) and moves down; marking and stepping goes
// either way; all and none; a click marks that entry alone (none on the way up), Ctrl and a click
// one entry more or less, Shift and a click every entry from the cursor, a click below the rows
// none. The way up is never marked. The status row gives the count and the size of the files.
// A new read keeps the marks and the cursor by name, also when the folder changes on disk, which
// the view notices by itself; the cursor of an entry that went goes to the entry below it, and of
// the last entry to the one above it.
TRIAL("FolderView: marks by keys and clicks, kept over a new read and a change on disk") {
    Desk desk;
    Scene scene{{.screen = {60, 12}}};
    Document document{scene.time()};

    furnish(desk);

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"});
    FolderCard& folder = *card;
    (void)viewed(document, card);

    scene.show(document);
    document.set_sheet(tal::StyleSheet::parsed(R"({"rules": [{"select": "table:mark::folder", "style": {"bold": true}}], "glyphs": {}})"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    folder.toggle();

    SAME(marked_names(folder), std::vector<std::string>{});
    SAME(under(folder), std::string{"A"});

    folder.toggle();
    folder.toggle();
    scene.wait(0ms);

    SAME(marked_names(folder), (std::vector<std::string>{"A", "b"}));
    OUGHT(!scene.at({0, 1}).look.bold);
    OUGHT(scene.at({0, 2}).look.bold);

    folder.point("b");
    folder.toggle();

    SAME(marked_names(folder), (std::vector<std::string>{"A"}));

    folder.point("c.txt");
    folder.mark_and_step(true);
    folder.mark_and_step(true);

    SAME(marked_names(folder), (std::vector<std::string>{"A", "a10.txt", "c.txt"}));
    SAME(under(folder), std::string{"a9.txt"});

    scene.wait(0ms);

    OUGHT(scene.row(11).find(twa::said::folder::marked("3", std::to_string(folder.count()), tal::text::size(11))) != std::string::npos);

    folder.select_all(false);

    SAME(marked_names(folder), std::vector<std::string>{});

    folder.select_all(true);

    SAME(marked_names(folder), (std::vector<std::string>{"A", "b", "a9.txt", "a10.txt", "c.txt"}));

    folder.select_all(false);
    folder.point("A");
    scene.wait(0ms);
    document.mouse(tal::Press::down, tal::MouseButton::left, Spot{2, 5}, Mods{.ctrl = true});
    document.mouse(tal::Press::up, tal::MouseButton::left, Spot{2, 5}, Mods{.ctrl = true});
    scene.wait(1s);

    SAME(marked_names(folder), (std::vector<std::string>{"a10.txt"}));

    folder.point("b");
    document.mouse(tal::Press::down, tal::MouseButton::left, Spot{2, 6}, Mods{.shift = true});
    document.mouse(tal::Press::up, tal::MouseButton::left, Spot{2, 6}, Mods{.shift = true});
    scene.wait(1s);

    SAME(marked_names(folder), (std::vector<std::string>{"b", "a9.txt", "a10.txt", "c.txt"}));
    SAME(under(folder), std::string{"c.txt"});

    scene.click({2, 1});
    scene.wait(1s);

    SAME(marked_names(folder), std::vector<std::string>{});
    SAME(under(folder), std::string{".."});

    scene.click({2, 4});
    scene.wait(1s);

    SAME(marked_names(folder), std::vector<std::string>{"a9.txt"});
    SAME(under(folder), std::string{"a9.txt"});

    scene.click({2, 9});
    scene.wait(1s);

    SAME(marked_names(folder), std::vector<std::string>{});

    folder.point("b");
    document.mouse(tal::Press::down, tal::MouseButton::left, Spot{2, 6}, Mods{.shift = true});
    document.mouse(tal::Press::up, tal::MouseButton::left, Spot{2, 6}, Mods{.shift = true});
    scene.wait(1s);
    folder.point("b");
    folder.refresh();
    QUIETED(desk.loop);

    SAME(marked_names(folder), (std::vector<std::string>{"b", "a9.txt", "a10.txt", "c.txt"}));
    SAME(under(folder), std::string{"b"});

    desk.write_file("/home/a1.txt", "new");
    QUIETED(desk.loop);

    SAME(folder.names(), (std::vector<std::string>{"..", "A", "b", "a1.txt", "a9.txt", "a10.txt", "c.txt"}));
    SAME(marked_names(folder), (std::vector<std::string>{"b", "a9.txt", "a10.txt", "c.txt"}));
    SAME(under(folder), std::string{"b"});

    desk.remove("/home/b");
    QUIETED(desk.loop);

    SAME(marked_names(folder), (std::vector<std::string>{"a9.txt", "a10.txt", "c.txt"}));
    SAME(under(folder), std::string{"a1.txt"});

    folder.point("c.txt");
    desk.remove("/home/c.txt");
    QUIETED(desk.loop);

    SAME(under(folder), std::string{"a10.txt"});

    folder.point("a9.txt");
    desk.remove("/home/a9.txt");
    desk.remove("/home/a10.txt");
    QUIETED(desk.loop);

    SAME(under(folder), std::string{"a1.txt"});
}

// A file that grows in the folder shown, as one copied in does: its row follows its size, the
// entry alone looked at again, the folder not listed anew. What twa keeps in the folder (.twa) is
// passed over; a file made in it lists the folder once.
TRIAL("FolderView: a file growing in it looked at alone, .twa passed over") {
    Desk desk;
    Scene scene{{.screen = {60, 12}}};
    Document document{scene.time()};
    auto counting = std::make_shared<Counting>();

    desk.memory = counting;
    furnish(desk);
    desk.make_folder("/home/.twa");

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{counting}, Path{"/home"});
    FolderCard& folder = *card;
    (void)viewed(document, card);

    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    const std::size_t listed = counting->lists["/home"];

    OUGHT(listed > 0);

    for (const char* grown : {"0123456789ab", "0123456789abcdef", "0123456789abcdefghij"}) {
        desk.write_file("/home/c.txt", grown);
        QUIETED(desk.loop);
    }

    folder.point("c.txt");

    SAME(counting->lists["/home"], listed);
    OUGHT(counting->looks["/home/c.txt"] >= 1);
    SAME(folder.current().value_or(tal::fs::Entry{}).size, std::uint64_t{20});

    desk.write_file("/home/.twa/seen.json", "{}");
    QUIETED(desk.loop);

    SAME(counting->lists["/home"], listed);

    desk.write_file("/home/d.txt", "new");
    QUIETED(desk.loop);

    SAME(counting->lists["/home"], listed + 1);
    const std::vector<std::string> names = folder.names();

    OUGHT(std::find(names.begin(), names.end(), std::string{"d.txt"}) != names.end());
}

// The kind of an entry for its sign: a folder, or a link to one, by its type; a file by its ending,
// in any case; anything else, a name without an ending among them, is "other".
TRIAL("Kinds: by type and by ending") {
    const auto kind = [](const char* where, tal::fs::Type type = tal::fs::Type::file, tal::fs::Type reach = tal::fs::Type::other) {
        tal::fs::Entry one;

        one.where = Path{where};
        one.type = type;
        one.reach = reach;

        return twa::file_kind(one);
    };

    OUGHT(kind("/a/Filmy", tal::fs::Type::folder) == twa::FileKind::folder);
    OUGHT(kind("/a/near", tal::fs::Type::link, tal::fs::Type::folder) == twa::FileKind::folder);
    OUGHT(kind("/a/near.mkv", tal::fs::Type::link, tal::fs::Type::file) == twa::FileKind::film);
    OUGHT(kind("/a/Alien.MKV") == twa::FileKind::film);
    OUGHT(kind("/a/01 - Come Together.flac") == twa::FileKind::music);
    OUGHT(kind("/a/okładka.jpeg") == twa::FileKind::image);
    OUGHT(kind("/a/kopie.7z") == twa::FileKind::archive);
    OUGHT(kind("/a/Film.pl.srt") == twa::FileKind::text);
    OUGHT(kind("/a/dane.bin") == twa::FileKind::other);
    OUGHT(kind("/a/README") == twa::FileKind::other);
    OUGHT(kind("/a/.mkv") == twa::FileKind::other);
    SAME(twa::kind_name(twa::FileKind::archive), std::string_view{"archive"});
    SAME(twa::kind_name(twa::FileKind::up), std::string_view{"up"});
}

// A plain folder signs each entry's kind before its name (the glyphs "kind.<kind>"), the way up its
// own. The row of state gives how many entries there are, or how many are marked of them and their
// size, and then the room left on the volume once read. The right button on an entry not marked
// marks it alone; on a marked one it leaves the marks as they are.
TRIAL("FolderView: signs of kinds, the room left, the right button marking") {
    Desk desk;
    Scene scene{{.screen = {60, 12}}};
    Document document{scene.time()};

    furnish(desk);
    desk.slow->volume_size = 1000000000;
    desk.slow->volume_free = 250000000;

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.slow}, Path{"/home"});
    FolderCard& folder = *card;
    (void)viewed(document, card);

    scene.show(document);
    document.set_sheet(tal::StyleSheet::parsed(R"({"rules": [], "glyphs": {"kind.up": "^", "kind.folder": "/", "kind.text": "="}})"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    const std::string room = " · " + twa::said::folder::room(tal::text::size(250000000));

    SAME(scene.row(1).substr(0, 4), std::string{"^ .."});
    SAME(scene.row(2).substr(0, 3), std::string{"/ A"});
    SAME(scene.row(6).substr(0, 7), std::string{"= c.txt"});
    OUGHT(scene.row(11).find(twa::said::folder::summary(5, "5") + room) != std::string::npos);

    scene.click({4, 6}, tal::MouseButton::right);
    scene.wait(1s);

    SAME(marked_names(folder), std::vector<std::string>{"c.txt"});
    OUGHT(scene.row(11).find(twa::said::folder::marked("1", "5", tal::text::size(10)) + room) != std::string::npos);

    document.mouse(tal::Press::down, tal::MouseButton::left, Spot{4, 4}, Mods{.ctrl = true});
    document.mouse(tal::Press::up, tal::MouseButton::left, Spot{4, 4}, Mods{.ctrl = true});
    scene.wait(1s);
    scene.click({4, 6}, tal::MouseButton::right);
    scene.wait(1s);

    SAME(marked_names(folder), (std::vector<std::string>{"a9.txt", "c.txt"}));
}

// A read that takes more than 150 ms shows the spinner with the folder and the button "Stop";
// stopping leaves the view where it was, and the read when it comes is not shown. A read that ends
// before 150 ms shows no spinner. A new read gives up the one under way.
TRIAL("FolderView: a long read spins and stops") {
    Desk desk;
    Scene scene{{.screen = {60, 12}}};
    Document document{scene.time()};

    furnish(desk);

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.slow}, Path{"/home"});
    FolderCard& folder = *card;
    (void)viewed(document, card);

    scene.show(document);
    QUIETED(desk.loop);
    desk.slow->hold();
    folder.go(Path{"/home/A"});
    QUIETED(desk.loop);
    scene.wait(100ms);

    OUGHT(folder.reading());
    OUGHT(scene.row(11).find(twa::said::folder::reading("/home/A")) == std::string::npos);

    scene.wait(100ms);

    OUGHT(scene.row(11).find(twa::said::folder::reading("/home/A")) != std::string::npos);
    OUGHT(scene.row(11).find(twa::said::folder::stop()) != std::string::npos);

    const std::string first = scene.row(11);

    scene.wait(100ms);

    OUGHT(scene.row(11) != first);

    scene.click({57, 11});
    scene.wait(0ms);

    OUGHT(!folder.reading());
    OUGHT(folder.folder().same(Path{"/home"}));
    OUGHT(scene.row(11).find(twa::said::folder::stop()) == std::string::npos);

    desk.slow->release();
    QUIETED(desk.loop);

    OUGHT(folder.folder().same(Path{"/home"}));

    desk.slow->hold();
    folder.go(Path{"/home/A"});
    folder.go(Path{"/home/b"});
    QUIETED(desk.loop);

    SAME(desk.slow->waiting(), 2);

    desk.slow->release();
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(folder.folder().same(Path{"/home/b"}));
    OUGHT(scene.row(11).find(twa::said::folder::stop()) == std::string::npos);

    folder.stop();

    OUGHT(folder.folder().same(Path{"/home/b"}));
}

// Letters typed within a second of each other make the start of a name, case aside; the cursor goes
// to the first name from it that starts so. After a second's pause the letters start again.
TRIAL("FolderView: letters move the cursor to a name") {
    Desk desk;
    Scene scene{{.screen = {60, 12}}};
    Document document{scene.time()};

    furnish(desk);

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"});
    FolderCard& folder = *card;
    FolderView& view = viewed(document, card);

    scene.show(document);
    QUIETED(desk.loop);
    view.focus_in();
    scene.type("a1");

    SAME(under(folder), std::string{"a10.txt"});

    scene.wait(2s);
    scene.type("C");

    SAME(under(folder), std::string{"c.txt"});

    scene.wait(2s);
    scene.type("a");

    SAME(under(folder), std::string{"A"});

    scene.type("9");

    SAME(under(folder), std::string{"a9.txt"});

    scene.wait(2s);
    scene.type("z");

    SAME(under(folder), std::string{"a9.txt"});
}

// The record of a card keeps its id, folder, order and cursor, and a card made from it shows the
// same under the same id. A record without a path is malformed.
TRIAL("FolderCard: its record") {
    Desk desk;
    Scene scene{{.screen = {60, 12}}};
    Document document{scene.time()};

    furnish(desk);

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"}, Sorting{Order::size, true});
    FolderCard& folder = *card;

    QUIETED(desk.loop);
    folder.point("a9.txt");

    const tal::json::Value record = folder.saved();

    SAME(tal::json::written(record), R"({"kind":"folder","id":")" + folder.id() + R"(","path":"/home","sort":"size","down":true,"cursor":"a9.txt"})");

    const std::shared_ptr<FolderCard> again = FolderCard::restored(tal::Port<tal::fs::Files>{desk.memory}, record);

    QUIETED(desk.loop);

    SAME(again->names(), folder.names());
    SAME(under(*again), std::string{"a9.txt"});
    SAME(again->id(), folder.id());
    OUGHT(again->sorting() == (Sorting{Order::size, true}));
    OUGHT(!again->programmed());

    THREW((void)FolderCard::restored(tal::Port<tal::fs::Files>{desk.memory}, tal::json::parsed(R"({"kind":"folder"})")));
    THREW((void)FolderCard::restored(tal::Port<tal::fs::Files>{desk.memory}, tal::json::parsed(R"([1])")));
}

// Two views of one card, side by side, show the same rows with the same cursor and marks: the
// cursor moved by keys in one moves in the other, marks made in one show in the other, a folder
// gone into from one shows in both, the row of state of each says the same. A view made later
// starts where the card stands; a view taken away leaves the other as it was.
TRIAL("FolderView: two views of one card share the cursor and the marks") {
    Desk desk;
    Scene scene{{.screen = {80, 12}}};
    Document document{scene.time()};

    furnish(desk);

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"});
    tal::Row& row = document.children().add<tal::Row>();
    FolderView& left = static_cast<FolderView&>(row.children().add(card->viewed()));
    FolderView& right = static_cast<FolderView&>(row.children().add(card->viewed()));

    left.set_share(tal::Share{1, 0});
    right.set_share(tal::Share{1, 0});
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);
    left.focus_in();
    scene.press(Key{tal::Code::down});
    scene.press(Key{tal::Code::down});

    SAME(*left.table().current, std::size_t{2});
    SAME(*right.table().current, std::size_t{2});
    SAME(under(*card), std::string{"b"});

    right.focus_in();
    scene.press(Key{tal::Code::up});

    SAME(*left.table().current, std::size_t{1});

    card->toggle();
    scene.wait(0ms);

    SAME(left.table().marks(), std::vector<std::size_t>{1});
    SAME(right.table().marks(), std::vector<std::size_t>{1});
    SAME(left.status(), right.status());
    SAME(*left.table().current, std::size_t{2});

    card->point("A");
    card->toggle();

    OUGHT(left.table().marks().empty());
    OUGHT(right.table().marks().empty());

    card->point("A");
    card->toggle();

    left.focus_in();
    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);

    OUGHT(card->folder().same(Path{"/home/b"}));
    SAME(*right.table().current, std::size_t{0});
    OUGHT(right.table().marks().empty());

    card->back();
    QUIETED(desk.loop);

    FolderView& late = static_cast<FolderView&>(row.children().add(card->viewed()));

    SAME(*late.table().current, card->cursor());
    SAME(late.table().marks(), card->marks());

    const std::shared_ptr<tal::Node> gone = row.children().remove(left);

    card->point("c.txt");

    SAME(*right.table().current, card->cursor());
}

// This computer shows the volumes in the system's order, each with its label, free room, size and
// fill; the cursor stays on its volume when the volumes are read again, and Enter goes into one.
// Entries dropped on a row go into the folder it stands for: a folder, the folder above for "..",
// and where a link to a folder leads, its target read from the link's own folder (".." by name);
// none for a file, a link to one, a row past the end, or this computer.
TRIAL("FolderCard: where entries dropped on a row go") {
    Desk desk;

    furnish(desk);
    (void)tal::wait(desk.loop, desk.memory->link(Path{"/home/near"}, Path{"A/inner"}));
    (void)tal::wait(desk.loop, desk.memory->link(Path{"/home/back"}, Path{"../home/A"}));
    (void)tal::wait(desk.loop, desk.memory->link(Path{"/home/far"}, Path{"/home/A/inner"}));
    (void)tal::wait(desk.loop, desk.memory->link(Path{"/home/paper"}, Path{"c.txt"}));

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"});

    QUIETED(desk.loop);

    const auto row_of = [&card](std::string_view name) {
        const std::vector<std::string> names = card->names();

        return static_cast<std::size_t>(std::find(names.begin(), names.end(), name) - names.begin());
    };
    const auto into = [&card, &row_of](std::string_view name) { return card->destination(row_of(name)); };

    SAME(into(".."), std::optional<Path>{Path{"/"}});
    SAME(into("A"), std::optional<Path>{Path{"/home/A"}});
    SAME(into("near"), std::optional<Path>{Path{"/home/A/inner"}});
    SAME(into("back"), std::optional<Path>{Path{"/home/A"}});
    SAME(into("far"), std::optional<Path>{Path{"/home/A/inner"}});
    OUGHT(!into("paper").has_value());
    OUGHT(!into("c.txt").has_value());
    OUGHT(!card->destination(card->names().size()).has_value());

    const auto root = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/"});

    QUIETED(desk.loop);

    SAME(root->names(), (std::vector<std::string>{"..", "home"}));
    OUGHT(!root->destination(0).has_value());
    SAME(root->destination(1), std::optional<Path>{Path{"/home"}});

    const auto computer = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{});

    QUIETED(desk.loop);

    OUGHT(computer->count() > 0);
    OUGHT(!computer->destination(0).has_value());
}

// This computer: its volumes with their fill and the room free on them, read again every two
// seconds, so that the room changed on one shows, and a volume come or gone, the cursor kept; a
// refresh keeps the cursor too, and Enter on a volume goes into it.
TRIAL("FolderView: this computer, its volumes") {
    Desk desk;
    Scene scene{{.screen = {70, 8}}};
    Document document{scene.time()};

    desk.make_folder("/media/stick");
    desk.slow->added.push_back(tal::fs::Volume{Path{"/media/stick"}, "", "Stick", "fat", false, true, 1000, 250});

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.slow}, Path{});
    FolderCard& folder = *card;
    FolderView& view = viewed(document, card);

    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(folder.names(), (std::vector<std::string>{twa::said::folder::drives(), "/media/stick", "/", twa::said::folder::network(), twa::said::folder::place_add()}));
    OUGHT(scene.row(2).find("Stick") != std::string::npos);
    OUGHT(scene.row(2).find("▰▰▰▰▰▰▰▰▱▱") != std::string::npos);
    OUGHT(scene.row(2).find(tal::text::size(250)) != std::string::npos);
    SAME(view.status(), twa::said::folder::volumes(2, "2"));

    folder.point("/media/stick");
    desk.slow->added.back().free = 900;
    scene.wait(1s);
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(scene.row(2).find(tal::text::size(250)) != std::string::npos);

    scene.wait(1s);
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(scene.row(2).find(tal::text::size(900)) != std::string::npos);
    OUGHT(scene.row(2).find("▰▱▱▱▱▱▱▱▱▱") != std::string::npos);
    SAME(folder.cursor(), std::size_t{1});

    desk.slow->added.clear();
    scene.wait(2s);
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(folder.names(), (std::vector<std::string>{twa::said::folder::drives(), "/", twa::said::folder::network(), twa::said::folder::place_add()}));

    desk.slow->added.push_back(tal::fs::Volume{Path{"/media/stick"}, "", "Stick", "fat", false, true, 1000, 250});
    scene.wait(2s);
    QUIETED(desk.loop);
    scene.wait(0ms);

    folder.point("/");
    folder.refresh();
    QUIETED(desk.loop);

    SAME(folder.cursor(), std::size_t{2});

    folder.point("/media/stick");
    view.focus_in();
    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);

    OUGHT(folder.folder().same(Path{"/media/stick"}));
}
