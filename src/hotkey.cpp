#include "hotkey.hpp"

#include <cstddef>

#include "talcite/encoding.hpp"
#include "talcite/event.hpp"

// The hot letter of a button, a switch, a menu or a menu item is part of the translation: `Lang`
// keeps it apart from the text (`dialog.ok.text`, `dialog.ok.key`), because in Polish it is another
// letter than in English, and a language may give none. Every place that made such a node took the
// letter the same way, and here it is done once.
//
// The letter answers with Alt too, as in Midnight Commander: a text field keeps a plain letter for
// itself, so Alt with the letter is how a button is reached from the field. This is a rule of twa,
// not of talcite: the library only hands a key to the nodes that hold it.
namespace twa::ui {

// Adds the hot key of the first letter of `letter` to `keys`, plain and with Alt; an empty text
// adds none, so a language without a letter for the node leaves it without a hot key. The plain one
// comes first: it is the letter the node marks.
void hotkeyed(talcite::ui::Keys& keys, std::string_view letter) {
    if (letter.empty()) return;

    std::size_t at = 0;

    const char32_t first = talcite::utf8::decode(letter, at);

    keys.add(talcite::ui::Key{first});
    keys.add(talcite::ui::Key{first, talcite::ui::Mods{.alt = true}});
}

}
