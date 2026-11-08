#include "twa/sizes.hpp"

#include <chrono>
#include <cstdint>
#include <limits>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>

#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menubar.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/modals.hpp"
#include "talcite/snapshot.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "twa/panel.hpp"
#include "twa/panels.hpp"
#include "twa/preferences.hpp"
#include "twa/order.hpp"
#include "twa/settings.hpp"
#include "twa/skins.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The mouse and the writing of sizes. The writing is checked directly (every form, divisor and set
// of prefixes, the rounding boundaries, seven cells) and then on a panel set up from the settings.
// Mouse: a double click in a panel opens the clicked row (Open has DoubleClick), and [✕] on the
// help frame closes it like Esc.
namespace {

namespace stdfs = std::filesystem;

using twa::ui::Sizes;

constexpr Sizes mc{false, false, false};
constexpr Sizes mc_thousand{false, true, false};
constexpr Sizes norm{false, false, true};
constexpr Sizes norm_thousand{false, true, true};

constexpr std::uintmax_t gibi = std::uintmax_t{1} << 30;

// The same writing in its short form.
Sizes brief(Sizes one) {
    one.brief = true;

    return one;
}

// Waits until the panel stands in the folder and has listed its entries.
bool stood(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& where) {
    return awaited(loop, [&one, &where] { return !one.computer() && one.where() == where && !one.entries().empty() && !one.shelving(); });
}

// A click as it comes from the terminal: a press and a release in one cell. The root turns two in
// quick succession into a double click.
void clicked(talcite::ui::Root& top, talcite::ui::Spot at) {
    for (const talcite::ui::Press press : {talcite::ui::Press::down, talcite::ui::Press::up}) {
        talcite::ui::MouseEvent what{at, press, talcite::ui::Mouse::left};

        (void)top.dispatch(what);
    }
}

// A double click: two clicks in the same cell, one right after the other.
void doubled(talcite::ui::Root& top, talcite::ui::Spot at) {
    clicked(top, at);
    clicked(top, at);
}

// The screen row whose left half contains the text, or -1.
int line_of(const talcite::Snapshot& shown, std::string_view said) {
    for (int y = 0; y < shown.size().high; ++y)
        if (const std::string row = read(shown, y); row.substr(0, 40).find(said) != std::string::npos) return y;

    return -1;
}

}

// --- Writing sizes -------------------------------------------------------------------------------

TRIAL("Size: the whole number while it fits, then a unit, in every writing") {
    const std::uintmax_t big = 3601 * gibi;

    SAME(twa::ui::sized(big, 7, mc, "."), std::string{"3601G"});
    SAME(twa::ui::sized(big, 7, norm, "."), std::string{"3601Gi"});
    SAME(twa::ui::sized(big, 7, mc_thousand, "."), std::string{"3866g"});
    SAME(twa::ui::sized(big, 7, norm_thousand, "."), std::string{"3866G"});

    // Bytes while they fit; seven digits are still bytes.
    SAME(twa::ui::sized(512, 7, mc, "."), std::string{"512"});
    SAME(twa::ui::sized(1234567, 7, norm, "."), std::string{"1234567"});
    SAME(twa::ui::sized(12345678, 7, mc, "."), std::string{"12056K"});
    SAME(twa::ui::sized(12345678, 7, mc_thousand, "."), std::string{"12345k"});
    SAME(twa::ui::sized(12345678, 7, norm_thousand, "."), std::string{"12345k"});
}

// The two forms in the options show one size written both ways, as the column of seven cells writes
// it: the whole form keeps every byte of 1234567, the short form rounds it to 1.2M. An example that
// the program would not write would teach the wrong thing.
TRIAL("Size: the examples of the two forms in the options are what the column writes") {
    const twa::Lang& said = twa::Lang::instance();
    const std::string point = said.get("meta", "decimal");

    OUGHT(said.get("sizes", "long").ends_with(twa::ui::sized(1234567, 7, mc, point)));
    OUGHT(said.get("sizes", "short").ends_with(twa::ui::sized(1234567, 7, brief(mc), point)));
    SAME(twa::ui::sized(1234567, 7, brief(mc), point), std::string{"1.2M"});
}

TRIAL("Size: the short form has three digits, the language's decimal mark, rounding across a boundary") {
    const std::uintmax_t big = 3601 * gibi;

    SAME(twa::ui::sized(big, 7, brief(mc), ","), std::string{"3,5T"});
    SAME(twa::ui::sized(big, 7, brief(norm), ","), std::string{"3,5Ti"});
    SAME(twa::ui::sized(big, 7, brief(mc_thousand), "."), std::string{"3.9t"});
    SAME(twa::ui::sized(big, 7, brief(norm_thousand), "."), std::string{"3.9T"});

    SAME(twa::ui::sized(980 * gibi, 7, brief(mc), ","), std::string{"980G"});
    SAME(twa::ui::sized(999, 7, brief(norm_thousand), ","), std::string{"999"});
    SAME(twa::ui::sized(5, 7, brief(mc), ","), std::string{"5"});
    SAME(twa::ui::spoken(99, norm, ","), std::string{"99 B"});
    SAME(twa::ui::sized(1000, 7, brief(norm_thousand), ","), std::string{"1,0k"});
    SAME(twa::ui::sized(1000, 7, brief(norm), ","), std::string{"1,0Ki"});
    SAME(twa::ui::sized(1023, 7, brief(mc), ","), std::string{"1,0K"});

    // 99.949 keeps its decimal comma, 99.95 rounds to a hundred and loses it; 999.5 goes to the next
    // unit.
    SAME(twa::ui::sized(99949, 7, brief(norm_thousand), ","), std::string{"99,9k"});
    SAME(twa::ui::sized(99950, 7, brief(norm_thousand), ","), std::string{"100k"});
    SAME(twa::ui::sized(999499, 7, brief(norm_thousand), ","), std::string{"999k"});
    SAME(twa::ui::sized(999500, 7, brief(norm_thousand), ","), std::string{"1,0M"});
    SAME(twa::ui::sized(12583 * std::uintmax_t{1024}, 7, brief(norm), ","), std::string{"12,3Mi"});
}

TRIAL("Size: no writing goes beyond seven cells") {
    std::uintmax_t much = 1;

    // Up to the limit of `uintmax_t`: exabytes still have their prefix.
    while (much < UINTMAX_MAX / 7) {
        for (const Sizes how : {mc, mc_thousand, norm, norm_thousand, brief(mc), brief(mc_thousand), brief(norm),
                                brief(norm_thousand)}) {
            const std::string made = twa::ui::sized(much, 7, how, ",");

            OUGHT(!made.empty() && made.size() <= 7);
        }

        much = much * 7 / 3 + 1;
    }
}

TRIAL("Size: the viewer frame says it briefly, with the unit B") {
    SAME(twa::ui::spoken(12345, mc, "."), std::string{"12.1 KB"});
    SAME(twa::ui::spoken(12345, norm, ","), std::string{"12,1 KiB"});
    SAME(twa::ui::spoken(12345, norm_thousand, ","), std::string{"12,3 kB"});
    SAME(twa::ui::spoken(12345, mc_thousand, "."), std::string{"12.3 kB"});
    SAME(twa::ui::spoken(512, norm, ","), std::string{"512 B"});
}

// The settings reach the panel: the size column writes as `panel.sizes`, `panel.units` and
// `panel.prefixes` say. The file has a length but no content: it is sparse, so it takes no space.
TRIAL("Size: the panel writes as the settings say") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-rozmiar-panel");

    {
        std::ofstream{base / "duzy.bin"} << "";
    }

    std::error_code why;

    stretched(base / "duzy.bin", 5 * gibi, why);

    if (why) return;

    twa::Settings settings;

    settings.set("panel", "sizes", std::string{"short"});
    settings.set("panel", "prefixes", std::string{"norm"});

    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "5.0Gi"));

    settings.set("panel", "sizes", std::string{"long"});
    settings.set("panel", "prefixes", std::string{"mc"});

    twa::ui::Panels other{settings};

    other.visit(other.left(), base);

    OUGHT(stood(loop, *other.left(), base));
    OUGHT(anywhere(other.render({{0, 0}, {80, 24}}), "5120M"));

    twa::ui::sizes({});
}

// A change in the options switches the writing at once: the panel refilters itself without reading
// the folder again.
TRIAL("Size: OK in Options switches the writing on the panel") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-rozmiar-opcje");

    {
        std::ofstream{base / "duzy.bin"} << "";
    }

    std::error_code why;

    stretched(base / "duzy.bin", 5 * gibi, why);

    if (why) return;

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "5120M"));

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    OUGHT(wanted != nullptr);

    if (wanted == nullptr) return;

    wanted->pick();

    OUGHT(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    settings.set("panel", "sizes", std::string{"short"});
    settings.set("panel", "units", std::string{"1000"});
    window->revert();

    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(one.dispatch(ok));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "5.4g"); }));

    twa::ui::sizes({});
}

// --- Mouse ---------------------------------------------------------------------------------------

// A double click on a row does what Enter does: a folder is entered, `..` goes up. On the column
// header, nothing happens.
// Marking with the mouse, as in Midnight Commander: the right button toggles the row under it,
// dragging with it paints the rows passed over with the state of the first one, and Ctrl with the
// left button toggles as well. `..` is never marked.
TRIAL("Mouse: the right button marks, dragging marks a range, Ctrl+click toggles") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-mysz-zaznaczanie");

    for (const char* name : {"a.txt", "b.txt", "c.txt", "d.txt"}) std::ofstream{base / name} << "x";

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    const talcite::Snapshot shown = one.render({{0, 0}, {80, 24}});

    const int a = line_of(shown, "a.txt");
    const int c = line_of(shown, "c.txt");
    const int up = line_of(shown, "..");

    OUGHT(a > 0 && c > a && up > 0);

    const auto pressed_at = [&one](int y, talcite::ui::Press press, talcite::ui::Mouse button) {
        talcite::ui::MouseEvent what{{5, y}, press, button};

        (void)one.dispatch(what);
    };

    // A right click toggles: on, then off.
    pressed_at(a, talcite::ui::Press::down, talcite::ui::Mouse::right);
    pressed_at(a, talcite::ui::Press::up, talcite::ui::Mouse::right);
    SAME(one.left()->marked().size(), std::size_t{1});

    pressed_at(a, talcite::ui::Press::down, talcite::ui::Mouse::right);
    pressed_at(a, talcite::ui::Press::up, talcite::ui::Mouse::right);
    OUGHT(one.left()->marked().empty());

    // A drag from a.txt to c.txt marks all three.
    pressed_at(a, talcite::ui::Press::down, talcite::ui::Mouse::right);
    pressed_at(a + 1, talcite::ui::Press::move, talcite::ui::Mouse::right);
    pressed_at(c, talcite::ui::Press::move, talcite::ui::Mouse::right);
    pressed_at(c, talcite::ui::Press::up, talcite::ui::Mouse::right);
    SAME(one.left()->marked().size(), std::size_t{3});

    // `..` stays unmarked under the right button.
    pressed_at(up, talcite::ui::Press::down, talcite::ui::Mouse::right);
    pressed_at(up, talcite::ui::Press::up, talcite::ui::Mouse::right);
    SAME(one.left()->marked().size(), std::size_t{3});

    // Ctrl with the left button takes b.txt out again.
    for (const talcite::ui::Press press : {talcite::ui::Press::down, talcite::ui::Press::up}) {
        talcite::ui::MouseEvent what{{5, a + 1}, press, talcite::ui::Mouse::left, talcite::ui::Mods{.ctrl = true}};

        (void)one.dispatch(what);
    }

    SAME(one.left()->marked().size(), std::size_t{2});
}

// The scrollbar of a panel stands on the frame's right side, as in Far Manager, while the list is
// longer than the panel: the track is the frame's line, beside the rows only, under the heading,
// with the thumb at its top while the list starts there. A click on the track below the thumb
// moves the view a page and leaves the cursor; a gesture there marks nothing, since the column is
// the side, not a row. A short list keeps the plain side, and so do the status line and the
// separator in both panels. The columns are as wide as without the bar.
TRIAL("Mouse: a long list has its scrollbar on the frame, a click on it moves the view, a short one has none") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-pasek-dlugi");
    const stdfs::path few = nooked("twa-pasek-krotki");

    for (int at = 10; at < 70; ++at) std::ofstream{base / ("f" + std::to_string(at) + ".txt")} << "x";

    const std::string longest = "a-" + std::string(56, 'n') + ".txt";

    std::ofstream{base / longest} << "x";
    std::ofstream{few / "a.txt"} << "x";

    twa::Settings settings{nooked("twa-pasek-ustawienia") / "settings.json"};
    twa::ui::Panels one{settings};

    one.skin(twa::skins::read("mono").get());
    one.unicode(true);

    one.visit(one.left(), base);
    one.visit(one.right(), few);

    OUGHT(stood(loop, *one.left(), base));
    OUGHT(stood(loop, *one.right(), few));

    talcite::Snapshot shown = one.render({{0, 0}, {80, 24}});

    twa::ui::Panel& left = *one.left();

    // Where a node stands on the screen: its area is in its parent's cells, and `local` turns the
    // screen's into its own.
    const auto placed = [](const talcite::ui::Node& node) {
        const talcite::ui::Spot at = node.local({0, 0});

        return talcite::ui::Area{{-at.x, -at.y}, node.area().size};
    };

    const talcite::ui::Area list = placed(*left.table());
    const talcite::ui::Area whole = placed(left);
    const int side = whole.at.x + whole.size.wide - 1;
    const int other = placed(*one.right()).at.x + one.right()->area().size.wide - 1;

    SAME(list.at.x + list.size.wide - 1, side);

    int thumbs = 0;

    for (int y = list.at.y; y < list.at.y + list.size.high; ++y) {
        const char32_t letter = shown.at({side, y}).letter;

        OUGHT(letter == U'█' || letter == U'│');

        if (letter == U'█') ++thumbs;

        SAME(shown.at({other, y}).letter, U'│');
    }

    // The heading does not scroll: the bar starts under it, beside the first row, and the side
    // beside the heading is the frame's line.
    OUGHT(thumbs > 0);
    SAME(shown.at({side, list.at.y}).letter, U'│');
    SAME(shown.at({side, list.at.y + 1}).letter, U'█');

    // Below the list: the separator's joint and the status line's side, which a name longer than
    // the line does not reach.
    left.table()->which(1);
    shown = one.render({{0, 0}, {80, 24}});

    OUGHT(read(shown, list.at.y + list.size.high + 1).find("a-nnn") != std::string::npos);
    SAME(shown.at({side, list.at.y + list.size.high}).letter, U'┤');
    SAME(shown.at({side, list.at.y + list.size.high + 1}).letter, U'│');
    SAME(shown.at({other, list.at.y + list.size.high + 1}).letter, U'│');

    // In a skin whose lines are dotted the track is dotted too: it is the frame's own line.
    shipped("sand");
    one.skin(twa::skins::read("sand").get());
    shown = one.render({{0, 0}, {80, 24}});

    const char32_t line = shown.at({side, list.at.y + list.size.high + 1}).letter;

    SAME(line, U'┆');

    for (int y = list.at.y; y < list.at.y + list.size.high; ++y) {
        const char32_t letter = shown.at({side, y}).letter;

        OUGHT(letter == U'█' || letter == line);
    }

    one.skin(twa::skins::read("mono").get());

    // The track below the thumb: a page further, the cursor where it was.
    const int low = list.at.y + list.size.high - 1;
    const std::optional<std::size_t> cursor = left.table()->which();

    SAME(left.table()->first(), std::size_t{0});

    clicked(one, {side, low});

    OUGHT(left.table()->first() > 0);
    OUGHT(left.table()->which() == cursor);

    // A gesture on the side marks nothing: the press is the bar's.
    for (const talcite::ui::Press press : {talcite::ui::Press::down, talcite::ui::Press::up}) {
        talcite::ui::MouseEvent what{{side, low}, press, talcite::ui::Mouse::left, talcite::ui::Mods{.ctrl = true}};

        (void)one.dispatch(what);
    }

    for (const talcite::ui::Press press : {talcite::ui::Press::down, talcite::ui::Press::up}) {
        talcite::ui::MouseEvent what{{side, low}, press, talcite::ui::Mouse::right};

        (void)one.dispatch(what);
    }

    OUGHT(left.marked().empty());

    // Without the bar the columns are as wide: every row reads the same up to the side.
    const talcite::Snapshot barred = one.render({{0, 0}, {80, 24}});

    left.scrollbar(false);

    const talcite::Snapshot plain = one.render({{0, 0}, {80, 24}});

    for (int y = list.at.y; y < list.at.y + list.size.high; ++y)
        for (int x = whole.at.x; x < side; ++x) SAME(plain.at({x, y}).letter, barred.at({x, y}).letter);

    SAME(plain.at({side, list.at.y}).letter, U'│');

    // Options → Panel switches it, in both panels.
    left.scrollbar(true);

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    OUGHT(wanted != nullptr);

    if (wanted == nullptr) return;

    wanted->pick();

    OUGHT(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    settings.set("panel", "scrollbar", false);
    window->revert();

    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(one.dispatch(ok));
    OUGHT(awaited(loop, [&left] { return !left.scrollbar(); }));
    OUGHT(!one.right()->scrollbar());
}

TRIAL("Mouse: a double click in a panel opens the clicked row") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-dwuklik");

    stdfs::create_directories(base / "kat");
    std::ofstream{base / "kat" / "plik.txt"} << "x";
    std::ofstream{base / "inny.txt"} << "x";

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    talcite::Snapshot shown = one.render({{0, 0}, {80, 24}});

    // The column header: nothing.
    const int head = line_of(shown, "Name");

    OUGHT(head > 0);

    doubled(one, {5, head});
    settled(loop);

    SAME(one.left()->where(), base);

    const int folder = line_of(shown, "/kat");

    OUGHT(folder > 0);

    // A double click with the right button is not Enter.
    talcite::ui::DoubleClickEvent right{{5, folder}, talcite::ui::Mouse::right};

    (void)one.dispatch(right);
    settled(loop);

    SAME(one.left()->where(), base);

    doubled(one, {5, folder});

    OUGHT(stood(loop, *one.left(), base / "kat"));

    shown = one.render({{0, 0}, {80, 24}});

    const int up = line_of(shown, "..");

    OUGHT(up > 0);

    doubled(one, {5, up});

    OUGHT(stood(loop, *one.left(), base));

    // Two clicks far apart in time are two clicks, not a double click.
    shown = one.render({{0, 0}, {80, 24}});

    const int again = line_of(shown, "/kat");

    talcite::ui::MouseEvent first_down{{5, again}, talcite::ui::Press::down, talcite::ui::Mouse::left};
    talcite::ui::MouseEvent first_up{{5, again}, talcite::ui::Press::up, talcite::ui::Mouse::left};
    talcite::ui::MouseEvent late_down{{5, again}, talcite::ui::Press::down, talcite::ui::Mouse::left, {},
                                      std::chrono::steady_clock::now() + std::chrono::seconds{5}};
    talcite::ui::MouseEvent late_up{{5, again}, talcite::ui::Press::up, talcite::ui::Mouse::left, {},
                                    std::chrono::steady_clock::now() + std::chrono::seconds{5}};

    (void)one.dispatch(first_down);
    (void)one.dispatch(first_up);
    (void)one.dispatch(late_down);
    (void)one.dispatch(late_up);

    settled(loop);

    SAME(one.left()->where(), base);
}

// A double click in "This computer" enters the place, like Enter.
TRIAL("Mouse: a double click in This computer enters the place") {
    talcite::Loop loop;

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.arrive(one.left(), {});

    OUGHT(awaited(loop, [&one] { return one.left()->computer() && !one.left()->places().empty(); }));

    const talcite::Snapshot shown = one.render({{0, 0}, {80, 24}});

    // The first place row: right below the header.
    const int head = line_of(shown, "Name");

    OUGHT(head > 0);

    doubled(one, {5, head + 1});

    OUGHT(awaited(loop, [&one] { return !one.left()->computer() && !one.left()->where().empty(); }));
}

// [✕] stands at the right end of the help's top frame, just before the corner (the glyph comes from
// the skin; in a test without a skin it is the fallback). A click on it closes help; a click next to
// it does not.
TRIAL("Mouse: [✕] on the frame closes help") {
    twa::Settings settings;
    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    OUGHT(one.dispatch(open));
    OUGHT(one.modals()->current() != nullptr);

    const talcite::Snapshot shown = one.render({{0, 0}, {80, 24}});

    int x = -1;
    int y = -1;

    for (int row = 0; row < 24 && y < 0; ++row)
        for (int at = 0; at + 2 < 80; ++at)
            if (shown.at({at, row}).letter == U'[' && shown.at({at + 2, row}).letter == U']' &&
                shown.at({at + 3, row}).letter == U'╗') {
                x = at;
                y = row;

                break;
            }

    OUGHT(x > 0 && y >= 0);

    if (x < 0) return;

    // A click on the frame next to the glyph does nothing.
    clicked(one, {x - 2, y});

    OUGHT(one.modals()->current() != nullptr);

    clicked(one, {x + 1, y});

    OUGHT(one.modals()->current() == nullptr);
}

// --- Column header -------------------------------------------------------------------------------

// A click on a column header sorts the panel clicked by that column, and the other panel and the
// default in the settings stay; a second click reverses it. The sorted column carries a direction mark before its title. A click on the header
// of a column without an order does nothing.
TRIAL("Mouse: a header click sorts, a second reverses, the direction mark is in the header") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-naglowek");

    std::ofstream{base / "a.txt"} << "xxxxxxxxx";
    std::ofstream{base / "b.txt"} << "x";

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    talcite::Snapshot shown = one.render({{0, 0}, {80, 24}});

    const int head = line_of(shown, "Name");

    OUGHT(head > 0);

    // The size column: where the header says "Size".
    const std::string line = read(shown, head);
    const std::size_t at = line.find("Size");

    OUGHT(at != std::string::npos);

    if (at == std::string::npos) return;

    const int x = talcite::measured(line.substr(0, at)).wide + 1;

    clicked(one, {x, head});
    settled(loop);

    OUGHT(one.left()->sort().order == twa::ui::Order::size);
    OUGHT(!one.left()->sort().reverse);
    OUGHT(one.right()->sort().order == twa::ui::Order::name);
    SAME(settings.get<std::string>("panel", "sort"), std::string{"name"});

    // The smaller first: b.txt before a.txt.
    shown = one.render({{0, 0}, {80, 24}});

    OUGHT(line_of(shown, "b.txt") < line_of(shown, "a.txt"));

    // The direction mark now stands before "Size", not before "Name".
    const std::string marked = read(shown, head);
    const std::size_t size_at = marked.find("Size");

    OUGHT(size_at != std::string::npos && size_at > 0 && marked[size_at - 1] != ' ');
    OUGHT(marked.find(" Name") != std::string::npos || marked.find("│Name") != std::string::npos);

    // A second click on the same column reverses the order.
    clicked(one, {x + 2, head});
    settled(loop);

    OUGHT(one.left()->sort().reverse);
    OUGHT(!one.right()->sort().reverse);
    OUGHT(!settings.get<bool>("panel", "reverse"));

    shown = one.render({{0, 0}, {80, 24}});

    OUGHT(line_of(shown, "a.txt") < line_of(shown, "b.txt"));

    // A click on the name header: by name, in the normal direction again.
    clicked(one, {3, head});
    settled(loop);

    OUGHT(one.left()->sort().order == twa::ui::Order::name);
    OUGHT(!one.left()->sort().reverse);
}

// On "This computer" the header does not sort: the order applies to files, not places.
TRIAL("Mouse: a header click in This computer does not sort") {
    talcite::Loop loop;

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.arrive(one.left(), {});

    OUGHT(awaited(loop, [&one] { return one.left()->computer() && !one.left()->places().empty(); }));

    const talcite::Snapshot shown = one.render({{0, 0}, {80, 24}});
    const int head = line_of(shown, "Name");

    OUGHT(head > 0);

    for (const int x : {3, 25, 32, 37}) clicked(one, {x, head});

    settled(loop);

    OUGHT(one.left()->sort().order == twa::ui::Order::name);
    SAME(settings.get<std::string>("panel", "sort"), std::string{"name"});
}

// The filter stands on the bottom edge of the panel while it applies: how many entries of how many
// pass, and the pattern; the name header stays as it is. A click on that edge opens the filter
// window of that panel, which sifts the panel as it is typed into and counts what passes; Esc
// brings the filter from before back. An empty pattern removes the filter, and the edge says
// nothing.
TRIAL("Filter: what it lets through on the bottom edge, and a click there opens its window") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-filtr-naglowek");

    std::ofstream{base / "a.mkv"} << "x";
    std::ofstream{base / "b.txt"} << "x";
    std::ofstream{base / "c.mp4"} << "x";

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    one.left()->filter(twa::ui::Filter{"*.mkv", true, false});

    talcite::Snapshot shown = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(shown, "1 of 3 · *.mkv"));
    OUGHT(!anywhere(shown, "[*.mkv]"));
    OUGHT(!anywhere(shown, "b.txt"));

    int edge = -1;

    for (int y = 0; y < shown.size().high && edge < 0; ++y)
        if (read(shown, y).find("1 of 3") != std::string::npos) edge = y;

    OUGHT(edge > 0);

    clicked(one, {20, edge});
    settled(loop);

    shown = one.render({{0, 0}, {80, 24}});

    OUGHT(one.modals()->current() != nullptr);
    OUGHT(anywhere(shown, "Matches 1 of 3"));

    // Typing sifts the panel at once: a second pattern lets the mp4 through.
    for (const char letter : std::string{";*.mp4"}) {
        talcite::ui::KeyEvent typed{talcite::ui::Key{static_cast<char32_t>(letter)}};

        OUGHT(one.dispatch(typed));
    }

    SAME(one.left()->filter().pattern, std::string{"*.mkv;*.mp4"});
    SAME(one.left()->tally(), (twa::ui::Tally{2, 3}));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Matches 2 of 3"));

    // Esc: the filter from before.
    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    OUGHT(one.dispatch(escape));
    OUGHT(one.modals()->current() == nullptr);
    SAME(one.left()->filter().pattern, std::string{"*.mkv"});
    SAME(one.left()->tally(), (twa::ui::Tally{1, 3}));

    one.left()->filter(twa::ui::Filter{});

    shown = one.render({{0, 0}, {80, 24}});

    OUGHT(!anywhere(shown, "of 3"));
    OUGHT(anywhere(shown, "b.txt"));

    // Without a filter a click on the edge opens nothing.
    clicked(one, {20, edge});
    settled(loop);

    OUGHT(one.modals()->current() == nullptr);
}
