#include "systemtrash.hpp"

#include <string>
#include <utility>

#include "tal/trouble.hpp"

#include "folderrows.hpp"

namespace twa {

// The system's trash as `files` tells it: what it holds (`held`, each entry where the trash keeps
// it, with where it was and when it was thrown away), told on as `tal::Changes` (reset) whenever it
// is read anew. It reads once followed (`follow`), then again on what the trash's watch hears and
// on `reread`, which twa asks for after its own operations: a trash the system has not made yet has
// nothing to watch until something is thrown into it.
SystemTrash::SystemTrash(tal::Port<tal::fs::Files> files) : files_(std::move(files)) {}

// Its reading and watching end with it.
SystemTrash::~SystemTrash() {
    watches_.cancel();
    reads_.cancel();
}

// Begins to read the trash and to follow it; once is enough.
void SystemTrash::follow() {
    if (std::exchange(following_, true)) return;

    reads_.run(read());
}

// Reads the trash again: at once, or after the read under way when one goes.
void SystemTrash::reread() {
    if (!following_) return;

    if (reading_) {
        again_ = true;

        return;
    }

    reads_.run(read());
}

// Waits until the trash was read once (`known`); at once when it was.
tal::Task<void> SystemTrash::wait_known() {
    if (known_) co_return;

    tal::Pending<void> told;

    waiting_.push_back(told);
    co_await told.task();
}

// The entry the trash keeps at `kept`, or none.
std::optional<tal::fs::Binned> SystemTrash::held_at(const tal::Path& kept) const {
    const auto found = at_.find(compared(kept));

    return found == at_.end() ? std::nullopt : std::optional<tal::fs::Binned>{held_[found->second]};
}

// How much the trash holds, all its entries together.
std::uint64_t SystemTrash::size() const {
    std::uint64_t made = 0;

    for (const tal::fs::Binned& one : held_) made += one.entry.size;

    return made;
}

// The name an entry had before it was thrown away, in the first column; nothing in the others.
tal::Entry SystemTrash::entry(std::size_t row, std::size_t column) const {
    if (row >= held_.size() || column != 0) return tal::Entry{};

    return tal::Entry{std::string{held_[row].trashed.from.name()}, {}, {}, tal::Elide::end, false};
}

// Reads what the trash holds until no reread is asked for meanwhile, each time telling it; a trash
// that cannot be read holds nothing. The first read lets the waiting go (`wait_known`); a trash not
// watched yet is watched once read, when the files can watch it.
tal::Task<void> SystemTrash::read() {
    reading_ = true;

    do {
        again_ = false;

        std::vector<tal::fs::Binned> found;

        try {
            tal::Task<std::vector<tal::fs::Binned>> reading = files_->binned();

            found = co_await std::move(reading);
        } catch (const tal::Trouble&) {
        }

        held_ = std::move(found);
        at_.clear();

        for (std::size_t at = 0; at < held_.size(); ++at) at_.emplace(compared(held_[at].trashed.kept), at);

        known_ = true;
        tell(tal::Changes{tal::Changes::Kind::reset});

        for (tal::Pending<void>& one : std::exchange(waiting_, {})) one.settle();
    } while (again_);

    reading_ = false;

    if (watched_) co_return;

    tal::fs::Watch watching;

    try {
        tal::Task<tal::fs::Watch> asking = files_->watch_trash();

        watching = co_await std::move(asking);
    } catch (const tal::Trouble&) {
    }

    if (!watching.held()) co_return;

    watched_ = true;
    watches_.run(watch(std::move(watching)));
}

// Reads the trash again on everything `watch` hears, until it ends; then the trash goes unwatched
// till a reread watches it anew.
tal::Task<void> SystemTrash::watch(tal::fs::Watch watch) {
    for (;;) {
        bool ended = false;

        try {
            tal::Task<std::vector<tal::fs::Change>> hearing = watch.next();

            ended = (co_await std::move(hearing)).empty();
        } catch (const tal::Trouble&) {
            ended = true;
        }

        if (ended) break;

        reread();
    }

    watched_ = false;
}

}
