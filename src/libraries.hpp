#pragma once

#include <chrono>
#include <vector>

#include "twa/settings.hpp"
#include "twa/shelf.hpp"

namespace twa {

[[nodiscard]] std::vector<shelf::Library> libraries(const Settings& settings);

void set_libraries(Settings& settings, const std::vector<shelf::Library>& these);

[[nodiscard]] std::chrono::days trash_period(const Settings& settings);

}
