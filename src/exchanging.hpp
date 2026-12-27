#pragma once

#include <functional>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

namespace twa {

[[nodiscard]] tal::Task<bool> stands(tal::Port<tal::fs::Files> files, tal::Path where);

[[nodiscard]] tal::Task<void> exchange(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, tal::Path kept, tal::Path in);

[[nodiscard]] tal::Task<void> exchange_anew(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, tal::Path kept, tal::Path fresh,
                                            std::function<tal::Task<void>(tal::Path, tal::Path)> write);

[[nodiscard]] tal::Task<void> exchange_back(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, tal::Path kept, tal::Path fresh);

}
