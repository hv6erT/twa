#include "deeds.hpp"

#include <exception>
#include <map>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"

#include "clocks.hpp"
#include "journal.hpp"

// The history of the panels: what F5, F6 and Info changed outside the libraries goes into a history
// of its own, in the program's state folder, entry by entry as a library's does (`History`), so
// that Ctrl+Z outside a library can undo it. An operation writes the intent of each step before it
// touches the disk and its outcome after, so a crash leaves an entry that recovery settles by the
// disk. The history is a help, not a condition: when it cannot be written, the operation goes on
// without it.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

}

// What a copy left at `where`: a file as one piece with an empty path, a folder as its own piece
// and every file and folder under it, relative to it, with sizes and change times. Undoing the
// copy takes it away only while it is still exactly this.
talcite::Promise<Inventory> pieces_at(stdfs::path where) {
    const talcite::fs::Entry top = co_await talcite::fs::entry(where);

    if (top.kind != talcite::fs::Kind::folder) co_return Inventory{Piece{{}, top.size, top.modified, false}};

    Inventory made{Piece{{}, 0, top.modified, true}};

    for (const talcite::fs::Entry& one : co_await talcite::fs::walk(where)) {
        if (one.kind != talcite::fs::Kind::file && one.kind != talcite::fs::Kind::folder) continue;

        const stdfs::path at = relative_to(where, one.where);

        if (at.empty()) continue;

        const bool folder = one.kind == talcite::fs::Kind::folder;

        made.push_back(Piece{at, folder ? 0 : one.size, one.modified, folder});
    }

    co_return made;
}

// Whether two pictures of a copy hold the same: the same files and folders under the same paths,
// each file of the same size and write time. The times of the folders do not count: a copy does not
// always keep them, and what is added or removed in a folder shows by its path anyway.
bool same_pieces(const Inventory& one, const Inventory& two) {
    std::map<stdfs::path, const Piece*> kept;

    for (const Piece& piece : one) kept.emplace(piece.at, &piece);

    if (kept.size() != two.size()) return false;

    for (const Piece& piece : two) {
        const auto found = kept.find(piece.at);

        if (found == kept.end() || found->second->folder != piece.folder) return false;

        if (!piece.folder && (found->second->size != piece.size || !simultaneous(found->second->changed, piece.changed))) return false;
    }

    return true;
}

// Opens an entry of `cause` in the history with `placements` places for the steps (one per thing
// the operation was given). When the history cannot be opened, the logbook writes nothing.
talcite::Promise<std::shared_ptr<Logbook>> Logbook::opened(History history, Cause cause, std::size_t placements) {
    auto made = std::make_shared<Logbook>();

    try {
        made->writing_ = co_await history.opened(cause, std::nullopt, std::vector<std::vector<Step>>(placements));
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
        made->writing_.reset();
    }

    co_return made;
}

// The intent of a step, written before the step touches the disk, with the start of its placement
// the first time; its address, or nothing when the history writes nothing. A write that fails
// leaves that step out of the entry, and the operation goes on.
talcite::Promise<std::optional<Address>> Logbook::intended(std::size_t placement, Step intent) {
    if (!writing_) co_return std::nullopt;

    History::Writing writing = *writing_;
    const bool first = started_.insert(placement).second;

    try {
        if (first) co_await writing.started(placement);

        co_return co_await writing.added(placement, std::move(intent));
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
        co_return std::nullopt;
    }
}

// The step came about as `made`.
talcite::Promise<void> Logbook::done(std::optional<Address> at, Step made) {
    if (!writing_ || !at) co_return;

    History::Writing writing = *writing_;

    try {
        co_await writing.done(*at, std::move(made));
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }
}

// The step did not come about, for the reason given.
talcite::Promise<void> Logbook::missed(std::optional<Address> at, Missed why) {
    if (!writing_ || !at) co_return;

    History::Writing writing = *writing_;

    try {
        co_await writing.missed(*at, std::move(why));
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }
}

// The operation has ended as `how`; an entry in which nothing came about goes away.
talcite::Promise<void> Logbook::closed(Ended how) {
    if (!writing_) co_return;

    History::Writing writing = *writing_;

    writing_.reset();

    try {
        (void)co_await writing.closed(how);
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }
}

}
