#pragma once

#include <filesystem>
#include <vector>

#include "twa/plan.hpp"

[[nodiscard]] twa::shelf::Plan approving(twa::shelf::Plan made);

[[nodiscard]] twa::shelf::Plan approving(twa::shelf::Plan made, const std::vector<std::filesystem::path>& only);

[[nodiscard]] twa::shelf::Plan brought_in(const twa::shelf::Plan& plan, const std::vector<std::filesystem::path>& only = {});
