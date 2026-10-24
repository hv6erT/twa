#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "talcite/node.hpp"

[[nodiscard]] std::string sketched(const talcite::ui::Node& one);

[[nodiscard]] std::string uncommented(std::string_view text);

[[nodiscard]] std::optional<std::string> unlike(std::string_view expected, std::string_view actual);

[[nodiscard]] std::filesystem::path sketches();
