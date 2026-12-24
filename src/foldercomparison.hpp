#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

namespace twa {

enum class Direction { both, there, mirror };

enum class Likeness { stamp, content };

enum class Course { none, there, here, erase, undecided };

struct Difference {
    enum class Found { alike, only_here, only_there, newer_here, newer_there, unlike, mixed, unreadable };

    std::string place;
    std::string order{};
    Found found = Found::alike;
    tal::Path here_at{};
    tal::Path there_at{};
    std::optional<tal::fs::Entry> here{};
    std::optional<tal::fs::Entry> there{};
    std::size_t files = 0;
    std::uint64_t bytes = 0;
    Course course = Course::none;
};

using Differences = std::vector<std::shared_ptr<Difference>>;

[[nodiscard]] std::string order_of(const std::string& place);

[[nodiscard]] Course course_of(Difference::Found found, Direction direction);

[[nodiscard]] std::vector<Course> courses_of(Difference::Found found);

struct SyncStep {
    enum class Deed { copy, replace, erase };

    Deed deed = Deed::copy;
    tal::fs::Entry source;
    tal::Path to;
    std::optional<tal::fs::Entry> there{};
    std::size_t files = 0;
    std::uint64_t bytes = 0;
};

[[nodiscard]] std::vector<SyncStep> sync_steps(const Differences& differences);

struct SyncSum {
    std::size_t there = 0;
    std::size_t here = 0;
    std::size_t erased_there = 0;
    std::size_t erased_here = 0;
    std::uint64_t erased_bytes = 0;
    std::size_t undecided = 0;
    std::size_t barred = 0;
    std::size_t replaced = 0;
    std::size_t outdated = 0;

    [[nodiscard]] std::size_t steps() const { return there + here + erased(); }

    [[nodiscard]] std::size_t erased() const { return erased_there + erased_here; }
};

[[nodiscard]] SyncSum summed_up(const Differences& differences);

struct ComparisonChanged : tal::Event {};

class FolderComparison {
public:
    FolderComparison(tal::Port<tal::fs::Files> files, tal::Path here, tal::Path there);

    FolderComparison(const FolderComparison&) = delete;
    FolderComparison& operator=(const FolderComparison&) = delete;

    void start();

    void stop();

    [[nodiscard]] bool going() const { return going_; }

    [[nodiscard]] bool stopped() const { return stopped_; }

    [[nodiscard]] const std::string& trouble() const { return trouble_; }

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const { return files_; }

    [[nodiscard]] const tal::Path& here() const { return here_; }

    [[nodiscard]] const tal::Path& there() const { return there_; }

    [[nodiscard]] Direction direction() const { return direction_; }

    void set_direction(Direction one);

    [[nodiscard]] Likeness likeness() const { return likeness_; }

    void set_likeness(Likeness one);

    [[nodiscard]] const Differences& differences() const { return differences_; }

    [[nodiscard]] const Differences& alike() const { return alike_; }

    [[nodiscard]] const Difference* difference(const std::string& place) const;

    void set_courses(const std::set<std::string>& places, Course one);

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    struct Work {
        enum class Kind { folders, contents, count };

        Kind kind = Kind::folders;
        Difference about;
    };

    void go_on();

    [[nodiscard]] tal::Task<void> work(Work one);

    [[nodiscard]] tal::Task<void> match_folders(Difference about);

    [[nodiscard]] tal::Task<void> match_contents(Difference about);

    [[nodiscard]] tal::Task<void> count(Difference about);

    void match(Difference about);

    void keep(Difference one);

    void tell(bool always);

    void sort();

    tal::Port<tal::fs::Files> files_;
    tal::Path here_;
    tal::Path there_;
    Direction direction_ = Direction::both;
    Likeness likeness_ = Likeness::stamp;
    Differences differences_;
    Differences alike_;
    std::string trouble_;
    std::deque<Work> waiting_;
    std::size_t under_way_ = 0;
    bool starting_ = false;
    bool going_ = false;
    bool stopped_ = false;
    std::chrono::steady_clock::time_point tell_next_{};
    tal::Bell bell_;
    tal::Scope works_;
};

}
