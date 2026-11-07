#include "twa/plan.hpp"

#include <cstddef>
#include <exception>
#include <filesystem>
#include <optional>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "clocks.hpp"
#include "deeds.hpp"
#include "facets.hpp"
#include "journal.hpp"

// Undoing an operation of the panels, or redoing what an undo of one took back: a plan computed
// against today's disk, as `reversed` computes one for a library, but with the rules of the panels.
// Nothing outside the libraries has a trash, so a thing that is no longer what the operation left
// stays as it is (`Staying`) rather than being thrown away or clashing: a copy that changed, or
// whose original is gone (taking it away could lose the only one left), a moved thing that changed
// or whose old place is taken, a time, permission or attribute that has another value by now.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

// Whether anything stands at the path, without following a link.
bool stands(const stdfs::path& where) {
    std::error_code why;

    return stdfs::exists(stdfs::symlink_status(where, why));
}

// Whether the original of a copy is still there: the thing itself, or the archive it was unpacked
// from, which is the nearest thing above it that stands, as a file.
bool original(const stdfs::path& origin) {
    if (stands(origin)) return true;

    for (stdfs::path up = origin.parent_path(); !up.empty() && up != up.parent_path(); up = up.parent_path()) {
        std::error_code why;

        const stdfs::file_status told = stdfs::status(up, why);

        if (stdfs::exists(told)) return stdfs::is_regular_file(told);
    }

    return false;
}

// What stands at the path now, as the panels' history pictures a copy; nothing when it cannot be
// read. It runs on the pool, so it may wait for the walk.
std::optional<Inventory> pictured(const stdfs::path& where) {
    try {
        return pieces_at(where).get();
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// The undoing of one step: the steps that reverse it with their standing, or a reason to leave the
// thing as it is. Nothing for a step that has no reverse here.
struct Unwound {
    std::vector<Step> steps;
    Standing standing = Standing::tidy;
    std::optional<Staying> staying;
    stdfs::path from;
    stdfs::path to;
};

// Undoes one step of an operation of the panels, or of an undo of one (a redo); see the comment of
// the file.
std::optional<Unwound> unwinding(const Step& step) {
    Unwound made;

    // A copy goes away while it is still exactly what was copied and its original is still there.
    if (const auto* one = std::get_if<Copied>(&step)) {
        made.from = one->at;
        made.to = one->at;

        if (!stands(one->at)) {
            made.standing = Standing::unknown;

            return made;
        }

        const std::optional<Inventory> now = pictured(one->at);

        if (!now || !same_pieces(*now, one->pieces) || !original(one->origin)) {
            made.staying = Staying::changed;

            return made;
        }

        made.steps.push_back(Erased{one->at, one->origin, one->pieces, one->replaced});
        made.standing = Standing::certain;

        return made;
    }

    // A copy an undo took away comes again from its original, while the place is free and the
    // original is still what was copied.
    if (const auto* one = std::get_if<Erased>(&step)) {
        made.from = one->at;
        made.to = one->at;

        if (stands(one->at)) {
            made.staying = Staying::taken;

            return made;
        }

        if (!stands(one->origin)) {
            made.standing = Standing::unknown;

            return made;
        }

        const std::optional<Inventory> now = pictured(one->origin);

        if (!now || !same_pieces(*now, one->pieces)) {
            made.staying = Staying::changed;

            return made;
        }

        made.steps.push_back(Copied{one->origin, one->at, one->pieces, false});
        made.standing = Standing::certain;

        return made;
    }

    // A moved thing goes back while it is still what the move left and its old place is free; the
    // folder it came from is made again when it is gone (F6 of a folder onto a folder removes the
    // emptied one).
    if (const auto* one = std::get_if<Moved>(&step)) {
        made.from = one->to;
        made.to = one->from;

        if (!stands(one->to)) {
            made.standing = stands(one->from) ? Standing::tidy : Standing::unknown;

            return made;
        }

        if (one->trace) {
            const std::optional<Trace> now = traced_at(one->to);

            if (!now || now->size != one->trace->size || !simultaneous(now->changed, one->trace->changed)) {
                made.staying = Staying::changed;

                return made;
            }
        }

        if (stands(one->from)) {
            made.staying = Staying::taken;

            return made;
        }

        if (const stdfs::path up = one->from.parent_path(); !up.empty() && !stands(up)) made.steps.push_back(Made{up});

        made.steps.push_back(Moved{one->to, one->from});
        made.standing = Standing::certain;

        return made;
    }

    // A time, the permissions or the attributes go back while the thing still has what the change
    // set; when it has the earlier value again, there is nothing to do.
    if (const auto* one = std::get_if<Altered>(&step)) {
        made.from = one->at;
        made.to = one->at;

        const std::optional<std::int64_t> now = facet_at(one->at, one->facet);

        if (!now) {
            made.standing = Standing::unknown;

            return made;
        }

        if (alike(one->facet, *now, one->after)) {
            made.steps.push_back(Altered{one->at, one->facet, one->after, one->before});
            made.standing = Standing::certain;

            return made;
        }

        if (!alike(one->facet, *now, one->before)) made.staying = Staying::changed;

        return made;
    }

    return std::nullopt;
}

}

// The plan that undoes an operation of the panels (`Copied`, `Moved`, `Altered`), or that redoes
// what an undo of one took back. One placement per item of the entry, its steps reversed from the
// end; an item stays as it is when any of its steps does, so that nothing is half undone, goes when
// something of it is nowhere and nothing can be undone, and has nothing to do when all of it is
// back already. The places are absolute: the history of the panels lies outside every library.
talcite::Promise<Plan> unwound(History history, Entry entry) {
    return talcite::run(talcite::io(), [history = std::move(history), entry = std::move(entry)]() -> Plan {
        Plan made;
        made.library.root = history.root();
        made.cause = Cause::undo;
        made.reverts = entry.number;
        made.panel = true;

        std::vector<std::size_t> starts = entry.starts;

        if (starts.empty())
            for (std::size_t at = 0; at < entry.steps.size(); ++at) starts.push_back(at);

        for (std::size_t group = starts.size(); group > 0; --group) {
            const std::size_t from = starts[group - 1];
            const std::size_t upto = group < starts.size() ? starts[group] : entry.steps.size();

            Placement placement;
            std::optional<Staying> staying;
            bool certain = false;
            bool unknown = false;
            bool any = false;

            for (std::size_t at = upto; at > from; --at) {
                std::optional<Unwound> one = unwinding(entry.steps[at - 1]);

                if (!one) continue;

                any = true;

                if (one->staying && !staying) staying = one->staying;

                certain = certain || one->standing == Standing::certain;
                unknown = unknown || one->standing == Standing::unknown;

                for (Step& step : one->steps) placement.steps.push_back(std::move(step));

                if (placement.from.empty()) {
                    placement.from = one->from;
                    placement.to = one->to;
                }
            }

            if (!any) continue;

            if (staying) {
                placement.steps.clear();
                placement.staying = staying;
                placement.standing = Standing::tidy;
            } else {
                placement.standing = certain ? Standing::certain : unknown ? Standing::unknown : Standing::tidy;
            }

            made.placements.push_back(std::move(placement));
        }

        return made;
    });
}

}
