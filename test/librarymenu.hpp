#pragma once

#include <cstddef>

#include "talcite/menuitem.hpp"
#include "talcite/submenu.hpp"
#include "twa/panels.hpp"

enum class LibraryItem : std::size_t {
    found = 0,
    settings = 1,
    history = 2,
    trash = 3,
    tidy = 5,
    recognize = 6,
    card = 7,
    undo = 9,
    redo = 10,
    remove = 12,
};

[[nodiscard]] talcite::ui::Submenu* library_submenu(twa::ui::Panels& one, std::size_t side = 0);

[[nodiscard]] talcite::ui::MenuItem* library_item(twa::ui::Panels& one, LibraryItem which, std::size_t side = 0);
