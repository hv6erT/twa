#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/promise.hpp"

namespace twa::paths {

[[nodiscard]] std::filesystem::path user();

[[nodiscard]] std::filesystem::path cached();

[[nodiscard]] std::filesystem::path state();

[[nodiscard]] std::filesystem::path shipped();

[[nodiscard]] std::filesystem::path installed();

[[nodiscard]] std::filesystem::path documents();

[[nodiscard]] talcite::Promise<std::optional<talcite::Bytes>> fetched(const std::filesystem::path& relative);

[[nodiscard]] talcite::Promise<std::optional<talcite::Bytes>> license();

[[nodiscard]] talcite::Promise<std::vector<std::string>> listed(const std::filesystem::path& relative,
                                                                std::string_view extension);

void made(const std::filesystem::path& where);

}
