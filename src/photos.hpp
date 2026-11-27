#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/fs.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

namespace twa {

enum class PhotoField { taken, caption, keywords, rating, author, copyright, orientation };

struct PhotoMeta {
    tal::meta::Edit set;
    std::vector<PhotoField> cleared;

    friend bool operator==(const PhotoMeta&, const PhotoMeta&) = default;
};

[[nodiscard]] std::optional<std::string> photo_text(const tal::meta::Description& one, PhotoField field);

[[nodiscard]] std::vector<std::string> photo_keywords(const tal::meta::Description& one);

[[nodiscard]] std::optional<std::int64_t> photo_rating(const tal::meta::Description& one);

[[nodiscard]] PhotoMeta photo_before(const tal::meta::Description& one, const PhotoMeta& after);

[[nodiscard]] std::vector<tal::meta::Change> clearing(const std::vector<PhotoField>& cleared);

[[nodiscard]] tal::Task<void> photo_written(tal::Path where, PhotoMeta meta, tal::Port<tal::fs::Files> files);

[[nodiscard]] std::uint8_t turned(std::uint8_t orientation, bool right);

[[nodiscard]] std::string_view photo_field_name(PhotoField field);

[[nodiscard]] std::optional<PhotoField> photo_field_named(std::string_view name);

}
