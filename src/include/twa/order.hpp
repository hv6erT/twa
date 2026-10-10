#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"

namespace twa::ui {

enum class Order : std::uint8_t { name, extension, size, modified, none };

struct Sort {
    Order order = Order::name;
    bool reverse = false;
    bool exact = false;
    bool runnable = false;

    friend bool operator==(const Sort&, const Sort&) = default;
};

struct Filter {
    std::string pattern;
    bool only = true;
    bool exact = false;
};

[[nodiscard]] const std::array<std::pair<Order, const char*>, 5>& order_words();

[[nodiscard]] Order worded_order(std::string_view said);

[[nodiscard]] const char* order_word(Order order);

[[nodiscard]] bool matched(std::string_view name, std::string_view pattern);

void sorted(std::vector<talcite::fs::Entry>::iterator from, std::vector<talcite::fs::Entry>::iterator upto,
            const Sort& how);

[[nodiscard]] bool passed(const talcite::fs::Entry& one, const Filter& how);

}
