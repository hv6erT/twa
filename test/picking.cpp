#include "picker.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/listitem.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/snapshot.hpp"
#include "twa/event.hpp"
#include "twa/setting.hpp"
#include "twa/settings.hpp"

#include "proving.hpp"
#include "stage.hpp"

using talcite::Snapshot;

using Words = std::vector<std::string>;

namespace {

// A page with one list of columns under their names, standing in a window on the modal stack, as on
// the options page; the root counts the notifications of the setting.
struct Sheet : talcite::ui::Root {
    twa::Settings settings;
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<talcite::ui::Form> page = std::make_shared<talcite::ui::Form>("Page");
    std::shared_ptr<twa::ui::Setting<Words>> columns;
    int heard = 0;
    twa::ui::Hooks hooks;

    // The columns of the panel with English names, the window open and drawn once at 80×24.
    Sheet() {
        columns = std::make_shared<twa::ui::Setting<Words>>(settings, "Columns  ", Words{"panel", "columns"});
        columns->options({"name", "size", "written", "title", "year"}, {"Name", "Size", "Modify time", "Title", "Year"});

        page->body()->children().add(columns);

        children().add(modals);
        (void)render({{0, 0}, {80, 24}});

        modals->open(page);
        (void)render({{0, 0}, {80, 24}});

        hooks.push_back(on<twa::ui::SettingEvent>([this](twa::ui::SettingEvent&) {
            ++heard;

            return true;
        }));
    }

    // The window of the list, when it is the top of the stack.
    [[nodiscard]] twa::ui::Picker* picker() const { return dynamic_cast<twa::ui::Picker*>(modals->current()); }

    // Focus on the list and Enter, as a person opens the window; the window drawn once.
    twa::ui::Picker* opened() {
        columns->focus();

        (void)pressed(*this, talcite::ui::Code::enter);
        (void)render({{0, 0}, {80, 24}});

        return picker();
    }
};

// The rows of the window, in their order on the screen.
std::vector<std::string> rows(const twa::ui::Picker& one) {
    std::vector<std::string> made;

    for (const twa::ui::Pick& pick : one.picks()) made.push_back((pick.on ? "+" : "-") + pick.value);

    return made;
}

// The node of the given class under `under`, depth first, or null.
template <typename T>
T* found(talcite::ui::Node& under) {
    if (auto* one = dynamic_cast<T*>(&under)) return one;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (T* deeper = found<T>(*under.children()[at]); deeper != nullptr) return deeper;

    return nullptr;
}

// The list items under `under`, in order.
void listed(talcite::ui::Node& under, std::vector<talcite::ui::ListItem*>& into) {
    if (auto* one = dynamic_cast<talcite::ui::ListItem*>(&under)) into.push_back(one);

    for (std::size_t at = 0; at < under.children().many(); ++at) listed(*under.children()[at], into);
}

}

// The row shows the names, not the words of the file, and the default in the hint is told the same
// way; a word the dictionary does not know is dropped. The row is as wide as a choice: the names
// that fit, then the count of the rest, never a name cut in the middle while the first one fits.
TRIAL("Picker: the row of a list with names shows the names that fit and the count of the rest") {
    Sheet sheet;

    ought(anywhere(sheet.render({{0, 0}, {80, 24}}), "Name, Size +1"));
    ought(!anywhere(sheet.render({{0, 0}, {80, 24}}), "written"));

    sheet.columns->value(Words{"title", "sise", "name"});

    same(sheet.columns->value(), (Words{"title", "name"}));
    ought(anywhere(sheet.render({{0, 0}, {80, 24}}), "Title, Name"));
    same(sheet.columns->fallback(), std::string{"Name, Size, Modify time"});

    sheet.columns->value(Words{"title", "name", "size", "written", "year"});

    ought(anywhere(sheet.render({{0, 0}, {80, 24}}), "Title, Name, Size +2"));
    ought(!anywhere(sheet.render({{0, 0}, {80, 24}}), "…"));

    auto* chooser = found<twa::ui::Chooser>(*sheet.columns);

    ought(chooser != nullptr);

    // A first name too long for the room is cut, the count of the rest kept.
    if (chooser != nullptr) {
        same(chooser->shown(20), std::string{"Title, Name, Size +2"});
        same(chooser->shown(8), std::string{"Title +4"});
        same(chooser->shown(7), std::string{"Tit… +4"});
        same(chooser->shown(3), std::string{" +4"});
        same(chooser->shown(2), std::string{" \u2026"});
        same(chooser->shown(0), std::string{});
    }
}

// Enter on the row opens the window above the page with every name: the chosen ones first in their
// order, then the rest. Space switches the current one, Ctrl+Down and Ctrl+Up move it, and Enter
// confirms: the setting takes the names that are on in the order of the window, notifies once and
// gets the focus back.
TRIAL("Picker: Space switches, Ctrl+arrows move, Enter keeps the order of what is on") {
    Sheet sheet;

    twa::ui::Picker* window = sheet.opened();

    ought(window != nullptr);

    if (window == nullptr) return;

    same(rows(*window), (Words{"+name", "+size", "+written", "-title", "-year"}));

    const Snapshot shown = sheet.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "[x] Modify time"));
    ought(anywhere(shown, "[ ] Title"));
    ought(anywhere(shown, "Columns"));

    // Size off, then name down below written, then title on and up above the year's place.
    (void)pressed(sheet, talcite::ui::Code::down);
    (void)pressed(sheet, U' ');
    (void)pressed(sheet, talcite::ui::Code::up);
    (void)pressed(sheet, talcite::ui::Code::down, talcite::ui::Mods{.ctrl = true});
    (void)pressed(sheet, talcite::ui::Code::down, talcite::ui::Mods{.ctrl = true});

    same(rows(*window), (Words{"-size", "+written", "+name", "-title", "-year"}));

    (void)pressed(sheet, talcite::ui::Code::down);
    (void)pressed(sheet, U' ');
    (void)pressed(sheet, talcite::ui::Code::up, talcite::ui::Mods{.ctrl = true});
    (void)pressed(sheet, talcite::ui::Code::up, talcite::ui::Mods{.ctrl = true});
    (void)pressed(sheet, talcite::ui::Code::up, talcite::ui::Mods{.ctrl = true});
    (void)pressed(sheet, talcite::ui::Code::up, talcite::ui::Mods{.ctrl = true});

    // At the top the name stays where it is.
    same(rows(*window), (Words{"+title", "-size", "+written", "+name", "-year"}));
    same(sheet.heard, 0);

    (void)pressed(sheet, talcite::ui::Code::enter);

    ought(sheet.picker() == nullptr);
    same(sheet.columns->value(), (Words{"title", "written", "name"}));
    same(sheet.heard, 1);
    ought(sheet.columns->differs());
    ought(anywhere(sheet.render({{0, 0}, {80, 24}}), "Title, Modify time +1"));

    auto* chooser = found<twa::ui::Chooser>(*sheet.columns);

    ought(chooser != nullptr && chooser->focused());

    // OK in the window: the window opens again with the new order.
    window = sheet.opened();

    ought(window != nullptr);

    if (window != nullptr) same(rows(*window), (Words{"+title", "+written", "+name", "-size", "-year"}));
}

// Esc and Cancel close the window and leave the setting as it was, without a notification.
TRIAL("Picker: Esc and Cancel change nothing") {
    Sheet sheet;

    ought(sheet.opened() != nullptr);

    (void)pressed(sheet, U' ');
    (void)pressed(sheet, talcite::ui::Code::escape);

    ought(sheet.picker() == nullptr);
    same(sheet.columns->value(), (Words{"name", "size", "written"}));

    ought(sheet.opened() != nullptr);

    (void)pressed(sheet, U' ');

    // The letter of Cancel, as on every form.
    (void)pressed(sheet, U'c');

    ought(sheet.picker() == nullptr);
    same(sheet.columns->value(), (Words{"name", "size", "written"}));
    same(sheet.heard, 0);
}

// A click on a name switches it, as Space does; the second click of a double click switches it
// back.
TRIAL("Picker: a click switches the name under it") {
    Sheet sheet;

    twa::ui::Picker* window = sheet.opened();

    ought(window != nullptr);

    if (window == nullptr) return;

    std::vector<talcite::ui::ListItem*> items;

    listed(*window, items);

    same(items.size(), std::size_t{5});

    const std::optional<talcite::ui::Area> there = items[3]->screen_area();

    ought(there.has_value());

    if (!there.has_value()) return;

    talcite::ui::ClickEvent click{there->at, talcite::ui::Mouse::left};

    ought(sheet.dispatch(click));

    same(rows(*window), (Words{"+name", "+size", "+written", "+title", "-year"}));
    ought(items[3]->focused());

    talcite::ui::DoubleClickEvent twice{there->at, talcite::ui::Mouse::left};

    ought(sheet.dispatch(twice));

    same(rows(*window), (Words{"+name", "+size", "+written", "-title", "-year"}));

    // The row of the setting opens the window with a click too.
    (void)pressed(sheet, talcite::ui::Code::escape);

    auto* chooser = found<twa::ui::Chooser>(*sheet.columns);

    ought(chooser != nullptr);

    if (chooser == nullptr) return;

    (void)sheet.render({{0, 0}, {80, 24}});

    const std::optional<talcite::ui::Area> row = chooser->screen_area();

    ought(row.has_value());

    if (!row.has_value()) return;

    talcite::ui::ClickEvent open{row->at, talcite::ui::Mouse::left};

    ought(sheet.dispatch(open));
    ought(sheet.picker() != nullptr);
}

// A list without a dictionary, such as the files sharing never takes, opens its window open: under
// the words stands a field, and Enter in it adds the typed word, on, at the end, and stays there
// for the next one; a word the list has turns on where it stands. Space turns a word off, and OK
// keeps the words that are on: a word turned off is gone.
TRIAL("Picker: a list without a dictionary opens open, and a typed word joins it") {
    Sheet sheet;

    const auto blocked = std::make_shared<twa::ui::Setting<Words>>(sheet.settings, "Blocked", Words{"share", "blocked"});

    sheet.page->body()->children().add(blocked);
    (void)sheet.render({{0, 0}, {80, 24}});

    const Words before = blocked->value();

    ought(before.size() > 2);
    ought(found<twa::ui::Chooser>(*blocked) != nullptr);

    blocked->focus();
    (void)pressed(sheet, talcite::ui::Code::enter);
    (void)sheet.render({{0, 0}, {80, 24}});

    twa::ui::Picker* window = sheet.picker();

    ought(window != nullptr);

    if (window == nullptr) return;

    same(window->picks().size(), before.size());

    // The first word off, on the list.
    (void)pressed(sheet, U' ');

    auto* field = found<talcite::ui::Field>(*window);

    ought(field != nullptr);

    if (field == nullptr) return;

    field->focus();
    typed(sheet, "  *.iso ");
    (void)pressed(sheet, talcite::ui::Code::enter);

    ought(sheet.picker() == window);
    ought(field->focused());
    same(field->text(), std::string{});
    same(window->picks().back().value, std::string{"*.iso"});
    ought(window->picks().back().on);

    // A word the list has turns on again where it stands, and adds nothing; words apart by commas
    // come in one by one; spaces alone add nothing and do not confirm the window.
    typed(sheet, before.front());
    (void)pressed(sheet, talcite::ui::Code::enter);

    same(window->picks().size(), before.size() + 1);
    ought(window->picks().front().on);

    typed(sheet, "*.img, *.nrg,");
    (void)pressed(sheet, talcite::ui::Code::enter);

    same(window->picks().size(), before.size() + 3);
    same(window->picks().back().value, std::string{"*.nrg"});

    typed(sheet, "   ");
    (void)pressed(sheet, talcite::ui::Code::enter);

    ought(sheet.picker() == window);
    same(field->text(), std::string{});
    same(window->picks().size(), before.size() + 3);

    // The second word off, by the window's own switch.
    window->toggled(1);

    // Enter in the empty field confirms the window.
    field->focus();
    (void)pressed(sheet, talcite::ui::Code::enter);

    ought(sheet.picker() == nullptr);

    Words wanted = before;

    wanted.erase(wanted.begin() + 1);
    wanted.push_back("*.iso");
    wanted.push_back("*.img");
    wanted.push_back("*.nrg");

    same(blocked->value(), wanted);
    ought(blocked->differs());
}
