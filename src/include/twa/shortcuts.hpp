#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/event.hpp"
#include "twa/gesture.hpp"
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
    halt,
    cancel,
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
    destination,
    search,
    narrow,
    name,
    path,
    older,
    newer,
    terminal,
    lend,
    open,
    open_with
};

struct Chord {
    talcite::ui::Key first;
    std::optional<talcite::ui::Key> then;

    friend bool operator==(const Chord&, const Chord&) = default;
};

template <typename Action>
struct Bound {
    Action act;
    std::string_view name;
    const char* section = nullptr;
    const char* item = nullptr;
    const char* label = nullptr;
};

template <typename Action>
struct Board {
    std::string_view branch;
    std::span<const Bound<Action>> rows;
    std::span<const std::string_view> fixed = {};
    const char* fixed_said = nullptr;
    bool letters = false;
    std::span<const talcite::ui::Code> loose = {};
};

[[nodiscard]] Board<Act> board(Act);

enum class Twig : std::uint8_t { rescan, forget, navigate, copy, move, mkdir, erase, search };

[[nodiscard]] Board<Twig> board(Twig);

template <typename Action>
class Keys {
public:
    struct Clash {
        Action kept;
        Action lost;
        Chord chord;
        std::optional<Gesture> gesture;
    };

    struct Taken {
        Action act;
        std::string written;
    };

    [[nodiscard]] static Keys built();

    [[nodiscard]] static Keys read(const Store& from);

    [[nodiscard]] static std::string_view branch();

    [[nodiscard]] static std::vector<Action> acts();

    [[nodiscard]] static std::string_view name(Action act);

    [[nodiscard]] static std::string_view label(Action act);

    [[nodiscard]] static std::optional<Action> named(std::string_view name);

    [[nodiscard]] static bool automatic(Action act);

    [[nodiscard]] static bool readable(Action act, std::string_view written);

    [[nodiscard]] static bool fixed(talcite::ui::Key pressed);

    [[nodiscard]] static std::vector<std::string> fixed_in(std::string_view written);

    [[nodiscard]] static std::string fixed_told(const std::vector<std::string>& keys);

    [[nodiscard]] static std::optional<std::vector<Chord>> parsed(std::string_view written);

    [[nodiscard]] static std::optional<std::vector<Gesture>> gestured(std::string_view written);

    [[nodiscard]] static std::string written(const Chord& chord);

    [[nodiscard]] static std::string written(const Gesture& one);

    [[nodiscard]] static bool collide(const Chord& one, const Chord& two);

    [[nodiscard]] const std::vector<Chord>& chords(Action act) const;

    [[nodiscard]] std::optional<Action> struck(talcite::ui::Key pressed) const;

    [[nodiscard]] std::optional<Action> struck(const Gesture& made) const;

    [[nodiscard]] const std::vector<Gesture>& gestures(Action act) const;

    [[nodiscard]] bool prefix(talcite::ui::Key pressed) const;

    [[nodiscard]] std::optional<Action> after(talcite::ui::Key prefix, talcite::ui::Key pressed) const;

    [[nodiscard]] std::optional<Action> barred(int number) const;

    [[nodiscard]] std::vector<talcite::ui::Key> keys(Action act) const;

    [[nodiscard]] std::string shown(Action act) const;

    [[nodiscard]] std::string listed(Action act) const;

    [[nodiscard]] std::vector<Taken> holders(const Chord& one) const;

    [[nodiscard]] std::vector<Taken> holders(const Gesture& one) const;

    [[nodiscard]] const std::vector<Clash>& clashes() const { return clashes_; }

    [[nodiscard]] bool operator==(const Keys& other) const { return chords_ == other.chords_ && gestures_ == other.gestures_; }

private:
    [[nodiscard]] static std::size_t at(Action act);

    void put(std::size_t slot, std::vector<Chord> given);

    void put(std::size_t slot, std::vector<Gesture> given);

    std::vector<std::vector<Chord>> chords_;
    std::vector<std::vector<Gesture>> gestures_;
    std::vector<Clash> clashes_;
};

using Shortcuts = Keys<Act>;

using Twigs = Keys<Twig>;

}
