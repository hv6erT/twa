#include "twa/rewrite.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "talcite/fs.hpp"
#include "talcite/random.hpp"

namespace twa {

namespace {

namespace stdfs = std::filesystem;
namespace fs = talcite::fs;

// The side file takes the name of the target, six random hex digits and ".new". A fixed name such as
// file.new would truncate someone else's file that happened to have that name; a random one makes
// that practically impossible.
[[nodiscard]] stdfs::path beside(const stdfs::path& real) {
    static constexpr std::string_view digits = "0123456789abcdef";

    std::string tail;

    for (const std::byte one : talcite::random(3)) {
        const auto value = static_cast<unsigned>(one);

        tail += digits[value >> 4U];
        tail += digits[value & 0x0fU];
    }

    stdfs::path made = real;

    made += "." + tail + ".new";

    return made;
}

// Whether the file belongs to someone else: the system can tell and says it is not us. A rename
// would then give the file a new owner, us, and that cannot be undone. Windows does not carry this
// field, so there only the number of names decides.
[[nodiscard]] bool foreign(const fs::Entry& told) {
#ifdef _WIN32
    (void)told;

    return false;
#else
    return told.owner.has_value() && *told.owner != static_cast<std::uint32_t>(::geteuid());
#endif
}

}

// The state of one save. It is held through a shared pointer because the steps run in the pool and
// `Rewrite` is passed to them by copy; every copy speaks of the same save.
struct Rewrite::Held {
    stdfs::path where;
    Way way = Way::automatic;
    std::optional<stdfs::perms> rights;

    stdfs::path real;
    stdfs::path aside;
    bool direct = false;

    fs::File file;
    std::uintmax_t at = 0;
};

// Maps the values of the setting `editor.save` to a way of saving. An unknown word means "auto": a
// typo in the file must neither turn the protection off nor force it where it would break a link.
Rewrite::Way Rewrite::way_of(std::string_view said) {
    if (said == "safe") return Way::safe;
    if (said == "direct") return Way::direct;

    return Way::automatic;
}

// Prepares a save to `where`. `rights` are the permissions of a new file. `Store` passes "owner
// only" here, because the settings hold keys to services; the editor passes nothing, and the file
// gets the permissions of the target.
Rewrite::Rewrite(stdfs::path where, Way way, std::optional<stdfs::perms> rights)
    : kept_(std::make_shared<Held>()) {
    kept_->where = std::move(where);
    kept_->way = way;
    kept_->rights = rights;
}

// Finds the target first: a symbolic link is followed to the file it points to, so the link stays
// a link. Then it picks the way and opens the file:
//
// - writing beside and renaming, so an interrupted save does not damage the file;
// - writing in place, when "direct" says so, or when under "auto" a rename would lose something
//   that cannot be restored: a second name of the file (a hard link) or a foreign owner.
//
// The permissions of the side file are set before its first byte: the given ones or those of the
// target. So a file with keys never lies readable by everyone, not even for a moment.
talcite::Promise<void> Rewrite::open() const {
    const std::shared_ptr<Held> held = kept_;

    return fs::entry(held->where)
        .then([held](fs::Entry told) -> talcite::Promise<fs::Entry> {
            if (told.kind != fs::Kind::link) {
                held->real = held->where;

                return talcite::ready(std::move(told));
            }

            return fs::canonical(held->where).then([held](stdfs::path real) {
                held->real = std::move(real);

                return fs::entry(held->real);
            });
        })
        .then([held](fs::Entry told) -> talcite::Promise<void> {
            if (told.kind != fs::Kind::none && told.kind != fs::Kind::file)
                throw fs::Trouble{"Not a file.", held->real};

            const bool fresh = told.kind == fs::Kind::none;

            switch (held->way) {
                case Way::safe: held->direct = false; break;
                case Way::direct: held->direct = true; break;
                case Way::automatic: held->direct = !fresh && (told.links > 1 || foreign(told)); break;
            }

            const std::optional<stdfs::perms> wanted = held->rights ? held->rights
                                                       : fresh     ? std::nullopt
                                                                   : std::optional<stdfs::perms>{told.rights};

            // A file written in place keeps its permissions; a new one gets the given ones.
            if (!held->direct) held->aside = beside(held->real);

            const stdfs::path into = held->direct ? held->real : held->aside;
            const bool narrowed = wanted.has_value() && (!held->direct || fresh);

            return fs::open(into, fs::Mode::truncate)
                .then([held, into, wanted, narrowed](fs::File opened) -> talcite::Promise<void> {
                    held->file = std::move(opened);

                    if (!narrowed) return talcite::ready();

                    return fs::rights(into, *wanted);
                });
        });
}

// Writes the next piece. Pieces come in order: the next call comes only after the previous one is
// fulfilled, as `Editor::save` hands them out. A write shorter than the piece is an error, not a
// truncated file.
talcite::Promise<void> Rewrite::write(talcite::Bytes what) const {
    const std::uintmax_t from = kept_->at;
    const std::size_t much = what.size();

    kept_->at += much;

    return kept_->file.write(from, std::move(what)).then([much, where = kept_->real](std::size_t wrote) {
        if (wrote != much) throw fs::Trouble{"The file was written short.", where};
    });
}

// Finishes the save: the file is flushed to the medium and closed, and when written beside, a rename
// puts it over the target. Without the flush, a power loss on a NAS right after the save could
// leave an empty file under the real name, since the rename may reach the disk before the
// contents; and this is how the library history is written, from which film moves are undone. A
// rename that replaces is durable on its own in talcite. After it nothing lies beside any more, so a
// later `drop` has nothing to erase.
talcite::Promise<void> Rewrite::seal() const {
    const std::shared_ptr<Held> held = kept_;

    return held->file.sync().then([held]() -> talcite::Promise<void> {
        held->file.close();

        if (held->direct) return talcite::ready();

        return fs::rename(held->aside, held->real, fs::Conflict::overwrite).then([held] { held->aside.clear(); });
    });
}

// Cleans up after an error or a cancellation: the side file is erased in the pool, and the target
// stays untouched. A sealed save has nothing left beside, so dropping it after the end does nothing;
// that is why a chain may drop in `finally`, whatever its ending. When writing in place there is
// nothing left to undo; that is the price of this way, and why "auto" picks it only when it must.
// The erasing is let go on purpose: nobody waits for it, and it must finish all the same.
void Rewrite::drop() const {
    kept_->file.close();

    if (kept_->direct || kept_->aside.empty()) return;

    fs::erase(kept_->aside).detach();
}

// Whether this save writes the target in place rather than beside it.
bool Rewrite::direct() const { return kept_->direct; }

}
