#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/fs.hpp"

namespace twa::ui {

enum class Order : std::uint8_t { name, extension, size, modified, none };

struct Sort {
    Order order = Order::name;
    bool reverse = false;
    bool exact = false;
    bool runnable = false;
};

struct Filter {
    std::string pattern;
    bool only = true;
    bool exact = false;
};

[[nodiscard]] bool matched(std::string_view name, std::string_view pattern);

void sorted(std::vector<talcite::fs::Entry>::iterator from, std::vector<talcite::fs::Entry>::iterator upto,
            const Sort& how);

[[nodiscard]] bool passed(const talcite::fs::Entry& one, const Filter& how);

}
