#include "desk.hpp"

#include <utility>

namespace twa::trial {

// Lets every list held so far go on, and stops holding the next ones.
void Slow::release() {
    held_ = false;

    std::vector<tal::Pending<void>> open = std::move(gates_);

    gates_.clear();

    for (tal::Pending<void>& one : open) one.settle();
}

// The entries of `folder` from the disk in memory, once released while lists are held, each named
// in `sizes` of that size (as some disks give folders sizes of their own).
tal::Task<std::vector<tal::fs::Entry>> Slow::list(const tal::Path& folder) {
    const tal::Path wanted = folder;

    if (held_) {
        tal::Pending<void> gate;

        gates_.push_back(gate);
        ++waiting_;

        tal::Task<void> waited = gate.task();

        co_await std::move(waited);
        --waiting_;
    }

    tal::Task<std::vector<tal::fs::Entry>> listing = memory_->list(wanted);
    std::vector<tal::fs::Entry> made = co_await std::move(listing);

    for (tal::fs::Entry& one : made)
        if (const auto size = sizes.find(std::string{one.where.name()}); size != sizes.end()) one.size = size->second;

    co_return made;
}

// A disk in memory with the folders a home has, its files reached through `slow` or `memory`.
Desk::Desk() {
    folder("/home");
}

// Makes the folder `where`.
void Desk::folder(std::string_view where) { tal::wait(loop, memory->make(tal::Path{where})); }

// Writes `text` as the file `where`.
void Desk::file(std::string_view where, std::string_view text) { tal::wait(loop, memory->write(tal::Path{where}, tal::bytes(text))); }

// Removes `where`, a folder with all it holds.
void Desk::gone(std::string_view where) { tal::wait(loop, memory->remove(tal::Path{where}, tal::fs::Removing{false, true})); }

}
