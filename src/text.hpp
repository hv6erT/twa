#pragma once

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/bytes.hpp"

namespace twa {

[[nodiscard]] std::string text(const std::filesystem::path& one);

[[nodiscard]] std::string lowered(std::string said);

[[nodiscard]] std::string hexed(const talcite::Bytes& bytes);

[[nodiscard]] std::string backspaced(std::string said);

[[nodiscard]] std::string trimmed(std::string_view given);

[[nodiscard]] std::vector<std::string> split(std::string_view given, char by);

[[nodiscard]] std::string joined(const std::vector<std::string>& these);

[[nodiscard]] std::string cut_to(const std::string& text, int room, char32_t mark);

[[nodiscard]] std::string worded(std::string_view text, int wide);

[[nodiscard]] std::string cut_before(const std::string& text, int room, char32_t mark);

[[nodiscard]] std::optional<int> counted(std::string_view given);

[[nodiscard]] std::string padded(int value);

[[nodiscard]] std::string dated(const std::chrono::year_month_day& given);

[[nodiscard]] std::optional<std::chrono::year_month_day> undated(std::string_view given);

}
