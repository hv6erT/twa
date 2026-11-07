#include "twa/plan.hpp"
#include "twa/places.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"

#include "approvals.hpp"
#include "den.hpp"
#include "pathtree.hpp"
#include "probes.hpp"
#include "sourced.hpp"
#include "steps.hpp"

// Carrying out a plan: the placements one after another, each step written ahead in the journal of
// the entry and its outcome after it (`History::Writing`), so that whatever happens to the program
// the entry knows what happened to the disk.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

// One execution: what it carries out and with what, the entry being written once it is open, and
// how it ended. The execution and the closing after a cancellation are never at work at once: the
// latter starts only when the former has truly stopped.
struct Run {
    History history;
    Plan plan;
    std::shared_ptr<Tally> tally;
    codecs::Xml codec;
    std::chrono::days keep{0};

    std::optional<History::Writing> writing;
    bool closed = false;
    bool failed = false;
};

// The failure of an operation cut short by Abort.
std::exception_ptr aborted() { return std::make_exception_ptr(talcite::Rejected{"Aborted."}); }

// The bytes that bringing a file in copies: its size for a copy, or for a move from another volume,
// which talcite carries out as a copy; nothing for a move within the library's volume (`target`),
// which is a rename, or when the size cannot be read. `volumes` keeps the volume of every folder
// asked about, so a folder of many files is asked once. Reads the disk, so it runs on the pool.
std::uintmax_t copied(const Brought& one, const stdfs::path& target, std::map<stdfs::path, stdfs::path>& volumes) {
    std::error_code why;

    const std::uintmax_t size = stdfs::is_regular_file(one.origin, why) ? stdfs::file_size(one.origin, why) : 0;

    if (why || size == 0) return 0;

    if (one.moved) {
        const stdfs::path folder = one.origin.parent_path();

        auto found = volumes.find(folder);

        if (found == volumes.end()) found = volumes.emplace(folder, talcite::fs::mounted(folder).get()).first;

        if (found->second == target) return 0;
    }

    return size;
}

// The bytes that sending a file back where it came from copies: its size when that place lies on
// another volume than the library (`target`), nothing within the volume or when the size cannot be
// read. The volume is that of the folder it was dropped from (`home`), which stands, while the
// folders under it may still be missing.
std::uintmax_t copied(const Returned& one, const stdfs::path& root, const stdfs::path& target,
                      std::map<stdfs::path, stdfs::path>& volumes) {
    std::error_code why;

    const stdfs::path from = root / one.at;
    const std::uintmax_t size = stdfs::is_regular_file(from, why) ? stdfs::file_size(from, why) : 0;

    if (why || size == 0 || !stdfs::is_directory(one.home, why)) return 0;

    auto found = volumes.find(one.home);

    if (found == volumes.end()) found = volumes.emplace(one.home, talcite::fs::mounted(one.home).get()).first;

    return found->second == target ? 0 : size;
}

// The weights of the steps of the placements carried out (`chosen`), in their order, on the pool: a
// file brought in or sent back weighs the bytes it copies (`copied`) and a step, and so does a copy
// of the panels made again, by the bytes of its pieces; every other step
// (a folder made, a rename within the library, an NFO written, a file to the trash) one step, since
// it takes no time worth showing.
std::vector<std::vector<Tally::Weight>> weights_of(const Plan& plan, const std::vector<std::size_t>& chosen) {
    const stdfs::path target = talcite::fs::mounted(plan.library.root).get();

    std::map<stdfs::path, stdfs::path> volumes;
    std::vector<std::vector<Tally::Weight>> made;

    for (const std::size_t at : chosen) {
        std::vector<Tally::Weight>& mine = made.emplace_back();

        for (const Step& step : plan.placements[at].steps) {
            std::uintmax_t bytes = 0;

            if (const auto* brought = std::get_if<Brought>(&step)) bytes = copied(*brought, target, volumes);
            else if (const auto* back = std::get_if<Returned>(&step)) bytes = copied(*back, plan.library.root, target, volumes);
            else if (const auto* again = std::get_if<Copied>(&step))
                for (const Piece& piece : again->pieces) bytes += piece.folder ? 0 : piece.size;

            mine.push_back(Tally::Weight{bytes, 1});
        }
    }

    return made;
}

// The two weights together.
Tally::Weight summed(Tally::Weight one, const Tally::Weight& two) { return {one.bytes + two.bytes, one.steps + two.steps}; }

// Writes the outcome of a step to the entry.
talcite::Promise<void> recorded(History::Writing& writing, Address where, const Outcome& got) {
    if (got.result == Result::done) return writing.done(where, got.step);

    if (got.result == Result::idle) return writing.idle(where);

    return writing.missed(where, got.missed);
}

// After F6 the source folder disappears when it is empty, as in Midnight Commander. The files moved
// one at a time, so empty folders remain after them. Only the folders something actually moved out
// of are candidates, from the folder of each moved file up to the placement's own folder (the
// folder of things it was found in, `Placement::container`, when there is one), and they go deepest
// first, each only while it is empty (`fs::unmade`). A folder that was empty before, a folder of a
// placement that did not run, and anything that still holds something stay.
talcite::Promise<void> pruned(std::vector<std::pair<stdfs::path, stdfs::path>> moved) {
    std::set<stdfs::path> folders;

    for (const auto& [origin, top] : moved) {
        const stdfs::path bound = top.lexically_normal();

        for (stdfs::path up = origin.lexically_normal().parent_path(); twa::within(up, bound) && up.has_relative_path();
             up = up.parent_path()) {
            folders.insert(up);

            if (twa::same(up, bound)) break;
        }
    }

    std::vector<stdfs::path> ordered(folders.begin(), folders.end());

    std::stable_sort(ordered.begin(), ordered.end(), [](const stdfs::path& one, const stdfs::path& two) {
        return std::distance(one.begin(), one.end()) > std::distance(two.begin(), two.end());
    });

    for (const stdfs::path& one : ordered) {
        try {
            co_await talcite::fs::unmade(one);
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
        }
    }
}

// Before the placements: abandoned entries are closed, so that nothing counted below stands on an
// entry nobody will finish; the library is walked once, for the changes made outside twa; and the
// trash is swept when its day has come, by the library's own period (from its description) or the
// program's. A recovery, a description or a sweep that fails stops nothing. The history of the
// panels (`Plan::panel`) has no library to walk and no trash: only the recovery is its.
talcite::Promise<void> prepared(std::shared_ptr<Run> run) {
    try {
        (void)co_await run->history.recovered();
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }

    if (run->plan.panel) co_return;

    (void)co_await run->history.noticed(co_await surveyed(run->history.root()));

    std::chrono::days keep = run->keep;

    try {
        const std::optional<Library> own = co_await found(run->history.root(), run->history.codec());

        if (own && twa::same(own->root, run->history.root()) && own->trash_days) keep = std::chrono::days{*own->trash_days};
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }

    if (keep.count() <= 0) co_return;

    try {
        (void)co_await run->history.swept(keep, Often::daily);
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }
}

// An approval replaces the one in force when the entry opens, read from the ledger now, so that
// undoing brings back exactly what this execution replaced, whatever the plan saw. Without an
// approval among the steps of the placements carried out (`chosen`) the ledger is not read.
talcite::Promise<void> reapproved(std::shared_ptr<Run> run, std::vector<std::size_t> chosen) {
    std::vector<Placement>& places = run->plan.placements;

    const bool approving = std::any_of(chosen.begin(), chosen.end(), [&places](std::size_t at) {
        return std::any_of(places[at].steps.begin(), places[at].steps.end(), [](const Step& step) { return std::holds_alternative<Approved>(step); });
    });

    if (!approving) co_return;

    const Ledger now = co_await talcite::run(talcite::io(), [root = run->history.root(), codec = run->history.codec()] {
        return ledgered(root, codec).whole;
    });

    for (const std::size_t at : chosen)
        for (Step& step : places[at].steps)
            if (auto* one = std::get_if<Approved>(&step)) {
                const Approval* found = now.find(one->print);

                one->before = found != nullptr ? std::optional{*found} : std::nullopt;
            }
}

// The weight of every step of the placements carried out, so that the bar counts the whole plan by
// its bytes, not each file on its own (`Tally::weighed`). Weights that cannot be read come back
// empty, and the tally counts as before.
talcite::Promise<std::vector<std::vector<Tally::Weight>>> weighted(std::shared_ptr<Run> run, std::vector<std::size_t> chosen) {
    std::vector<std::vector<Tally::Weight>> weights;

    try {
        weights = co_await talcite::run(talcite::io(), [run, chosen] { return weights_of(run->plan, chosen); });
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
        weights.clear();
    }

    if (weights.size() != chosen.size()) co_return std::vector<std::vector<Tally::Weight>>{};

    Tally::Weight all;

    for (const std::vector<Tally::Weight>& each : weights)
        for (const Tally::Weight& one : each) all = summed(all, one);

    run->tally->weighed(all);

    co_return weights;
}

// A drop-in keeps, with every file it brings, the folder it was dropped from: undoing F6 sends the
// file back and makes again under it the folders F6 removed, never above it. That is the folder of
// what the person pointed at, or of the folder of things the item was found in, the bound of what
// F6 removes (`pruned`).
void homed(Plan& plan, const std::vector<std::size_t>& chosen) {
    if (plan.cause != Cause::drop) return;

    for (const std::size_t at : chosen) {
        Placement& one = plan.placements[at];
        const stdfs::path home = (one.container.empty() ? one.from : one.container).parent_path();

        for (Step& step : one.steps)
            if (auto* in = std::get_if<Brought>(&step); in != nullptr && in->home.empty()) in->home = home;
    }
}

// What the whole execution gathers from its placements for after them: the files moved out of the
// folders F6 prunes (with the bound of each), the approved items' new places, what twa wrote of the
// items from their sources (`Learnt`, by the items' keys), and the weight already behind the bar.
struct Gathered {
    std::vector<std::pair<stdfs::path, stdfs::path>> moved;
    std::vector<stdfs::path> placed;
    std::vector<std::pair<std::vector<std::string>, Learnt>> learnt;
    Tally::Weight behind;
};

// What the steps of one placement did: how the placement ended, the steps that came about (for
// taking them back), the folders something moved out of, the NFOs written, the posters put, and the
// files brought in by moving, with the bound of what F6 removes.
struct Walked {
    Tally::Ending ending;
    std::vector<std::pair<Address, Step>> came;
    std::set<stdfs::path> emptied;
    std::vector<stdfs::path> noted;
    std::vector<stdfs::path> pictured;
    std::vector<std::pair<stdfs::path, stdfs::path>> carried;
};

// The steps of the placement number `placement` (of those carried out), one after another, each
// recorded in the entry after it. The first missed step ends the placement, because the steps
// inside a folder already refer to its new place. The step that runs counts by the share of its
// operation; once over, it is behind (for a watched copy as soon as its watch ends,
// `Tally::unwatched`), so the bar never steps back. The NFO of an item to fill in takes the
// source's newer values of the fields that changed (`Fill::replaced`); any other only fills in.
talcite::Promise<Walked> walked(std::shared_ptr<Run> run, const Context& on, History::Writing& writing, std::size_t placement,
                                const Placement& one, const Cards& cards, const std::vector<Tally::Weight>* weights, Tally::Weight behind) {
    Walked made;
    Tally::Weight passed = behind;

    for (std::size_t step = 0; step < one.steps.size(); ++step) {
        const Step& wanted = one.steps[step];

        if (weights != nullptr) run->tally->stepping(passed, (*weights)[step]);

        std::optional<std::vector<Card>> mine;
        std::map<std::string, std::vector<Trait>> replaced;

        if (const auto* nfo = std::get_if<Wrote>(&wanted)) {
            mine = cards.of(nfo->at);

            if (one.lacking)
                for (const Fill& each : one.lacking->nfos)
                    if (each.nfo.at == nfo->at) replaced = each.replaced;
        }

        const Outcome got = co_await performed(on, wanted, std::move(mine), std::move(replaced));

        if (weights != nullptr) {
            passed = summed(passed, (*weights)[step]);

            run->tally->stepping(passed, {});
        }

        co_await recorded(writing, Address{placement, step}, got);

        if (got.result == Result::done) {
            made.ending.stepped = true;
            made.came.emplace_back(Address{placement, step}, got.step);
        }

        if (got.result == Result::missed) {
            made.ending.missed = got.missed.why;
            made.ending.detail = got.missed.detail;

            break;
        }

        if (const auto* nfo = std::get_if<Wrote>(&wanted)) made.noted.push_back(nfo->at);

        if (got.result != Result::done) continue;

        if (const auto* shift = std::get_if<Moved>(&got.step); shift != nullptr && inside_incoming(shift->from)) made.pictured.push_back(shift->to);

        if (const auto* shift = std::get_if<Moved>(&got.step); shift != nullptr && !inside_den(shift->from))
            if (const stdfs::path up = shift->from.parent_path(); !up.empty()) made.emptied.insert(up);

        // In a folder of things the folders on the way to the item go too, when emptied.
        if (const auto* in = std::get_if<Brought>(&got.step); in != nullptr && in->moved)
            made.carried.emplace_back(in->origin, one.container.empty() ? one.from : one.container);
    }

    co_return made;
}

// A placement comes in whole or not at all: after a missed step what it did so far is taken back,
// from the end (`reversal`), each reverse an intent of the placement like the clutter, written
// ahead in the journal. A replacement whose new file the system refused gets its old one back from
// the trash. When every reverse came about, the placement changed nothing, and its steps and their
// reverses become idle, as a later record of the same step overrides an earlier one: the entry
// holds none of it, so neither its undo nor the result window finds anything of the item to take
// back. When a reverse is missed, all of it stays in the entry, true to the disk. Nothing of the
// placement counts as done after that: no folder it emptied, no NFO or poster to learn from, no
// source folder to prune.
talcite::Promise<void> reversed(std::shared_ptr<Run> run, const Context& on, History::Writing& writing, std::size_t placement, Walked& made) {
    std::vector<Address> undid;
    bool whole = true;

    for (auto done = made.came.rbegin(); done != made.came.rend(); ++done) {
        const std::vector<Step> back = co_await talcite::run(talcite::io(), [history = run->history, entry = writing.entry(), step = done->second] {
            return reversal(history, entry, step);
        });

        for (const Step& each : back) {
            const Address where = co_await writing.added(placement, each);
            const Outcome got = co_await performed(on, each, std::nullopt);

            co_await recorded(writing, where, got);

            if (got.result == Result::missed) whole = false;
            else if (got.result == Result::done) undid.push_back(where);
        }
    }

    if (whole) {
        for (const auto& [where, step] : made.came) co_await writing.idle(where);

        for (const Address& where : undid) co_await writing.idle(where);

        made.ending.stepped = false;
    }

    made.emptied.clear();
    made.noted.clear();
    made.pictured.clear();
    made.carried.clear();
}

// Folders that have emptied: after a tidy-up placement, every folder something moved out of goes to
// the trash when nothing but clutter is left in it. The execution decides, not the plan: the plan
// does not know which placements the user will tick, so an artist folder whose last ticked album
// moved out shows up only on disk. The steps go to that placement, so undoing takes the folder out
// of the trash before what moved out of it comes back.
talcite::Promise<void> cleared(std::shared_ptr<Run> run, const Context& on, History::Writing& writing, std::size_t placement, Walked& made) {
    if (run->plan.cause != Cause::tidy) co_return;

    for (const stdfs::path& folder : made.emptied) {
        const auto junk = co_await talcite::run(talcite::io(), [root = run->history.root(), folder] { return clutter(root, folder); });

        if (!junk) continue;

        for (const stdfs::path& each : *junk) {
            const Address where = co_await writing.added(placement, Trashed{each});
            const Outcome got = co_await performed(on, Trashed{each}, std::nullopt);

            co_await recorded(writing, where, got);

            if (got.result == Result::done) made.ending.stepped = true;
        }
    }
}

// What twa wrote of an item from its source (`learnt`): the fields of each NFO it wrote as the
// cards have them, by scope (a series' seasons and episodes apart), and the posters it put with the
// addresses they came from (`Placement::posted`), read back from the disk now. Its memory lets a
// later check of the sources tell the source's values from someone's. Nothing for an item without
// keys or without anything written, and nothing when the disk cannot be read back.
talcite::Promise<void> learned(std::shared_ptr<Run> run, const Placement& one, const Cards& cards, const Walked& made, Gathered& into) {
    std::vector<std::string> ids = keys_of(one);

    if (ids.empty() || (made.noted.empty() && made.pictured.empty())) co_return;

    std::vector<std::pair<stdfs::path, std::vector<Card>>> written;

    for (const stdfs::path& at : made.noted)
        if (std::optional<std::vector<Card>> told = cards.of(at); told && !told->empty()) written.emplace_back(at, std::move(*told));

    std::vector<Posted> put;

    for (const stdfs::path& at : made.pictured)
        for (const Posted& each : one.posted)
            if (each.at == at) put.push_back(each);

    try {
        Learnt told = co_await talcite::run(talcite::io(), [root = run->history.root(), xml = run->codec, layout = run->plan.library.layout, written, put] {
            Learnt read;

            for (const auto& [at, these] : written)
                for (const auto& [field, digest] : sourced_in(slurped(root / at), these, layout, xml)) read.fields[field] = digest;

            for (const Posted& each : put) {
                read.posters.push_back(digest_of(slurped(root / each.at)));
                read.addresses[scope_of(each.season)] = each.address;
            }

            return read;
        });

        into.learnt.emplace_back(std::move(ids), std::move(told));
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }
}

// One placement carried out: its steps (`walked`), what a missed step did taken back (`reversed`),
// the clutter of the folders it emptied (`cleared`), and what it wrote learnt (`learned`). The
// whole placement is behind afterwards, the steps a miss left out too: the bar goes on from where
// the next placement starts.
talcite::Promise<void> placed_out(std::shared_ptr<Run> run, const Context& on, History::Writing& writing, std::size_t placement,
                                  std::size_t at, const std::vector<Tally::Weight>* weights, Gathered& into) {
    const Placement& one = run->plan.placements[at];
    const Cards cards{run->plan, one};

    co_await writing.started(placement);

    Walked made = co_await walked(run, on, writing, placement, one, cards, weights, into.behind);

    if (made.ending.missed) co_await reversed(run, on, writing, placement, made);

    into.moved.insert(into.moved.end(), made.carried.begin(), made.carried.end());

    co_await cleared(run, on, writing, placement, made);

    if (approved(one) && !made.ending.missed) into.placed.push_back(one.to.empty() ? one.from : one.to);

    co_await learned(run, one, cards, made, into);

    if (weights != nullptr) {
        for (const Tally::Weight& each : *weights) into.behind = summed(into.behind, each);

        run->tally->stepping(into.behind, {});
    }

    run->tally->ended(at, made.ending);
    run->tally->done.fetch_add(1);
}

// After the entry is closed: the inventory takes in what it touched (one that cannot be saved now
// is brought up to date by the next execution, which finds this entry missing from it); the
// approved items' prints learn their new places (`reprinted`), so that their approvals reach them
// at once, in the lens too; and the memory of the sources (`Sourcing`) learns that the works whose
// details came before the execution (`Placement::sourced`) were asked now, so tidying up does not
// offer to fill in from them again what they did not have until the library's period passes, and
// what twa wrote of them (`learnt`). Whatever cannot be written now is done again later or only
// offered again; none of it fails the execution.
talcite::Promise<void> remembered(std::shared_ptr<Run> run, Entry made, Gathered gathered) {
    try {
        co_await run->history.inventoried(made);
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }

    if (!gathered.placed.empty()) {
        try {
            co_await reprinted(run->history.root(), std::move(gathered.placed), run->history.codec());
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
        }
    }

    std::vector<std::vector<std::string>> asked;

    for (const Placement& one : run->plan.placements)
        if (!one.sourced.empty()) asked.push_back(one.sourced);

    if (asked.empty() && gathered.learnt.empty()) co_return;

    try {
        const stdfs::path root = run->history.root();
        const codecs::Json codec = run->history.codec();
        const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());

        const Sourcing memory = co_await talcite::run(talcite::io(), [root, codec, asked, learnt = std::move(gathered.learnt), now] {
            Sourcing kept = Sourcing::recalled(root, codec);

            for (const std::vector<std::string>& ids : asked) kept.checked(ids, now);

            for (const auto& [ids, what] : learnt) kept.learnt(ids, what);

            return kept;
        });

        co_await memory.kept(root, codec);
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }
}

// The execution itself: what comes before the placements (`prepared`), then the certain placements
// one by one (`placed_out`), in an entry opened with the intents of all their steps, after the
// approvals learnt what they replace (`reapproved`), the steps were weighed (`weighted`) and a
// drop-in's files their home (`homed`). Abort stops before the next placement. At the end the
// source folders F6 emptied go (`pruned`), the entry is closed, as aborted after an Abort, and what
// the execution touched is remembered (`remembered`), unless the history is the panels', which
// remember nothing of a library. When no placement started, there is no entry.
talcite::Promise<std::optional<Entry>> carrying(std::shared_ptr<Run> run) {
    try {
        if (run->tally->halted.load()) co_return std::nullopt;

        co_await prepared(run);

        std::vector<std::size_t> chosen;

        for (std::size_t at = 0; at < run->plan.placements.size(); ++at)
            if (run->plan.placements[at].standing == Standing::certain) chosen.push_back(at);

        if (chosen.empty() || run->tally->halted.load()) co_return std::nullopt;

        co_await reapproved(run, chosen);

        const std::vector<std::vector<Tally::Weight>> weights = co_await weighted(run, chosen);

        homed(run->plan, chosen);

        std::vector<std::vector<Step>> planned;

        for (const std::size_t at : chosen) planned.push_back(run->plan.placements[at].steps);

        run->writing = co_await run->history.opened(run->plan.cause, run->plan.reverts, std::move(planned));

        History::Writing& writing = *run->writing;

        const Context on{run->history, writing.entry(), run->tally, run->codec, run->plan.library.layout};

        Gathered gathered;

        for (std::size_t placement = 0; placement < chosen.size(); ++placement) {
            if (run->tally->halted.load()) break;

            co_await placed_out(run, on, writing, placement, chosen[placement], weights.empty() ? nullptr : &weights[placement], gathered);
        }

        if (run->plan.moving) co_await pruned(std::move(gathered.moved));

        std::optional<Entry> made = co_await writing.closed(run->tally->halted.load() ? Ended::aborted : Ended::done);

        run->closed = true;

        if (!made) co_return std::nullopt;

        if (!run->plan.panel) co_await remembered(run, *made, std::move(gathered));

        co_return made;
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
        run->failed = true;

        throw;
    }
}

}

// The operation of the placement being carried out now: the bar reads its share from it, and Abort
// cuts it short. The step waits for the promise returned here, which ends as the operation does,
// or fails at once on Abort. It fails rather than ending cancelled, so the step still counts as
// missed and the execution goes on to close the entry. After an Abort the next operation is let go
// of at once. The pool sets it and the loop reads it, hence the lock; `halted` is read under it, so
// an Abort either finds the operation here or is seen before the operation is kept. The moment the
// operation's work truly ends, also after it was cut short, is kept apart (`quiet`): a copy
// cancelled in the middle still removes what it wrote, a moment later. So is that of an operation
// let go of at once, which began before the Abort came and may have written already.
talcite::Promise<void> Tally::watched(talcite::Promise<void> now) {
    auto [over, ending] = talcite::promised<void>();

    talcite::SharedPromise<void> running = std::move(now).finally([ending = std::move(ending)]() mutable { (void)ending.value(); }).share();

    {
        const std::lock_guard<std::mutex> held{guard_};

        working_ = std::move(over).share();

        if (!halted.load()) {
            auto [stopped, stopping] = talcite::promised<void>();

            std::vector<talcite::Promise<void>> either;

            either.push_back(running.view());
            either.push_back(std::move(stopped));

            now_ = std::move(running);
            stopping_.emplace(std::move(stopping));

            return talcite::race(std::move(either));
        }
    }

    return talcite::failed<void>(aborted());
}

// The step is over: nothing runs for the bar any more, and in a weighed work the step is behind, so
// the share does not fall back for the moment until the execution says where it stands
// (`stepping`). What the tally held is let go of outside the lock.
void Tally::unwatched() {
    talcite::SharedPromise<void> running;
    std::optional<talcite::Settle<void>> stopping;

    {
        const std::lock_guard<std::mutex> held{guard_};

        running = std::move(now_);
        stopping = std::move(stopping_);

        stopping_.reset();

        behind_ = summed(behind_, running_);
        running_ = {};
    }
}

// Ends when the work of the last watched operation has truly ended, cut short or not; at once when
// none was watched.
talcite::Promise<void> Tally::quiet() const {
    const std::lock_guard<std::mutex> held{guard_};

    return working_ ? working_.view() : talcite::ready();
}

// The works that Abort cuts short (`abortable`), each waiting for it under a number of its own. A
// work that ends by itself takes its wait out again; Abort settles all that remain, and a work that
// comes after it is cut short at once. The works hold it only weakly, so one that ends after its
// tally has gone takes nothing out of a tally that is not there.
struct Tally::Halting {
    std::mutex guard;
    bool halted = false;
    std::uint64_t next = 0;
    std::map<std::uint64_t, talcite::Settle<void>> waiting;
};

// Abort: no further item starts, and the operation running now (a film being copied in) is
// cancelled, so the window does not wait for the rest of a copy of several gigabytes. talcite leaves
// no half-written target; the step counts as missed. The works asked about now (`abortable`) are cut
// short. What the tally held is let go of and settled outside the locks: the operation was the last
// to want it, and dropping it cancels it.
void Tally::halt() {
    halted.store(true);

    talcite::SharedPromise<void> running;
    std::optional<talcite::Settle<void>> stopping;
    std::shared_ptr<Halting> halting;

    {
        const std::lock_guard<std::mutex> held{guard_};

        running = std::move(now_);
        stopping = std::move(stopping_);
        halting = halting_;

        stopping_.reset();
    }

    std::map<std::uint64_t, talcite::Settle<void>> waiting;

    if (halting) {
        const std::lock_guard<std::mutex> held{halting->guard};

        halting->halted = true;
        waiting.swap(halting->waiting);
    }

    if (stopping) (void)stopping->fail(aborted());

    for (auto& [which, one] : waiting) (void)one.value();
}

// The work, cut short when Abort comes: it ends as the work does, or on Abort, when the work is let
// go of, which cancels it, the questions to the sources in flight and their waits for a retry
// included. Without it, Abort would wait for the item being asked about, which may still ask a
// source several times, each with retries after one, two, four seconds and more. Either way the
// promise ends only when the work has truly stopped (`finally`): a callback of the work already
// running, or an answer being delivered just then, still writes into what the caller reads next.
// Abort that has already come cuts the work short at once.
talcite::Promise<void> Tally::abortable(talcite::Promise<void> work) {
    std::shared_ptr<Halting> halting;

    {
        const std::lock_guard<std::mutex> held{guard_};

        // Abort may have come before there was anything to cut short; `halt` sets `halted` before it
        // takes the lock, so a tally made after it knows.
        if (!halting_) {
            halting_ = std::make_shared<Halting>();
            halting_->halted = halted.load();
        }

        halting = halting_;
    }

    auto [ended, ending] = talcite::promised<void>();
    auto [halted_now, halts] = talcite::promised<void>();

    talcite::Promise<void> watched = std::move(work).finally([ending = std::move(ending)]() mutable { (void)ending.value(); });

    std::optional<std::uint64_t> which;

    {
        const std::lock_guard<std::mutex> held{halting->guard};

        if (!halting->halted) {
            which = halting->next++;
            halting->waiting.emplace(*which, std::move(halts));
        }
    }

    if (!which) (void)halts.value();

    std::vector<talcite::Promise<void>> either;

    either.push_back(std::move(watched));
    either.push_back(std::move(halted_now));

    // The wait for Abort is taken out once the race is over, whoever won it, and settled outside the
    // lock, as Abort does.
    return talcite::race(std::move(either))
        .outcome()
        .then([ended = std::move(ended), weak = std::weak_ptr<Halting>{halting}, which](talcite::Outcome<void> how) mutable {
            if (const std::shared_ptr<Halting> halting = weak.lock(); halting && which) {
                std::optional<talcite::Settle<void>> gone;

                {
                    const std::lock_guard<std::mutex> held{halting->guard};

                    if (const auto found = halting->waiting.find(*which); found != halting->waiting.end()) {
                        gone.emplace(std::move(found->second));
                        halting->waiting.erase(found);
                    }
                }

                if (gone) (void)gone->value();
            }

            return std::move(ended).then([how = std::move(how)]() { how.value(); });
        });
}

namespace {

// What a weight counts for the share: its bytes and its steps, so that a step without bytes still
// moves the bar a little and a film moves it as much as it takes time.
double counted(const Tally::Weight& one) { return static_cast<double>(one.bytes) + static_cast<double>(one.steps); }

}

// How an item of the plan (its index among the plan's placements) ended: whether any of its steps
// came about, which tells whether the entry holds it, and why its first missed step was missed. An
// item without an ending never started: the run was halted before it.
void Tally::ended(std::size_t placement, Ending how) {
    const std::lock_guard<std::mutex> held{guard_};

    endings_[placement] = how;
}

// A new run on the tally: the endings of the one before go.
void Tally::unended() {
    const std::lock_guard<std::mutex> held{guard_};

    endings_.clear();
}

// The endings of the items so far, by their index among the plan's placements.
std::map<std::size_t, Tally::Ending> Tally::endings() const {
    const std::lock_guard<std::mutex> held{guard_};

    return endings_;
}

// The weight of the whole work, before it starts (`carrying`): what the share and the bytes borne
// are counted against. Nothing is behind yet.
void Tally::weighed(Weight all) {
    const std::lock_guard<std::mutex> held{guard_};

    all_ = all;
    behind_ = {};
    running_ = {};
}

// Where the work stands: the weight of what is behind, and of the step that runs now, whose watched
// operation (`watched`) tells how far it has come.
void Tally::stepping(Weight behind, Weight now) {
    const std::lock_guard<std::mutex> held{guard_};

    behind_ = behind;
    running_ = now;
}

// The done share between 0 and 1. A weighed work (`weighed`) counts the whole: what is behind, and
// the step that runs now by the share of its watched operation, so a series of many episodes goes
// once from 0 to 1, not once for every file. Unweighed, it is the share of the watched operation
// alone, or 0 when none runs.
double Tally::share() const {
    const std::lock_guard<std::mutex> held{guard_};

    const double now = now_ ? now_.progress().fraction() : 0.0;

    if (!all_ || counted(*all_) <= 0.0) return now;

    return std::clamp((counted(behind_) + counted(running_) * now) / counted(*all_), 0.0, 1.0);
}

// The bytes borne so far and the bytes of the whole work, for a weighed work that carries bytes;
// otherwise nothing.
std::optional<std::pair<std::uint64_t, std::uint64_t>> Tally::borne() const {
    const std::lock_guard<std::mutex> held{guard_};

    if (!all_ || all_->bytes == 0) return std::nullopt;

    const double now = now_ ? now_.progress().fraction() : 0.0;
    const auto carried = behind_.bytes + static_cast<std::uint64_t>(static_cast<double>(running_.bytes) * now);

    return std::pair{std::min(carried, all_->bytes), all_->bytes};
}

// Execution of a plan (see `carrying`). Giving up the promise cancels the execution at once, in
// the middle of its step: a copy cut off leaves no target. When the step has truly stopped, and the
// copy with it, the entry is closed in the background as cut, its intents without an outcome
// settled by the disk; if
// the program ends first, the entry stays open and the next execution closes it. An execution that
// fails because its journal cannot be written leaves the entry open the same way, without touching
// the disk any further. `keep` is the program's trash period, for a library without its own; zero
// never sweeps.
talcite::Promise<std::optional<Entry>> carried(History history, Plan plan, std::shared_ptr<Tally> tally, codecs::Xml codec,
                                               std::chrono::days keep) {
    if (!twa::same(history.root(), plan.library.root))
        throw std::invalid_argument("The history and the plan belong to different libraries.");

    if (!tally) tally = std::make_shared<Tally>();

    std::size_t whole = 0;

    for (const Placement& one : plan.placements)
        if (one.standing == Standing::certain) ++whole;

    tally->done.store(0);
    tally->whole.store(whole);
    tally->unended();

    auto run = std::make_shared<Run>(Run{std::move(history), std::move(plan), std::move(tally), std::move(codec), keep, {}, false, false});

    return carrying(run).finally([run] {
        if (!run->writing || run->closed || run->failed) return;

        run->tally->quiet().then([writing = *run->writing]() mutable { return writing.closed(Ended::cut); }).detach();
    });
}

// Whether the library has room for what the plan brings in: the certain items' files that are
// copied, or moved from another volume (a move within one volume is a rename and takes no room),
// against the free space of the library's volume less `kept` bytes, which must stay free
// (shelf.least_room in the options). Nothing when there is room or nothing to bring; a size or a
// volume that cannot be read counts as nothing, so a doubt never stops a plan by itself.
talcite::Promise<std::optional<Shortage>> roomed(Plan plan, std::uintmax_t kept) {
    return talcite::run(talcite::io(), [plan = std::move(plan), kept]() -> std::optional<Shortage> {
        const stdfs::path target = talcite::fs::mounted(plan.library.root).get();
        const talcite::fs::Space space = talcite::fs::space(plan.library.root).get();

        std::map<stdfs::path, stdfs::path> roots;
        std::uintmax_t needed = 0;

        for (const Placement& one : plan.placements) {
            if (one.standing != Standing::certain) continue;

            for (const Step& step : one.steps) {
                if (const auto* brought = std::get_if<Brought>(&step)) needed += copied(*brought, target, roots);
            }
        }

        const std::uintmax_t free = space.free;

        if (needed == 0 || space.total == 0 || needed + kept <= free) {
            return std::nullopt;
        }

        return Shortage{needed, free, kept};
    });
}
}
