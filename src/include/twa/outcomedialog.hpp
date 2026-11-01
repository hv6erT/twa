#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "twa/history.hpp"
#include "twa/hooked.hpp"
#include "twa/plan.hpp"

namespace twa::ui {

enum class Fate : std::uint8_t { brought, lacking, present, skipped, outside, stopped };

enum class Undid : std::uint8_t { undone, altered, taken, gone, refused, stopped };

struct Reverted {
    Undid how = Undid::undone;
    std::optional<shelf::Stranded> stranded{};
};

struct Arrival {
    std::string what;
    std::string where;
    std::filesystem::path from;
    std::filesystem::path at;
    Fate fate = Fate::brought;
    shelf::Amiss missed = shelf::Amiss::refused;
    std::string detail{};
    bool undescribed = false;
    bool unpictured = false;
    std::optional<std::size_t> part{};
    std::optional<Undid> undid{};
    std::optional<shelf::Stranded> stranded{};
    std::optional<std::chrono::sys_seconds> later{};
    bool vanished = false;
};

struct Dropping {
    std::uint64_t entry = 0;
    std::chrono::sys_seconds when{};
    std::filesystem::path into;
    bool moving = false;
    bool halted = false;
    bool covered = false;
    std::vector<Arrival> arrivals;
};

struct Rest {
    std::filesystem::path into;
    bool moving = false;
    std::vector<std::filesystem::path> these;
};

struct Reverting {
    std::uint64_t entry = 0;
    std::vector<std::size_t> parts;
};

class RestEvent : public talcite::ui::Event {
public:
    explicit RestEvent(Rest rest) : rest_(std::move(rest)) {}

    [[nodiscard]] const Rest& rest() const { return rest_; }

private:
    Rest rest_;
};

class RevertEvent : public talcite::ui::Event {
public:
    explicit RevertEvent(std::vector<Reverting> chosen) : chosen_(std::move(chosen)) {}

    [[nodiscard]] const std::vector<Reverting>& chosen() const { return chosen_; }

private:
    std::vector<Reverting> chosen_;
};

class RecognizeEvent : public talcite::ui::Event {
public:
    explicit RecognizeEvent(std::filesystem::path at) : at_(std::move(at)) {}

    [[nodiscard]] const std::filesystem::path& at() const { return at_; }

private:
    std::filesystem::path at_;
};

class OutcomeDialog : public Hooked<talcite::ui::Form> {
public:
    OutcomeDialog(std::filesystem::path library, std::chrono::days trash);

    ~OutcomeDialog() override;

    void gathered(Dropping one);

    void reverted(std::uint64_t entry, const std::map<std::size_t, Reverted>& how);

    void reverting(bool on);

    [[nodiscard]] std::vector<std::filesystem::path> outside() const;

    void missing(const std::set<std::filesystem::path>& gone);

    [[nodiscard]] const std::vector<Dropping>& droppings() const;

    [[nodiscard]] const std::filesystem::path& library() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
