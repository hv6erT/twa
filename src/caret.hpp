#pragma once

#include <string>

#include "talcite/shape.hpp"
#include "twa/store.hpp"

namespace twa::ui {

[[nodiscard]] talcite::ui::CaretShape caret_of(const Store& settings, const std::string& section);

}
