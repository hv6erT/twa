#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/event.hpp"
#include "twa/store.hpp"

namespace twa::ui {

enum class Act : std::uint8_t {
    help,
    menu,
    view,
    edit,
    copy,
    move,
    mkdir,
    erase,
    pull,
    quit,
    mark,
    all,
    select,
    unselect,
    invert,
    clip,
    cut,
    paste,
    rescan,
    hidden,
    back,
    forward,
    left,
    right,
    quick,
    info,
    card,
    tidy,
    undo,
    redo,
    destination
};

struct Chord {
    talcite::ui::Key first;
    std::optional<talcite::ui::Key> then;

    friend bool operator==(const Chord&, const Chord&) = default;
};

struct Clash {
    Act kept;
    Act lost;
    Chord chord;
};

class Shortcuts {
public:
    static constexpr std::size_t many = static_cast<std::size_t>(Act::destination) + 1;

    [[nodiscard]] static Shortcuts built();

    [[nodiscard]] static Shortcuts read(const Store& from);

    [[nodiscard]] static std::span<const Act> acts();

    [[nodiscard]] static std::string_view name(Act act);

    [[nodiscard]] static std::optional<Act> named(std::string_view name);

    [[nodiscard]] static bool automatic(Act act);

    [[nodiscard]] static bool readable(Act act, std::string_view written);

    [[nodiscard]] static std::optional<std::vector<Chord>> parsed(std::string_view written);

    [[nodiscard]] static std::string written(const Chord& chord);

    [[nodiscard]] const std::vector<Chord>& chords(Act act) const;

    [[nodiscard]] std::optional<Act> struck(talcite::ui::Key pressed) const;

    [[nodiscard]] bool prefix(talcite::ui::Key pressed) const;

    [[nodiscard]] std::optional<Act> after(talcite::ui::Key prefix, talcite::ui::Key pressed) const;

    [[nodiscard]] std::optional<Act> barred(int number) const;

    [[nodiscard]] std::vector<talcite::ui::Key> keys(Act act) const;

    [[nodiscard]] std::string shown(Act act) const;

    [[nodiscard]] std::string listed(Act act) const;

    [[nodiscard]] const std::vector<Clash>& clashes() const { return clashes_; }

    [[nodiscard]] bool operator==(const Shortcuts& other) const { return chords_ == other.chords_; }

private:
    void put(Act act, std::vector<Chord> given);

    std::array<std::vector<Chord>, many> chords_;
    std::vector<Clash> clashes_;
};

}
