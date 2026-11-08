#include "hotkey.hpp"

#include <cstddef>

#include "talcite/button.hpp"
#include "talcite/event.hpp"

#include "tal/testing.hpp"

// The hot letter comes from the translation, where a language may give none and where the letter
// may be any letter of the language, not only one of ASCII. It answers with Alt too, the plain
// letter first, since that is the one the node marks; Ctrl with the letter is no hot key.
TRIAL("Hot key: the first letter of the text, also with Alt, none for an empty one") {
    talcite::ui::Button one{"OK"};

    twa::ui::hotkeyed(one.keys(), "ok");

    SAME(one.keys().many(), std::size_t{2});
    OUGHT(one.keys().front() == talcite::ui::Key{U'o'});
    OUGHT(one.keys().contains(talcite::ui::Key{U'o'}));
    OUGHT(one.keys().contains(talcite::ui::Key{U'O', talcite::ui::Mods{.alt = true}}));
    OUGHT(!one.keys().contains(talcite::ui::Key{U'o', talcite::ui::Mods{.ctrl = true}}));

    talcite::ui::Button polish{"Zażółć"};

    twa::ui::hotkeyed(polish.keys(), "ż");

    OUGHT(polish.keys().contains(talcite::ui::Key{U'ż'}));
    OUGHT(polish.keys().contains(talcite::ui::Key{U'Ż', talcite::ui::Mods{.alt = true}}));

    talcite::ui::Button bare{"Close"};

    twa::ui::hotkeyed(bare.keys(), "");

    OUGHT(bare.keys().empty());
}
