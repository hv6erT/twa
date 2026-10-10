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

}
