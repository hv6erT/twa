#pragma once

#include <chrono>

#include "twa/settings.hpp"

namespace twa {

[[nodiscard]] std::chrono::days trash_period(const Settings& settings);

}
