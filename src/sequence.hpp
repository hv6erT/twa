#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace twa::shelf {

struct Sequenced {
    std::optional<int> season;
    int number = 0;
    std::optional<int> through;
    std::string title;
};

[[nodiscard]] std::vector<std::optional<Sequenced>> sequenced(std::span<const std::string> stems, std::string_view folder);

[[nodiscard]] std::map<std::filesystem::path, Sequenced> sequenced(std::span<const std::filesystem::path> videos,
                                                                   std::string_view folder);

}
