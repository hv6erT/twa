#pragma once

#include <chrono>

#include "twa/settings.hpp"
#include "twa/shelf.hpp"

namespace twa {

[[nodiscard]] std::chrono::days trash_period(const Settings& settings);

[[nodiscard]] std::chrono::days recheck_period(const Settings& settings);

[[nodiscard]] std::chrono::days recheck_period(std::chrono::days program, const shelf::Library& library);

}
