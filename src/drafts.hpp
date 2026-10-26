#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "twa/plan.hpp"

namespace twa::shelf {

[[nodiscard]] Placement redrawn(const Library& on, Placement given, Listings* listings = nullptr);

[[nodiscard]] std::optional<Identity> identity_of(const Placement& one);

[[nodiscard]] std::vector<Fill> nfos_of(const Library& on, const Placement& one);

[[nodiscard]] std::map<int, std::filesystem::path> season_posters_of(const Library& on, const Placement& one);

struct PosterPlace {
    Poster poster;
    std::filesystem::path standing;
};

[[nodiscard]] std::vector<PosterPlace> posters_of(const Library& on, const Placement& one);

struct Findings {
    std::vector<Clash> own;
    bool blocked = false;
    std::vector<bool> stands;
    std::optional<std::filesystem::path> video{};
};

void settle(const Library& on, Plan& plan, const std::optional<std::set<std::size_t>>& fresh = std::nullopt);

[[nodiscard]] talcite::Promise<Plan> planned(Library on, codecs::Readers readers, std::shared_ptr<Reckoning> kept);

[[nodiscard]] talcite::Promise<Plan> aired(Plan plan, Search search, codecs::Json codec, std::shared_ptr<Tally> tally = {});

[[nodiscard]] Placement alone(const Library& on, const std::filesystem::path& one, std::vector<std::filesystem::path> along,
                              const codecs::Readers& readers);

struct Listed {
    std::filesystem::path path;
    std::string low;
    bool folder = false;
    bool file = false;
};

struct Folder {
    std::vector<Listed> all;
    std::vector<std::size_t> lows;
};

[[nodiscard]] bool film(const std::filesystem::path& one);

[[nodiscard]] Folder listed(const std::filesystem::path& folder);

[[nodiscard]] Folder listed(const std::filesystem::path& folder, Listings* listings);

[[nodiscard]] std::vector<std::filesystem::path> films_in(const Folder& folder);

[[nodiscard]] std::vector<std::filesystem::path> companions(const std::filesystem::path& video, const Folder& around);

[[nodiscard]] std::filesystem::path renamed(const std::filesystem::path& companion, const std::filesystem::path& video,
                                            const std::string& stem);

[[nodiscard]] std::vector<Step> displacing(const std::filesystem::path& root, const std::string& displaced,
                                           const std::filesystem::path& rival);

[[nodiscard]] bool occupied(const std::filesystem::path& root, const std::filesystem::path& from,
                            const std::filesystem::path& to, Listings* listings = nullptr);

}
