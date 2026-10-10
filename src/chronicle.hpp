#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "talcite/diff.hpp"
#include "twa/history.hpp"

namespace twa::ui {

[[nodiscard]] std::string told(const shelf::Entry& one);

[[nodiscard]] std::size_t counted(const shelf::Entry& one);

[[nodiscard]] std::vector<talcite::ui::DiffHunk> hunked(const shelf::Entry& one);

}
