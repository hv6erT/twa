#include "hotkey.hpp"

#include <cstddef>

#include "talcite/button.hpp"
#include "talcite/event.hpp"

#include "proving.hpp"

// The hot letter comes from the translation, where a language may give none and where the letter
// may be any letter of the language, not only one of ASCII.
TRIAL("Hot key: the first letter of the text, none for an empty one") {
    talcite::ui::Button one{"OK"};

    twa::ui::hotkeyed(one.keys(), "ok");

    same(one.keys().many(), std::size_t{1});
    ought(one.keys().contains(talcite::ui::Key{U'o'}));

    talcite::ui::Button polish{"Zażółć"};

    twa::ui::hotkeyed(polish.keys(), "ż");

    ought(polish.keys().contains(talcite::ui::Key{U'ż'}));

    talcite::ui::Button bare{"Close"};

    twa::ui::hotkeyed(bare.keys(), "");

    ought(bare.keys().empty());
}
