#pragma once

#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "talcite/meta.hpp"

namespace twa::shelf {

struct Tagged {
    std::string title;
    std::vector<std::string> artists;
    std::string album;
    std::string album_artist;
    std::optional<int> released;
    std::optional<int> original;
    std::optional<int> track;
    std::optional<int> tracks;
    std::optional<int> disc;
    std::optional<int> discs;
    bool compilation = false;
    std::vector<std::string> genres;
    std::map<std::string, std::string> ids;
    std::optional<std::chrono::milliseconds> duration;

    friend bool operator==(const Tagged&, const Tagged&) = default;
};

[[nodiscard]] Tagged tags_of(const talcite::meta::Description& told);

}
