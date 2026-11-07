#include "twa/strokedialog.hpp"

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/clock.hpp"
#include "talcite/event.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/snapshot.hpp"
#include "twa/lang.hpp"
#include "twa/preferences.hpp"
#include "twa/setting.hpp"
#include "twa/settings.hpp"
#include "twa/shortcuts.hpp"
#include "twa/skins.hpp"
#include "strokes.hpp"

#include "proving.hpp"
#include "stage.hpp"

// Recording a shortcut on the Shortcuts page: "[+]" after each field of keys, or Ctrl+K in it,
// opens a window that takes what is pressed. A key waits a moment for a second one (a chord), a
// second key or a gesture of the mouse ends at once; then Set or Replace come to life. A shortcut
// that another action has (or one that begins its chord) can only be replaced, which takes it away
// from there; one the action has already can be neither. Time is a manual clock.
namespace {

using talcite::Snapshot;
using twa::ui::Act;
using twa::ui::StrokeDialog;

// The options window on the given settings, over a root with a manual clock, the keys page shown.
struct Bench : talcite::ui::Root {
    // Opens the window on the settings and shows the page, drawn at 80×40.
    explicit Bench(twa::Settings& given, std::string_view page = "shortcuts.panels")
        : Root(time),
          window(std::make_shared<twa::ui::Preferences>(given, twa::ui::Offers{.skins = twa::skins::all().get(), .languages = twa::Lang::named().get()})) {
        skin(twa::skins::plain());
        unicode(true);
        children().add(modals);
        (void)render({{0, 0}, {80, 40}});
        modals->open(window);
        window->show(page);
        (void)render({{0, 0}, {80, 40}});
    }

    talcite::ManualClock time;
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::Preferences> window;
};

// The text setting at the path, anywhere under the node, or null.
twa::ui::Setting<std::string>* field(talcite::ui::Node& under, const std::vector<std::string>& road) {
    if (auto* mine = dynamic_cast<twa::ui::Setting<std::string>*>(&under); mine != nullptr && mine->road() == road) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (twa::ui::Setting<std::string>* found = field(*under.children()[at], road); found != nullptr) return found;

    return nullptr;
}

// The field of a panel action.
twa::ui::Setting<std::string>& panel_field(Bench& bench, std::string_view name) {
    twa::ui::Setting<std::string>* found = field(*bench.window, {"shortcuts", "panels", std::string{name}});

    ought(found != nullptr);

    return *found;
}

// A button by its text, anywhere under the node, or null.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// The recording window on top, or null.
template <typename Action>
StrokeDialog<Action>* recorder(Bench& bench) {
    return dynamic_cast<StrokeDialog<Action>*>(bench.modals->current());
}

// The window's button by its key in the language file.
talcite::ui::Button& pressable(Bench& bench, const char* key) {
    talcite::ui::Button* found = button(*bench.modals->current(), twa::Lang::instance().get("stroke", key, "text"));

    ought(found != nullptr);

    return *found;
}

// A key through the root, as from the keyboard, written as the settings write it.
void struck(Bench& bench, std::string_view written) {
    talcite::ui::KeyEvent one{*talcite::ui::Key::from_string(written)};

    (void)bench.dispatch(one);
}

// Ctrl+K in the field of the action: the recording window opens on it.
template <typename Action = Act>
StrokeDialog<Action>& opened(Bench& bench, twa::ui::Setting<std::string>& one) {
    one.focus();
    struck(bench, "Ctrl+K");
    (void)bench.render({{0, 0}, {80, 40}});

    ought(recorder<Action>(bench) != nullptr);

    return *recorder<Action>(bench);
}

// A press and a release of the button at the spot, with the modifiers; the root makes the clicks.
void clicked(Bench& bench, talcite::ui::Spot where, talcite::ui::Mouse which, talcite::ui::Mods mods = {}) {
    for (const talcite::ui::Press press : {talcite::ui::Press::down, talcite::ui::Press::up}) {
        talcite::ui::MouseEvent what{where, press, which, mods};

        (void)bench.dispatch(what);
    }
}

// The cell of the first appearance of the text on the screen.
std::optional<talcite::ui::Spot> spot_of(const Snapshot& shown, std::string_view said) {
    for (int y = 0; y < shown.size().high; ++y) {
        const std::string row = read(shown, y);
        const std::size_t at = row.find(said);

        if (at != std::string::npos) return talcite::ui::Spot{talcite::measured(row.substr(0, at)).wide, y};
    }

    return std::nullopt;
}

// The cell inside the frame of the recording window: on the word of waiting.
talcite::ui::Spot in_frame(Bench& bench) {
    const Snapshot shown = bench.render({{0, 0}, {80, 40}});
    const std::optional<talcite::ui::Spot> found = spot_of(shown, twa::Lang::instance().get("stroke", "waiting"));

    ought(found.has_value());

    return found.value_or(talcite::ui::Spot{});
}

// Lets the waiting for a second key pass.
void paused(Bench& bench) {
    bench.time.advance(twa::ui::stroke_pause);
    (void)bench.elapse();
}

}

// Every field of keys has the button after it; a click on it opens the window, as Ctrl+K does,
// and the hint line says so.
TRIAL("Options: [+] after a field of keys, or Ctrl+K in it, opens the recording window") {
    twa::Settings settings;

    Bench bench{settings};

    const Snapshot shown = bench.render({{0, 0}, {80, 40}});

    std::optional<talcite::ui::Spot> plus;

    for (int y = 0; y < shown.size().high && !plus; ++y) {
        const std::string row = read(shown, y);

        if (row.find("Copy") == std::string::npos || row.find("F5") == std::string::npos) continue;

        const std::size_t at = row.find("[+]");

        if (at != std::string::npos) plus = talcite::ui::Spot{talcite::measured(row.substr(0, at)).wide + 1, y};
    }

    ought(plus.has_value());

    if (plus) clicked(bench, *plus, talcite::ui::Mouse::left);

    ought(recorder<Act>(bench) != nullptr);
    ought(anywhere(bench.render({{0, 0}, {80, 40}}), twa::Lang::instance().get("stroke", "waiting")));

    bench.modals->close();

    twa::ui::Setting<std::string>& view = panel_field(bench, "view");

    view.focus();
    (void)bench.render({{0, 0}, {80, 40}});

    ought(anywhere(bench.render({{0, 0}, {80, 40}}), twa::Lang::instance().get("settings", "record")));

    (void)opened(bench, view);
}

// One key: the frame shows it at once, but Set comes to life only once the waiting for a second
// key is over; Set then adds it after what the field has.
TRIAL("Recording: a key alone is the shortcut after the pause, and Set adds it to the field") {
    twa::Settings settings;

    Bench bench{settings};

    twa::ui::Setting<std::string>& view = panel_field(bench, "view");
    StrokeDialog<Act>& window = opened(bench, view);

    talcite::ui::Button& set = pressable(bench, "set");

    ought(!set.enabled());

    struck(bench, "F12");

    same(window.recorded(), std::string{"F12"});
    ought(!set.enabled());
    ought(anywhere(bench.render({{0, 0}, {80, 40}}), "F12"));

    paused(bench);

    ought(set.enabled());
    ought(set.focused());

    struck(bench, "Enter");

    ought(recorder<Act>(bench) == nullptr);
    same(view.value(), std::string{"F3, F12"});
}

// A second key ends the chord at once; Esc, Tab and Enter are keys like any other while the frame
// listens. Record again starts anew; Cancel leaves the field alone.
TRIAL("Recording: a second key ends the chord at once, Esc and Tab are recorded, Cancel changes nothing") {
    twa::Settings settings;

    Bench bench{settings};

    twa::ui::Setting<std::string>& view = panel_field(bench, "view");
    StrokeDialog<Act>& window = opened(bench, view);

    // The letter of Cancel is a key like any other while the frame listens.
    const std::string cancelling = twa::Lang::instance().get("dialog", "cancel", "key");

    struck(bench, "Alt+" + cancelling);

    ought(recorder<Act>(bench) != nullptr);
    same(window.recorded(), "Alt+" + cancelling);

    talcite::ui::Button& again = pressable(bench, "again");

    paused(bench);
    again.focus();
    struck(bench, "Enter");

    struck(bench, "Esc");

    ought(recorder<Act>(bench) != nullptr);
    same(window.recorded(), std::string{"Esc"});

    struck(bench, "Tab");

    same(window.recorded(), std::string{"Esc Tab"});
    ought(pressable(bench, "set").enabled());

    again.focus();
    struck(bench, "Enter");

    same(window.recorded(), std::string{});
    ought(!pressable(bench, "set").enabled());

    struck(bench, "Ctrl+Y");
    struck(bench, "Z");

    same(window.recorded(), std::string{"Ctrl+Y Z"});

    talcite::ui::Button* cancel = button(window, twa::Lang::instance().get("dialog", "cancel", "text"));

    ought(cancel != nullptr);

    if (cancel != nullptr) {
        cancel->focus();
        struck(bench, "Enter");
    }

    ought(recorder<Act>(bench) == nullptr);
    same(view.value(), std::string{"F3"});
}

// A key the panels keep for themselves ends the recording at once, without the pause: no chord may
// begin with it. Set and Replace stay dim, the warning says why and Record again takes the focus.
// As the second key of a chord the same key is free.
TRIAL("Recording: a key the screen keeps ends at once and can be neither set nor replaced") {
    twa::Settings settings;

    Bench bench{settings};

    twa::ui::Setting<std::string>& all = panel_field(bench, "all");
    StrokeDialog<Act>& window = opened(bench, all);

    struck(bench, "Shift+Up");

    same(window.recorded(), std::string{"Shift+Up"});
    ought(!pressable(bench, "set").enabled());
    ought(!pressable(bench, "replace").enabled());
    ought(pressable(bench, "again").focused());
    ought(anywhere(bench.render({{0, 0}, {80, 40}}), "The panel's fixed keys cannot be shortcuts: Shift+Up"));

    // Ended already: the next key goes to the focused button, not into the frame.
    struck(bench, "Enter");

    same(window.recorded(), std::string{});

    struck(bench, "Ctrl+B");
    struck(bench, "Up");

    same(window.recorded(), std::string{"Ctrl+B Up"});
    ought(pressable(bench, "set").enabled());
    ought(!anywhere(bench.render({{0, 0}, {80, 40}}), "fixed keys"));

    struck(bench, "Enter");

    ought(recorder<Act>(bench) == nullptr);
    same(all.value(), std::string{"Ctrl+A, Ctrl+B Up"});
}

// A key of another action: Set stays dim, Replace lights up and the warning names who has it;
// Replace takes it from there and adds it here. One shortcut never belongs to two actions.
TRIAL("Recording: a taken key offers only Replace, which takes it from the other action") {
    twa::Settings settings;

    Bench bench{settings};

    twa::ui::Setting<std::string>& view = panel_field(bench, "view");
    twa::ui::Setting<std::string>& copy = panel_field(bench, "copy");

    (void)opened(bench, view);

    struck(bench, "F5");
    paused(bench);

    ought(!pressable(bench, "set").enabled());
    ought(pressable(bench, "replace").enabled());
    ought(pressable(bench, "replace").focused());
    ought(pressable(bench, "replace").primary() && !pressable(bench, "set").primary());
    ought(anywhere(bench.render({{0, 0}, {80, 40}}), "Copy (F5)"));

    struck(bench, "Enter");

    same(view.value(), std::string{"F3, F5"});
    same(copy.value(), std::string{});
}

// A key that begins other actions' chords collides with them all (the rule of the settings), and
// Replace takes those chords away; the other keys of those actions stay.
TRIAL("Recording: a key that begins chords replaces them, the rest of their keys stays") {
    twa::Settings settings;

    Bench bench{settings};

    twa::ui::Setting<std::string>& help = panel_field(bench, "help");
    twa::ui::Setting<std::string>& paste = panel_field(bench, "paste");
    twa::ui::Setting<std::string>& cut = panel_field(bench, "cut");

    (void)opened(bench, help);

    struck(bench, "Ctrl+X");
    paused(bench);

    ought(!pressable(bench, "set").enabled());
    ought(pressable(bench, "replace").enabled());

    struck(bench, "Enter");

    same(help.value(), std::string{"F1, Ctrl+X"});
    same(paste.value(), std::string{"Ctrl+V"});
    same(cut.value(), std::string{});
}

// What the action has already: nothing to set and nothing to replace.
TRIAL("Recording: a shortcut the action has already dims Set and Replace") {
    twa::Settings settings;

    Bench bench{settings};

    (void)opened(bench, panel_field(bench, "copy"));

    struck(bench, "F5");
    paused(bench);

    ought(!pressable(bench, "set").enabled());
    ought(!pressable(bench, "replace").enabled());
    ought(pressable(bench, "again").enabled());
}

// "auto" gives way to the language's key, which stays beside the new one.
TRIAL("Recording: a field with auto keeps the language's key beside the new one") {
    twa::Settings settings;

    Bench bench{settings};

    twa::ui::Setting<std::string>& card = panel_field(bench, "card");

    same(card.value(), std::string{"auto"});

    (void)opened(bench, card);

    struck(bench, "F12");
    paused(bench);
    struck(bench, "Enter");

    same(card.value(), std::string{"Alt+C, F12"});
}

// In the panels a gesture clicked in the frame ends the recording at once; a plain click is none.
// A double click turns the click it began with into a double click.
TRIAL("Recording: a gesture in the frame ends at once, a double click grows from its click") {
    twa::Settings settings;

    Bench bench{settings};

    twa::ui::Setting<std::string>& open = panel_field(bench, "open");
    twa::ui::Setting<std::string>& mark = panel_field(bench, "mark");
    StrokeDialog<Act>& window = opened(bench, open);

    const talcite::ui::Spot inside = in_frame(bench);

    clicked(bench, inside, talcite::ui::Mouse::left);

    same(window.recorded(), std::string{});

    clicked(bench, inside, talcite::ui::Mouse::right);

    same(window.recorded(), std::string{"RightClick"});
    ought(pressable(bench, "replace").enabled());

    struck(bench, "Enter");

    same(open.value(), std::string{"Enter, DoubleClick, RightClick"});
    same(mark.value(), std::string{"Ins, Ctrl+T, Ctrl+Click"});

    StrokeDialog<Act>& again = opened(bench, open);
    const talcite::ui::Spot frame = in_frame(bench);
    constexpr talcite::ui::Mods ctrl{.ctrl = true};

    clicked(bench, frame, talcite::ui::Mouse::left, ctrl);

    same(again.recorded(), std::string{"Ctrl+Click"});

    clicked(bench, frame, talcite::ui::Mouse::left, ctrl);

    same(again.recorded(), std::string{"Ctrl+DoubleClick"});
    ought(pressable(bench, "set").enabled());
}

// The editor's rows have no mouse: a click in the frame records nothing, and keys work.
TRIAL("Recording: in the editor the mouse records nothing") {
    twa::Settings settings;

    Bench bench{settings, "shortcuts.editor"};

    twa::ui::Setting<std::string>* save = field(*bench.window, {"shortcuts", "editor", "save"});

    ought(save != nullptr);

    if (save == nullptr) return;

    StrokeDialog<twa::ui::Deed>& window = opened<twa::ui::Deed>(bench, *save);

    clicked(bench, in_frame(bench), talcite::ui::Mouse::right);

    same(window.recorded(), std::string{});
    ought(!anywhere(bench.render({{0, 0}, {80, 40}}), twa::Lang::instance().get("stroke", "mouse").substr(0, 10)));

    struck(bench, "F12");

    same(window.recorded(), std::string{"F12"});
}
