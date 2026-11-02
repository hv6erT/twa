#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

#include "talcite/meta.hpp"
#include "talcite/skin.hpp"
#include "twa/shelf.hpp"

#include "infosheet.hpp"

namespace twa::ui {

[[nodiscard]] std::string numbered(const std::optional<int>& one, const std::optional<int>& of);

[[nodiscard]] std::string composition(const shelf::Item& item);

void card_facts(Facts& into, const shelf::Item& item, const std::optional<shelf::Judgment>& judgment, const talcite::ui::Skin& skin,
                const Room& room);

[[nodiscard]] std::string sounded(const talcite::meta::Description& told, const std::filesystem::path& where);

}
