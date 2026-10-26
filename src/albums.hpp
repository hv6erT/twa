#pragma once

#include <filesystem>
#include <optional>
#include <vector>

#include "twa/codecs.hpp"
#include "twa/plan.hpp"

namespace twa::shelf {

[[nodiscard]] std::vector<Placement> albums(const Library& on, const codecs::Readers& readers);

[[nodiscard]] std::optional<Placement> dropped_album(const std::filesystem::path& folder, const Library& on,
                                                     const codecs::Readers& readers);

[[nodiscard]] Placement arranged(const Library& on, Placement given, const Identity& album, Listings* listings = nullptr);

void met(const Library& on, const codecs::Readers& readers, Placement& one);

}
