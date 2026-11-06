#pragma once

#include <chrono>
#include <cstddef>

namespace twa {

inline constexpr std::chrono::milliseconds cursor_resting{250};

inline constexpr std::chrono::milliseconds watch_settling{500};

inline constexpr std::chrono::milliseconds progress_beat{100};

inline constexpr std::size_t scan_portion = 24;

inline constexpr int guard_most = 5000;

}
