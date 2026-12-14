#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

namespace twa {

struct Recalled {
    std::vector<tal::fs::Entry> entries;
    std::chrono::system_clock::time_point taken{};
    std::optional<std::string> cursor;
};

inline constexpr std::size_t recalled_entries_most = 5000;
inline constexpr std::size_t recalled_folders_most = 200;

[[nodiscard]] std::string recalled_written(const tal::Path& folder, const Recalled& one);

[[nodiscard]] std::optional<Recalled> recalled_read(std::string_view text, const tal::Path& folder);

[[nodiscard]] std::string recalled_name(const tal::Path& folder);

class ListingRecall {
public:
    ListingRecall() = default;

    void kept_in(tal::Port<tal::fs::Files> files, tal::Path place);

    [[nodiscard]] bool kept() const { return place_.has_value(); }

    [[nodiscard]] tal::Task<std::optional<Recalled>> recalled(tal::Path folder) const;

    [[nodiscard]] tal::Task<void> remembered(tal::Path folder, Recalled one) const;

private:
    tal::Port<tal::fs::Files> files_;
    std::optional<tal::Path> place_;
};

}
