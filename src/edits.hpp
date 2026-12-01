#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "tal/fs.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "item.hpp"
#include "operations.hpp"
#include "sheet.hpp"

namespace twa {

struct Change {
    std::string key;
    std::string label;
    std::string raw;
    std::string was;
    std::vector<tal::Path> paths;
    std::size_t batch = 0;

    friend bool operator==(const Change&, const Change&) = default;
};

struct Edited {
    tal::fs::Entry entry;
    std::optional<tal::meta::Description> described;
};

struct Plan {
    std::vector<Operation::Trace> steps;
    std::vector<std::vector<std::size_t>> by;
};

[[nodiscard]] std::optional<std::string> refusal(const SheetRow& row, const std::string& text, int now);

[[nodiscard]] std::string shown_value(const SheetRow& row, const std::string& raw);

[[nodiscard]] tal::Task<Plan> planned(tal::Port<tal::fs::Files> files, std::vector<Change> changes, std::vector<Edited> targets, std::optional<Item> item, int now);

[[nodiscard]] std::optional<tal::Path> renamed_to(const std::vector<Change>& changes, const tal::Path& where);

}
