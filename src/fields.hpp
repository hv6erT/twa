#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "talcite/json.hpp"

namespace twa {

inline constexpr std::size_t longest_box_name = 200;

inline constexpr std::size_t longest_friend_name = 200;

inline constexpr std::size_t longest_person = 64;

[[nodiscard]] std::string text_of(const talcite::json::Value* one);

[[nodiscard]] std::string clipped(std::string text, std::size_t most);

[[nodiscard]] bool flag_of(const talcite::json::Value* one);

[[nodiscard]] std::optional<std::uint64_t> whole(const talcite::json::Value* one);

[[nodiscard]] std::vector<std::string> texts_of(const talcite::json::Value* list);

[[nodiscard]] talcite::json::Value listed(const std::vector<std::string>& these);

}
