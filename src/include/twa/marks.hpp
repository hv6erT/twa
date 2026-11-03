#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <unordered_map>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/pathhash.hpp"

namespace twa::ui {

class Marks {
public:
    [[nodiscard]] bool holds(const std::filesystem::path& where) const;

    [[nodiscard]] bool empty() const { return marked_.empty(); }

    [[nodiscard]] std::size_t many() const { return many_; }

    [[nodiscard]] std::uintmax_t bytes() const { return bytes_; }

    void sifted(const std::vector<talcite::fs::Entry>& whole, const std::vector<std::size_t>& shown);

    void set(const talcite::fs::Entry& one, bool on);

    void take(const std::filesystem::path& where);

    void clear();

    void waiting(const std::filesystem::path& where, bool on);

    [[nodiscard]] bool waits(const std::filesystem::path& where) const;

    void underway(const std::filesystem::path& where, bool on);

    [[nodiscard]] bool busy(const std::filesystem::path& where) const;

private:
    struct Mark {
        std::uintmax_t size = 0;
        bool shown = false;
    };

    using Counts = std::unordered_map<std::filesystem::path, std::size_t, PathHash>;

    static void counted(Counts& among, const std::filesystem::path& where, bool on);

    std::unordered_map<std::filesystem::path, Mark, PathHash> marked_;
    Counts waiting_;
    Counts underway_;
    std::size_t many_ = 0;
    std::uintmax_t bytes_ = 0;
};

}
