#pragma once

#include <filesystem>
#include <string>

#include "talcite/meta.hpp"
#include "twa/shelf.hpp"

namespace twa::ui {

[[nodiscard]] std::string composition(const shelf::Item& item);

[[nodiscard]] std::string sheet(const shelf::Item& item);

[[nodiscard]] std::string sounded(const talcite::meta::Description& told, const std::filesystem::path& where);

}
