#pragma once

#include <string>
#include <vector>

#include "twa/card.hpp"
#include "twa/lang.hpp"
#include "twa/match.hpp"
#include "twa/plan.hpp"

namespace twa::ui {

[[nodiscard]] std::string credited(const std::vector<shelf::Origin>& from, const Lang& said);

[[nodiscard]] const char* confident(shelf::Confidence level);

}
