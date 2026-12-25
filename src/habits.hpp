#pragma once

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

#include "tal/json.hpp"
#include "tal/path.hpp"

namespace twa {

enum class Order { name, size, modified, created, title, year, extent, format, origin, thrown, series, narrator };

struct Sorting {
    Order by = Order::name;
    bool down = false;

    friend bool operator==(const Sorting&, const Sorting&) = default;
};

struct Columns {
    bool size = true;
    bool modified = true;
    bool created = false;
    bool attributes = false;
    bool origin = false;
    bool thrown = false;
    bool packed = false;
    bool note = false;
    bool hit = false;
    bool outcome = false;
    bool renamed = false;
    bool compared = false;
    bool compared_narrow = false;

    friend bool operator==(const Columns&, const Columns&) = default;
};

struct Listing {
    bool hidden = true;
    bool folders_first = true;
    Columns columns;
    bool bytes = false;
    bool system_folders = true;
    bool frequent = true;
    int frequent_count = 6;

    friend bool operator==(const Listing&, const Listing&) = default;
};

class Habits {
public:
    [[nodiscard]] std::optional<Sorting> sorting(const tal::Path& folder) const;

    [[nodiscard]] std::optional<Columns> columns(const tal::Path& folder) const;

    void keep(const tal::Path& folder, Sorting how);

    void keep(const tal::Path& folder, std::optional<Columns> shown);

    [[nodiscard]] tal::json::Value saved() const;

    void read(const tal::json::Value& record);

    [[nodiscard]] std::size_t count() const { return kept_.size(); }

    static constexpr std::size_t most = 200;

private:
    struct Habit {
        tal::Path folder;
        std::optional<Sorting> sorting{};
        std::optional<Columns> columns{};
    };

    Habit& bring_forward(const tal::Path& folder);

    [[nodiscard]] const Habit* of(const tal::Path& folder) const;

    std::vector<Habit> kept_;
};

[[nodiscard]] std::string_view order_name(Order one);

[[nodiscard]] std::optional<Order> order_named(std::string_view name);

[[nodiscard]] bool shelf_order(Order one);

}
