#include "twa/mailbox.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/plan.hpp"
#include "twa/settings.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// Synchronized folders: the core of mailboxes. The three-way comparison (each side today against
// the ledger) is computed without the disk; plans, the ledger and delivery run on real folders.

namespace {

namespace stdfs = std::filesystem;

using namespace twa::mail;

using Seconds = std::chrono::sys_seconds;

// A point in time `seconds` after the epoch.
Seconds at(long long seconds) { return Seconds{std::chrono::seconds{seconds}}; }

// A listed file of the given size and change time, optionally runnable.
Found found(std::uintmax_t size, long long seconds, bool runnable = false) { return Found{Stamp{size, at(seconds)}, runnable}; }

// A size and change time.
Stamp stamp(std::uintmax_t size, long long seconds) { return Stamp{size, at(seconds)}; }

// A test mailbox of the given kind between two folders, in asking mode.
Mailbox box(Kind kind, stdfs::path here = "/tu", stdfs::path there = "/tam") {
    return Mailbox{"probna", std::move(here), std::move(there), kind, Mode::asking, {}, false};
}

// The difference at `where` in a survey, or null when there is none.
const Difference* difference(const Survey& one, const stdfs::path& where) {
    for (const Difference& each : one.differences)
        if (each.at == where) return &each;

    return nullptr;
}

// Writes a file with the given content, creating its folders.
void written(const stdfs::path& where, const std::string& what) {
    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << what;
}

// The whole content of a file.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// A post office keeping its ledgers in `folder`, with the given shelves.
Post post(const stdfs::path& folder, std::vector<twa::shelf::Library> shelves = {}) {
    return Post{folder / "skrzynki", std::move(shelves), twa::codecs::json()};
}

// Whether any of the choices concerns `where`.
bool has(const std::vector<Choice>& these, const stdfs::path& where) {
    return std::any_of(these.begin(), these.end(), [&where](const Choice& one) { return one.at == where; });
}

}

// --- Comparison ----------------------------------------------------------------------------------

TRIAL("Mailbox: a sending one sees new, changed and removed files on its own side") {
    const Ledger base{"/tu", "/tam",
                      {Record{"zmieniony.mkv", stamp(10, 100), stamp(10, 100)},
                       Record{"usuniety.mkv", stamp(5, 100), stamp(5, 100)},
                       Record{"spokojny.mkv", stamp(7, 100), stamp(7, 100)},
                       // It was only here, never went across, and is gone now: nothing to remove.
                       Record{"zniknal.mkv", stamp(4, 100), std::nullopt}}};

    const Survey made = compared(box(Kind::sending), base,
                                 {{"nowy.mkv", found(3, 200)}, {"zmieniony.mkv", found(11, 300)}, {"spokojny.mkv", found(7, 100)}},
                                 {{"zmieniony.mkv", found(10, 100)}, {"usuniety.mkv", found(5, 100)}, {"spokojny.mkv", found(7, 100)}});

    SAME(made.differences.size(), std::size_t{3});

    const Difference* fresh = difference(made, "nowy.mkv");
    const Difference* altered = difference(made, "zmieniony.mkv");
    const Difference* removed = difference(made, "usuniety.mkv");

    OUGHT(fresh != nullptr && fresh->change == Change::fresh && fresh->from == Side::here);
    OUGHT(altered != nullptr && altered->change == Change::altered && altered->from == Side::here);
    OUGHT(removed != nullptr && removed->change == Change::removed && removed->from == Side::here);
}

// A change on the side the mailbox does not carry from is not a change to deliver: a sending mailbox
// takes nothing from the other end, and a receiving one sends nothing.
TRIAL("Mailbox: a change on the other side does not flow against the kind") {
    const Ledger base{"/tu", "/tam", {Record{"film.mkv", stamp(10, 100), stamp(10, 100)}}};

    const Listing here{{"film.mkv", found(10, 100)}};
    const Listing there{{"film.mkv", found(12, 300)}, {"obcy.mkv", found(1, 1)}};

    OUGHT(compared(box(Kind::sending), base, here, there).differences.empty());

    const Survey receiving = compared(box(Kind::receiving), base, here, there);

    SAME(receiving.differences.size(), std::size_t{2});
    OUGHT(difference(receiving, "film.mkv")->from == Side::there);
    OUGHT(difference(receiving, "obcy.mkv")->change == Change::fresh);

    const Survey both = compared(box(Kind::both), base, Listing{{"film.mkv", found(10, 100)}, {"nasz.mkv", found(2, 2)}}, there);

    SAME(both.differences.size(), std::size_t{3});
    OUGHT(difference(both, "nasz.mkv")->from == Side::here);
    OUGHT(difference(both, "obcy.mkv")->from == Side::there);
}

// Both sides changed differently is a conflict, in every kind, since overwriting would lose someone's
// change. Both changed the same way: nothing. Both removed: nothing.
TRIAL("Mailbox: a change on both sides is a conflict, the same change is nothing") {
    const Ledger base{"/tu", "/tam",
                      {Record{"a.mkv", stamp(1, 100), stamp(1, 100)}, Record{"b.mkv", stamp(1, 100), stamp(1, 100)},
                       Record{"c.mkv", stamp(1, 100), stamp(1, 100)}}};

    const Survey made = compared(box(Kind::sending), base, {{"a.mkv", found(2, 200)}, {"b.mkv", found(3, 300)}},
                                 {{"a.mkv", found(5, 500)}, {"b.mkv", found(3, 300)}});

    SAME(made.differences.size(), std::size_t{1});

    const Difference* clash = difference(made, "a.mkv");

    OUGHT(clash != nullptr && clash->change == Change::clash);
    OUGHT(clash->here == std::optional<Stamp>{stamp(2, 200)} && clash->there == std::optional<Stamp>{stamp(5, 500)});
}

// Without a ledger (the first time, or lost): what is on one side is new; the same file on both
// sides is nothing; a different one is a conflict. Nothing looks removed.
TRIAL("Mailbox: without a ledger nothing is removed, a different file on both sides is a conflict") {
    const Survey made = compared(box(Kind::both), Ledger{"/tu", "/tam", {}},
                                 {{"tylko-tu.mkv", found(1, 1)}, {"ten-sam.mkv", found(4, 100)}, {"rozny.mkv", found(4, 100)}},
                                 {{"tylko-tam.mkv", found(1, 1)}, {"ten-sam.mkv", found(4, 101)}, {"rozny.mkv", found(9, 100)}});

    SAME(made.differences.size(), std::size_t{3});
    OUGHT(difference(made, "tylko-tu.mkv")->change == Change::fresh);
    OUGHT(difference(made, "tylko-tam.mkv")->change == Change::fresh);
    OUGHT(difference(made, "rozny.mkv")->change == Change::clash);
    OUGHT(difference(made, "ten-sam.mkv") == nullptr);
}

// Time with the medium's tolerance: two seconds (FAT) and an hour of daylight saving shift (FAT32)
// are the same file.
TRIAL("Mailbox: the FAT grain and a one-hour shift are not a change") {
    const Ledger base{"/tu", "/tam", {Record{"film.mkv", stamp(10, 1000), stamp(10, 1000)}}};

    OUGHT(compared(box(Kind::both), base, {{"film.mkv", found(10, 1002)}}, {{"film.mkv", found(10, 1000 + 3600)}})
              .differences.empty());
    SAME(compared(box(Kind::both), base, {{"film.mkv", found(10, 1003)}}, {{"film.mkv", found(10, 1000)}}).differences.size(),
         std::size_t{1});
}

// Only new and changed files that do not run on their own are chosen without asking; a removal, a
// conflict and an executable file wait for the user.
TRIAL("Mailbox: only safe changes go without asking") {
    const Ledger base{"/tu", "/tam",
                      {Record{"stary.mkv", stamp(1, 1), stamp(1, 1)}, Record{"spor.mkv", stamp(1, 1), stamp(1, 1)}}};

    const Survey made = compared(box(Kind::both), base,
                                 {{"nowy.mkv", found(1, 1)}, {"setup.exe", found(1, 1, true)}, {"spor.mkv", found(2, 2)}},
                                 {{"stary.mkv", found(1, 1)}, {"spor.mkv", found(3, 3)}});

    const std::vector<Choice> safe = unasked(made);

    SAME(safe.size(), std::size_t{1});
    OUGHT(has(safe, "nowy.mkv"));
    OUGHT(difference(made, "setup.exe")->risky);
    OUGHT(offered(made) == safe);
}

TRIAL("Mailbox: a runnable file by its real extension and the execute bit") {
    for (const char* one : {"setup.exe", "SETUP.EXE", "a.BaT", "skrypt.ps1", "x.sh", "skrot.lnk", "app.AppImage", "lib.dll"})
        OUGHT(risky(one, false));

    for (const char* one : {"film.mkv", "napisy.srt", "plakat.jpg", "exe", "film.exe.mkv"}) OUGHT(!risky(one, false));

    OUGHT(risky("film.mkv", true));

    // A right-to-left override changes how the name looks, not its extension: "film", U+202E,
    // "4pm.exe" shows on screen as "...exe.mp4", but in bytes it is an .exe file.
    OUGHT(risky(talcite::fs::from_string("film\xE2\x80\xAE" "4pm.exe"), false));

    // A file's risk is judged on the side it flows from: in a receiving mailbox, the other end.
    const Survey incoming = compared(box(Kind::receiving), {}, {{"film.mkv", found(2, 2, true)}},
                                     {{"program", found(1, 1, true)}, {"film.mkv", found(3, 3, false)}});

    const Difference* runnable = difference(incoming, "program");

    OUGHT(runnable != nullptr && runnable->risky && runnable->from == Side::there);
}

// Items for the drop-in plan: what lies directly in the mailbox and has something waiting in it; a
// film with subtitles is one item.
TRIAL("Mailbox: items for the library are folders and files directly in the mailbox") {
    const Survey made = compared(box(Kind::sending), Ledger{"/tu", "/tam", {}},
                                 {{stdfs::path{"Heat (1995)"} / "Heat.mkv", found(1, 1)},
                                  {stdfs::path{"Heat (1995)"} / "Heat.srt", found(1, 1)},
                                  {"solaris.mkv", found(1, 1)}},
                                 {});

    const std::vector<stdfs::path> made_items = items(made);

    SAME(made_items.size(), std::size_t{2});
    OUGHT(std::find(made_items.begin(), made_items.end(), stdfs::path{"/tu"} / "Heat (1995)") != made_items.end());
    OUGHT(std::find(made_items.begin(), made_items.end(), stdfs::path{"/tu"} / "solaris.mkv") != made_items.end());
}

// --- Delivery plan -------------------------------------------------------------------------------

// A new file: the folders on the way, then bringing it. A changed one: the old version to the bin,
// then bringing. A removed one: the bin alone. A choice outside the differences or against the kind
// does nothing.
TRIAL("Mailbox: the delivery plan makes folders, trashes and brings") {
    const Ledger base{"/tu", "/tam",
                      {Record{"zmieniony.mkv", stamp(1, 1), stamp(1, 1)}, Record{"usuniety.mkv", stamp(1, 1), stamp(1, 1)}}};

    const Survey made = compared(box(Kind::sending), base,
                                 {{stdfs::path{"a"} / "b" / "nowy.mkv", found(1, 1)}, {"zmieniony.mkv", found(2, 2)}},
                                 {{"zmieniony.mkv", found(1, 1)}, {"usuniety.mkv", found(1, 1)}});

    const std::vector<Choice> chosen{Choice{stdfs::path{"a"} / "b" / "nowy.mkv", Side::here},
                                     Choice{"zmieniony.mkv", Side::here}, Choice{"usuniety.mkv", Side::here},
                                     Choice{"nie-ma.mkv", Side::here}, Choice{"zmieniony.mkv", Side::there}};

    const std::vector<twa::shelf::Plan> plans = planned(made, chosen, {});

    SAME(plans.size(), std::size_t{1});

    if (plans.size() != 1) return;

    const twa::shelf::Plan& plan = plans.front();

    SAME(plan.library.root, stdfs::path{"/tam"});
    OUGHT(plan.cause == twa::shelf::Cause::sync);
    SAME(plan.placements.size(), std::size_t{3});

    using twa::shelf::Brought;
    using twa::shelf::Made;
    using twa::shelf::Trashed;

    const std::vector<twa::shelf::Step> fresh{Made{"a"}, Made{stdfs::path{"a"} / "b"},
                                              Brought{stdfs::path{"/tu"} / "a" / "b" / "nowy.mkv",
                                                      stdfs::path{"a"} / "b" / "nowy.mkv", false}};

    OUGHT(plan.placements[0].steps == fresh);
    OUGHT(plan.placements[1].steps ==
          (std::vector<twa::shelf::Step>{Trashed{"zmieniony.mkv"}, Brought{stdfs::path{"/tu"} / "zmieniony.mkv", "zmieniony.mkv", false}}));
    OUGHT(plan.placements[2].steps == (std::vector<twa::shelf::Step>{Trashed{"usuniety.mkv"}}));

    for (const twa::shelf::Placement& one : plan.placements) OUGHT(one.standing == twa::shelf::Standing::certain);

    // Two new files in one new folder: the folder is made once, with the first.
    const Survey pair = compared(box(Kind::sending), {},
                                 {{stdfs::path{"a"} / "jeden.mkv", found(1, 1)}, {stdfs::path{"a"} / "dwa.mkv", found(2, 2)}}, {});
    const std::vector<twa::shelf::Plan> paired =
        planned(pair, std::vector<Choice>{Choice{stdfs::path{"a"} / "jeden.mkv", Side::here}, Choice{stdfs::path{"a"} / "dwa.mkv", Side::here}}, {});

    OUGHT(paired.size() == 1 && paired.front().placements.size() == 2);

    if (paired.size() == 1 && paired.front().placements.size() == 2) {
        OUGHT(paired.front().placements[0].steps.front() == twa::shelf::Step{Made{"a"}});
        OUGHT(std::holds_alternative<Brought>(paired.front().placements[1].steps.front()));
    }

    // In a two-way mailbox a new file flows only from the side it appeared on; a choice from the other
    // side does nothing.
    const Survey fresh_here = compared(box(Kind::both), {}, {{"nowy.mkv", found(1, 1)}}, {});

    OUGHT(planned(fresh_here, std::vector<Choice>{Choice{"nowy.mkv", Side::there}}, {}).empty());
}

// The user settles a conflict by choosing a side: the version from the other end flows into the
// mailbox, and the plan and its history belong to the mailbox. A target in a library takes the
// library's history and paths from its root.
TRIAL("Mailbox: a conflict flows the chosen way, and a target in a library takes its history") {
    const Ledger base{"/tu", "/tam", {Record{"spor.mkv", stamp(1, 1), stamp(1, 1)}}};

    const Survey made = compared(box(Kind::both, "/tu", stdfs::path{"/nas"} / "filmy" / "nowe"), Ledger{"/tu", "/nas/filmy/nowe", base.records},
                                 {{"spor.mkv", found(2, 2)}}, {{"spor.mkv", found(3, 3)}});

    const std::vector<twa::shelf::Library> shelves{twa::shelf::Library{stdfs::path{"/nas"} / "filmy"}};

    const std::vector<twa::shelf::Plan> into_here = planned(made, std::vector<Choice>{Choice{"spor.mkv", Side::there}}, shelves);

    SAME(into_here.size(), std::size_t{1});
    OUGHT(!into_here.empty() && into_here.front().library.root == stdfs::path{"/tu"});

    const std::vector<twa::shelf::Plan> into_there = planned(made, std::vector<Choice>{Choice{"spor.mkv", Side::here}}, shelves);

    SAME(into_there.size(), std::size_t{1});

    if (into_there.empty()) return;

    SAME(into_there.front().library.root, stdfs::path{"/nas"} / "filmy");
    OUGHT(into_there.front().placements.front().steps.back() ==
          twa::shelf::Step{twa::shelf::Brought{stdfs::path{"/tu"} / "spor.mkv", stdfs::path{"nowe"} / "spor.mkv", false}});
}

// A conflict in a sending mailbox: only the other end may be overwritten, so a choice "from there"
// does not overwrite the source. Two choices of the same path: the first counts, in the plan and in
// the ledger.
TRIAL("Mailbox: a conflict in a one-way mailbox flows only from its source, a path has one choice") {
    const Ledger base{"/tu", "/tam", {Record{"spor.mkv", stamp(1, 1), stamp(1, 1)}}};

    const Survey made = compared(box(Kind::sending), base, {{"spor.mkv", found(2, 2)}}, {{"spor.mkv", found(3, 3)}});

    SAME(made.differences.size(), std::size_t{1});
    OUGHT(!made.differences.empty() && made.differences.front().change == Change::clash);

    OUGHT(planned(made, std::vector<Choice>{Choice{"spor.mkv", Side::there}}, {}).empty());

    const Ledger kept = advanced(made, std::vector<Choice>{Choice{"spor.mkv", Side::there}},
                                 {{"spor.mkv", found(3, 3)}}, {{"spor.mkv", found(3, 3)}});

    SAME(kept.records.size(), std::size_t{1});
    OUGHT(!kept.records.empty() && kept.records.front().here == stamp(1, 1));

    const Survey both = compared(box(Kind::both), base, {{"spor.mkv", found(2, 2)}}, {{"spor.mkv", found(3, 3)}});
    const std::vector<twa::shelf::Plan> plans =
        planned(both, std::vector<Choice>{Choice{"spor.mkv", Side::there}, Choice{"spor.mkv", Side::here}}, {});

    SAME(plans.size(), std::size_t{1});
    OUGHT(!plans.empty() && plans.front().library.root == stdfs::path{"/tu"});

    const Ledger first = advanced(both, std::vector<Choice>{Choice{"spor.mkv", Side::there}, Choice{"spor.mkv", Side::here}},
                                  {{"spor.mkv", found(3, 3)}}, {{"spor.mkv", found(3, 3)}});

    SAME(first.records.size(), std::size_t{1});
    OUGHT(!first.records.empty() && first.records.front().here == stamp(3, 3));
}

// --- Ledger --------------------------------------------------------------------------------------

// After a delivery: a change that went across is recorded as of today; one not chosen or failed
// keeps its old record, so that it keeps waiting; an unchanged file is recorded as of today.
TRIAL("Mailbox: the ledger after delivery keeps what was not chosen or failed") {
    const Ledger base{"/tu", "/tam", {Record{"czeka.mkv", stamp(1, 1), stamp(1, 1)}}};

    const Survey made = compared(box(Kind::sending), base,
                                 {{"poszedl.mkv", found(5, 5)}, {"czeka.mkv", found(2, 2)}, {"nie-wyszlo.mkv", found(3, 3)},
                                  {"urwany.mkv", found(9, 9)}},
                                 {});

    const std::vector<Choice> chosen{Choice{"poszedl.mkv", Side::here}, Choice{"nie-wyszlo.mkv", Side::here},
                                     Choice{"urwany.mkv", Side::here}};

    // A copy with a different size than the source was cut off and did not go across.
    const Ledger after = advanced(made, chosen,
                                  {{"poszedl.mkv", found(5, 5)}, {"czeka.mkv", found(2, 2)}, {"nie-wyszlo.mkv", found(3, 3)},
                                   {"urwany.mkv", found(9, 9)}},
                                  {{"poszedl.mkv", found(5, 6)}, {"urwany.mkv", found(4, 9)}});

    const auto record = [&after](const stdfs::path& where) -> std::optional<Record> {
        for (const Record& one : after.records)
            if (one.at == where) return one;

        return std::nullopt;
    };

    OUGHT(record("poszedl.mkv") == std::optional<Record>{Record{"poszedl.mkv", stamp(5, 5), stamp(5, 6)}});
    OUGHT(record("czeka.mkv") == std::optional<Record>{Record{"czeka.mkv", stamp(1, 1), stamp(1, 1)}});
    OUGHT(!record("nie-wyszlo.mkv").has_value());
    OUGHT(!record("urwany.mkv").has_value());

    // A second survey after this ledger still sees what was waiting, but no longer what went across.
    const Survey again = compared(box(Kind::sending), after,
                                  {{"poszedl.mkv", found(5, 5)}, {"czeka.mkv", found(2, 2)}, {"nie-wyszlo.mkv", found(3, 3)}},
                                  {{"poszedl.mkv", found(5, 6)}});

    SAME(again.differences.size(), std::size_t{2});
    OUGHT(difference(again, "poszedl.mkv") == nullptr);

    // A removal went across when the other side is gone, and the record leaves the ledger. A move
    // went across when the file is only at the target, and the ledger holds the target alone.
    const Ledger gone{"/tu", "/tam", {Record{"stary.mkv", stamp(1, 1), stamp(1, 1)}}};
    const Survey removal = compared(box(Kind::sending), gone, {}, {{"stary.mkv", found(1, 1)}});

    OUGHT(advanced(removal, std::vector<Choice>{Choice{"stary.mkv", Side::here}}, {}, {}).records.empty());

    Mailbox moving = box(Kind::sending);

    moving.moving = true;

    const Survey moved = compared(moving, {}, {{"film.mkv", found(4, 4)}}, {});
    const Ledger carried = advanced(moved, std::vector<Choice>{Choice{"film.mkv", Side::here}}, {}, {{"film.mkv", found(4, 4)}});

    SAME(carried.records.size(), std::size_t{1});
    OUGHT(!carried.records.empty() && !carried.records.front().here && carried.records.front().there == stamp(4, 4));
}

// The ledger after a drop-in to a library: the brought files are known from the entry's steps, the
// rest keeps waiting.
TRIAL("Mailbox: into a library the ledger knows what the entry brought") {
    const Survey made =
        compared(box(Kind::sending), Ledger{"/tu", "/tam", {}}, {{"heat.mkv", found(1, 1)}, {"solaris.mkv", found(2, 2)}}, {});

    twa::shelf::Entry entry;

    entry.steps = {twa::shelf::Brought{stdfs::path{"/tu"} / "heat.mkv", stdfs::path{"Heat (1995)"} / "Heat (1995).mkv", false}};

    const Ledger after = received(made, entry);

    SAME(after.records.size(), std::size_t{1});
    OUGHT(!after.records.empty() && after.records.front() == Record{"heat.mkv", stamp(1, 1), std::nullopt});

    const Survey again = compared(box(Kind::sending), after, {{"heat.mkv", found(1, 1)}, {"solaris.mkv", found(2, 2)}}, {});

    SAME(again.differences.size(), std::size_t{1});
    OUGHT(difference(again, "solaris.mkv") != nullptr);
}

TRIAL("Mailbox: the ledger to disk and back, also with a name outside UTF-8") {
    const stdfs::path root = nooked("twa-skrzynka-ksiega");
    const Mailbox one = box(Kind::both, root / "tu", root / "tam");

#ifdef _WIN32
    const stdfs::path odd = "film.mkv";
#else
    const stdfs::path odd = stdfs::path{std::string{"Am\xE9lie.mkv"}};
#endif

    const Ledger written_one{one.here, one.there,
                             {Record{stdfs::path{"a"} / odd, stamp(1, 100), std::nullopt},
                              Record{"b.mkv", std::nullopt, stamp(2, 200)}}};

    const Post office = post(root);

    kept(office, one, written_one).get();

    OUGHT(recalled(office, one).get() == written_one);

    // Other ends (the mailbox was redirected) and a broken file give an empty ledger, and the
    // comparison starts from zero.
    Mailbox moved = one;

    moved.there = root / "gdzie-indziej";

    OUGHT(recalled(office, moved).get().records.empty());

    // A stamp of the wrong shape (a negative size, three numbers instead of two) is not a stamp; a
    // record without any stamp drops out, and the rest stays.
    const auto quoted = [](const stdfs::path& where) {
        std::string made;

        for (const char each : talcite::fs::stored(where)) {
            if (each == '\\' || each == '"') made += '\\';

            made += each;
        }

        return "\"" + made + "\"";
    };

    written(office.folder / (one.name + ".json"),
            "{\"version\": 1, \"here\": " + quoted(one.here) + ", \"there\": " + quoted(one.there) +
                ", \"records\": [{\"at\": \"c.mkv\", \"here\": [-1, 5]}, {\"at\": \"d.mkv\", \"here\": [1, 5, 7]},"
                " {\"at\": \"\", \"here\": [1, 5]}, {\"at\": \"e.mkv\", \"here\": [1, 5], \"there\": [2, 6, 0]}]}");

    const Ledger shaped = recalled(office, one).get();

    SAME(shaped.records.size(), std::size_t{1});
    OUGHT(!shaped.records.empty() && shaped.records.front().at == stdfs::path{"e.mkv"} &&
          shaped.records.front().here == stamp(1, 5) && !shaped.records.front().there);

    // Another ledger version starts from zero, although the ends agree.
    written(office.folder / (one.name + ".json"),
            "{\"version\": 2, \"here\": " + quoted(one.here) + ", \"there\": " + quoted(one.there) +
                ", \"records\": [{\"at\": \"e.mkv\", \"here\": [1, 5]}]}");

    OUGHT(recalled(office, one).get().records.empty());

    written(office.folder / (one.name + ".json"), "{ zepsute");

    OUGHT(recalled(office, one).get().records.empty());

    forgotten(office, one).get();

    OUGHT(!stdfs::exists(office.folder / (one.name + ".json")));
}

// The listing of an end: regular files recursively, without .twa, without copies in progress, and
// only the kinds the mailbox carries.
TRIAL("Mailbox: the listing of an end skips .twa, copies in progress and other kinds") {
    const stdfs::path root = nooked("twa-skrzynka-spis");

    written(root / "Heat (1995)" / "Heat.mkv", "wideo");
    written(root / "Heat (1995)" / "Heat.srt", "napisy");
    written(root / "notatka.txt", "x");
    written(root / ".twa" / "history" / "00000001.json", "{}");
    written(root / ".Heat.mkv.a1B2c3.part", "w toku");
    // Similar, but not copies in progress: without the leading dot, and with a dot where talcite
    // does not put one.
    written(root / "xHeat.mkv.a1B2c3.part", "plik");
    written(root / ".Heat.mkv.a1B2c3x.part", "plik");

    const Listing all = listed(root, {}).get();

    SAME(all.size(), std::size_t{5});
    OUGHT(all.count("xHeat.mkv.a1B2c3.part") == 1);
    OUGHT(all.count(".Heat.mkv.a1B2c3x.part") == 1);
    OUGHT(all.count(stdfs::path{"Heat (1995)"} / "Heat.mkv") == 1);
    SAME(all.at(stdfs::path{"Heat (1995)"} / "Heat.mkv").stamp.size, std::uintmax_t{5});

    const Listing films = listed(root, {twa::shelf::Media::video, twa::shelf::Media::subtitle}).get();

    SAME(films.size(), std::size_t{2});
    OUGHT(films.count("notatka.txt") == 0);
}

// --- Settings ------------------------------------------------------------------------------------

TRIAL("Mailbox: settings both ways, a broken entry drops out") {
    const stdfs::path root = nooked("twa-skrzynka-ustawienia");

    twa::Settings settings{root / "settings.json"};

    OUGHT(mailboxes(settings).empty());

    Mailbox one = fresh(root / "tu", root / "tam", Kind::sending);

    SAME(one.name.size(), std::size_t{16});
    OUGHT(fresh(root / "tu", root / "tam", Kind::sending).name != one.name);

    one.mode = Mode::own;
    one.media = {twa::shelf::Media::video, twa::shelf::Media::subtitle};
    one.moving = true;

    Mailbox two = fresh(root / "a", root / "b", Kind::both);

    two.moving = true;

    set_mailboxes(settings, {one, two});

    const std::vector<Mailbox> back = mailboxes(settings);

    SAME(back.size(), std::size_t{2});
    OUGHT(!back.empty() && back.front() == one);
    OUGHT(back.size() == 2 && !back[1].moving);

    // An entry without an end, or with an unknown word, is not a mailbox.
    settings.set("mailboxes", std::vector<std::map<std::string, std::string>>{
                                  {{"name", "x"}, {"here", "/a"}, {"there", ""}, {"kind", "sending"}, {"mode", "ask"}},
                                  {{"name", "y"}, {"here", "/a"}, {"there", "/b"}, {"kind", "wszedzie"}, {"mode", "ask"}},
                                  {{"name", ""}, {"here", "/a"}, {"there", "/b"}, {"kind", "sending"}, {"mode", "ask"}},
                                  {{"name", "z"}, {"here", "/a"}, {"there", "/b"}, {"kind", "both"}, {"mode", "ask"}, {"media", "video,bzdura"},
                                   {"moving", "true"}}});

    const std::vector<Mailbox> sane = mailboxes(settings);

    SAME(sane.size(), std::size_t{1});
    OUGHT(!sane.empty() && sane.front().media == std::vector<twa::shelf::Media>{twa::shelf::Media::video});
    // A two-way mailbox does not move, even when the settings file says so.
    OUGHT(!sane.empty() && !sane.front().moving);

    // An empty list is the built-in value: the entry leaves the settings file instead of staying in it
    // as an empty list.
    OUGHT(settings.changed("mailboxes"));

    set_mailboxes(settings, {});

    OUGHT(mailboxes(settings).empty());
    OUGHT(!settings.changed("mailboxes"));
}

TRIAL("Mailbox: the post office lies next to the settings, with the program's trash period") {
    const stdfs::path root = nooked("twa-skrzynka-poczta");

    twa::Settings settings{root / "ustawienia" / "settings.json"};

    settings.set("shelf", "trash_days", 12);

    const Post post = post_of(settings);

    SAME(post.folder, root / "ustawienia" / "mailboxes");
    OUGHT(post.shelves.empty());
    SAME(post.keep.count(), std::chrono::days{12}.count());
}

TRIAL("Mailbox: mailboxes touching a place are its end and what lies under it") {
    const std::vector<Mailbox> all{Mailbox{"a", "/laptop/skrzynka", "/nas/filmy", Kind::sending, Mode::asking, {}, false},
                                   Mailbox{"b", "/inne", "/jeszcze", Kind::both, Mode::asking, {}, false}};

    SAME(touching(all, "/laptop/skrzynka").size(), std::size_t{1});
    SAME(touching(all, "/nas/filmy/Heat (1995)").size(), std::size_t{1});
    OUGHT(touching(all, "/laptop").empty());
    OUGHT(touching(all, "/laptop/skrzynka-druga").empty());
}

// --- Delivery on disk ----------------------------------------------------------------------------

// A sending mailbox between two folders: a new file goes with the folders on the way, a changed one
// sends the old version to the history bin on the target side, a removed one goes only with
// consent. A second survey after delivery sees nothing but what was not chosen.
TRIAL("Mailbox: delivery of a sending mailbox with history on the target side") {
    const stdfs::path root = nooked("twa-skrzynka-wrzutka");
    const Mailbox one = box(Kind::sending, root / "tu", root / "tam");
    const Post office = post(root);

    written(one.here / "a" / "nowy.mkv", "nowy");
    written(one.here / "zmieniany.mkv", "stary");
    written(one.here / "znika.mkv", "z");

    std::error_code made;

    stdfs::create_directories(one.there, made);

    const Survey first = surveyed(office, one).get();

    SAME(first.differences.size(), std::size_t{3});

    const Delivery initial = delivered(office, first, offered(first)).get();

    SAME(initial.entries.size(), std::size_t{1});
    SAME(inside(one.there / "a" / "nowy.mkv"), std::string{"nowy"});
    OUGHT(surveyed(office, one).get().differences.empty());

    // A change and a removal on the mailbox side.
    written(one.here / "zmieniany.mkv", "nowa wersja");

    std::error_code why;

    stdfs::remove(one.here / "znika.mkv", why);

    const Survey second = surveyed(office, one).get();

    SAME(second.differences.size(), std::size_t{2});
    OUGHT(difference(second, "znika.mkv")->change == Change::removed);
    SAME(offered(second).size(), std::size_t{1});

    const Delivery update = delivered(office, second, offered(second)).get();

    SAME(inside(one.there / "zmieniany.mkv"), std::string{"nowa wersja"});
    OUGHT(stdfs::exists(one.there / "znika.mkv"));
    OUGHT(!update.entries.empty() && update.entries.front().cause == twa::shelf::Cause::sync);

    // The old version lies in the entry's bin on the target side.
    if (!update.entries.empty()) {
        const twa::shelf::History history{one.there, twa::codecs::json()};

        SAME(inside(history.trash(update.entries.front(), "zmieniany.mkv")), std::string{"stary"});
    }

    // The removal keeps waiting, and with consent goes to the bin.
    const Survey third = surveyed(office, one).get();

    SAME(third.differences.size(), std::size_t{1});

    (void)delivered(office, third, std::vector<Choice>{Choice{"znika.mkv", Side::here}}).get();

    OUGHT(!stdfs::exists(one.there / "znika.mkv"));
    OUGHT(surveyed(office, one).get().differences.empty());
}

// A delivery is undone like any history entry: what was brought goes to the bin, and the old version
// returns from the bin.
TRIAL("Mailbox: a delivery can be undone") {
    const stdfs::path root = nooked("twa-skrzynka-cofniecie");
    const Mailbox one = box(Kind::sending, root / "tu", root / "tam");
    const Post office = post(root);

    written(one.here / "film.mkv", "nowy");
    written(one.there / "film.mkv", "stary");

    // Without a ledger a different file on both sides is a conflict; the user takes the mailbox's
    // version.
    const Survey first = surveyed(office, one).get();

    SAME(first.differences.size(), std::size_t{1});
    OUGHT(!first.differences.empty() && first.differences.front().change == Change::clash);

    const Delivery made = delivered(office, first, std::vector<Choice>{Choice{"film.mkv", Side::here}}).get();

    SAME(inside(one.there / "film.mkv"), std::string{"nowy"});
    SAME(made.entries.size(), std::size_t{1});

    if (made.entries.empty()) return;

    const twa::shelf::History history{one.there, twa::codecs::json()};

    // The entry read from disk calls itself a mailbox sync, not a drop-in.
    const std::vector<twa::shelf::Entry> read = history.entries().get();

    OUGHT(!read.empty() && read.back().cause == twa::shelf::Cause::sync);

    const twa::shelf::Plan undo = twa::shelf::reversed(history, made.entries.front()).get();

    // The undo item is its first step, as with a drop-in: the old version returns from the bin to its
    // place.
    OUGHT(!undo.placements.empty() && undo.placements.front().to == stdfs::path{"film.mkv"} &&
          undo.placements.front().from != stdfs::path{"film.mkv"});

    (void)twa::shelf::carried(history, undo).get();

    SAME(inside(one.there / "film.mkv"), std::string{"stary"});
}

// A receiving mailbox that moves: files come from the other end and vanish there, and the folders
// they leave empty are removed; the end itself stays.
TRIAL("Mailbox: a receiving mailbox that moves empties the other end") {
    const stdfs::path root = nooked("twa-skrzynka-odbiorcza");

    Mailbox one = box(Kind::receiving, root / "tu", root / "tam");

    one.moving = true;

    const Post office = post(root);

    written(one.there / "Pobrane" / "film.mkv", "film");

    std::error_code why;

    stdfs::create_directories(one.here, why);

    const Survey first = surveyed(office, one).get();

    SAME(first.differences.size(), std::size_t{1});

    (void)delivered(office, first, offered(first)).get();

    SAME(inside(one.here / "Pobrane" / "film.mkv"), std::string{"film"});
    OUGHT(!stdfs::exists(one.there / "Pobrane"));
    OUGHT(stdfs::exists(one.there));
    OUGHT(surveyed(office, one).get().differences.empty());
}

// A move removes only empty folders after itself: a file the user did not choose stays together
// with its folder.
TRIAL("Mailbox: a move leaves a folder in which something stayed") {
    const stdfs::path root = nooked("twa-skrzynka-zostaje");

    Mailbox one = box(Kind::receiving, root / "tu", root / "tam");

    one.moving = true;

    const Post office = post(root);

    written(one.there / "Pobrane" / "film.mkv", "film");
    written(one.there / "Pobrane" / "drugi.mkv", "drugi");

    std::error_code why;

    stdfs::create_directories(one.here, why);

    const Survey first = surveyed(office, one).get();

    (void)delivered(office, first, std::vector<Choice>{Choice{stdfs::path{"Pobrane"} / "film.mkv", Side::there}}).get();

    SAME(inside(one.here / "Pobrane" / "film.mkv"), std::string{"film"});
    OUGHT(!stdfs::exists(one.there / "Pobrane" / "film.mkv"));
    SAME(inside(one.there / "Pobrane" / "drugi.mkv"), std::string{"drugi"});
}

// A target side whose history cannot be written (a file stands where .twa should be): the delivery
// refuses, but the ledger is written anyway, from what is seen on the disk, so nothing pretends to
// have gone across.
TRIAL("Mailbox: a refusal in the middle of delivery comes back after the ledger is written") {
    const stdfs::path root = nooked("twa-skrzynka-odmowa");
    const Mailbox one = box(Kind::sending, root / "tu", root / "tam");
    const Post office = post(root);

    written(one.here / "film.mkv", "film");
    written(one.there / ".twa", "plik");

    const Survey first = surveyed(office, one).get();

    THREW(delivered(office, first, offered(first)).get());

    OUGHT(stdfs::exists(office.folder / (one.name + ".json")));
    OUGHT(!stdfs::exists(one.there / "film.mkv"));
    SAME(surveyed(office, one).get().differences.size(), std::size_t{1});
}

// A removal from a moving mailbox whose folder on the source side is gone: cleaning up empty folders
// has nothing to read, but the delivery goes to the end and the ledger records what went across.
TRIAL("Mailbox: a missing folder to clean up does not lose the ledger") {
    const stdfs::path root = nooked("twa-skrzynka-sprzatanie");

    Mailbox one = box(Kind::sending, root / "tu", root / "tam");

    one.moving = true;

    const Post office = post(root);

    written(one.here / "a" / "b" / "film.mkv", "film");
    written(one.there / "a" / "b" / "film.mkv", "film");

    const Survey first = surveyed(office, one).get();

    kept(office, one, advanced(first, {}, first.here, first.there)).get();

    std::error_code why;

    stdfs::remove_all(one.here / "a", why);

    const Survey second = surveyed(office, one).get();

    SAME(second.differences.size(), std::size_t{1});
    OUGHT(!second.differences.empty() && second.differences.front().change == Change::removed);

    const Delivery made =
        delivered(office, second, std::vector<Choice>{Choice{stdfs::path{"a"} / "b" / "film.mkv", Side::here}}).get();

    OUGHT(!stdfs::exists(one.there / "a" / "b" / "film.mkv"));
    SAME(made.entries.size(), std::size_t{1});
    OUGHT(made.ledger.records.empty());
    OUGHT(surveyed(office, one).get().differences.empty());
}

// A sending mailbox into a library carries through the drop-in plan: the survey does not read the
// library side, and a plain delivery refuses.
TRIAL("Mailbox: into a library the survey knows the library, and a plain delivery refuses") {
    const stdfs::path root = nooked("twa-skrzynka-biblioteka");
    const Mailbox one = box(Kind::sending, root / "tu", root / "filmy" / "nowe");
    const Post office = post(root, {twa::shelf::Library{root / "filmy"}});

    written(one.here / "heat.mkv", "x");
    written(one.there / "obcy.mkv", "y");

    const Survey made = surveyed(office, one).get();

    OUGHT(made.library.has_value() && made.library->root == root / "filmy");
    OUGHT(made.there.empty());
    SAME(made.differences.size(), std::size_t{1});

    THREW(delivered(office, made, offered(made)).get());

    // A music library has no drop-in plan: a mailbox into it is a plain delivery, with the other side
    // read as always.
    const Post music = post(root, {twa::shelf::Library{root / "filmy", twa::shelf::Layout::neutral, twa::shelf::Realm::music}});
    const Survey tunes = surveyed(music, one).get();

    OUGHT(!tunes.library.has_value());
    SAME(tunes.there.size(), std::size_t{1});
}

// An end that is not there (a disconnected disk) rejects the survey rather than giving an empty
// mailbox, which would mean "everything was removed".
TRIAL("Mailbox: an unreachable end is a refusal, not emptiness") {
    const stdfs::path root = nooked("twa-skrzynka-brak");
    const Mailbox one = box(Kind::both, root / "tu", root / "nie-ma");

    written(one.here / "film.mkv", "x");

    THREW(surveyed(post(root), one).get());
}
