#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/clock.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "intake.hpp"
#include "gate.hpp"
#include "library.hpp"
#include "memories.hpp"
#include "memoryplaces.hpp"
#include "operations.hpp"
#include "shelving.hpp"

namespace twa {

struct Gathered {
    enum class Lot { day, differing, modified, undated, others };

    Lot lot = Lot::day;
    std::size_t day = 0;

    friend bool operator==(const Gathered&, const Gathered&) = default;
};

class MemoryIntake {
public:
    struct Memory {
        tal::fs::Entry entry{};
        std::string now{};
        Witnesses witnesses{};
        std::optional<Taken> taken{};
        std::optional<std::chrono::seconds> length{};
        std::string camera{};
        bool differs = false;
        bool accepted = false;
        std::string target{};
        std::vector<tal::fs::Entry> companions{};
    };

    struct Day {
        Moment day{};
        std::string event{};
        bool by_hand = false;
        bool chosen = true;
        std::vector<std::size_t> memories{};
        bool placing = true;
        std::uint64_t turn = 0;
    };

    MemoryIntake(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Operation::Kind kind, tal::Path from, std::vector<tal::fs::Entry> entries, Reads reads = {});

    MemoryIntake(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Reads reads = {});

    MemoryIntake(const MemoryIntake&) = delete;
    MemoryIntake& operator=(const MemoryIntake&) = delete;

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const { return files_; }

    [[nodiscard]] const tal::Path& root() const { return root_; }

    [[nodiscard]] const Library& library() const { return library_; }

    [[nodiscard]] Operation::Kind kind() const { return kind_; }

    [[nodiscard]] const tal::Path& from() const { return from_; }

    [[nodiscard]] bool reviewing() const { return reviewing_; }

    [[nodiscard]] bool gathering() const { return gathering_; }

    [[nodiscard]] std::size_t found() const { return memories_.size(); }

    [[nodiscard]] std::size_t read() const { return read_; }

    [[nodiscard]] const std::vector<Memory>& memories() const { return memories_; }

    [[nodiscard]] const std::vector<Day>& days() const { return days_; }

    [[nodiscard]] const std::vector<std::size_t>& aside(Gathered::Lot lot) const;

    [[nodiscard]] const std::vector<tal::fs::Entry>& staying() const { return staying_; }

    [[nodiscard]] std::vector<std::size_t> held(Gathered pick) const;

    [[nodiscard]] bool settled() const;

    [[nodiscard]] bool in_place(std::size_t day) const;

    [[nodiscard]] bool evented() const;

    [[nodiscard]] bool rewritten(const Memory& one) const;

    [[nodiscard]] std::size_t chosen() const;

    [[nodiscard]] bool running() const { return running_; }

    [[nodiscard]] const std::shared_ptr<Gate>& gate() const { return gate_; }

    [[nodiscard]] std::vector<std::size_t> shifted_with(Gathered pick) const;

    void toggle(std::size_t day);

    void name(std::size_t day, std::string event);

    void accept(Gathered pick);

    void shift(Gathered pick, Moment real);

    void run();

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    [[nodiscard]] tal::Task<void> gather(std::vector<tal::fs::Entry> entries);

    [[nodiscard]] tal::Task<void> read_memories(std::shared_ptr<std::size_t> next, std::shared_ptr<std::size_t> left);

    void arrange();

    [[nodiscard]] tal::Task<void> place_all(std::uint64_t generation);

    [[nodiscard]] tal::Task<void> place_day(std::size_t day, std::uint64_t turn, std::uint64_t generation);

    [[nodiscard]] std::string own(const Memory& one) const;

    [[nodiscard]] bool pending(const Memory& one) const;

    [[nodiscard]] tal::Task<void> shelve();

    [[nodiscard]] tal::Task<void> note_rewrite(const Memory& one, tal::Path to, std::vector<Operation::Trace>& before);

    void tell_changed();

    tal::Port<tal::fs::Files> files_;
    tal::Path root_;
    Library library_;
    Operation::Kind kind_ = Operation::Kind::move;
    tal::Path from_;
    Reads reads_;
    bool reviewing_ = false;
    bool gathering_ = true;
    bool running_ = false;
    std::size_t read_ = 0;
    std::uint64_t generation_ = 0;
    std::vector<Memory> memories_;
    std::vector<Day> days_;
    std::vector<std::size_t> differing_;
    std::vector<std::size_t> modified_;
    std::vector<std::size_t> undated_;
    std::vector<tal::fs::Entry> staying_;
    std::vector<tal::Path> folders_;
    MemoryPlaces places_;
    std::shared_ptr<Gate> gate_ = std::make_shared<Gate>();
    tal::Bell bell_;
    tal::Scope works_;
};

}
