#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "twa/convention.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

[[nodiscard]] std::vector<std::string> layout_names(const Lang& said);

[[nodiscard]] std::string tidy_name(const Lang& said, shelf::Tidy how);

[[nodiscard]] std::string trash_phrase(const Lang& said, int days);

[[nodiscard]] std::string cause_name(const Lang& said, shelf::Cause one);

[[nodiscard]] std::string entries_phrase(const Lang& said, std::size_t many);

[[nodiscard]] std::string files_phrase(const Lang& said, std::size_t many);

}
