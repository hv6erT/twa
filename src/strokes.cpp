#include "strokes.hpp"

#include <array>
#include <cctype>
#include <memory>
#include <optional>
#include <string_view>

#include "talcite/ascii.hpp"
#include "talcite/editor.hpp"
#include "talcite/encoding.hpp"
#include "talcite/keybar.hpp"
#include "talcite/keybaritem.hpp"
#include "talcite/menu.hpp"
#include "talcite/menubar.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/menuseparator.hpp"
#include "twa/lang.hpp"
#include "bars.hpp"
#include "hotkey.hpp"
#include "tips.hpp"

// One table of editor actions for the menus (in its order), and the keys of the actions from the
// settings (shortcuts.editor, read through `Keys`), from which come the key bar, the key handler
// and the menu hints, `spelled` from the key itself, so a hint always names the key that really
// works.
//
// An action is a name (`Deed`), not a function: the menu, the bar and the key say the same name,
// and one place does it (`did`). The bar handles the bar's keys (`KeyBar` binds them itself); the
// screen takes the rest that nobody below took (`struck`), so a key the text took never does an
// action as well, and a chord of two steps waits in `EditScreen::foresee` (`chorded`). The
// clipboard keys are ordinary actions too: the talcite editor binds no key to its methods (`copy`,
// `cut`, `paste`), so Ctrl+Ins, Shift+Del and Shift+Ins are only the defaults in the settings, and
// a key taken away there stops working. The plot and the cast in the card are editors outside this
// screen; `clipping` gives them the same clipboard keys, which can be none of the text's own.
namespace twa::ui {

namespace {

using talcite::ui::Code;
using talcite::ui::Key;

constexpr std::array<Stroke, 30> table{{
    {"file", "open", Deed::open},
    {"file", "save", Deed::save},
    {"file", nullptr, Deed::none},
    {"file", "quit", Deed::quit},

    {"edit", "undo", Deed::undo},
    {"edit", "redo", Deed::redo},
    {"edit", nullptr, Deed::none},
    {"edit", "mark", Deed::mark},
    {"edit", "copy", Deed::copy},
    {"edit", "move", Deed::move},
    {"edit", "delete", Deed::erase},
    {"edit", nullptr, Deed::none},
    {"edit", "clip", Deed::clip},
    {"edit", "cut", Deed::cut},
    {"edit", "paste", Deed::paste},

    {"search", "find", Deed::find},
    {"search", "again", Deed::again},
    {"search", "replace", Deed::replace},
    {"search", nullptr, Deed::none},
    {"search", "jump", Deed::jump},

    {"window", "move", Deed::drag},
    {"window", "resize", Deed::resize},
    {"window", "full", Deed::full},
    {"window", nullptr, Deed::none},
    {"window", "next", Deed::next},
    {"window", "previous", Deed::previous},
    {"window", "list", Deed::list},
    {"window", nullptr, Deed::none},
    {"window", "close", Deed::close},

    {nullptr, "help", Deed::help},
}};

// Lower-cases an ASCII letter for a hint; other characters stay as they are.
[[nodiscard]] char32_t folded(char32_t one) {
    return one < 0x80 ? static_cast<char32_t>(talcite::ascii::lowered(static_cast<char>(one))) : one;
}


}

// The editor's actions in the order of the settings, with the keys of their key-bar labels in the
// edit section of the language file; the order also decides clashes. F9 toggles the menu bar, which
// mcedit's menu does not list, so it is here and not in the table. What the text takes is the
// editor's own (`talcite::ui::Editor::handle`): letters without Ctrl and Alt, Enter, Backspace and
// the keys that move, with any modifiers, and Delete but with Shift, which is Cut.
Board<Deed> board(Deed) {
    static constexpr std::array<std::string_view, 4> own{{"Del", "Ctrl+Del", "Alt+Del", "Ctrl+Alt+Del"}};
    static constexpr std::array<Code, 10> loose{{Code::enter, Code::backspace, Code::left, Code::right, Code::up, Code::down,
                                                 Code::pageup, Code::pagedown, Code::home, Code::end}};

    static constexpr std::array<Bound<Deed>, 25> made{{
        {Deed::open, "open"},
        {Deed::save, "save"},
        {Deed::quit, "quit"},
        {Deed::undo, "undo"},
        {Deed::redo, "redo"},
        {Deed::mark, "mark"},
        {Deed::copy, "copy"},
        {Deed::move, "move"},
        {Deed::erase, "delete"},
        {Deed::clip, "clip"},
        {Deed::cut, "cut"},
        {Deed::paste, "paste"},
        {Deed::find, "find", nullptr, nullptr, "search"},
        {Deed::again, "again"},
        {Deed::replace, "replace"},
        {Deed::jump, "jump"},
        {Deed::drag, "drag"},
        {Deed::resize, "resize"},
        {Deed::full, "full"},
        {Deed::next, "next"},
        {Deed::previous, "previous"},
        {Deed::list, "list"},
        {Deed::close, "close"},
        {Deed::help, "help"},
        {Deed::pull, "pull"},
    }};

    return {"editor", made, own, "fixed_editor", true, loose};
}

// The whole table of editor actions.
std::span<const Stroke> strokes() { return table; }

// The keys of a chord the way mcedit writes hints: two steps with a space between, C-x q.
std::string spelled(const Chord& chord) {
    std::string made = spelled(chord.first);

    if (chord.then.has_value()) made += " " + spelled(*chord.then);

    return made;
}

// A hint as in mcedit: C- for Ctrl, M- for Alt, S- for Shift, then the letter in lower case or the
// key's name, such as C-u, M-r, S-F7, F2, C-Ins, S-Del.
std::string spelled(Key key) {
    std::string made;

    if (key.mods().ctrl) made += "C-";
    if (key.mods().alt) made += "M-";
    if (key.mods().shift && key.letter() == 0) made += "S-";

    if (key.letter() != 0) return made + talcite::utf8::encode(folded(key.letter()));

    const Code code = key.code();

    if (code >= Code::f1 && code <= Code::f20)
        return made + "F" + std::to_string(static_cast<int>(code) - static_cast<int>(Code::f1) + 1);

    if (code == Code::insert) return made + "Ins";
    if (code == Code::remove) return made + "Del";

    // Any other key under the name it has in the settings: C-Up, M-PgDn.
    return made + talcite::ui::to_string(Key{code});
}

namespace {

// Carries out an action. Actions on the text go to the current window's page; actions on the
// screen go to `EditScreen`.
void acted(EditScreen& one, Deed deed) {
    talcite::ui::Editor& page = *one.draft()->editor();

    switch (deed) {
        case Deed::none: return;
        case Deed::open: one.open(); return;
        case Deed::save: one.save(); return;
        case Deed::quit: one.leave(); return;
        case Deed::undo: page.undo(); return;
        case Deed::redo: page.redo(); return;
        case Deed::mark: page.block().mark(); return;
        case Deed::copy: (void)page.block().copy(); return;
        case Deed::move: (void)page.block().move(); return;
        case Deed::erase: (void)page.block().erase(); return;
        case Deed::clip: (void)page.copy(); return;
        case Deed::cut: (void)page.cut(); return;
        case Deed::paste: (void)page.paste(); return;
        case Deed::find: one.search(FindDialog::Mode::find); return;
        case Deed::again: one.repeat(); return;
        case Deed::replace: one.search(FindDialog::Mode::replace); return;
        case Deed::jump: one.jump(); return;
        case Deed::drag: one.move(); return;
        case Deed::resize: one.resize(); return;
        case Deed::full: one.fullscreen(); return;
        case Deed::next: one.next(); return;
        case Deed::previous: one.previous(); return;
        case Deed::list: one.list(); return;
        case Deed::close: one.close(); return;
        case Deed::help: one.open_help(); return;
        case Deed::pull:
            if (one.menubar()->current() == nullptr) one.menubar()->enter();
            else one.menubar()->leave();

            return;
    }
}

}

// The one place where an action happens, whichever way it came: a key, a chord, a field of the key
// bar or an item of the menu. The action is carried out (`acted`), and the status line of the
// window that has the focus then says for a while what was done and under which key (`tip_of`),
// every time, as on the panels. A switch says how it left things: Fullscreen, whether the window
// takes the whole screen.
void did(EditScreen& one, Deed deed) {
    acted(one, deed);

    if (deed == Deed::none || one.many() == 0 || !tipping(&one.settings())) return;

    const std::optional<bool> on = deed == Deed::full ? std::optional<bool>{one.full()} : std::nullopt;

    one.draft()->tip(tip_of(Keys<Deed>::read(one.settings()), deed, on));
}

// The editor's menu, as in mcedit: every item is a second way into an action that has a key (the
// hint shows it). File (opening, saving, quitting), Edit (undo, the block, the clipboard), Search
// (searching, replacing, jumping), Window (windows). The window items have no keys, as in Midnight
// Commander, whose key map lists WindowMove and the rest commented out; they are reached from the
// menu. The titles come from `Lang` under `editmenu.file` and its siblings, the items under
// the editfile, editedit, editsearch and editwindow sections. The hooks of the items come back for
// the screen to keep as long as the bar stands.
Hooks penned(EditScreen& one) {
    const Lang& said = Lang::instance();
    const Keys<Deed> keys = Keys<Deed>::read(one.settings());
    talcite::ui::Menubar& bar = *one.menubar();

    Hooks heard;

    std::shared_ptr<talcite::ui::Menu> menu;
    std::string_view titled;

    for (const Stroke& stroke : table) {
        if (stroke.menu == nullptr) continue;

        if (menu == nullptr || titled != stroke.menu) {
            titled = stroke.menu;
            menu = bar.add(said.get("editmenu", stroke.menu, "text"));

            const std::string& key = said.get("editmenu", stroke.menu, "key");

            hotkeyed(menu->keys(), key);
        }

        if (stroke.item == nullptr) {
            menu->children().add(std::make_shared<talcite::ui::MenuSeparator>());

            continue;
        }

        const std::string section = std::string{"edit"} + stroke.menu;

        const std::vector<Chord>& chords = keys.chords(stroke.deed);

        const std::shared_ptr<talcite::ui::MenuItem> made =
            itemed(said.get(section, stroke.item, "text"), said.get(section, stroke.item, "key"),
                   chords.empty() ? std::string{} : spelled(chords.front()));

        const Deed deed = stroke.deed;

        heard.push_back(made->on<talcite::ui::PickEvent>([&one, deed](talcite::ui::PickEvent&) {
            did(one, deed);

            return true;
        }));

        menu->children().add(made);
    }

    return heard;
}

// The editor's key bar: Midnight Commander's labels from `Lang`. Field N holds the action whose
// keys in the settings include FN, as on the panels' bar, and a field without one stays empty in
// its place. By default the block works as in mcedit: F3 starts and ends it (`Editor::block`), F5
// inserts the block at the cursor, F6 moves it, F8 deletes it; an action without a block does
// nothing, as in mcedit. F7 and F4 open the search and replace window, F1 is help, F9 the menu bar,
// F10 ends the screen. The menu bar answers its own key the same way. The hooks of the fields come
// back for the screen to keep as long as the bar stands.
Hooks labelled(EditScreen& one) {
    const Keys<Deed> keys = Keys<Deed>::read(one.settings());
    talcite::ui::KeyBar& bar = *one.keybar();

    bar.clear();

    Hooks heard;

    for (int number = 1; number <= 10; ++number) {
        const auto code = static_cast<Code>(static_cast<int>(Code::f1) + number - 1);
        const std::optional<Deed> deed = keys.barred(number);

        if (!deed.has_value()) {
            blank(bar, code);

            continue;
        }

        const std::string label{Keys<Deed>::label(*deed)};

        heard.push_back(lively(bar, "edit", code, label.c_str())->on<talcite::ui::PickEvent>([&one, done = *deed](talcite::ui::PickEvent&) {
            did(one, done);

            return true;
        }));
    }

    one.menubar()->keys().clear();
    one.menubar()->keys().add(keys.keys(Deed::pull));

    return heard;
}

// A key outside the bar: an action from the settings, unless the key belongs to the bar. The bar
// takes its own keys (a plain F1 to F10 that holds a field); taking them here as well would do the
// action twice. An open window lets no key through to here: its curtain swallows what it leaves.
bool struck(EditScreen& one, const Keys<Deed>& keys, const talcite::ui::KeyEvent& what) {
    const std::optional<Deed> deed = keys.struck(what.key());

    if (!deed.has_value()) return false;

    const talcite::ui::Key pressed = what.key();
    const int number = static_cast<int>(pressed.code()) - static_cast<int>(Code::f1) + 1;

    if (pressed == Key{pressed.code()} && keys.barred(number) == deed) return false;

    did(one, *deed);

    return true;
}

// A chord of two steps, before the focus sees the key: a key that starts one waits (`waiting`), and
// the next key belongs to the chord, not to the text, which would take a letter. The chord lasts
// one key: its second key does the action, any other key just abandons it. With a window open there
// is no chord: the window has its own keys. True when the key was the chord's.
bool chorded(EditScreen& one, const Keys<Deed>& keys, const talcite::ui::KeyEvent& what,
             std::optional<talcite::ui::Key>& waiting) {
    if (waiting.has_value()) {
        const talcite::ui::Key prefix = *waiting;

        waiting.reset();

        if (const std::optional<Deed> deed = keys.after(prefix, what.key())) did(one, *deed);

        return true;
    }

    if (one.modals()->current() != nullptr || !keys.prefix(what.key())) return false;

    waiting = what.key();

    return true;
}


// The clipboard keys from the settings (shortcuts.editor) on an editor outside the editor screen,
// such as the plot and the cast in the card: the same keys as on the screen, so a key changed in
// the options works the same way there. A two-step chord has no place here: the card waits for no
// second key. The key is taken even when there is nothing to copy or paste, as on the screen.
// Whoever holds the editor keeps the hook.
talcite::ui::Hook clipping(const std::shared_ptr<talcite::ui::Editor>& editor, const Keys<Deed>& keys) {
    const std::weak_ptr<talcite::ui::Editor> weak = editor;

    return editor->on<talcite::ui::KeyEvent>([weak, keys](talcite::ui::KeyEvent& what) {
        const std::optional<Deed> deed = keys.struck(what.key());
        const std::shared_ptr<talcite::ui::Editor> mine = weak.lock();

        if (!deed.has_value() || mine == nullptr) return false;

        switch (*deed) {
            case Deed::clip: (void)mine->copy(); return true;
            case Deed::cut: (void)mine->cut(); return true;
            case Deed::paste: (void)mine->paste(); return true;
            default: return false;
        }
    });
}

}
