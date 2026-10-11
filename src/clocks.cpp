#include "clocks.hpp"

#include <version>

namespace twa {

// Converts a file time to the calendar clock, truncated down to whole seconds, using C++20
// `clock_cast`. libc++ (Zig, macOS, FreeBSD) does not have it yet and does not announce a full
// <chrono> (`__cpp_lib_chrono` below 201907L); there we use `file_clock::to_sys`, which libc++
// does provide. Once libc++ catches up with the standard, the first branch stops being taken.
std::chrono::sys_seconds clocked(std::filesystem::file_time_type told) {
#if defined(_LIBCPP_VERSION) && __cpp_lib_chrono < 201907L
    return std::chrono::floor<std::chrono::seconds>(std::chrono::file_clock::to_sys(told));
#else
    return std::chrono::floor<std::chrono::seconds>(std::chrono::clock_cast<std::chrono::system_clock>(told));
#endif
}

// The same write time, within the tolerance of the medium. FAT records time in steps of two
// seconds; FAT32 keeps local time, so after a daylight saving change Windows shows every file
// shifted by an hour, and a whole library on a pen drive would look changed outside twa. Robocopy
// does the same with /DST. The size must match anyway, and swapping a file for another of the same
// length exactly one hour apart is less likely than the time change every owner of such a disk
// sees.
bool simultaneous(std::chrono::sys_seconds one, std::chrono::sys_seconds two) {
    constexpr std::chrono::seconds grain{2};

    const std::chrono::seconds apart = std::chrono::abs(one - two);

    return apart <= grain || std::chrono::abs(apart - std::chrono::seconds{std::chrono::hours{1}}) <= grain;
}

}
