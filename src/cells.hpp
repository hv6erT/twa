#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <string>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/table.hpp"
#include "twa/order.hpp"
#include "twa/history.hpp"
#include "twa/places.hpp"
#include "twa/plan.hpp"
#include "twa/shelf.hpp"

namespace twa::ui::cells {

enum class Column : std::uint8_t { name, size, modified, title, year, genre, runtime, rated, state, cause, stays };

struct Seen {
    const shelf::Judgment* judgment = nullptr;
    const shelf::Identity* remembered = nullptr;
    char32_t mark = 0;
    std::string role;
    bool queued = false;
    const shelf::Binned* binned = nullptr;
    std::optional<std::chrono::sys_seconds> fades{};
};

[[nodiscard]] std::vector<std::string> names();

[[nodiscard]] std::vector<Column> picked(const std::vector<std::string>& keys);

[[nodiscard]] std::optional<Order> order_of(Column one);

class Rows {
public:
    explicit Rows(std::vector<Column> these);

    [[nodiscard]] std::vector<talcite::ui::TableColumn> headers() const;

    [[nodiscard]] talcite::ui::TableRow row(const talcite::fs::Entry& one, const shelf::Item* item, bool up,
                                            const Seen& seen = {}) const;

private:
    std::vector<Column> these_;
    std::string updir_;
    std::string subdir_;
    std::chrono::sys_seconds now_;
};

[[nodiscard]] std::vector<talcite::ui::TableColumn> place_headers();

[[nodiscard]] std::string place_name(const Place& one);

[[nodiscard]] talcite::ui::TableRow place_row(const Place& one);

[[nodiscard]] std::string grouped(std::uintmax_t much);

[[nodiscard]] std::string years_of(const shelf::Years& one);

[[nodiscard]] std::string authored(const shelf::Identity& one);


[[nodiscard]] std::chrono::sys_seconds localized(std::chrono::sys_seconds when);

[[nodiscard]] std::string stamped(std::chrono::sys_seconds when, std::chrono::sys_seconds now);

[[nodiscard]] std::string dated(std::chrono::sys_seconds when);

[[nodiscard]] std::string moment(std::chrono::sys_seconds when);

[[nodiscard]] std::string instant(std::chrono::sys_seconds when);

[[nodiscard]] std::optional<std::chrono::sys_seconds> instant_of(std::string_view written);

[[nodiscard]] std::string clocked(std::chrono::sys_seconds when);

[[nodiscard]] std::string ago(std::chrono::sys_seconds when, std::chrono::sys_seconds now);

[[nodiscard]] std::string left(std::chrono::sys_seconds until, std::chrono::sys_seconds now);

[[nodiscard]] std::string items(const std::vector<std::filesystem::path>& these);

}
