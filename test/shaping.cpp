#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/snapshot.hpp"
#include "twa/about.hpp"
#include "twa/candidatesdialog.hpp"
#include "twa/carddialog.hpp"
#include "twa/codecs.hpp"
#include "twa/finddialog.hpp"
#include "twa/foundingdialog.hpp"
#include "twa/help.hpp"
#include "twa/historydialog.hpp"
#include "twa/librarydialog.hpp"
#include "twa/lang.hpp"
#include "twa/openwithdialog.hpp"
#include "twa/preferences.hpp"
#include "twa/removaldialog.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/settings.hpp"
#include "twa/skins.hpp"

#include "filterdialog.hpp"
#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The shape of windows: a short page has no bar, the option controls stand in one column, the
// buttons are centered with the hint above them; About has its name and tabs centered; large
// windows leave the menu row and the key row free, and the plan window is as tall as the plan. The
// trials look at the drawn screen, because its shape is what is being tested here.

namespace {

namespace stdfs = std::filesystem;

// A window in the overlays of a root of the given size.
struct Shown : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    talcite::ui::Size size;

    // Opens the window in the overlays, with a render before and after, as on a real screen.
    Shown(std::shared_ptr<talcite::ui::Modal> window, talcite::ui::Size given) : size(given) {
        children().add(modals);
        (void)render({{0, 0}, size});
        modals->open(std::move(window));
        (void)render({{0, 0}, size});
    }

    // The screen as drawn now.
    [[nodiscard]] talcite::Snapshot seen() { return render({{0, 0}, size}); }
};

// The options window over the given settings, with the skins and languages found on the disk.
std::shared_ptr<twa::ui::Preferences> options(const twa::Settings& settings) {
    return std::make_shared<twa::ui::Preferences>(settings,
                                                  twa::ui::Offers{twa::skins::all().get(), twa::Lang::named().get()});
}

// The card window for the item, with the built-in settings and the XML codec of pugixml.
std::shared_ptr<twa::ui::CardDialog> carded(const twa::shelf::Item& item, const twa::shelf::Library& on) {
    return std::make_shared<twa::ui::CardDialog>(twa::Settings{}, item, on,
                                                 twa::codecs::Xml{talcite::adapters::pugixml::codec()});
}

// The columns where the character stands in the row.
std::vector<int> columns(const talcite::Snapshot& seen, int y, char32_t letter) {
    std::vector<int> made;

    for (int x = 0; x < seen.size().wide; ++x)
        if (seen.at({x, y}).letter == letter) made.push_back(x);

    return made;
}

// The column where the text begins in the row, cell by cell, or -1.
int column_of(const talcite::Snapshot& seen, int y, const std::u32string& text) {
    for (int x = 0; x + static_cast<int>(text.size()) <= seen.size().wide; ++x) {
        bool same = true;

        for (std::size_t at = 0; at < text.size() && same; ++at)
            same = seen.at({x + static_cast<int>(at), y}).letter == text[at];

        if (same) return x;
    }

    return -1;
}

// The first and last rows where a character of the window's (double) frame stands.
std::pair<int, int> framed(const talcite::Snapshot& seen) {
    int top = -1;
    int bottom = -1;

    for (int y = 0; y < seen.size().high; ++y)
        if (!columns(seen, y, U'╔').empty()) top = top < 0 ? y : top;

    for (int y = seen.size().high - 1; y >= 0; --y)
        if (!columns(seen, y, U'╚').empty()) bottom = bottom < 0 ? y : bottom;

    return {top, bottom};
}

// The first row containing the text, or -1.
int line_of(const talcite::Snapshot& seen, const std::string& text) {
    for (int y = 0; y < seen.size().high; ++y)
        if (read(seen, y).find(text) != std::string::npos) return y;

    return -1;
}

// Whether the text stands centered in the row between the edges of the frame (║): the gaps on the
// left and on the right differ by at most one cell.
bool centered(const talcite::Snapshot& seen, int y, char32_t first, char32_t last) {
    const std::vector<int> edges = columns(seen, y, U'║');

    if (edges.size() < 2) return false;

    int from = -1;
    int upto = -1;

    for (int x = edges.front() + 1; x < edges.back(); ++x) {
        if (from < 0 && seen.at({x, y}).letter == first) from = x;
        if (seen.at({x, y}).letter == last) upto = x;
    }

    if (from < 0 || upto < 0) return false;

    const int left = from - edges.front() - 1;
    const int right = edges.back() - upto - 1;

    return left - right <= 1 && right - left <= 1;
}

}

// A page that fits has no bar; the choices have one width, so their drop-down marks stand in one
// column. The buttons are centered, with the Ctrl+D hint on its own row above them and a line
// across the window above the hint.
TRIAL("Options: a short page without a bar, choices in one column, buttons centered") {
    twa::Settings settings;

    Shown stage{options(settings), {100, 30}};

    const talcite::Snapshot seen = stage.seen();

    for (int y = 0; y < seen.size().high; ++y) OUGHT(columns(seen, y, U'█').empty());

    const int skin = line_of(seen, "Skin");
    const int glyphs = line_of(seen, "Characters");

    OUGHT(skin > 0 && glyphs > skin);

    const std::vector<int> marks = columns(seen, skin, U'▼');

    OUGHT(!marks.empty());

    for (int y = skin; y <= glyphs; ++y) SAME(columns(seen, y, U'▼'), marks);

    const int buttons = line_of(seen, "[< OK >]");
    const int hint = line_of(seen, "Ctrl+D restores the default");

    OUGHT(buttons > 0);
    SAME(hint, buttons - 1);
    OUGHT(read(seen, hint - 1).find("────────────────────") != std::string::npos);
    OUGHT(read(seen, buttons).find("Ctrl+D") == std::string::npos);
    OUGHT(centered(seen, buttons, U'[', U']'));
}

// A page longer than the window has a bar, by the right edge of the frame, not right after the
// widest field; the editor page has narrow fields, and the bar still stands by the frame.
TRIAL("Options: a long page on a small screen has a bar by the frame") {
    twa::Settings settings;

    const auto window = options(settings);

    window->show("editor");

    Shown stage{window, {80, 12}};

    const talcite::Snapshot seen = stage.seen();

    int bar = -1;

    for (int y = 0; y < seen.size().high && bar < 0; ++y)
        if (const std::vector<int> up = columns(seen, y, U'█'); !up.empty()) bar = y;

    OUGHT(bar > 0);

    const std::vector<int> edges = columns(seen, bar, U'║');

    OUGHT(edges.size() >= 2);
    SAME(columns(seen, bar, U'█').front(), edges.back() - 1);
}

// About has its name and its tabs centered, and a thick stroke under the name of the tab shown,
// which follows the arrows. The table of sources stands in columns: the names under their title.
TRIAL("About: the name and the tabs centered, a thick stroke under the tab shown") {
    talcite::Loop loop;

    Shown stage{std::make_shared<twa::ui::About>(), {100, 30}};

    const talcite::Snapshot seen = stage.seen();

    OUGHT(centered(seen, line_of(seen, "Twilight Archivist"), U'T', U't'));

    const int tabs = line_of(seen, "Films and series");

    OUGHT(tabs > 0);
    OUGHT(centered(seen, tabs, U'P', U'c'));

    const std::vector<int> stroke = columns(seen, tabs + 1, U'━');

    OUGHT(!stroke.empty());
    SAME(stroke.front(), column_of(seen, tabs, U"Program") - 1);
    SAME(static_cast<int>(stroke.size()), 9);

    OUGHT(pressed(stage, talcite::ui::Code::right));

    const talcite::Snapshot films = stage.seen();
    const std::vector<int> moved = columns(films, tabs + 1, U'━');

    OUGHT(!moved.empty());
    SAME(moved.front(), column_of(films, tabs, U"Films and series") - 1);
    SAME(static_cast<int>(moved.size()), 18);
    SAME(column_of(films, line_of(films, "Source"), U"Source"), column_of(films, line_of(films, "TVmaze"), U"TVmaze"));
    SAME(column_of(films, line_of(films, "Address"), U"Address"), column_of(films, line_of(films, "TVmaze"), U"tvmaze.com"));
}

// A card and a plan with full-screen content cover neither the menu row nor the key row, on a large
// screen. On a very small one the content wins over the gap.
TRIAL("Large windows leave the menu row and the key row free") {
    const stdfs::path root = nooked("twa-ksztalt-duze");

    twa::shelf::Item item;

    item.card.identity.title = "Heat";
    item.card.identity.years = {1995, std::nullopt};
    item.path = root / "Heat (1995)";
    item.content = item.path / "Heat (1995).mkv";
    item.nfo = item.path / "movie.nfo";

    const twa::shelf::Library on{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film};

    for (const talcite::ui::Size size : {talcite::ui::Size{80, 24}, talcite::ui::Size{100, 30}}) {
        Shown card{carded(item, on), size};

        const auto [top, bottom] = framed(card.seen());

        OUGHT(top >= 1);
        OUGHT(bottom >= 0 && bottom <= size.high - 2);
    }

    twa::shelf::Plan plan;

    plan.library = on;

    for (int one = 0; one < 60; ++one) {
        twa::shelf::Placement placement;

        placement.from = "film" + std::to_string(one) + ".mkv";
        placement.to = "Film " + std::to_string(one) + " (2000)";
        placement.steps = {twa::shelf::Moved{placement.from, placement.to / placement.from}};
        placement.standing = twa::shelf::Standing::certain;

        plan.placements.push_back(placement);
    }

    Shown many{std::make_shared<twa::ui::ReviewDialog>(defaults(), plan), {100, 30}};

    const auto [top, bottom] = framed(many.seen());

    OUGHT(top >= 1);
    OUGHT(bottom <= 28);

    // A small screen: there is no gap, and the content gets the rows.
    Shown small{carded(item, on), {80, 14}};

    OUGHT(anywhere(small.seen(), "Title"));
}

// The plan window is as tall as the plan: a short plan gives a low window without a bar, a long one
// a window up to the edge of the screen with a bar.
TRIAL("Plan: the window as tall as the plan, a bar only for a long one") {
    const stdfs::path root = nooked("twa-ksztalt-plan");

    twa::shelf::Plan plan;

    plan.library = twa::shelf::Library{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film};

    const auto placed = [](int one, int companions) {
        twa::shelf::Placement placement;

        placement.from = "film" + std::to_string(one);
        placement.to = "Film " + std::to_string(one) + " (2000)";
        placement.steps = {twa::shelf::Moved{placement.from, placement.to}};

        for (int more = 0; more < companions; ++more)
            placement.steps.push_back(twa::shelf::Moved{placement.to / ("a" + std::to_string(more) + ".srt"),
                                                        placement.to / ("b" + std::to_string(more) + ".srt")});

        placement.standing = twa::shelf::Standing::certain;

        return placement;
    };

    plan.placements = {placed(1, 12), placed(2, 0)};

    Shown stage{std::make_shared<twa::ui::ReviewDialog>(defaults(), plan), {100, 30}};

    const talcite::Snapshot seen = stage.seen();

    const auto [top, bottom] = framed(seen);

    OUGHT(bottom - top < 20);

    for (int y = 0; y < seen.size().high; ++y) OUGHT(columns(seen, y, U'█').empty());

    for (int one = 3; one < 40; ++one) plan.placements.push_back(placed(one, 0));

    Shown long_plan{std::make_shared<twa::ui::ReviewDialog>(defaults(), plan), {100, 30}};

    const talcite::Snapshot full = long_plan.seen();

    bool bar = false;

    for (int y = 0; y < full.size().high; ++y) bar = bar || !columns(full, y, U'█').empty();

    OUGHT(bar);
}

// History is a large window too and leaves the menu and key rows free. Help has a bar only when the
// list does not fit: on a very tall screen it fits whole.
TRIAL("History leaves the menu and key rows free, help has a bar only for a long list") {
    std::vector<twa::shelf::Entry> entries;

    for (std::uint64_t one = 1; one <= 3; ++one) {
        twa::shelf::Entry entry;

        entry.number = one;
        entry.finished = true;
        entry.steps = {twa::shelf::Moved{"a" + std::to_string(one), "b" + std::to_string(one)}};
        entry.starts = {0};

        entries.push_back(entry);
    }

    Shown history{std::make_shared<twa::ui::HistoryDialog>(entries, nooked("twa-ksztalt-historia")), {100, 30}};

    const auto [top, bottom] = framed(history.seen());

    OUGHT(top >= 1);
    OUGHT(bottom >= 0 && bottom <= 28);

    const auto barred = [](int high) {
        Shown help{std::make_shared<twa::ui::Help>(), {100, high}};

        const talcite::Snapshot seen = help.seen();

        for (int y = 0; y < seen.size().high; ++y)
            if (!columns(seen, y, U'█').empty()) return true;

        return false;
    };

    OUGHT(barred(30));
    OUGHT(!barred(600));
}

// A card on a very small screen takes the whole room: a gap from the menu would take its only row
// of content. On a very tall screen the card page fits whole and has no bar.
TRIAL("Card: a small screen gives the content, a tall one the page without a bar") {
    const stdfs::path root = nooked("twa-ksztalt-karta");

    twa::shelf::Item item;

    item.card.identity.title = "Heat";
    item.card.identity.years = {1995, std::nullopt};
    item.path = root / "Heat (1995)";
    item.content = item.path / "Heat (1995).mkv";
    item.nfo = item.path / "movie.nfo";

    const twa::shelf::Library on{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film};

    Shown tiny{carded(item, on), {80, 11}};

    OUGHT(anywhere(tiny.seen(), "Title"));

    Shown tall{carded(item, on), {100, 80}};

    const talcite::Snapshot seen = tall.seen();

    for (int y = 0; y < seen.size().high; ++y) OUGHT(columns(seen, y, U'█').empty());

    OUGHT(anywhere(seen, "IDs (type=value)"));
}

// A card in sections: the separators Identity, Description, People and Identifiers, in that order;
// the original title stands under identity, the directors among the people.
TRIAL("Card: traits stand in sections under separators") {
    const stdfs::path root = nooked("twa-ksztalt-dzialy");

    twa::shelf::Item item;

    item.card.identity.title = "Heat";
    item.card.identity.years = {1995, std::nullopt};
    item.path = root / "Heat (1995)";
    item.content = item.path / "Heat (1995).mkv";
    item.nfo = item.path / "movie.nfo";

    const twa::shelf::Library on{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film};

    Shown card{carded(item, on), {100, 120}};

    const talcite::Snapshot seen = card.seen();

    const int identity = line_of(seen, "─ Identity ─");
    const int original = line_of(seen, "Original title");
    const int description = line_of(seen, "─ Description ─");
    const int people = line_of(seen, "─ People ─");
    const int tagline = line_of(seen, "Tagline");
    const int director = line_of(seen, "Directors");
    const int writer = line_of(seen, "Writers");
    const int cast = line_of(seen, "Cast (Name as Role)");
    const int ids = line_of(seen, "─ Identifiers ─");
    const int pairs = line_of(seen, "IDs (type=value)");

    OUGHT(identity > 0);
    OUGHT(identity < original && original < description && description < tagline);
    OUGHT(tagline < people && people < director && people < writer && people < cast);
    OUGHT(director < ids && writer < ids && cast < ids && ids < pairs);

    // A section without any trait of the kind gets no separator: an album has no people.
    twa::shelf::Item album;

    album.card.identity.kind = twa::shelf::Kind::album;
    album.card.identity.title = "Album";
    album.path = root / "Album (1999)";
    album.nfo = album.path / "album.nfo";

    Shown other{carded(album, on), {100, 120}};

    OUGHT(line_of(other.seen(), "─ Description ─") > 0);
    OUGHT(line_of(other.seen(), "─ People ─") < 0);
}

// The sentence above an options page tells what the section is for, instead of repeating its name.
TRIAL("Options: a sentence about the section stands above the page") {
    twa::Settings settings;

    const auto window = options(settings);

    Shown stage{window, {100, 30}};

    OUGHT(line_of(stage.seen(), "How the program looks and speaks") > 0);

    window->show("keys");

    OUGHT(line_of(stage.seen(), "Free keys to the description services") > 0);
}

// Every page lays its rows in one grid: the labels begin in one column and the controls in another,
// whatever the labels of the page, so turning the pages moves nothing but the content. A label
// longer than its column wraps ("Start at login to share"), and its tick stands by the first line.
TRIAL("Options: labels and controls stand in the same columns on every page") {
    twa::Settings settings;

    const auto window = options(settings);

    Shown stage{window, {100, 30}};

    std::optional<int> labels;
    std::optional<int> ticks;

    for (const auto& [page, label] : {std::pair{"appearance", U"Drop down menus"}, std::pair{"panel", U"Show hidden files"},
                                      std::pair{"editor", U"Wrap long lines"}, std::pair{"libraries", U"Recognized only"},
                                      std::pair{"metadata", U"Posters and covers"}, std::pair{"share", U"Start at login"}}) {
        window->show(page);

        const talcite::Snapshot seen = stage.seen();

        int row = -1;

        for (int y = 0; y < seen.size().high && row < 0; ++y)
            if (column_of(seen, y, label) >= 0) row = y;

        OUGHT(row > 0);

        if (row < 0) continue;

        const int x = column_of(seen, row, label);
        const int tick = column_of(seen, row, U"[");

        if (!labels) labels = x;
        if (!ticks) ticks = tick;

        SAME(x, *labels);
        SAME(tick, *ticks);
    }
}

// F1 in each of the three library windows opens the help at the Libraries chapter: what a library
// is and where it lives, then founding one, its own settings and the two ways of removing it.
TRIAL("F1: the library windows open the help at the Libraries chapter") {
    const twa::shelf::Library library{nooked("twa-ksztalt-f1-biblioteka")};

    const std::vector<std::shared_ptr<talcite::ui::Modal>> windows{
        std::make_shared<twa::ui::FoundingDialog>(twa::shelf::Inspection{}, twa::shelf::Den{}, twa::shelf::Hoard{}, library),
        std::make_shared<twa::ui::LibraryDialog>(library, twa::shelf::Den{}, twa::shelf::Hoard{}, library),
        std::make_shared<twa::ui::RemovalDialog>(library, twa::shelf::Hoard{})};

    // A screen tall enough for the whole chapter: the trial asks what the chapter says, not what
    // fits on a small screen, where one wrapped line more (another system, a longer translation)
    // pushes its last paragraph out of sight.
    for (const std::shared_ptr<talcite::ui::Modal>& one : windows) {
        Shown stage{one, {100, 60}};

        OUGHT(pressed(stage, talcite::ui::Code::f1));
        OUGHT(dynamic_cast<twa::ui::Help*>(stage.modals->current()) != nullptr);

        const talcite::Snapshot seen = stage.seen();

        OUGHT(line_of(seen, "Libraries") > 0);
        OUGHT(line_of(seen, "A library is a folder with a hidden .twa folder inside") > line_of(seen, "Libraries"));
        OUGHT(line_of(seen, "Remove library… either forgets the library") > 0);
        OUGHT(line_of(seen, "Function keys") < 0);
    }
}

// F1 opens the help at the nearest chapter also in the windows that have none of their own: the
// filter and the history at Panels and Libraries, search in the editor at Editor, the choice of a
// program at Opening files.
TRIAL("F1: the filter, search, Open with and history windows open their nearest chapter") {
    const std::vector<std::pair<std::shared_ptr<talcite::ui::Modal>, std::string>> windows{
        {std::make_shared<twa::ui::FilterDialog>(twa::ui::Sieving{}), "Panels"},
        {std::make_shared<twa::ui::FindDialog>(twa::ui::FindDialog::Mode::find), "Editor"},
        {std::make_shared<twa::ui::OpenWithDialog>(std::string{".mkv"}, std::vector<talcite::Application>{}), "Opening files"},
        {std::make_shared<twa::ui::HistoryDialog>(std::vector<twa::shelf::Entry>{}, nooked("twa-ksztalt-f1-historia")), "Libraries"}};

    for (const auto& [one, chapter] : windows) {
        Shown stage{one, {100, 60}};

        OUGHT(pressed(stage, talcite::ui::Code::f1));
        OUGHT(dynamic_cast<twa::ui::Help*>(stage.modals->current()) != nullptr);
        OUGHT(line_of(stage.seen(), chapter) >= 0);
    }
}

// F1 in a window opens the help at that window's chapter, above it; an unknown chapter means the
// beginning.
TRIAL("F1: help opens at the chapter of the window it was called from") {
    twa::Settings settings;

    Shown stage{options(settings), {100, 30}};

    OUGHT(pressed(stage, talcite::ui::Code::f1));
    OUGHT(dynamic_cast<twa::ui::Help*>(stage.modals->current()) != nullptr);

    const talcite::Snapshot seen = stage.seen();

    OUGHT(line_of(seen, "Restore the default of the setting") > 0);
    OUGHT(line_of(seen, "Function keys") < 0);

    // The rules for writing keys stand in the options chapter, since the Shortcuts page only points
    // to them.
    OUGHT(line_of(seen, "On the Shortcuts page alternatives go after a comma") > 0);

    twa::shelf::Plan plan;

    plan.library = twa::shelf::Library{nooked("twa-ksztalt-f1"), twa::shelf::Layout::jellyfin, twa::shelf::Realm::film};

    Shown planned{std::make_shared<twa::ui::ReviewDialog>(defaults(), plan), {100, 30}};

    OUGHT(pressed(planned, talcite::ui::Code::f1));
    OUGHT(line_of(planned.seen(), "Plan window") > 0);
    OUGHT(line_of(planned.seen(), "Function keys") < 0);

    // The plan chapter says, below its keys, how the work goes from the looking through the
    // library to the result, then what its sections mean.
    const talcite::Snapshot chapter = planned.seen();

    OUGHT(line_of(chapter, "The library is looked through") > line_of(chapter, "Plan window"));
    OUGHT(line_of(chapter, "The list has sections.") > line_of(chapter, "The library is looked through"));

    // The marks of the rows, the offers of the decision and the cases of a drop close the chapter,
    // in that order, on the pages further on.
    std::vector<std::string> rows;
    std::vector<std::string> last;

    for (int page = 0; page < 20; ++page) {
        const talcite::Snapshot seen = planned.seen();

        std::vector<std::string> now;

        for (int y = 0; y < seen.size().high; ++y) now.push_back(read(seen, y));

        if (now == last) break;

        rows.insert(rows.end(), now.begin(), now.end());
        last = std::move(now);

        OUGHT(pressed(planned, talcite::ui::Code::pagedown));
    }

    const auto row_of = [&rows](const std::string& text) {
        for (std::size_t at = 0; at < rows.size(); ++at)
            if (rows[at].find(text) != std::string::npos) return static_cast<int>(at);

        return -1;
    };

    OUGHT(row_of("Every row has a mark before its name") > row_of("The list has sections."));
    OUGHT(row_of("Enter opens the candidates of the sources") > row_of("Every row has a mark before its name"));
    OUGHT(row_of("Dropping into a library works the same way") > row_of("Enter opens the candidates of the sources"));

    const stdfs::path root = nooked("twa-ksztalt-f1-karta");

    twa::shelf::Item item;

    item.card.identity.title = "Heat";
    item.path = root / "Heat (1995)";
    item.nfo = item.path / "movie.nfo";

    Shown card{carded(item, twa::shelf::Library{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}),
               {100, 30}};

    OUGHT(pressed(card, talcite::ui::Code::f1));
    OUGHT(line_of(card.seen(), "Next field or button") > 0);
    OUGHT(line_of(card.seen(), "Function keys") < 0);

    Shown chosen{std::make_shared<twa::ui::CandidatesDialog>(twa::shelf::Identity{}, std::vector<twa::shelf::Ranked>{},
                                                             twa::shelf::Search{}),
                 {100, 30}};

    OUGHT(pressed(chosen, talcite::ui::Code::f1));
    OUGHT(line_of(chosen.seen(), "Pick the candidate") > 0);
    OUGHT(line_of(chosen.seen(), "Function keys") < 0);

    Shown whole{std::make_shared<twa::ui::Help>("nonsense"), {100, 30}};

    OUGHT(line_of(whole.seen(), "Function keys") > 0);
}
