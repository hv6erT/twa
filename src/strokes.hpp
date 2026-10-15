#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>

#include "talcite/editor.hpp"
#include "talcite/event.hpp"
#include "twa/editscreen.hpp"
#include "twa/hooked.hpp"
#include "twa/shortcuts.hpp"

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
    Deed deed;
};

[[nodiscard]] Board<Deed> board(Deed);

[[nodiscard]] std::span<const Stroke> strokes();

[[nodiscard]] std::string spelled(talcite::ui::Key key);

[[nodiscard]] std::string spelled(const Chord& chord);

void did(EditScreen& one, Deed deed);

[[nodiscard]] Hooks penned(EditScreen& one);

[[nodiscard]] Hooks legended(EditScreen& one);

[[nodiscard]] bool struck(EditScreen& one, const Keys<Deed>& keys, const talcite::ui::KeyEvent& what);

[[nodiscard]] bool chorded(EditScreen& one, const Keys<Deed>& keys, const talcite::ui::KeyEvent& what,
                           std::optional<talcite::ui::Key>& waiting);

[[nodiscard]] talcite::ui::Hook clipping(const std::shared_ptr<talcite::ui::Editor>& editor, const Keys<Deed>& keys);

}
