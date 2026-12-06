#pragma once

#include <chrono>
#include <optional>
#include <ratio>

namespace twa {

// The moment `since` after the start of the epoch of the system's clock, as twa's files keep their
// moments (milliseconds or seconds); none for one before the epoch or after the year 9999, which no
// file of twa holds and whose count would leave the bounds of the clock's (a file broken or written
// by someone else).
template <typename Rep, typename Period>
[[nodiscard]] std::optional<std::chrono::system_clock::time_point> moment_of(std::chrono::duration<Rep, Period> since) {
    static_assert(std::ratio_greater_equal_v<Period, std::milli>, "a count finer than milliseconds would overflow the bound");

    constexpr std::chrono::seconds latest{253402300799};

    if (since.count() < 0 || since > latest) return std::nullopt;

    return std::chrono::system_clock::time_point{std::chrono::duration_cast<std::chrono::system_clock::duration>(since)};
}

}
