#include "bars.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <utility>

#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

// The fields of the bars: a menu item and a field of the key bar, each with its text and letter
// taken from `Lang`.

// A menu item with its text and hot letter. These are two separate entries in `Lang`
// (`panel.rescan.text`, `panel.rescan.key`), because the letter is part of the translation: in
// Polish it is a different letter than in English. The letter goes to the item's `keys()`, as
// everywhere in talcite; talcite underlines the first such letter in the text.
std::shared_ptr<talcite::ui::MenuItem> itemed(const std::string& said, const std::string& key,
                                              std::string hint) {
    const auto made = std::make_shared<talcite::ui::MenuItem>(said, std::move(hint));

    std::size_t at = 0;

    if (!key.empty()) made->keys().add(talcite::ui::Key{talcite::utf8::decode(key, at)});

    return made;
}

// Adds a key-bar field that is disabled: a field without an action is disabled. `tagged` puts
// a dead field, `lively` an enabled one, and the caller hangs the action on it (`on<PickEvent>`),
// separately from building, as on any other node. A test presses every enabled field on every
// screen and checks that someone takes it. One pair serves three bars (panels, viewer, editor),
// which differ only in their `Lang` section.
//
// A disabled field is drawn dimmed (the talcite.legend.disabled role in the library's built-in
// skin) and answers neither its key nor a click, so the bar never promises an action that a
// `PickEvent` nobody catches would lose in the root. Its place in the bar stays, as in MC, where
// help has fields 4-9 empty rather than shifted, because a key's number must stand where people
// look for it.
std::shared_ptr<talcite::ui::LegendItem> tagged(talcite::ui::Legend& legend, const char* section,
                                                talcite::ui::Code key, const char* text) {
    const auto made = legend.add(talcite::ui::Key{key}, Lang::instance().get(section, text));

    made->enabled(false);

    return made;
}

// Adds an enabled key-bar field; the caller attaches its action with `on<PickEvent>`.
std::shared_ptr<talcite::ui::LegendItem> lively(talcite::ui::Legend& legend, const char* section,
                                                talcite::ui::Code key, const char* text) {
    const auto made = tagged(legend, section, key, text);

    made->enabled(true);

    return made;
}

// Adds a field with no text and no action: the place stays so that the numbers stand where people
// look for them, like F6 in MC's viewer or fields 4-9 in its help.
void blank(talcite::ui::Legend& legend, talcite::ui::Code key) {
    (void)legend.add(talcite::ui::Key{key}, "")->enabled(false);
}

}
