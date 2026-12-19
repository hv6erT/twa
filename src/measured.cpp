#include "measured.hpp"

#include <algorithm>
#include <string>
#include <utility>

#include "tal/trouble.hpp"

namespace twa {

// The files of `inner`, each operation counted; with `writable` false, every one that would change
// the disk refused (`tal::Kind::denied`), so what is measured stays as it was.
Measured::Measured(std::shared_ptr<tal::fs::Files> inner, bool writable) : inner_(std::move(inner)), writable_(writable) {}

// Counts one more operation going, and the most that went at once.
void Measured::start_operation() {
    ++counts_.at_once;
    counts_.most_at_once = std::max(counts_.most_at_once, counts_.at_once);
}

// Counts one operation fewer going.
void Measured::end_operation() { --counts_.at_once; }

// Refuses `what` when the files are not writable.
void Measured::refuse(std::string_view what) {
    if (writable_) return;

    ++counts_.refused;

    throw tal::Trouble{tal::Kind::denied, "Measuring only reads: " + std::string{what} + " refused."};
}

// The entries of `folder`, counted.
tal::Task<std::vector<tal::fs::Entry>> Measured::list(const tal::Path& folder) {
    ++counts_.lists;
    start_operation();

    try {
        std::vector<tal::fs::Entry> made = co_await inner_->list(folder);

        end_operation();
        co_return made;
    } catch (...) {
        end_operation();
        throw;
    }
}

// The entries of `folder` in portions, as the files under give them, counted as one list.
tal::fs::Listing Measured::listing(const tal::Path& folder, std::size_t most) {
    ++counts_.lists;

    return inner_->listing(folder, most);
}

// Every entry under `folder`, counted.
tal::Task<std::vector<tal::fs::Entry>> Measured::walk(const tal::Path& folder) {
    ++counts_.walks;
    start_operation();

    try {
        std::vector<tal::fs::Entry> made = co_await inner_->walk(folder);

        end_operation();
        co_return made;
    } catch (...) {
        end_operation();
        throw;
    }
}

// The entry `one`, counted.
tal::Task<std::optional<tal::fs::Entry>> Measured::look(const tal::Path& one) {
    ++counts_.looks;
    start_operation();

    try {
        std::optional<tal::fs::Entry> made = co_await inner_->look(one);

        end_operation();
        co_return made;
    } catch (...) {
        end_operation();
        throw;
    }
}

// The bytes `part` of `file`, counted with their number.
tal::Task<std::optional<tal::Bytes>> Measured::read(const tal::Path& file, tal::fs::Range part) {
    ++counts_.reads;
    start_operation();

    try {
        std::optional<tal::Bytes> made = co_await inner_->read(file, part);

        end_operation();

        if (made) counts_.bytes += made->size();

        co_return made;
    } catch (...) {
        end_operation();
        throw;
    }
}

// Writes `what` to `file`, unless refused.
tal::Task<void> Measured::write(const tal::Path& file, tal::Bytes what, tal::fs::Writing how) {
    refuse("writing " + file.text());
    co_await inner_->write(file, std::move(what), how);
}

// Opens `file`, counted; for anything but reading, unless refused.
tal::Task<tal::fs::File> Measured::open(const tal::Path& file, tal::fs::Mode how) {
    if (how != tal::fs::Mode::read) refuse("opening " + file.text() + " to write");

    ++counts_.opens;

    co_return co_await inner_->open(file, how);
}

// Makes `folder`, unless refused.
tal::Task<void> Measured::make(const tal::Path& folder) {
    refuse("making " + folder.text());
    co_await inner_->make(folder);
}

// Moves `from` to `to`, unless refused.
tal::Task<void> Measured::move(const tal::Path& from, const tal::Path& to, tal::fs::Moving how) {
    refuse("moving " + from.text());
    co_await inner_->move(from, to, how);
}

// Copies `from` to `to`, unless refused.
tal::Task<void> Measured::copy(const tal::Path& from, const tal::Path& to, tal::fs::Copying how) {
    refuse("copying to " + to.text());
    co_await inner_->copy(from, to, how);
}

// Removes `what`, unless refused.
tal::Task<void> Measured::remove(const tal::Path& what, tal::fs::Removing how) {
    refuse("removing " + what.text());
    co_await inner_->remove(what, how);
}

// Puts `what` in the trash, unless refused.
tal::Task<tal::fs::Trashed> Measured::trash(const tal::Path& what) {
    refuse("trashing " + what.text());

    co_return co_await inner_->trash(what);
}

// Restores `one` from the trash, unless refused.
tal::Task<void> Measured::restore(const tal::fs::Trashed& one, tal::fs::Conflict how) {
    refuse("restoring");
    co_await inner_->restore(one, how);
}

// What the trash holds, as the inner files tell it.
tal::Task<std::vector<tal::fs::Binned>> Measured::binned() { return inner_->binned(); }

// Removes `one` from the trash for good, unless refused.
tal::Task<void> Measured::erase(const tal::fs::Trashed& one) {
    refuse("erasing from the trash");
    co_await inner_->erase(one);
}

// Watches the trash of the inner files.
tal::Task<tal::fs::Watch> Measured::watch_trash() { return inner_->watch_trash(); }

// Changes `what`, unless refused.
tal::Task<void> Measured::change(const tal::Path& what, tal::fs::Changing how) {
    refuse("changing " + what.text());
    co_await inner_->change(what, how);
}

// Links `where` onto `onto`, unless refused.
tal::Task<void> Measured::link(const tal::Path& where, const tal::Path& onto) {
    refuse("linking " + where.text());
    co_await inner_->link(where, onto);
}

// The canonical path of `one`.
tal::Task<tal::Path> Measured::canonical(const tal::Path& one) { co_return co_await inner_->canonical(one); }

// The volume of `one`.
tal::Task<tal::fs::Volume> Measured::volume(const tal::Path& one) { co_return co_await inner_->volume(one); }

// The volumes.
tal::Task<std::vector<tal::fs::Volume>> Measured::volumes() { co_return co_await inner_->volumes(); }

// The known folder `which`.
tal::Task<std::optional<tal::Path>> Measured::known(tal::fs::Known which) { co_return co_await inner_->known(which); }

// A watch of `folder`.
tal::Task<tal::fs::Watch> Measured::watch(const tal::Path& folder, bool deep) { return inner_->watch(folder, deep); }

}
