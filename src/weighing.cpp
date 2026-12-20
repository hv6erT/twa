#include "weighing.hpp"

#include "tal/trouble.hpp"

#include "folderrows.hpp"

namespace twa {

// How much the folder `folder` holds: an empty value while it is weighed (even when it was weighed
// before), none when it never was or a change took what was known away (`forget`).
std::optional<std::optional<std::uint64_t>> Weights::weight(const tal::Path& folder) const {
    const std::string key = compared(folder);

    if (waiting_.contains(key)) return std::optional<std::uint64_t>{};

    const auto found = known_.find(key);

    if (found == known_.end()) return std::nullopt;

    return std::optional<std::uint64_t>{found->second.total};
}

// Weighs `folder` anew, and every folder in it along the way, all of it kept for every card to see
// (`weight`). A folder already being weighed is not weighed twice: the asker waits for that count.
// The count goes on to its end when the asker stops waiting, and what it finds is kept.
tal::Task<std::uint64_t> Weights::weigh(tal::Port<tal::fs::Files> files, tal::Path folder) {
    tal::Pending<std::uint64_t> pending;
    std::vector<tal::Pending<std::uint64_t>>& waiting = waiting_[compared(folder)];
    const bool first = waiting.empty();

    waiting.push_back(pending);

    if (first) {
        counts_.run(count(std::move(files), std::move(folder)));

        Reweighed made;

        bell_.ring(made);
    }

    co_return co_await pending.task();
}

// What is known of the folders a change at `changed` may have changed, forgotten: of the place
// itself and everything in it, and of every folder it lies in. Those who show weights hear
// `Reweighed` when anything was forgotten.
void Weights::forget(const tal::Path& changed) {
    if (changed.empty()) return;

    bool any = false;

    for (auto at = known_.begin(); at != known_.end();) {
        const tal::Path& where = at->second.where;

        if (where.within(changed) || changed.within(where)) {
            at = known_.erase(at);
            any = true;
        } else {
            ++at;
        }
    }

    if (!any) return;

    Reweighed made;

    bell_.ring(made);
}

// Weighs `folder` (`summed`), keeps what it holds and hands it to everyone who waits for it; those
// who show weights hear `Reweighed`.
tal::Task<void> Weights::count(tal::Port<tal::fs::Files> files, tal::Path folder) {
    tal::Task<std::uint64_t> summing = summed(std::move(files), folder);
    const std::uint64_t total = co_await std::move(summing);
    const auto found = waiting_.find(compared(folder));
    std::vector<tal::Pending<std::uint64_t>> woken;

    if (found != waiting_.end()) {
        woken = std::move(found->second);
        waiting_.erase(found);
    }

    Reweighed made;

    bell_.ring(made);

    for (tal::Pending<std::uint64_t>& one : woken) one.settle(total);
}

// What the files under `folder` hold together, its folders walked down (not the links to other
// folders), each kept with what it holds; what cannot be read counts nothing.
tal::Task<std::uint64_t> Weights::summed(tal::Port<tal::fs::Files> files, tal::Path folder) {
    std::vector<tal::fs::Entry> found;

    try {
        tal::Task<std::vector<tal::fs::Entry>> listing = files->list(folder);

        found = co_await std::move(listing);
    } catch (const tal::Trouble&) {
    }

    std::uint64_t total = 0;

    for (const tal::fs::Entry& one : found) {
        if (one.type == tal::fs::Type::file) {
            total += one.size;
        } else if (one.type == tal::fs::Type::folder) {
            tal::Task<std::uint64_t> inner = summed(files, one.where);

            total += co_await std::move(inner);
        }
    }

    known_[compared(folder)] = Known{folder, total};

    co_return total;
}

}
