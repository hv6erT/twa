#pragma once

#include <chrono>
#include <optional>
#include <string>

#include "twa/shortcuts.hpp"
#include "twa/store.hpp"

namespace twa::ui {

inline constexpr std::chrono::seconds tip_lasting{5};

[[nodiscard]] bool tipping(const Store* settings);

template <typename Action>
[[nodiscard]] std::string tip_of(const Keys<Action>& keys, Action act, std::optional<bool> on);

}
