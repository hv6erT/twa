#pragma once

#include "talcite/event.hpp"

namespace twa::ui {

struct Gesture {
    talcite::ui::Mouse button = talcite::ui::Mouse::left;
    bool twice = false;
    talcite::ui::Mods mods{};

    friend bool operator==(const Gesture&, const Gesture&) = default;
};

}
