#pragma once

#include <filesystem>

#include "talcite/bytes.hpp"
#include "talcite/promise.hpp"

namespace twa::shelf {

[[nodiscard]] std::filesystem::path den_of(const std::filesystem::path& root);

[[nodiscard]] talcite::Promise<void> put(std::filesystem::path where, talcite::Bytes what);

[[nodiscard]] bool inside_den(const std::filesystem::path& relative);

[[nodiscard]] bool inside_incoming(const std::filesystem::path& relative);

[[nodiscard]] std::filesystem::path incoming();

}
