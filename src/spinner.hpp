#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/model.hpp"
#include "tal/node.hpp"

namespace twa {

[[nodiscard]] std::string_view spinner_frame(std::size_t tick);

[[nodiscard]] std::string_view spinner_at(std::chrono::steady_clock::time_point now);

[[nodiscard]] std::string_view spinner_now(const tal::Node& on);

[[nodiscard]] bool frame_turned(std::string& text, std::size_t at, std::string_view frame);

bool turn_spinners_in(tal::Node& within, std::string_view frame);

[[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>> rows_turned(std::vector<std::vector<tal::Entry>>& rows, std::string_view frame);

}
