#pragma once

#include <chrono>
#include <optional>

namespace twa {

[[nodiscard]] std::optional<std::chrono::system_clock::time_point> moment_of(std::chrono::seconds since);

[[nodiscard]] std::optional<std::chrono::system_clock::time_point> moment_of(std::chrono::milliseconds since);

}
