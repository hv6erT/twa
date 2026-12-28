#pragma once

#include <optional>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

namespace twa {

[[nodiscard]] tal::Task<bool> stands(tal::Port<tal::fs::Files> files, tal::Path where);

[[nodiscard]] tal::Task<void> exchange(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, tal::Path kept, tal::Path in);

struct Renewal {
    bool exchanged = false;
    std::optional<tal::Path> from{};
};

[[nodiscard]] tal::Task<Renewal> renewal_of(tal::Port<tal::fs::Files> files, tal::Path where, tal::Path kept, tal::Path fresh);

[[nodiscard]] tal::Task<void> exchange_back(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, tal::Path kept, tal::Path fresh);

}
