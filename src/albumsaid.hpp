#pragma once

#include <string>
#include <vector>

#include "albums.hpp"

namespace twa {

struct Evidence {
    std::string what{};
    std::string said{};
    int weight = 0;

    friend bool operator==(const Evidence&, const Evidence&) = default;
};

[[nodiscard]] int weight_of(double factor);

[[nodiscard]] std::string weight_said(int weight);

[[nodiscard]] std::vector<Evidence> album_evidence(const AlbumClues& clues, const AlbumRelease& one, const AlbumWeighing& weighing);

}
