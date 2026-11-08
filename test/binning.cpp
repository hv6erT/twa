#include "twa/panels.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/modals.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/plan.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include "xml.hpp"

#include "annals.hpp"
#include "librarymenu.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"

// The library's trash: restoring what was sent there (`restored`), the entries that sent things
// there (`History::binned`), and the trash as a place in a panel, opened from the Library menu,
// where F6 restores through the plan window and F8 deletes for good.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A path from a UTF-8 string.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// A path as UTF-8 with forward slashes, so that expectations read the same on every system.
std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

// Writes a file under the root, creating its directories, and returns its path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// The contents of a file, empty when it cannot be read.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// Whether anything exists at the path under the root.
bool there(const stdfs::path& root, const std::string& relative) {
    std::error_code why;

    return stdfs::exists(root / pathed(relative), why);
}

// The XML codec the planner reads NFO files with.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// The history of the library at the root.
History chronicle(const stdfs::path& root) { return History{root, twa::codecs::json()}; }

// The steps as one line, separated by " | ", for comparison.
std::string told(const std::vector<Step>& steps) {
    std::string made;

    for (const Step& one : steps) {
        if (!made.empty()) made += " | ";

        if (const auto* step = std::get_if<Made>(&one)) made += "made " + slashed(step->at);
        else if (const auto* moved = std::get_if<Moved>(&one)) made += slashed(moved->from) + " -> " + slashed(moved->to);
        else if (const auto* trashed = std::get_if<Trashed>(&one)) made += "trashed " + slashed(trashed->from);
        else made += "?";
    }

    return made;
}

// A finished entry of the given cause that sent these things to the trash, written to the history,
// with the things lying in its folder of the trash.
Entry thrown(const stdfs::path& root, Cause cause, const std::vector<std::string>& things) {
    Entry made;
    made.cause = cause;
    made.when = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    made.finished = true;

    for (const std::string& one : things) {
        made.starts.push_back(made.steps.size());
        made.steps.push_back(Trashed{pathed(one)});
    }

    made = recorded(root, made);

    for (const std::string& one : things) put(root, ".twa/trash/" + std::to_string(made.number) + "/" + one, "z " + one);

    return made;
}

// The first button with the given label in the tree, or null.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// A film library in a fresh folder.
stdfs::path library_at(std::string_view name) {
    const stdfs::path root = nooked(name);

    founded(Library{root}, twa::codecs::json()).get();

    return root;
}

// The row of the panel's table that shows the entry of that name, `..` counted, if there is one.
std::optional<std::size_t> row_of(const twa::ui::Panel& one, std::string_view name) {
    const std::vector<talcite::fs::Entry> all = one.entries();

    for (std::size_t at = 0; at < all.size(); ++at)
        if (talcite::fs::to_string(all[at].where.filename()) == name) return at;

    return std::nullopt;
}

// Puts the cursor of the panel on the entry of that name.
void aimed(twa::ui::Panel& one, std::string_view name) {
    const std::optional<std::size_t> at = row_of(one, name);

    OUGHT(at.has_value());

    if (at) one.table()->which(*at);
}

// Turns the loop until a window is open and the screen shows the text.
bool said_in(talcite::Loop& loop, twa::ui::Panels& one, const std::string& text) {
    return awaited(loop, [&one, &text] {
        return one.modals()->current() != nullptr && anywhere(one.render({{0, 0}, {100, 30}}), text);
    });
}

// The screen with the left panel in the library `root`, its Library menu's trash picked, and the
// panel in the trash's top.
bool binned(talcite::Loop& loop, twa::ui::Panels& one, const stdfs::path& root) {
    one.visit(one.left(), root);

    if (!awaited(loop, [&one, &root] { return one.left()->where() == root && !one.left()->shelving(); })) return false;

    one.left()->table()->focus();

    (void)one.render({{0, 0}, {100, 30}});

    talcite::ui::MenuItem* wanted = library_item(one, LibraryItem::trash);

    if (wanted == nullptr) return false;

    wanted->pick();

    return awaited(loop, [&one] { return one.left()->bin() != nullptr && one.left()->bin_top() && !one.left()->entries().empty(); });
}

}

// --- Restoring -----------------------------------------------------------------------------------

// A thing picked in the trash goes back to the place it was sent from: a file into its film's
// folder that still stands, a folder whose place is free whole, after the folders above it that
// are gone are made again.
TRIAL("Trash: a thing goes back where it was, and the folders above it are made again") {
    const stdfs::path root = nooked("twa-kosz-powrot");

    put(root, "Heat (1995)/Heat (1995).mkv", "film");
    put(root, ".twa/trash/4/Heat (1995)/Heat (1995).nfo", "opis");
    put(root, ".twa/trash/4/Seriale/Lost/S01/e1.mkv", "e1");

    const Plan plan = restored(chronicle(root), {root / ".twa/trash/4/Heat (1995)", root / ".twa/trash/4/Seriale/Lost/S01"}).get();

    SAME(plan.cause, Cause::restore);
    OUGHT(plan.clashes.empty());
    SAME(plan.placements.size(), std::size_t{2});

    if (plan.placements.size() != 2) return;

    SAME(slashed(plan.placements[0].from), std::string{".twa/trash/4/Heat (1995)"});
    SAME(slashed(plan.placements[0].to), std::string{"Heat (1995)"});
    SAME(plan.placements[0].standing, Standing::certain);
    SAME(told(plan.placements[0].steps), std::string{".twa/trash/4/Heat (1995)/Heat (1995).nfo -> Heat (1995)/Heat (1995).nfo"});

    SAME(slashed(plan.placements[1].to), std::string{"Seriale/Lost/S01"});
    SAME(told(plan.placements[1].steps), std::string{"made Seriale | made Seriale/Lost | .twa/trash/4/Seriale/Lost/S01 -> Seriale/Lost/S01"});
}

// An entry's folder picked whole gives each thing in it; a thing inside another one picked goes
// with it; what lies outside the trash, or is the trash itself, is no part of the plan. A thing
// whose place is taken is a clash, and an empty folder whose place holds a folder has nothing left
// to go back.
TRIAL("Trash: an entry picked whole gives its things, a taken place is a clash, an empty folder is tidy") {
    const stdfs::path root = nooked("twa-kosz-wybor");

    put(root, "Alien (1979)/Alien (1979).nfo", "jest");
    put(root, ".twa/trash/9/Alien (1979)/Alien (1979).nfo", "byl");
    put(root, ".twa/trash/9/Rocky (1976)/Rocky (1976).srt", "napisy");

    std::error_code why;

    stdfs::create_directories(root / ".twa/trash/9/Pusty", why);
    stdfs::create_directories(root / "Pusty", why);

    const Plan plan = restored(chronicle(root), {root / ".twa/trash/9", root / ".twa/trash/9/Rocky (1976)/Rocky (1976).srt",
                                                 root / "Alien (1979)", root / ".twa/trash", root / ".twa"})
                          .get();

    SAME(plan.placements.size(), std::size_t{3});

    if (plan.placements.size() != 3) return;

    SAME(slashed(plan.placements[0].to), std::string{"Alien (1979)"});
    SAME(plan.placements[0].standing, Standing::clashing);
    OUGHT(plan.placements[0].steps.empty());
    SAME(plan.clashes.size(), std::size_t{1});
    OUGHT(!plan.clashes.empty() && slashed(plan.clashes.front().at) == "Alien (1979)/Alien (1979).nfo");

    SAME(slashed(plan.placements[1].to), std::string{"Pusty"});
    SAME(plan.placements[1].standing, Standing::tidy);
    OUGHT(plan.placements[1].steps.empty());

    SAME(slashed(plan.placements[2].to), std::string{"Rocky (1976)"});
    SAME(plan.placements[2].standing, Standing::certain);
    SAME(told(plan.placements[2].steps), std::string{".twa/trash/9/Rocky (1976) -> Rocky (1976)"});
}

// Carried out, a restore is an entry of its own: the thing stands in its place again, the folders
// of the trash it left empty are gone, and undoing the restore sends the thing back to the trash,
// into the folders made again for it.
TRIAL("Trash: a restore is an entry, it leaves no empty folders in the trash, and its undo sends things back") {
    const stdfs::path root = nooked("twa-kosz-wpis");

    put(root, "Heat (1995)/Heat (1995).mkv", "film");
    put(root, ".twa/trash/3/Heat (1995)/Heat (1995).nfo", "opis");

    History history = chronicle(root);

    const Entry entry = carried(history, restored(history, {root / ".twa/trash/3"}).get()).get().value();

    SAME(entry.cause, Cause::restore);
    SAME(inside(root / "Heat (1995)" / "Heat (1995).nfo"), std::string{"opis"});
    OUGHT(!there(root, ".twa/trash/3"));
    OUGHT(there(root, ".twa/trash"));

    const Plan back = reversed(history, entry).get();

    SAME(back.placements.size(), std::size_t{1});
    OUGHT(!back.placements.empty() && back.placements.front().standing == Standing::certain);

    (void)carried(history, back).get();

    OUGHT(!there(root, "Heat (1995)/Heat (1995).nfo"));
    SAME(inside(root / ".twa/trash/3/Heat (1995)/Heat (1995).nfo"), std::string{"opis"});
}

// The trash lists the entries that sent things there, newest first, with their moment and cause;
// a folder without an entry is dated by itself and has no cause, while an open entry's trash and a
// folder whose name is no number stay out.
TRIAL("Trash: the entries in the trash, newest first, with their cause") {
    const stdfs::path root = nooked("twa-kosz-wpisy");

    const Entry tidy = thrown(root, Cause::tidy, {"a.nfo"});
    const Entry drop = thrown(root, Cause::drop, {"b.nfo"});

    Entry open;
    open.cause = Cause::tidy;
    open.finished = false;
    open = recorded(root, open);

    put(root, ".twa/trash/" + std::to_string(open.number) + "/c.nfo");
    put(root, ".twa/trash/77/d.nfo");
    put(root, ".twa/trash/inne/e.nfo");

    const std::vector<Binned> listed = chronicle(root).binned().get();

    SAME(listed.size(), std::size_t{3});

    if (listed.size() != 3) return;

    SAME(listed[0].number, std::uint64_t{77});
    OUGHT(!listed[0].cause.has_value());
    OUGHT(listed[0].when.time_since_epoch().count() > 0);
    SAME(listed[1].number, drop.number);
    SAME(listed[1].cause, std::optional<Cause>{Cause::drop});
    SAME(listed[1].when, drop.when);
    SAME(listed[2].number, tidy.number);
    SAME(listed[2].cause, std::optional<Cause>{Cause::tidy});
}

// --- The trash in a panel ------------------------------------------------------------------------

// Library ▸ Library trash… takes the panel to the top of the trash: each entry's folder with its
// cause and how long the trash keeps it, and a title naming the trash. Inside an entry the panel
// shows what it sent there; `..` at the top and Esc lead back where the panel stood.
TRIAL("Trash: the Library menu opens the trash in the panel, and .. or Esc lead back") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path root = library_at("twa-kosz-panel");

    put(root, "Heat (1995)/Heat (1995).mkv", "film");

    const Entry entry = thrown(root, Cause::tidy, {"Heat (1995)/Heat (1995).nfo"});

    // An entry older than the trash period: its own moment in the time column, and gone soon.
    Entry old = thrown(root, Cause::drop, {"Alien (1979)/Alien (1979).nfo"});

    old.when = std::chrono::sys_days{std::chrono::year{2025} / 1 / 2} + std::chrono::hours{12};
    old = recorded(root, old);

    twa::ui::Panels one{settings};

    OUGHT(binned(loop, one, root));

    const talcite::Snapshot top = one.render({{0, 0}, {100, 30}});

    OUGHT(row(top, "/" + std::to_string(old.number)).find("Jan  2  2025") != std::string::npos);
    OUGHT(row(top, "/" + std::to_string(old.number)).find("soon") != std::string::npos);
    const std::string number = std::to_string(entry.number);

    OUGHT(anywhere(top, "Trash of twa-kosz-panel"));
    OUGHT(!row(top, "/" + number).empty());
    OUGHT(row(top, "/" + number).find("tidying") != std::string::npos);
    OUGHT(row(top, "/" + number).find("more days") != std::string::npos);
    OUGHT(anywhere(top, "Cause"));
    OUGHT(anywhere(top, "Left"));
    OUGHT(anywhere(top, "Restore"));

    // Inside the entry what it sent there, under its path in the library.
    aimed(*one.left(), number);

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &root, &number] {
        return one.left()->where() == root / ".twa" / "trash" / number && !one.left()->entries().empty();
    }));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Trash of twa-kosz-panel: " + number));
    OUGHT(one.left()->bin() != nullptr && !one.left()->bin_top());

    // Esc leads back to the library's root, where the panel stood.
    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(awaited(loop, [&one, &root] { return one.left()->where() == root && one.left()->bin() == nullptr; }));
    OUGHT(!anywhere(one.render({{0, 0}, {100, 30}}), "Restore"));

    // `..` at the top leads back too, not into the folder of twa.
    OUGHT(binned(loop, one, root));

    one.left()->table()->which(0);

    OUGHT(one.left()->upward());
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &root] { return one.left()->where() == root && one.left()->bin() == nullptr; }));
}

// F6 in the trash restores what stands under the cursor through the plan window, which speaks of
// restoring; the thing stands in the library again, and F7 does nothing there.
TRIAL("Trash: F6 restores through the plan window, F7 makes nothing") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path root = library_at("twa-kosz-przywroc");

    put(root, "Heat (1995)/Heat (1995).mkv", "film");

    const Entry entry = thrown(root, Cause::tidy, {"Heat (1995)/Heat (1995).nfo"});

    twa::ui::Panels one{settings};

    OUGHT(binned(loop, one, root));

    aimed(*one.left(), std::to_string(entry.number));

    (void)pressed(one, talcite::ui::Code::f7);

    OUGHT(one.modals()->current() == nullptr);

    OUGHT(pressed(one, talcite::ui::Code::f6));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr; }));

    const talcite::Snapshot plan = one.render({{0, 0}, {100, 30}});

    OUGHT(anywhere(plan, "Restore from the trash of twa-kosz-przywroc"));
    OUGHT(anywhere(plan, "After restoring"));
    OUGHT(button(*one.modals()->current(), "Restore 1") != nullptr);

    OUGHT(pressed(one, U'R'));
    OUGHT(said_in(loop, one, "Restored 1 of 1 item."));
    SAME(inside(root / "Heat (1995)" / "Heat (1995).nfo"), std::string{"z Heat (1995)/Heat (1995).nfo"});
    OUGHT(!there(root, ".twa/trash/" + std::to_string(entry.number)));

    const std::vector<Entry> all = chronicle(root).entries().get();

    OUGHT(!all.empty() && all.back().cause == Cause::restore);

    // Ctrl+Z undoes the restore, as any other action.
    one.modals()->close();

    OUGHT(pressed(one, U'z', talcite::ui::Mods{.ctrl = true}));
    OUGHT(said_in(loop, one, "Undo entry " + std::to_string(all.back().number) + ": Restored from the trash, items: 1"));
}

// F8 in the trash asks, saying nothing comes back, and Yes deletes for good, without the trash of
// another entry.
TRIAL("Trash: F8 asks and deletes for good") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path root = library_at("twa-kosz-usun");

    const Entry first = thrown(root, Cause::tidy, {"a.nfo"});
    const Entry second = thrown(root, Cause::drop, {"b.nfo"});

    twa::ui::Panels one{settings};

    OUGHT(binned(loop, one, root));

    aimed(*one.left(), std::to_string(first.number));

    OUGHT(pressed(one, talcite::ui::Code::f8));
    OUGHT(said_in(loop, one, "Delete for good from the trash: " + std::to_string(first.number) + "?"));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "This cannot be undone."));

    OUGHT(pressed(one, U'y'));
    OUGHT(awaited(loop, [&root, &first] { return !there(root, ".twa/trash/" + std::to_string(first.number)); }));
    OUGHT(there(root, ".twa/trash/" + std::to_string(second.number) + "/b.nfo"));
}

// F5 in the trash copies as anywhere; into the same library it is a drop in, through the plan
// window.
TRIAL("Trash: F5 into the same library goes through the plan of a drop in") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path root = library_at("twa-kosz-kopia");

    const Entry entry = thrown(root, Cause::tidy, {"Alien (1979)/Alien (1979).mkv"});

    twa::ui::Panels one{settings, coded()};

    one.visit(one.right(), root);

    OUGHT(awaited(loop, [&one, &root] { return one.right()->where() == root && !one.right()->shelving(); }));
    OUGHT(binned(loop, one, root));

    aimed(*one.left(), std::to_string(entry.number));

    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one, &root, &entry] {
        return one.left()->where() == root / ".twa" / "trash" / std::to_string(entry.number) && !one.left()->entries().empty();
    }));

    aimed(*one.left(), "Alien (1979)");

    OUGHT(pressed(one, talcite::ui::Code::f5));
    OUGHT(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {100, 30}}), "the plan comes first"); }));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr; }));
    OUGHT(anywhere(one.render({{0, 0}, {100, 30}}), "Drop into:"));
}

// An empty trash says so, and the panel stays where it is.
TRIAL("Trash: an empty trash says so") {
    twa::Settings settings;

    settings.set("panel", "guard", 0);

    talcite::Loop loop;

    const stdfs::path root = library_at("twa-kosz-pusty");

    put(root, "Heat (1995)/Heat (1995).mkv", "film");

    twa::ui::Panels one{settings};

    one.visit(one.left(), root);

    OUGHT(awaited(loop, [&one, &root] { return one.left()->where() == root && !one.left()->shelving(); }));

    (void)one.render({{0, 0}, {100, 30}});

    talcite::ui::MenuItem* wanted = library_item(one, LibraryItem::trash);

    OUGHT(wanted != nullptr && wanted->enabled());

    if (wanted == nullptr) return;

    wanted->pick();

    OUGHT(said_in(loop, one, "The trash of twa-kosz-pusty is empty."));
    OUGHT(one.left()->bin() == nullptr);
    SAME(one.left()->where(), root);
}
