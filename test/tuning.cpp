#include "twa/setting.hpp"

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/root.hpp"
#include "talcite/snapshot.hpp"
#include "twa/event.hpp"
#include "twa/settings.hpp"
#include "twa/skins.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

using talcite::Snapshot;
using twa::ui::Setting;
using twa::ui::SettingEvent;

namespace {

// A root that counts notifications: the event goes up the tree and the window (here the root)
// catches it without knowing the node, just as the options form does. It wears the built-in skin of
// twa, whose glyphs the row draws, on a terminal without Unicode.
struct Sheet : talcite::ui::Root {
    std::vector<const talcite::ui::Handler*> heard;
    twa::ui::Hooks hooks;

    // Records the sender of every `SettingEvent` that reaches the root.
    Sheet() {
        skin(twa::skins::plain());

        hooks.push_back(on<SettingEvent>([this](SettingEvent& what) {
            heard.push_back(what.target());

            return true;
        }));
    }
};

}

// --- Value and built-in value --------------------------------------------------------------------

TRIAL("Setting: it is born with the current value and knows the built-in one") {
    twa::Settings settings;

    const auto one = std::make_shared<Setting<bool>>(settings, "Show hidden", std::vector<std::string>{"panel", "hidden"});

    SAME(one->value(), false);
    SAME(one->plain(), false);
    OUGHT(!one->differs());
    SAME(one->label(), std::string{"Show hidden"});
    SAME(one->road().size(), std::size_t{2});

    settings.set("share", "port", 7000);

    const auto port = std::make_shared<Setting<int>>(settings, "Port", std::vector<std::string>{"share", "port"});

    SAME(port->value(), 7000);
    SAME(port->plain(), 0);
    OUGHT(port->differs());
}

TRIAL("Setting: a path shorter than a section and a key is a programmer's mistake") {
    twa::Settings settings;

    THREW((void)Setting<bool>(settings, "x", std::vector<std::string>{"panel"}));
    THREW((void)Setting<bool>(settings, "x", std::vector<std::string>{}));

    // A list of words only for a string, a range only for a number.
    Setting<bool> flag{settings, "x", std::vector<std::string>{"panel", "hidden"}};

    THREW(flag.options({"a", "b"}));
    THREW(flag.range(0, 1));

    Setting<std::string> text{settings, "x", std::vector<std::string>{"keys", "tmdb"}};

    THREW(text.range(0, 1));

    // Only a string without a list can be concealed: a flag and a choice have nothing to hide.
    THREW(flag.concealed(true));

    Setting<std::string> choice{settings, "x", std::vector<std::string>{"panel", "sort"}};

    choice.options({"name", "size"});

    THREW(choice.concealed(true));
}

// --- Row -----------------------------------------------------------------------------------------

// The mark in the margin, the label and the control; the mark (a dot, an asterisk without Unicode)
// appears only when the value differs from the built-in one; `fallback` gives the built-in value
// (empty when the value is the built-in one), and the window's hint line shows it.
TRIAL("Setting: the row shows an asterisk only when the value differs") {
    twa::Settings settings;

    Sheet top;

    const auto one = std::make_shared<Setting<bool>>(settings, "Show hidden", std::vector<std::string>{"panel", "hidden"});

    top.children().add(one);

    std::string shown = read(top.render({{0, 0}, {60, 1}}), 0);

    OUGHT(shown.find("Show hidden") != std::string::npos);
    OUGHT(shown.find("[ ]") != std::string::npos);
    OUGHT(shown.find('*') == std::string::npos);
    SAME(one->fallback(), std::string{});

    one->value(true);

    shown = read(top.render({{0, 0}, {60, 1}}), 0);

    OUGHT(shown.find("[x]") != std::string::npos);
    OUGHT(shown.find('*') != std::string::npos);
    SAME(one->fallback(), std::string{"off"});

    one->value(false);

    shown = read(top.render({{0, 0}, {60, 1}}), 0);

    OUGHT(shown.find('*') == std::string::npos);
    SAME(one->fallback(), std::string{});
}

TRIAL("Setting: a string with a list of words is a choice, without the list a field") {
    twa::Settings settings;

    Sheet top;

    const auto sort = std::make_shared<Setting<std::string>>(settings, "Sort by", std::vector<std::string>{"panel", "sort"});

    sort->options({"name", "size", "written"});

    top.children().add(sort);

    SAME(sort->value(), std::string{"name"});

    sort->value("size");

    SAME(sort->value(), std::string{"size"});
    OUGHT(sort->differs());

    const std::string shown = read(top.render({{0, 0}, {60, 1}}), 0);

    OUGHT(shown.find("size") != std::string::npos);
    OUGHT(shown.find('*') != std::string::npos);
    SAME(sort->fallback(), std::string{"name"});

    // A word outside the list does not go in; the choice keeps what it had.
    sort->value("nonsense");

    SAME(sort->value(), std::string{"size"});

    Sheet other;

    const auto key = std::make_shared<Setting<std::string>>(settings, "Key", std::vector<std::string>{"keys", "tmdb"});

    other.children().add(key);
    (void)other.render({{0, 0}, {60, 1}});

    key->focus();
    typed(other, "abc");

    SAME(key->value(), std::string{"abc"});
    OUGHT(key->differs());
}

// The built-in value is shown by its label, as in the list: "Auto", not the raw "auto".
TRIAL("Setting: the built-in value is shown with its label from the list") {
    twa::Settings settings;

    Sheet top;

    const auto colors =
        std::make_shared<Setting<std::string>>(settings, "Colors", std::vector<std::string>{"appearance", "colors"});

    colors->options({"auto", "16"}, {"Auto", "16 colors"});

    top.children().add(colors);

    colors->value("16");

    const std::string shown = read(top.render({{0, 0}, {60, 1}}), 0);

    SAME(colors->fallback(), std::string{"Auto"});
    OUGHT(shown.find('*') != std::string::npos);
}

// --- Notifications -------------------------------------------------------------------------------

// `Tick` and `Select` report through `PickEvent`, while a field reports nothing at all; both ways
// must end in the same `SettingEvent`, caught higher in the tree, with the setting as the sender.
TRIAL("Setting: a change from the keyboard or from the program notifies with the sender") {
    twa::Settings settings;

    Sheet top;

    const auto one = std::make_shared<Setting<bool>>(settings, "Show hidden", std::vector<std::string>{"panel", "hidden"});

    top.children().add(one);
    (void)top.render({{0, 0}, {60, 1}});

    one->focus();
    typed(top, " ");

    SAME(one->value(), true);
    SAME(top.heard.size(), std::size_t{1});
    OUGHT(top.heard.front() == one.get());

    one->value(true);

    // The same value set from the program notifies too: the window must know that someone set it.
    SAME(top.heard.size(), std::size_t{2});

    Sheet other;

    const auto port = std::make_shared<Setting<int>>(settings, "Port", std::vector<std::string>{"share", "port"});

    other.children().add(port);
    (void)other.render({{0, 0}, {60, 1}});

    port->focus();
    pressed(other, talcite::ui::Code::end);
    typed(other, "1");

    SAME(port->value(), 1);
    SAME(other.heard.size(), std::size_t{1});

    // A key that changes nothing does not notify.
    pressed(other, talcite::ui::Code::left);

    SAME(other.heard.size(), std::size_t{1});
}

TRIAL("Setting: a number keeps to its range, and a letter does not enter the field") {
    twa::Settings settings;

    Sheet top;

    const auto port = std::make_shared<Setting<int>>(settings, "Port", std::vector<std::string>{"share", "port"});

    port->range(1, 65535);

    top.children().add(port);
    (void)top.render({{0, 0}, {60, 1}});

    port->value(70000);

    SAME(port->value(), 65535);

    port->focus();
    pressed(top, talcite::ui::Code::end);
    typed(top, "x9");

    SAME(port->value(), 65535);

    const std::string shown = read(top.render({{0, 0}, {60, 1}}), 0);

    OUGHT(shown.find("655359") != std::string::npos);
    SAME(port->fallback(), std::string{"0"});
}

// A range below zero lets a minus in front of the digits. A field that holds no number (empty, a
// minus alone, a minus out of place) gives the last number it held, so a value half typed never
// becomes zero.
TRIAL("Setting: a range below zero takes a minus, and half a number keeps the last value") {
    twa::Settings settings;

    Sheet top;

    const auto shift = std::make_shared<Setting<int>>(settings, "Shift", std::vector<std::string>{"panel", "guard"});

    shift->range(-500, 500);

    top.children().add(shift);
    (void)top.render({{0, 0}, {60, 1}});

    shift->value(7);

    shift->focus();
    pressed(top, talcite::ui::Code::end);
    pressed(top, talcite::ui::Code::backspace);

    SAME(shift->value(), 7);

    typed(top, "-");

    SAME(shift->value(), 7);

    typed(top, "120");

    SAME(shift->value(), -120);

    typed(top, "-");

    SAME(shift->value(), -120);
}

// --- Word list -----------------------------------------------------------------------------------

// A word list shows its words, as many as fit and the count of the rest, and is chosen in a window
// (picking.cpp). The list of values is a vocabulary, not a choice: a word outside it does not come
// out of `value()`; without a vocabulary anything passes. The built-in value (`fallback`) is
// comma-separated.
TRIAL("Setting: a word list shows the words that fit, and the vocabulary rejects unknown words") {
    twa::Settings settings;

    Sheet top;

    using Words = std::vector<std::string>;

    const auto columns = std::make_shared<Setting<Words>>(settings, "Columns", std::vector<std::string>{"panel", "columns"});

    top.children().add(columns);

    std::string shown = read(top.render({{0, 0}, {80, 1}}), 0);

    OUGHT(shown.find("name, size, written") != std::string::npos);
    OUGHT(shown.find('*') == std::string::npos);
    SAME(columns->fallback(), std::string{});
    SAME(columns->value(), (Words{"name", "size", "written"}));

    columns->value(Words{"name", "title", "year", "sise", "written", "size"});

    shown = read(top.render({{0, 0}, {80, 1}}), 0);

    OUGHT(shown.find("name, title, year +3") != std::string::npos);
    OUGHT(shown.find('*') != std::string::npos);
    SAME(columns->fallback(), std::string{"name, size, written"});
    OUGHT(columns->differs());

    // Without a vocabulary a foreign word passes; with one the typo drops out and the rest stays.
    SAME(columns->value().size(), std::size_t{6});

    columns->options({"name", "size", "written", "title", "year"});

    SAME(columns->value(), (Words{"name", "title", "year", "written", "size"}));

    // Saving: the vector goes into the store; Ctrl+D goes back to the built-in value.
    columns->apply(settings);

    SAME(settings.get<Words>("panel", "columns"), (Words{"name", "title", "year", "written", "size"}));

    columns->focus();
    pressed(top, U'd', talcite::ui::Mods{.ctrl = true});

    SAME(columns->value(), (Words{"name", "size", "written"}));
    OUGHT(!columns->differs());

    columns->apply(settings);

    OUGHT(!settings.changed("panel", "columns"));

    // A range on a list is a programmer's mistake.
    THREW(columns->range(0, 1));
}

// --- Grid ----------------------------------------------------------------------------------------

// Every row stands in the grid of the settings: the margin, the label in its column, the gap, and
// the control in its column. A label longer than its column wraps inside it, and the control stands
// by its first line, in the same place as beside a short label.
TRIAL("Setting: a long label wraps in its column, and the control keeps its place") {
    twa::Settings settings;

    Sheet top;

    const auto short_one = std::make_shared<Setting<bool>>(settings, "Hidden", std::vector<std::string>{"panel", "hidden"});
    const auto long_one = std::make_shared<Setting<bool>>(settings, "Executables first in every panel of the program",
                                                          std::vector<std::string>{"panel", "runnable"});

    top.children().add(short_one);

    const Snapshot first = top.render({{0, 0}, {60, 3}});

    top.children().clear();
    top.children().add(long_one);

    const Snapshot second = top.render({{0, 0}, {60, 3}});

    const int control = 1 + twa::ui::labels_wide + twa::ui::controls_gap;

    SAME(read(first, 0).find("Hidden"), std::size_t{1});
    SAME(read(first, 0).find("[ ]"), static_cast<std::size_t>(control));
    SAME(read(second, 0).find("[ ]"), static_cast<std::size_t>(control));
    OUGHT(read(second, 0).find("Executables first") == 1);
    OUGHT(!read(second, 1).empty());
    OUGHT(read(second, 1).find("[ ]") == std::string::npos);
}

// A number stands at the right edge of its field, as numbers stand, with one cell for the cursor;
// its unit follows the field in the form the value takes, and a zero that means no limit says so
// after it. The hint line gets the range with the unit (`scope`) and the built-in value with it.
TRIAL("Setting: a number stands at the right of its field, with its unit and what zero means") {
    twa::Settings settings;

    Sheet top;

    const auto largest = std::make_shared<Setting<int>>(settings, "Largest file", std::vector<std::string>{"share", "largest"});

    largest->range(0, 100000);
    largest->unit("gb");
    largest->zero("no limit");

    top.children().add(largest);

    const int control = 1 + twa::ui::labels_wide + twa::ui::controls_gap;

    std::string shown = read(top.render({{0, 0}, {60, 1}}), 0);

    SAME(shown.find("0  GB no limit"), static_cast<std::size_t>(control + twa::ui::numbers_wide - 2));
    SAME(largest->scope(), std::string{"from 0 to 100000 GB"});
    SAME(largest->fallback(), std::string{});

    largest->value(30);

    shown = read(top.render({{0, 0}, {60, 1}}), 0);

    OUGHT(shown.find("30  GB") != std::string::npos);
    OUGHT(shown.find("no limit") == std::string::npos);
    SAME(largest->fallback(), std::string{"0 GB"});

    // A unit with forms of its own takes the one its count wants.
    const auto days = std::make_shared<Setting<int>>(settings, "Keep in the trash", std::vector<std::string>{"shelf", "trash_days"});

    days->range(0, 3650);
    days->unit("days");
    days->value(1);

    top.children().clear();
    top.children().add(days);

    OUGHT(read(top.render({{0, 0}, {60, 1}}), 0).find("1  day") != std::string::npos);
    SAME(days->scope(), std::string{"from 0 to 3650 days"});

    // A unit or a zero on a setting that is no number is a programmer's mistake.
    Setting<bool> flag{settings, "x", std::vector<std::string>{"panel", "hidden"}};

    THREW(flag.unit("ms"));
    THREW(flag.zero("never"));
}

// A row rebuilt while an event runs, as Cancel rebuilds a choice that gets its stored value back:
// the root keeps the removed parts alive until the event ends, and the words that outlive the
// rebuild leave them first, so they join the new row.
TRIAL("Setting: a row rebuilt during an event keeps its unit and its label") {
    twa::Settings settings;

    Sheet top;

    const auto guard = std::make_shared<Setting<int>>(settings, "Ignore keys for", std::vector<std::string>{"panel", "guard"});

    guard->range(0, 5000);
    guard->unit("ms");

    top.children().add(guard);
    (void)top.render({{0, 0}, {60, 1}});

    int rebuilt = 0;

    twa::ui::Hooks hooks;

    hooks.push_back(top.on<talcite::ui::KeyEvent>([&guard, &rebuilt](talcite::ui::KeyEvent&) {
        guard->range(0, 4000);
        guard->range(0, 5000);
        ++rebuilt;

        return true;
    }));

    OUGHT(pressed(top, U'x'));
    SAME(rebuilt, 1);

    const std::string shown = read(top.render({{0, 0}, {60, 1}}), 0);

    OUGHT(shown.find("Ignore keys for") != std::string::npos);
    OUGHT(shown.find("750  ms") != std::string::npos);
}

// The label of the focused setting is lit, so the eye finds the row the hint line speaks of.
TRIAL("Setting: a lit label stands out, and goes back when the focus leaves") {
    twa::Settings settings;

    Sheet top;

    const auto one = std::make_shared<Setting<bool>>(settings, "Hidden", std::vector<std::string>{"panel", "hidden"});

    top.children().add(one);

    OUGHT(!top.render({{0, 0}, {60, 1}}).at({1, 0}).style.bold);

    one->lit(true);

    OUGHT(top.render({{0, 0}, {60, 1}}).at({1, 0}).style.bold);

    one->lit(false);

    OUGHT(!top.render({{0, 0}, {60, 1}}).at({1, 0}).style.bold);
}

// --- Restoring and saving ------------------------------------------------------------------------

TRIAL("Setting: Ctrl+D restores the built-in value, apply writes into the store") {
    twa::Settings settings;

    Sheet top;

    const auto one = std::make_shared<Setting<bool>>(settings, "Show hidden", std::vector<std::string>{"panel", "hidden"});

    top.children().add(one);
    (void)top.render({{0, 0}, {60, 1}});

    one->value(true);

    OUGHT(!settings.changed("panel", "hidden"));

    one->apply(settings);

    OUGHT(settings.changed("panel", "hidden"));
    SAME(settings.get<bool>("panel", "hidden"), true);

    one->focus();
    pressed(top, U'd', talcite::ui::Mods{.ctrl = true});

    SAME(one->value(), false);
    OUGHT(!one->differs());
    SAME(top.heard.size(), std::size_t{2});

    // Restoring happens in the draft: the store keeps the saved value until apply().
    SAME(settings.get<bool>("panel", "hidden"), true);

    one->apply(settings);

    OUGHT(!settings.changed("panel", "hidden"));
}

// The list of a choice may come after the value: a stored skin or language not yet on the list
// joins it on revert(), so the window shows what is set. From the program a word outside the list
// still does not go in.
TRIAL("Setting: revert takes a stored value missing from the list of a choice") {
    twa::Settings settings;

    Sheet top;

    const auto skin = std::make_shared<Setting<std::string>>(settings, "Skin", std::vector<std::string>{"appearance", "skin"});

    skin->options({"default"}, {"Default"});

    top.children().add(skin);
    (void)top.render({{0, 0}, {60, 1}});

    settings.set("appearance", "skin", "later");
    skin->revert(settings);

    SAME(skin->value(), std::string{"later"});
    OUGHT(read(top.render({{0, 0}, {60, 1}}), 0).find("later") != std::string::npos);
    SAME(top.heard.size(), std::size_t{1});

    skin->value("default");
    skin->value("nonsense");

    SAME(skin->value(), std::string{"default"});

    // The list that arrives afterwards keeps the value chosen now.
    skin->value("later");
    skin->options({"default", "later", "other"}, {"Default", "Later", "Other"});

    SAME(skin->value(), std::string{"later"});
}

// A key to a service is shown as dots, while the value and saving work as in any field. The
// built-in column shows the built-in value (empty here), not what was typed.
TRIAL("Setting: a concealed one shows dots, while the value stays plain for saving") {
    twa::Settings settings;

    settings.set("keys", "tmdb", "abc123");

    Sheet top;

    const auto key = std::make_shared<Setting<std::string>>(settings, "Key", std::vector<std::string>{"keys", "tmdb"});

    key->concealed(true);

    top.children().add(key);

    Snapshot shown = top.render({{0, 0}, {60, 1}});

    OUGHT(!anywhere(shown, "abc123"));
    OUGHT(anywhere(shown, "••••••"));

    key->focus();
    typed(top, "x");

    SAME(key->value(), std::string{"abc123x"});

    shown = top.render({{0, 0}, {60, 1}});

    OUGHT(!anywhere(shown, "abc123"));
    OUGHT(anywhere(shown, "•••••••"));

    twa::Settings into;

    key->apply(into);

    SAME(into.get<std::string>("keys", "tmdb"), std::string{"abc123x"});

    // Restoring the built-in value does not lift the concealment.
    key->restore();
    key->value("nowy");

    OUGHT(!anywhere(top.render({{0, 0}, {60, 1}}), "nowy"));
}
