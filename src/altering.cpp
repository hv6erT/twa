#include "altering.hpp"

#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/meta.hpp"

#include "epubs.hpp"
#include "photos.hpp"

// The properties of an entry altered and altered back, the same whether an operation of the queue,
// its undoing or a coming in cut short does it.

namespace twa {

namespace {

// Gives the entry at `where` the properties `one` holds: the content of a small file (written, or
// taken away when it was not there), the headers of a Matroska file revised, the fields of a photo,
// the tags of a sound, then the attributes, day of change and rights.
tal::Task<void> give(tal::Port<tal::fs::Files> files, tal::Path where, Alteration one) {
    if (one.content) {
        if (*one.content) co_await files->write(where, tal::bytes(**one.content));
        else co_await files->remove(where);
    }

    if (one.revision) co_await tal::meta::revise(where, *one.revision, files);

    if (one.photo) co_await write_photo(where, *one.photo, files);

    if (one.tags || one.fields) {
        tal::meta::Edit tags = one.tags ? *one.tags : tal::meta::Edit{};
        std::vector<tal::meta::Change> fields = one.fields.value_or(std::vector<tal::meta::Change>{});

        co_await tal::meta::write_edit(where, std::move(tags), std::move(fields), files);
    }

    if (changes_entry(one)) co_await files->change(where, changing_of(one));
}

}

// The entry at `where`, whose properties are those `was` holds, takes those of `as` (`give`); an
// EPUB with another package gives its place to one written anew (`exchange_epub`, noted through
// `records`).
tal::Task<void> alter_entry(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, Alteration was, Alteration as) {
    if (was.package && as.package) co_await exchange_epub(files, records, where, *was.package, *as.package);
    else co_await give(files, where, std::move(as));
}

// The entry at `where` altered from `was` to `as` (`alter_entry`) takes back what it had; an EPUB
// comes back whole (`restore_epub`).
tal::Task<void> restore_entry(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, Alteration was, Alteration as) {
    if (was.package && as.package) co_await restore_epub(files, records, where, *was.package, *as.package);
    else co_await give(files, where, std::move(was));
}

}
