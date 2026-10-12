#pragma once

#include <filesystem>
#include <optional>

#include "twa/history.hpp"

[[nodiscard]] twa::shelf::Entry recorded(const std::filesystem::path& root, twa::shelf::Entry entry);

[[nodiscard]] std::optional<twa::shelf::Entry> noticed(twa::shelf::History& history);
