#include "habits.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace twa {

// The orders, each by its name in the layout's record.
constexpr std::array<std::pair<Order, std::string_view>, 12> orders{{{Order::name, "name"},
                                                                    {Order::size, "size"},
                                                                    {Order::modified, "modified"},
                                                                    {Order::created, "created"},
                                                                    {Order::title, "title"},
                                                                    {Order::year, "year"},
                                                                    {Order::extent, "extent"},
                                                                    {Order::format, "format"},
                                                                    {Order::origin, "origin"},
                                                                    {Order::thrown, "thrown"},
                                                                    {Order::series, "series"},
                                                                    {Order::narrator, "narrator"}}};

// The name of an order in the layout's record.
std::string_view order_name(Order one) {
    for (const auto& [order, name] : orders)
        if (order == one) return name;

    return "name";
}

// The order named `name` in a record (`order_name`), or none for a name twa does not know.
std::optional<Order> order_named(std::string_view name) {
    for (const auto& [order, named] : orders)
        if (named == name) return order;

    return std::nullopt;
}

// Whether `one` sorts by what the recognition of a library gives (the title, the year, the length
// or count, the format, the series and the narrator of a book) rather than by what the disk says.
bool shelf_order(Order one) { return one == Order::title || one == Order::year || one == Order::extent || one == Order::format || one == Order::series || one == Order::narrator; }

// The habit of `folder` kept, or none.
const Habits::Habit* Habits::of(const tal::Path& folder) const {
    for (const Habit& one : kept_)
        if (one.folder.same(folder)) return &one;

    return nullptr;
}

// The habit of `folder`, made first among the folders kept (a new one when there was none); the one
// kept longest ago goes once there are more than `most`.
Habits::Habit& Habits::bring_forward(const tal::Path& folder) {
    Habit made{folder};

    if (const Habit* was = of(folder)) made = *was;

    std::erase_if(kept_, [&folder](const Habit& one) { return one.folder.same(folder); });
    kept_.insert(kept_.begin(), std::move(made));

    if (kept_.size() > most) kept_.resize(most);

    return kept_.front();
}

// The order last chosen by hand in `folder`, when one was.
std::optional<Sorting> Habits::sorting(const tal::Path& folder) const {
    const Habit* one = of(folder);

    return one != nullptr ? one->sorting : std::nullopt;
}

// The columns chosen by hand in `folder`, when they were (else the options' stand there).
std::optional<Columns> Habits::columns(const tal::Path& folder) const {
    const Habit* one = of(folder);

    return one != nullptr ? one->columns : std::nullopt;
}

// Keeps `how` as the order of `folder`, the folder first among those kept.
void Habits::keep(const tal::Path& folder, Sorting how) { bring_forward(folder).sorting = how; }

// Keeps `shown` as the columns of `folder`, the folder first among those kept; none gives the
// folder back to the options' columns, and a folder with nothing of its own left is forgotten.
void Habits::keep(const tal::Path& folder, std::optional<Columns> shown) {
    if (!shown && of(folder) == nullptr) return;

    Habit& one = bring_forward(folder);

    one.columns = shown;

    if (!one.sorting && !one.columns) kept_.erase(kept_.begin());
}

// The habits kept, as the state keeps them, the newest first: each folder with its order and way
// when it has them, and its columns ("size", "modified", "created", "attributes") when it has its
// own.
tal::json::Value Habits::saved() const {
    tal::json::Value made = tal::json::Value::array();

    for (const Habit& habit : kept_) {
        tal::json::Value one = tal::json::Value::object();

        one.put("path", std::string{habit.folder.stored()});

        if (habit.sorting) {
            one.put("sort", std::string{order_name(habit.sorting->by)});
            one.put("down", habit.sorting->down);
        }

        if (habit.columns) {
            tal::json::Value columns = tal::json::Value::array();

            for (const auto& [name, on] : {std::pair{"size", habit.columns->size}, std::pair{"modified", habit.columns->modified}, std::pair{"created", habit.columns->created},
                                           std::pair{"attributes", habit.columns->attributes}})
                if (on) columns.push(std::string{name});

            one.put("columns", std::move(columns));
        }

        made.push(std::move(one));
    }

    return made;
}

// Takes the habits kept from `record` (`saved`), in place of those there were; what is not such a
// record is passed over, and so is a column of a name twa does not know.
void Habits::read(const tal::json::Value& record) {
    kept_.clear();

    if (record.kind() != tal::json::Kind::array) return;

    for (std::size_t at = 0; at < record.size() && kept_.size() < most; ++at) {
        const tal::json::Value& one = record.at(at);
        const tal::json::Value* path = one.kind() == tal::json::Kind::object ? one.find("path") : nullptr;

        if (path == nullptr || path->kind() != tal::json::Kind::string) continue;

        Habit made{tal::Path::restored(path->string())};

        if (const tal::json::Value* by = one.find("sort"); by != nullptr && by->kind() == tal::json::Kind::string) {
            Sorting how{order_named(by->string()).value_or(Order::name)};

            if (const tal::json::Value* down = one.find("down"); down != nullptr && down->kind() == tal::json::Kind::boolean) how.down = down->boolean();

            made.sorting = how;
        }

        if (const tal::json::Value* columns = one.find("columns"); columns != nullptr && columns->kind() == tal::json::Kind::array) {
            Columns shown{false, false, false, false};

            for (std::size_t name = 0; name < columns->size(); ++name) {
                const tal::json::Value& column = columns->at(name);

                if (column.kind() != tal::json::Kind::string) continue;

                shown.size = shown.size || column.string() == "size";
                shown.modified = shown.modified || column.string() == "modified";
                shown.created = shown.created || column.string() == "created";
                shown.attributes = shown.attributes || column.string() == "attributes";
            }

            made.columns = shown;
        }

        if (made.sorting || made.columns) kept_.push_back(std::move(made));
    }
}

}
