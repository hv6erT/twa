#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "twa/match.hpp"
#include "twa/plan.hpp"

namespace twa::ui {

enum class Group : std::uint8_t { decide, ready, clashing, unknown, present, tidy };

inline constexpr std::array<Group, 6> groups{Group::decide, Group::ready, Group::clashing,
                                             Group::unknown, Group::present, Group::tidy};

enum class Pick : std::uint8_t { candidate, none, search, own, keep, bin, version, replace, skip };

struct Choice {
    Pick pick = Pick::candidate;
    std::size_t index = 0;

    friend bool operator==(const Choice&, const Choice&) = default;
};

[[nodiscard]] Group grouped(const shelf::Placement& one);

[[nodiscard]] std::string keyed(const shelf::Candidate& one);

class Decisions {
public:
    Decisions(shelf::Plan plan, std::optional<shelf::Search> search);

    [[nodiscard]] const shelf::Plan& plan() const { return plan_; }

    [[nodiscard]] const std::optional<shelf::Search>& search() const { return search_; }

    [[nodiscard]] std::size_t size() const { return verdicts_.size(); }

    [[nodiscard]] bool choosing() const;

    [[nodiscard]] bool searchable() const;

    [[nodiscard]] Group group(std::size_t item) const;

    [[nodiscard]] const std::vector<std::size_t>& items(Group group) const;

    [[nodiscard]] bool tickable(std::size_t item) const;

    [[nodiscard]] bool ticked(std::size_t item) const;

    [[nodiscard]] bool settled(std::size_t item) const;

    [[nodiscard]] bool widened(std::size_t item) const;

    [[nodiscard]] bool found(std::size_t item) const;

    [[nodiscard]] const std::vector<shelf::Ranked>& offered(std::size_t item) const;

    [[nodiscard]] bool choosy(std::size_t item) const;

    [[nodiscard]] std::vector<Choice> choices(std::size_t item) const;

    [[nodiscard]] std::size_t choices_many(std::size_t item) const;

    [[nodiscard]] bool taken(std::size_t item, Choice one) const;

    [[nodiscard]] std::size_t ticked_many() const { return ticked_; }

    [[nodiscard]] std::size_t undecided() const { return undecided_; }

    [[nodiscard]] std::size_t waiting() const { return waiting_; }

    [[nodiscard]] std::size_t reach() const { return reach_; }

    void tick(std::size_t item, bool on);

    [[nodiscard]] bool tick_all(Group group, bool on);

    void widening(std::size_t item);

    void found(std::size_t item, std::vector<shelf::Ranked> list);

    void replaced(shelf::Plan plan, std::size_t item, bool tick);

    [[nodiscard]] shelf::Plan carried(bool pictured) const;

private:
    struct Verdict {
        Group group = Group::decide;
        bool ticked = false;
        bool settled = false;
        bool widened = false;
        std::optional<std::vector<shelf::Ranked>> found;
    };

    template <typename Take> void each_choice(std::size_t item, Take take) const;

    void judged(std::size_t item, bool ticked, bool settled);

    void counted();

    shelf::Plan plan_;
    std::optional<shelf::Search> search_;
    std::vector<Verdict> verdicts_;
    std::array<std::vector<std::size_t>, groups.size()> items_;
    std::size_t ticked_ = 0;
    std::size_t undecided_ = 0;
    std::size_t waiting_ = 0;
    std::size_t reach_ = 0;
};

}
