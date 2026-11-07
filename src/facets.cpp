#include "facets.hpp"

#include <exception>
#include <system_error>

#include "clocks.hpp"

// What Info changes of a thing besides its name, as numbers the history keeps (`Altered`): the
// write time in seconds of the calendar clock, the permission bits, and the attributes as bits
// (hidden, read only, system, executable). The same numbers are read from the disk to tell whether
// a change still stands, and written back to undo or redo it.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

constexpr std::int64_t hidden = 1;
constexpr std::int64_t readonly = 2;
constexpr std::int64_t system = 4;
constexpr std::int64_t executable = 8;

}

// The write time as the history keeps it: whole seconds of the calendar clock.
std::int64_t faceted(std::chrono::sys_seconds when) { return when.time_since_epoch().count(); }

// The permissions as the history keeps them: the permission bits alone.
std::int64_t faceted(stdfs::perms rights) { return static_cast<std::int64_t>(rights & stdfs::perms::mask); }

// The attributes as the history keeps them: the ones Info sets, one bit each.
std::int64_t faceted(const talcite::fs::Attributes& flags) {
    return (flags.hidden ? hidden : 0) | (flags.readonly ? readonly : 0) | (flags.system ? system : 0) |
           (flags.executable ? executable : 0);
}

// Whether two values of one facet are the same: times within the tolerance of the medium
// (`simultaneous`), the rest exactly.
bool alike(Facet facet, std::int64_t one, std::int64_t two) {
    if (facet == Facet::time)
        return simultaneous(std::chrono::sys_seconds{std::chrono::seconds{one}}, std::chrono::sys_seconds{std::chrono::seconds{two}});

    return one == two;
}

// The facet of the thing at `where` as it stands now; nothing when the thing is not there or the
// system does not tell. It blocks, so it runs on the pool.
std::optional<std::int64_t> facet_at(const stdfs::path& where, Facet facet) {
    std::error_code why;

    switch (facet) {
        case Facet::time: {
            const stdfs::file_time_type written = stdfs::last_write_time(where, why);

            if (why) return std::nullopt;

            return faceted(clocked(written));
        }
        case Facet::rights: {
            const stdfs::file_status told = stdfs::status(where, why);

            if (why || !stdfs::exists(told)) return std::nullopt;

            return faceted(told.permissions());
        }
        case Facet::attributes: {
            if (!stdfs::exists(stdfs::symlink_status(where, why))) return std::nullopt;

            try {
                return faceted(talcite::fs::attributes(where).get());
            } catch (const std::exception&) {
                return std::nullopt;
            }
        }
    }

    return std::nullopt;
}

// Sets the facet of the thing at `where` to a value the history keeps. The attributes it does not
// keep (`stale`) stay as they are, so they are read first.
talcite::Promise<void> refaceted(stdfs::path where, Facet facet, std::int64_t value) {
    switch (facet) {
        case Facet::time: return talcite::fs::modified(where, std::chrono::sys_seconds{std::chrono::seconds{value}});
        case Facet::rights: return talcite::fs::rights(where, static_cast<stdfs::perms>(value) & stdfs::perms::mask);
        case Facet::attributes:
            return talcite::fs::attributes(where).then([where, value](talcite::fs::Attributes now) {
                now.hidden = (value & hidden) != 0;
                now.readonly = (value & readonly) != 0;
                now.system = (value & system) != 0;
                now.executable = (value & executable) != 0;

                return talcite::fs::attributes(where, now);
            });
    }

    return talcite::ready();
}

}
