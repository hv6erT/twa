#include "twa/panel.hpp"
#include "talcite/fs.hpp"
#include "twa/event.hpp"
#include "twa/help.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/sizes.hpp"
#include "twa/skins.hpp"

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/choice.hpp"
#include "talcite/clock.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/modal.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/menuseparator.hpp"
#include "talcite/loop.hpp"
#include "talcite/picture.hpp"
#include "talcite/pool.hpp"
#include "talcite/root.hpp"
#include "talcite/select.hpp"
#include "talcite/skin.hpp"
#include "talcite/tick.hpp"

#include "batch.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"

namespace {

namespace stdfs = std::filesystem;

// Whether a folder holds an entry spelled exactly so. Asking the disk for the path is not enough on
// Windows, which cuts spaces off the end of a path it is given: there "trzeci  " finds "trzeci".
bool spelled_in(const stdfs::path& folder, const stdfs::path& name) {
    std::error_code why;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{folder, why})
        if (one.path().filename() == name) return true;

    return false;
}

using talcite::Snapshot;
using talcite::fs::Entry;
using talcite::fs::Kind;

// An entry under /dom with the given name, kind, size and modification time.
Entry made(const char* name, Kind kind, std::uintmax_t size = 0,
           std::chrono::sys_seconds written = {}) {
    Entry one;

    // The name goes through `from_string`: MSVC reads a `path` made from a bare `const char*` in the
    // ANSI code page, so "Abecadło" would come out as "AbecadĹ‚o".
    one.where = stdfs::path{"/dom"} / talcite::fs::from_string(name);
    one.kind = kind;
    one.size = size;
    one.modified = written;

    return one;
}

// A panel holding the entries, added to the root. At 40×10, row 0 is the frame, 1 the header, 2–6
// the entries, 7 the rule, 8 the status line and 9 the frame, as in Midnight Commander.
std::shared_ptr<twa::ui::Panel> shown(talcite::ui::Root& top, std::vector<Entry> given,
                                     const char* where = "/dom") {
    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{where});

    top.children().add(one);

    one->hold(stdfs::path{where}, std::move(given));

    return one;
}

// The moment that falls at the given time on this computer's clock. The panel shows local time, so
// the trial must not depend on the time zone it runs in.
std::chrono::sys_seconds dated(int year, unsigned month, unsigned day, int hour, int minute) {
    std::tm local{};

    local.tm_year = year - 1900;
    local.tm_mon = static_cast<int>(month) - 1;
    local.tm_mday = static_cast<int>(day);
    local.tm_hour = hour;
    local.tm_min = minute;
    local.tm_isdst = -1;

    return std::chrono::sys_seconds{std::chrono::seconds{std::mktime(&local)}};
}

}

TRIAL("Panel: folders before files, by name ignoring case, .. first") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("b.txt", Kind::file), made("A.txt", Kind::file),
                                 made("zz", Kind::folder), made("Aa", Kind::folder)});

    const std::vector<Entry>& held = one->entries();

    SAME(held.size(), std::size_t{5});
    SAME(talcite::fs::to_string(held[0].where), std::string{"/"});
    SAME(talcite::fs::to_string(held[1].where.filename()), std::string{"Aa"});
    SAME(talcite::fs::to_string(held[2].where.filename()), std::string{"zz"});
    SAME(talcite::fs::to_string(held[3].where.filename()), std::string{"A.txt"});
    SAME(talcite::fs::to_string(held[4].where.filename()), std::string{"b.txt"});
}

// `..` stands in every folder, the root included, where it leads to This computer (the empty path),
// as in Explorer, so that one can get from C:\ to D:\.
TRIAL("Panel: in the root .. leads to This computer") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("x", Kind::file)}, "/");

    SAME(one->entries().size(), std::size_t{2});
    OUGHT(one->entries()[0].where.empty());
    SAME(talcite::fs::to_string(one->entries()[1].where.filename()), std::string{"x"});
}

TRIAL("Panel: rows as in MC, a slash before a folder, UP--DIR and SUB-DIR") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("obraz", Kind::folder), made("plik.txt", Kind::file, 1234,
                                                                   dated(2020, 6, 7, 8, 9))});

    const Snapshot view = top.render({{0, 0}, {40, 10}});

    const std::string first = read(view, 2);
    const std::string second = read(view, 3);
    const std::string third = read(view, 4);

    OUGHT(first.starts_with("│.."));
    OUGHT(first.find("UP--DIR") != std::string::npos);
    OUGHT(second.starts_with("│/obraz"));
    OUGHT(second.find("SUB-DIR") != std::string::npos);
    OUGHT(third.starts_with("│plik.txt"));
    OUGHT(third.find("1234") != std::string::npos);
    OUGHT(third.find("Jun  7  2020") != std::string::npos);

    // The size and the time are right-aligned in fixed-width columns, as in Midnight Commander: the
    // number sits against the time and the time against the frame, not against the name.
    OUGHT(third.find("   1234 Jun  7  2020│") != std::string::npos);
}

// The dictionary of columns for the options window: all nine, in table order, so the window does not
// keep its own copy. The lens state comes last in the dictionary, although on a shelf it is first by
// default.
TRIAL("Panel: columns is the dictionary of every column the panel knows") {
    SAME(twa::ui::Panel::columns(), (std::vector<std::string>{"name", "size", "written", "title", "year", "genre",
                                                              "runtime", "rated", "state"}));
}

TRIAL("Panel: the size fits in seven cells, bytes, then K, M, G") {
    talcite::ui::Root top;

    const auto one =
        shown(top, {made("a", Kind::file, 9999999), made("b", Kind::file, 12345678),
                    made("c", Kind::file, 123456789012ULL)});

    const Snapshot view = top.render({{0, 0}, {40, 10}});

    OUGHT(read(view, 3).find("9999999") != std::string::npos);
    OUGHT(read(view, 4).find("12056K") != std::string::npos);
    OUGHT(read(view, 5).find("117737M") != std::string::npos);
}

TRIAL("Panel: a time in the current year shows the hour, an older one the year") {
    talcite::ui::Root top;

    const std::chrono::year_month_day today{
        std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now())};

    const int year = static_cast<int>(today.year());

    const auto one = shown(top, {made("a", Kind::file, 1, dated(year, 1, 5, 3, 4)),
                                 made("b", Kind::file, 1, dated(year - 3, 12, 31, 23, 59))});

    const Snapshot view = top.render({{0, 0}, {40, 10}});

    OUGHT(read(view, 3).find("Jan  5 03:04") != std::string::npos);
    OUGHT(read(view, 4).find("Dec 31  " + std::to_string(year - 3)) != std::string::npos);
}

#ifndef _WIN32

// Time in the panel and in the history window is local, with the offset of that moment: 8:09 UTC is
// 10:09 in Warsaw in June (summer time) and 9:09 in January. The zone is given as a POSIX rule, without
// zone files, so the trial does not depend on what is installed.
TRIAL("Panel: a file time in local time, with the summer time of that moment") {
    const char* was = std::getenv("TZ");
    const std::string kept = was != nullptr ? was : "";

    ::setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    ::tzset();

    const int year = static_cast<int>(
        std::chrono::year_month_day{std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now())}.year());

    const auto at = [](int whole, unsigned month, unsigned day, int hour, int minute) {
        return std::chrono::sys_days{std::chrono::year_month_day{std::chrono::year{whole}, std::chrono::month{month},
                                                                 std::chrono::day{day}}} +
               std::chrono::hours{hour} + std::chrono::minutes{minute};
    };

    talcite::ui::Root top;

    const auto one = shown(top, {made("a", Kind::file, 1, at(year, 6, 7, 8, 9)),
                                 made("b", Kind::file, 1, at(year, 1, 5, 8, 9)),
                                 made("c", Kind::file, 1, at(year - 1, 12, 31, 23, 30))});

    const Snapshot view = top.render({{0, 0}, {40, 10}});

    const std::string summer = read(view, 3);
    const std::string winter = read(view, 4);
    const std::string night = read(view, 5);

    if (was != nullptr) ::setenv("TZ", kept.c_str(), 1);
    else ::unsetenv("TZ");

    ::tzset();

    OUGHT(summer.find("Jun  7 10:09") != std::string::npos);
    OUGHT(winter.find("Jan  5 09:09") != std::string::npos);
    OUGHT(night.find("Jan  1 00:30") != std::string::npos);
}

#endif

TRIAL("Panel: executable and stale link come before the extension, as in MC") {
    talcite::ui::Root top;

    talcite::Style red;

    red.foreground.transparent = false;
    red.foreground.red = 255;

    talcite::Style green;

    green.foreground.transparent = false;
    green.foreground.green = 255;

    top.skin(talcite::ui::Skin{{{"twa.file.executable", red}, {"twa.file.stalelink", green}}});

    Entry program = made("skrypt.sh", Kind::file);

    program.attributes.executable = true;

    Entry hanging = made("wiszace", Kind::link);

    hanging.attributes.stale = true;

    const auto one = shown(top, {program, hanging}, "/");

    const Snapshot view = top.render({{0, 0}, {40, 10}});

    // skrypt.sh has a source-code extension, but the executable bit comes before the extension. The
    // first row is `..`.
    SAME(view.at({1, 3}).style.foreground, red.foreground);
    SAME(view.at({1, 4}).style.foreground, green.foreground);
}

TRIAL("Panel: the name role by kind and by extension") {
    talcite::ui::Root top;

    talcite::Style red;

    red.foreground.transparent = false;
    red.foreground.red = 255;

    talcite::Style green;

    green.foreground.transparent = false;
    green.foreground.green = 255;

    talcite::Style blue;

    blue.foreground.transparent = false;
    blue.foreground.blue = 255;

    top.skin(talcite::ui::Skin{
        {{"twa.file.directory", red}, {"twa.file.archive", green}, {"twa.file.symlink", blue}}});

    const auto one = shown(top, {made("kat", Kind::folder), made("paczka.TAR", Kind::file),
                                 made("skrot", Kind::link), made("zwykly.xyz", Kind::file)},
                           "/");

    const Snapshot view = top.render({{0, 0}, {40, 10}});

    // The order: `..`, the folder, then the files by name, paczka.TAR before skrot before
    // zwykly.xyz.
    SAME(view.at({1, 3}).style.foreground, red.foreground);
    SAME(view.at({1, 4}).style.foreground, green.foreground);
    SAME(view.at({1, 5}).style.foreground, blue.foreground);
    OUGHT(view.at({1, 6}).style.foreground.transparent);
}

// An entry waiting in the queue of file operations is dimmed: its row takes the skin's queued
// role over the color of its type. The panel counts the jobs the entry waits in, so it stays dimmed
// until the last of them takes it. Marking a waiting entry, with Insert as with the mouse, does not
// toggle it but takes it out of the queue: the mark goes and the panel says so to the screen.
TRIAL("Panel: an entry waiting in the queue is dimmed, and marking it withdraws it") {
    talcite::ui::Root top;

    talcite::Style red;

    red.foreground.transparent = false;
    red.foreground.red = 255;

    talcite::Style gray;

    gray.foreground.transparent = false;
    gray.foreground.red = 128;
    gray.foreground.green = 128;
    gray.foreground.blue = 128;

    top.skin(talcite::ui::Skin{{{"twa.file.directory", red}, {"twa.file.queued", gray}}});

    const auto one = shown(top, {made("kat", Kind::folder), made("plik", Kind::file)});
    const stdfs::path folder = stdfs::path{"/dom"} / "kat";
    const stdfs::path file = stdfs::path{"/dom"} / "plik";

    // The row where the name stands.
    const auto line_of = [&top](const std::string& name) {
        const Snapshot view = top.render({{0, 0}, {40, 10}});

        for (int y = 0; y < view.size().high; ++y)
            if (read(view, y).find(name) != std::string::npos) return y;

        return -1;
    };

    const auto color_of = [&top, &line_of](const std::string& name) {
        const int y = line_of(name);

        return top.render({{0, 0}, {40, 10}}).at({2, y}).style.foreground;
    };

    OUGHT(line_of("plik") > 0);
    OUGHT(color_of("plik").transparent);
    SAME(color_of("kat"), red.foreground);

    one->queued(folder, true);
    one->queued(folder, true);

    OUGHT(one->queued(folder));
    SAME(color_of("kat"), gray.foreground);

    one->queued(folder, false);

    SAME(color_of("kat"), gray.foreground);

    one->queued(folder, false);

    OUGHT(!one->queued(folder));
    SAME(color_of("kat"), red.foreground);

    // A mark, then the entry waits: marking it again takes it out of the queue.
    std::vector<stdfs::path> withdrawn;

    const talcite::ui::Hook heard = one->on<twa::ui::WithdrawEvent>([&withdrawn](twa::ui::WithdrawEvent& what) {
        withdrawn.push_back(what.where());

        return true;
    });

    one->table()->which(2);
    one->flip();

    SAME(one->marked().size(), std::size_t{1});

    one->queued(file, true);
    one->table()->which(2);
    one->flip();

    OUGHT(one->marked().empty());
    SAME(withdrawn, std::vector<stdfs::path>{file});
}

TRIAL("Panel: entry() is the current entry, pick() asks to enter a folder, not a file; Enter goes to the screen") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("kat", Kind::folder), made("plik", Kind::file)});

    std::vector<stdfs::path> asked;

    twa::ui::Panel* const at = one.get();

    const talcite::ui::Hook heard_pick = one->on<talcite::ui::PickEvent>([&asked, at](talcite::ui::PickEvent&) {
        asked.push_back(at->current()->where);

        return true;
    });

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();

    // Row 0 is `..`, which asks for the parent folder.
    OUGHT(one->current() != nullptr);
    SAME(talcite::fs::to_string(one->current()->where), std::string{"/"});

    // Enter is the screen's key (opening, `Act::open`): the panel lets it go on, asking nothing.
    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(!top.dispatch(enter));
    OUGHT(asked.empty());

    one->pick();

    SAME(asked.size(), std::size_t{1});
    SAME(talcite::fs::to_string(asked[0]), std::string{"/"});

    one->table()->which(1);
    one->pick();

    SAME(asked.size(), std::size_t{2});
    SAME(talcite::fs::to_string(asked[1]), talcite::fs::to_string(stdfs::path{"/dom"} / "kat"));

    one->table()->which(2);
    one->pick();

    SAME(asked.size(), std::size_t{2});
}

TRIAL("Panel: the role follows the table focus, twa.panel without, twa.panel.focus with focus") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("plik", Kind::file)});

    SAME(one->role(), std::string{"twa.panel"});

    one->table()->focus();

    SAME(one->role(), std::string{"twa.panel.focus"});

    one->table()->unfocus();

    SAME(one->role(), std::string{"twa.panel"});
}

// The active panel's title has its own color (reverse video in Midnight Commander), while the passive
// one's is plain.
TRIAL("Panel: the active panel title takes twa.panel.focus.title, the passive one twa.panel.title") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("plik", Kind::file)});

    talcite::Style still{};
    talcite::Style lit{};

    still.foreground = talcite::Color{false, 10, 20, 30};
    lit.foreground = talcite::Color{false, 40, 50, 60};

    top.skin(talcite::ui::Skin{{{"twa.panel.title", still}, {"twa.panel.focus.title", lit}}});

    // The title /dom stands somewhere in the middle of the top edge. The cell with the slash is looked
    // up, because the edge is made of multibyte characters and a position in the string is not a
    // column number.
    const Snapshot first = top.render({{0, 0}, {40, 10}});

    int x = 0;

    while (x < 40 && first.at({x, 0}).letter != U'/') ++x;

    OUGHT(x > 0 && x < 40);
    SAME(top.render({{0, 0}, {40, 10}}).at({x, 0}).style.foreground.red, static_cast<std::uint8_t>(10));

    one->table()->focus();

    SAME(top.render({{0, 0}, {40, 10}}).at({x, 0}).style.foreground.red, static_cast<std::uint8_t>(40));
}

// The status line of Midnight Commander: above the bottom edge, below a rule with junctions, not in
// the edge.
TRIAL("Panel: the status line below the rule shows the current entry, UP--DIR, /folder, file, -> target") {
    talcite::ui::Root top;

    Entry link = made("skrot", Kind::link);

    link.target = stdfs::path{"/gdzie/indziej"};

    const auto one = shown(top, {made("kat", Kind::folder), made("plik", Kind::file), link});

    Snapshot view = top.render({{0, 0}, {40, 10}});

    SAME(read(view, 7), std::string{"├──────────────────────────────────────┤"});
    SAME(read(view, 8), std::string{"│UP--DIR                               │"});
    SAME(read(view, 9), std::string{"└──────────────────────────────────────┘"});

    one->table()->which(1);

    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│/kat                                  │"});

    one->table()->which(2);

    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│plik                                  │"});

    one->table()->which(3);

    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│-> /gdzie/indziej                     │"});

    // New content puts the cursor on the first row. The status line has to follow the content, not
    // the movement, because the table reports no movement here.
    one->hold("/", {made("inny", Kind::file)});

    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│UP--DIR                               │"});

    // Without rows there is nothing to show, but the status line stays, as in Midnight Commander. Only
    // This computer without places has no rows, since a folder always has `..`.
    one->hold(std::vector<twa::Place>{});

    view = top.render({{0, 0}, {40, 10}});

    SAME(read(view, 7), std::string{"├──────────────────────────────────────┤"});
    SAME(read(view, 8), std::string{"│                                      │"});
}

// The shelf item under the cursor: matched by the entry's path, nothing for `..` and for an entry the
// shelf does not recognize. It survives filtering, because matching goes by path, not by row number.
// The status line then says what the item is instead of repeating the name.
TRIAL("Panel: item() is the item under the cursor, and the status line says what it is") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    top.children().add(one);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Heat";
    film.card.identity.years.from = 1995;
    film.path = stdfs::path{"/dom"} / "Heat (1995)";

    twa::shelf::Item show;

    show.card.identity.kind = twa::shelf::Kind::series;
    show.card.identity.title = "Show";
    show.card.identity.years = {2001, 2004};
    show.path = stdfs::path{"/dom"} / "Show (2001-2004)";

    twa::shelf::Item part;

    part.card.identity.kind = twa::shelf::Kind::episode;
    part.card.identity.number = 5;
    part.card.identity.parent = std::make_shared<const twa::shelf::Identity>(show.card.identity);
    part.path = stdfs::path{"/dom"} / "Show S01E05.mkv";

    twa::shelf::Item specials;

    specials.card.identity.kind = twa::shelf::Kind::season;
    specials.card.identity.number = 0;
    specials.card.identity.parent = std::make_shared<const twa::shelf::Identity>(show.card.identity);
    specials.path = stdfs::path{"/dom"} / "Specials";

    one->hold(stdfs::path{"/dom"},
              {made("Heat (1995)", Kind::folder), made("Show (2001-2004)", Kind::folder),
               made("Show S01E05.mkv", Kind::file), made("notes.txt", Kind::file), made("Specials", Kind::folder)},
              std::vector<twa::shelf::Item>{film, show, part, specials});

    SAME(one->items().size(), std::size_t{4});

    OUGHT(one->item() == nullptr);
    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│UP--DIR                               │"});

    one->table()->which(1);

    OUGHT(one->item() != nullptr);
    SAME(one->item()->card.identity.title, std::string{"Heat"});
    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│Movie · 1995                          │"});

    one->table()->which(2);

    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│Series · 2001-2004                    │"});

    // Season zero is shown as a word, not "Season 0" (folders come before files, so Specials is
    // third).
    one->table()->which(3);

    OUGHT(one->item() != nullptr);
    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│Specials                              │"});

    one->table()->which(4);

    OUGHT(one->item() == nullptr);
    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│notes.txt                             │"});

    one->table()->which(5);

    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│Episode 5                             │"});

    one->filter({"Show*", false, false});
    one->table()->which(1);

    OUGHT(one->item() != nullptr);
    SAME(one->item()->card.identity.kind, twa::shelf::Kind::series);

    one->hold(stdfs::path{"/dom"}, {made("Heat (1995)", Kind::folder)});

    OUGHT(one->items().empty());

    one->table()->which(1);

    OUGHT(one->item() == nullptr);

    // An episode under a season is shown by its code, as in the file name, and a file with two
    // episodes by a range.
    twa::shelf::Identity season;

    season.kind = twa::shelf::Kind::season;
    season.number = 1;
    season.parent = std::make_shared<const twa::shelf::Identity>(show.card.identity);

    twa::shelf::Item pilot;

    pilot.card.identity.kind = twa::shelf::Kind::episode;
    pilot.card.identity.number = 5;
    pilot.card.identity.parent = std::make_shared<const twa::shelf::Identity>(season);
    pilot.path = stdfs::path{"/dom"} / "Show S01E05.mkv";

    twa::shelf::Item twin = pilot;

    twin.card.identity.number = 6;
    twin.card.identity.through = 7;
    twin.path = stdfs::path{"/dom"} / "Show S01E06-E07.mkv";

    one->hold(stdfs::path{"/dom"}, {made("Show S01E05.mkv", Kind::file), made("Show S01E06-E07.mkv", Kind::file)},
              std::vector<twa::shelf::Item>{pilot, twin});

    one->table()->which(1);

    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│Episode S01E05                        │"});

    one->table()->which(2);

    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│Episode S01E06-E07                    │"});
}

// Items as an optional: nothing means "not a shelf", an empty vector means a shelf without recognized
// items. On a shelf, `only` keeps just the entries with an item, and `..`; outside a shelf it changes
// nothing. On an empty shelf there is nothing to hide, yet everything disappears, because that is
// what the switch says. The cursor and the selection survive the filtering by name, as with a
// filter.
TRIAL("Panel: shelved tells of a shelf, and only keeps just the recognized items on it") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    top.children().add(one);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Heat";
    film.card.identity.years.from = 1995;
    film.path = stdfs::path{"/dom"} / "Heat (1995)";

    const std::vector<talcite::fs::Entry> entries{made("Heat (1995)", Kind::folder), made("notes.txt", Kind::file),
                                                  made("poster.jpg", Kind::file)};

    one->hold(stdfs::path{"/dom"}, entries);

    OUGHT(!one->shelved());
    OUGHT(!one->only());
    SAME(one->entries().size(), std::size_t{4});

    one->only(true);

    OUGHT(one->only());
    SAME(one->entries().size(), std::size_t{4});

    one->hold(stdfs::path{"/dom"}, entries, std::vector<twa::shelf::Item>{film});

    OUGHT(one->shelved());
    SAME(one->entries().size(), std::size_t{2});
    SAME(one->entries()[0].where, stdfs::path{"/dom"}.parent_path());
    SAME(talcite::fs::to_string(one->entries()[1].where.filename()), std::string{"Heat (1995)"});

    one->table()->which(1);

    OUGHT(one->item() != nullptr);

    one->only(false);

    SAME(one->entries().size(), std::size_t{4});
    OUGHT(one->item() != nullptr);
    SAME(one->item()->card.identity.title, std::string{"Heat"});

    one->only(true);

    SAME(one->entries().size(), std::size_t{2});

    one->hold(stdfs::path{"/dom"}, entries, std::vector<twa::shelf::Item>{});

    OUGHT(one->shelved());
    SAME(one->entries().size(), std::size_t{1});

    one->hold(stdfs::path{"/dom"}, entries);

    OUGHT(!one->shelved());
    SAME(one->entries().size(), std::size_t{4});
}

// A container's weight arrives after the scan: until then the item's folder shows the folder caption
// in the size column, then its weight, like a folder in Midnight Commander after Ctrl+Space. A weight
// for a path the panel does not know (from an earlier visit) changes nothing. On a shelf the columns
// come from `shelf.columns`, which has no size by default, so the trial adds it.
TRIAL("Panel: a container weight goes into the size column when it arrives") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    one->columns({}, {"name", "size"});

    top.children().add(one);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Heat";
    film.path = stdfs::path{"/dom"} / "Heat (1995)";

    one->hold(stdfs::path{"/dom"}, {made("Heat (1995)", Kind::folder)}, std::vector<twa::shelf::Item>{film});

    OUGHT(read(top.render({{0, 0}, {40, 10}}), 3).find("SUB-DIR") != std::string::npos);

    one->weighed(stdfs::path{"/dom"} / "Alien (1979)", 777);

    OUGHT(read(top.render({{0, 0}, {40, 10}}), 3).find("SUB-DIR") != std::string::npos);
    OUGHT(!one->items().front().size);

    one->weighed(stdfs::path{"/dom"} / "Heat (1995)", 12345);

    const std::string shown = read(top.render({{0, 0}, {40, 10}}), 3);

    OUGHT(shown.find("SUB-DIR") == std::string::npos);
    OUGHT(shown.find("  12345│") != std::string::npos);
    SAME(one->items().front().size.value_or(0), std::uintmax_t{12345});
}

// Columns from the settings: `panel.columns` outside a shelf, `shelf.columns` on a shelf, with the
// title and year from the card and blanks for an entry without an item. An unknown name is dropped,
// and an empty list gives the three columns of Midnight Commander. The screen hands the lists to the
// panel (`columns`), and new ones apply at once: the panel refilters without reading the folder.
TRIAL("Panel: columns from the settings, from the card on a shelf, unknown ones dropped, empty gives the defaults") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    // The built-in lists: the panel does not know the settings, the screen hands them over.
    one->columns({"name", "size", "written"}, {"name", "title", "year"});

    top.children().add(one);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Gorączka";
    film.card.identity.years.from = 1995;
    film.path = stdfs::path{"/dom"} / "Heat (1995)";
    film.card.description.set(twa::shelf::Trait::genre, twa::shelf::Value{std::vector<std::string>{"Crime", "Drama"}});
    film.card.description.set(twa::shelf::Trait::runtime, twa::shelf::Value{std::chrono::minutes{170}});
    film.card.description.set(twa::shelf::Trait::rated, twa::shelf::Value{std::string{"R"}});

    twa::shelf::Item show;

    show.card.identity.kind = twa::shelf::Kind::series;
    show.card.identity.title = "Show";
    show.card.identity.years = {2001, 2004};
    show.path = stdfs::path{"/dom"} / "Show (2001-2004)";

    const std::vector<talcite::fs::Entry> entries{made("Heat (1995)", Kind::folder, 0, dated(2020, 6, 7, 8, 9)),
                                                  made("Show (2001-2004)", Kind::folder),
                                                  made("notes.txt", Kind::file, 1234)};

    one->hold(stdfs::path{"/dom"}, entries);

    Snapshot view = top.render({{0, 0}, {60, 10}});

    OUGHT(read(view, 1).find("Name") != std::string::npos);
    OUGHT(read(view, 1).find("Size") != std::string::npos);
    OUGHT(read(view, 1).find("Modify time") != std::string::npos);
    OUGHT(read(view, 1).find("Title") == std::string::npos);

    one->hold(stdfs::path{"/dom"}, entries, std::vector<twa::shelf::Item>{film, show});

    view = top.render({{0, 0}, {60, 10}});

    OUGHT(read(view, 1).find("Name") != std::string::npos);
    OUGHT(read(view, 1).find("Title") != std::string::npos);
    OUGHT(read(view, 1).find("Year") != std::string::npos);
    OUGHT(read(view, 1).find("Size") == std::string::npos);
    OUGHT(read(view, 3).starts_with("│/Heat (1995)"));
    OUGHT(read(view, 3).find("Gorączka") != std::string::npos);
    OUGHT(read(view, 3).find("1995") != std::string::npos);
    OUGHT(read(view, 4).find("Show") != std::string::npos);
    OUGHT(read(view, 4).find("2001-2004") != std::string::npos);
    OUGHT(read(view, 5).starts_with("│notes.txt"));
    OUGHT(read(view, 5).find("notes.txt") == read(view, 5).rfind("notes.txt"));
    SAME(read(view, 5), std::string{"│notes.txt                                                 │"});

    // A running series has an open range, shown in the column as in the card field: 2001-.
    show.card.identity.years = {2001, std::nullopt};

    one->hold(stdfs::path{"/dom"}, entries, std::vector<twa::shelf::Item>{film, show});

    view = top.render({{0, 0}, {60, 10}});

    OUGHT(read(view, 4).ends_with(" 2001-│"));
    OUGHT(read(view, 3).ends_with(" 1995│"));

    show.card.identity.years = {2001, 2004};

    one->columns({"name", "size", "written"}, {"name", "genre", "runtime", "rated", "nonsense"});

    view = top.render({{0, 0}, {60, 10}});

    OUGHT(read(view, 1).find("Genre") != std::string::npos);
    OUGHT(read(view, 1).find("Min") != std::string::npos);
    OUGHT(read(view, 1).find("Rated") != std::string::npos);
    OUGHT(read(view, 1).find("Title") == std::string::npos);
    OUGHT(read(view, 3).find("Crime, Drama") != std::string::npos);
    OUGHT(read(view, 3).find("170") != std::string::npos);
    OUGHT(read(view, 3).find(" R ") != std::string::npos);

    one->columns({"name", "size", "written"}, {"nonsense"});

    view = top.render({{0, 0}, {60, 10}});

    OUGHT(read(view, 1).find("Size") != std::string::npos);
    OUGHT(read(view, 1).find("Modify time") != std::string::npos);

    one->hold(stdfs::path{"/dom"}, entries);
    one->columns({"name", "year"}, {"nonsense"});

    view = top.render({{0, 0}, {60, 10}});

    OUGHT(read(view, 1).find("Year") != std::string::npos);
    OUGHT(read(view, 1).find("Size") == std::string::npos);
}

// The memory of the library gives a row its title, year and turning mark at once, before the
// scan; the status line says what it is, and with only items shown the row stays. The item, when it
// comes, takes over, and the rows go back to the memory in what `recalled` gives: each entry with
// an identity, its stamp and the identity it shows.
TRIAL("Panel: a row shows what the memory of the library says until its item comes") {
    talcite::ui::Root top;

    top.skin(twa::skins::read("mono").get());
    top.unicode(true);

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    one->columns({"name", "size", "written"}, {"state", "name", "title", "year"});

    top.children().add(one);

    twa::shelf::Identity remembered;

    remembered.kind = twa::shelf::Kind::movie;
    remembered.title = "Gorączka";
    remembered.years.from = 1995;

    const std::vector<talcite::fs::Entry> entries{made("Heat (1995)", Kind::folder, 0, dated(2020, 6, 7, 8, 9)),
                                                  made("notes.txt", Kind::file, 1234)};

    one->hold(stdfs::path{"/dom"}, entries, std::vector<twa::shelf::Item>{},
              std::map<stdfs::path, twa::shelf::Identity>{{talcite::fs::from_string("Heat (1995)"), remembered}});
    one->lensed();

    Snapshot view = top.render({{0, 0}, {60, 10}});

    OUGHT(read(view, 3).find("Gorączka") != std::string::npos);
    OUGHT(read(view, 3).find("1995") != std::string::npos);
    OUGHT(read(view, 3).find(talcite::utf8::encode(one->sign("twa.state.pending.0"))) != std::string::npos);
    OUGHT(read(view, 4).find(talcite::utf8::encode(one->sign("twa.state.pending.0"))) == std::string::npos);
    OUGHT(one->item() == nullptr);
    OUGHT(one->remembered(stdfs::path{"/dom"} / "Heat (1995)") != nullptr);
    OUGHT(one->remembered(stdfs::path{"/dom"} / "notes.txt") == nullptr);

    one->table()->which(1);

    view = top.render({{0, 0}, {60, 10}});

    SAME(read(view, 8), std::string{"│Movie · 1995                                              │"});

    one->only(true);

    SAME(one->entries().size(), std::size_t{2});

    one->only(false);

    // Before its item comes, the row goes back to the memory with what the memory gave it.
    SAME(one->recalled().size(), std::size_t{1});
    SAME(one->recalled()[0].identity.title, std::string{"Gorączka"});

    // An item from before a refresh is replaced by the one the scan brings for the same path.
    twa::shelf::Item film;

    film.card.identity = remembered;
    film.card.identity.title = "Stary";
    film.path = stdfs::path{"/dom"} / "Heat (1995)";

    one->shelved({film});

    film.card.identity.title = "Heat";

    one->shelved({film});

    SAME(one->items().size(), std::size_t{1});

    view = top.render({{0, 0}, {60, 10}});

    OUGHT(read(view, 3).find("Heat ") != std::string::npos);
    OUGHT(read(view, 3).find("Gorączka") == std::string::npos);

    const std::vector<twa::shelf::Recalled> rows = one->recalled();

    SAME(rows.size(), std::size_t{1});
    SAME(rows[0].name, std::string{"Heat (1995)"});
    SAME(rows[0].modified, dated(2020, 6, 7, 8, 9));
    SAME(rows[0].identity.title, std::string{"Heat"});
}

// Under Files only, a portion of the scan shows its rows at once, and the next portions within a
// quarter of a second, not with every portion: the sift is paced (`Panel::shelved`), and the end of
// the scan (`shelve`) sifts whatever came last.
TRIAL("Panel: portions of the scan under Files only show in paced steps") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    one->columns({"name", "size", "written"}, {"state", "name", "title", "year"});

    top.children().add(one);

    const std::vector<Entry> entries{made("Alien (1979)", Kind::folder), made("Brazil (1985)", Kind::folder),
                                     made("Casablanca (1942)", Kind::folder)};

    one->hold(stdfs::path{"/dom"}, entries, std::vector<twa::shelf::Item>{}, {});
    one->only(true);

    const std::size_t bare = one->entries().size();

    const auto item = [](const char* name) {
        twa::shelf::Item made;

        made.card.identity.kind = twa::shelf::Kind::movie;
        made.card.identity.title = name;
        made.path = stdfs::path{"/dom"} / talcite::fs::from_string(name);

        return made;
    };

    one->shelved({item("Alien (1979)")});

    SAME(one->entries().size(), bare + 1);

    one->shelved({item("Brazil (1985)")});

    SAME(one->entries().size(), bare + 1);

    std::this_thread::sleep_for(std::chrono::milliseconds{300});

    one->shelved({item("Casablanca (1942)")});

    SAME(one->entries().size(), bare + 3);

    one->shelve({item("Alien (1979)"), item("Brazil (1985)")});

    SAME(one->entries().size(), bare + 2);
}

// The memory's titles sort the rows by title before the items come, as the items' titles do after.
TRIAL("Panel: an order by title takes the memory's titles while the items are on their way") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    top.children().add(one);

    twa::shelf::Identity first;

    first.kind = twa::shelf::Kind::movie;
    first.title = "Zabójczy widok";

    twa::shelf::Identity second = first;

    second.title = "Akademia Pana Kleksa";

    one->hold(stdfs::path{"/dom"}, {made("A View to a Kill (1985)", Kind::folder), made("Kleks (1984)", Kind::folder)},
              std::vector<twa::shelf::Item>{},
              std::map<stdfs::path, twa::shelf::Identity>{{talcite::fs::from_string("A View to a Kill (1985)"), first},
                                                          {talcite::fs::from_string("Kleks (1984)"), second}});

    one->sort(twa::ui::Sort{twa::ui::Order::title});

    SAME(one->entries()[1].where, stdfs::path{"/dom"} / "Kleks (1984)");
    SAME(one->entries()[2].where, stdfs::path{"/dom"} / "A View to a Kill (1985)");
}

// The scan takes the rows on the screen first, then the rows after them, then the rows before them
// nearest first, and the entries the table does not show last; of the entries still pending, and
// no more than it asks for.
TRIAL("Panel: ahead gives the rows on the screen first, then after, then before, then the hidden") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    top.children().add(one);

    std::vector<talcite::fs::Entry> entries;

    for (int at = 0; at < 30; ++at) entries.push_back(made(("e" + std::to_string(10 + at)).c_str(), Kind::folder));

    entries.push_back(made(".ukryty", Kind::folder));
    entries.back().attributes.hidden = true;

    one->hold(stdfs::path{"/dom"}, entries, std::vector<twa::shelf::Item>{});

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->first(11);

    std::map<stdfs::path, std::size_t> pending;

    for (std::size_t at = 0; at < entries.size(); ++at) pending.emplace(entries[at].where, at);

    const std::vector<stdfs::path> order = one->ahead(pending, 100);

    SAME(order.size(), std::size_t{31});
    SAME(order.front(), stdfs::path{"/dom"} / "e20");
    SAME(order[19], stdfs::path{"/dom"} / "e39");
    SAME(order[20], stdfs::path{"/dom"} / "e19");
    SAME(order[29], stdfs::path{"/dom"} / "e10");
    SAME(order[30], stdfs::path{"/dom"} / ".ukryty");

    for (int at = 20; at < 25; ++at) pending.erase(stdfs::path{"/dom"} / ("e" + std::to_string(at)));

    const std::vector<stdfs::path> next = one->ahead(pending, 3);

    SAME(next.size(), std::size_t{3});
    SAME(next.front(), stdfs::path{"/dom"} / "e25");
    SAME(next.back(), stdfs::path{"/dom"} / "e27");
}

// The rule above the status line is part of the frame and follows its role; the status line has its
// own.
TRIAL("Panel: the rule takes the panel role, the status line twa.panel.status") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("plik", Kind::file)});

    talcite::Style still{};
    talcite::Style lit{};
    talcite::Style said{};

    still.foreground = talcite::Color{false, 10, 20, 30};
    lit.foreground = talcite::Color{false, 40, 50, 60};
    said.foreground = talcite::Color{false, 70, 80, 90};

    top.skin(talcite::ui::Skin{
        {{"twa.panel", still}, {"twa.panel.focus", lit}, {"twa.panel.status", said}}});

    Snapshot view = top.render({{0, 0}, {40, 10}});

    SAME(view.at({5, 7}).style.foreground.red, static_cast<std::uint8_t>(10));
    SAME(view.at({1, 8}).style.foreground.red, static_cast<std::uint8_t>(70));

    one->table()->focus();

    view = top.render({{0, 0}, {40, 10}});

    SAME(view.at({5, 7}).style.foreground.red, static_cast<std::uint8_t>(40));
    SAME(view.at({1, 8}).style.foreground.red, static_cast<std::uint8_t>(70));
}

namespace {

// The names of the entries below `..`. Since `..` heads every folder, the root included, the first row
// is skipped; where `..` itself matters, the trial asks for it directly.
std::vector<std::string> names(const twa::ui::Panel& one) {
    std::vector<std::string> made;

    for (std::size_t at = one.where().empty() ? 0 : 1; at < one.entries().size(); ++at)
        made.push_back(talcite::fs::to_string(one.entries()[at].where.filename()));

    return made;
}

// A file of the given size, modified at noon on the given day of January 2024.
Entry sized(const char* name, std::uintmax_t size, int day = 1) {
    return made(name, Kind::file, size, dated(2024, 1, static_cast<unsigned>(day), 12, 0));
}

}

// Equal extensions go by name, which shows only when the input is in the opposite order, since the
// sort is stable and without this rule would leave them as they were. Extensions are compared without
// case unless `exact` is set: then .TXT comes before .txt.
TRIAL("Panel: equal extensions go by name, and extension case counts with exact") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("b.TXT", 1), sized("a.txt", 2), sized("c.md", 3)}, "/");

    twa::ui::Sort how;

    // By size first, so that equal extensions stand in an order other than by name; otherwise the
    // stable sort would hide a missing "then by name" rule.
    how.order = twa::ui::Order::size;
    one->sort(how);
    SAME(names(*one), (std::vector<std::string>{"b.TXT", "a.txt", "c.md"}));

    how.order = twa::ui::Order::extension;
    one->sort(how);
    SAME(names(*one), (std::vector<std::string>{"c.md", "a.txt", "b.TXT"}));

    how.exact = true;
    one->sort(how);
    SAME(names(*one), (std::vector<std::string>{"b.TXT", "c.md", "a.txt"}));
}

// The order of Midnight Commander: folders always before files, the key within each group, and
// `reverse` reverses only the key, not the split into folders and files.
TRIAL("Panel: sorting by keys, reversed, by case, executables first") {
    talcite::ui::Root top;

    Entry program = sized("run.sh", 5, 3);

    program.attributes.executable = true;

    const auto one = shown(top, {sized("b.txt", 30, 2), sized("a.md", 10, 4), program,
                                 sized("C.txt", 20, 1), made("kat", Kind::folder)},
                           "/");

    SAME(names(*one), (std::vector<std::string>{"kat", "a.md", "b.txt", "C.txt", "run.sh"}));

    twa::ui::Sort how;

    how.order = twa::ui::Order::extension;
    one->sort(how);
    SAME(names(*one), (std::vector<std::string>{"kat", "a.md", "run.sh", "b.txt", "C.txt"}));

    how.order = twa::ui::Order::size;
    one->sort(how);
    SAME(names(*one), (std::vector<std::string>{"kat", "run.sh", "a.md", "C.txt", "b.txt"}));

    how.order = twa::ui::Order::modified;
    one->sort(how);
    SAME(names(*one), (std::vector<std::string>{"kat", "C.txt", "b.txt", "run.sh", "a.md"}));

    how.reverse = true;
    one->sort(how);
    SAME(names(*one), (std::vector<std::string>{"kat", "a.md", "run.sh", "b.txt", "C.txt"}));

    how = twa::ui::Sort{};
    how.exact = true;
    one->sort(how);
    SAME(names(*one), (std::vector<std::string>{"kat", "C.txt", "a.md", "b.txt", "run.sh"}));

    how = twa::ui::Sort{};
    how.runnable = true;
    one->sort(how);
    SAME(names(*one), (std::vector<std::string>{"kat", "run.sh", "a.md", "b.txt", "C.txt"}));

    // The order set also applies to new content.
    one->hold(one->where(), {sized("z", 1), sized("y", 2)});
    SAME(names(*one), (std::vector<std::string>{"y", "z"}));
}

namespace {

// A film item at /dom/<name> with the title, the year and the traits given; a missing one stays
// empty.
twa::shelf::Item filmed(const char* name, const char* title, std::optional<int> year, std::vector<std::string> genres,
                        std::optional<int> minutes, const char* rated) {
    twa::shelf::Item made;

    made.card.identity.kind = twa::shelf::Kind::movie;
    made.card.identity.title = title;
    made.card.identity.years.from = year;
    made.path = stdfs::path{"/dom"} / name;

    if (!genres.empty()) made.card.description.set(twa::shelf::Trait::genre, std::move(genres));
    if (minutes) made.card.description.set(twa::shelf::Trait::runtime, std::chrono::minutes{*minutes});
    if (rated != nullptr) made.card.description.set(twa::shelf::Trait::rated, std::string{rated});

    return made;
}

// The lens verdict of the row `name`, with the identity of the candidate when one is given.
twa::shelf::Judgment lensed(const char* name, twa::shelf::Verdict verdict, const char* title = nullptr) {
    twa::shelf::Judgment made;

    made.from = name;
    made.verdict = verdict;

    if (title != nullptr) {
        twa::shelf::Identity known;

        known.title = title;
        made.identity = known;
    }

    return made;
}

}

// In a library every column sorts: the items go together, folders and files alike, by the value of
// the column, those without a value after them in either direction, and an entry that is no item
// last of all. The title and the year come from the lens when it knows the candidate, as the
// column shows them, and the lens result sorts again by itself.
TRIAL("Panel: in a library every column sorts, the items by their values") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    top.children().add(one);

    one->hold(stdfs::path{"/dom"},
              {made("notes.txt", Kind::file), made("Zz", Kind::folder), made("Solaris.mkv", Kind::file),
               made("heat", Kind::folder), made("Alien (1979)", Kind::folder)},
              std::vector<twa::shelf::Item>{filmed("Alien (1979)", "Alien", 1979, {"Horror", "Sci-Fi"}, 117, "R"),
                                            filmed("heat", "Heat", 1995, {"Crime"}, 170, "PG-13"),
                                            filmed("Solaris.mkv", "Solaris", 1972, {"Drama"}, 167, "PG"),
                                            filmed("Zz", "Zabriskie Point", std::nullopt, {}, std::nullopt, nullptr)});

    twa::ui::Sort how;

    const auto by = [&one, &how](twa::ui::Order order, bool reverse = false) {
        how.order = order;
        how.reverse = reverse;
        one->sort(how);

        return names(*one);
    };

    using Names = std::vector<std::string>;

    SAME(by(twa::ui::Order::title), (Names{"Alien (1979)", "heat", "Solaris.mkv", "Zz", "notes.txt"}));
    SAME(by(twa::ui::Order::year), (Names{"Solaris.mkv", "Alien (1979)", "heat", "Zz", "notes.txt"}));
    SAME(by(twa::ui::Order::year, true), (Names{"heat", "Alien (1979)", "Solaris.mkv", "Zz", "notes.txt"}));
    SAME(by(twa::ui::Order::genre), (Names{"heat", "Solaris.mkv", "Alien (1979)", "Zz", "notes.txt"}));
    SAME(by(twa::ui::Order::runtime), (Names{"Alien (1979)", "Solaris.mkv", "heat", "Zz", "notes.txt"}));
    SAME(by(twa::ui::Order::rated), (Names{"Solaris.mkv", "heat", "Alien (1979)", "Zz", "notes.txt"}));

    // Without the lens no item has a state; they go by name, before the entry that is no item.
    SAME(by(twa::ui::Order::state), (Names{"Alien (1979)", "heat", "Solaris.mkv", "Zz", "notes.txt"}));

    one->judged({lensed("Alien (1979)", twa::shelf::Verdict::clashing), lensed("heat", twa::shelf::Verdict::tidy),
                 lensed("Solaris.mkv", twa::shelf::Verdict::guessed),
                 lensed("Zz", twa::shelf::Verdict::proposed, "Antonioni")});

    // The most urgent first: collision, waiting for the person, proposed by a source, tidy.
    SAME(names(*one), (Names{"Alien (1979)", "Solaris.mkv", "Zz", "heat", "notes.txt"}));

    // The lens names the candidate of Zz, and the title column with it.
    SAME(by(twa::ui::Order::title), (Names{"Alien (1979)", "Zz", "heat", "Solaris.mkv", "notes.txt"}));

    // Outside a library the card orders have nothing to go by and keep the order by name.
    one->hold(stdfs::path{"/inne"}, {made("b", Kind::file), made("a", Kind::file), made("k", Kind::folder)});

    SAME(names(*one), (Names{"k", "a", "b"}));
}

// Equal values of the card go by the title the panel shows, as the eye reads the column, and only
// then by name: three films of one year stand by their titles, though their folders say otherwise.
TRIAL("Panel: equal values of the card go by the title") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    top.children().add(one);

    one->hold(stdfs::path{"/dom"}, {made("a", Kind::folder), made("b", Kind::folder), made("c", Kind::folder)},
              std::vector<twa::shelf::Item>{filmed("a", "Ziemia", 1995, {"Drama"}, 100, "PG"),
                                            filmed("b", "Heat", 1995, {"Drama"}, 100, "PG"),
                                            filmed("c", "Casino", 1995, {"Drama"}, 100, "PG")});

    using Names = std::vector<std::string>;

    for (const twa::ui::Order order : {twa::ui::Order::year, twa::ui::Order::genre, twa::ui::Order::runtime, twa::ui::Order::rated}) {
        twa::ui::Sort how;

        how.order = order;
        one->sort(how);

        SAME(names(*one), (Names{"c", "b", "a"}));
    }
}

// In a library the filter asks the card too: the marks of the lens it keeps (an item the lens has
// not spoken of yet waits outside), any of the genres asked for, the years (a series running into
// them counts), the running time and the age rating. The tally counts what passes of what the
// panel would show, and the bottom edge says it with what the filter asks. Outside a library there
// is no card to ask, and only the name counts.
TRIAL("Panel: in a library the filter asks the card, and the bottom edge says what passes") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    top.children().add(one);

    twa::shelf::Item series = filmed("Show", "Show", 1976, {"Crime"}, 50, "PG");

    series.card.identity.years.to = 1987;

    one->hold(stdfs::path{"/dom"},
              {made("notes.txt", Kind::file), made("Zz", Kind::folder), made("Solaris.mkv", Kind::file), made("heat", Kind::folder),
               made("Alien (1979)", Kind::folder), made("Show", Kind::folder)},
              std::vector<twa::shelf::Item>{filmed("Alien (1979)", "Alien", 1979, {"Horror", "Sci-Fi"}, 117, "R"),
                                            filmed("heat", "Heat", 1995, {"Crime"}, 170, "PG-13"),
                                            filmed("Solaris.mkv", "Solaris", 1972, {"Drama"}, 167, "PG"),
                                            filmed("Zz", "Zabriskie Point", std::nullopt, {}, std::nullopt, nullptr), series});

    (void)top.render({{0, 0}, {80, 20}});

    using Names = std::vector<std::string>;

    const auto by = [&one](const twa::ui::Filter& how) {
        one->filter(how);

        return names(*one);
    };

    twa::ui::Filter how;

    how.genres = {"Drama", "Crime"};

    SAME(by(how), (Names{"heat", "Show", "Solaris.mkv"}));
    SAME(one->tally(), (twa::ui::Tally{3, 6}));
    SAME(one->footer(), std::string{"3 of 6 · Drama, Crime"});

    how = {};
    how.years = twa::ui::Bounds{1980, 1989};

    SAME(by(how), (Names{"Show"}));

    how.years = twa::ui::Bounds{std::nullopt, 1980};

    SAME(by(how), (Names{"Alien (1979)", "Show", "Solaris.mkv"}));
    SAME(one->footer(), std::string{"3 of 6 · to 1980"});

    how = {};
    how.minutes = twa::ui::Bounds{100, 120};
    how.rated = "R";

    SAME(by(how), (Names{"Alien (1979)"}));
    SAME(one->footer(), std::string{"1 of 6 · 100–120 min · R"});

    // The marks: without the lens nothing has one, so a filter by marks lets nothing through yet.
    how = {};
    how.dropped = {twa::ui::Mark::tidy};

    SAME(by(how), (Names{}));

    one->judged({lensed("Alien (1979)", twa::shelf::Verdict::clashing), lensed("heat", twa::shelf::Verdict::tidy),
                 lensed("Solaris.mkv", twa::shelf::Verdict::guessed), lensed("notes.txt", twa::shelf::Verdict::unknown)});

    SAME(names(*one), (Names{"Alien (1979)", "notes.txt", "Solaris.mkv"}));
    OUGHT(one->footer().find("3 of 6 · ") == 0);

    // A pattern and the card together; on a shelf the pattern takes the items, folders too, though
    // Files only lets the other folders through.
    how.pattern = "*.mkv";

    SAME(by(how), (Names{"Solaris.mkv"}));
    OUGHT(one->filtered());

    // Elsewhere only the name counts, and Files only lets the folders through.
    one->hold(stdfs::path{"/inne"}, {made("b.mkv", Kind::file), made("a.txt", Kind::file), made("k", Kind::folder)});

    SAME(names(*one), (Names{"k", "b.mkv"}));
    SAME(one->footer(), std::string{"2 of 3 · *.mkv"});

    how.pattern.clear();
    one->filter(how);

    SAME(names(*one), (Names{"k", "a.txt", "b.mkv"}));
    OUGHT(!one->filtered());
    SAME(one->footer(), std::string{});
}

// Several patterns separated by semicolons let through what any of them matches, and one with an
// exclamation mark in front leaves out what it matches, also alone; a semicolon in brackets is a
// character of the name, and spaces around a pattern do not count.
TRIAL("Panel: several patterns, and an exclamation mark leaves out") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("a.mkv", 1), sized("a.sample.mkv", 2), sized("b.mp4", 3), sized("c;d.txt", 4), sized("e.txt", 5)}, "/");

    (void)top.render({{0, 0}, {40, 12}});

    using Names = std::vector<std::string>;

    twa::ui::Filter how;

    how.pattern = "*.mkv; *.mp4 ;!*sample*";
    one->filter(how);
    SAME(names(*one), (Names{"a.mkv", "b.mp4"}));

    how.pattern = "!*.txt";
    one->filter(how);
    SAME(names(*one), (Names{"a.mkv", "a.sample.mkv", "b.mp4"}));

    how.pattern = "c[;]d.*";
    one->filter(how);
    SAME(names(*one), (Names{"c;d.txt"}));

    how.pattern = ";;";
    one->filter(how);
    SAME(names(*one).size(), std::size_t{5});
}

// The quick filter (Ctrl+F) narrows the list by the letters typed, anywhere in a name, case aside,
// folders too, and the typed signs stand for themselves; the status line shows the text in the
// color of a field. Esc brings the filter from before back; Enter keeps the filter, opens nothing,
// and the screen hears of it to keep it in the state.
TRIAL("Panel: the quick filter narrows by the letters typed, Enter keeps it, Esc brings the list back") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("Heat.1995.mkv", 1), sized("heat.2.mkv", 2), sized("Alien.mkv", 3), sized("a;b[1].txt", 4),
                                 made("Heathrow", Kind::folder)},
                           "/");

    (void)top.render({{0, 0}, {60, 12}});

    one->table()->focus();

    int kept = 0;

    const talcite::ui::Hook heard = one->on<twa::ui::FilteredEvent>([&kept](twa::ui::FilteredEvent&) {
        ++kept;

        return false;
    });

    using Names = std::vector<std::string>;

    const auto typed = [&top](std::string_view text) {
        for (const char letter : text) {
            talcite::ui::KeyEvent key{talcite::ui::Key{static_cast<char32_t>(letter)}};

            OUGHT(top.dispatch(key));
        }
    };

    one->narrow();
    OUGHT(one->narrowing());

    typed("HEA");

    SAME(names(*one), (Names{"Heathrow", "heat.2.mkv", "Heat.1995.mkv"}));
    OUGHT(anywhere(top.render({{0, 0}, {60, 12}}), "Filter: HEA"));

    talcite::ui::KeyEvent backspace{talcite::ui::Key{talcite::ui::Code::backspace}};

    OUGHT(top.dispatch(backspace));
    SAME(one->narrowed(), std::string{"HE"});

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    OUGHT(top.dispatch(escape));
    OUGHT(!one->narrowing());
    SAME(names(*one).size(), std::size_t{5});
    SAME(kept, 0);

    // The signs of a pattern are letters here.
    one->narrow();
    typed(";b[");

    SAME(names(*one), (Names{"a;b[1].txt"}));

    OUGHT(top.dispatch(escape));

    one->narrow();
    typed("heat.");

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(top.dispatch(enter));
    OUGHT(!one->narrowing());
    SAME(one->where(), stdfs::path{"/"});
    SAME(names(*one), (Names{"heat.2.mkv", "Heat.1995.mkv"}));
    SAME(one->filter().pattern, std::string{"*heat.*"});
    SAME(kept, 1);
    OUGHT(anywhere(top.render({{0, 0}, {60, 12}}), "2 of 5 · *heat.*"));
}

// A quick filter kept with Enter comes back with its text at the next Ctrl+F, so that erasing it
// and Enter take the name pattern away (Hubert: the text did not go after erasing it and Enter);
// Esc brings back what was kept, the signs of a pattern come back as typed, and what the filter
// asks the card stays. A pattern from the Filter window is no text of the quick filter: the field
// starts empty and, left empty, keeps that pattern.
TRIAL("Panel: a kept quick filter comes back with its text, and erasing it takes the pattern away") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("Heat.1995.mkv", 1), sized("heat.2.mkv", 2), sized("Alien.mkv", 3), sized("a;b[1].txt", 4)}, "/");

    (void)top.render({{0, 0}, {60, 12}});

    one->table()->focus();

    int kept = 0;

    const talcite::ui::Hook heard = one->on<twa::ui::FilteredEvent>([&kept](twa::ui::FilteredEvent&) {
        ++kept;

        return false;
    });

    const auto typed = [&top](std::string_view text) {
        for (const char letter : text) {
            talcite::ui::KeyEvent key{talcite::ui::Key{static_cast<char32_t>(letter)}};

            OUGHT(top.dispatch(key));
        }
    };

    const auto pressed = [&top](talcite::ui::Code code, int times = 1) {
        for (int at = 0; at < times; ++at) {
            talcite::ui::KeyEvent key{talcite::ui::Key{code}};

            OUGHT(top.dispatch(key));
        }
    };

    twa::ui::Filter how = one->filter();

    how.genres = {"Drama"};
    one->filter(how);

    one->narrow();
    typed("heat");
    pressed(talcite::ui::Code::enter);

    SAME(one->filter().pattern, std::string{"*heat*"});
    SAME(kept, 1);

    one->narrow();

    SAME(one->narrowed(), std::string{"heat"});
    OUGHT(anywhere(top.render({{0, 0}, {60, 12}}), "Filter: heat"));

    pressed(talcite::ui::Code::backspace, 4);

    SAME(one->narrowed(), std::string{});
    SAME(names(*one).size(), std::size_t{4});

    pressed(talcite::ui::Code::enter);

    OUGHT(!one->narrowing());
    SAME(one->filter().pattern, std::string{});
    OUGHT(one->filter().genres == std::vector<std::string>{"Drama"});
    SAME(names(*one).size(), std::size_t{4});
    SAME(kept, 2);

    // Esc brings back the kept filter, not the one being typed.
    one->narrow();
    typed("al");
    pressed(talcite::ui::Code::enter);
    one->narrow();
    typed("x");

    SAME(one->narrowed(), std::string{"alx"});

    pressed(talcite::ui::Code::escape);

    SAME(one->filter().pattern, std::string{"*al*"});
    SAME(names(*one).size(), std::size_t{1});

    // The signs of a pattern come back as they were typed.
    one->narrow();
    pressed(talcite::ui::Code::backspace, 2);
    typed(";b[");
    pressed(talcite::ui::Code::enter);

    SAME(one->filter().pattern, std::string{"*[;]b[[]*"});

    one->narrow();

    SAME(one->narrowed(), std::string{";b["});

    pressed(talcite::ui::Code::escape);

    // A pattern from the Filter window stays when the field is left empty, and typed text stands in
    // its place only while it is there.
    how = one->filter();
    how.pattern = "*.mkv;!h*";
    one->filter(how);

    one->narrow();

    SAME(one->narrowed(), std::string{});

    typed("x");
    pressed(talcite::ui::Code::backspace);
    pressed(talcite::ui::Code::enter);

    SAME(one->filter().pattern, std::string{"*.mkv;!h*"});
    SAME(names(*one), (std::vector<std::string>{"Alien.mkv"}));

    // A bracket of the window's own, a class of signs, is no sign typed in the quick filter.
    how = one->filter();
    how.pattern = "*[h]*";
    one->filter(how);

    one->narrow();

    SAME(one->narrowed(), std::string{});

    pressed(talcite::ui::Code::escape);
}

// Filter... at the end of the quick filter's status line speaks the language the program speaks
// when the quick filter starts, as the menu item of the same name does.
TRIAL("Panel: Filter… of the quick filter speaks the language of the moment") {
    talcite::Loop loop;

    const Bundled polish{"pl-PL"};

    talcite::ui::Root top;

    const auto one = shown(top, {sized("a.txt", 1)}, "/");

    (void)top.render({{0, 0}, {60, 12}});

    one->table()->focus();
    one->narrow();

    OUGHT(anywhere(top.render({{0, 0}, {60, 12}}), "[ Filter… ]"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    OUGHT(top.dispatch(escape));

    SAME(outcome(loop, twa::Lang::instance().read("pl-PL")), std::string{});

    one->narrow();

    OUGHT(anywhere(top.render({{0, 0}, {60, 12}}), "[ Filtr\xE2\x80\xA6 ]"));

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// While the panel reads where it goes, Stop holds the end of the status line: a quick filter
// started meanwhile does not put Filter... beside it, which comes once the reading has ended, and
// the line says the filter again.
TRIAL("Panel: during a reading Stop takes the place of Filter…, which comes back after it") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("a.txt", 1)}, "/");

    (void)top.render({{0, 0}, {60, 12}});

    one->table()->focus();
    one->reading(std::string{"dalej"});
    one->narrow();

    Snapshot seen = top.render({{0, 0}, {60, 12}});

    OUGHT(anywhere(seen, "[ Stop ]"));
    OUGHT(!anywhere(seen, "[ Filter… ]"));
    OUGHT(anywhere(seen, "Reading “dalej”…"));

    one->reading(std::nullopt);

    seen = top.render({{0, 0}, {60, 12}});

    OUGHT(!anywhere(seen, "[ Stop ]"));
    OUGHT(anywhere(seen, "[ Filter… ]"));
    OUGHT(!anywhere(seen, "Reading “"));
}

// Names sort in the alphabet of the program's language: in Polish ą after a, ł after l and ż at
// the very end; in English ą is a with a mark and ł is l with a stroke. Case-sensitive sorting keeps
// the bytes, as Midnight Commander does. A change of language sorts again what the panel holds.
TRIAL("Panel: names sort in the alphabet of the program's language") {
    talcite::Loop loop;

    const Bundled polish{"pl-PL"};

    SAME(outcome(loop, twa::Lang::instance().read("pl-PL")), std::string{});

    talcite::ui::Root top;

    const auto one = shown(top, {sized("Zorro", 1), sized("Żółw", 2), sized("Lublin", 3), sized("Łódź", 4), sized("ąb", 5),
                                 sized("az", 6)});

    using Names = std::vector<std::string>;

    SAME(names(*one), (Names{"az", "ąb", "Lublin", "Łódź", "Zorro", "Żółw"}));

    twa::ui::Sort how;

    how.exact = true;
    one->sort(how);

    SAME(names(*one), (Names{"Lublin", "Zorro", "az", "ąb", "Łódź", "Żółw"}));

    one->sort(twa::ui::Sort{});

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});

    one->reword();

    SAME(names(*one), (Names{"ąb", "az", "Łódź", "Lublin", "Żółw", "Zorro"}));
}

// Numbers in names are numbers: Part 2 before Part 10, also when the sort is case-sensitive, where
// uppercase still comes before lowercase.
TRIAL("Panel: numbers in names sort as numbers, case-sensitive too") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("Part 10.mkv", 1), sized("Part 2.mkv", 2), sized("Part 1.mkv", 3), sized("part 3.mkv", 4)});

    using Names = std::vector<std::string>;

    SAME(names(*one), (Names{"Part 1.mkv", "Part 2.mkv", "part 3.mkv", "Part 10.mkv"}));

    twa::ui::Sort how;

    how.exact = true;
    one->sort(how);

    SAME(names(*one), (Names{"Part 1.mkv", "Part 2.mkv", "Part 10.mkv", "part 3.mkv"}));
}

TRIAL("Panel: sorting with none keeps the order from the disk, .. stays first") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("c", 1), sized("a", 2), sized("b", 3)});

    // The first is `..`, whose path is the root.
    SAME(talcite::fs::to_string(one->entries().front().where), std::string{"/"});
    SAME(names(*one), (std::vector<std::string>{"a", "b", "c"}));

    twa::ui::Sort how;

    how.order = twa::ui::Order::none;
    one->sort(how);

    // Content already sorted by name no longer knows the order from the disk, so the stable sort
    // keeps what was there; only new content comes in the order given.
    one->hold(one->where(), {sized("c", 1), sized("a", 2), sized("b", 3)});
    SAME(talcite::fs::to_string(one->entries().front().where), std::string{"/"});
    SAME(names(*one), (std::vector<std::string>{"c", "a", "b"}));
}

TRIAL("Panel: sorting keeps the cursor on the same entry") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("a", 3), sized("b", 2), sized("c", 1)}, "/");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->which(3);

    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"c"});

    twa::ui::Sort how;

    how.order = twa::ui::Order::size;
    one->sort(how);

    SAME(names(*one), (std::vector<std::string>{"c", "b", "a"}));
    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"c"});
    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│c                                     │"});
}

// --- The screen reads real folders --------------------------------------------------------------

namespace {

// A fresh temporary folder with a file and a subfolder holding one file.
stdfs::path nook() {
    const stdfs::path made = nooked("twa-przegladanie");

    stdfs::create_directories(made / "podkatalog");

    std::ofstream{made / "plik.txt"} << "abc";
    std::ofstream{made / "podkatalog" / "wewnatrz.md"} << "x";

    return made;
}

// The promise's continuation comes back on the current thread's loop, so until the loop is turned the
// panel must not change, even when the folder was read long ago. This checks that first by waiting
// without turning (false if the panel changed anyway), and only then turns the loop until the panel
// fills, in a library with its shelf items.
bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    for (int tries = 0; tries < 20; ++tries) {
        if (one.where() == until) return false;

        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }

    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty() && !one.shelving(); });
}

}

TRIAL("Screen: visit reads the folder in the background and fills the panel on the loop") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    const std::vector<Entry>& held = one.left()->entries();

    SAME(held.size(), std::size_t{3});
    SAME(talcite::fs::to_string(held[1].where.filename()), std::string{"podkatalog"});
    SAME(talcite::fs::to_string(held[2].where.filename()), std::string{"plik.txt"});
    SAME(held[2].size, std::uintmax_t{3});
}

TRIAL("Screen: Enter in the panel enters the folder") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    one.left()->table()->which(1);

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(one.dispatch(enter));
    OUGHT(turned(loop, *one.left(), where / "podkatalog"));

    SAME(one.left()->entries().size(), std::size_t{2});
    SAME(talcite::fs::to_string(one.left()->entries()[1].where.filename()),
         std::string{"wewnatrz.md"});
    SAME(one.left()->title(), talcite::fs::to_string((where / "podkatalog")));
}

// A link to a folder is a folder to enter, as in Midnight Commander: talcite says where an entry
// leads (`Entry::reach`), and the panel asks to enter in that case too. A link to a file stays silent,
// like a file.
TRIAL("Screen: Enter on a link to a folder enters it, on a link to a file stays silent") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    if (!symlinked(where / talcite::fs::from_string("skrót"), where / "podkatalog", true)) return;
    if (!symlinked(where / talcite::fs::from_string("zakładka"), where / "plik.txt")) return;

    one.visit(one.left(), where);

    OUGHT(awaited(loop, [&one] { return one.left()->entries().size() == 5; }));

    (void)one.render({{0, 0}, {80, 24}});

    // `..`, podkatalog, plik.txt, skrót, zakładka.
    one.left()->table()->which(4);

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    (void)one.dispatch(enter);

    settled(loop);
    SAME(one.left()->where(), where);

    one.left()->table()->which(3);

    OUGHT(one.dispatch(enter));
    OUGHT(turned(loop, *one.left(), where / talcite::fs::from_string("skrót")));

    SAME(one.left()->entries().size(), std::size_t{2});
    SAME(talcite::fs::to_string(one.left()->entries()[1].where.filename()), std::string{"wewnatrz.md"});
}

// The shelf's containers are weighed after the items are shown: when the panel gets the items, no
// folder has a size yet, and the weights arrive over the following turns of the loop, all of them,
// although there are more folders than scales (`most` in `Scales`). An item that is a file has its size
// at once, from the scan.
TRIAL("Screen: shelf containers are weighed after the items are shown, all of them, a few at a time") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = stdfs::temp_directory_path() / "twa-wagi";

    std::error_code why;

    stdfs::remove_all(where, why);

    for (int at = 1; at <= 7; ++at) {
        const stdfs::path folder = where / ("Film " + std::to_string(at) + " (200" + std::to_string(at) + ")");

        stdfs::create_directories(folder / "extras", why);

        const std::string content(static_cast<std::size_t>(at), 'x');

        std::ofstream{folder / ("Film " + std::to_string(at) + ".mkv")} << content;
        std::ofstream{folder / "extras" / "poster.jpg"} << "yy";
    }

    std::ofstream{where / "Solo (2010).mkv"} << "12345";

    twa::shelf::founded(twa::shelf::Library{where, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}, twa::codecs::json()).get();

    // The panel lives in its own block: it watches the folder, and removing a folder from under an
    // open watch makes `remove_all` from MinGW under Wine loop forever.
    {
        twa::ui::Panels one{settings};

        one.visit(one.left(), where);

        OUGHT(turned(loop, *one.left(), where));

        const std::vector<twa::shelf::Item>& items = one.left()->items();

        SAME(items.size(), std::size_t{8});

        for (const twa::shelf::Item& item : items)
            if (item.content != item.path) OUGHT(!item.size);

        SAME(items.back().size.value_or(0), std::uintmax_t{5});

        const auto weighed = [&items] {
            for (const twa::shelf::Item& item : items)
                if (!item.size) return false;

            return true;
        };

        OUGHT(awaited(loop, [&] { return weighed(); }));

        for (std::size_t at = 0; at < 7; ++at) SAME(items[at].size.value_or(0), std::uintmax_t{at + 1 + 2});
    }

    stdfs::remove_all(where, why);
}

// --- The F3 preview and messages ----------------------------------------------------------------

TRIAL("Screen: F3 on a file sends ViewEvent with the path, the panels stay, F10 still quits") {
    twa::Settings settings;

    talcite::Loop loop;

    int ended = 0;

    twa::ui::Panels one{settings};

    const talcite::ui::Hook heard_quit = one.on<twa::ui::QuitEvent>([&ended](twa::ui::QuitEvent&) {
        ++ended;

        return true;
    });

    std::vector<stdfs::path> asked;

    const talcite::ui::Hook heard_view = one.on<twa::ui::ViewEvent>([&asked](twa::ui::ViewEvent& what) {
        asked.push_back(what.where());

        return true;
    });

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    // Row 2 is plik.txt (after `..` and podkatalog).
    one.left()->table()->which(2);

    talcite::ui::KeyEvent view{talcite::ui::Key{talcite::ui::Code::f3}};

    OUGHT(one.dispatch(view));

    // The preview is a separate screen: the panels say which file and stay as they were.
    SAME(asked.size(), std::size_t{1});
    SAME(asked[0], where / "plik.txt");
    OUGHT(one.left()->table()->focused());

    const Snapshot made = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(made, "Left  File"));
    OUGHT(read(made, 23).find("View") != std::string::npos);

    talcite::ui::KeyEvent last{talcite::ui::Key{talcite::ui::Code::f10}};

    OUGHT(one.dispatch(last));
    SAME(ended, 1);
}

TRIAL("Screen: F3 on a folder and on .. does nothing") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    int asked = 0;

    const talcite::ui::Hook heard_view = one.on<twa::ui::ViewEvent>([&asked](twa::ui::ViewEvent&) {
        ++asked;

        return true;
    });

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    for (const std::size_t which : {std::size_t{0}, std::size_t{1}}) {
        one.left()->table()->which(which);

        talcite::ui::KeyEvent view{talcite::ui::Key{talcite::ui::Code::f3}};

        OUGHT(one.dispatch(view));
        OUGHT(one.left()->table()->focused());
    }

    SAME(asked, 0);
}

TRIAL("Screen: a folder that cannot be read gives a message and leaves the panel") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    one.visit(one.left(), where / "nie-ma-takiego");

    // The message comes back on the loop just like content: without a turn nothing happens.
    OUGHT(awaited(loop, [&] { return one.modals()->current() != nullptr; }));
    SAME(one.left()->where(), where);

    Snapshot made = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(made, "Error"));
    OUGHT(anywhere(made, "Cannot change directory to"));
    OUGHT(anywhere(made, "OK"));

    // Esc closes the message and the focus returns to the panel.
    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    OUGHT(one.dispatch(escape));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(one.left()->table()->focused());

    made = one.render({{0, 0}, {80, 24}});

    OUGHT(!anywhere(made, "Error"));
}

TRIAL("Screen: Rescan from the menu and Ctrl+R read the active panel again") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    std::ofstream{where / "nowy.txt"} << "x";

    // Ctrl+R: the panel reads the folder again and sees the new file.
    talcite::ui::KeyEvent again{talcite::ui::Key{U'r', talcite::ui::Mods{.ctrl = true}}};

    OUGHT(one.dispatch(again));

    (void)awaited(loop, [&] { return one.left()->entries().size() == 4; });

    SAME(one.left()->entries().size(), std::size_t{4});

    // From the Left menu: the last item is Rescan.
    std::ofstream{where / "drugi.txt"} << "y";

    const auto& menu = *one.menubar()->menus().front();

    auto* rescan = dynamic_cast<talcite::ui::MenuItem*>(menu.children()[menu.children().many() - 1].get());

    OUGHT(rescan != nullptr);

    rescan->pick();

    (void)awaited(loop, [&] { return one.left()->entries().size() == 5; });

    SAME(one.left()->entries().size(), std::size_t{5});
}

// The Sort order window: from the Left menu, OK sets the left panel alone and asks for the state to
// be saved; the default in the settings stays. Esc touches nothing. The Right menu's window sorts
// the right panel, whichever panel is active. The sort window offers the orders of the disk
// everywhere, and in a library root those by the card after them, each under its name, all on a
// screen of 24 rows; OK with Year sorts the panel by year.
TRIAL("Screen: Sort order offers the orders by the card in a library, and Year sorts by year") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    auto* sort = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus().front()->children()[9].get());

    OUGHT(sort != nullptr);

    if (sort == nullptr) return;

    // Outside a library the card has nothing to sort by.
    one.left()->hold(stdfs::path{"/dom"}, {made("a", Kind::folder)});

    sort->pick();

    Snapshot shown = one.render({{0, 0}, {80, 24}});

    for (const char* said : {"Name", "Modify time", "Unsorted", "[< OK >]"}) OUGHT(anywhere(shown, said));

    for (const char* said : {"Title", "Year", "Genre", "Running time", "Age rating"}) OUGHT(!anywhere(shown, said));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    OUGHT(one.dispatch(escape));

    one.left()->hold(stdfs::path{"/dom"}, {made("a", Kind::folder)}, std::vector<twa::shelf::Item>{filmed("a", "Heat", 1995, {}, std::nullopt, nullptr)});

    sort->pick();

    shown = one.render({{0, 0}, {80, 24}});

    for (const char* said : {"Name", "Modify time", "Title", "Year", "Genre", "Running time", "Age rating", "State", "Unsorted",
                             "[< OK >]"})
        OUGHT(anywhere(shown, said));

    const std::function<talcite::ui::Choice*(talcite::ui::Node&)> chosen = [&chosen](talcite::ui::Node& under) -> talcite::ui::Choice* {
        if (auto* mine = dynamic_cast<talcite::ui::Choice*>(&under)) return mine;

        for (std::size_t at = 0; at < under.children().many(); ++at)
            if (talcite::ui::Choice* found = chosen(*under.children()[at]); found != nullptr) return found;

        return nullptr;
    };

    talcite::ui::Choice* choice = one.modals()->current() != nullptr ? chosen(*one.modals()->current()) : nullptr;

    OUGHT(choice != nullptr);

    if (choice == nullptr) return;

    choice->value("Year");

    talcite::ui::KeyEvent ok{talcite::ui::Key{U'O'}};

    OUGHT(one.dispatch(ok));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(one.left()->sort().order == twa::ui::Order::year);
    OUGHT(one.right()->sort().order == twa::ui::Order::name);
}

TRIAL("Screen: Sort order from a side's menu sets the order of that panel alone") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    int placed = 0;

    const talcite::ui::Hook heard_placed = one.on<twa::ui::PlacedEvent>([&placed](twa::ui::PlacedEvent&) {
        ++placed;

        return true;
    });

    (void)one.render({{0, 0}, {80, 24}});

    const auto& menu = *one.menubar()->menus().front();

    auto* sort = dynamic_cast<talcite::ui::MenuItem*>(menu.children()[9].get());

    OUGHT(sort != nullptr);
    SAME(sort->text(), std::string{"Sort order…"});

    sort->pick();

    OUGHT(one.modals()->current() != nullptr);

    // OK is the default button (with arrow brackets), Cancel a plain one, as in Midnight Commander.
    const Snapshot shown = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(shown, "Sort order"));
    OUGHT(anywhere(shown, "[< OK >]"));
    OUGHT(anywhere(shown, "[ Cancel ]"));

    // Esc: nothing changes.
    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    OUGHT(one.dispatch(escape));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(one.left()->sort().order == twa::ui::Order::name);

    // Cancel by its letter also closes and also touches nothing, after Reverse has been toggled.
    sort->pick();

    talcite::ui::KeyEvent flipped{talcite::ui::Key{U'R'}};

    OUGHT(one.dispatch(flipped));

    talcite::ui::KeyEvent cancel{talcite::ui::Key{U'C'}};

    OUGHT(one.dispatch(cancel));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(!one.left()->sort().reverse);

    // Once more: the letter R toggles Reverse, and O presses OK.
    sort->pick();

    talcite::ui::KeyEvent reverse{talcite::ui::Key{U'R'}};

    OUGHT(one.dispatch(reverse));

    talcite::ui::KeyEvent ok{talcite::ui::Key{U'O'}};

    OUGHT(one.dispatch(ok));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(one.left()->sort().reverse);
    OUGHT(!one.right()->sort().reverse);
    OUGHT(!settings.changed("panel", "reverse"));
    SAME(placed, 1);

    // The Right menu with the left panel still active: the right panel takes the order.
    const auto& right = *one.menubar()->menus().back();

    auto* other = dynamic_cast<talcite::ui::MenuItem*>(right.children()[9].get());

    OUGHT(other != nullptr && one.active() == one.left());

    other->pick();

    talcite::ui::KeyEvent again{talcite::ui::Key{U'R'}};

    OUGHT(one.dispatch(again));

    talcite::ui::KeyEvent confirmed{talcite::ui::Key{U'O'}};

    OUGHT(one.dispatch(confirmed));
    OUGHT(one.right()->sort().reverse);
    OUGHT(one.left()->sort().reverse);
    SAME(placed, 2);
    OUGHT(!settings.changed("panel", "reverse"));
}

// A bracket that is never closed stands for itself, as in the shell, rather than matching nothing.
TRIAL("Panel: an unclosed bracket in a pattern is an ordinary character") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("a[b.txt", 1), sized("ab.txt", 2), sized("a[c.txt", 3)}, "/");

    twa::ui::Filter how;

    how.pattern = "a[b*";
    one->filter(how);

    SAME(names(*one), (std::vector<std::string>{"a[b.txt"}));

    how.pattern = "a[[]b*";
    one->filter(how);

    SAME(names(*one), (std::vector<std::string>{"a[b.txt"}));
}

TRIAL("Panel: filter with shell patterns, files only, case, the cursor stays") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("Notes.TXT", 1), sized("a.txt", 2), sized("b.md", 3),
                                 sized("łódź.txt", 4), made("kat", Kind::folder)},
                           "/");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->which(3);
    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"b.md"});

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one->filter(how);

    // The folder passes, because the filter applies to files only; case does not matter. The order is
    // that of the language: ł is l with a stroke, so łódź stands before Notes.
    SAME(names(*one), (std::vector<std::string>{"kat", "a.txt", "łódź.txt", "Notes.TXT"}));
    SAME(one->filter().pattern, std::string{"*.txt"});

    // The entry under the cursor was filtered out, so the cursor goes to the first one, which is
    // `..`.
    OUGHT(one->current()->where.empty());

    how.exact = true;
    one->filter(how);
    SAME(names(*one), (std::vector<std::string>{"kat", "a.txt", "łódź.txt"}));

    how.only = false;
    one->filter(how);
    SAME(names(*one), (std::vector<std::string>{"a.txt", "łódź.txt"}));

    // ? takes a whole character, multibyte ones too; […] matches one of those listed, [!…] one
    // outside them.
    how = twa::ui::Filter{};
    how.pattern = "????.txt";
    one->filter(how);
    SAME(names(*one), (std::vector<std::string>{"kat", "łódź.txt"}));

    how.pattern = "[ab].*";
    one->filter(how);
    SAME(names(*one), (std::vector<std::string>{"kat", "a.txt", "b.md"}));

    how.pattern = "[!ab]*";
    one->filter(how);
    SAME(names(*one), (std::vector<std::string>{"kat", "łódź.txt", "Notes.TXT"}));

    how.pattern = "*o*e*";
    one->filter(how);
    SAME(names(*one), (std::vector<std::string>{"kat", "Notes.TXT"}));

    // An empty pattern removes the filter: everything comes back, without reading the disk.
    one->table()->which(2);
    one->filter(twa::ui::Filter{});
    SAME(one->entries().size(), std::size_t{6});
    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"Notes.TXT"});

    // The filter also applies to new content.
    how.pattern = "*.md";
    one->filter(how);
    one->hold(one->where(), {sized("x.md", 1), sized("y.txt", 2)});
    SAME(names(*one), (std::vector<std::string>{"x.md"}));
}

// A name made on a Mac writes the accent after its letter; ? takes the letter with its accent, as
// the screen shows one character.
TRIAL("Panel: a pattern's ? takes a letter with its accent written after it") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("Zoe\xcc\x81.txt", 1), sized("Zoey.txt", 2)}, "/");

    (void)top.render({{0, 0}, {40, 10}});

    twa::ui::Filter how;

    how.pattern = "Zo?.txt";
    one->filter(how);

    SAME(names(*one), (std::vector<std::string>{"Zoe\xcc\x81.txt"}));
}
// The Filter window: from the Left menu, Enter in the field accepts, and the filter applies to the
// left panel and does not go into the settings.
TRIAL("Screen: Filter from the menu filters the panel of its side") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    const auto& menu = *one.menubar()->menus().front();

    auto* filter = dynamic_cast<talcite::ui::MenuItem*>(menu.children()[10].get());

    OUGHT(filter != nullptr);
    SAME(filter->text(), std::string{"Filter…"});

    // A changed filter goes into the panels' state: the screen announces a save just as after entering
    // a folder.
    int placed = 0;

    const talcite::ui::Hook heard_placed = one.on<twa::ui::PlacedEvent>([&placed](twa::ui::PlacedEvent&) {
        ++placed;

        return false;
    });

    filter->pick();

    OUGHT(one.modals()->current() != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Files only"));

    for (const char letter : std::string{"*.md"}) {
        talcite::ui::KeyEvent typed{talcite::ui::Key{static_cast<char32_t>(letter)}};

        OUGHT(one.dispatch(typed));
    }

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(one.dispatch(enter));
    OUGHT(one.modals()->current() == nullptr);

    SAME(one.left()->filter().pattern, std::string{"*.md"});
    SAME(placed, 1);
    SAME(one.left()->entries().size(), std::size_t{2});
    SAME(talcite::fs::to_string(one.left()->entries()[1].where.filename()), std::string{"podkatalog"});
    OUGHT(one.right()->filter().pattern.empty());
    OUGHT(!settings.changed("panel", "sort"));

    // The Files only switch goes from the window to the panel: Tab to it, space, two Tabs to OK,
    // Enter.
    filter->pick();

    talcite::ui::KeyEvent tab{talcite::ui::Key{talcite::ui::Code::tab}};
    talcite::ui::KeyEvent space{talcite::ui::Key{U' '}};

    OUGHT(one.dispatch(tab));
    OUGHT(one.dispatch(space));
    OUGHT(one.dispatch(tab));
    OUGHT(one.dispatch(tab));
    OUGHT(one.dispatch(enter));
    OUGHT(one.modals()->current() == nullptr);

    OUGHT(!one.left()->filter().only);
    SAME(one.left()->filter().pattern, std::string{"*.md"});
}

namespace {

// The first node of type `T` under the node whose text (a switch's, a button's) holds `said`.
template <typename T>
T* labeled(talcite::ui::Node& under, std::string_view said) {
    if (auto* mine = dynamic_cast<T*>(&under); mine != nullptr && mine->text().find(said) != std::string::npos) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (T* found = labeled<T>(*under.children()[at], said); found != nullptr) return found;

    return nullptr;
}

// The fields under the node, in the order of the tree.
void fielded(talcite::ui::Node& under, std::vector<talcite::ui::Field*>& into) {
    if (auto* mine = dynamic_cast<talcite::ui::Field*>(&under)) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) fielded(*under.children()[at], into);
}

}

// While the quick filter lasts, Filter... stands at the end of the status line. It and Tab go on to
// the Filter window of that panel with the typed text as its pattern; the quick filter ends, Cancel
// brings back the filter from before Ctrl+F and OK keeps the window's. The button never takes the
// focus, so the letters and the focus after the window stay with the table.
TRIAL("Screen: the quick filter goes on to the Filter window by Tab or by Filter… in its status line") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {100, 30}});

    one.left()->hold(stdfs::path{"/dom"}, {sized("Heat.1995.mkv", 1), sized("heat.2.mkv", 2), sized("Alien.mkv", 3)});
    one.left()->table()->focus();

    const auto typed = [&one](std::string_view text) {
        for (const char letter : text) {
            talcite::ui::KeyEvent key{talcite::ui::Key{static_cast<char32_t>(letter)}};

            OUGHT(one.dispatch(key));
        }
    };

    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "[ Filter… ]"));

    one.left()->narrow();
    typed("he");

    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "[ Filter… ]"));
    OUGHT(row(one.render({{0, 0}, {100, 30}}), "Filter: he").find("[ Filter… ]") != std::string::npos);

    talcite::ui::KeyEvent tab{talcite::ui::Key{talcite::ui::Code::tab}};

    OUGHT(one.dispatch(tab));
    OUGHT(!one.left()->narrowing());

    talcite::ui::Node* window = one.modals()->current();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    std::vector<talcite::ui::Field*> fields;

    fielded(*window, fields);

    OUGHT(!fields.empty() && fields.front()->text() == "*he*");

    const Snapshot shown = one.render({{0, 0}, {100, 30}});

    OUGHT(!anywhere(shown, "[ Filter… ]"));
    OUGHT(!anywhere(shown, "Filter: he"));
    OUGHT(anywhere(shown, "Matches 2 of 3"));

    talcite::ui::Button* cancel = labeled<talcite::ui::Button>(*window, "Cancel");

    OUGHT(cancel != nullptr);

    if (cancel == nullptr) return;

    cancel->pick();

    OUGHT(one.modals()->current() == nullptr);
    SAME(one.left()->filter().pattern, std::string{});
    SAME(one.left()->tally().shown, std::size_t{3});
    OUGHT(one.left()->table()->focused());

    // The button, as a click presses it: it does not take the focus, and OK keeps the filter.
    one.left()->narrow();
    typed("al");

    talcite::ui::Button* button = labeled<talcite::ui::Button>(*one.left(), "Filter…");

    OUGHT(button != nullptr);

    if (button == nullptr) return;

    OUGHT(!button->focusable());

    button->pick();

    window = one.modals()->current();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    talcite::ui::Button* ok = labeled<talcite::ui::Button>(*window, "OK");

    OUGHT(ok != nullptr);

    if (ok == nullptr) return;

    ok->pick();

    OUGHT(one.modals()->current() == nullptr);
    SAME(one.left()->filter().pattern, std::string{"*al*"});
    SAME(one.left()->tally().shown, std::size_t{1});
    OUGHT(one.left()->table()->focused());

    // Enter and Esc end the quick filter, and the button goes with it.
    for (const talcite::ui::Code ending : {talcite::ui::Code::enter, talcite::ui::Code::escape}) {
        one.left()->narrow();
        typed("a");

        OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "[ Filter… ]"));

        talcite::ui::KeyEvent key{talcite::ui::Key{ending}};

        OUGHT(one.dispatch(key));
        OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "[ Filter… ]"));
    }
}

// The screen column of a byte of a row read from the screen, counted in characters (the rows here
// hold no wide ones).
int column_at(const std::string& line, std::size_t byte) {
    int made = 0;

    for (std::size_t at = 0; at < byte && at < line.size(); ++at)
        if ((static_cast<unsigned char>(line[at]) & 0xC0U) != 0x80U) ++made;

    return made;
}

// The screen column where a text starts in a row; -1 when it is not there.
int column_of(const std::string& line, std::string_view said) {
    const std::size_t at = line.find(said);

    return at == std::string::npos ? -1 : column_at(line, at);
}

// The screen column of the first character after a text in a row that is not a space; -1 when the
// text is not there or nothing follows it.
int after_of(const std::string& line, std::string_view said) {
    const std::size_t at = line.find(said);

    if (at == std::string::npos) return -1;

    std::size_t next = at + said.size();

    while (next < line.size() && line[next] == ' ') ++next;

    return next < line.size() ? column_at(line, next) : -1;
}

// The row of the screen holding a text; -1 when none does.
int line_of(const talcite::Snapshot& one, std::string_view said) {
    for (int y = 0; y < one.size().high; ++y)
        if (read(one, y).find(said) != std::string::npos) return y;

    return -1;
}

// The Filter window keeps its labels in one column, two cells off the frame, and every value from
// one column on, two cells after the widest label; the line of the card part stands in the same
// margins; the count stands on the row of the buttons. So in a library and in an ordinary folder.
TRIAL("Screen: the Filter window keeps its labels and values in two columns, the count beside the buttons") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {100, 36}});

    one.left()->hold(stdfs::path{"/dom"}, {made("Solaris.mkv", Kind::file), made("heat", Kind::folder)},
                     std::vector<twa::shelf::Item>{filmed("heat", "Heat", 1995, {"Crime"}, 170, "PG-13"),
                                                   filmed("Solaris.mkv", "Solaris", 1972, {"Drama"}, 167, "PG")});

    twa::ui::Filter how = one.left()->filter();

    how.pattern = "*.mkv";
    one.left()->filter(how);

    auto* filter = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus().front()->children()[10].get());

    OUGHT(filter != nullptr);

    if (filter == nullptr) return;

    filter->pick();

    const Snapshot shown = one.render({{0, 0}, {100, 36}});

    const std::string named = row(shown, "Pattern:");
    const int frame = column_of(named, "\xE2\x95\x91");
    const int labels = column_of(named, "Pattern:");

    SAME(labels, frame + 3);

    const int values = labels + static_cast<int>(std::string_view{"Running time:"}.size()) + 2;

    SAME(after_of(named, "Pattern:"), values);

    for (const char* label : {"State:", "Genres:", "Years:", "Running time:", "Age rating:"}) {
        const std::string line = row(shown, label);

        SAME(column_of(line, label), labels);
        SAME(after_of(line, label), values);
    }

    SAME(column_of(row(shown, "separates patterns"), "; separates"), values);
    SAME(column_of(row(shown, "Files only"), "Files only") - 4, values);

    // The second column of marks and the button of the genres stand one under the other.
    SAME(column_of(row(shown, "waits for a decision"), "[x] ? waits"), column_of(row(shown, "Choose"), "[ Choose"));

    const std::string ruled = row(shown, "From the card");

    SAME(column_of(ruled, "\xE2\x94\x80"), labels);

    // The pattern is as wide as the values: here the two columns of marks, wider than the hint.
    std::vector<talcite::ui::Field*> fields;

    fielded(*one.modals()->current(), fields);

    OUGHT(!fields.empty());

    if (!fields.empty())
        SAME(fields.front()->area().size.wide,
             column_of(row(shown, "waits for a decision"), "[x] ? waits") + static_cast<int>(std::string_view{"[x] ? waits for a decision"}.size()) -
                 values);

    // An empty row under the title, above the line of the card and above the last row.
    SAME(line_of(shown, "Pattern:") - line_of(shown, " Filter "), 2);
    SAME(line_of(shown, "From the card") - line_of(shown, "Files only"), 2);
    SAME(line_of(shown, "Matches 1 of 2") - line_of(shown, "Age rating:"), 2);

    // The count on the left of the last row, the buttons at its right end, two cells off the frame.
    const std::string last = row(shown, "Matches 1 of 2");

    SAME(column_of(last, "Matches"), labels);
    OUGHT(last.find("[< OK >]") != std::string::npos);
    SAME(column_of(last, "[ Cancel ]") + static_cast<int>(std::string_view{"[ Cancel ]"}.size()) + 2,
         column_at(last, last.rfind("\xE2\x95\x91")));

    // An ordinary folder: one label, so the values start two cells after it.
    talcite::ui::Node* window = one.modals()->current();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    (void)one.dispatch(escape);

    OUGHT(one.modals()->current() == nullptr);

    one.right()->hold(stdfs::path{"/inne"}, {sized("a.txt", 1), sized("b.mkv", 2)});

    auto* other = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus().back()->children()[10].get());

    OUGHT(other != nullptr);

    if (other == nullptr) return;

    other->pick();

    const Snapshot plain = one.render({{0, 0}, {100, 36}});
    const std::string pattern = row(plain, "Pattern:");

    SAME(column_of(pattern, "Pattern:"), column_of(pattern, "\xE2\x95\x91") + 3);
    SAME(column_of(row(plain, "Files only"), "Files only") - 4,
         column_of(pattern, "Pattern:") + static_cast<int>(std::string_view{"Pattern:"}.size()) + 2);
    OUGHT(!anywhere(plain, "State:"));
    OUGHT(row(plain, "Matches 2 of 2").find("[< OK >]") != std::string::npos);
}

// In a library root the Filter window asks the card too: a switch for every mark of the lens, the
// genres from a window of their own with the genres the cards hold, the years, the running time and
// the age rating. Every change sifts the panel at once and the window counts what passes; Cancel
// brings back the filter from before, OK keeps what the window shows, and Clear takes it all off.
TRIAL("Screen: in a library the Filter window asks the card and sifts as it changes") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {100, 36}});

    one.left()->hold(stdfs::path{"/dom"},
                     {made("Zz", Kind::folder), made("Solaris.mkv", Kind::file), made("heat", Kind::folder), made("Alien (1979)", Kind::folder)},
                     std::vector<twa::shelf::Item>{filmed("Alien (1979)", "Alien", 1979, {"Horror", "Sci-Fi"}, 117, "R"),
                                                   filmed("heat", "Heat", 1995, {"Crime"}, 170, "PG-13"),
                                                   filmed("Solaris.mkv", "Solaris", 1972, {"Drama"}, 167, "PG"),
                                                   filmed("Zz", "Zabriskie Point", 1970, {"Drama"}, std::nullopt, nullptr)});

    auto* filter = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus().front()->children()[10].get());

    OUGHT(filter != nullptr);

    if (filter == nullptr) return;

    filter->pick();

    talcite::ui::Node* window = one.modals()->current();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    Snapshot shown = one.render({{0, 0}, {100, 36}});

    for (const char* said : {"From the card", "in order", "target taken", "Genres:", "any", "Years:", "Running time:", "Age rating:",
                             "Matches 4 of 4", "[ Clear ]"})
        OUGHT(anywhere(shown, said));

    // The years: typed into their fields, the panel follows at once.
    std::vector<talcite::ui::Field*> fields;

    fielded(*window, fields);

    SAME(fields.size(), std::size_t{5});

    if (fields.size() != 5) return;

    fields[2]->focus();

    for (const char letter : std::string{"1975"}) {
        talcite::ui::KeyEvent typed{talcite::ui::Key{static_cast<char32_t>(letter)}};

        OUGHT(one.dispatch(typed));
    }

    SAME(one.left()->filter().years, (twa::ui::Bounds{std::nullopt, 1975}));
    SAME(names(*one.left()), (std::vector<std::string>{"Zz", "Solaris.mkv"}));
    OUGHT(anywhere(one.render({{0, 0}, {100, 36}}), "Matches 2 of 4"));

    // The genres: a window with the genres of the cards, the chosen ones ticked.
    talcite::ui::Button* choose = labeled<talcite::ui::Button>(*window, "Choose");

    OUGHT(choose != nullptr);

    if (choose == nullptr) return;

    choose->pick();

    talcite::ui::Node* genres = one.modals()->current();

    OUGHT(genres != nullptr && genres != window);

    if (genres == nullptr || genres == window) return;

    shown = one.render({{0, 0}, {100, 36}});

    for (const char* said : {"Crime", "Drama", "Horror", "Sci-Fi"}) OUGHT(anywhere(shown, said));

    talcite::ui::Tick* drama = labeled<talcite::ui::Tick>(*genres, "Drama");

    OUGHT(drama != nullptr);

    if (drama != nullptr) drama->pick();

    talcite::ui::Button* ok = labeled<talcite::ui::Button>(*genres, "OK");

    OUGHT(ok != nullptr);

    if (ok != nullptr) ok->pick();

    OUGHT(one.modals()->current() == window);
    OUGHT(one.left()->filter().genres == std::vector<std::string>{"Drama"});
    SAME(names(*one.left()), (std::vector<std::string>{"Zz", "Solaris.mkv"}));
    OUGHT(anywhere(one.render({{0, 0}, {100, 36}}), "Drama"));

    // A mark switched off: no lens yet, so nothing passes.
    talcite::ui::Tick* tidy = labeled<talcite::ui::Tick>(*window, "in order");

    OUGHT(tidy != nullptr);

    if (tidy != nullptr) tidy->pick();

    OUGHT(one.left()->filter().dropped == std::set<twa::ui::Mark>{twa::ui::Mark::tidy});
    SAME(names(*one.left()), (std::vector<std::string>{}));

    // Cancel: the filter from before.
    talcite::ui::Button* cancel = labeled<talcite::ui::Button>(*window, "Cancel");

    OUGHT(cancel != nullptr);

    if (cancel != nullptr) cancel->pick();

    OUGHT(one.modals()->current() == nullptr);
    OUGHT(one.left()->filter() == twa::ui::Filter{});
    SAME(names(*one.left()).size(), std::size_t{4});

    // OK keeps what the window shows; Clear takes everything off.
    filter->pick();
    window = one.modals()->current();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    for (const char letter : std::string{"*.mkv"}) {
        talcite::ui::KeyEvent typed{talcite::ui::Key{static_cast<char32_t>(letter)}};

        OUGHT(one.dispatch(typed));
    }

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(one.dispatch(enter));
    OUGHT(one.modals()->current() == nullptr);
    SAME(one.left()->filter().pattern, std::string{"*.mkv"});
    OUGHT(anywhere(one.render({{0, 0}, {100, 36}}), "1 of 4 · *.mkv"));

    filter->pick();
    window = one.modals()->current();

    OUGHT(window != nullptr);

    if (window == nullptr) return;

    talcite::ui::Button* clear = labeled<talcite::ui::Button>(*window, "Clear");

    OUGHT(clear != nullptr);

    if (clear != nullptr) clear->pick();

    OUGHT(one.modals()->current() == nullptr);
    OUGHT(one.left()->filter().pattern.empty());
    OUGHT(!one.left()->filtered());
    SAME(names(*one.left()).size(), std::size_t{4});
}

// --- F5–F8 --------------------------------------------------------------------------------------

namespace {

// The first field under the node: the destination field in the F5 and F6 windows.
talcite::ui::Field* fielded(talcite::ui::Node& under) {
    if (auto* one = dynamic_cast<talcite::ui::Field*>(&under)) return one;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Field* found = fielded(*under.children()[at])) return found;

    return nullptr;
}

// Waits for the clash window, which comes after a turn of the loop: whether the destination exists
// is found out on the pool, not on the loop's thread.
bool clashed(talcite::Loop& loop, twa::ui::Panels& one) {
    return awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "already has a file named"); });
}

// Waits for the clash window about the named file.
bool clashed_over(talcite::Loop& loop, twa::ui::Panels& one, const std::string& name) {
    return awaited(loop, [&one, name] {
        return one.modals()->current() != nullptr && anywhere(one.render({{0, 0}, {80, 24}}), "a file named “" + name + "”");
    });
}

// The whole content of a file.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    std::ostringstream held;

    held << input.rdbuf();

    return held.str();
}

// Whether the panel lists an entry with the given name.
bool listed(const twa::ui::Panel& one, const char* name) {
    for (const Entry& each : one.entries())
        if (each.where.filename() == name) return true;

    return false;
}

}

// A new visit of the panel cancels the previous one, and the interruption is not a failure: the first
// visit went to a folder that does not exist, and had it finished, an error window would appear. The
// panel stays where it went last.
TRIAL("Screen: a new visit cancels the previous one without an error window") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where / "nie ma takiego");
    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    settled(loop, 30);

    OUGHT(one.modals()->current() == nullptr);
    SAME(one.left()->where(), where);
}

TRIAL("Screen: F7 makes a folder and the panel sees it") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    pressed(one, talcite::ui::Code::f7);

    OUGHT(one.modals()->current() != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Enter directory name:"));

    typed(one, "nowy");
    pressed(one, talcite::ui::Code::enter);

    OUGHT(one.modals()->current() == nullptr);
    OUGHT(awaited(loop, [&one] { return listed(*one.left(), "nowy"); }));
    OUGHT(stdfs::is_directory(where / "nowy"));

    // An empty name does nothing: neither a folder nor an error window after a turn of the loop; the
    // same goes for Esc.
    pressed(one, talcite::ui::Code::f7);
    pressed(one, talcite::ui::Code::enter);
    OUGHT(one.modals()->current() == nullptr);

    settled(loop);

    OUGHT(one.modals()->current() == nullptr);

    pressed(one, talcite::ui::Code::f7);
    typed(one, "drugi");
    pressed(one, talcite::ui::Code::escape);
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(!stdfs::exists(where / "drugi"));

    // Spaces at the end of a name are cut off, in every part of it, since Windows Explorer cannot
    // handle such a name; a name of spaces alone makes nothing.
    pressed(one, talcite::ui::Code::f7);
    typed(one, "trzeci  /czwarty ");
    pressed(one, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [&where] { return stdfs::is_directory(where / "trzeci" / "czwarty"); }));
    OUGHT(spelled_in(where, "trzeci") && !spelled_in(where, "trzeci  "));
    OUGHT(spelled_in(where / "trzeci", "czwarty") && !spelled_in(where / "trzeci", "czwarty "));

    pressed(one, talcite::ui::Code::f7);
    typed(one, "   ");
    pressed(one, talcite::ui::Code::enter);

    settled(loop);

    OUGHT(one.modals()->current() == nullptr);
}

TRIAL("Screen: F8 asks and deletes, No and Esc keep, on .. nothing") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    // On `..`, F8 does nothing.
    pressed(one, talcite::ui::Code::f8);
    OUGHT(one.modals()->current() == nullptr);

    // Row 2: plik.txt. The question carries the name, and No leaves the file.
    one.left()->table()->which(2);
    pressed(one, talcite::ui::Code::f8);
    OUGHT(one.modals()->current() != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Delete file"));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "\"plik.txt\"?"));

    // Deleting goes through the pool, so "leaves the file" is checked after turns of the loop, not at
    // once.
    pressed(one, U'N');
    OUGHT(one.modals()->current() == nullptr);
    settled(loop);
    OUGHT(stdfs::exists(where / "plik.txt"));

    pressed(one, talcite::ui::Code::f8);
    pressed(one, talcite::ui::Code::escape);
    OUGHT(one.modals()->current() == nullptr);
    settled(loop);
    OUGHT(stdfs::exists(where / "plik.txt"));

    // Yes deletes, and the panel is read again. No window stands while the pool deletes: the
    // progress is in the hint line.
    pressed(one, talcite::ui::Code::f8);
    pressed(one, U'Y');
    OUGHT(awaited(loop, [&one] { return one.modals()->current() == nullptr && !listed(*one.left(), "plik.txt"); }));
    OUGHT(!stdfs::exists(where / "plik.txt"));

    // A folder: a different question, the same result.
    one.left()->table()->which(1);
    pressed(one, talcite::ui::Code::f8);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Delete directory"));
    pressed(one, U'Y');
    OUGHT(awaited(loop, [&one] { return !listed(*one.left(), "podkatalog"); }));
    OUGHT(!stdfs::exists(where / "podkatalog"));
}

// The kind named in the question comes from the entry itself, also when it is selected, so a single
// selected folder is asked about as a folder.
TRIAL("Screen: one selected folder is a folder in the F8, F5 and F6 questions") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    // Rows: `..`, podkatalog, plik.txt. The folder is selected and the cursor is on the file.
    one.left()->table()->which(1);
    one.left()->flip();
    one.left()->table()->which(2);

    pressed(one, talcite::ui::Code::f8);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Delete directory"));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "\"podkatalog\"?"));
    pressed(one, talcite::ui::Code::escape);
    OUGHT(one.modals()->current() == nullptr);

    pressed(one, talcite::ui::Code::f5);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Copy directory \"podkatalog\" to:"));
    pressed(one, talcite::ui::Code::escape);

    pressed(one, talcite::ui::Code::f6);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Move directory \"podkatalog\" to:"));
    pressed(one, talcite::ui::Code::escape);

    OUGHT(one.modals()->current() == nullptr);
    OUGHT(stdfs::exists(where / "podkatalog"));
}

// A job shows its progress in the hint line, not in a window: which entry out of how many, the
// bytes once the pool has weighed them and the bar of the whole job. Until the job takes them, its
// entries wait, dimmed, their marks gone with them into the job. A question about a conflict is the
// only window, and Esc on it ends the job without marking the entry it left undone again.
TRIAL("Screen: F5 shows its progress in the hint line, and Esc on a question ends the job") {
    twa::Settings settings;

    // Copying, not a drop with a plan: the job joins the queue at once, so the trial sees its
    // entries wait before the loop turns.
    settings.set("panel", "guard", 0);
    settings.set("shelf", "drop", std::string{"copy"});

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nooked("twa-postep");

    std::error_code why;

    stdfs::create_directories(where / "cel", why);

    std::ofstream{where / "a.txt"} << "aaaaaaa";
    std::ofstream{where / "b.txt"} << "bbbbbbbbbbbbbbbbbbbbbbb";
    std::ofstream{where / "cel" / "b.txt"} << "old";

    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(awaited(loop, [&one, where] { return one.right()->where() == where / "cel"; }));

    (void)one.render({{0, 0}, {80, 24}});

    // The left panel: `..`, cel, a.txt (7 bytes), b.txt (23 bytes). Both files are marked.
    one.left()->table()->which(2);
    pressed(one, talcite::ui::Code::insert);
    pressed(one, talcite::ui::Code::insert);
    SAME(one.left()->marked().size(), std::size_t{2});

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    // The job has not started either entry yet: both wait, dimmed, and their marks went with them
    // into the job.
    OUGHT(one.left()->queued(where / "a.txt") && one.left()->queued(where / "b.txt"));
    OUGHT(one.left()->marked().empty());

    // a.txt goes over at once; b.txt exists in the target, so the clash window comes. It is the
    // only window: there is none beneath it. Neither waits now: a.txt is done, b.txt is under way.
    OUGHT(clashed(loop, one));
    OUGHT(stdfs::exists(where / "cel" / "a.txt"));
    OUGHT(!one.left()->queued(where / "a.txt") && !one.left()->queued(where / "b.txt"));

    // The hint line, one row above the command line, speaks of the second entry of two. The pool
    // weighs the entries meanwhile; once it has, the bytes follow (seven of thirty), and the bar
    // counts by weight: a.txt weighs its 7 bytes and one step, b.txt its 23 bytes and one step, so
    // the bar stands at 8 of 32, not at one entry of two.
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "7 B of 30 B"); }));

    const Snapshot told = one.render({{0, 0}, {80, 24}});

    OUGHT(read(told, 21).find("Copying 2/2") != std::string::npos);
    OUGHT(read(told, 21).find("25%") != std::string::npos);
    OUGHT(one.hauling());

    pressed(one, talcite::ui::Code::escape);

    OUGHT(awaited(loop, [&one] { return one.modals()->current() == nullptr && !one.hauling(); }));
    SAME(inside(where / "cel" / "b.txt"), std::string{"old"});

    // The job is over, so the hint line is the panel's again, and nothing is marked: the file not
    // copied is told by the job's end, not by a mark that would take it into the next operation.
    OUGHT(read(one.render({{0, 0}, {80, 24}}), 21).find("Copying") == std::string::npos);
    OUGHT(one.left()->marked().empty());
}

namespace {

// The first button with this text under the node, or null.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

}

// A question that comes by itself, here from the queue in the middle of copying, does not take a key
// meant for something else: for a moment after it is first shown, keys go nowhere and its buttons
// are dimmed, so a click goes nowhere either. The moment starts with the first frame that shows the
// window, not when it opens, so a question that came while nothing was drawn still waits once it
// is seen. Afterwards the button that had the focus has it again, and Enter answers. A question the
// user asked for (F8 and its Yes) answers at once; other trials press it without waiting. The
// moment is measured on the screen's clock, here a manual one, so the trial does not wait for it.
TRIAL("Screen: a question from the queue holds its answers for a moment after it is shown") {
    twa::Settings settings;

    settings.set("panel", "guard", 300);

    talcite::Loop loop;
    talcite::ManualClock time;

    twa::ui::Panels one{settings, {}, {}, {}, {}, {}, time};

    const stdfs::path where = nooked("twa-zwloka");

    std::error_code why;

    stdfs::create_directories(where / "cel", why);

    std::ofstream{where / "a.txt"} << "nowy";
    std::ofstream{where / "cel" / "a.txt"} << "stary";

    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(awaited(loop, [&one, where] { return one.right()->where() == where / "cel"; }));

    (void)one.render({{0, 0}, {80, 24}});

    // Rows: `..`, cel, a.txt.
    one.left()->table()->which(2);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    // The question opens while nothing is drawn, and it waits longer than the moment unseen.
    OUGHT(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    time.advance(std::chrono::milliseconds{400});

    OUGHT(one.withholding());

    OUGHT(clashed(loop, one));

    talcite::ui::Button* overwrite = button(*one.modals()->current(), "Replace");

    OUGHT(overwrite != nullptr && !overwrite->enabled());

    // Typing goes nowhere: neither a letter of a button, nor Enter, nor Esc answers.
    pressed(one, U'S');
    pressed(one, talcite::ui::Code::enter);
    pressed(one, talcite::ui::Code::escape);

    OUGHT(one.modals()->current() != nullptr);
    OUGHT(one.hauling());

    // The real clock does not count here: only the screen's clock lifts the guard.
    OUGHT(one.withholding());

    time.advance(std::chrono::milliseconds{300});

    OUGHT(!one.withholding());

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(overwrite->enabled());

    // Skip had the focus when the question opened, so Enter now skips: Enter pressed out of habit
    // loses nothing.
    pressed(one, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));
    OUGHT(inside(where / "cel" / "a.txt") != "nowy");
}

namespace {

// A folder with a.txt, b.txt and an empty cel, the left panel in it and the right one in cel, both
// files marked. A drop into a library is switched off, so F5 queues its job at once, without asking
// the pool first whether the target lies in a library.
stdfs::path queued(talcite::Loop& loop, twa::ui::Panels& one, twa::Settings& settings, std::string_view name) {
    settings.set("shelf", "drop", std::string{"copy"});

    const stdfs::path where = nooked(name);

    std::error_code why;

    stdfs::create_directories(where / "cel", why);

    std::ofstream{where / "a.txt"} << "aaa";
    std::ofstream{where / "b.txt"} << "bbb";

    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(awaited(loop, [&one, where] { return one.right()->where() == where / "cel"; }));

    (void)one.render({{0, 0}, {80, 24}});

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    return where;
}

// The Stop item of the File menu.
const talcite::ui::MenuItem* stopping(const twa::ui::Panels& one) {
    return dynamic_cast<const talcite::ui::MenuItem*>(one.menubar()->menus()[1]->children()[11].get());
}

}

// Jobs go one after another, in the order they came. Copying and then deleting one of the copied
// files, queued before the loop turns even once, copies first and deletes after: side by side, the
// deletion could take the file from under the copy. The copy took the marks off, so F8 goes for the
// entry under the cursor. The hint line counts the job that waits, and the File menu's Stop is live
// only while something runs.
TRIAL("Screen: copying and then deleting the source wait in one queue and go in that order") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = queued(loop, one, settings, "twa-kolejnosc");

    OUGHT(stopping(one) != nullptr && !stopping(one)->enabled());

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);
    OUGHT(one.left()->marked().empty());

    // Row 3: b.txt, after `..`, cel and a.txt.
    one.left()->table()->which(3);
    pressed(one, talcite::ui::Code::f8);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "\"b.txt\"?"));
    pressed(one, U'Y');

    const std::string told = read(one.render({{0, 0}, {80, 24}}), 21);

    OUGHT(told.find("Copying 1/2") != std::string::npos);
    OUGHT(told.find("+1 waiting") != std::string::npos);
    OUGHT(one.hauling());
    OUGHT(stopping(one)->enabled());

    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    SAME(inside(where / "cel" / "a.txt"), std::string{"aaa"});
    SAME(inside(where / "cel" / "b.txt"), std::string{"bbb"});
    SAME(inside(where / "a.txt"), std::string{"aaa"});
    OUGHT(!stdfs::exists(where / "b.txt"));
    OUGHT(!stopping(one)->enabled());

    OUGHT(awaited(loop, [&one] { return !listed(*one.left(), "b.txt"); }));
    OUGHT(listed(*one.left(), "a.txt"));
    OUGHT(one.left()->marked().empty());
}

// Stop asks first and names how many jobs wait, since they go too. No leaves everything running; Yes
// drops the waiting jobs and ends the running one, here before it copied anything.
TRIAL("Screen: Stop asks, No goes on, Yes drops the waiting jobs and ends the running one") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = queued(loop, one, settings, "twa-przerwanie");

    // With nothing running, Stop has nothing to ask about.
    pressed(one, U'x', talcite::ui::Mods{.ctrl = true});
    pressed(one, U'a');
    OUGHT(one.modals()->current() == nullptr);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);
    one.left()->table()->which(3);
    pressed(one, talcite::ui::Code::f8);
    pressed(one, U'Y');

    pressed(one, U'x', talcite::ui::Mods{.ctrl = true});
    pressed(one, U'a');

    Snapshot asked = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(asked, "Stop the running file operation?"));
    OUGHT(anywhere(asked, "Dropped from the queue as well: 1"));

    pressed(one, U'N');
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(one.hauling());

    pressed(one, U'x', talcite::ui::Mods{.ctrl = true});
    pressed(one, U'a');
    pressed(one, U'Y');

    OUGHT(!one.hauling());
    OUGHT(read(one.render({{0, 0}, {80, 24}}), 21).find("Copying") == std::string::npos);

    // The copy was stopped before its first file and the deletion never started: the pool may still
    // answer the copy's first question, but nobody acts on the answer.
    settled(loop);

    OUGHT(stdfs::exists(where / "a.txt"));
    OUGHT(stdfs::exists(where / "b.txt"));
    OUGHT(!stdfs::exists(where / "cel" / "a.txt"));
    OUGHT(!stdfs::exists(where / "cel" / "b.txt"));

    // The marks went with the copy into the queue and do not come back with Stop.
    OUGHT(one.left()->marked().empty());
}

// Quitting while jobs run asks first and names them: the copy at its first entry and the deletion
// waiting behind it. Cancel leaves everything running. Stop and quit drops the deletion and ends
// the copy before its next entry; it had not reached one yet, so nothing was copied. Meanwhile a
// window says what twa waits for, F10 again does nothing, and once the queue is idle the window
// goes and the program quits.
TRIAL("Screen: F10 while jobs run names them, Cancel goes on, Stop and quit ends them safely") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = queued(loop, one, settings, "twa-wyjscie");

    int ended = 0;

    const talcite::ui::Hook heard_quit = one.on<twa::ui::QuitEvent>([&ended](twa::ui::QuitEvent&) {
        ++ended;

        return true;
    });

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    // Row 3: b.txt, after `..`, cel and a.txt.
    one.left()->table()->which(3);
    pressed(one, talcite::ui::Code::f8);
    pressed(one, U'Y');

    pressed(one, talcite::ui::Code::f10);

    const Snapshot asked = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(asked, "Quit twa?"));
    OUGHT(anywhere(asked, "• copying 2 items into “cel” — now 1 of 2"));
    OUGHT(anywhere(asked, "• deleting “b.txt” — waiting"));
    OUGHT(anywhere(asked, "Quitting stops them safely"));
    OUGHT(!anywhere(asked, "a command in the terminal"));

    pressed(one, talcite::ui::Code::escape);
    SAME(ended, 0);
    OUGHT(one.hauling());
    OUGHT(one.modals()->current() == nullptr);

    pressed(one, talcite::ui::Code::f10);
    pressed(one, U'S');
    SAME(ended, 0);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Quitting…"));
    OUGHT(!anywhere(one.render({{0, 0}, {80, 24}}), "+1 waiting"));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Stopping safely: copying 2 items into “cel”."));

    const talcite::ui::Modal* waiting = one.modals()->current();

    pressed(one, talcite::ui::Code::f10);
    OUGHT(one.modals()->current() == waiting);

    pressed(one, talcite::ui::Code::escape);
    OUGHT(one.modals()->current() == waiting);

    OUGHT(awaited(loop, [&ended] { return ended == 1; }));
    OUGHT(!one.hauling());
    OUGHT(one.modals()->current() == nullptr);

    settled(loop);

    SAME(ended, 1);
    OUGHT(!stdfs::exists(where / "cel" / "a.txt"));
    OUGHT(!stdfs::exists(where / "cel" / "b.txt"));
    OUGHT(stdfs::exists(where / "a.txt"));
    OUGHT(stdfs::exists(where / "b.txt"));
}

// The entry under way when the person quits is not cut short: the copy of a.txt ends whole, and
// b.txt, the next one, never starts and waits no longer.
TRIAL("Screen: Stop and quit lets the entry under way finish and starts no other") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = queued(loop, one, settings, "twa-wyjscie-w-trakcie");

    int ended = 0;

    const talcite::ui::Hook heard_quit = one.on<twa::ui::QuitEvent>([&ended](twa::ui::QuitEvent&) {
        ++ended;

        return true;
    });

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [&one, &where] { return !one.left()->queued(where / "a.txt") && one.left()->busy(where / "a.txt"); }));

    pressed(one, talcite::ui::Code::f10);
    { const Snapshot dbg = one.render({{0, 0}, {80, 24}}); for (int y = 0; y < 24; ++y) std::fprintf(stderr, "%s\n", read(dbg, y).c_str()); }
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "• copying 2 items into “cel” — now 1 of 2"));

    pressed(one, U'S');
    SAME(ended, 0);

    OUGHT(awaited(loop, [&ended] { return ended == 1; }));

    settled(loop);

    std::string copied;

    std::getline(std::ifstream{where / "cel" / "a.txt"}, copied);

    SAME(copied, std::string{"aaa"});
    OUGHT(!stdfs::exists(where / "cel" / "b.txt"));
    OUGHT(stdfs::exists(where / "b.txt"));
    OUGHT(!one.left()->busy(where / "b.txt"));
}

TRIAL("Screen: F5 copies to the other panel's folder, F6 moves, an existing target gives a message") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "cel", why);

    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(awaited(loop, [&one, where] { return one.right()->where() == where / "cel"; }));

    (void)one.render({{0, 0}, {80, 24}});

    // The left panel: `..`, cel, podkatalog, plik.txt.
    one.left()->table()->which(3);
    SAME(talcite::fs::to_string(one.left()->current()->where.filename()), std::string{"plik.txt"});

    pressed(one, talcite::ui::Code::f5);
    OUGHT(one.modals()->current() != nullptr);

    const Snapshot asked = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(asked, "Copy file \"plik.txt\" to:"));

    // The destination is checked in the field, not on the screen: the long path of the temporary
    // folder on Windows (C:\Users\…\AppData\Local\Temp\…) does not fit in the field and scrolls out
    // of view.
    const talcite::ui::Field* aim = fielded(*one.modals()->current());

    OUGHT(aim != nullptr);
    SAME(aim->text(), talcite::fs::to_string(where / "cel"));

    // The entry shows in the right panel while the copy still runs, so the trial waits for the job
    // to end: a source changed before the copy reads it would arrive whole, and the second copy
    // would find its twin.
    pressed(one, talcite::ui::Code::enter);
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(awaited(loop, [&one] { return listed(*one.right(), "plik.txt") && !one.hauling(); }));
    SAME(inside(where / "cel" / "plik.txt"), std::string{"abc"});
    OUGHT(stdfs::exists(where / "plik.txt"));

    // The second time the destination exists, and the source has changed meanwhile: the clash
    // window comes instead of a message, because existence is checked before anything moves. The
    // pool does the check, so the window appears after a turn of the loop. Esc touches nothing.
    std::ofstream{where / "plik.txt"} << "abcd";

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);
    OUGHT(clashed(loop, one));
    pressed(one, talcite::ui::Code::escape);

    // A move asks about an existing destination just like a copy; only the destination is never
    // deleted.
    one.left()->table()->which(3);
    pressed(one, talcite::ui::Code::f6);
    pressed(one, talcite::ui::Code::enter);
    OUGHT(clashed(loop, one));
    pressed(one, talcite::ui::Code::escape);
    OUGHT(stdfs::exists(where / "plik.txt"));

    // F6: the moved file disappears from the source and appears in the destination; both panels are
    // read again.
    one.left()->table()->which(2);
    SAME(talcite::fs::to_string(one.left()->current()->where.filename()), std::string{"podkatalog"});

    pressed(one, talcite::ui::Code::f6);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Move directory \"podkatalog\" to:"));
    pressed(one, talcite::ui::Code::enter);
    OUGHT(awaited(loop, [&one] {
        return listed(*one.right(), "podkatalog") && !listed(*one.left(), "podkatalog");
    }));
    OUGHT(stdfs::exists(where / "cel" / "podkatalog" / "wewnatrz.md"));
    OUGHT(!stdfs::exists(where / "podkatalog"));
}

// A relative target counts from the active panel, as in F7 and in Midnight Commander, not from the
// program's working folder: a bare name under F6 renames in place, and the name of a folder beside
// the file under F5 copies into that folder.
TRIAL("Screen: a relative F5 or F6 target counts from the active panel, a bare name renames in place") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "cel", why);

    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(awaited(loop, [&one, where] { return one.right()->where() == where / "cel"; }));
    OUGHT(stdfs::current_path(why) != where);

    (void)one.render({{0, 0}, {80, 24}});

    // The left panel: `..`, cel, podkatalog, plik.txt.
    one.left()->table()->which(3);

    pressed(one, talcite::ui::Code::f5);
    fielded(*one.modals()->current())->text("podkatalog");
    pressed(one, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [where] { return stdfs::exists(where / "podkatalog" / "plik.txt"); }));
    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    one.left()->table()->which(3);
    SAME(talcite::fs::to_string(one.left()->current()->where.filename()), std::string{"plik.txt"});

    pressed(one, talcite::ui::Code::f6);
    fielded(*one.modals()->current())->text("nowy.txt");
    pressed(one, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [&one] { return listed(*one.left(), "nowy.txt") && !listed(*one.left(), "plik.txt"); }));
    SAME(inside(where / "nowy.txt"), std::string{"abc"});
    OUGHT(!stdfs::exists(where / "cel" / "nowy.txt"));
}

// --- Selection ----------------------------------------------------------------------------------

// The panel knows what an action works on: the selected entries, or without a selection the entry
// under the cursor, never `..`.
TRIAL("Panel: targets are the selected entries, or else the current one, never ..") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("a.txt", Kind::file), made("b.txt", Kind::file), made("kat", Kind::folder)});

    (void)top.render({{0, 0}, {40, 10}});

    // Rows: `..`, kat, a.txt, b.txt. On `..` there is nothing to act on.
    one->table()->which(0);
    OUGHT(one->targets().empty());

    one->table()->which(2);
    SAME(one->targets().size(), std::size_t{1});
    SAME(talcite::fs::to_string(one->targets().front()->where.filename()), std::string{"a.txt"});

    // The selected entries win over the current one. A row chosen directly in the table is no mark,
    // `..` least of all: the panel keeps the marks, and the table only shows them.
    one->table()->which(1);
    one->flip();
    one->table()->which(3);
    one->flip();
    one->table()->chosen().add(0);
    one->table()->chosen().add(2);

    const std::vector<const Entry*> marked = one->targets();

    SAME(marked.size(), std::size_t{2});
    SAME(talcite::fs::to_string(marked[0]->where.filename()), std::string{"kat"});
    SAME(talcite::fs::to_string(marked[1]->where.filename()), std::string{"b.txt"});

    // In the root `..` exists too (it leads to This computer) and is not a target either; the entry
    // below it is.
    talcite::ui::Root other;

    const auto root = shown(other, {made("a.txt", Kind::file)}, "/");

    (void)other.render({{0, 0}, {40, 10}});

    root->table()->which(0);
    SAME(root->targets().size(), std::size_t{0});

    root->table()->which(1);
    SAME(root->targets().size(), std::size_t{1});
}

TRIAL("Panel: flipping toggles the selection and moves down, .. is never selected, the footer counts") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("a.txt", 100), sized("b.txt", 2000), made("kat", Kind::folder)});

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();

    OUGHT(one->marked().empty());
    SAME(one->footer(), std::string{""});

    // On `..` nothing gets selected, also not in the table, which would paint it as selected, but the
    // cursor moves down.
    one->flip();
    OUGHT(one->marked().empty());
    OUGHT(!one->table()->chosen().contains(0));
    SAME(*one->table()->which(), std::size_t{1});

    // Selected from outside, directly in the table, `..` still does not count as selected.
    one->table()->chosen().add(0);

    OUGHT(one->marked().empty());

    one->table()->chosen().remove(0);

    // Inverting skips `..` too, in the table and not only in `marked()`, since the table would paint
    // it as selected. Two inversions return to the state before.
    one->invert();

    OUGHT(!one->table()->chosen().contains(0));
    SAME(one->marked().size(), std::size_t{3});

    one->invert();

    OUGHT(one->marked().empty());

    // Rows: `..`, kat, a.txt, b.txt.
    one->flip();
    one->flip();

    SAME(one->marked().size(), std::size_t{2});
    SAME(talcite::fs::to_string(one->marked()[0]->where.filename()), std::string{"kat"});
    SAME(talcite::fs::to_string(one->marked()[1]->where.filename()), std::string{"a.txt"});
    SAME(one->footer(), std::string{"100 in 2 files"});

    // Once more on the same entry: deselects it.
    one->table()->which(2);

    one->flip();
    SAME(one->marked().size(), std::size_t{1});
    SAME(one->footer(), std::string{"0 in 1 file"});

    // Large numbers with thousands separated by spaces.
    one->table()->which(3);

    one->flip();
    SAME(one->footer(), std::string{"2,000 in 2 files"});

    // It is drawn in the bottom edge.
    OUGHT(read(top.render({{0, 0}, {40, 10}}), 9).find("2,000 in 2 files") != std::string::npos);
}

// A mark stays on its entry while a filter hides it, as in Midnight Commander: the footer counts
// and the actions take only the marks in view, and the hidden one comes back with its entry. A new
// order moves the marks with their entries; a refresh that no longer finds an entry drops its mark.
TRIAL("Panel: a mark the filter hides stays on its entry and comes back with it") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("a.txt", 100), sized("b.mkv", 2000), sized("c.txt", 30)});

    (void)top.render({{0, 0}, {40, 10}});

    // Rows: `..`, a.txt, b.mkv, c.txt.
    one->table()->which(1);
    one->flip();
    one->flip();

    SAME(one->footer(), std::string{"2,100 in 2 files"});

    one->filter(twa::ui::Filter{"*.txt"});

    // Rows: `..`, a.txt, c.txt.
    SAME(one->entries().size(), std::size_t{3});
    SAME(one->marked().size(), std::size_t{1});
    SAME(one->targets().size(), std::size_t{1});
    OUGHT(one->footer().starts_with("100 in 1 file"));
    OUGHT(one->table()->chosen().contains(1) && !one->table()->chosen().contains(2));

    // Marking what is in view leaves the hidden mark alone.
    one->invert();

    SAME(one->marked().size(), std::size_t{1});
    SAME(talcite::fs::to_string(one->marked().front()->where.filename()), std::string{"c.txt"});

    one->filter(twa::ui::Filter{});

    SAME(one->marked().size(), std::size_t{2});
    SAME(talcite::fs::to_string(one->marked()[0]->where.filename()), std::string{"b.mkv"});
    SAME(talcite::fs::to_string(one->marked()[1]->where.filename()), std::string{"c.txt"});
    SAME(one->footer(), std::string{"2,030 in 2 files"});
    OUGHT(one->table()->chosen().contains(2) && one->table()->chosen().contains(3));

    // A new order: the rows change places, the marks go with their entries.
    one->sort(twa::ui::Sort{twa::ui::Order::size, false});

    SAME(one->marked().size(), std::size_t{2});

    for (std::size_t at = 1; at < one->entries().size(); ++at)
        SAME(one->table()->chosen().contains(at), one->entries()[at].where.filename() != stdfs::path{"a.txt"});

    // The same folder read again without b.mkv: its mark goes, and it does not come back with a new
    // b.mkv.
    one->hold(stdfs::path{"/dom"}, {sized("a.txt", 100), sized("c.txt", 30)});

    SAME(one->marked().size(), std::size_t{1});
    SAME(one->footer(), std::string{"30 in 1 file"});

    one->hold(stdfs::path{"/dom"}, {sized("a.txt", 100), sized("b.mkv", 5), sized("c.txt", 30)});

    SAME(one->marked().size(), std::size_t{1});

    // A file operation done with an entry takes its mark off, in the table too.
    one->unmark(stdfs::path{"/dom"} / "c.txt");

    OUGHT(one->marked().empty());
    OUGHT(one->table()->chosen().empty());
    SAME(one->footer(), std::string{""});

    one->table()->which(1);
    one->flip();

    // Another folder takes every mark with it, also hidden ones.
    one->filter(twa::ui::Filter{"*.mkv"});
    one->hold(stdfs::path{"/inne"}, {sized("a.txt", 1)});
    one->filter(twa::ui::Filter{});
    one->hold(stdfs::path{"/dom"}, {sized("a.txt", 100), sized("b.mkv", 5), sized("c.txt", 30)});

    OUGHT(one->marked().empty());
}

// Marking with the keyboard beyond Insert, as in Midnight Commander: Shift with an arrow toggles
// and moves, Shift with End marks everything down to the end, Ctrl+T is Insert for keyboards
// without one, and Ctrl+A marks every entry. `..` is never marked.
TRIAL("Screen: Shift with the cursor keys, Ctrl+T and Ctrl+A mark in the panel") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nooked("twa-zaznaczanie-klawisze");

    for (const char* name : {"a.txt", "b.txt", "c.txt", "d.txt"}) std::ofstream{where / name} << "x";

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    // `..`, a.txt, b.txt, c.txt, d.txt; the cursor on `..`.
    one.left()->table()->which(0);

    pressed(one, talcite::ui::Code::down, talcite::ui::Mods{.shift = true});
    pressed(one, talcite::ui::Code::down, talcite::ui::Mods{.shift = true});
    pressed(one, talcite::ui::Code::down, talcite::ui::Mods{.shift = true});
    SAME(one.left()->marked().size(), std::size_t{2});
    SAME(*one.left()->table()->which(), std::size_t{3});

    // Going back up toggles each row before leaving it: c.txt goes in, b.txt goes out.
    pressed(one, talcite::ui::Code::up, talcite::ui::Mods{.shift = true});
    pressed(one, talcite::ui::Code::up, talcite::ui::Mods{.shift = true});
    SAME(one.left()->marked().size(), std::size_t{2});
    SAME(talcite::fs::to_string(one.left()->marked()[0]->where.filename()), std::string{"a.txt"});
    SAME(talcite::fs::to_string(one.left()->marked()[1]->where.filename()), std::string{"c.txt"});

    // From b.txt, unmarked, Shift+End marks b.txt to d.txt.
    one.left()->table()->which(2);
    pressed(one, talcite::ui::Code::end, talcite::ui::Mods{.shift = true});
    SAME(one.left()->marked().size(), std::size_t{4});
    SAME(*one.left()->table()->which(), std::size_t{4});

    // Ctrl+T toggles like Insert and steps down.
    one.left()->table()->which(1);
    pressed(one, U't', talcite::ui::Mods{.ctrl = true});
    SAME(one.left()->marked().size(), std::size_t{3});
    SAME(*one.left()->table()->which(), std::size_t{2});

    // Ctrl+A marks all four, never `..`.
    pressed(one, U'a', talcite::ui::Mods{.ctrl = true});
    SAME(one.left()->marked().size(), std::size_t{4});
    SAME(one.left()->footer(), std::string{"4 in 4 files"});
}

TRIAL("Panel: mark by pattern, invert, the selection survives sorting and refresh by name") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("a.txt", 1), sized("b.md", 2), sized("c.txt", 3),
                                 made("kat", Kind::folder)},
                           "/");

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one->mark(how, true);

    SAME(one->marked().size(), std::size_t{2});
    SAME(talcite::fs::to_string(one->marked()[0]->where.filename()), std::string{"a.txt"});

    // `only` skips folders when selecting, unlike the filter, which lets them through.
    how.pattern = "*";
    one->mark(how, true);
    SAME(one->marked().size(), std::size_t{3});

    how.only = false;
    one->mark(how, true);
    SAME(one->marked().size(), std::size_t{4});

    how.pattern = "*.md";
    one->mark(how, false);
    SAME(one->marked().size(), std::size_t{3});

    one->invert();
    SAME(one->marked().size(), std::size_t{1});
    SAME(talcite::fs::to_string(one->marked()[0]->where.filename()), std::string{"b.md"});


    // Sorting rearranges the rows, and the selection follows the name.
    twa::ui::Sort order;

    order.reverse = true;
    one->sort(order);
    SAME(one->marked().size(), std::size_t{1});
    SAME(talcite::fs::to_string(one->marked()[0]->where.filename()), std::string{"b.md"});

    // New content with the same name is selected; without it, nothing is.
    one->hold(one->where(), {sized("b.md", 9), sized("z", 1)});
    SAME(one->marked().size(), std::size_t{1});
    SAME(talcite::fs::to_string(one->marked()[0]->where.filename()), std::string{"b.md"});

    one->hold(one->where(), {sized("z", 1)});
    OUGHT(one->marked().empty());
    SAME(one->footer(), std::string{""});
}

// A mark belongs to the directory it was made in. Another directory with an entry of the same name
// (every film folder has its poster) starts with nothing marked, so F8 there deletes nothing that
// was not marked there.
TRIAL("Panel: marks do not follow into another directory with the same names") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("poster.jpg", 1), sized("film.mkv", 2)}, "/");

    twa::ui::Filter how;

    how.pattern = "poster.jpg";
    one->mark(how, true);
    SAME(one->marked().size(), std::size_t{1});

    one->hold(stdfs::path{"/inny"}, {sized("poster.jpg", 3), sized("inny.mkv", 4)});
    OUGHT(one->marked().empty());
    SAME(one->footer(), std::string{""});
}

TRIAL("Screen: * inverts, + selects by pattern, F8 deletes the selected with a question giving the count") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "yy";

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    // *: everything except `..`, which is the folder and two files.
    pressed(one, U'*');
    SAME(one.left()->marked().size(), std::size_t{3});

    pressed(one, U'*');
    OUGHT(one.left()->marked().empty());

    // + with the pattern *.txt.
    pressed(one, U'+');
    OUGHT(one.modals()->current() != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Select"));

    // The field has its label, as in F5 and F7, and the focus starts in the field all the same.
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Pattern:"));

    // The field starts with *, and .txt is typed after it.
    typed(one, ".txt");
    pressed(one, talcite::ui::Code::enter);
    OUGHT(one.modals()->current() == nullptr);
    SAME(one.left()->marked().size(), std::size_t{2});

    // F8: "Delete 2 files?", and Yes deletes both.
    pressed(one, talcite::ui::Code::f8);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Delete 2 files?"));
    pressed(one, U'Y');
    OUGHT(awaited(loop, [&one] {
        return !listed(*one.left(), "plik.txt") && !listed(*one.left(), "drugi.txt");
    }));
    OUGHT(stdfs::exists(where / "podkatalog"));
    OUGHT(one.left()->marked().empty());
}

TRIAL("Screen: F5 copies the selected entries to the other panel's folder") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "cel", why);
    std::ofstream{where / "drugi.txt"} << "yy";

    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(awaited(loop, [&one, where] { return one.right()->where() == where / "cel"; }));

    (void)one.render({{0, 0}, {80, 24}});

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);
    SAME(one.left()->marked().size(), std::size_t{2});

    pressed(one, talcite::ui::Code::f5);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Copy 2 files to:"));
    pressed(one, talcite::ui::Code::enter);

    // The trial waits for the end of the job, not only for the files on the list: a copy still
    // finishing on the pool would otherwise write into the folder the next trial makes anew.
    OUGHT(awaited(loop, [&one] {
        return listed(*one.right(), "plik.txt") && listed(*one.right(), "drugi.txt") && !one.hauling();
    }));
    OUGHT(stdfs::exists(where / "plik.txt"));
    OUGHT(stdfs::exists(where / "cel" / "drugi.txt"));
}

// A job takes the marks off what it copies when it joins the queue, so moving to the other panel
// meanwhile changes nothing, and the panels read again after it do not bring them back. The mark in
// the destination, which nobody copied, stays.
TRIAL("Screen: the job unmarks what it copied in its panel, although another one is active now") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "cel", why);
    std::ofstream{where / "drugi.txt"} << "yy";
    std::ofstream{where / "cel" / "swoj.txt"} << "zz";

    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(awaited(loop, [&one, where] {
        return one.right()->where() == where / "cel" && listed(*one.right(), "swoj.txt");
    }));

    (void)one.render({{0, 0}, {80, 24}});

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);
    one.right()->mark(how, true);
    SAME(one.left()->marked().size(), std::size_t{2});
    SAME(one.right()->marked().size(), std::size_t{1});

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    // Before the queue finishes, the focus moves to the right panel.
    one.right()->table()->focus();
    SAME(one.active(), one.right());

    OUGHT(awaited(loop, [&one] {
        return listed(*one.right(), "plik.txt") && listed(*one.right(), "drugi.txt") && !one.hauling();
    }));

    // Both panels were read again (the source after the job, the destination after every file), and
    // a reading keeps the marks by name.
    settled(loop);

    OUGHT(one.left()->marked().empty());
    SAME(one.right()->marked().size(), std::size_t{1});
    SAME(talcite::fs::to_string(one.right()->marked().front()->where.filename()), std::string{"swoj.txt"});
}

// Both panels in one folder show the same entries, so joining the queue takes the mark off in both
// of them, and dims the entry in both.
TRIAL("Screen: an entry joining the queue loses its mark in both panels that show it") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);
    settings.set("shelf", "drop", std::string{"copy"});

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nooked("twa-oba-panele");

    std::error_code why;

    stdfs::create_directories(where / "cel", why);
    std::ofstream{where / "a.txt"} << "aaa";

    one.visit(one.left(), where);
    one.visit(one.right(), where);

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(awaited(loop, [&one] { return listed(*one.right(), "a.txt"); }));

    (void)one.render({{0, 0}, {80, 24}});

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);
    one.right()->mark(how, true);
    SAME(one.right()->marked().size(), std::size_t{1});

    pressed(one, talcite::ui::Code::f5);

    talcite::ui::Field* field = fielded(*one.modals()->current());

    OUGHT(field != nullptr);

    if (field != nullptr) field->text(talcite::fs::to_string(where / "cel"));

    pressed(one, talcite::ui::Code::enter);

    OUGHT(one.left()->queued(where / "a.txt") && one.right()->queued(where / "a.txt"));
    OUGHT(one.left()->marked().empty());
    OUGHT(one.right()->marked().empty());

    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));
    SAME(inside(where / "cel" / "a.txt"), std::string{"aaa"});
}

// --- The queue: overwriting and errors ----------------------------------------------------------

namespace {

// A folder with two files and a subfolder cel holding files with the same names.
stdfs::path twinned() {
    const stdfs::path made = stdfs::temp_directory_path() / "twa-kolejka";

    std::error_code why;

    stdfs::remove_all(made, why);
    stdfs::create_directories(made / "cel", why);

    std::ofstream{made / "a.txt"} << "nowy a";
    std::ofstream{made / "b.txt"} << "nowy b";
    std::ofstream{made / "cel" / "a.txt"} << "stary a";
    std::ofstream{made / "cel" / "b.txt"} << "stary b";

    return made;
}

// Puts the left panel in `where` and the right one in where/cel, and waits until both are read.
void twain(talcite::Loop& loop, twa::ui::Panels& one, const stdfs::path& where) {
    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(awaited(loop, [&one, where] { return one.right()->where() == where / "cel"; }));

    (void)one.render({{0, 0}, {80, 24}});
}

}

TRIAL("Screen: a clash shows both files, Skip skips, Replace replaces one, the rest ask separately") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    // The first one: the window names the folder and the file, and compares both: six bytes for the
    // new one, seven for the old. One more entry waits, so the window asks about the rest too.
    OUGHT(clashed_over(loop, one, "a.txt"));

    Snapshot asked = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(asked, "The folder “cel” already has a file named “a.txt”."));
    OUGHT(anywhere(asked, "NEW from twa-kolejka"));
    OUGHT(anywhere(asked, "THERE in cel"));
    OUGHT(row(asked, "Size      6 B").find("7 B") != std::string::npos);
    OUGHT(anywhere(asked, "Next clashes:"));

    pressed(one, U'S');

    // The second one asks separately: Skip applied to one file.
    OUGHT(clashed_over(loop, one, "b.txt"));

    pressed(one, U'R');

    OUGHT(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
    OUGHT(awaited(loop, [where] { return inside(where / "cel" / "b.txt") == "nowy b"; }));

    SAME(inside(where / "cel" / "a.txt"), std::string{"stary a"});

    // The file on disk is ready before the loop turns the continuation that ends the job, so the
    // check has to wait rather than ask at once. Neither file is marked: the marks went into the
    // job, and the skipped one would otherwise go into the next operation again.
    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));
    OUGHT(one.left()->marked().empty());
}

// While twa waits to quit, the entry under way asks nothing more: a clash inside the folder it
// merges would stand over the waiting window with nobody to answer it, so the job ends there as
// Abort would. The old file stays, and the program quits.
TRIAL("Screen: a clash in the folder under way while quitting is not asked, and the program quits") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nooked("twa-wyjscie-spor");

    std::error_code why;

    stdfs::create_directories(where / "dir", why);
    stdfs::create_directories(where / "cel" / "dir", why);

    std::ofstream{where / "dir" / "a.txt"} << "nowy a";
    std::ofstream{where / "cel" / "dir" / "a.txt"} << "stary a";

    twain(loop, one, where);

    int ended = 0;

    const talcite::ui::Hook heard_quit = one.on<twa::ui::QuitEvent>([&ended](twa::ui::QuitEvent&) {
        ++ended;

        return true;
    });

    // The left panel: `..`, cel, dir.
    one.left()->table()->which(2);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [&one, &where] { return !one.left()->queued(where / "dir") && one.left()->busy(where / "dir"); }));

    pressed(one, talcite::ui::Code::f10);
    pressed(one, U'S');

    OUGHT(awaited(loop, [&ended] { return ended == 1; }));
    OUGHT(one.modals()->current() == nullptr);

    settled(loop);

    SAME(ended, 1);
    SAME(inside(where / "cel" / "dir" / "a.txt"), std::string{"stary a"});
}

// The same holds for a failure: the source of the entry under way goes before the copy begins,
// and instead of the error window the job ends, nothing is copied, and the program quits.
TRIAL("Screen: a failure of the entry under way while quitting is not asked, and the program quits") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = queued(loop, one, settings, "twa-wyjscie-blad");

    int ended = 0;

    const talcite::ui::Hook heard_quit = one.on<twa::ui::QuitEvent>([&ended](twa::ui::QuitEvent&) {
        ++ended;

        return true;
    });

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [&one, &where] { return !one.left()->queued(where / "a.txt") && one.left()->busy(where / "a.txt"); }));

    pressed(one, talcite::ui::Code::f10);
    pressed(one, U'S');

    std::error_code why;

    stdfs::remove(where / "a.txt", why);

    OUGHT(awaited(loop, [&ended] { return ended == 1; }));
    OUGHT(one.modals()->current() == nullptr);

    settled(loop);

    SAME(ended, 1);
    OUGHT(!stdfs::exists(where / "cel" / "a.txt"));
    OUGHT(!stdfs::exists(where / "cel" / "b.txt"));
}

// Cancel beside the bar stops the running job, and the job waiting behind it starts; the hint line
// shows the label at its right end. Its key does the same, and does nothing while nothing runs.
TRIAL("Screen: Cancel beside the bar stops the running job, and the next one starts") {
    twa::Settings settings;

    // Copying, not a drop with a plan: the jobs join the queue at once, and the first does not
    // start its first entry before the loop turns.
    settings.set("panel", "guard", 0);
    settings.set("shelf", "drop", std::string{"copy"});

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nooked("twa-kolejka-anuluj");

    std::error_code why;

    stdfs::create_directories(where / "cel", why);

    std::ofstream{where / "a.txt"} << "aaa";
    std::ofstream{where / "b.txt"} << "bbb";
    std::ofstream{where / "c.txt"} << "ccc";

    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(awaited(loop, [&one, where] { return one.right()->where() == where / "cel"; }));

    (void)one.render({{0, 0}, {80, 24}});

    // The left panel: `..`, cel, a.txt, b.txt, c.txt. Three jobs, one entry each.
    for (const std::size_t at : {2, 3, 4}) {
        one.left()->table()->which(at);
        pressed(one, talcite::ui::Code::f5);
        pressed(one, talcite::ui::Code::enter);
    }

    // The hint line, one row above the command line, ends with the label.
    const Snapshot shown = one.render({{0, 0}, {80, 24}});
    const std::string line = read(shown, 21);

    OUGHT(line.find("[Cancel]") != std::string::npos);
    OUGHT(line.find("+2 waiting") != std::string::npos);

    // A click on it: a.txt never goes, and the job of b.txt takes its turn at once, before its
    // first entry starts; the key stops that one, and c.txt goes.
    talcite::ui::ClickEvent click{{78, 21}, talcite::ui::Mouse::left};

    OUGHT(one.dispatch(click));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "+1 waiting"));
    OUGHT(pressed(one, U'x', talcite::ui::Mods{.ctrl = true}));
    OUGHT(pressed(one, U'c'));

    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));
    settled(loop);

    OUGHT(!stdfs::exists(where / "cel" / "a.txt"));
    OUGHT(!stdfs::exists(where / "cel" / "b.txt"));
    OUGHT(stdfs::exists(where / "cel" / "c.txt"));

    // Nothing runs: the key does nothing.
    OUGHT(pressed(one, U'x', talcite::ui::Mods{.ctrl = true}));
    OUGHT(pressed(one, U'c'));
    OUGHT(one.modals()->current() == nullptr);
}

// Insert on an entry waiting in the queue takes it out of its job instead of toggling its mark: the
// cursor moves on as after any Insert, and the job carries only the rest. A job left with nothing
// leaves the queue, and the hint line stops counting it. An entry out of the queue toggles as usual
// again.
TRIAL("Screen: Insert on a waiting entry takes it out of the queue") {
    twa::Settings settings;

    // Copying, not a drop with a plan: the jobs join the queue at once, and the first does not
    // start its first entry before the loop turns.
    settings.set("panel", "guard", 0);
    settings.set("shelf", "drop", std::string{"copy"});

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nooked("twa-kolejka-wyjmij");

    std::error_code why;

    stdfs::create_directories(where / "cel", why);

    std::ofstream{where / "a.txt"} << "aaa";
    std::ofstream{where / "b.txt"} << "bbb";
    std::ofstream{where / "c.txt"} << "ccc";

    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    OUGHT(turned(loop, *one.left(), where));
    OUGHT(awaited(loop, [&one, where] { return one.right()->where() == where / "cel"; }));

    (void)one.render({{0, 0}, {80, 24}});

    // The left panel: `..`, cel, a.txt, b.txt, c.txt. a.txt and c.txt go in one job; the marks
    // come off with Minus, which takes no entry out of the queue, and b.txt goes in a second job,
    // which waits behind the first.
    one.left()->table()->which(2);
    pressed(one, talcite::ui::Code::insert);
    one.left()->table()->which(4);
    pressed(one, talcite::ui::Code::insert);
    SAME(one.left()->marked().size(), std::size_t{2});

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    twa::ui::Filter every;

    every.pattern = "*";
    one.left()->mark(every, false);

    one.left()->table()->which(3);
    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    OUGHT(one.left()->queued(where / "c.txt") && one.left()->queued(where / "b.txt"));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "+1 waiting"));

    // Insert on c.txt: out of the first job, and the cursor goes on.
    one.left()->table()->which(4);
    pressed(one, talcite::ui::Code::insert);

    OUGHT(!one.left()->queued(where / "c.txt"));
    OUGHT(one.left()->marked().empty());

    // Insert on b.txt: the second job has nothing left and leaves the queue.
    one.left()->table()->which(3);
    pressed(one, talcite::ui::Code::insert);

    OUGHT(!one.left()->queued(where / "b.txt"));
    OUGHT(one.left()->marked().empty());
    OUGHT(!anywhere(one.render({{0, 0}, {80, 24}}), "+1 waiting"));

    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));
    settled(loop);

    OUGHT(stdfs::exists(where / "cel" / "a.txt"));
    OUGHT(!stdfs::exists(where / "cel" / "b.txt"));
    OUGHT(!stdfs::exists(where / "cel" / "c.txt"));

    // c.txt waits no more, so Insert marks it.
    one.left()->table()->which(4);
    pressed(one, talcite::ui::Code::insert);

    SAME(one.left()->marked().size(), std::size_t{1});
}

#ifndef _WIN32
// An F5 destination that is a link to a folder is a folder, following the link. The pool reports a
// link, so what it points to is asked next.
TRIAL("Screen: an F5 target that is a link to a folder copies into it") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    std::error_code why;

    stdfs::create_directory(where / "gdzie", why);
    stdfs::create_directory_symlink(where / "gdzie", where / "cel" / "skrot", why);

    OUGHT(!why);

    twain(loop, one, where);

    // Rows: `..`, cel, gdzie, a.txt, b.txt.
    one.left()->table()->which(3);
    SAME(talcite::fs::to_string(one.left()->current()->where.filename()), std::string{"a.txt"});

    pressed(one, talcite::ui::Code::f5);

    talcite::ui::Field* field = fielded(*one.modals()->current());

    OUGHT(field != nullptr);

    field->text(talcite::fs::to_string(where / "cel" / "skrot"));

    pressed(one, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [where] { return inside(where / "gdzie" / "a.txt") == "nowy a"; }));
    OUGHT(stdfs::is_symlink(where / "cel" / "skrot"));
}
#endif

namespace {

// The first selection list under the node, or null.
talcite::ui::Select* selected(talcite::ui::Node& under) {
    if (auto* mine = dynamic_cast<talcite::ui::Select*>(&under)) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Select* found = selected(*under.children()[at])) return found;

    return nullptr;
}

}

// "Do the same" in the row of the rest repeats the answer for the clashes after it: Replace
// replaces the rest without asking, and Skip skips them.
TRIAL("Screen: doing the same replaces or skips the rest without asking") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    OUGHT(clashed(loop, one));

    talcite::ui::Select* rest = selected(*one.modals()->current());

    OUGHT(rest != nullptr);

    rest->which(1);

    pressed(one, U'R');

    OUGHT(awaited(loop, [where] {
        return inside(where / "cel" / "a.txt") == "nowy a" &&
               inside(where / "cel" / "b.txt") == "nowy b";
    }));

    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));
    OUGHT(one.modals()->current() == nullptr);

    // Now the other way round: Skip for the rest asks no more and touches nothing.
    std::ofstream{where / "a.txt"} << "jeszcze nowszy";
    std::ofstream{where / "b.txt"} << "jeszcze nowszy";

    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);
    OUGHT(clashed(loop, one));

    rest = selected(*one.modals()->current());

    OUGHT(rest != nullptr);

    rest->which(1);

    pressed(one, U'S');

    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    SAME(inside(where / "cel" / "a.txt"), std::string{"nowy a"});
    SAME(inside(where / "cel" / "b.txt"), std::string{"nowy b"});
    OUGHT(one.modals()->current() == nullptr);
}

// Keeping the better file decides only on grounds of quality; two text files have none, only
// facts, so a clash is still asked about. Identical files are asked about too once the person has
// unticked their box: the better of two identical files is neither.
TRIAL("Screen: keeping the better asks when nothing tells which is better") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    std::ofstream{where / "cel" / "b.txt"} << "nowy b";

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    OUGHT(clashed_over(loop, one, "a.txt"));

    talcite::ui::Select* rest = selected(*one.modals()->current());

    OUGHT(rest != nullptr);

    rest->which(2);

    pressed(one, U'i');
    pressed(one, U'S');

    OUGHT(clashed_over(loop, one, "b.txt"));
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "The same file: the bytes match."));

    pressed(one, U'S');

    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    SAME(inside(where / "cel" / "a.txt"), std::string{"stary a"});
    SAME(inside(where / "cel" / "b.txt"), std::string{"nowy b"});
}

TRIAL("Screen: an error halfway asks, Ignore all finishes without questions") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);

    // A folder that does not exist: copying has to fail on both files.
    for (const char letter : talcite::fs::to_string((where / "nie-ma" / "takiego"))) {
        talcite::ui::KeyEvent typed{talcite::ui::Key{static_cast<char32_t>(letter)}};

        (void)one.dispatch(typed);
    }

    pressed(one, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [&one] {
        return one.modals()->current() != nullptr &&
               anywhere(one.render({{0, 0}, {80, 24}}), "Cannot copy");
    }));

    // Ignore all: the second file fails too, but without a question.
    pressed(one, U'g');

    // Nothing was copied, and nothing is marked: the marks went into the job, which told what
    // failed.
    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(one.left()->marked().empty());
}

// Replace applies to one file: the next one that collides asks again.
TRIAL("Screen: Replace replaces only one, the next asks again") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    OUGHT(clashed_over(loop, one, "a.txt"));

    pressed(one, U'R');

    OUGHT(clashed_over(loop, one, "b.txt"));

    pressed(one, U'S');

    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    SAME(inside(where / "cel" / "a.txt"), std::string{"nowy a"});
    SAME(inside(where / "cel" / "b.txt"), std::string{"stary b"});
}

// Identical files are skipped without a question while the window's box says so, which it does
// from the start: after a move their sources stay where they were, and the hint line counts them.
TRIAL("Screen: identical files are skipped without asking, and a move counts them") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    std::ofstream{where / "cel" / "a.txt"} << "nowy a";
    std::ofstream{where / "cel" / "b.txt"} << "nowy b";

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f6);
    pressed(one, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "Identical files skipped, their sources left in place: 2"); }));
    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(stdfs::exists(where / "a.txt"));
    OUGHT(stdfs::exists(where / "b.txt"));
}

// Keep both brings the new file in under the name Explorer would give it, and leaves the old one;
// with a changed old name, the old one takes it first.
TRIAL("Screen: Keep both brings the new file in beside, and renames the old one when asked") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    OUGHT(clashed_over(loop, one, "a.txt"));

    pressed(one, U'K');

    talcite::ui::Field* name = fielded(*one.modals()->current());

    OUGHT(name != nullptr);
    SAME(name->text(), std::string{"a (2).txt"});

    pressed(one, talcite::ui::Code::enter);

    // b.txt: the old one becomes b-old.txt, and the new one comes under the name proposed for it.
    OUGHT(clashed_over(loop, one, "b.txt"));

    pressed(one, U'K');
    pressed(one, talcite::ui::Code::down);

    for (int at = 0; at < 4; ++at) pressed(one, talcite::ui::Code::backspace);

    typed(one, "-old.txt");
    pressed(one, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    SAME(inside(where / "cel" / "a.txt"), std::string{"stary a"});
    SAME(inside(where / "cel" / "a (2).txt"), std::string{"nowy a"});
    SAME(inside(where / "cel" / "b-old.txt"), std::string{"stary b"});
    SAME(inside(where / "cel" / "b (2).txt"), std::string{"nowy b"});
    OUGHT(!stdfs::exists(where / "cel" / "b.txt"));
}

namespace {

// A folder dir with x.txt and y.txt beside a folder cel that holds dir with another x.txt; the left
// panel stands on dir, the right one in cel.
stdfs::path doubled(talcite::Loop& loop, twa::ui::Panels& one) {
    const stdfs::path where = nooked("twa-scalanie");

    std::error_code why;

    stdfs::create_directories(where / "dir", why);
    stdfs::create_directories(where / "cel" / "dir", why);

    std::ofstream{where / "dir" / "x.txt"} << "nowy x";
    std::ofstream{where / "dir" / "y.txt"} << "y";
    std::ofstream{where / "cel" / "dir" / "x.txt"} << "stary x";

    twain(loop, one, where);

    // Rows: `..`, cel, dir.
    one.left()->table()->which(2);
    SAME(talcite::fs::to_string(one.left()->current()->where.filename()), std::string{"dir"});

    return where;
}

}

// A folder onto a folder of the same name merges them, as in Explorer: only the file that clashes
// asks. After a move the source folder goes once it is empty, and stays with what was skipped.
TRIAL("Screen: a folder onto a folder merges, and only the clashing file asks") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    {
        twa::ui::Panels one{settings};

        const stdfs::path where = doubled(loop, one);

        pressed(one, talcite::ui::Code::f6);
        pressed(one, talcite::ui::Code::enter);

        OUGHT(clashed_over(loop, one, "x.txt"));

        pressed(one, U'R');

        OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

        SAME(inside(where / "cel" / "dir" / "x.txt"), std::string{"nowy x"});
        SAME(inside(where / "cel" / "dir" / "y.txt"), std::string{"y"});
        OUGHT(!stdfs::exists(where / "dir"));
    }

    twa::ui::Panels one{settings};

    const stdfs::path where = doubled(loop, one);

    pressed(one, talcite::ui::Code::f6);
    pressed(one, talcite::ui::Code::enter);

    OUGHT(clashed_over(loop, one, "x.txt"));

    pressed(one, U'S');

    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));

    SAME(inside(where / "cel" / "dir" / "x.txt"), std::string{"stary x"});
    SAME(inside(where / "cel" / "dir" / "y.txt"), std::string{"y"});
    SAME(inside(where / "dir" / "x.txt"), std::string{"nowy x"});
    OUGHT(!stdfs::exists(where / "dir" / "y.txt"));
}

// A file onto a folder of the same name cannot replace it: the window offers no Replace, and Skip
// leaves both.
TRIAL("Screen: a file onto a folder of its name offers no Replace") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    std::error_code why;

    stdfs::remove(where / "cel" / "a.txt", why);
    stdfs::create_directory(where / "cel" / "a.txt", why);

    twain(loop, one, where);

    // Rows: `..`, cel, a.txt, b.txt.
    one.left()->table()->which(2);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "already has a folder named “a.txt”"); }));
    OUGHT(button(*one.modals()->current(), "Replace") == nullptr);

    pressed(one, U'S');

    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));
    OUGHT(stdfs::is_directory(where / "cel" / "a.txt"));
}

// F1 in the clash window opens the help at its own chapter: the keys of the window first, then
// what it compares and what each choice does.
TRIAL("Screen: F1 in the clash window opens the help at the chapter of the clash") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    // Rows: `..`, cel, a.txt, b.txt.
    one.left()->table()->which(2);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    OUGHT(clashed(loop, one));

    pressed(one, talcite::ui::Code::f1);

    const Snapshot seen = one.render({{0, 0}, {80, 24}});
    const auto* help = dynamic_cast<twa::ui::Help*>(one.modals()->current());

    // How the descriptions wrap depends on the width beside the table of contents, which is wider
    // on Windows, with the chapter on the old console; so only the start of a description is looked
    // for.
    OUGHT(help != nullptr && help->shown() == "clash");
    OUGHT(anywhere(seen, "Name clash"));
    OUGHT(anywhere(seen, "Press the button"));

    pressed(one, talcite::ui::Code::escape);
    pressed(one, talcite::ui::Code::escape);

    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));
    SAME(inside(where / "cel" / "a.txt"), std::string{"stary a"});
}

// The destination is read again after every file, not only at the end of the queue, so it can be
// seen filling up, also while the queue waits on a question about the next file.
TRIAL("Screen: the queue refreshes the target folder after every file") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    std::error_code why;

    stdfs::remove(where / "cel" / "a.txt", why);

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    // a.txt went through without a question, b.txt waits for an answer, and the right panel already
    // sees a.txt.
    OUGHT(clashed(loop, one));
    OUGHT(awaited(loop, [&one] { return listed(*one.right(), "a.txt"); }));

    pressed(one, U'A');

    OUGHT(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
}

// Retry repeats the same file: once the cause is gone, the file goes through.
TRIAL("Screen: Retry after an error repeats the same file") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    // Rows: `..`, cel, a.txt, b.txt.
    one.left()->table()->which(2);

    pressed(one, talcite::ui::Code::f5);

    talcite::ui::Field* field = fielded(*one.modals()->current());

    OUGHT(field != nullptr);

    field->text(talcite::fs::to_string(where / "brak" / "a.txt"));

    pressed(one, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "Cannot copy"); }));

    std::error_code why;

    stdfs::create_directory(where / "brak", why);

    pressed(one, U'R');

    OUGHT(awaited(loop, [where] { return inside(where / "brak" / "a.txt") == "nowy a"; }));
    OUGHT(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
}

// Several files always go "into a folder", also when the destination does not exist yet. They do not
// merge into one file named after the destination; copying fails and says why.
TRIAL("Screen: several files onto a missing target do not merge into one file") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);

    talcite::ui::Field* field = fielded(*one.modals()->current());

    OUGHT(field != nullptr);

    field->text(talcite::fs::to_string(where / "nowe"));

    pressed(one, talcite::ui::Code::enter);

    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "Cannot copy"); }));

    pressed(one, U'A');

    OUGHT(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
    OUGHT(!stdfs::exists(where / "nowe"));
}

// Copying a file onto itself would destroy it, so talcite refuses, and the screen does not ask about
// replacing the file with itself but shows at once what is wrong.
TRIAL("Screen: copying onto itself does not ask and does not destroy the file") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    // Both panels are in the same folder, so the destination falls on the source.
    one.visit(one.right(), where);

    OUGHT(awaited(loop, [&one, where] { return one.right()->where() == where; }));

    // Rows: `..`, /cel, a.txt, b.txt.
    one.left()->table()->which(2);
    SAME(talcite::fs::to_string(one.left()->current()->where.filename()), std::string{"a.txt"});

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    // No question about replacing: it is clear at once that this cannot be done.
    OUGHT(!anywhere(one.render({{0, 0}, {80, 24}}), "already has a file named"));
    OUGHT(awaited(loop, [&one] {
        return one.modals()->current() != nullptr &&
               anywhere(one.render({{0, 0}, {80, 24}}), "onto itself");
    }));

    pressed(one, U'A');

    SAME(inside(where / "a.txt"), std::string{"nowy a"});
}

// --- Hidden files, search, trail ----------------------------------------------------------------

namespace {

// A hidden one-byte file.
Entry secret(const char* name) {
    Entry one = sized(name, 1);

    one.attributes.hidden = true;

    return one;
}

}

TRIAL("Panel: hidden files pass only on request, without reading the disk") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("widok.txt", 1), secret(".skryty"), secret(".drugi"),
                                 made("kat", Kind::folder)},
                           "/");

    SAME(names(*one), (std::vector<std::string>{"kat", "widok.txt"}));

    one->hidden(true);
    SAME(names(*one), (std::vector<std::string>{"kat", ".drugi", ".skryty", "widok.txt"}));

    // The cursor stays on the same entry although its row number changed: widok.txt stood after `..`
    // and the folder, and now it also stands after the two hidden files.
    one->table()->which(4);
    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"widok.txt"});

    one->hidden(false);
    SAME(names(*one), (std::vector<std::string>{"kat", "widok.txt"}));
    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"widok.txt"});

    // Hidden files come back together with the filter: one sieve, two questions.
    twa::ui::Filter how;

    how.pattern = "*.txt";
    one->filter(how);
    one->hidden(true);

    SAME(names(*one), (std::vector<std::string>{"kat", "widok.txt"}));
}

TRIAL("Panel: search jumps to the entry, Backspace shortens, Esc and movement end it") {
    talcite::ui::Root top;

    // The cursor stands on `..` with _notes.txt first below it, so the move to Abecadło.txt is a real
    // jump: a case-sensitive search would leave the cursor on the first row, which would not show if
    // the first row were the target itself.
    const auto one = shown(top, {sized("Abecadło.txt", 1), sized("brzask.md", 2),
                                 sized("brzoza.txt", 3), sized("cis.txt", 4), sized("_notes.txt", 5)},
                           "/");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();

    OUGHT(one->search().empty());
    OUGHT(one->current()->where.empty());
    SAME(names(*one).front(), std::string{"_notes.txt"});

    // Without the search key a letter is not the panel's: on the screen it goes to the command line.
    talcite::ui::KeyEvent first{talcite::ui::Key{U'a'}};

    OUGHT(!top.dispatch(first));
    OUGHT(one->search().empty() && !one->seeking());

    // The search key starts the search, with a slash in the status line, and a letter extends it,
    // ignoring case: a lowercase a finds an uppercase A.
    one->seek();

    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│/                                     │"});

    OUGHT(top.dispatch(first));
    SAME(one->search(), std::string{"a"});
    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"Abecadło.txt"});

    // The status line shows the search text after a slash, as in Midnight Commander.
    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│/a                                    │"});

    // Further letters extend the search; when nothing matches, the cursor stays.
    for (const char32_t letter : {U'b', U'e', U'x'}) {
        talcite::ui::KeyEvent next{talcite::ui::Key{letter}};

        OUGHT(top.dispatch(next));
    }

    SAME(one->search(), std::string{"abex"});
    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"Abecadło.txt"});

    // Backspace shortens it, by a whole multibyte character too.
    talcite::ui::KeyEvent shorter{talcite::ui::Key{talcite::ui::Code::backspace}};

    OUGHT(top.dispatch(shorter));
    SAME(one->search(), std::string{"abe"});

    // Esc ends it, and the status line goes back to the entry.
    talcite::ui::KeyEvent done{talcite::ui::Key{talcite::ui::Code::escape}};

    OUGHT(top.dispatch(done));
    OUGHT(one->search().empty());
    SAME(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│Abecadło.txt                          │"});

    // An underscore searches too: file names start with one more often than one would like.
    talcite::ui::KeyEvent underscore{talcite::ui::Key{U'_'}};

    one->seek();

    OUGHT(top.dispatch(underscore));
    SAME(one->search(), std::string{"_"});
    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"_notes.txt"});

    OUGHT(top.dispatch(done));

    // A new search, and a move in the table that ends it.
    talcite::ui::KeyEvent again{talcite::ui::Key{U'b'}};

    one->seek();

    OUGHT(top.dispatch(again));
    SAME(one->search(), std::string{"b"});
    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"brzask.md"});

    talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::down}};

    OUGHT(top.dispatch(down));
    OUGHT(one->search().empty());
    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"brzoza.txt"});
}

// The person's other moves end the search too: the wheel over the table, and marking with Shift or
// Insert, which the panel carries out on the table itself and says so (`Moved::by_hand`). The
// search's own jumps do not, which the trial above shows.
TRIAL("Panel: the wheel and marking end the search") {
    talcite::ui::Root top;

    std::vector<Entry> many;

    for (int at = 0; at < 30; ++at) {
        const std::string name = "b" + std::to_string(100 + at) + ".txt";

        many.push_back(sized(name.c_str(), 1));
    }

    const auto one = shown(top, many, "/");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();

    const auto begun = [&]() {
        one->seek();

        talcite::ui::KeyEvent letter{talcite::ui::Key{U'b'}};

        OUGHT(top.dispatch(letter));
        OUGHT(one->seeking());
    };

    begun();

    talcite::ui::WheelEvent wheel{{5, 4}, -1};

    OUGHT(top.dispatch(wheel));
    OUGHT(!one->seeking());

    begun();

    talcite::ui::Mods shifted;
    shifted.shift = true;

    OUGHT(one->stretched(talcite::ui::KeyEvent{talcite::ui::Key{talcite::ui::Code::down, shifted}}));
    OUGHT(!one->seeking());

    begun();

    one->flip();
    OUGHT(!one->seeking());
}

// Whether a node with the role `wanted` stands somewhere under `one`.
bool roled(const talcite::ui::Node& one, const std::string& wanted) {
    if (one.role() == wanted) return true;

    for (const std::shared_ptr<talcite::ui::Node>& each : one.children())
        if (roled(*each, wanted)) return true;

    return false;
}

// The status line is a field the person types into while a quick search or a quick filter lasts,
// in the color of a field, and the panel's status otherwise; the panel sets the color in one place,
// with the text.
TRIAL("Panel: the status line has the color of a field during a search and a quick filter") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("a.txt", 1), sized("b.txt", 2)}, "/");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();

    OUGHT(!roled(*one, "twa.input"));

    one->seek();

    OUGHT(roled(*one, "twa.input"));

    talcite::ui::KeyEvent done{talcite::ui::Key{talcite::ui::Code::escape}};

    OUGHT(top.dispatch(done));
    OUGHT(!roled(*one, "twa.input"));

    one->narrow();

    OUGHT(roled(*one, "twa.input"));

    OUGHT(top.dispatch(done));
    OUGHT(!roled(*one, "twa.input"));
}

TRIAL("Panel: search does not swallow + - and *, because they select") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("a.txt", 1)}, "/");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();
    one->seek();

    for (const char32_t letter : {U'+', U'-', U'*'}) {
        talcite::ui::KeyEvent what{talcite::ui::Key{letter}};

        OUGHT(!top.dispatch(what));
        OUGHT(one->search().empty());
    }
}

namespace {

// A folder entry at the path.
Entry foldered(const char* where) {
    Entry one;

    one.where = talcite::fs::from_string(where);
    one.kind = Kind::folder;
    one.reach = Kind::folder;

    return one;
}

}

// Going up puts the cursor on the folder we came out of, as in Midnight Commander, and not on an
// entry that only shares a name with the folder above; entering a folder starts on the first row,
// even when the folder holds an entry named like the one we entered.
TRIAL("Panel: going up stands on the folder we came from, entering starts at the top") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom/kat/glebiej"});

    top.children().add(one);

    one->hold("/dom/kat/glebiej", {foldered("/dom/kat/glebiej/glebiej"), foldered("/dom/kat/glebiej/kat")});

    (void)top.render({{0, 0}, {40, 10}});

    one->hold("/dom/kat", {foldered("/dom/kat/a"), foldered("/dom/kat/glebiej"), foldered("/dom/kat/kat"),
                           foldered("/dom/kat/z")});

    OUGHT(one->current() != nullptr);
    SAME(one->current()->where, stdfs::path{"/dom/kat/glebiej"});

    one->hold("/dom/kat/glebiej", {foldered("/dom/kat/glebiej/glebiej"), foldered("/dom/kat/glebiej/kat")});

    SAME(one->table()->which(), std::optional<std::size_t>{0});

    // Up two levels at once (the trail, Go to...): the cursor stands on the first folder on the way.
    one->hold("/dom", {foldered("/dom/kat"), foldered("/dom/zeszyt")});

    SAME(one->current()->where, stdfs::path{"/dom/kat"});

    // A refresh with the cursor on `..` keeps it there.
    one->table()->which(0);
    one->hold("/dom", {foldered("/dom/kat"), foldered("/dom/zeszyt")});

    SAME(one->table()->which(), std::optional<std::size_t>{0});
}

// A search goes on when the folder is read again under it (a scan, watching, the end of a copy):
// only the user's own moves end it.
TRIAL("Panel: a refresh does not end the search") {
    talcite::ui::Root top;

    const std::vector<Entry> entries{sized("Abecadło.txt", 1), sized("brzask.md", 2), sized("cis.txt", 4)};

    const auto one = shown(top, entries, "/dom");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();
    one->seek();

    talcite::ui::KeyEvent letter{talcite::ui::Key{U'b'}};

    OUGHT(top.dispatch(letter));
    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"brzask.md"});

    one->hold("/dom", entries);

    OUGHT(one->seeking());
    SAME(one->search(), std::string{"b"});
    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"brzask.md"});
}

// A size weighed for the folder under the cursor is announced, so that Info next to the panel shows
// it; a size for another folder is not.
TRIAL("Panel: a weighed size under the cursor is announced") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    top.children().add(one);

    std::vector<twa::shelf::Item> items(2);

    items[0].path = "/dom/kat";
    items[1].path = "/dom/zeszyt";

    one->hold("/dom", {foldered("/dom/kat"), foldered("/dom/zeszyt")}, items);

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->which(1);

    int announced = 0;

    const talcite::ui::Hook heard_pointed = one->on<twa::ui::PointedEvent>([&announced](twa::ui::PointedEvent&) {
        ++announced;

        return false;
    });

    one->weighed("/dom/zeszyt", 1234);

    SAME(announced, 0);

    one->weighed("/dom/kat", 4321);

    SAME(announced, 1);
    OUGHT(one->item() != nullptr && one->item()->size == std::optional<std::uintmax_t>{4321});
}

// Walking between two folders all day keeps the trail bounded.
TRIAL("Panel: the trail stays bounded") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    top.children().add(one);

    for (int step = 0; step < 1000; ++step) one->hold(step % 2 == 0 ? "/dom" : "/dom/kat", {});

    OUGHT(one->trail().many() <= 100);
    SAME(talcite::fs::to_string(one->trail().back()), std::string{"/dom/kat"});
}

TRIAL("Panel: the trail adds new places, and a refresh is not a journey") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    top.children().add(one);

    SAME(one->trail().many(), std::size_t{0});
    OUGHT(one->trail().empty());

    // An empty trail has no cursor: nothing, rather than a conventional zero pointing at a place that
    // does not exist.
    OUGHT(!one->trail().which().has_value());
    OUGHT(one->trail().current() == nullptr);

    one->hold("/dom", {});
    SAME(one->trail().many(), std::size_t{1});
    SAME(one->trail().which(), std::optional<std::size_t>{0});

    one->hold("/dom", {});
    SAME(one->trail().many(), std::size_t{1});

    one->hold("/dom/kat", {});
    one->hold("/dom/kat/glebiej", {});

    SAME(one->trail().many(), std::size_t{3});
    SAME(one->trail().which(), std::optional<std::size_t>{2});
    SAME(talcite::fs::to_string(one->trail()[0]), std::string{"/dom"});
    SAME(talcite::fs::to_string(one->trail().back()), std::string{"/dom/kat/glebiej"});
    SAME(talcite::fs::to_string(one->trail().front()), std::string{"/dom"});
    OUGHT(one->trail().contains(stdfs::path{"/dom/kat"}));
    OUGHT(!one->trail().contains(stdfs::path{"/gdzie/indziej"}));

    // Going back moves the index but erases nothing; `current()` follows the index.
    OUGHT(one->trail().step(-1));
    SAME(one->trail().which(), std::optional<std::size_t>{1});
    OUGHT(one->trail().current() != nullptr);
    SAME(talcite::fs::to_string(*one->trail().current()), std::string{"/dom/kat"});
    SAME(one->trail().many(), std::size_t{3});

    OUGHT(one->trail().step(1));
    SAME(one->trail().which(), std::optional<std::size_t>{2});

    OUGHT(!one->trail().step(1));

    // A step of zero is not a move, and a step beyond the trail stops at its edge.
    OUGHT(!one->trail().step(0));
    OUGHT(one->trail().step(-9));
    SAME(one->trail().which(), std::optional<std::size_t>{0});
    OUGHT(one->trail().step(9));
    SAME(one->trail().which(), std::optional<std::size_t>{2});

    // Entering somewhere else after going back cuts off the branch that was left behind.
    OUGHT(one->trail().step(-1));
    one->hold("/dom/kat", {});
    one->hold("/dom/inny", {});

    SAME(one->trail().many(), std::size_t{3});
    SAME(talcite::fs::to_string(one->trail().back()), std::string{"/dom/inny"});

    OUGHT(!one->trail().step(1));

    THREW((void)one->trail()[9]);

    // A cleared trail again has no cursor, although the vector underneath already has room
    // reserved.
    one->trail().clear();

    OUGHT(!one->trail().which().has_value());
    OUGHT(one->trail().current() == nullptr);
}

TRIAL("Screen: Alt+period switches both panels and saves, Alt+arrow walks the trail") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    std::ofstream{where / ".skryty"} << "x";

#ifdef _WIN32
    // On Windows the attribute hides a file, not a leading dot, as in Explorer and on a Samba share.
    talcite::fs::Attributes veiled = talcite::fs::attributes(where / ".skryty").get();

    veiled.hidden = true;

    talcite::fs::attributes(where / ".skryty", veiled).get();
#endif

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(!listed(*one.left(), ".skryty"));

    talcite::ui::KeyEvent hidden{talcite::ui::Key{U'.', talcite::ui::Mods{.alt = true}}};

    OUGHT(one.dispatch(hidden));
    OUGHT(listed(*one.left(), ".skryty"));
    OUGHT(one.right()->hidden());
    OUGHT(settings.get<bool>("panel", "hidden"));

    OUGHT(one.dispatch(hidden));
    OUGHT(!listed(*one.left(), ".skryty"));
    OUGHT(!settings.get<bool>("panel", "hidden"));

    // The trail: into the subfolder and back with Alt+↑, then Alt+↓.
    one.left()->table()->which(1);

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    OUGHT(one.dispatch(enter));
    OUGHT(turned(loop, *one.left(), where / "podkatalog"));

    SAME(one.left()->trail().many(), std::size_t{2});

    talcite::ui::KeyEvent back{
        talcite::ui::Key{talcite::ui::Code::up, talcite::ui::Mods{.alt = true}}};

    OUGHT(one.dispatch(back));
    OUGHT(awaited(loop, [&one, where] { return one.left()->where() == where; }));

    // Going back is not a new journey: the trail still has two places.
    SAME(one.left()->trail().many(), std::size_t{2});
    SAME(one.left()->trail().which(), std::optional<std::size_t>{0});

    talcite::ui::KeyEvent ahead{
        talcite::ui::Key{talcite::ui::Code::down, talcite::ui::Mods{.alt = true}}};

    OUGHT(one.dispatch(ahead));
    OUGHT(awaited(loop, [&one, where] { return one.left()->where() == where / "podkatalog"; }));
    SAME(one.left()->trail().many(), std::size_t{2});

    // There is nowhere further back, but the key is still taken, so that it does not go anywhere
    // else.
    OUGHT(one.dispatch(ahead));
    SAME(one.left()->trail().which(), std::optional<std::size_t>{1});
}

// A search that only grew by a character continues from the current hit; a shortened one searches
// from the start. Otherwise after bc and Backspace the cursor would stay on bc, while the first b is
// ba.
TRIAL("Panel: a longer search goes from the hit, a shorter one from the start") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("ba.txt", 1), sized("bb.txt", 2), sized("bc.txt", 3), sized("cd.txt", 4)}, "/");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();
    one->seek();

    for (const char32_t letter : {U'b', U'c'}) {
        talcite::ui::KeyEvent typed{talcite::ui::Key{letter}};

        OUGHT(top.dispatch(typed));
    }

    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"bc.txt"});

    talcite::ui::KeyEvent back{talcite::ui::Key{talcite::ui::Code::backspace}};

    OUGHT(top.dispatch(back));
    SAME(one->search(), std::string{"b"});
    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"ba.txt"});
}

// The names to search are recomputed after every refiltering, since after a change of order the same
// rows stand elsewhere.
TRIAL("Panel: search after a change of order finds the new place") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("ab.txt", 1), sized("ba.txt", 2), sized("cc.txt", 3)}, "/");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();

    one->search("b");

    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"ba.txt"});

    one->search("");

    twa::ui::Sort backwards;
    backwards.reverse = true;

    one->sort(backwards);

    one->search("a");

    SAME(talcite::fs::to_string(one->current()->where.filename()), std::string{"ab.txt"});
}

// After a save in the editor, which lives under another root, the panels standing in the file's folder
// are read again (`revisit`), at once and without waiting for the folder's watch; a panel standing
// elsewhere is not asked, but hears changes of its own folder by itself.
TRIAL("Screen: revisit reads again the panels standing in the folder") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);
    OUGHT(turned(loop, *one.left(), where));

    one.visit(one.right(), where / "podkatalog");
    OUGHT(turned(loop, *one.right(), where / "podkatalog"));

    std::ofstream{where / "nowy.txt"} << "x";

    one.revisit(where);

    OUGHT(awaited(loop, [&one] { return listed(*one.left(), "nowy.txt"); }));

    settled(loop);

    OUGHT(!listed(*one.right(), "nowy.txt"));
}

// Refresh requests made during a reading merge into one reading after it. The reading has already
// read the folder (the pool is idle), but its result waits on the loop; a file that appeared later
// and two refresh requests give one more reading. A request does not interrupt the reading and start
// over, which would mean a thousand readings for F5 on a thousand files.
TRIAL("Screen: refresh requests during a reading give one reading after it") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);
    OUGHT(turned(loop, *one.left(), where));

    one.visit(one.left(), where);

    talcite::pooling().drain();

    std::ofstream{where / "pozny.txt"} << "x";

    one.revisit(where);
    one.revisit(where);

    OUGHT(awaited(loop, [&one] { return listed(*one.left(), "pozny.txt"); }));
}

// A pending refresh belongs to the reading that was interrupted: a new visit elsewhere takes it away
// with it, and the panel stays where it went.
TRIAL("Screen: a visit elsewhere during a reading does not come back for the pending refresh") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);
    OUGHT(turned(loop, *one.left(), where));

    one.visit(one.left(), where);

    talcite::pooling().drain();

    one.revisit(where);

    one.visit(one.left(), where / "podkatalog");

    OUGHT(turned(loop, *one.left(), where / "podkatalog"));

    settled(loop);

    SAME(one.left()->where(), where / "podkatalog");
}

// The footer's count and total are kept by each change of the marks instead of being added up
// again over all of them, and they always agree with adding up: here after every step of a long
// random run of toggles, ranges, patterns, inversions and marking everything.
TRIAL("Panel: the footer agrees with the marks after every change") {
    talcite::ui::Root top;

    std::vector<Entry> given;

    for (int at = 0; at < 60; ++at) {
        const std::string name = (at % 3 == 0 ? "p" : "q") + std::to_string(at) + ".txt";

        given.push_back(sized(name.c_str(), static_cast<std::uintmax_t>(at) * 977));
    }

    given.push_back(made("kat", Kind::folder));

    const auto one = shown(top, given);

    (void)top.render({{0, 0}, {40, 20}});

    one->table()->focus();

    const auto expected = [&one] {
        const std::vector<const Entry*> these = one->marked();

        if (these.empty()) return std::string{};

        std::uintmax_t much = 0;

        for (const Entry* each : these) much += each->size;

        std::string digits = std::to_string(much);

        for (std::size_t at = digits.size(); at > 3; at -= 3) digits.insert(at - 3, ",");

        return digits + " in " + std::to_string(these.size()) + (these.size() == 1 ? " file" : " files");
    };

    std::mt19937 dice{77};

    for (int step = 0; step < 600; ++step) {
        switch (dice() % 6) {
            case 0:
            case 1:
                one->table()->which(dice() % one->table()->rows());
                one->flip();
                break;

            case 2: one->invert(); break;

            case 3: {
                twa::ui::Filter how;

                how.pattern = "p*";

                one->mark(how, dice() % 2 == 0);
                break;
            }

            case 4: one->mark_all(); break;

            default: {
                one->table()->which(dice() % one->table()->rows());

                talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::down, talcite::ui::Mods{.shift = true}}};

                (void)top.dispatch(down);
                break;
            }
        }

        SAME(one->footer(), expected());
    }
}

// The bar of a running job reads its share from the running sums of the weights, so a frame costs
// the same however many entries the job carries: when copying every entry counts with its bytes and
// steps, the current one with the share its operation reports, and the text tells the bytes behind
// and the whole; when deleting only the steps count. Until the weights come, every entry counts as
// one and there are no bytes.
TRIAL("Queue: the bar and the bytes come from the running sums of the weights") {
    const auto meter = std::make_shared<twa::ui::Meter>();

    meter->doing = twa::ui::Operation::copy;
    meter->many = 3;
    meter->at = 1;

    twa::ui::Underway shown{meter};

    const auto line = [&shown] { return read(shown.render({{0, 0}, {80, 1}}), 0); };

    OUGHT(line().find("Copying 2/3") != std::string::npos);
    OUGHT(line().find(" of ") == std::string::npos);
    OUGHT(line().find(" 33%") != std::string::npos);

    // 100, 300 and 600 bytes with one step each: behind the second entry 101 of 1003.
    meter->sums = {twa::ui::Weight{0, 0}, twa::ui::Weight{100, 1}, twa::ui::Weight{400, 2}, twa::ui::Weight{1000, 3}};

    OUGHT(line().find(" 10%") != std::string::npos);
    OUGHT(line().find(twa::ui::spoken(100) + " of " + twa::ui::spoken(1000)) != std::string::npos);

    meter->at = 3;

    OUGHT(line().find("100%") != std::string::npos);
    OUGHT(line().find(twa::ui::spoken(1000) + " of " + twa::ui::spoken(1000)) != std::string::npos);

    meter->doing = twa::ui::Operation::erase;
    meter->at = 1;

    OUGHT(line().find("Deleting 2/3") != std::string::npos);
    OUGHT(line().find(" 33%") != std::string::npos);
    OUGHT(line().find(" of ") == std::string::npos);
}

// The bar of a running job moves without keys. Drawn while the job runs, it makes an appointment
// with the screen's schedule every 100 ms; once the queue is idle, the next beat ends the
// appointments, since an idle row takes no room and is not drawn. Time is a manual clock, so nothing waits.
TRIAL("Queue: the bar beats every 100 ms while a job runs, and the beat ends with the job") {
    talcite::ManualClock time;
    talcite::ui::Root top{time};

    const auto meter = std::make_shared<twa::ui::Meter>();

    meter->doing = twa::ui::Operation::copy;
    meter->many = 1;

    top.children().add(std::make_shared<twa::ui::Underway>(meter));

    OUGHT(!top.schedule().next().has_value());

    (void)top.render({{0, 0}, {80, 1}});

    OUGHT(top.schedule().next() == std::optional{time.now() + std::chrono::milliseconds{100}});

    time.advance(std::chrono::milliseconds{100});

    OUGHT(top.elapse());
    OUGHT(top.schedule().next() == std::optional{time.now() + std::chrono::milliseconds{100}});

    meter->doing.reset();
    time.advance(std::chrono::milliseconds{100});

    OUGHT(top.elapse());
    OUGHT(!top.schedule().next().has_value());
}

// Entering a folder that takes a while to be read: the panel shows where it stands until the
// folder comes, and after 300 ms its status line says what is being read, with the turning glyph
// of things being worked on and Stop at its end; the glyph turns every tenth of a second. A folder
// read sooner says nothing, and its arrival takes the sentence away. Esc and Stop give the reading
// up, and the panel stays. Time is a manual clock, and the loop does not turn while the trial
// looks, so the reading is still on its way.
TRIAL("Panel: a reading that takes a while is said in the status line with Stop, and the glyph turns") {
    twa::Settings settings;

    talcite::Loop loop;
    talcite::ManualClock time;

    twa::ui::Panels one{settings, {}, {}, {}, {}, {}, time};

    // The skin underneath every skin of the program, which has the frames of the glyph.
    one.skin(twa::skins::read("mono").get());
    one.unicode(true);

    const stdfs::path where = nooked("twa-odczyt");

    std::error_code why;

    stdfs::create_directories(where / "dalej", why);
    stdfs::create_directories(where / "inny", why);

    std::ofstream{where / "dalej" / "x.txt"} << "x";
    std::ofstream{where / "inny" / "y.txt"} << "y";

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    twa::ui::Panel& left = *one.left();

    const auto turning = [&left](std::size_t beat) {
        return talcite::utf8::encode(left.sign("twa.state.pending." + std::to_string(beat % 10)));
    };

    // Read within 300 ms: nothing is said, before or after.
    one.visit(one.left(), where / "dalej");
    time.advance(std::chrono::milliseconds{299});
    (void)one.elapse();

    OUGHT(!left.reading());
    OUGHT(turned(loop, left, where / "dalej"));

    time.advance(std::chrono::milliseconds{1});
    (void)one.elapse();

    OUGHT(!left.reading());

    // Longer: said, with Stop, while the panel still stands where it was.
    one.visit(one.left(), where);
    time.advance(std::chrono::milliseconds{300});

    OUGHT(one.elapse());
    OUGHT(left.reading());
    OUGHT(left.where() == where / "dalej");

    const std::size_t at = left.beat();

    OUGHT(turning(at) != turning(at + 1));

    Snapshot seen = one.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(seen, turning(at) + " Reading “twa-odczyt”…"));
    OUGHT(anywhere(seen, "[ Stop ]"));

    time.advance(std::chrono::milliseconds{100});

    OUGHT(one.elapse());
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), turning(at + 1) + " Reading “twa-odczyt”…"));

    // Another entry meanwhile: the line names it at once.
    one.visit(one.left(), where / "inny");

    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), " Reading “inny”…"));

    // The folder comes: the sentence and Stop go, and the beat ends at its next turn and does not
    // start again with the next frame.
    OUGHT(turned(loop, left, where / "inny"));
    OUGHT(!left.reading());

    seen = one.render({{0, 0}, {80, 24}});

    OUGHT(!anywhere(seen, "Reading “"));
    OUGHT(!anywhere(seen, "[ Stop ]"));

    time.advance(std::chrono::milliseconds{100});
    (void)one.elapse();
    (void)one.render({{0, 0}, {80, 24}});

    SAME(left.beat(), at + 1);
    OUGHT(!one.schedule().next().has_value());

    // Esc gives the reading up: the panel stays where it stands.
    one.visit(one.left(), where / "dalej");
    time.advance(std::chrono::milliseconds{300});
    (void)one.elapse();

    OUGHT(left.reading());

    pressed(one, talcite::ui::Code::escape);

    OUGHT(!left.reading());

    settled(loop);

    OUGHT(left.where() == where / "inny");

    // So does Stop, which does not take the focus from the table.
    one.visit(one.left(), where / "dalej");
    time.advance(std::chrono::milliseconds{300});
    (void)one.elapse();
    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::Button* stop = labeled<talcite::ui::Button>(left, "Stop");

    OUGHT(stop != nullptr);

    if (stop == nullptr) return;

    OUGHT(!stop->focusable());

    stop->pick();

    OUGHT(!left.reading());

    settled(loop);

    OUGHT(left.where() == where / "inny");
    OUGHT(left.table()->focused());
}

// Going to a remembered place (the start, Go to...): a panel that holds nothing yet says at once
// where it goes, with its title and the reading line, since it has nothing else to show; a panel
// that stands somewhere says it after 300 ms, as an entry does. The end of the reading, which
// comes a turn after the rows may show, takes it away.
TRIAL("Panel: going to a remembered place is said at once in an empty panel, after a while in one") {
    twa::Settings settings;

    talcite::Loop loop;
    talcite::ManualClock time;

    twa::ui::Panels one{settings, {}, {}, {}, {}, {}, time};

    const stdfs::path where = nooked("twa-pamiec");

    std::error_code why;

    stdfs::create_directories(where / "dalej", why);

    std::ofstream{where / "dalej" / "x.txt"} << "x";

    twa::ui::Panel& left = *one.left();

    one.arrive(one.left(), where);

    OUGHT(left.reading());
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Reading “twa-pamiec”…"));
    OUGHT(turned(loop, left, where));
    OUGHT(awaited(loop, [&left] { return !left.reading(); }));

    one.arrive(one.left(), where / "dalej");

    OUGHT(!left.reading());

    time.advance(std::chrono::milliseconds{300});

    OUGHT(one.elapse());
    OUGHT(left.reading());
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Reading “dalej”…"));
    OUGHT(turned(loop, left, where / "dalej"));
    OUGHT(awaited(loop, [&left] { return !left.reading(); }));
}

// --- Refreshing: the view stays, and a folder hears its changes --------------------------------

namespace {

// A folder of sixty files, f10.txt to f69.txt, more than the panel shows at once, with the left
// panel in it.
stdfs::path crowded(talcite::Loop& loop, twa::ui::Panels& one) {
    const stdfs::path where = nooked("twa-tlok");

    std::error_code why;

    stdfs::create_directories(where, why);

    for (int at = 10; at < 70; ++at) std::ofstream{where / ("f" + std::to_string(at) + ".txt")} << "x";

    one.visit(one.left(), where);

    OUGHT(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    return where;
}

// The name of the panel's row number `at`.
std::string name_at(const twa::ui::Panel& one, std::size_t at) { return talcite::fs::to_string(one.entries()[at].where.filename()); }

// The name of the first row the panel shows.
std::string topmost(const twa::ui::Panel& one) { return name_at(one, one.table()->first()); }

// The name of the row under the cursor.
std::string pointed(const twa::ui::Panel& one) { return name_at(one, *one.table()->which()); }

// Puts the cursor on row `at` in the middle of the view: first further down, then back up, so the
// view does not start at the cursor nor end at it.
void midway(twa::ui::Panels& one, std::size_t at) {
    one.left()->table()->which(at + 8);
    (void)one.render({{0, 0}, {80, 24}});
    one.left()->table()->which(at);
    (void)one.render({{0, 0}, {80, 24}});
}

}

// A refresh of the folder shown does not move the view: the first visible row and the cursor stay
// on their entries, and a new entry only comes in at its place, here above the view, so nothing
// visible moves. A view that starts at the top stays at the top.
TRIAL("Screen: a refresh keeps the view, a new entry only comes in at its place") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = crowded(loop, one);

    midway(one, 42);

    const std::string top = topmost(*one.left());
    const std::string under = pointed(*one.left());

    OUGHT(one.left()->table()->first() > 20 && one.left()->table()->first() < 42);

    std::ofstream{where / "a.txt"} << "x";
    one.revisit(where);

    OUGHT(awaited(loop, [&one] { return listed(*one.left(), "a.txt"); }));

    SAME(pointed(*one.left()), under);
    SAME(topmost(*one.left()), top);

    // A new entry inside the view, between its first row and the cursor: the first row stays, and
    // the cursor goes one row down with its entry.
    const std::size_t height = *one.left()->table()->which() - one.left()->table()->first();

    std::ofstream{where / "f48x.txt"} << "x";
    one.revisit(where);

    OUGHT(awaited(loop, [&one] { return listed(*one.left(), "f48x.txt"); }));

    SAME(topmost(*one.left()), top);
    SAME(pointed(*one.left()), under);
    SAME(*one.left()->table()->which() - one.left()->table()->first(), height + 1);

    // At the top: the view stays there, and the cursor moves down with its entry.
    one.left()->table()->which(5);
    one.left()->table()->first(0);
    (void)one.render({{0, 0}, {80, 24}});

    const std::string near = pointed(*one.left());

    std::ofstream{where / "b.txt"} << "x";
    one.revisit(where);

    OUGHT(awaited(loop, [&one] { return listed(*one.left(), "b.txt"); }));

    SAME(one.left()->table()->first(), std::size_t{0});
    SAME(pointed(*one.left()), near);
}

// When the entry under the cursor goes, the cursor stays where it was in the list: on the next
// entry still there, or on the one before when nothing follows, as in Midnight Commander; not on
// the first row.
TRIAL("Screen: an entry gone from under the cursor leaves it on its neighbour") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = crowded(loop, one);

    midway(one, 42);

    // Rows: `..`, then f10.txt at 1, so row 42 is f51.txt.
    SAME(pointed(*one.left()), std::string{"f51.txt"});

    std::error_code why;

    stdfs::remove(where / "f51.txt", why);
    stdfs::remove(where / "f52.txt", why);
    one.revisit(where);

    OUGHT(awaited(loop, [&one] { return !listed(*one.left(), "f51.txt"); }));

    SAME(pointed(*one.left()), std::string{"f53.txt"});

    // At the end of the list there is nothing after: the one before.
    one.left()->table()->end();
    (void)one.render({{0, 0}, {80, 24}});

    SAME(pointed(*one.left()), std::string{"f69.txt"});

    stdfs::remove(where / "f69.txt", why);
    one.revisit(where);

    OUGHT(awaited(loop, [&one] { return !listed(*one.left(), "f69.txt"); }));

    SAME(pointed(*one.left()), std::string{"f68.txt"});
}

// A new order keeps the cursor on its entry and at the same height in the view.
TRIAL("Screen: a new order keeps the cursor at its height in the view") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)crowded(loop, one);

    midway(one, 42);

    const std::size_t height = *one.left()->table()->which() - one.left()->table()->first();

    twa::ui::Sort how;

    how.reverse = true;
    one.left()->sort(how);

    SAME(pointed(*one.left()), std::string{"f51.txt"});
    SAME(*one.left()->table()->which() - one.left()->table()->first(), height);
}

// A folder hears its own changes: a file another program makes, renames or deletes shows in the
// panel by itself, and so does a file that grows.
TRIAL("Screen: a change made outside twa shows by itself") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = crowded(loop, one);

    std::ofstream{where / "z-nowy.txt"} << "x";

    OUGHT(awaited(loop, [&one] { return listed(*one.left(), "z-nowy.txt"); }));

    std::error_code why;

    stdfs::rename(where / "z-nowy.txt", where / "z-inny.txt", why);

    OUGHT(awaited(loop, [&one] { return listed(*one.left(), "z-inny.txt") && !listed(*one.left(), "z-nowy.txt"); }));

    std::ofstream{where / "z-inny.txt", std::ios::app} << "and more";

    OUGHT(awaited(loop, [&one] {
        for (const Entry& each : one.left()->entries())
            if (each.where.filename() == "z-inny.txt") return each.size == 9;

        return false;
    }));

    stdfs::remove(where / "z-inny.txt", why);

    OUGHT(awaited(loop, [&one] { return !listed(*one.left(), "z-inny.txt"); }));
}

// The folder is watched before it is read: a file made the moment the panel shows a folder it has
// just entered shows by itself, every time, with no gap between the reading and the listening.
TRIAL("Screen: a change right after entering a folder shows by itself") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path root = nooked("twa-wejscie-zmiana");

    for (int round = 0; round < 50; ++round) {
        const stdfs::path where = root / ("k" + std::to_string(round));

        std::error_code why;

        stdfs::create_directories(where, why);

        one.visit(one.left(), where);

        OUGHT(turned(loop, *one.left(), where));

        std::ofstream{where / "nowy.txt"} << "x";

        OUGHT(awaited(loop, [&one] { return listed(*one.left(), "nowy.txt"); }));
    }
}

// While a copy waits on a clash, a change in the folder of the other panel still shows: the panel
// hears its folder whatever the queue does.
TRIAL("Screen: while a copy waits on a question, the other folder still shows its changes") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    // Rows: `..`, cel, a.txt, b.txt.
    one.left()->table()->which(2);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    OUGHT(clashed(loop, one));

    std::ofstream{where / "obcy.txt"} << "x";
    std::ofstream{where / "cel" / "obcy.txt"} << "x";

    OUGHT(awaited(loop, [&one] { return listed(*one.left(), "obcy.txt") && listed(*one.right(), "obcy.txt"); }));

    pressed(one, talcite::ui::Code::escape);

    OUGHT(awaited(loop, [&one] { return !one.hauling(); }));
}
