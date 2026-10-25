#include "hotkey.hpp"

#include <cstddef>

#include "talcite/encoding.hpp"
#include "talcite/event.hpp"

// The hot letter of a button, a switch, a menu or a menu item is part of the translation: `Lang`
// keeps it apart from the text (`dialog.ok.text`, `dialog.ok.key`), because in Polish it is another
// letter than in English, and a language may give none. Every place that made such a node took the
// letter the same way, and here it is done once.
namespace twa::ui {

// Adds the hot key of the first letter of `letter` to `keys`; an empty text adds none, so a
// language without a letter for the node leaves it without a hot key.
void hotkeyed(talcite::ui::Keys& keys, std::string_view letter) {
    if (letter.empty()) return;

    std::size_t at = 0;

    keys.add(talcite::ui::Key{talcite::utf8::decode(letter, at)});
}

}
