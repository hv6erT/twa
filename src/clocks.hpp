#pragma once

#include <chrono>
#include <filesystem>

namespace twa {

[[nodiscard]] std::chrono::sys_seconds clocked(std::filesystem::file_time_type told);

}
