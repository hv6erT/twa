#pragma once

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "operations.hpp"

namespace twa {

[[nodiscard]] tal::Task<void> alter_entry(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, Alteration was, Alteration as);

[[nodiscard]] tal::Task<void> restore_entry(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path where, Alteration was, Alteration as);

}
