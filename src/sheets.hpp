#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

#include "talcite/meta.hpp"
#include "twa/shelf.hpp"

namespace twa::ui {

[[nodiscard]] std::string clocked(std::chrono::milliseconds much);

[[nodiscard]] std::string numbered(const std::optional<int>& one, const std::optional<int>& of);

[[nodiscard]] std::string rated(std::uint32_t hertz);

[[nodiscard]] std::string composition(const shelf::Item& item);

[[nodiscard]] std::string sheet(const shelf::Item& item);

[[nodiscard]] std::string sounded(const talcite::meta::Description& told, const std::filesystem::path& where);

}
