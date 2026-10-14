#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/unpack.hpp"
#include "twa/source.hpp"

namespace twa::sources::imdb {

inline constexpr std::size_t buckets = 32;

inline constexpr int format = 1;

struct Title {
    std::uint32_t id = 0;
    std::string kind{};
    std::optional<int> year{};
    std::optional<int> end{};
    std::optional<int> runtime{};
    std::vector<std::string> genres{};
    std::string primary{};
    std::string original{};
    std::string local{};
};

struct Episode {
    std::uint32_t parent = 0;
    int season = 0;
    int number = 0;
    std::uint32_t id = 0;
    std::string title{};
};

struct State {
    std::chrono::sys_seconds made{};
    std::uint64_t titles = 0;
    std::uint64_t episodes = 0;
    std::string region{};
};

[[nodiscard]] std::string padded(std::uint32_t id);

[[nodiscard]] std::optional<std::uint32_t> numbered(std::string_view written);

[[nodiscard]] std::optional<std::uint32_t> unpadded(std::string_view digits);

[[nodiscard]] std::string named(std::uint32_t id);

[[nodiscard]] std::size_t hashed(std::string_view key);

[[nodiscard]] std::filesystem::path bucket(const std::filesystem::path& folder, std::string_view part, std::size_t which);

[[nodiscard]] std::vector<std::string_view> fields(std::string_view line);

[[nodiscard]] std::optional<int> whole(std::string_view field);

[[nodiscard]] std::string regional(std::string_view language);

[[nodiscard]] std::optional<State> stated(const std::filesystem::path& base);

void state(const std::filesystem::path& base, const State& given);

[[nodiscard]] std::string lined(const Title& one);

[[nodiscard]] std::optional<Title> titled(std::string_view line);

[[nodiscard]] std::string lined(const Episode& one);

[[nodiscard]] std::string seasoned(std::uint32_t parent, int season);

[[nodiscard]] std::optional<Episode> episoded(std::string_view line);

[[nodiscard]] std::vector<std::string> sought(const std::filesystem::path& file, std::string_view prefix, std::size_t most);

[[nodiscard]] std::vector<std::vector<std::string>> sought(const std::filesystem::path& file,
                                                           const std::vector<std::string>& prefixes, std::size_t most);

class Spread {
public:
    Spread(const std::filesystem::path& folder, std::string_view name);

    void put(std::size_t which, std::string_view line);

    void close();

    [[nodiscard]] std::filesystem::path path(std::size_t which) const;

private:
    std::filesystem::path folder_;
    std::string name_;
    std::vector<std::ofstream> files_;
};

[[nodiscard]] State built(shelf::Fetcher& fetcher, talcite::UnpackProvider& unpack, const std::filesystem::path& next,
                          const std::string& region, shelf::Stocking& progress);

}
