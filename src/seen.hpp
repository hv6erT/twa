#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "library.hpp"
#include "shelving.hpp"

namespace twa {

struct FolderStamp {
    std::string place{};
    std::int64_t modified = 0;

    friend bool operator==(const FolderStamp&, const FolderStamp&) = default;
};

struct Glimpse {
    std::string place{};
    bool folder = false;
    std::uint64_t size = 0;
    std::int64_t modified = 0;
    std::optional<std::uint64_t> inner{};
    std::optional<std::vector<FolderStamp>> beneath{};
    Recognized recognized{};

    friend bool operator==(const Glimpse&, const Glimpse&) = default;
};

[[nodiscard]] tal::Path seen_file(const tal::Path& root);

[[nodiscard]] tal::json::Value recognized_saved(const Recognized& one);

[[nodiscard]] std::optional<Recognized> recognized_read(const tal::json::Value& record);

[[nodiscard]] Glimpse glimpsed(const tal::Path& root, const tal::fs::Entry& entry);

[[nodiscard]] FolderStamp folder_stamp(const tal::Path& root, const tal::fs::Entry& folder);

[[nodiscard]] tal::Task<bool> same_beneath(tal::Port<tal::fs::Files> files, tal::Path root, std::vector<FolderStamp> beneath);

class Seen {
public:
    Seen(tal::Port<tal::fs::Files> files, tal::Path root, Library library);

    Seen(const Seen&) = delete;
    Seen& operator=(const Seen&) = delete;

    [[nodiscard]] tal::Task<void> read();

    [[nodiscard]] const Glimpse* of(const Glimpse& now) const;

    [[nodiscard]] std::size_t size() const { return held_.size(); }

    void keep(Glimpse one);

    [[nodiscard]] tal::Task<void> write();

private:
    [[nodiscard]] tal::Task<void> write_changes();

    [[nodiscard]] tal::Task<std::map<std::string, Glimpse>> on_disk() const;

    tal::Port<tal::fs::Files> files_;
    tal::Path root_;
    Library library_;
    std::map<std::string, Glimpse> held_;
    std::set<std::string> changed_;
    bool read_ = false;
    bool writing_ = false;
    bool again_ = false;
};

}
