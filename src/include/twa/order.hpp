#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "talcite/collate.hpp"
#include "talcite/fs.hpp"

namespace twa::ui {

enum class Order : std::uint8_t { name, extension, size, modified, title, year, genre, runtime, rated, state, none };

enum class Mark : std::uint8_t { tidy, certain, proposed, doubtful, clashing, unknown };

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
    std::optional<std::string> title{};
};

class Facets {
public:
    virtual ~Facets() = default;

    [[nodiscard]] virtual Facet faceted(const talcite::fs::Entry& one, Order order) const = 0;
};

struct Bounds {
    std::optional<int> from{};
    std::optional<int> upto{};

    friend bool operator==(const Bounds&, const Bounds&) = default;
};

struct Filter {
    std::string pattern;
    bool only = true;
    bool exact = false;
    std::set<Mark> dropped{};
    std::vector<std::string> genres{};
    Bounds years{};
    Bounds minutes{};
    std::string rated{};

    friend bool operator==(const Filter&, const Filter&) = default;
};

struct Carded {
    std::optional<Mark> mark{};
    Bounds years{};
    std::vector<std::string> genres{};
    std::optional<int> minutes{};
    std::optional<std::string> rated{};
};

[[nodiscard]] const std::array<std::pair<Order, const char*>, 11>& order_words();

[[nodiscard]] Order worded_order(std::string_view said);

[[nodiscard]] const char* order_word(Order order);

[[nodiscard]] bool carded(Order order);

[[nodiscard]] bool carded(const Filter& how);

[[nodiscard]] const std::array<std::pair<Mark, const char*>, 6>& mark_words();

[[nodiscard]] std::optional<Mark> worded_mark(std::string_view said);

[[nodiscard]] const char* mark_word(Mark mark);

[[nodiscard]] const std::string& order_named(Order order);

[[nodiscard]] bool matched(std::string_view name, std::string_view pattern);

class SortKeys {
public:
    [[nodiscard]] const std::string& key(const std::string& text, const talcite::Collation& by);

    void bounded(std::size_t many);

    void clear();

private:
    std::string language_;
    talcite::CollationShape shape_;
    std::unordered_map<std::string, std::string> keys_;
};

void sorted(std::vector<talcite::fs::Entry>::iterator from, std::vector<talcite::fs::Entry>::iterator upto,
            const Sort& how, const Facets* facets = nullptr, SortKeys* remembered = nullptr);

class Patterns {
public:
    Patterns() = default;

    explicit Patterns(const Filter& how);

    [[nodiscard]] bool passes(const talcite::fs::Entry& one) const;

private:
    std::vector<std::string> wanted_;
    std::vector<std::string> unwanted_;
    bool open_ = true;
    bool only_ = true;
    bool exact_ = false;
};

[[nodiscard]] bool passed(const Carded& one, const Filter& how);

}
