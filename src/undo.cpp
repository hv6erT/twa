#include "twa/plan.hpp"
#include "twa/places.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "approvals.hpp"
#include "clocks.hpp"
#include "den.hpp"
#include "future.hpp"
#include "journal.hpp"
#include "pathtree.hpp"

// Undoing an entry: a plan computed against today's disk, as it will be at the moment of each step,
// after the moves planned before it. The disk of tomorrow is kept as a map of the future: for every
// place a planned move touched, whether something arrives there (and from where it lies today) or
// leaves it.
namespace twa::shelf {

// Where the thing that will be at `tomorrow` lies today: under the deepest place something
// arrives at, the same path under where that thing lies today; without one, the place itself.
std::filesystem::path Future::today(const std::filesystem::path& tomorrow) const {
    const std::filesystem::path at = tomorrow.lexically_normal();

    const auto* found = tree::deepest(events_, at, [](const Event& one) { return one.arrived; });

    if (found == nullptr) return at;

    if (found->first == at) return found->second.from;

    return found->second.from / at.lexically_relative(found->first);
}

// Whether what lies at `tomorrow` today will be gone before the step: the deepest planned event on
// the place or above it takes it away.
bool Future::vacated(const std::filesystem::path& tomorrow) const {
    const auto* found = tree::deepest(events_, tomorrow.lexically_normal(), [](const Event&) { return true; });

    return found != nullptr && !found->second.arrived;
}

// A planned move. What was planned under the source travels with it to the target, replacing what
// was planned under the target; the source is left, and the target gets what lies today where the
// source's thing does.
void Future::moved(const std::filesystem::path& from, const std::filesystem::path& to) {
    const std::filesystem::path source = from.lexically_normal();
    const std::filesystem::path target = to.lexically_normal();

    std::filesystem::path lies = today(source);

    tree::move_below(events_, source, target);

    events_.insert_or_assign(source, Event{false, {}});
    events_.insert_or_assign(target, Event{true, std::move(lies)});
}

// A thing leaves the library: what was planned under it goes with it, and its place is left.
void Future::left(const std::filesystem::path& from) {
    const std::filesystem::path source = from.lexically_normal();

    tree::erase_below(events_, source);

    events_.insert_or_assign(source, Event{false, {}});
}

// A thing comes into the library at `to` from outside it, where it lies today (`origin`, an
// absolute path, never looked up in the map: only places in the library are).
void Future::came(const std::filesystem::path& to, const std::filesystem::path& origin) {
    const std::filesystem::path target = to.lexically_normal();

    tree::erase_below(events_, target);

    events_.insert_or_assign(target, Event{true, origin});
}

namespace {

namespace stdfs = std::filesystem;

// The undoing of one step, against today's disk and the moves planned before it. `altered` marks
// a step whose file is no longer what the step left there, `expired` one whose earlier version the
// trash period took away, `stranded` a thing that cannot go back where it came from and goes to the
// trash instead.
struct Undone {
    Placement placement;
    std::optional<Clash> clash;
    std::optional<Stranded> stranded{};
    bool altered = false;
    bool expired = false;
};

// Whether the entry's folder in the trash or among the kept versions is gone as a whole: the sweep
// after the trash period removes it in one piece.
bool swept_away(const History& history, const Entry& entry, std::string_view kind) {
    std::error_code why;

    return !stdfs::exists(den_of(history.root()) / stdfs::path{kind} / std::to_string(entry.number), why);
}

// Undoes one step: the placement that reverses it and its standing, plus the clash if there is one;
// nothing for a step that has no reverse (`Seen`). A step that would be undone, while its file has
// another size or write time than the step left (rewritten by a media server, swapped by hand, or
// a history copied from another library), is marked altered; a step without a trace never is. The
// approvals in force today (`ledger`) say what an approval goes back from.
std::optional<Undone> undone(const History& history, const Entry& entry, const Step& step, const Future& future,
                             const Ledger& ledger) {
    std::error_code why;

    const auto stands = [&history, &why, &future](const stdfs::path& relative) {
        return !future.vacated(relative) && stdfs::exists(stdfs::symlink_status(history.root() / future.today(relative), why));
    };

    const auto checked = [&history, &future](Undone made, const stdfs::path& relative, const std::optional<Trace>& trace) {
        if (!trace || made.placement.standing != Standing::certain) return made;

        const std::optional<Trace> now = traced_at(history.root() / future.today(relative));

        made.altered = now && (now->size != trace->size || !simultaneous(now->changed, trace->changed));

        return made;
    };

    // The thing goes back from `now` to `then`.
    const auto back = [&](const stdfs::path& now, const stdfs::path& then) {
        Undone made;
        made.placement.from = now;
        made.placement.to = then;

        if (!stands(now)) {
            made.placement.standing = stands(then) ? Standing::tidy : Standing::unknown;

            return made;
        }

        made.placement.steps.push_back(Moved{now, then});

        if (!stands(then) ||
            stdfs::equivalent(history.root() / future.today(now), history.root() / future.today(then), why)) {
            made.placement.standing = Standing::certain;
        } else {
            made.placement.standing = Standing::clashing;
            made.clash = Clash{then, {now}};
        }

        return made;
    };

    // A poster came from `incoming`; undoing does not put it back there but into the trash, like
    // anything twa added.
    const auto dropped = [&](const stdfs::path& at) {
        Undone made;
        made.placement.from = at;
        made.placement.to = at;

        if (stands(at)) {
            made.placement.steps.push_back(Trashed{at});
            made.placement.standing = Standing::certain;
        } else {
            made.placement.standing = Standing::tidy;
        }

        return made;
    };

    if (const auto* one = std::get_if<Moved>(&step); one != nullptr && inside_incoming(one->from))
        return checked(dropped(one->to), one->to, one->trace);

    if (const auto* one = std::get_if<Moved>(&step)) return checked(back(one->to, one->from), one->to, one->trace);

    // A thing a drop-in took from outside with F6 goes back where it came from (`Returned`), into
    // the folders F6 emptied and removed, made again under the folder it was dropped from (`home`),
    // which twa never removes. An entry from before that folder was kept takes the thing's own
    // folder for it, so nothing is made again. When that folder is not there (a drive or a share
    // not connected) or something stands at the thing's place, it cannot go back: it goes to the
    // library's trash, and the plan says why (`Stranded`). A redo brought it in again the same way,
    // so undoing the redo returns it too. A copy (F5), whose source stayed, and what a mailbox
    // brought go to the trash: the trash keeps them for the library's trash period.
    if (const auto* one = std::get_if<Brought>(&step)) {
        const bool dropped_in = entry.cause == Cause::drop || entry.cause == Cause::redo;

        if (!dropped_in || !one->moved || !stands(one->at)) return checked(dropped(one->at), one->at, one->trace);

        const stdfs::path home = one->home.empty() ? one->origin.parent_path() : one->home;
        const stdfs::path up = one->origin.parent_path();
        const bool under = !one->home.empty() && twa::within(up, home);

        std::optional<Amiss> stuck;

        if (!stdfs::is_directory(home, why) || (!under && !stdfs::is_directory(up, why))) stuck = Amiss::gone;
        else if (stdfs::exists(stdfs::symlink_status(one->origin, why))) stuck = Amiss::taken;

        if (stuck) {
            Undone made = dropped(one->at);

            made.stranded = Stranded{one->origin, stuck == Amiss::gone ? home : one->origin, *stuck};

            return checked(std::move(made), one->at, one->trace);
        }

        Undone made;
        made.placement.from = one->at;
        made.placement.to = one->at;
        made.placement.steps.push_back(Returned{one->at, one->origin, home});
        made.placement.standing = Standing::certain;

        return checked(std::move(made), one->at, one->trace);
    }

    // What went back where it came from comes into the library again, when it still lies there and
    // its place in the library is free; with its place taken it is a clash.
    if (const auto* one = std::get_if<Returned>(&step)) {
        Undone made;
        made.placement.from = one->at;
        made.placement.to = one->at;

        if (!stdfs::exists(stdfs::symlink_status(one->origin, why))) {
            made.placement.standing = stands(one->at) ? Standing::tidy : Standing::unknown;

            return made;
        }

        made.placement.steps.push_back(Brought{one->origin, one->at, true, std::nullopt, one->home});

        if (stands(one->at)) {
            made.placement.standing = Standing::clashing;
            made.clash = Clash{one->at, {one->at}};
        } else {
            made.placement.standing = Standing::certain;
        }

        if (made.placement.standing != Standing::certain || !one->trace) return made;

        const std::optional<Trace> now = traced_at(one->origin);

        made.altered = now && (now->size != one->trace->size || !simultaneous(now->changed, one->trace->changed));

        return made;
    }

    // An NFO that twa created goes to the trash; a completed one goes to the trash too, and the
    // version from that entry's `kept/` comes back in its place. Without that version there is
    // nothing to go back to.
    if (const auto* one = std::get_if<Wrote>(&step)) {
        if (one->fresh) return checked(dropped(one->at), one->at, one->trace);

        const stdfs::path was = history.kept(entry, one->at).lexically_relative(history.root());

        if (!stands(was)) {
            Undone made;
            made.placement.from = one->at;
            made.placement.to = one->at;
            made.placement.standing = Standing::unknown;
            made.expired = swept_away(history, entry, "kept");

            return made;
        }

        Undone made = dropped(one->at);

        made.placement.steps.push_back(Moved{was, one->at});
        made.placement.standing = Standing::certain;

        return checked(std::move(made), one->at, one->trace);
    }

    if (const auto* one = std::get_if<Trashed>(&step)) {
        Undone made = back(history.trash(entry, one->from).lexically_relative(history.root()), one->from);

        made.expired = made.placement.standing == Standing::unknown && swept_away(history, entry, "trash");

        return made;
    }

    // An approval goes back to the one in force before it. When the ledger already holds that one,
    // there is nothing to undo; when it holds neither (a later entry approved the item anew), the
    // person decides, as for a file changed since the entry.
    if (const auto* one = std::get_if<Approved>(&step)) {
        Undone made;
        made.placement.from = one->at;
        made.placement.to = one->at;

        const Approval* now = ledger.find(one->print);

        const auto holds = [now](const std::optional<Approval>& wanted) { return now != nullptr ? wanted && *now == *wanted : !wanted; };

        if (holds(one->before)) {
            made.placement.standing = Standing::tidy;

            return made;
        }

        made.placement.steps.push_back(
            Approved{one->print, one->at, now != nullptr ? std::optional{*now} : std::nullopt, one->before});
        made.placement.standing = Standing::certain;
        made.altered = !holds(one->after);

        return made;
    }

    if (const auto* one = std::get_if<Made>(&step)) {
        Undone made;
        made.placement.from = one->at;

        if (stands(one->at)) {
            made.placement.steps.push_back(Trashed{one->at});
            made.placement.standing = Standing::certain;
        } else {
            made.placement.standing = Standing::tidy;
        }

        return made;
    }

    return std::nullopt;
}

// What goes back from the trash for one thing picked there: `from` lies in an entry's trash, `to`
// is its place in the library, both relative to the root. Where nothing stands at the place, the
// thing goes there whole, after the folders above it that are missing are made; a folder whose
// place holds a folder goes back thing by thing into it, and anything else standing at a place is
// a clash.
void returned(const stdfs::path& root, const stdfs::path& from, const stdfs::path& to, Placement& into,
              std::vector<Clash>& clashes) {
    std::error_code why;

    const stdfs::file_status there = stdfs::symlink_status(root / to, why);

    if (!stdfs::exists(there)) {
        std::vector<stdfs::path> missing;

        for (stdfs::path up = to.parent_path(); !up.empty() && !stdfs::exists(stdfs::symlink_status(root / up, why)); up = up.parent_path())
            missing.push_back(up);

        for (auto at = missing.rbegin(); at != missing.rend(); ++at) into.steps.push_back(Made{*at});

        into.steps.push_back(Moved{from, to});

        return;
    }

    if (stdfs::is_directory(there) && stdfs::is_directory(stdfs::symlink_status(root / from, why))) {
        std::vector<stdfs::path> names;

        for (const auto& one : stdfs::directory_iterator{root / from, why}) names.push_back(one.path().filename());

        std::sort(names.begin(), names.end());

        for (const stdfs::path& name : names) returned(root, from / name, to / name, into, clashes);

        return;
    }

    clashes.push_back(Clash{to, {from}});
}

}

// Undoing is a plan computed against today's disk, from the end of the entry, with one plan
// placement per placement of the entry (`starts`): a film comes back whole, together with its
// subtitles and poster, so the tick box in the window undoes or keeps all of it. The order of
// placements and of the steps in them is the reverse of the execution, and the disk is judged as it
// will be at the moment of the step, after the moves planned before it (the map of the future).
// `Moved` goes back when the thing still lies where it went and its old place is free; otherwise it
// is a clash. A thing that is missing has nothing to undo: when it already lies in its place, the
// placement is tidy; when it is nowhere, it is unknown, and when the trash period took it away, it
// says so. `Made` goes to the trash (execution takes it only when empty, and it comes after moving
// out what was in it), and `Trashed` comes back from that entry's trash. `Wrote` drops the NFO twa
// created, or brings back the version kept before completing it; `Approved` brings back the
// approval in force before it; `Seen` has no reverse at all. A thing brought in with F6 goes back
// where it came from (`Returned`), or to the trash with the reason (`Placement::stranded`) when it
// cannot; a thing that went back comes in again. An entry without placement boundaries,
// such as one from outside twa, gets one placement per step. An unfinished entry is undone the same
// way.
//
// A placement of several steps: its "from" and "to" are the move of the placement itself (the
// film's folder or the video alone; in an undo entry the last of the moves, in any other the
// first), its steps are the reversals of all its steps from the end, and its standing is clashing
// when any step clashes, certain when there is something to undo, doubtful (with the `altered`
// doubt) when there is something to undo but a file changed since the entry, so that the user
// decides and nothing is undone by default, unknown when something is nowhere, and tidy when
// everything has already come back.
talcite::Promise<Plan> reversed(History history, Entry entry) {
    return talcite::run(talcite::io(), [history = std::move(history), entry = std::move(entry)]() -> Plan {
        const Ledger ledger = ledgered(history.root(), history.codec()).whole;

        Plan made;
        made.library.root = history.root();
        made.cause = Cause::undo;
        made.reverts = entry.number;

        std::vector<std::size_t> starts = entry.starts;

        if (starts.empty())
            for (std::size_t at = 0; at < entry.steps.size(); ++at) starts.push_back(at);

        Future future;

        for (std::size_t group = starts.size(); group > 0; --group) {
            const std::size_t from = starts[group - 1];
            const std::size_t upto = group < starts.size() ? starts[group] : entry.steps.size();

            Placement placement;
            std::optional<Placement> main;
            bool clashing = false;
            bool certain = false;
            bool unknown = false;
            bool altered = false;
            bool expired = false;
            bool any = false;

            for (std::size_t at = upto; at > from; --at) {
                std::optional<Undone> one = undone(history, entry, entry.steps[at - 1], future, ledger);

                if (!one) continue;

                any = true;

                // The placement's move: in a tidy-up or redo entry it is the first of its moves
                // (the film's folder, or the video without one), in an undo entry the last, because
                // undoing first moves out what is in the folder and the folder itself at the end.
                // Taking out of the trash or putting into it is not the placement's move, only its
                // folder's.
                if (const auto* move = std::get_if<Moved>(&entry.steps[at - 1]);
                    move != nullptr && !inside_den(move->from) && !inside_den(move->to) &&
                    (entry.cause != Cause::undo || !main))
                    main = one->placement;

                // In a drop-in or sync entry the placement is its first step: the folder from the
                // layout or the only file.
                if ((entry.cause == Cause::drop || entry.cause == Cause::sync) && at - 1 == from) main = one->placement;

                clashing = clashing || one->placement.standing == Standing::clashing;
                certain = certain || one->placement.standing == Standing::certain;
                unknown = unknown || one->placement.standing == Standing::unknown;
                altered = altered || one->altered;
                expired = expired || one->expired;

                if (one->stranded) placement.stranded.push_back(std::move(*one->stranded));

                for (Step& step : one->placement.steps) {
                    if (const auto* move = std::get_if<Moved>(&step)) future.moved(move->from, move->to);

                    // What goes back outside leaves its place; what comes in again from outside
                    // arrives at it.
                    if (const auto* back = std::get_if<Returned>(&step)) future.left(back->at);

                    if (const auto* in = std::get_if<Brought>(&step)) future.came(in->at, in->origin);

                    // The trash empties a place too: a mailbox drop-in puts the new version where
                    // it moved the old one to the trash from, so undoing first moves the new one
                    // out, and only then does the old one come back to the place, now free.
                    // Otherwise the two would clash.
                    if (const auto* thrown = std::get_if<Trashed>(&step))
                        future.moved(thrown->from, den_of({}) / "trash" / thrown->from);

                    placement.steps.push_back(std::move(step));
                }

                if (one->clash) made.clashes.push_back(std::move(*one->clash));

                if (placement.from.empty()) {
                    placement.from = one->placement.from;
                    placement.to = one->placement.to;
                }
            }

            if (!any) continue;

            if (main) {
                placement.from = main->from;
                placement.to = main->to;
            }

            placement.standing = clashing  ? Standing::clashing
                                 : certain ? (altered ? Standing::doubtful : Standing::certain)
                                 : unknown ? Standing::unknown
                                           : Standing::tidy;

            if (placement.standing == Standing::doubtful) placement.doubts.push_back(Doubt::altered);

            if (placement.standing == Standing::unknown && expired) placement.doubts.push_back(Doubt::expired);

            made.placements.push_back(std::move(placement));
        }

        return made;
    });
}

// Restoring what the person picked in the library's trash (absolute paths): each thing picked
// goes back to the place in the library it was sent to the trash from, the path under its entry's
// folder in .twa/trash, as one placement. An entry's folder picked whole gives each thing in it.
// A thing that lies inside another one picked goes with it, and what lies outside the trash is no
// part of the plan. The plan is computed against today's disk (`returned`): clashing when
// something stands in the way, certain when something goes back, tidy when nothing is left to go
// (an empty folder).
talcite::Promise<Plan> restored(History history, std::vector<std::filesystem::path> picked) {
    return talcite::run(talcite::io(), [history = std::move(history), picked = std::move(picked)]() -> Plan {
        const stdfs::path root = history.root();
        const stdfs::path bin = den_of({}) / "trash";

        Plan made;
        made.library.root = root;
        made.cause = Cause::restore;

        std::vector<stdfs::path> things;

        for (const stdfs::path& one : picked) {
            const std::optional<stdfs::path> relative = twa::inside(one, root);

            if (!relative) continue;

            const std::optional<stdfs::path> binned = twa::inside(*relative, bin);

            if (!binned || *binned == "." || binned->empty()) continue;

            if (std::distance(binned->begin(), binned->end()) > 1) {
                things.push_back(relative->lexically_normal());

                continue;
            }

            std::error_code why;
            std::vector<stdfs::path> inner;

            for (const auto& each : stdfs::directory_iterator{root / *relative, why}) inner.push_back((*relative / each.path().filename()).lexically_normal());

            std::sort(inner.begin(), inner.end());

            things.insert(things.end(), inner.begin(), inner.end());
        }

        std::sort(things.begin(), things.end());
        things.erase(std::unique(things.begin(), things.end()), things.end());

        std::erase_if(things, [&things](const stdfs::path& one) {
            return std::any_of(things.begin(), things.end(), [&one](const stdfs::path& other) { return other != one && twa::within(one, other); });
        });

        for (const stdfs::path& one : things) {
            const stdfs::path inner = *twa::inside(one, bin);
            const stdfs::path to = inner.lexically_relative(*inner.begin());

            Placement placement;
            placement.from = one;
            placement.to = to;

            const std::size_t clashed = made.clashes.size();

            returned(root, one, to, placement, made.clashes);

            placement.standing = made.clashes.size() > clashed ? Standing::clashing
                                 : placement.steps.empty()     ? Standing::tidy
                                                               : Standing::certain;

            made.placements.push_back(std::move(placement));
        }

        return made;
    });
}

}
