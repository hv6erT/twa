#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/promise.hpp"
#include "talcite/skin.hpp"

namespace twa::skins {

[[nodiscard]] talcite::Promise<std::vector<std::string>> all();

[[nodiscard]] talcite::Promise<talcite::ui::Skin> read(std::string_view name);

[[nodiscard]] talcite::ui::Skin plain();

[[nodiscard]] std::filesystem::path where();

}
