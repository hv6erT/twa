#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>

#include "talcite/feed.hpp"
#include "talcite/fs.hpp"
#include "talcite/picture.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "twa/slate.hpp"

namespace twa::ui {

inline constexpr std::size_t pictured = 32u << 20;

inline constexpr std::size_t heading = 64u << 10;

struct Headed {
    talcite::fs::File file;
    Head head;
};

struct Loaded {
    talcite::Feed feed;
    Head head;
    std::optional<talcite::Figure> figure;
};

[[nodiscard]] talcite::Promise<Headed> headed(const std::filesystem::path& where);

[[nodiscard]] talcite::Promise<Loaded> loaded(const Headed& got, const talcite::Seam<talcite::ImageProvider>& images);

[[nodiscard]] talcite::Promise<talcite::Figure> drawn(const std::filesystem::path& where,
                                                      const talcite::Seam<talcite::ImageProvider>& images);

}
