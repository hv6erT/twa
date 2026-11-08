#include "twa/plan.hpp"

#include <algorithm>
#include <cstddef>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <tuple>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"

#include "annals.hpp"
#include "assent.hpp"
#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// Carrying out a plan and undoing an entry. Everything runs on the pool and never returns to the
// loop, so the trials wait on the promises directly (`get`). Plans for the failure trials are put
// together by hand: a `Plan` is a plain value, and a failure is easier to set up on disk than to
// provoke through planning.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A path from a UTF-8 string.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// Whether a copy of the execution is moving its bytes: some of them are borne.
bool copying(const Tally& one) {
    const auto borne = one.borne();

    return borne && borne->first > 0;
}

// A path as UTF-8 with forward slashes, so that expectations read the same on every system.
std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

// The XML codec the planner reads NFO files with.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// Writes a file under the root, creating its directories, and returns its path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// Writes a large file of `much` bytes of one letter under `root`, a mebibyte at a time, and gives
// its path. No trial then holds the whole file in memory: in a 32-bit program under the address
// sanitizer, whose quarantine keeps what was freed, one block of 64 MiB need not be found.
stdfs::path bulky(const stdfs::path& root, const std::string& relative, std::size_t much) {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream out{where, std::ios::binary};
    const std::string piece(std::size_t{1} << 20, 'x');

    for (std::size_t left = much; left > 0;) {
        const std::size_t now = std::min(left, piece.size());

        out.write(piece.data(), static_cast<std::streamsize>(now));

        left -= now;
    }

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

// A film library in the Jellyfin layout at the root.
Library film(const stdfs::path& root) { return Library{root, Layout::jellyfin, Realm::film}; }

// A film library at the root that writes no NFO, so an approval brings only moves.
Library undescribed(const stdfs::path& root) {
    Library made = film(root);

    made.described = false;

    return made;
}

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

// The skipped places with their reasons as one line, separated by " | ".
std::string told(const std::vector<Missed>& missed) {
    std::string made;

    for (const Missed& one : missed) {
        if (!made.empty()) made += " | ";

        made += slashed(one.at) + (one.why == Amiss::taken ? " taken" : one.why == Amiss::gone ? " gone" : " refused");
    }

    return made;
}

// A survey of the tree without .twa: the path, whether it is a directory, and the size and
// modification time of a file. A directory's time changes with every change inside it, so it is not
// compared; a move does not change a file's time.
using Survey = std::map<std::string, std::tuple<bool, std::uintmax_t, std::int64_t>>;

// Surveys the tree under the root, skipping the .twa directory.
Survey scanned(const stdfs::path& root) {
    Survey made;

    std::error_code why;

    for (auto at = stdfs::recursive_directory_iterator{root, why}; at != stdfs::recursive_directory_iterator{};
         at.increment(why)) {
        const stdfs::path relative = at->path().lexically_relative(root);

        if (*relative.begin() == ".twa") {
            at.disable_recursion_pending();

            continue;
        }

        const bool folder = at->is_directory(why);

        made[slashed(relative)] = {folder, folder ? 0 : at->file_size(why),
                                   folder ? 0 : at->last_write_time(why).time_since_epoch().count()};
    }

    return made;
}

// A certain placement of the item at `from` with the given steps.
Placement certain(std::string from, std::vector<Step> steps) {
    Placement made;
    made.from = pathed(from);
    made.steps = std::move(steps);
    made.standing = Standing::certain;

    return made;
}

// A move step between two paths.
Moved moved(const std::string& from, const std::string& to) { return Moved{pathed(from), pathed(to)}; }

// A plan for the film library at the root, made of the given placements.
Plan by_hand(const stdfs::path& root, std::vector<Placement> placements) {
    Plan made;
    made.library = film(root);
    made.placements = std::move(placements);

    return made;
}

constexpr const char* heated =
    "<movie><title>Gorączka</title><originaltitle>Heat</originaltitle><year>1995</year></movie>\n";

}

// --- Execution ------------------------------------------------------------------------------------

// Approved items are certain and go to disk, a doubtful one stays. The closed entry says exactly
// what happened, it is in the history, and the new survey does not take twa's own changes for
// someone else's.
TRIAL("Execution: certain items go to disk, the entry says the same, and the survey does not see its own changes") {
    const stdfs::path root = nooked("twa-wykonanie");

    put(root, "Heat.1995.1080p.mkv", "film");
    put(root, "Heat.1995.1080p.nfo", heated);
    put(root, "Heat.1995.1080p.en.srt", "napisy");
    put(root, "Alien (1979)/alien.mkv", "obcy");
    put(root, "Rocky.1976.mkv", "rocky");

    History history = chronicle(root);

    const Plan plan = approving(planned(undescribed(root), coded()).get(), {pathed("Heat.1995.1080p.mkv"), pathed("Alien (1979)")});
    const auto tally = std::make_shared<Tally>();

    const Entry entry = carried(history, plan, tally).get().value();

    SAME(inside(root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"film"});
    SAME(inside(root / "Heat (1995)" / "Heat (1995).en.srt"), std::string{"napisy"});
    OUGHT(there(root, "Heat (1995)/Heat (1995).nfo"));
    SAME(inside(root / "Alien (1979)" / "Alien (1979).mkv"), std::string{"obcy"});
    OUGHT(there(root, "Rocky.1976.mkv"));
    OUGHT(!there(root, "Heat.1995.1080p.mkv"));

    SAME(told(entry.steps), std::string{"Alien (1979)/alien.mkv -> Alien (1979)/Alien (1979).mkv"
                                        " | made Heat (1995)"
                                        " | Heat.1995.1080p.mkv -> Heat (1995)/Heat (1995).mkv"
                                        " | Heat.1995.1080p.en.srt -> Heat (1995)/Heat (1995).en.srt"
                                        " | Heat.1995.1080p.nfo -> Heat (1995)/Heat (1995).nfo"});
    SAME(entry.starts, (std::vector<std::size_t>{0, 1}));
    OUGHT(entry.missed.empty());
    OUGHT(entry.finished);
    SAME(entry.cause, Cause::tidy);
    OUGHT(!entry.reverts.has_value());

    SAME(tally->done.load(), std::size_t{2});
    SAME(tally->whole.load(), std::size_t{2});

    const std::vector<Entry> all = history.entries().get();

    OUGHT(!all.empty());
    OUGHT(all.back() == entry);
    OUGHT(!noticed(history).has_value());
}

// A failure stops its own item, and the next ones go on. The reason of a failure has a name: the
// target is taken, the source is gone, the system refused. Whatever happened in the stopped item
// before it stopped is taken back, from the end: the item comes whole or not at all, and one taken
// back whole leaves nothing in the entry.
TRIAL("Execution: a taken target, a vanished source and a refusal stop the item, not the execution") {
    const stdfs::path root = nooked("twa-wykonanie-porazki");

    put(root, "a.mkv", "a");
    put(root, "a.srt", "napisy a");
    put(root, "b.mkv", "b");
    put(root, "c.mkv", "c");
    put(root, "d.mkv", "d");
    put(root, "e.mkv", "e");

    const Plan plan = by_hand(root, {
                                        certain("a.mkv", {moved("a.mkv", "b.mkv"), moved("a.srt", "b.srt")}),
                                        certain("gone.mkv", {moved("gone.mkv", "x.mkv")}),
                                        certain("c.mkv", {moved("c.mkv", "nie ma/c.mkv")}),
                                        certain("d.mkv", {Made{pathed("D")}, moved("d.mkv", "D/d.mkv"), moved("d.srt", "D/d.srt")}),
                                        certain("e.mkv", {moved("e.mkv", "E.mkv")}),
                                    });

    const Entry entry = carried(chronicle(root), plan).get().value();

    SAME(told(entry.steps), std::string{"e.mkv -> E.mkv"});
    SAME(told(entry.missed), std::string{"a.mkv taken | gone.mkv gone | c.mkv refused | d.srt gone"});
    SAME(entry.starts, (std::vector<std::size_t>{0}));
    OUGHT(!entry.missed[2].detail.empty());
    SAME(inside(root / "d.mkv"), std::string{"d"});
    OUGHT(!there(root, "D"));

    SAME(inside(root / "a.mkv"), std::string{"a"});
    SAME(inside(root / "b.mkv"), std::string{"b"});
    OUGHT(there(root, "a.srt"));
    OUGHT(!there(root, "b.srt"));
    OUGHT(there(root, "c.mkv"));
    SAME(inside(root / "E.mkv"), std::string{"e"});
    OUGHT(entry.finished);
}

// A better version dropped onto the old one: the old video goes to the trash and the new comes in
// its place. When the system refuses the new one, the old comes back from the trash at once, the
// new stays where it was, and the miss keeps the system's own words, in the entry on disk and in
// the tally too. A film brought in with F6 whose next step is refused goes back where it came from,
// and the folder made for it goes. Undoing the entry then changes nothing: the items did not
// happen.
TRIAL("Execution: a refused replacement brings the old file back from the trash") {
    const stdfs::path root = nooked("twa-wykonanie-wymiana");
    const stdfs::path outside = nooked("twa-wykonanie-wymiana-zewnatrz");

    put(root, "First Blood (1982)/First Blood (1982).mp4", "stary");
    put(root, "First Blood (1982)/First Blood (1982).nfo", "<movie/>");
    put(outside, "Rambo.mp4", "nowy");

    // A target under a folder that does not stand: the system refuses the move.
    Placement one = certain("Rambo.mp4", {Trashed{pathed("First Blood (1982)/First Blood (1982).mp4")},
                                          Brought{outside / "Rambo.mp4", pathed("First Blood (1982)/nie ma/First Blood (1982).mp4"), true}});

    one.from = outside / "Rambo.mp4";

    put(outside, "Sicario.mp4", "sicario");

    Placement two = certain("Sicario.mp4", {Made{pathed("Sicario (2015)")},
                                            Brought{outside / "Sicario.mp4", pathed("Sicario (2015)/Sicario (2015).mp4"), true},
                                            moved("Sicario (2015)/Sicario (2015).mp4", "nie ma/Sicario (2015).mp4")});

    two.from = outside / "Sicario.mp4";

    Plan plan = by_hand(root, {one, two});

    plan.moving = true;
    plan.cause = Cause::drop;

    History history = chronicle(root);

    const auto tally = std::make_shared<Tally>();
    const Entry entry = carried(history, plan, tally).get().value();

    SAME(inside(root / "First Blood (1982)" / "First Blood (1982).mp4"), std::string{"stary"});
    SAME(inside(outside / "Rambo.mp4"), std::string{"nowy"});
    SAME(inside(outside / "Sicario.mp4"), std::string{"sicario"});
    OUGHT(!there(root, "Sicario (2015)"));
    OUGHT(tally->endings().contains(0) && !tally->endings().at(0).detail.empty());

    // An item taken back whole did nothing: the result window gives it no part of the entry.
    OUGHT(tally->endings().contains(1) && !tally->endings().at(1).stepped);
    SAME(told(entry.missed), std::string{"First Blood (1982)/nie ma/First Blood (1982).mp4 refused | Sicario (2015)/Sicario (2015).mp4 refused"});
    OUGHT(!entry.missed.front().detail.empty());
    OUGHT(!stdfs::exists(history.trash(entry, pathed("First Blood (1982)/First Blood (1982).mp4"))));
    OUGHT(entry.steps.empty());

    const std::vector<Entry> all = history.entries().get();

    OUGHT(!all.empty() && !all.back().missed.empty() && all.back().missed.front().detail == entry.missed.front().detail);
    OUGHT(!all.empty() && all.back().steps.empty());

    const Plan back = reversed(history, entry).get();

    (void)carried(history, back).get();

    SAME(inside(root / "First Blood (1982)" / "First Blood (1982).mp4"), std::string{"stary"});
    SAME(inside(outside / "Rambo.mp4"), std::string{"nowy"});
    SAME(inside(outside / "Sicario.mp4"), std::string{"sicario"});
}

// A directory that already exists does not go into the entry, since undoing would throw away a
// directory that is not ours. A file in the directory's place takes the target and stops the item.
// A directory the system cannot create (under a file) is a refusal.
TRIAL("Execution: an existing directory stays out of the entry, a file in its place takes the target") {
    const stdfs::path root = nooked("twa-wykonanie-zastane");

    put(root, "f.mkv", "f");
    put(root, "g.mkv", "g");
    put(root, "G", "to nie katalog");
    put(root, "h.mkv", "h");
    put(root, "H", "też nie katalog");

    std::error_code why;

    stdfs::create_directories(root / "F", why);

    const Plan plan = by_hand(root, {
                                        certain("f.mkv", {Made{pathed("F")}, moved("f.mkv", "F/f.mkv")}),
                                        certain("g.mkv", {Made{pathed("G")}, moved("g.mkv", "G/g.mkv")}),
                                        certain("h.mkv", {Made{pathed("H/pod")}, moved("h.mkv", "H/pod/h.mkv")}),
                                    });

    const Entry entry = carried(chronicle(root), plan).get().value();

    SAME(told(entry.steps), std::string{"f.mkv -> F/f.mkv"});
    SAME(told(entry.missed), std::string{"G taken | H/pod refused"});
    OUGHT(there(root, "g.mkv"));
    OUGHT(there(root, "h.mkv"));
}

// A change made outside twa before execution gets its own entry, before ours; otherwise the new
// survey after execution would swallow it without a trace.
TRIAL("Execution: a change from outside twa enters the history before ours") {
    const stdfs::path root = nooked("twa-wykonanie-spoza");

    put(root, "a.mkv");

    History history = chronicle(root);

    OUGHT(!noticed(history).has_value());

    put(root, "obcy.txt", "ktoś");

    const Entry entry = carried(history, by_hand(root, {certain("a.mkv", {moved("a.mkv", "A.mkv")})})).get().value();

    const std::vector<Entry> all = history.entries().get();

    SAME(all.size(), std::size_t{2});
    SAME(all.front().cause, Cause::outside);
    OUGHT(all.front().steps == std::vector<Step>{Seen{Noticed::appeared, pathed("obcy.txt")}});
    OUGHT(all.front().number < entry.number);
    SAME(told(entry.steps), std::string{"a.mkv -> A.mkv"});
}

// A run halted before it began does not look for changes from outside either: that is a walk of
// the whole library, and the user asked to stop. The change waits for the next run.
TRIAL("Execution: a halt before the start does not walk the library for changes from outside") {
    const stdfs::path root = nooked("twa-wykonanie-spoza-przerwa");

    put(root, "a.mkv");

    History history = chronicle(root);

    OUGHT(!noticed(history).has_value());

    put(root, "obcy.txt", "ktoś");

    const auto stopped = std::make_shared<Tally>();

    stopped->halted.store(true);

    OUGHT(!carried(history, by_hand(root, {certain("a.mkv", {moved("a.mkv", "A.mkv")})}), stopped).get().has_value());
    OUGHT(history.entries().get().empty());

    SAME(noticed(history).value().cause, Cause::outside);
}

// Abort cancels the operation running now (a film being copied in), not only the next item. The
// step waiting for it hears a failure, not a cancellation, so it counts the item as missed and the
// execution goes on to close its entry; an operation watched after the Abort is let go of at once.
TRIAL("Execution: halt cancels the operation the tally watches") {
    Tally tally;

    auto [endless, settle] = talcite::promised<void>();

    bool refused = false;

    talcite::Promise<void> heard =
        tally.watched(std::move(endless)).recover([&refused](const std::exception&) { refused = true; });

    tally.halt();

    std::move(heard).get();

    OUGHT(tally.halted.load());
    OUGHT(refused);
    OUGHT(settle.stop().wait(std::chrono::seconds{5}));

    auto [late, again] = talcite::promised<void>();

    THREW(tally.watched(std::move(late)).get());
    OUGHT(again.stop().wait(std::chrono::seconds{5}));
}

// An operation watched after the Abort is let go of at once, but it began before the Abort and its
// work may still go on, removing what it wrote: `quiet` waits for it, here until the producer lets
// go of its settle, so the step reads the disk only after that.
TRIAL("Execution: quiet waits for an operation let go of at once after the halt") {
    Tally tally;

    tally.halt();

    auto [late, settle] = talcite::promised<void>();

    THREW(tally.watched(std::move(late)).get());
    OUGHT(settle.stop().wait(std::chrono::seconds{5}));

    std::atomic<bool> calmed{false};

    talcite::Promise<void> calm = tally.quiet().then([&calmed] { calmed.store(true); });

    std::this_thread::sleep_for(std::chrono::milliseconds{50});

    OUGHT(!calmed.load());

    {
        const talcite::Settle<void> gone = std::move(settle);
    }

    std::move(calm).get();

    OUGHT(calmed.load());
}

// Only certain items are carried out; the user raises doubtful, clashing and unknown ones to
// certain. `halted` stops before the first item, and no entry is created, since nothing happened. A
// plan without certain items does not create one either.
TRIAL("Execution: only certain items, and a halt before the start touches and records nothing") {
    const stdfs::path root = nooked("twa-wykonanie-tylko-pewne");

    put(root, "a.mkv");
    put(root, "b.mkv");
    put(root, "c.mkv");

    Plan plan = by_hand(root, {
                                  certain("a.mkv", {moved("a.mkv", "A.mkv")}),
                                  certain("b.mkv", {moved("b.mkv", "B.mkv")}),
                                  certain("c.mkv", {moved("c.mkv", "C.mkv")}),
                              });

    plan.placements[1].standing = Standing::doubtful;
    plan.placements[2].standing = Standing::clashing;

    const auto stopped = std::make_shared<Tally>();
    stopped->halted.store(true);

    OUGHT(!carried(chronicle(root), plan, stopped).get().has_value());
    SAME(stopped->done.load(), std::size_t{0});
    SAME(stopped->whole.load(), std::size_t{1});
    OUGHT(there(root, "a.mkv"));
    OUGHT(chronicle(root).entries().get().empty());

    Plan none = plan;

    none.placements[0].standing = Standing::tidy;

    OUGHT(!carried(chronicle(root), none).get().has_value());
    OUGHT(chronicle(root).entries().get().empty());

    const Entry entry = carried(chronicle(root), plan).get().value();

    SAME(told(entry.steps), std::string{"a.mkv -> A.mkv"});
    OUGHT(there(root, "b.mkv"));
    OUGHT(there(root, "c.mkv"));
}

// The entry is created when the first item starts, even if nothing of it succeeds: then it lists only
// the skipped places and has no item to undo.
TRIAL("Execution: the entry is created at the first item, even if nothing of it succeeds") {
    const stdfs::path root = nooked("twa-wykonanie-sama-porazka");

    put(root, "a.mkv", "a");
    put(root, "b.mkv", "b");

    const std::optional<Entry> entry =
        carried(chronicle(root), by_hand(root, {certain("a.mkv", {moved("a.mkv", "b.mkv")})})).get();

    OUGHT(entry.has_value());
    OUGHT(entry->steps.empty());
    OUGHT(entry->starts.empty());
    SAME(told(entry->missed), std::string{"a.mkv taken"});
    OUGHT(entry->finished);
    SAME(chronicle(root).entries().get().size(), std::size_t{1});
}

// The progress is read from another thread while the pool works, with no callbacks, through `Tally`
// alone.
TRIAL("Execution: the progress is read from another thread while it runs") {
    const stdfs::path root = nooked("twa-wykonanie-postep");

    std::vector<Placement> placements;

    for (int at = 0; at < 20; ++at) {
        const std::string name = "film" + std::to_string(at) + ".mkv";

        put(root, name);
        placements.push_back(certain(name, {moved(name, "nowy" + std::to_string(at) + ".mkv")}));
    }

    const auto tally = std::make_shared<Tally>();

    talcite::Promise<std::optional<Entry>> running = carried(chronicle(root), by_hand(root, std::move(placements)), tally);

    std::size_t seen = 0;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};

    while (tally->done.load() < 20 && std::chrono::steady_clock::now() < deadline) {
        seen = std::max(seen, tally->done.load());

        std::this_thread::yield();
    }

    SAME(std::move(running).get().value().steps.size(), std::size_t{20});
    SAME(tally->whole.load(), std::size_t{20});
    OUGHT(seen <= 20);
}

// A long plan is not one chain of promises: the steps go one after another in a coroutine, so
// neither time nor stack grows faster than the number of steps. The journal grows by a few records
// per placement, never by a copy of the entry: a thousand placements leave the plan, a start and the
// outcomes, and nothing else.
TRIAL("Execution: a long plan costs as many records as it has steps") {
    const stdfs::path root = nooked("twa-wykonanie-dlugie");

    std::vector<Placement> placements;

    for (int at = 0; at < 1000; ++at) {
        const std::string name = "f" + std::to_string(at);

        put(root, name + ".mkv");
        placements.push_back(certain(name, {Made{pathed(name)}, moved(name + ".mkv", name + "/" + name + ".mkv")}));
    }

    const auto began = std::chrono::steady_clock::now();

    const Entry entry = carried(chronicle(root), by_hand(root, std::move(placements))).get().value();

    OUGHT(std::chrono::steady_clock::now() - began < std::chrono::seconds{60});
    SAME(entry.steps.size(), std::size_t{2000});
    SAME(entry.starts.size(), std::size_t{1000});
    OUGHT(entry.missed.empty());
    OUGHT(there(root, "f999/f999.mkv"));

    const std::string journal = inside(root / ".twa" / "history" / "00000001.steps");

    SAME(static_cast<std::size_t>(std::count(journal.begin(), journal.end(), '\x1e')), std::size_t{1 + 1000 + 2000});
    OUGHT(journal.size() < std::size_t{3001} * 400);
}

// The history of one library with the plan of another is a programming error; nothing happens.
TRIAL("Execution: a history and a plan from different libraries are an error") {
    const stdfs::path root = nooked("twa-wykonanie-cudza");
    const stdfs::path other = nooked("twa-wykonanie-cudza-inna");

    put(root, "a.mkv");

    THREW((void)carried(chronicle(other), by_hand(root, {certain("a.mkv", {moved("a.mkv", "A.mkv")})})));

    OUGHT(there(root, "a.mkv"));
}

// --- Undo -----------------------------------------------------------------------------------------

// Undoing restores the tree from before execution (created directories go to the entry's trash, not
// into oblivion), and undoing the undo restores the tree after execution. The undo entry knows which
// entry it reverts.
TRIAL("Undo: restores the state before execution, and undoing the undo restores the state after it") {
    const stdfs::path root = nooked("twa-cofniecie");

    put(root, "Heat (1995).mkv", "film");
    put(root, "Heat (1995).pl.srt", "napisy");
    put(root, "alien (1979)/x.mkv", "obcy");
    put(root, "alien (1979)/x.en.srt", "subs");
    put(root, "Worek/Rocky (1976).mkv", "rocky");
    put(root, "Worek/Aliens (1986).mkv", "aliens");

    History history = chronicle(root);

    const Survey before = scanned(root);

    const Entry entry = carried(history, approving(planned(undescribed(root), coded()).get())).get().value();

    const Survey after = scanned(root);

    OUGHT(after != before);
    OUGHT(entry.missed.empty());
    OUGHT(there(root, "Rocky (1976)/Rocky (1976).mkv"));

    const Plan back = reversed(history, entry).get();

    OUGHT(back.clashes.empty());
    SAME(back.cause, Cause::undo);
    SAME(back.reverts, std::optional<std::uint64_t>{entry.number});

    for (const Placement& one : back.placements) SAME(one.standing, Standing::certain);

    const Entry undone = carried(history, back).get().value();

    OUGHT(undone.missed.empty());
    SAME(undone.cause, Cause::undo);
    SAME(undone.reverts, std::optional<std::uint64_t>{entry.number});
    OUGHT(scanned(root) == before);
    OUGHT(stdfs::is_directory(history.trash(undone, pathed("Heat (1995)"))));

    const Entry again = carried(history, reversed(history, undone).get()).get().value();

    OUGHT(again.missed.empty());
    SAME(again.reverts, std::optional<std::uint64_t>{undone.number});
    OUGHT(scanned(root) == after);
    OUGHT(!noticed(history).has_value());
}

// A change of letter case alone is undone like any other. On a case-insensitive system the old name
// "exists", because it is the same thing; undoing recognizes it as free, not as a clash.
TRIAL("Undo: a change of letter case alone comes back") {
    const stdfs::path root = nooked("twa-cofniecie-wielkosc");

    put(root, "heat (1995)/heat (1995).mkv", "film");
    put(root, "heat (1995)/heat (1995).nfo", "<movie><title>Heat</title><year>1995</year></movie>");

    History history = chronicle(root);

    const Survey before = scanned(root);

    const Entry entry = carried(history, approving(planned(undescribed(root), coded()).get())).get().value();

    OUGHT(there(root, "Heat (1995)/Heat (1995).mkv"));
    OUGHT(entry.missed.empty());

    const Plan back = reversed(history, entry).get();

    OUGHT(back.clashes.empty());

    const Entry undone = carried(history, back).get().value();

    OUGHT(undone.missed.empty());
    OUGHT(scanned(root) == before);
}

// An interrupted program leaves an unfinished entry with what had happened so far; it is undone the
// same way as a closed one. An item left open at the end, in which nothing has happened yet, gives
// no undo item.
TRIAL("Undo: an interrupted execution is undone the same way") {
    const stdfs::path root = nooked("twa-cofniecie-przerwane");

    put(root, "a.mkv", "a");
    put(root, "b.mkv", "b");

    History history = chronicle(root);

    const Survey before = scanned(root);

    {
        History::Writing writing =
            history.opened(Cause::tidy, std::nullopt, {{Made{pathed("A")}, moved("a.mkv", "A/a.mkv")}, {moved("b.mkv", "B/b.mkv")}})
                .get();

        writing.started(0).get();

        std::error_code why;

        stdfs::create_directories(root / "A", why);
        stdfs::rename(root / "a.mkv", root / "A" / "a.mkv", why);

        writing.done({0, 0}, Made{pathed("A")}).get();
        writing.done({0, 1}, moved("a.mkv", "A/a.mkv")).get();
        writing.started(1).get();
    }

    const std::vector<Entry> all = history.entries().get();

    OUGHT(!all.back().finished);

    const Plan back = reversed(history, all.back()).get();

    SAME(back.placements.size(), std::size_t{1});

    carried(history, back).get();

    OUGHT(scanned(root) == before);
}

// Undoing forces nothing. A thing whose old place someone has taken is a clash; a thing already back
// is in order; a thing that is nowhere is unknown. A directory that has gained something stays, and
// execution records it as taken.
TRIAL("Undo: what changed afterwards is left alone") {
    const stdfs::path root = nooked("twa-cofniecie-potem");

    put(root, "b1.mkv", "przeniesiony");
    put(root, "a1.mkv", "ktoś tu położył");
    put(root, "a2.mkv", "już wrócił");
    put(root, "D/nowy.txt", "przybyło");

    History history = chronicle(root);

    Entry entry;

    entry.steps = {moved("a1.mkv", "b1.mkv"), moved("a2.mkv", "b2.mkv"), moved("a3.mkv", "b3.mkv"), Made{pathed("D")},
                   Made{pathed("E")}};
    entry.finished = true;

    entry = recorded(root, entry);

    const Plan back = reversed(history, entry).get();

    const auto standing_of = [&back](const std::string& from) {
        for (const Placement& one : back.placements)
            if (slashed(one.from) == from) return one.standing;

        return Standing::tidy;
    };

    SAME(back.placements.size(), std::size_t{5});
    SAME(slashed(back.placements.front().from), std::string{"E"});
    SAME(standing_of("E"), Standing::tidy);
    SAME(standing_of("D"), Standing::certain);
    SAME(standing_of("b3.mkv"), Standing::unknown);
    SAME(standing_of("b2.mkv"), Standing::tidy);
    SAME(standing_of("b1.mkv"), Standing::clashing);

    SAME(back.clashes.size(), std::size_t{1});
    SAME(slashed(back.clashes.front().at), std::string{"a1.mkv"});

    const Entry undone = carried(history, back).get().value();

    OUGHT(undone.steps.empty());
    SAME(told(undone.missed), std::string{"D taken"});
    SAME(inside(root / "a1.mkv"), std::string{"ktoś tu położył"});
    SAME(inside(root / "b1.mkv"), std::string{"przeniesiony"});
    OUGHT(there(root, "D/nowy.txt"));
}

// An item of the entry comes back as one item of the plan (a film directory together with the files
// inside), and its place is the move of the item itself: in undoing a tidy-up the first of its moves
// reversed, in undoing an undo the last. That way a redo shows the item as tidying up did.
TRIAL("Undo: an item of the entry comes back as one item of the plan, placed by the move of the item") {
    const stdfs::path root = nooked("twa-cofniecie-pozycje");

    put(root, "stary/a.mkv", "a");
    put(root, "stary/a.srt", "s");
    put(root, "b.mkv", "b");

    History history = chronicle(root);

    const Survey before = scanned(root);

    const Plan plan = by_hand(root, {
                                        certain("stary", {moved("stary", "Nowy"), moved("Nowy/a.mkv", "Nowy/Nowy.mkv"),
                                                          moved("Nowy/a.srt", "Nowy/Nowy.srt")}),
                                        certain("b.mkv", {Made{pathed("B")}, moved("b.mkv", "B/b.mkv")}),
                                    });

    const Entry entry = carried(history, plan).get().value();

    SAME(entry.starts, (std::vector<std::size_t>{0, 3}));

    const Survey after = scanned(root);

    const Plan back = reversed(history, entry).get();

    SAME(back.placements.size(), std::size_t{2});
    SAME(slashed(back.placements[0].from), std::string{"B/b.mkv"});
    SAME(slashed(back.placements[0].to), std::string{"b.mkv"});
    SAME(told(back.placements[0].steps), std::string{"B/b.mkv -> b.mkv | trashed B"});
    SAME(slashed(back.placements[1].from), std::string{"Nowy"});
    SAME(slashed(back.placements[1].to), std::string{"stary"});
    SAME(told(back.placements[1].steps),
         std::string{"Nowy/Nowy.srt -> Nowy/a.srt | Nowy/Nowy.mkv -> Nowy/a.mkv | Nowy -> stary"});

    const Entry undone = carried(history, back).get().value();

    SAME(undone.starts, (std::vector<std::size_t>{0, 2}));
    OUGHT(scanned(root) == before);

    const Plan again = reversed(history, undone).get();

    SAME(again.placements.size(), std::size_t{2});
    SAME(slashed(again.placements[0].from), std::string{"stary"});
    SAME(slashed(again.placements[0].to), std::string{"Nowy"});
    SAME(slashed(again.placements[1].from), std::string{"b.mkv"});
    SAME(slashed(again.placements[1].to), std::string{"B/b.mkv"});

    for (const Placement& one : again.placements) SAME(one.standing, Standing::certain);

    carried(history, again).get();

    OUGHT(scanned(root) == after);
}

// The steps of an item name places as they were when the step ran: after renaming a directory, after
// renaming a subdirectory in it, after an earlier step of a chain. Undo and redo judge the disk as it
// will look at the moment of the step; moves planned earlier are peeled off from the last one.
TRIAL("Undo: nested renames and a chain go back both ways") {
    const stdfs::path root = nooked("twa-cofniecie-lancuch");

    put(root, "stary/a/x.mkv", "x");
    put(root, "c1.mkv", "c");

    History history = chronicle(root);

    const Survey before = scanned(root);

    const Plan plan = by_hand(root, {
                                        certain("stary", {moved("stary", "Nowy"), moved("Nowy/a", "Nowy/b"),
                                                          moved("Nowy/b/x.mkv", "Nowy/b/y.mkv")}),
                                        certain("c1.mkv", {moved("c1.mkv", "c2.mkv"), moved("c2.mkv", "c3.mkv")}),
                                    });

    const Entry entry = carried(history, plan).get().value();

    OUGHT(entry.missed.empty());

    const Survey after = scanned(root);

    const Plan back = reversed(history, entry).get();

    SAME(told(back.placements[0].steps), std::string{"c3.mkv -> c2.mkv | c2.mkv -> c1.mkv"});

    const Entry undone = carried(history, back).get().value();

    OUGHT(undone.missed.empty());
    OUGHT(scanned(root) == before);

    const Plan again = reversed(history, undone).get();

    for (const Placement& one : again.placements) SAME(one.standing, Standing::certain);

    const Entry redone = carried(history, again).get().value();

    OUGHT(redone.missed.empty());
    OUGHT(scanned(root) == after);
}

// An item in which one step clashes while another could be undone is a clash: all or nothing. An
// item that is neither here nor there is unknown.
TRIAL("Undo: a clash of one step is a clash of the whole item") {
    const stdfs::path root = nooked("twa-cofniecie-pozycja-kolizja");

    put(root, "Nowy/Nowy.mkv", "a");
    put(root, "Nowy/Nowy.srt", "s");
    put(root, "a.srt", "ktoś tu położył");

    History history = chronicle(root);

    Entry entry;

    entry.steps = {moved("a.mkv", "Nowy/Nowy.mkv"), moved("a.srt", "Nowy/Nowy.srt"), moved("c.mkv", "C/c.mkv")};
    entry.starts = {0, 2};
    entry.finished = true;

    entry = recorded(root, entry);

    const Plan back = reversed(history, entry).get();

    SAME(back.placements.size(), std::size_t{2});
    SAME(slashed(back.placements[0].from), std::string{"C/c.mkv"});
    SAME(back.placements[0].standing, Standing::unknown);
    SAME(slashed(back.placements[1].from), std::string{"Nowy/Nowy.mkv"});
    SAME(back.placements[1].standing, Standing::clashing);
    SAME(back.clashes.size(), std::size_t{1});
}

// A file that changed after the entry (a media server rewrote it, someone swapped it by hand)
// makes its item doubtful, with the reason, so the user decides whether to undo it; an item whose
// file stayed as the entry left it stays certain. The trace of each step goes into the history file
// and comes back from it, and another size counts as a change just as another write time does.
TRIAL("Undo: an item whose file changed since the entry is doubtful, the others stay certain") {
    const stdfs::path root = nooked("twa-cofniecie-zmiana");

    put(root, "a.mkv", "film a");
    put(root, "b.mkv", "film b");
    put(root, "c.mkv", "film c");

    History history = chronicle(root);

    const Entry entry = carried(history, by_hand(root, {certain("a.mkv", {moved("a.mkv", "A.mkv")}),
                                                        certain("b.mkv", {moved("b.mkv", "B.mkv")}),
                                                        certain("c.mkv", {moved("c.mkv", "C.mkv")})}))
                            .get()
                            .value();

    SAME(entry.steps.size(), std::size_t{3});
    OUGHT(std::get<Moved>(entry.steps.front()).trace.has_value());
    SAME(std::get<Moved>(entry.steps.front()).trace->size, std::uintmax_t{6});

    const std::vector<Entry> all = history.entries().get();

    OUGHT(all.back() == entry);

    put(root, "B.mkv", "film b, cut anew");

    std::error_code why;

    stdfs::last_write_time(root / "C.mkv", stdfs::last_write_time(root / "C.mkv", why) + std::chrono::hours{30}, why);

    const Plan back = reversed(history, all.back()).get();

    const auto standing_of = [&back](const std::string& from) {
        for (const Placement& one : back.placements)
            if (slashed(one.from) == from) return one.standing;

        return Standing::tidy;
    };

    SAME(back.placements.size(), std::size_t{3});
    SAME(standing_of("A.mkv"), Standing::certain);
    SAME(standing_of("B.mkv"), Standing::doubtful);
    SAME(standing_of("C.mkv"), Standing::doubtful);

    for (const Placement& one : back.placements)
        OUGHT(one.doubts == (one.standing == Standing::doubtful ? std::vector<Doubt>{Doubt::altered} : std::vector<Doubt>{}));

    const Entry undone = carried(history, back).get().value();

    OUGHT(there(root, "a.mkv"));
    OUGHT(there(root, "B.mkv"));
    OUGHT(there(root, "C.mkv"));
    SAME(undone.steps.size(), std::size_t{1});
}

// --- Entry ----------------------------------------------------------------------------------------

// The skipped places and the number of the reverted entry come back from the file. An entry written
// without them still reads, while an entry with an unreadable skipped place is no entry, just as
// with a step.
TRIAL("Entry: the skipped places and the reverted number come back from the file, an old entry still reads") {
    const stdfs::path root = nooked("twa-wpis-pominiete");

    History history = chronicle(root);

    Entry entry;

    entry.cause = Cause::undo;
    entry.steps = {moved("a.mkv", "b.mkv")};
    entry.missed = {Missed{pathed("c.mkv"), Amiss::taken}, Missed{pathed("Gorączka/d.mkv"), Amiss::gone},
                    Missed{pathed("e.mkv"), Amiss::refused}};
    entry.reverts = 7;
    entry.finished = true;

    entry = recorded(root, entry);

    put(root, ".twa/history/00000100.json",
        "{\"version\":1,\"number\":100,\"when\":0,\"cause\":\"tidy\",\"finished\":true,\"steps\":[]}");
    put(root, ".twa/history/00000101.json",
        "{\"version\":1,\"number\":101,\"when\":0,\"cause\":\"tidy\",\"finished\":true,\"steps\":[],"
        "\"missed\":[{\"at\":\"a\",\"why\":\"lost\"}]}");
    put(root, ".twa/history/00000102.json",
        "{\"version\":1,\"number\":102,\"when\":0,\"cause\":\"tidy\",\"finished\":true,\"steps\":[],\"reverts\":0}");
    put(root, ".twa/history/00000103.json",
        "{\"version\":1,\"number\":103,\"when\":0,\"cause\":\"tidy\",\"finished\":true,\"steps\":[],\"missed\":\"a\"}");
    put(root, ".twa/history/00000104.json",
        "{\"version\":1,\"number\":104,\"when\":0,\"cause\":\"tidy\",\"finished\":true,\"steps\":[],"
        "\"missed\":[{\"at\":\"\",\"why\":\"gone\"}]}");

    const std::vector<Entry> all = history.entries().get();

    SAME(all.size(), std::size_t{2});
    OUGHT(all.front() == entry);
    SAME(all.back().number, std::uint64_t{100});
    OUGHT(all.back().missed.empty());
    OUGHT(!all.back().reverts.has_value());
}

// A directory that has become empty goes to the trash: the catch-all folder both films left
// disappears together with the litter left in it: Windows thumbnails, a Synology @eaDir, a macOS
// "._" shadow. The step is in the entry of the item
// that emptied it, so undoing restores the folder before the films come back into it. A directory
// with something left in it stays.
TRIAL("Execution: a directory that became empty goes to the trash with its litter, and undo restores it") {
    const stdfs::path root = nooked("twa-wykonanie-pusty");

    put(root, "Worek/Heat.1995.1080p.mkv", "film");
    put(root, "Worek/Alien.1979.1080p.mkv", "obcy");
    put(root, "Worek/Thumbs.db", "miniatury");
    put(root, "Worek/@eaDir/Heat.1995.1080p.mkv@SynoEAStream", "nas");
    put(root, "Worek/._Alien.1979.1080p.mkv", "cien");
    put(root, "Pelny/Rocky.1976.1080p.mkv", "rocky");
    put(root, "Pelny/Jaws.1975.1080p.mkv", "szczeki");
    put(root, "Pelny/notatki.txt", "zostaje");

    History history = chronicle(root);

    Plan plan = planned(film(root), coded()).get();

    for (Placement& one : plan.placements) one.standing = Standing::certain;

    const Entry entry = carried(history, plan).get().value();

    OUGHT(entry.missed.empty());
    OUGHT(there(root, "Heat (1995)/Heat (1995).mkv"));
    OUGHT(there(root, "Alien (1979)/Alien (1979).mkv"));
    OUGHT(there(root, "Rocky (1976)/Rocky (1976).mkv"));
    OUGHT(!there(root, "Worek"));
    OUGHT(there(root, "Pelny/notatki.txt"));

    // The trash step for the folder is in the entry of the last item that left it, after its moves.
    OUGHT(std::get_if<Trashed>(&entry.steps.back()) != nullptr);

    const Entry undone = carried(history, reversed(history, entry).get()).get().value();

    OUGHT(undone.missed.empty());
    SAME(inside(root / "Worek" / "Heat.1995.1080p.mkv"), std::string{"film"});
    SAME(inside(root / "Worek" / "Thumbs.db"), std::string{"miniatury"});
    SAME(inside(root / "Worek" / "._Alien.1979.1080p.mkv"), std::string{"cien"});
    OUGHT(there(root, "Worek/@eaDir/Heat.1995.1080p.mkv@SynoEAStream"));
    OUGHT(there(root, "Pelny/Rocky.1976.1080p.mkv"));
}

// --- Ends and leftovers ---------------------------------------------------------------------------

// A step that fails in the middle never fails the execution: here the place in the trash cannot be
// made, because a file stands where the entry's trash folder would be. The step is missed, its
// placement stops, the next placement goes on, and the inventory takes in what the entry did.
TRIAL("Execution: a trash that cannot be made misses the step, and the execution goes on") {
    const stdfs::path root = nooked("twa-wykonanie-kosz-zablokowany");

    put(root, "a.nfo", "<movie/>");
    put(root, "b.mkv", "b");
    put(root, ".twa/trash/1", "to nie katalog");

    History history = chronicle(root);

    const Entry entry =
        carried(history, by_hand(root, {certain("a.nfo", {Trashed{pathed("a.nfo")}}), certain("b.mkv", {moved("b.mkv", "c.mkv")})}))
            .get()
            .value();

    SAME(entry.number, std::uint64_t{1});
    SAME(told(entry.missed), std::string{"a.nfo refused"});
    SAME(told(entry.steps), std::string{"b.mkv -> c.mkv"});
    OUGHT(there(root, "a.nfo"));
    OUGHT(!noticed(history).has_value());
}

// Abort in the middle of a copy cuts the copy short, the item is missed, no further item starts, and
// the entry closes as aborted.
TRIAL("Execution: Abort in the middle of a copy closes the entry as aborted") {
    const stdfs::path root = nooked("twa-wykonanie-przerwij");
    const stdfs::path outside = nooked("twa-wykonanie-przerwij-zewnatrz");

    bulky(outside, "big.mkv", std::size_t{64} << 20);
    put(outside, "small.mkv", "s");
    put(root, "a.mkv", "a");

    const auto tally = std::make_shared<Tally>();

    talcite::Promise<std::optional<Entry>> running =
        carried(chronicle(root),
                by_hand(root, {certain("a.mkv", {moved("a.mkv", "A.mkv")}),
                               certain("big.mkv", {Brought{outside / "big.mkv", pathed("big.mkv"), false}}),
                               certain("small.mkv", {Brought{outside / "small.mkv", pathed("small.mkv"), false}})}),
                tally);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};

    // The bytes of the big copy are moving: the rename before it carries none.
    while (!copying(*tally) && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();

    tally->halt();

    const std::optional<Entry> entry = std::move(running).get();

    OUGHT(entry.has_value());

    if (!entry) return;

    SAME(entry->ended, Ended::aborted);
    SAME(told(entry->steps), std::string{"a.mkv -> A.mkv"});
    SAME(told(entry->missed), std::string{"big.mkv refused"});
    OUGHT(!there(root, "big.mkv"));
    OUGHT(!there(root, "small.mkv"));
}

// Giving up the execution (a closed window, the end of the program) cancels it at once, in the
// middle of the copy. When the copy has truly stopped, the entry closes by itself in the
// background, as cut, with what the disk shows.
TRIAL("Execution: giving up in the middle of a copy closes the entry in the background as cut") {
    const stdfs::path root = nooked("twa-wykonanie-rezygnacja");
    const stdfs::path outside = nooked("twa-wykonanie-rezygnacja-zewnatrz");

    bulky(outside, "big.mkv", std::size_t{64} << 20);
    put(root, "a.mkv", "a");

    History history = chronicle(root);

    const auto tally = std::make_shared<Tally>();

    {
        talcite::Promise<std::optional<Entry>> running =
            carried(history,
                    by_hand(root, {certain("a.mkv", {moved("a.mkv", "A.mkv")}),
                                   certain("big.mkv", {Brought{outside / "big.mkv", pathed("big.mkv"), false}})}),
                    tally);

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};

        while (!copying(*tally) && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};

    std::vector<Entry> all = history.entries().get();

    // The closing in the background writes the entry and only then gives the lock back and removes
    // its file, so the trial waits for the last of these.
    while ((all.empty() || !all.front().finished || there(root, ".twa/locks/00000001")) &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds{10});

        all = history.entries().get();
    }

    SAME(all.size(), std::size_t{1});

    if (all.empty()) return;

    OUGHT(all.front().finished);
    SAME(all.front().ended, Ended::cut);
    SAME(told(all.front().steps), std::string{"a.mkv -> A.mkv"});
    OUGHT(!there(root, "big.mkv"));
    OUGHT(!there(root, ".twa/locks/00000001"));
}

// After F6 only the folders something moved out of go, deepest first and only while empty: an empty
// folder that was there before stays, and so does everything of an item that did not run. A folder
// whose every file moved goes.
TRIAL("Execution: after F6 only the folders the move emptied go") {
    const stdfs::path root = nooked("twa-wykonanie-f6");
    const stdfs::path outside = nooked("twa-wykonanie-f6-zewnatrz");

    put(outside, "S/a.mkv", "a");
    put(outside, "S/b.mkv", "b");
    put(outside, "U/Sub/u.mkv", "u");
    put(outside, "T/t.mkv", "t");

    std::error_code why;

    stdfs::create_directories(outside / "S" / "Extras", why);
    stdfs::create_directories(outside / "T" / "Pusty", why);

    Placement first = certain("S", {Made{pathed("S")}, Brought{outside / "S" / "a.mkv", pathed("S/a.mkv"), true},
                                    Brought{outside / "S" / "b.mkv", pathed("S/b.mkv"), true}});
    Placement second = certain("U", {Made{pathed("U")}, Brought{outside / "U" / "Sub" / "u.mkv", pathed("U/u.mkv"), true}});
    Placement third = certain("T", {Brought{outside / "T" / "t.mkv", pathed("T/t.mkv"), true}});

    first.from = outside / "S";
    second.from = outside / "U";
    third.from = outside / "T";
    third.standing = Standing::doubtful;

    Plan plan = by_hand(root, {first, second, third});

    plan.moving = true;
    plan.cause = Cause::drop;

    const Entry entry = carried(chronicle(root), plan).get().value();

    SAME(entry.steps.size(), std::size_t{5});
    OUGHT(stdfs::is_directory(outside / "S" / "Extras"));
    OUGHT(!stdfs::exists(outside / "S" / "a.mkv"));
    OUGHT(!stdfs::exists(outside / "U"));
    OUGHT(stdfs::is_directory(outside / "T" / "Pusty"));
    OUGHT(stdfs::exists(outside / "T" / "t.mkv"));
}

// The trash of entries older than the trash period goes with the next execution, once a day. A
// library's own period, from its description, wins over the program's, and zero keeps everything.
TRIAL("Execution: the trash older than the period goes, by the library's own period first") {
    const auto laid = [](const std::string& name, std::optional<int> days) {
        const stdfs::path root = nooked(name);

        Library made = film(root);

        made.trash_days = days;

        founded(made, twa::codecs::json()).get();

        put(root, "a.mkv", "a");

        Entry old;
        old.when = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()) - std::chrono::days{40};
        old.finished = true;
        old = recorded(root, old);

        put(root, ".twa/trash/" + std::to_string(old.number) + "/stary.mkv", "s");

        (void)carried(chronicle(root), by_hand(root, {certain("a.mkv", {moved("a.mkv", "A.mkv")})}), {}, {},
                      std::chrono::days{30})
            .get();

        return there(root, ".twa/trash/" + std::to_string(old.number));
    };

    OUGHT(!laid("twa-wykonanie-kosz-okres", std::nullopt));
    OUGHT(laid("twa-wykonanie-kosz-okres-wlasny", 100));
    OUGHT(laid("twa-wykonanie-kosz-okres-zero", 0));
}

// Undoing a step whose trash went away with the trash period cannot bring it back, and the plan says
// why, instead of a bare "no longer on disk"; a file missing from a trash that still stands is only
// missing.
TRIAL("Undo: what the trash period took away is told apart from what is merely missing") {
    const stdfs::path root = nooked("twa-cofniecie-po-okresie");

    History history = chronicle(root);

    Entry swept;
    swept.steps = {Trashed{pathed("a.nfo")}};
    swept.starts = {0};
    swept.finished = true;
    swept = recorded(root, swept);

    const Plan gone = reversed(history, swept).get();

    SAME(gone.placements.size(), std::size_t{1});
    SAME(gone.placements.front().standing, Standing::unknown);
    OUGHT(gone.placements.front().doubts == std::vector<Doubt>{Doubt::expired});

    put(root, ".twa/trash/" + std::to_string(swept.number) + "/inny.nfo", "x");

    const Plan missing = reversed(history, swept).get();

    SAME(missing.placements.front().standing, Standing::unknown);
    OUGHT(missing.placements.front().doubts.empty());
}
