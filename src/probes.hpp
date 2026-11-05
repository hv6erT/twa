#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/bytes.hpp"
#include "twa/codecs.hpp"
#include "twa/shelf.hpp"

namespace twa::shelf {

[[nodiscard]] talcite::Bytes slurped(const std::filesystem::path& where);

[[nodiscard]] talcite::Bytes glimpsed(const std::filesystem::path& where, std::uintmax_t at, std::uintmax_t much);

struct Suffix {
    Bonus kind = Bonus::other;
    std::string mark;
    char separator = 0;
    std::string head;
};

[[nodiscard]] std::optional<Suffix> suffixed(const std::filesystem::path& one);

[[nodiscard]] std::optional<Bonus> bonus(const std::filesystem::path& one);

[[nodiscard]] std::optional<Bonus> bonus_folder(std::string_view name);

[[nodiscard]] bool extra(const std::filesystem::path& one);

[[nodiscard]] bool unseen(const std::filesystem::path& one);

[[nodiscard]] std::optional<int> season_of(const std::filesystem::path& folder);

[[nodiscard]] bool serieslike(const std::filesystem::path& folder, std::span<const std::filesystem::path> files,
                              std::span<const std::filesystem::path> folders);

struct Member {
    std::filesystem::path video;
    std::string label;
    std::optional<int> part;
};

struct Group {
    std::string base;
    bool told = false;
    std::vector<Member> members;
};

struct Disc {
    std::filesystem::path folder;
    std::filesystem::path video;
    int number = 0;
};

[[nodiscard]] std::vector<Disc> discs(const std::filesystem::path& folder);

[[nodiscard]] bool disc_image(std::string_view name, bool folder);

[[nodiscard]] std::vector<Group> grouped(std::span<const std::filesystem::path> films, std::string_view folder);

[[nodiscard]] std::vector<Cut> cut(const Group& one);

[[nodiscard]] std::optional<Recognition> recognition(const std::filesystem::path& path, const Library& on,
                                                     const codecs::Readers& readers, bool bagged);

}
