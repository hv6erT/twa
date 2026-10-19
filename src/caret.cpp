#include "caret.hpp"

#include <string>

// The shape of a cursor from the settings: `cursor` (block, underline, bar) and `blink` of a
// section, the terminal's under the panels or the editor's. A value outside the list means a block,
// the default, as elsewhere in the settings.
namespace twa::ui {

// The cursor of the section's settings.
talcite::ui::CaretShape caret_of(const Store& settings, const std::string& section) {
    const std::string form = settings.get<std::string>(section, "cursor");

    talcite::ui::CaretShape made;

    made.form = form == "underline" ? talcite::ui::Caret::underline
                : form == "bar"     ? talcite::ui::Caret::bar
                                    : talcite::ui::Caret::block;
    made.blink = settings.get<bool>(section, "blink");

    return made;
}

}
