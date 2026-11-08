#include "twa/shortcuts.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/keybar.hpp"
#include "talcite/keybaritem.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menubar.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/modals.hpp"
#include "twa/event.hpp"
#include "twa/editscreen.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "twa/panel.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"
#include "twa/viewscreen.hpp"

#include "tal/testing.hpp"
#include "sights.hpp"
#include "stage.hpp"
#include "strokes.hpp"

namespace {

namespace stdfs = std::filesystem;

using twa::ui::Act;
using twa::ui::Shortcuts;
using talcite::ui::Code;
using talcite::ui::Key;
using talcite::ui::Mods;

constexpr Mods ctrl{.ctrl = true};

// Settings that hold only the built-in values and never touch the disk.
twa::Settings blank() { return twa::Settings{stdfs::path{}}; }

// The keys of the panel screen with one value of the settings changed.
Shortcuts with(const char* name, const char* value) {
    twa::Settings settings = blank();

    settings.set("shortcuts", "panels", name, std::string{value});

    return Shortcuts::read(settings);
}

// A folder with one file, for the screen trials.
stdfs::path room() {
    const stdfs::path made = nooked("twa-skroty");

    std::ofstream{made / "plik.txt"} << "abc";

    return made;
}

}

// The built-in keys have to work in every shipped language: each action has a key, "auto" finds
// the shortcut of the language, and no two actions want the same key.
TRIAL("Shortcuts: the built-in keys read in every language and clash nowhere") {
    const stdfs::path root = stdfs::path{__FILE__}.parent_path().parent_path();

    std::error_code why;

    int seen = 0;

    for (const auto& file : stdfs::directory_iterator{root / "lang", why}) {
        if (file.path().extension() != ".json") continue;

        const std::string code = talcite::fs::to_string(file.path().stem());

        // English is in place already, and a bundled copy would take it away again.
        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        talcite::Loop loop;

        SAME(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        const Shortcuts keys = Shortcuts::built();

        for (const Act act : Shortcuts::acts())
            if (keys.chords(act).empty())
                ::tal::testing::fell(__FILE__, __LINE__, code + ": " + std::string{Shortcuts::name(act)} + " has no key");

        for (const Shortcuts::Clash& one : keys.clashes())
            ::tal::testing::fell(__FILE__, __LINE__,
                                 code + ": " + std::string{Shortcuts::name(one.lost)} + " loses " + Shortcuts::written(one.chord) +
                                     " to " + std::string{Shortcuts::name(one.kept)});

        // The editor and the viewer have actions reached only from the menu, so only clashes count.
        if (!twa::ui::Keys<twa::ui::Deed>::built().clashes().empty())
            ::tal::testing::fell(__FILE__, __LINE__, code + ": the editor's keys clash");

        if (!twa::ui::Keys<twa::ui::Sight>::built().clashes().empty())
            ::tal::testing::fell(__FILE__, __LINE__, code + ": the viewer's keys clash");

        ++seen;
    }

    OUGHT(seen >= 2);

    talcite::Loop loop;

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// The written form: alternatives after a comma and a space, the two steps of a chord after a space.
// What cannot be read in full is refused whole, and an empty text is an action without keys.
TRIAL("Shortcuts: the written form reads alternatives and chords and refuses the rest") {
    const std::optional<std::vector<twa::ui::Chord>> two = Shortcuts::parsed("Ins, Ctrl+T");

    OUGHT(two.has_value() && two->size() == 2);
    OUGHT(two.has_value() && two->size() == 2 && (*two)[0].first == Key{Code::insert} && !(*two)[0].then.has_value());
    OUGHT(two.has_value() && two->size() == 2 && talcite::ui::alike((*two)[1].first, Key{U't', ctrl}));

    const std::optional<std::vector<twa::ui::Chord>> chord = Shortcuts::parsed("Ctrl+X X");

    OUGHT(chord.has_value() && chord->size() == 1 && (*chord)[0].then.has_value());
    SAME(chord.has_value() && !chord->empty() ? Shortcuts::written(chord->front()) : std::string{}, std::string{"Ctrl+X X"});

    OUGHT(Shortcuts::parsed("").has_value() && Shortcuts::parsed("")->empty());

    for (const char* wrong : {"Ctrl+", "F5, ", "Ctrl+X X Y", "Ctrl+X  X", "Nonsense", ", F5"})
        OUGHT(!Shortcuts::parsed(wrong).has_value());
}

// A value in the settings replaces the built-in keys of its action; a value that cannot be read
// keeps the built-in ones, so a typo costs nothing; "auto" is the shortcut of the language.
TRIAL("Shortcuts: a setting changes the keys, an unreadable one keeps the built-in, auto speaks the language") {
    twa::Settings settings = blank();

    settings.set("shortcuts", "panels", "menu", std::string{});
    settings.set("shortcuts", "panels", "copy", std::string{"F2, Ctrl+K"});
    settings.set("shortcuts", "panels", "move", std::string{"Ctrl+"});

    const Shortcuts keys = Shortcuts::read(settings);

    OUGHT(keys.chords(Act::menu).empty());
    SAME(keys.listed(Act::copy), std::string{"F2, Ctrl+K"});
    SAME(keys.shown(Act::copy), std::string{"F2"});
    SAME(keys.listed(Act::move), std::string{"F6"});
    SAME(keys.listed(Act::card), std::string{"Alt+C"});
    OUGHT(keys.struck(Key{U'k', ctrl}) == std::optional<Act>{Act::copy});
    OUGHT(keys.barred(2) == std::optional<Act>{Act::copy});
    OUGHT(!keys.barred(5).has_value());
    OUGHT(keys.clashes().empty());
}

// Of two actions that want the same key the one earlier in the settings keeps it, and the clash is
// recorded for the options to show. A single key that is also a prefix clashes too: the screen
// could not tell whether to act or to wait.
TRIAL("Shortcuts: of two actions with one key the earlier keeps it, and the clash is recorded") {
    const Shortcuts same_key = with("rescan", "F5, Ctrl+R");

    SAME(same_key.listed(Act::copy), std::string{"F5"});
    SAME(same_key.listed(Act::rescan), std::string{"Ctrl+R"});
    OUGHT(same_key.clashes().size() == 1 && same_key.clashes()[0].kept == Act::copy &&
          same_key.clashes()[0].lost == Act::rescan);

    const Shortcuts prefix = with("hidden", "Ctrl+X, Alt+.");

    SAME(prefix.listed(Act::hidden), std::string{"Alt+."});
    OUGHT(prefix.clashes().size() == 1 && prefix.clashes()[0].kept == Act::cut);
}

// Each screen keeps the keys its list or its text walks with: they begin no shortcut, so a value
// with one is refused and the action keeps its built-in keys, as with a typo. Shift counts where
// the screen takes the key with Shift too. Their written forms read back as they stand.
TRIAL("Shortcuts: a screen's own keys begin no shortcut, and a value with one keeps the built-in keys") {
    for (const char* own : {"Up", "Down", "PgUp", "PgDn", "Home", "End", "Shift+Up", "Shift+PgDn", "Shift+End", "Tab", "Up Q", "F12, Home"})
        if (Shortcuts::readable(Act::all, own)) ::tal::testing::fell(__FILE__, __LINE__, std::string{"panels take "} + own);

    for (const char* free : {"Ctrl+X Up", "Shift+Tab", "Esc", "Backspace", "Left", "Right", "Enter", "Ctrl+Up", "Alt+Home", "Space"})
        if (!Shortcuts::readable(Act::all, free)) ::tal::testing::fell(__FILE__, __LINE__, std::string{"panels refuse "} + free);

    SAME(Shortcuts::fixed_in("F12, Up, Shift+End, Ctrl+X Home"), (std::vector<std::string>{"Up", "Shift+End"}));
    OUGHT(Shortcuts::fixed_in("Upp").empty());
    OUGHT(Shortcuts::fixed(Key{Code::pagedown}));
    OUGHT(!Shortcuts::fixed(Key{Code::pagedown, ctrl}));

    const Shortcuts built = Shortcuts::built();

    SAME(with("all", "F12, Up").listed(Act::all), built.listed(Act::all));
    SAME(with("quick", "Up Q").listed(Act::quick), built.listed(Act::quick));
    OUGHT(!with("quick", "Up Q").prefix(Key{Code::up}));

    using Sights = twa::ui::Keys<twa::ui::Sight>;
    using Deeds = twa::ui::Keys<twa::ui::Deed>;

    OUGHT(!Sights::readable(twa::ui::Sight::quit, "Home"));
    OUGHT(!Sights::readable(twa::ui::Sight::quit, "Shift+Down"));
    OUGHT(Sights::readable(twa::ui::Sight::quit, "Tab"));
    OUGHT(Sights::readable(twa::ui::Sight::quit, "Left"));

    OUGHT(!twa::ui::Twigs::readable(twa::ui::Twig::rescan, "Enter"));
    OUGHT(!twa::ui::Twigs::readable(twa::ui::Twig::rescan, "Shift+Left"));
    OUGHT(!twa::ui::Twigs::readable(twa::ui::Twig::rescan, "Tab"));
    OUGHT(twa::ui::Twigs::readable(twa::ui::Twig::rescan, "Ctrl+Up"));

    // The editor's own are what its text takes: letters without Ctrl and Alt, Enter, Backspace and
    // the moving keys with any modifiers, and Delete but with Shift.
    for (const char* own : {"x", "Shift+X", "Space", "Enter", "Ctrl+Enter", "Backspace", "Up", "Ctrl+Up", "Alt+Home", "Shift+End",
                            "Ctrl+Shift+Left", "Del", "Ctrl+Del", "Alt+Del"})
        if (Deeds::readable(twa::ui::Deed::save, own)) ::tal::testing::fell(__FILE__, __LINE__, std::string{"the editor takes "} + own);

    for (const char* free : {"Shift+Del", "Ctrl+X Up", "Tab", "Esc", "Ins", "Ctrl+U", "Alt+R", "Ctrl+Space", "F12"})
        if (!Deeds::readable(twa::ui::Deed::save, free)) ::tal::testing::fell(__FILE__, __LINE__, std::string{"the editor refuses "} + free);

    SAME(Deeds::fixed_in("F12, x, Ctrl+Home"), (std::vector<std::string>{talcite::ui::to_string(Key{U'x'}), "Ctrl+Home"}));
    OUGHT(Shortcuts::readable(Act::all, "Ctrl+Up"));

    const auto read_back = [](std::span<const std::string_view> written) {
        for (const std::string_view one : written) {
            const std::optional<Key> key = Key::from_string(one);

            if (!key.has_value() || talcite::ui::to_string(*key) != one)
                ::tal::testing::fell(__FILE__, __LINE__, "a fixed key does not read back: " + std::string{one});
        }
    };

    read_back(twa::ui::board(Act{}).fixed);
    read_back(twa::ui::board(twa::ui::Sight{}).fixed);
    read_back(twa::ui::board(twa::ui::Twig{}).fixed);
}

// The second key of a chord counts with Ctrl still held, as fingers stay on it; other keys after
// the prefix do nothing.
TRIAL("Shortcuts: after a prefix the key counts with or without Ctrl") {
    const Shortcuts keys = Shortcuts::built();

    OUGHT(keys.prefix(Key{U'x', ctrl}));
    OUGHT(!keys.prefix(Key{U'c', ctrl}));
    OUGHT(keys.struck(Key{U'c', ctrl}) == std::optional<Act>{Act::clip});
    OUGHT(keys.after(Key{U'x', ctrl}, Key{U'q'}) == std::optional<Act>{Act::quick});
    OUGHT(keys.after(Key{U'x', ctrl}, Key{U'q', ctrl}) == std::optional<Act>{Act::quick});
    OUGHT(keys.after(Key{U'x', ctrl}, Key{U'v'}) == std::optional<Act>{Act::paste});
    OUGHT(!keys.after(Key{U'x', ctrl}, Key{U'z'}).has_value());
    OUGHT(!keys.after(Key{U'c', ctrl}, Key{U'q'}).has_value());
}

// The key bar, the menu hints, help and the key handling follow the settings together: copy moved
// to F2 and Ctrl+K stands at 2 on the bar, the field 5 stays empty in its place, the File menu says
// F2, help lists both keys, and Ctrl+K asks where to copy.
TRIAL("Screen: the key bar, the menus, help and the keys follow the settings") {
    twa::Settings settings;

    settings.set("shortcuts", "panels", "menu", std::string{});
    settings.set("shortcuts", "panels", "copy", std::string{"F2, Ctrl+K"});

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = room();

    one.visit(one.left(), where);
    OUGHT(awaited(loop, [&one, where] { return one.left()->where() == where && !one.left()->entries().empty() && !one.left()->shelving(); }));

    (void)one.render({{0, 0}, {80, 24}});

    const auto& items = one.keybar()->items();

    OUGHT(items.size() == 10);

    if (items.size() != 10) return;

    SAME(items[1]->text(), std::string{"Copy"});
    SAME(items[4]->text(), std::string{});
    OUGHT(!items[4]->enabled());

    const talcite::ui::Menu& file = *one.menubar()->menus()[1];
    const auto* copy = dynamic_cast<const talcite::ui::MenuItem*>(file.children()[5].get());

    OUGHT(copy != nullptr && copy->text() == "Copy" && copy->hint() == "F2");

    OUGHT(pressed(one, Code::f1));
    OUGHT(dynamic_cast<twa::ui::Help*>(one.modals()->current()) != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {100, 50}}), "F2, Ctrl+K"));

    one.modals()->close();

    one.left()->table()->which(1);

    OUGHT(pressed(one, U'k', ctrl));
    OUGHT(one.modals()->current() != nullptr);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "Copy file \"plik.txt\" to:"));
}

// A prefix of the user's own: the key waits, the hint line shows it, and its chord works; the old
// chord of the action does nothing any more.
TRIAL("Screen: a prefix from the settings waits, and its chord works") {
    twa::Settings settings;

    settings.set("shortcuts", "panels", "quick", std::string{"Ctrl+B Q"});

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = room();

    one.visit(one.left(), where);
    OUGHT(awaited(loop, [&one, where] { return one.left()->where() == where && !one.left()->entries().empty() && !one.left()->shelving(); }));

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'q'));
    OUGHT(one.look(1) == twa::ui::Look::listing);

    OUGHT(pressed(one, U'b', ctrl));
    OUGHT(one.prefixed());
    SAME(one.hint()->text(), std::string{"Ctrl+B…"});

    OUGHT(pressed(one, U'q'));
    OUGHT(!one.prefixed());
    OUGHT(one.look(1) == twa::ui::Look::quick);
}

// The walking keys stay the panel's even when the settings give them away: Down given to Mark all
// still moves the cursor and marks nothing, the action answers to its built-in key, and Up as the
// beginning of a chord does not wait for a second key.
TRIAL("Screen: a walking key in the settings still walks, and the action keeps its built-in key") {
    twa::Settings settings;

    settings.set("shortcuts", "panels", "all", std::string{"Down"});
    settings.set("shortcuts", "panels", "quick", std::string{"Up Q"});

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = room();

    std::ofstream{where / "drugi.txt"} << "abc";

    one.visit(one.left(), where);
    OUGHT(awaited(loop, [&one, where] { return one.left()->where() == where && one.left()->entries().size() >= 2 && !one.left()->shelving(); }));

    (void)one.render({{0, 0}, {80, 24}});

    const std::optional<std::size_t> before = one.left()->table()->which();

    OUGHT(pressed(one, Code::down));
    OUGHT(one.left()->table()->which() != before);
    OUGHT(one.left()->marked().empty());

    OUGHT(pressed(one, Code::up));
    OUGHT(!one.prefixed());
    SAME(one.left()->table()->which(), before);

    const std::vector<Key> all = one.shortcuts().keys(Act::all);

    OUGHT(!all.empty());

    if (all.empty()) return;

    talcite::ui::KeyEvent marking{all.front()};

    (void)one.dispatch(marking);

    OUGHT(!one.left()->marked().empty());
}

// The keys are read again on demand (`rekeyed`), as after OK in the options: the bar and the keys
// change at once.
TRIAL("Screen: reading the keys again changes the bar and the keys at once") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    SAME(one.keybar()->items()[9]->text(), std::string{"Quit"});

    settings.set("shortcuts", "panels", "quit", std::string{"Ctrl+Q"});
    settings.set("shortcuts", "panels", "rescan", std::string{"F10"});

    one.rekeyed();

    SAME(one.keybar()->items()[9]->text(), std::string{"Rescan"});

    int ended = 0;

    const talcite::ui::Hook heard_quit = one.on<twa::ui::QuitEvent>([&ended](twa::ui::QuitEvent&) {
        ++ended;

        return true;
    });

    OUGHT(pressed(one, U'q', ctrl));
    SAME(ended, 1);
}

// The editor follows its keys in the settings like the panels: help moved from F1 to Alt+H leaves
// the field 1 empty and opens under the new key, and the menu hints spell the keys as mcedit does.
TRIAL("Editor: the keys, the key bar and the menu hints follow the settings") {
    twa::Settings settings;

    settings.set("shortcuts", "editor", "help", std::string{"Alt+H"});
    settings.set("shortcuts", "editor", "save", std::string{"Ctrl+S, F2"});

    twa::ui::EditScreen one{settings, pocketed()};

    (void)one.render({{0, 0}, {80, 24}});

    const auto& items = one.keybar()->items();

    OUGHT(items.size() == 10);

    if (items.size() != 10) return;

    SAME(items[0]->text(), std::string{});
    SAME(items[1]->text(), std::string{"Save"});

    const auto* save = dynamic_cast<const talcite::ui::MenuItem*>(one.menubar()->menus()[0]->children()[1].get());

    OUGHT(save != nullptr && save->hint() == "C-s");

    (void)pressed(one, Code::f1);
    OUGHT(one.modals()->current() == nullptr);

    OUGHT(pressed(one, U'h', Mods{.alt = true}));
    OUGHT(dynamic_cast<twa::ui::Help*>(one.modals()->current()) != nullptr);
}

// A chord of two steps in the editor: the first key waits before the document sees it, and the
// second does the action.
TRIAL("Editor: a chord from the settings waits, and its second key does the action") {
    twa::Settings settings;

    settings.set("shortcuts", "editor", "help", std::string{"Ctrl+X H"});

    twa::ui::EditScreen one{settings, pocketed()};

    (void)one.render({{0, 0}, {80, 24}});

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(one.modals()->current() == nullptr);
    OUGHT(pressed(one, U'h'));
    OUGHT(dynamic_cast<twa::ui::Help*>(one.modals()->current()) != nullptr);
}

// The viewer follows its keys too: Quit moved to Ctrl+Q leaves F3 and F10 empty on the text bar,
// MC's dead labels stay where no working action stands, and Ctrl+Q leaves.
TRIAL("Viewer: the keys and the key bar follow the settings") {
    twa::Settings settings;

    settings.set("shortcuts", "viewer", "quit", std::string{"Ctrl+Q"});

    twa::ui::ViewScreen one;

    one.settings(settings);

    int done = 0;

    const talcite::ui::Hook heard_done = one.on<twa::ui::DoneEvent>([&done](twa::ui::DoneEvent&) {
        ++done;

        return true;
    });

    one.show("tekst", talcite::bytes("abc"));

    (void)one.render({{0, 0}, {80, 24}});

    const auto& items = one.keybar()->items();

    OUGHT(items.size() == 10);

    if (items.size() != 10) return;

    SAME(items[0]->text(), std::string{"Help"});
    SAME(items[1]->text(), std::string{"UnWrap"});
    SAME(items[2]->text(), std::string{});
    SAME(items[9]->text(), std::string{});

    OUGHT(pressed(one, U'q', ctrl));
    SAME(done, 1);
}
