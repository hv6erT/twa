#pragma once

#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

namespace twa {

[[nodiscard]] tal::Path trash_ledger(const tal::Path& root);

[[nodiscard]] tal::Task<void> note_aside(tal::Port<tal::fs::Files> files, tal::Path from, tal::Path kept);

[[nodiscard]] tal::Task<std::vector<tal::fs::Binned>> held_aside(tal::Port<tal::fs::Files> files, tal::Path root);

[[nodiscard]] bool restorable(const tal::fs::Binned& one);

}
