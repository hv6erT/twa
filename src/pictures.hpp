#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include "talcite/bytes.hpp"
#include "talcite/picture.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "twa/plan.hpp"
#include "twa/source.hpp"

namespace twa::shelf {

inline constexpr std::size_t poster_most = 16u << 20;

[[nodiscard]] std::string ending_of(const talcite::Bytes& got);

[[nodiscard]] std::string proven(const talcite::Bytes& got, const talcite::Seam<talcite::ImageProvider>& images);

[[nodiscard]] talcite::Promise<talcite::Bytes> posted(const Search& search, const Candidate& one);

[[nodiscard]] bool picturable(const Search& search, const Candidate& one);

[[nodiscard]] std::string_view pictured_as(Kind kind);

}
