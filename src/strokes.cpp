#include "strokes.hpp"

#include <array>
#include <cctype>
#include <memory>
#include <string_view>

#include "talcite/editor.hpp"
#include "talcite/encoding.hpp"
#include "talcite/legend.hpp"
#include "talcite/legenditem.hpp"
#include "talcite/menu.hpp"
#include "talcite/menubar.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/menuseparator.hpp"
#include "twa/lang.hpp"
#include "bars.hpp"

// One table of editor actions. From this table come the menus (in its order), the key bar and the
// key handler, and a menu hint is `spelled` from the key itself, so a hint always names the key
// that really works.
//
// An action is a name (`Deed`), not a function: the menu, the bar and the key say the same name,
// and one place does it (`did`). The bar handles the bar's keys (`Legend` binds them itself); one
// handler on top of the screen takes the rest (`struck`). Three keys belong to the talcite editor
// (Ctrl+Ins, Shift+Del, Shift+Ins, marked `inborn`): they are in the table for the menu item and
// its hint, but the handler does not take them, since it would do the same thing a second time.
namespace twa::ui {

namespace {

using talcite::ui::Code;
using talcite::ui::Key;
using talcite::ui::Mods;

constexpr std::array<Stroke, 30> table{{
    {"file", "open", std::nullopt, nullptr, Deed::open},
    {"file", "save", Key{Code::f2}, "save", Deed::save},
    {"file", nullptr, std::nullopt, nullptr, Deed::none},
    {"file", "quit", Key{Code::f10}, "quit", Deed::quit},

    {"edit", "undo", Key{U'u', Mods{.ctrl = true}}, nullptr, Deed::undo},
    {"edit", "redo", Key{U'r', Mods{.alt = true}}, nullptr, Deed::redo},
    {"edit", nullptr, std::nullopt, nullptr, Deed::none},
    {"edit", "mark", Key{Code::f3}, "mark", Deed::mark},
    {"edit", "copy", Key{Code::f5}, "copy", Deed::copy},
    {"edit", "move", Key{Code::f6}, "move", Deed::move},
    {"edit", "delete", Key{Code::f8}, "delete", Deed::erase},
    {"edit", nullptr, std::nullopt, nullptr, Deed::none},
    {"edit", "clip", Key{Code::insert, Mods{.ctrl = true}}, nullptr, Deed::clip, true},
    {"edit", "cut", Key{Code::remove, Mods{.shift = true}}, nullptr, Deed::cut, true},
    {"edit", "paste", Key{Code::insert, Mods{.shift = true}}, nullptr, Deed::paste, true},

    {"search", "find", Key{Code::f7}, "search", Deed::find},
    {"search", "again", Key{Code::f7, Mods{.shift = true}}, nullptr, Deed::again},
    {"search", "replace", Key{Code::f4}, "replace", Deed::replace},
    {"search", nullptr, std::nullopt, nullptr, Deed::none},
    {"search", "jump", Key{U'l', Mods{.alt = true}}, nullptr, Deed::jump},

    {"window", "move", std::nullopt, nullptr, Deed::drag},
    {"window", "resize", std::nullopt, nullptr, Deed::resize},
    {"window", "full", std::nullopt, nullptr, Deed::full},
    {"window", nullptr, std::nullopt, nullptr, Deed::none},
    {"window", "next", std::nullopt, nullptr, Deed::next},
    {"window", "previous", std::nullopt, nullptr, Deed::previous},
    {"window", "list", std::nullopt, nullptr, Deed::list},
    {"window", nullptr, std::nullopt, nullptr, Deed::none},
    {"window", "close", std::nullopt, nullptr, Deed::close},

    {nullptr, "help", Key{Code::f1}, "help", Deed::help},
}};

// Outside the menu table, because mcedit's menu does not have it: F9 toggles the menu bar itself.
constexpr Stroke pull{nullptr, "pull", Key{Code::f9}, "pull", Deed::pull};

// Lower-cases an ASCII letter for a hint; other characters stay as they are.
[[nodiscard]] char32_t folded(char32_t one) {
    return one < 0x80 ? static_cast<char32_t>(std::tolower(static_cast<int>(one))) : one;
}


}

// The whole table of editor actions.
std::span<const Stroke> strokes() { return table; }

// A hint as in mcedit: C- for Ctrl, M- for Alt, S- for Shift, then the letter in lower case or the
// key's name, such as C-u, M-r, S-F7, F2, C-Ins, S-Del.
std::string spelled(Key key) {
    std::string made;

    if (key.mods().ctrl) made += "C-";
    if (key.mods().alt) made += "M-";
    if (key.mods().shift && key.letter() == 0) made += "S-";

    if (key.letter() != 0) return made + talcite::utf8::encode(folded(key.letter()));

    const Code code = key.code();

    if (code >= Code::f1 && code <= Code::f12)
        return made + "F" + std::to_string(static_cast<int>(code) - static_cast<int>(Code::f1) + 1);

    if (code == Code::insert) return made + "Ins";
    if (code == Code::remove) return made + "Del";

    return made;
}

// The one place that carries out an action. Actions on the text go to the current window's page;
// actions on the screen go to `EditScreen`.
void did(EditScreen& one, Deed deed) {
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
        case Deed::find: one.search(SearchDialog::Mode::find); return;
        case Deed::again: one.repeat(); return;
        case Deed::replace: one.search(SearchDialog::Mode::replace); return;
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

// The editor's menu, as in mcedit: every item is a second way into an action that has a key (the
// hint shows it). File (opening, saving, quitting), Edit (undo, the block, the clipboard), Search
// (searching, replacing, jumping), Window (windows). The window items have no keys, as in Midnight
// Commander, whose key map lists WindowMove and the rest commented out; they are reached from the
// menu. The titles come from `Lang` under `editmenu.file` and its siblings, the items under
// the editfile, editedit, editsearch and editwindow sections.
void penned(EditScreen& one) {
    const Lang& said = Lang::instance();
    talcite::ui::Menubar& bar = *one.menubar();

    std::shared_ptr<talcite::ui::Menu> menu;
    std::string_view titled;

    for (const Stroke& stroke : table) {
        if (stroke.menu == nullptr) continue;

        if (menu == nullptr || titled != stroke.menu) {
            titled = stroke.menu;
            menu = bar.add(said.get("editmenu", stroke.menu, "text"));

            const std::string& key = said.get("editmenu", stroke.menu, "key");

            std::size_t at = 0;

            if (!key.empty()) menu->keys().add(Key{talcite::utf8::decode(key, at)});
        }

        if (stroke.item == nullptr) {
            menu->children().add(std::make_shared<talcite::ui::MenuSeparator>());

            continue;
        }

        const std::string section = std::string{"edit"} + stroke.menu;

        const std::shared_ptr<talcite::ui::MenuItem> made =
            itemed(said.get(section, stroke.item, "text"), said.get(section, stroke.item, "key"),
                   stroke.key ? spelled(*stroke.key) : std::string{});

        const Deed deed = stroke.deed;

        (void)made->on<talcite::ui::PickEvent>([&one, deed](talcite::ui::PickEvent&) {
            did(one, deed);

            return true;
        });

        menu->children().add(made);
    }
}

// The editor's key bar: Midnight Commander's labels from `Lang`, in key order. The block works as
// in mcedit: F3 starts and ends it (`Editor::block`), F5 inserts the block at the cursor, F6 moves
// it, F8 deletes it; an action without a block does nothing, as in mcedit. F7 and F4 open the
// search and replace window, F1 is help, F9 the menu bar, F10 ends the screen.
void legended(EditScreen& one) {
    talcite::ui::Legend& legend = *one.legend();

    legend.clear();

    for (Code code = Code::f1; code <= Code::f10; code = static_cast<Code>(static_cast<int>(code) + 1)) {
        const Stroke* found = code == Code::f9 ? &pull : nullptr;

        for (const Stroke& stroke : table)
            if (stroke.legend != nullptr && stroke.key == Key{code}) found = &stroke;

        if (found == nullptr) continue;

        const std::shared_ptr<talcite::ui::LegendItem> made = lively(legend, "edit", code, found->legend);
        const Deed deed = found->deed;

        (void)made->on<talcite::ui::PickEvent>([&one, deed](talcite::ui::PickEvent&) {
            did(one, deed);

            return true;
        });
    }
}

// A key outside the bar: from the table, unless it belongs to talcite. The bar takes its own keys.
bool struck(EditScreen& one, const talcite::ui::KeyEvent& what) {
    for (const Stroke& stroke : table) {
        if (!stroke.key || stroke.legend != nullptr || stroke.inborn || stroke.deed == Deed::none) continue;

        if (!talcite::ui::alike(*stroke.key, what.key())) continue;

        did(one, stroke.deed);

        return true;
    }

    return false;
}

}
