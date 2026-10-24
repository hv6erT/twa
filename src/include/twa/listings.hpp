#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

namespace twa::shelf {

using Listing = std::vector<std::filesystem::directory_entry>;

class Listings {
public:
    [[nodiscard]] std::shared_ptr<const Listing> of(const std::filesystem::path& folder);

private:
    std::mutex guard_;
    std::map<std::filesystem::path, std::shared_ptr<const Listing>> kept_;
};

[[nodiscard]] std::shared_ptr<const Listing> entries_of(const std::filesystem::path& folder, Listings* listings);

}
