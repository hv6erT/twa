#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>

#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "twa/history.hpp"

namespace twa::shelf {

[[nodiscard]] std::int64_t faceted(std::chrono::sys_seconds when);

[[nodiscard]] std::int64_t faceted(std::filesystem::perms rights);

[[nodiscard]] std::int64_t faceted(const talcite::fs::Attributes& flags);

[[nodiscard]] bool alike(Facet facet, std::int64_t one, std::int64_t two);

[[nodiscard]] std::optional<std::int64_t> facet_at(const std::filesystem::path& where, Facet facet);

[[nodiscard]] talcite::Promise<void> refaceted(std::filesystem::path where, Facet facet, std::int64_t value);

}
