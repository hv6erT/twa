#pragma once

#include <exception>
#include <optional>

#include "talcite/promise.hpp"

namespace twa::ui {

[[nodiscard]] bool cancelled(const std::exception& why);

void dropped(std::optional<talcite::Promise<void>>& one);

}
