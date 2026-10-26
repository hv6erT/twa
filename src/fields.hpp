#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "talcite/json.hpp"

namespace twa {

[[nodiscard]] std::string text_of(const talcite::json::Value* one);

[[nodiscard]] bool flag_of(const talcite::json::Value* one);

[[nodiscard]] std::optional<std::uint64_t> whole(const talcite::json::Value* one);

[[nodiscard]] std::vector<std::string> texts_of(const talcite::json::Value* list);

[[nodiscard]] talcite::json::Value listed(const std::vector<std::string>& these);

}
