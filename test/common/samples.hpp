#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "tal/archive.hpp"

#include "desk.hpp"

namespace twa::trial {

[[nodiscard]] std::string field_of(const std::string& tag, const std::vector<std::pair<std::string, std::string>>& parts);

[[nodiscard]] std::string record(int id, const std::string& kind, const std::string& year, const std::vector<std::string>& fields);

[[nodiscard]] std::string answer(const std::vector<std::string>& records);

[[nodiscard]] std::string info(const std::string& fields);

void write_comic(Desk& desk, const std::string& where, std::size_t pages, const std::string& told = {}, int wide = 100, tal::archive::Format format = tal::archive::Format::zip);

[[nodiscard]] std::string members_of(Desk& desk, const std::string& where);

}
