#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "talcite/fs.hpp"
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

[[nodiscard]] std::string righted(std::filesystem::perms rights);

[[nodiscard]] std::string attributed(const talcite::fs::Attributes& one);

[[nodiscard]] std::string facet_said(shelf::Facet facet, std::int64_t value);

}
