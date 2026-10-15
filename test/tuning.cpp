#include "twa/setting.hpp"

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/root.hpp"
#include "talcite/view.hpp"
#include "twa/event.hpp"
#include "twa/settings.hpp"

#include "proving.hpp"
#include "stage.hpp"

using talcite::View;
using twa::ui::Setting;
using twa::ui::SettingEvent;

namespace {

// A root that counts notifications: the event goes up the tree and the window (here the root)
// catches it without knowing the node, just as the options form does.
struct Sheet : talcite::ui::Root {
    std::vector<const talcite::ui::Handler*> heard;
    twa::ui::Hooks hooks;

    // Records the sender of every `SettingEvent` that reaches the root.
    Sheet() {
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

    same(one->value(), false);
    same(one->plain(), false);
    ought(!one->differs());
    same(one->label(), std::string{"Show hidden"});
    same(one->road().size(), std::size_t{2});

    settings.set("share", "port", 7000);

    const auto port = std::make_shared<Setting<int>>(settings, "Port", std::vector<std::string>{"share", "port"});

    same(port->value(), 7000);
    same(port->plain(), 9418);
    ought(port->differs());
}

TRIAL("Setting: a path shorter than a section and a key is a programmer's mistake") {
    twa::Settings settings;

    threw((void)Setting<bool>(settings, "x", std::vector<std::string>{"panel"}));
    threw((void)Setting<bool>(settings, "x", std::vector<std::string>{}));

    // A list of words only for a string, a range only for a number.
    Setting<bool> flag{settings, "x", std::vector<std::string>{"panel", "hidden"}};

    threw(flag.options({"a", "b"}));
    threw(flag.range(0, 1));

    Setting<std::string> text{settings, "x", std::vector<std::string>{"keys", "tmdb"}};

    threw(text.range(0, 1));

    // Only a string without a list can be concealed: a flag and a choice have nothing to hide.
    threw(flag.concealed(true));

    Setting<std::string> choice{settings, "x", std::vector<std::string>{"panel", "sort"}};

    choice.options({"name", "size"});

    threw(choice.concealed(true));
}

// --- Row -----------------------------------------------------------------------------------------

// The label, the control, and an asterisk that appears only when the value differs from the
// built-in one; `fallback` gives the built-in value (empty when the value is the built-in one), and
// the window's hint line shows it.
TRIAL("Setting: the row shows an asterisk only when the value differs") {
    twa::Settings settings;

    Sheet top;

    const auto one = std::make_shared<Setting<bool>>(settings, "Show hidden", std::vector<std::string>{"panel", "hidden"});

    top.children().add(one);

    std::string shown = read(top.render({{0, 0}, {60, 1}}), 0);

    ought(shown.find("Show hidden") != std::string::npos);
    ought(shown.find("[ ]") != std::string::npos);
    ought(shown.find('*') == std::string::npos);
    same(one->fallback(), std::string{});

    one->value(true);

    shown = read(top.render({{0, 0}, {60, 1}}), 0);

    ought(shown.find("[x]") != std::string::npos);
    ought(shown.find('*') != std::string::npos);
    same(one->fallback(), std::string{"off"});

    one->value(false);

    shown = read(top.render({{0, 0}, {60, 1}}), 0);

    ought(shown.find('*') == std::string::npos);
    same(one->fallback(), std::string{});
}

TRIAL("Setting: a string with a list of words is a choice, without the list a field") {
    twa::Settings settings;

    Sheet top;

    const auto sort = std::make_shared<Setting<std::string>>(settings, "Sort by", std::vector<std::string>{"panel", "sort"});

    sort->options({"name", "size", "written"});

    top.children().add(sort);

    same(sort->value(), std::string{"name"});

    sort->value("size");

    same(sort->value(), std::string{"size"});
    ought(sort->differs());

    const std::string shown = read(top.render({{0, 0}, {60, 1}}), 0);

    ought(shown.find("size") != std::string::npos);
    ought(shown.find('*') != std::string::npos);
    same(sort->fallback(), std::string{"name"});

    // A word outside the list does not go in; the choice keeps what it had.
    sort->value("nonsense");

    same(sort->value(), std::string{"size"});

    Sheet other;

    const auto key = std::make_shared<Setting<std::string>>(settings, "Key", std::vector<std::string>{"keys", "tmdb"});

    other.children().add(key);
    (void)other.render({{0, 0}, {60, 1}});

    key->focus();
    typed(other, "abc");

    same(key->value(), std::string{"abc"});
    ought(key->differs());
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

    same(colors->fallback(), std::string{"Auto"});
    ought(shown.find('*') != std::string::npos);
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

    same(one->value(), true);
    same(top.heard.size(), std::size_t{1});
    ought(top.heard.front() == one.get());

    one->value(true);

    // The same value set from the program notifies too: the window must know that someone set it.
    same(top.heard.size(), std::size_t{2});

    Sheet other;

    const auto port = std::make_shared<Setting<int>>(settings, "Port", std::vector<std::string>{"share", "port"});

    other.children().add(port);
    (void)other.render({{0, 0}, {60, 1}});

    port->focus();
    pressed(other, talcite::ui::Code::end);
    typed(other, "1");

    same(port->value(), 94181);
    same(other.heard.size(), std::size_t{1});

    // A key that changes nothing does not notify.
    pressed(other, talcite::ui::Code::left);

    same(other.heard.size(), std::size_t{1});
}

TRIAL("Setting: a number keeps to its range, and a letter does not enter the field") {
    twa::Settings settings;

    Sheet top;

    const auto port = std::make_shared<Setting<int>>(settings, "Port", std::vector<std::string>{"share", "port"});

    port->range(1, 65535);

    top.children().add(port);
    (void)top.render({{0, 0}, {60, 1}});

    port->value(70000);

    same(port->value(), 65535);

    port->focus();
    pressed(top, talcite::ui::Code::end);
    typed(top, "x9");

    same(port->value(), 65535);

    const std::string shown = read(top.render({{0, 0}, {60, 1}}), 0);

    ought(shown.find("655359") != std::string::npos);
    same(port->fallback(), std::string{"9418"});
}

// --- Word list -----------------------------------------------------------------------------------

// A word list is a field with comma-separated words, as on an item card: spaces mean nothing and
// empty words drop out. The list of values is a vocabulary, not a choice: the field stays a field,
// and a word outside the vocabulary does not come out of `value()`; without a vocabulary anything
// passes. The built-in value in the built-in column (`fallback`) is comma-separated too.
TRIAL("Setting: a word list is a comma-separated field, and the vocabulary rejects unknown words") {
    twa::Settings settings;

    Sheet top;

    using Words = std::vector<std::string>;

    const auto columns = std::make_shared<Setting<Words>>(settings, "Columns", std::vector<std::string>{"panel", "columns"});

    top.children().add(columns);

    std::string shown = read(top.render({{0, 0}, {80, 1}}), 0);

    ought(shown.find("name, size, written") != std::string::npos);
    ought(shown.find('*') == std::string::npos);
    same(columns->fallback(), std::string{});
    same(columns->value(), (Words{"name", "size", "written"}));

    columns->value(Words{"name", "title"});

    shown = read(top.render({{0, 0}, {80, 1}}), 0);

    ought(shown.find("name, title ") != std::string::npos);
    ought(shown.find('*') != std::string::npos);
    same(columns->fallback(), std::string{"name, size, written"});
    ought(columns->differs());

    // From the keyboard: spaces and empty words do not count; without a vocabulary a foreign word
    // passes.
    columns->focus();
    pressed(top, talcite::ui::Code::end);
    typed(top, " ,  year,,");

    same(columns->value(), (Words{"name", "title", "year"}));

    typed(top, ", sise");

    same(columns->value(), (Words{"name", "title", "year", "sise"}));

    // With a vocabulary the typo drops out, the rest stays, and the field still shows what was typed.
    columns->options({"name", "size", "written", "title", "year"});

    same(columns->value(), (Words{"name", "title", "year"}));

    shown = read(top.render({{0, 0}, {80, 1}}), 0);

    ought(shown.find("sise") == std::string::npos || shown.find("name, title, year") != std::string::npos);

    // Saving: the vector goes into the store; Ctrl+D goes back to the built-in value.
    columns->apply(settings);

    same(settings.get<Words>("panel", "columns"), (Words{"name", "title", "year"}));

    columns->focus();
    pressed(top, U'd', talcite::ui::Mods{.ctrl = true});

    same(columns->value(), (Words{"name", "size", "written"}));
    ought(!columns->differs());

    columns->apply(settings);

    ought(!settings.changed("panel", "columns"));

    // A range on a list is a programmer's mistake.
    threw(columns->range(0, 1));
}

// --- Restoring and saving ------------------------------------------------------------------------

TRIAL("Setting: Ctrl+D restores the built-in value, apply writes into the store") {
    twa::Settings settings;

    Sheet top;

    const auto one = std::make_shared<Setting<bool>>(settings, "Show hidden", std::vector<std::string>{"panel", "hidden"});

    top.children().add(one);
    (void)top.render({{0, 0}, {60, 1}});

    one->value(true);

    ought(!settings.changed("panel", "hidden"));

    one->apply(settings);

    ought(settings.changed("panel", "hidden"));
    same(settings.get<bool>("panel", "hidden"), true);

    one->focus();
    pressed(top, U'd', talcite::ui::Mods{.ctrl = true});

    same(one->value(), false);
    ought(!one->differs());
    same(top.heard.size(), std::size_t{2});

    // Restoring happens in the draft: the store keeps the saved value until apply().
    same(settings.get<bool>("panel", "hidden"), true);

    one->apply(settings);

    ought(!settings.changed("panel", "hidden"));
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

    same(skin->value(), std::string{"later"});
    ought(read(top.render({{0, 0}, {60, 1}}), 0).find("later") != std::string::npos);
    same(top.heard.size(), std::size_t{1});

    skin->value("default");
    skin->value("nonsense");

    same(skin->value(), std::string{"default"});

    // The list that arrives afterwards keeps the value chosen now.
    skin->value("later");
    skin->options({"default", "later", "other"}, {"Default", "Later", "Other"});

    same(skin->value(), std::string{"later"});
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

    View shown = top.render({{0, 0}, {60, 1}});

    ought(!anywhere(shown, "abc123"));
    ought(anywhere(shown, "••••••"));

    key->focus();
    typed(top, "x");

    same(key->value(), std::string{"abc123x"});

    shown = top.render({{0, 0}, {60, 1}});

    ought(!anywhere(shown, "abc123"));
    ought(anywhere(shown, "•••••••"));

    twa::Settings into;

    key->apply(into);

    same(into.get<std::string>("keys", "tmdb"), std::string{"abc123x"});

    // Restoring the built-in value does not lift the concealment.
    key->restore();
    key->value("nowy");

    ought(!anywhere(top.render({{0, 0}, {60, 1}}), "nowy"));
}
