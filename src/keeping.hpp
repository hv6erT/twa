#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>

#include "talcite/bytes.hpp"
#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "twa/codecs.hpp"

namespace twa::share {

inline constexpr std::filesystem::perms owner_only = std::filesystem::perms::owner_read | std::filesystem::perms::owner_write;

[[nodiscard]] talcite::Bytes encoded(const codecs::Json& json, const talcite::json::Value& all);

[[nodiscard]] talcite::Promise<void> rewritten(std::filesystem::path where, talcite::Bytes made,
                                               std::optional<std::filesystem::perms> rights);

[[nodiscard]] talcite::Promise<talcite::Bytes> read_or_empty(std::filesystem::path where);

[[nodiscard]] talcite::Bytes hidden(const codecs::Json& json, std::int64_t version,
                                    const std::map<std::string, std::string>& words);

[[nodiscard]] std::map<std::string, std::string> unhidden(const codecs::Json& json, const talcite::Bytes& got);

[[nodiscard]] talcite::Promise<void> zoned(std::filesystem::path where);

}
