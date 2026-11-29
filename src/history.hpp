#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "tal/clock.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "journal.hpp"
#include "operations.hpp"

namespace twa {

struct HistoryEntry {
    std::uint64_t number = 0;
    std::chrono::system_clock::time_point when{};
    Journal::Act act = Journal::Act::copy;
    std::vector<Operation::Trace> steps{};
    std::optional<std::uint64_t> reverts{};

    friend bool operator==(const HistoryEntry&, const HistoryEntry&) = default;
};

[[nodiscard]] tal::Path history_folder(const tal::Path& root);

[[nodiscard]] std::string entry_name(std::uint64_t number);

[[nodiscard]] tal::json::Value entry_saved(const HistoryEntry& one, const tal::Path& root);

[[nodiscard]] std::optional<HistoryEntry> entry_read(const tal::json::Value& record, const tal::Path& root);

[[nodiscard]] tal::Task<std::uint64_t> chronicled(tal::Port<tal::fs::Files> files, tal::Path root, HistoryEntry entry);

[[nodiscard]] tal::Task<std::vector<HistoryEntry>> chronicle_of(tal::Port<tal::fs::Files> files, tal::Path root);

[[nodiscard]] std::set<std::uint64_t> undone_in(const std::vector<HistoryEntry>& entries);

[[nodiscard]] tal::Task<std::string> unreversible(tal::Port<tal::fs::Files> files, HistoryEntry entry);

class Chronicle {
public:
    explicit Chronicle(tal::Port<tal::fs::Files> files, tal::Port<tal::Clock> clock = {});

    Chronicle(const Chronicle&) = delete;
    Chronicle& operator=(const Chronicle&) = delete;

    void follow(const std::shared_ptr<Journal>& journal);

    [[nodiscard]] bool writing() const { return draining_ || !waiting_.empty(); }

private:
    struct Job {
        std::uint64_t id = 0;
        Journal::Act act = Journal::Act::copy;
        std::vector<Operation::Trace> traces{};
        bool replaying = false;
    };

    void queued(Job job);

    [[nodiscard]] tal::Task<void> drained();

    [[nodiscard]] tal::Task<void> written(Job job);

    [[nodiscard]] tal::Task<std::optional<tal::Path>> root_of(tal::Path place);

    tal::Port<tal::fs::Files> files_;
    tal::Port<tal::Clock> clock_;
    std::map<std::string, tal::Path> roots_;
    std::map<std::pair<std::uint64_t, std::string>, std::uint64_t> latest_;
    std::vector<Job> waiting_;
    bool draining_ = false;
    tal::Hooks heard_;
    tal::Scope works_;
};

}
