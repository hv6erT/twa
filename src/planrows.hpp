#pragma once

#include <vector>

#include "talcite/diff.hpp"
#include "twa/plan.hpp"

namespace twa::ui {

[[nodiscard]] const char* branch(shelf::Cause cause);

[[nodiscard]] std::vector<talcite::ui::DiffRow> rowed(const shelf::Placement& one, shelf::Cause cause);

}
