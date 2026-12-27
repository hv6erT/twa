#include "exchanging.hpp"

#include <exception>
#include <string>
#include <utility>

#include "tal/trouble.hpp"

#include "said.hpp"
#include "trashledger.hpp"

// A file of a library that gives its place to one written anew from it, the file it was kept in the
// library's trash, and takes it back: the same for an EPUB and for a comic.

namespace twa {

// Whether something is at `where`; what keeps it from being told is thrown.
tal::Task<bool> stands(tal::Port<tal::fs::Files> files, tal::Path where) {
    const std::optional<tal::fs::Entry> found = co_await files->look(where);

    co_return found.has_value();
}

// Moves `out` to `kept` in the trash of its library (noted in its ledger through `records`, unless
// it is there already) and `in` to where it was: both or neither.
tal::Task<void> exchange(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, tal::Path kept, tal::Path in) {
    const tal::fs::Moving anew{tal::fs::Conflict::fail};
    const bool standing = co_await stands(files, where);

    if (standing) {
        co_await note_aside(records, where, kept);
        co_await files->move(where, kept, anew);
    }

    std::exception_ptr failed;

    try {
        co_await files->move(in, where, anew);
    } catch (const tal::Trouble&) {
        failed = std::current_exception();
    }

    if (!failed) co_return;

    if (standing) {
        try {
            co_await files->move(kept, where, anew);
        } catch (const tal::Trouble&) {
        }
    }

    std::rethrow_exception(failed);
}

// The file at `where` written anew by `write` (what it is made from, where it goes) into the trash
// of its library (`fresh`), unless it is there already; then the file it was goes there (`kept`,
// noted in the ledger through `records`) and the new one into its place. What was cut short goes on
// from where it was, and one done already stays done.
tal::Task<void> exchange_anew(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, tal::Path kept, tal::Path fresh,
                              std::function<tal::Task<void>(tal::Path, tal::Path)> write) {
    const bool standing = co_await stands(files, where);
    const bool original = co_await stands(files, kept);
    const bool written = co_await stands(files, fresh);

    if (standing && original && !written) co_return;

    if (!standing && !original) throw tal::Trouble{tal::Kind::missing, said::chronicle::gone(where.text()), where.text()};

    if (!written) {
        co_await files->make(fresh.parent());
        co_await write(standing ? where : kept, fresh);
    }

    co_await exchange(files, records, where, kept, fresh);
}

// The file at `where` as it was, byte for byte: it comes back from the trash (`kept`) and the one
// written anew goes there (`fresh`).
tal::Task<void> exchange_back(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, tal::Path kept, tal::Path fresh) {
    const bool original = co_await stands(files, kept);

    // Cut short before the file it was went away, it is there still.
    if (!original && co_await stands(files, fresh)) co_return;

    if (!original) throw tal::Trouble{tal::Kind::missing, said::chronicle::trash_gone(std::string{where.name()}), kept.text()};

    co_await exchange(files, records, where, fresh, kept);
}

}
