#pragma once

#include <cstddef>
#include <string>

#include "twa/history.hpp"

namespace twa::ui {

[[nodiscard]] std::string told(const shelf::Entry& one);

[[nodiscard]] std::string told_panel(const shelf::Entry& one);

[[nodiscard]] std::size_t counted(const shelf::Entry& one);

}
