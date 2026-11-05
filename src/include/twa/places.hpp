#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "talcite/share.hpp"
#include "twa/shelf.hpp"

namespace twa {

struct Place {
    enum class Group : std::uint8_t { folder, volume, share, library };

    Group group = Group::folder;
    std::filesystem::path where;
    std::optional<talcite::fs::Known> known;
    std::optional<shelf::Realm> realm;
    std::optional<talcite::fs::Volume> volume;
    bool reachable = true;
    bool vacant = false;
};

[[nodiscard]] talcite::Promise<std::vector<Place>> places(std::vector<std::filesystem::path> libraries,
                                                          std::vector<std::filesystem::path> shares);

[[nodiscard]] talcite::Promise<Place> detailed(Place one);

[[nodiscard]] talcite::Promise<std::filesystem::path> reached(std::filesystem::path where);

[[nodiscard]] bool topmost(const std::filesystem::path& where);

[[nodiscard]] std::filesystem::path above(const std::filesystem::path& where);

[[nodiscard]] std::filesystem::path share_of(const std::filesystem::path& where);

[[nodiscard]] std::optional<std::filesystem::path> inside(const std::filesystem::path& at, const std::filesystem::path& folder);

[[nodiscard]] bool within(const std::filesystem::path& inner, const std::filesystem::path& outer);

[[nodiscard]] bool beneath(const std::filesystem::path& inner, const std::filesystem::path& outer);

[[nodiscard]] bool same(const std::filesystem::path& left, const std::filesystem::path& right);

[[nodiscard]] std::string natively(const std::filesystem::path& one);

[[nodiscard]] std::optional<std::filesystem::path> moved_along(const std::filesystem::path& at, const std::filesystem::path& from,
                                                               const std::filesystem::path& to);

[[nodiscard]] std::string refusal(talcite::fs::Refused why, const talcite::fs::Share& one, const std::string& told);

}
