#pragma once

#include <cstddef>

#include "talcite/menuitem.hpp"
#include "talcite/submenu.hpp"
#include "twa/panels.hpp"

enum class LibraryItem : std::size_t {
    found = 0,
    settings = 1,
    history = 2,
    tidy = 4,
    recognize = 5,
    card = 6,
    undo = 8,
    redo = 9,
    remove = 11,
};

[[nodiscard]] talcite::ui::Submenu* library_submenu(twa::ui::Panels& one, std::size_t side = 0);

[[nodiscard]] talcite::ui::MenuItem* library_item(twa::ui::Panels& one, LibraryItem which, std::size_t side = 0);
