#pragma once

#include <string>

#include "tal/task.hpp"

namespace twa {

[[nodiscard]] tal::Task<void> spoken(std::string wanted);

}
