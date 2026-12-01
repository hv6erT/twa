#pragma once

#include <optional>

#include "sheet.hpp"

namespace twa {

[[nodiscard]] PropertySheet comparison_of(const SheetSource& one, const SheetSource& other, std::optional<bool> same_bytes);

}
