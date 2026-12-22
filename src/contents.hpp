#pragma once

#include <optional>
#include <string>
#include <vector>

#include "tal/controls.hpp"
#include "tal/fs.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "filter.hpp"

namespace twa {

struct Hit {
    std::string line;
    std::vector<tal::Mark> marks;

    friend bool operator==(const Hit&, const Hit&) = default;
};

[[nodiscard]] Hit hit_shown(std::string line, std::vector<tal::Mark> marks);

[[nodiscard]] tal::Task<std::optional<Hit>> hit_in(tal::Port<tal::fs::Files> files, tal::fs::Entry file, Filter by, bool binaries);

}
