#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"

namespace twa::ui {

enum class Order : std::uint8_t { name, extension, size, modified, title, year, genre, runtime, rated, state, none };

struct Sort {
    Order order = Order::name;
    bool reverse = false;
    bool exact = false;
    bool runnable = false;

    friend bool operator==(const Sort&, const Sort&) = default;
};

struct Facet {
    bool item = false;
    std::optional<std::string> text;
    std::optional<std::int64_t> number;
};

class Facets {
public:
    virtual ~Facets() = default;

    [[nodiscard]] virtual Facet faceted(const talcite::fs::Entry& one, Order order) const = 0;
};

struct Filter {
    std::string pattern;
    bool only = true;
    bool exact = false;
};

[[nodiscard]] const std::array<std::pair<Order, const char*>, 11>& order_words();

[[nodiscard]] Order worded_order(std::string_view said);

[[nodiscard]] const char* order_word(Order order);

[[nodiscard]] bool carded(Order order);

[[nodiscard]] const std::string& order_named(Order order);

[[nodiscard]] bool matched(std::string_view name, std::string_view pattern);

void sorted(std::vector<talcite::fs::Entry>::iterator from, std::vector<talcite::fs::Entry>::iterator upto,
            const Sort& how, const Facets* facets = nullptr);

[[nodiscard]] bool passed(const talcite::fs::Entry& one, const Filter& how);

}
