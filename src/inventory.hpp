#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "twa/history.hpp"

namespace twa::shelf {

struct Applied {
    std::uint64_t upto = 0;
    std::set<std::uint64_t> also;

    [[nodiscard]] bool contains(std::uint64_t number) const;

    void add(std::uint64_t number);
};

struct Image {
    Inventory pieces;
    std::optional<Applied> applied;
};

class Spared {
public:
    explicit Spared(const std::vector<std::filesystem::path>& touched);

    [[nodiscard]] bool operator()(const std::filesystem::path& at) const;

private:
    std::set<std::filesystem::path> touched_;
    std::set<std::filesystem::path> above_;
};

[[nodiscard]] Inventory counted(const std::filesystem::path& root, const std::vector<talcite::fs::Entry>& found);

[[nodiscard]] talcite::json::Value written(const Image& one);

[[nodiscard]] std::optional<Image> read_image(const talcite::json::Value& one);

[[nodiscard]] std::vector<Step> compared(const Inventory& was, const Inventory& now, const Spared& spared);

[[nodiscard]] talcite::Promise<Inventory> refreshed(std::filesystem::path root, Inventory image,
                                                    std::vector<std::filesystem::path> touched);

}
