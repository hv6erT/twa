#pragma once

#include <cstdint>

#include "twa/shortcuts.hpp"

namespace twa::ui {

enum class Sight : std::uint8_t { help, quit, pause, previous, next, first };

[[nodiscard]] Board<Sight> board(Sight);

}
