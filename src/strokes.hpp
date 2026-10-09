#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "talcite/event.hpp"
#include "twa/editscreen.hpp"

namespace twa::ui {

enum class Deed : std::uint8_t {
    none,
    open, save, quit,
    undo, redo, mark, copy, move, erase, clip, cut, paste,
    find, again, replace, jump,
    drag, resize, full, next, previous, list, close,
    help, pull,
};

struct Stroke {
    const char* menu;
    const char* item;
    std::optional<talcite::ui::Key> key;
    const char* legend;
    Deed deed;
    bool inborn = false;
};

[[nodiscard]] std::span<const Stroke> strokes();

[[nodiscard]] std::string spelled(talcite::ui::Key key);

void did(EditScreen& one, Deed deed);

void penned(EditScreen& one);

void legended(EditScreen& one);

[[nodiscard]] bool struck(EditScreen& one, const talcite::ui::KeyEvent& what);

}
