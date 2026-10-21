#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

#include "talcite/bytes.hpp"
#include "talcite/picture.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "twa/convention.hpp"
#include "twa/plan.hpp"
#include "twa/source.hpp"

namespace twa::shelf {

inline constexpr std::size_t poster_most = 16u << 20;

[[nodiscard]] std::string ending_of(const talcite::Bytes& got);

[[nodiscard]] std::string proven(const talcite::Bytes& got, const talcite::Seam<talcite::ImageProvider>& images);

[[nodiscard]] talcite::Promise<talcite::Bytes> posted(const Search& search, const Candidate& one);

[[nodiscard]] bool picturable(const Search& search, const Candidate& one);

[[nodiscard]] std::string_view pictured_as(Kind kind);

[[nodiscard]] bool poster_named(const std::filesystem::path& name, Kind kind);

[[nodiscard]] std::filesystem::path pictured_at(const std::filesystem::path& folder, std::string_view stem);

[[nodiscard]] std::filesystem::path pictured_at(const std::filesystem::path& stem);

[[nodiscard]] std::filesystem::path poster_standing(const std::filesystem::path& item, const std::filesystem::path& stem, bool folder);

[[nodiscard]] std::filesystem::path poster_of(const Library& on, const std::filesystem::path& item, const std::filesystem::path& video,
                                              bool folder);

[[nodiscard]] std::filesystem::path season_poster_of(Seasoned how, const std::filesystem::path& series, const std::filesystem::path& season,
                                                     int number);

}
