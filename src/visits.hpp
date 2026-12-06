#pragma once

#include <chrono>
#include <cstddef>
#include <vector>

#include "tal/json.hpp"
#include "tal/path.hpp"

namespace twa {

class Visits {
public:
    using Time = std::chrono::system_clock::time_point;

    static constexpr std::size_t most = 200;

    static constexpr std::chrono::hours half{24 * 7};

    void visited(const tal::Path& folder, Time now);

    void forget(const tal::Path& folder);

    void clear() { kept_.clear(); }

    [[nodiscard]] double score(const tal::Path& folder, Time now) const;

    [[nodiscard]] std::vector<tal::Path> top(std::size_t many, Time now, const std::vector<tal::Path>& apart) const;

    [[nodiscard]] std::size_t count() const { return kept_.size(); }

    [[nodiscard]] tal::json::Value saved() const;

    void read(const tal::json::Value& record);

private:
    struct Visit {
        tal::Path folder;
        double score = 0;
        Time at{};
    };

    [[nodiscard]] static double now_of(const Visit& one, Time now);

    std::vector<Visit> kept_;
};

}
