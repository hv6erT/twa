#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/meta.hpp"

namespace twa {

[[nodiscard]] std::string tag_text(const tal::meta::Description& one, std::string_view field);

[[nodiscard]] bool vocabulary_key(std::string_view key);

[[nodiscard]] bool key_writable(tal::meta::Scheme scheme, std::string_view key);

[[nodiscard]] bool sound_scheme(tal::meta::Scheme scheme);

[[nodiscard]] std::string raw_row_key(tal::meta::Scheme scheme, std::string_view key);

[[nodiscard]] std::optional<std::pair<tal::meta::Scheme, std::string>> raw_of_row(std::string_view row);

[[nodiscard]] std::vector<std::string> raw_values(const tal::meta::Description& one, tal::meta::Scheme scheme, std::string_view key);

[[nodiscard]] std::string scheme_said(tal::meta::Scheme scheme);

[[nodiscard]] std::optional<double> gain_of(std::string_view text);

[[nodiscard]] std::optional<double> peak_of(std::string_view text);

[[nodiscard]] std::string gain_written(double decibels);

[[nodiscard]] std::string peak_written(double peak);

[[nodiscard]] bool isrc_valid(std::string_view text);

[[nodiscard]] std::string isrc_plain(std::string_view text);

}
