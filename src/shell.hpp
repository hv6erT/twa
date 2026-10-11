#pragma once

#include <filesystem>
#include <string>

#include "talcite/child.hpp"
#include "talcite/promise.hpp"

namespace twa::ui {

[[nodiscard]] talcite::Promise<std::filesystem::path> scripted(const std::string& body);

void cleared(const std::filesystem::path& script);

[[nodiscard]] std::string paused(const std::string& said);

[[nodiscard]] talcite::Command cooked(const std::filesystem::path& script, const std::filesystem::path& where);

}
