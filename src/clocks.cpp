#include "clocks.hpp"

#include <version>

namespace twa {

// Czas pliku na zegarze kalendarzowym, ścięty do sekund w dół — `clock_cast` z C++20. libc++ (Zig,
// macOS, FreeBSD) go jeszcze nie ma i nie ogłasza pełnego `<chrono>` (`__cpp_lib_chrono` poniżej
// 201907L); tam `file_clock::to_sys`, który libc++ daje. Gdy libc++ dogoni normę, gałąź zniknie sama.
std::chrono::sys_seconds clocked(std::filesystem::file_time_type told) {
#if defined(_LIBCPP_VERSION) && __cpp_lib_chrono < 201907L
    return std::chrono::floor<std::chrono::seconds>(std::chrono::file_clock::to_sys(told));
#else
    return std::chrono::floor<std::chrono::seconds>(std::chrono::clock_cast<std::chrono::system_clock>(told));
#endif
}

}
