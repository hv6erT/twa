#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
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
    enum class Deed { make, move, clear, copy, trash, tag, bind };

    Deed deed = Deed::move;
    tal::Path from{};
    tal::Path to{};
    bool doing = false;
    bool done = false;
    bool skipped = false;
    bool noted = false;
    Alteration was{};
    Alteration as{};

    friend bool operator==(const TidyStep&, const TidyStep&) = default;
};

struct TidyLog {
    std::chrono::system_clock::time_point when{};
    std::vector<TidyStep> steps{};
    std::string trouble{};
    bool shelving = false;
    std::uint64_t turn = 0;
    bool replanned = true;

    [[nodiscard]] std::size_t done() const;

    [[nodiscard]] tal::json::Value saved() const;

    [[nodiscard]] static std::optional<TidyLog> read(const tal::json::Value& record);

    friend bool operator==(const TidyLog&, const TidyLog&) = default;
};

[[nodiscard]] tal::Path tidy_log(const tal::Path& root);

[[nodiscard]] tal::Path shelve_log(const tal::Path& root);

[[nodiscard]] tal::Task<std::optional<TidyLog>> pending_tidy(tal::Port<tal::fs::Files> files, tal::Path root);

[[nodiscard]] tal::Path log_file(const tal::Path& root, const TidyLog& log);

[[nodiscard]] tal::Path marks_file(const tal::Path& root, const TidyLog& log);

[[nodiscard]] tal::Task<void> write_log(tal::Port<tal::fs::Files> files, tal::Path root, TidyLog& log);

[[nodiscard]] tal::Task<void> remove_log(tal::Port<tal::fs::Files> files, tal::Path root, const TidyLog& log);

[[nodiscard]] TidyStep tag_step(const Operation::Trace& one);

[[nodiscard]] TidyStep bind_step(tal::Path from, tal::Path to, ComicBinding binding);

[[nodiscard]] std::optional<Operation::Trace> trace_of(const TidyStep& step);

[[nodiscard]] std::vector<Operation::Trace> traced(const TidyLog& log);

[[nodiscard]] tal::Task<void> clear_step(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path root, TidyLog& log, TidyStep& step);

[[nodiscard]] tal::Task<bool> found_done(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path root, TidyLog& log, TidyStep& step);

[[nodiscard]] tal::Task<void> carry_out_step(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, tal::Path root, TidyLog& log, TidyStep& step);

[[nodiscard]] tal::Task<void> take_step_back(tal::Port<tal::fs::Files> files, tal::Port<tal::fs::Files> records, TidyStep& step);

[[nodiscard]] tal::Task<std::vector<Operation::Trace>> carried_out(tal::Port<tal::fs::Files> files, tal::Path root, std::shared_ptr<TidyLog> log);

[[nodiscard]] tal::Task<void> take_back_steps(tal::Port<tal::fs::Files> files, tal::Path root, std::shared_ptr<TidyLog> log);

}
