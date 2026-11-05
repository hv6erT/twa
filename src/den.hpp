#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>

#include "talcite/bytes.hpp"
#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "twa/codecs.hpp"

namespace twa::shelf {

[[nodiscard]] std::filesystem::path den_of(const std::filesystem::path& root);

[[nodiscard]] std::filesystem::path description_of(const std::filesystem::path& root);

[[nodiscard]] talcite::Promise<void> put(std::filesystem::path where, talcite::Bytes what);

[[nodiscard]] std::optional<talcite::json::Value> document(const std::filesystem::path& where, const codecs::Json& codec,
                                                           std::int64_t version);

[[nodiscard]] talcite::Promise<void> written_document(const std::filesystem::path& where, talcite::json::Value made,
                                                      const codecs::Json& codec);

[[nodiscard]] bool inside_den(const std::filesystem::path& relative);

[[nodiscard]] bool inside_incoming(const std::filesystem::path& relative);

[[nodiscard]] std::filesystem::path incoming();

}
