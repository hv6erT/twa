#pragma once

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "operations.hpp"

namespace twa {

struct TidyStep {
    enum class Deed { make, move, clear, copy, trash };

    Deed deed = Deed::move;
    tal::Path from{};
    tal::Path to{};
    bool doing = false;
    bool done = false;

    friend bool operator==(const TidyStep&, const TidyStep&) = default;
};

struct TidyLog {
    std::chrono::system_clock::time_point when{};
    std::vector<TidyStep> steps{};
    std::string trouble{};
    bool shelving = false;

    [[nodiscard]] std::size_t done() const;

    [[nodiscard]] tal::json::Value saved() const;

    [[nodiscard]] static std::optional<TidyLog> read(const tal::json::Value& record);

    friend bool operator==(const TidyLog&, const TidyLog&) = default;
};

[[nodiscard]] tal::Path tidy_log(const tal::Path& root);

[[nodiscard]] tal::Path shelve_log(const tal::Path& root);

[[nodiscard]] tal::Task<std::optional<TidyLog>> pending_tidy(tal::Port<tal::fs::Files> files, tal::Path root);

[[nodiscard]] tal::Task<std::vector<Operation::Trace>> carried_out(tal::Port<tal::fs::Files> files, tal::Path root, std::shared_ptr<TidyLog> log);

[[nodiscard]] tal::Task<void> taken_back(tal::Port<tal::fs::Files> files, tal::Path root, std::shared_ptr<TidyLog> log);

}
