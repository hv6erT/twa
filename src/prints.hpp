#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/clock.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "journal.hpp"

namespace twa {

struct Print {
    std::uint64_t size = 0;
    std::string samples{};
    std::string whole{};

    friend bool operator==(const Print&, const Print&) = default;
};

struct Printed {
    Print print{};
    std::string place{};
    std::chrono::system_clock::time_point when{};
    std::string title{};
    std::optional<int> year{};
    std::optional<int> season{};
    std::optional<int> episode{};

    friend bool operator==(const Printed&, const Printed&) = default;
};

[[nodiscard]] tal::Path prints_file(const tal::Path& root);

[[nodiscard]] tal::Task<Print> print_of(tal::Port<tal::fs::Files> files, tal::Path file, bool whole = false);

[[nodiscard]] bool same_print(const Print& one, const Print& other);

[[nodiscard]] std::string print_key(const Print& one);

class Prints {
public:
    Prints(tal::Port<tal::fs::Files> files, tal::Path root);

    Prints(const Prints&) = delete;
    Prints& operator=(const Prints&) = delete;

    [[nodiscard]] const tal::Path& root() const { return root_; }

    [[nodiscard]] tal::Task<void> read();

    [[nodiscard]] const std::vector<Printed>& all() const { return held_; }

    [[nodiscard]] std::vector<const Printed*> sized(std::uint64_t size) const;

    [[nodiscard]] const Printed* of(const Print& print) const;

    [[nodiscard]] const Printed* at(const std::string& place) const;

    void keep(Printed one);

    [[nodiscard]] tal::Task<void> write();

private:
    [[nodiscard]] tal::Task<std::vector<Printed>> on_disk() const;

    tal::Port<tal::fs::Files> files_;
    tal::Path root_;
    std::vector<Printed> held_;
    std::set<std::string> changed_;
    bool read_ = false;
};

class Printer {
public:
    explicit Printer(tal::Port<tal::fs::Files> files, tal::Port<tal::Clock> clock = {});

    Printer(const Printer&) = delete;
    Printer& operator=(const Printer&) = delete;

    void follow(const std::shared_ptr<Journal>& journal);

    [[nodiscard]] bool printing() const { return draining_ || !waiting_.empty(); }

private:
    void queued(std::vector<Operation::Trace> traces);

    [[nodiscard]] tal::Task<void> drained();

    [[nodiscard]] tal::Task<void> printed(std::vector<Operation::Trace> traces);

    tal::Port<tal::fs::Files> files_;
    tal::Port<tal::Clock> clock_;
    std::vector<std::vector<Operation::Trace>> waiting_;
    bool draining_ = false;
    tal::Hooks heard_;
    tal::Scope works_;
};

}
