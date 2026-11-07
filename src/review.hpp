#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "twa/inquiry.hpp"
#include "twa/plan.hpp"
#include "twa/reviewdialog.hpp"

namespace twa::ui {

enum class Section : std::uint8_t { approve, move, fill, ready, stays, clashing, unknown, tidy };

inline constexpr std::array<Section, 8> sections{Section::approve, Section::move,     Section::fill,    Section::ready,
                                                 Section::stays,   Section::clashing, Section::unknown, Section::tidy};

enum class Asking : std::uint8_t { none, waiting, answered, aborted };

enum class Refusal : std::uint8_t { none, nothing, taken, version, tracks, episodes, doubled, leader, busy, unplanned };

struct Decision {
    std::optional<shelf::Candidate> follows{};
    bool stays = false;
    std::vector<shelf::Ranked> offered{};
    bool spaced = false;
    bool brought = false;
};

struct Redraw {
    std::uint64_t token = 0;
    std::shared_ptr<const shelf::Plan> plan;
    std::vector<shelf::Change> changes;
};

class Review {
public:
    explicit Review(shelf::Plan plan);

    [[nodiscard]] const shelf::Plan& plan() const { return *plan_; }

    [[nodiscard]] bool choosing() const;

    [[nodiscard]] Section section(std::size_t item) const { return items_[item].section; }

    [[nodiscard]] const std::vector<std::size_t>& items(Section one) const { return sections_[static_cast<std::size_t>(one)]; }

    [[nodiscard]] bool narrowed() const;

    void narrow(bool on);

    [[nodiscard]] bool within(std::size_t item) const;

    [[nodiscard]] std::optional<std::size_t> item_of(const std::filesystem::path& from) const;

    [[nodiscard]] std::optional<std::size_t> leader(std::size_t item) const;

    [[nodiscard]] bool follows(std::size_t item) const;

    [[nodiscard]] std::optional<std::size_t> replaced_by(std::size_t item) const;

    [[nodiscard]] bool ticked(std::size_t item) const { return items_[item].ticked; }

    [[nodiscard]] std::size_t ticked_many() const;

    [[nodiscard]] std::size_t waiting() const;

    [[nodiscard]] Refusal refusal(std::size_t item) const;

    Refusal tick(std::size_t item);

    std::size_t tick_all(Section one, bool on);

    std::size_t assured();

    [[nodiscard]] std::optional<shelf::Identity> proposal(std::size_t item) const;

    [[nodiscard]] const std::optional<Decision>& decision(std::size_t item) const { return items_[item].decision; }

    void decide(std::size_t item, Decision made);

    void versioned(std::size_t item, shelf::Rivalry how, std::string fresh = {}, std::string old = {});

    Refusal brought(std::size_t item);

    void skipped(std::size_t item);

    void twinned(std::size_t item, shelf::Twinned how);

    [[nodiscard]] const std::optional<shelf::Rivalry>& rivalry(std::size_t item) const { return items_[item].rivalry; }

    void ruled(std::size_t item, std::vector<shelf::Ruling> given);

    [[nodiscard]] const std::vector<shelf::Ruling>& rulings(std::size_t item) const { return items_[item].rulings; }

    [[nodiscard]] bool resolved(std::size_t item) const;

    [[nodiscard]] Asking asking(std::size_t item) const { return items_[item].asking; }

    [[nodiscard]] const std::optional<shelf::Identity>& asked_as(std::size_t item) const { return items_[item].asked; }

    [[nodiscard]] const std::vector<shelf::Ranked>& offered(std::size_t item) const;

    [[nodiscard]] const std::vector<shelf::Collection>& collections(std::size_t item) const;

    void asked(std::size_t item, std::uint64_t turn, shelf::Identity as);

    bool answered(const shelf::Answer& one, std::uint64_t turn);

    std::vector<std::size_t> aborted(std::uint64_t turn);

    bool abandoned(std::size_t item, std::uint64_t turn);

    [[nodiscard]] const std::vector<shelf::Hitch>& hitches() const { return hitches_; }

    [[nodiscard]] std::optional<Redraw> redraw();

    bool drawn(std::uint64_t token, shelf::Plan made);

    void undrawn(std::uint64_t token);

    [[nodiscard]] bool pending(std::size_t item) const { return items_[item].wanted != items_[item].drawn; }

    [[nodiscard]] bool unplanned(std::size_t item) const;

    [[nodiscard]] bool settled() const;

    [[nodiscard]] shelf::Plan chosen(bool pictured, const std::optional<shelf::Search>& search) const;

    [[nodiscard]] Resumed resumed() const;

    void resume(const Resumed& had);

private:
    struct Item {
        Section section = Section::approve;
        bool ticked = false;
        bool spoken = false;
        std::optional<Decision> decision{};
        std::optional<shelf::Rivalry> rivalry{};
        std::string versioned{};
        std::string displaced{};
        std::vector<shelf::Ruling> rulings{};
        Asking asking = Asking::none;
        std::uint64_t turn = 0;
        std::optional<shelf::Identity> asked{};
        std::optional<std::vector<shelf::Ranked>> heard{};
        std::optional<std::vector<shelf::Collection>> told{};
        std::vector<shelf::Ranked> had{};
        std::optional<std::size_t> followed{};
        std::optional<shelf::Approval> before{};
        std::optional<shelf::Twinned> twinned{};
        std::optional<std::filesystem::path> replacing{};
        std::uint64_t wanted = 0;
        std::uint64_t drawn = 0;
        std::uint64_t flying = 0;
        std::uint64_t failed = 0;
    };

    [[nodiscard]] shelf::Change change_of(std::size_t item) const;

    [[nodiscard]] bool scoped(std::size_t item) const;

    [[nodiscard]] Decision proposed(std::size_t item) const;

    void touched(std::size_t item);

    [[nodiscard]] std::vector<std::size_t> leaders_first(const std::vector<std::size_t>& some) const;

    void rallied();

    Refusal toggled(std::size_t item);

    std::shared_ptr<const shelf::Plan> plan_;
    std::vector<Item> items_;
    std::array<std::vector<std::size_t>, sections.size()> sections_;
    std::array<std::vector<std::size_t>, sections.size()> all_;
    bool narrowed_ = false;
    std::map<std::filesystem::path, std::size_t> places_;
    std::vector<std::vector<std::size_t>> followers_;
    std::vector<shelf::Hitch> hitches_;
    std::uint64_t token_ = 0;
    std::optional<std::uint64_t> flying_;
};

}
