#pragma once

#include <optional>
#include <string>

#include "twa/shortcuts.hpp"
#include "twa/store.hpp"

namespace twa::ui {

[[nodiscard]] bool tipping(const Store* settings);

template <typename Action>
[[nodiscard]] std::string tip_of(const Keys<Action>& keys, Action act, std::optional<bool> on);

}
