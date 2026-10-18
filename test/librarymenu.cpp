#include "librarymenu.hpp"

#include <memory>

#include "talcite/menu.hpp"

// The Library submenu of the Left and Right menus, for the trials that pick a library command from
// the menu. `LibraryItem` names the items by their place in the list, separators counted, so that a
// trial says which command it picks rather than a bare number.

// The Library submenu of a side's menu (0 Left, 1 Right): the first item of that menu, or null.
talcite::ui::Submenu* library_submenu(twa::ui::Panels& one, std::size_t side) {
    const std::shared_ptr<talcite::ui::Menu>& menu = one.menubar()->menus()[side == 0 ? 0 : 4];

    if (menu->children().many() == 0) return nullptr;

    return dynamic_cast<talcite::ui::Submenu*>(menu->children()[0].get());
}

// An item of the Library submenu of a side, or null.
talcite::ui::MenuItem* library_item(twa::ui::Panels& one, LibraryItem which, std::size_t side) {
    talcite::ui::Submenu* deeper = library_submenu(one, side);

    if (deeper == nullptr) return nullptr;

    const auto at = static_cast<std::size_t>(which);

    if (at >= deeper->menu().children().many()) return nullptr;

    return dynamic_cast<talcite::ui::MenuItem*>(deeper->menu().children()[at].get());
}
