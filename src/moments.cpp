#include "moments.hpp"

namespace twa {

namespace {

// The last second of the year 9999, past which no file of twa holds a moment.
constexpr std::chrono::seconds latest{253402300799};

}

// The moment `since` after the start of the epoch of the system's clock, as twa's files keep their
// moments in milliseconds; none for one before the epoch or after the year 9999, which no file of
// twa holds and whose count would leave the bounds of the clock's (a file broken or written by
// someone else).
std::optional<std::chrono::system_clock::time_point> moment_of(std::chrono::milliseconds since) {
    if (since.count() < 0 || since > latest) return std::nullopt;

    return std::chrono::system_clock::time_point{std::chrono::duration_cast<std::chrono::system_clock::duration>(since)};
}

// The same of a moment kept in seconds, bounded before it is counted in milliseconds.
std::optional<std::chrono::system_clock::time_point> moment_of(std::chrono::seconds since) {
    if (since.count() < 0 || since > latest) return std::nullopt;

    return moment_of(std::chrono::milliseconds{since});
}

}
