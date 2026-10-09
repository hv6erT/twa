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

// **Jedna tabela czynności edytora.** Dawniej wiązania stały w trzech miejscach — pasek F1–F10,
// menu z podpowiedziami wpisanymi ręką (`"C-u"`, `"M-r"`) i uchwyty klawiszy na kartce każdego
// okna oraz w dawnym editor.cpp (dziś `draft.cpp`) — i nic nie pilnowało, żeby podpowiedź mówiła
// o klawiszu, który naprawdę działa. Teraz z tej tabeli budują się menu (w jej porządku), pasek i uchwyt klawiszy,
// a podpowiedź to `spelled` z samego klawisza.
//
// Czynność to nazwa (`Deed`), nie funkcja: menu, pasek i klawisz mówią tę samą nazwę, a robi ją
// jedno miejsce (`did`). Klawisze paska obsługuje pasek (`Legend` wiąże je sam), resztę — jeden
// uchwyt na wierzchu ekranu (`struck`). Trzy klawisze należą do edytora talcite (Ctrl+Ins,
// Shift+Del, Shift+Ins — `inborn`): w tabeli są dla pozycji menu i jej podpowiedzi, a uchwyt ich
// nie bierze, bo zrobiłby to samo drugi raz.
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

// Poza tabelą menu, bo w menu mcedita ich nie ma: F9 przełącza sam pasek menu.
constexpr Stroke pull{nullptr, "pull", Key{Code::f9}, "pull", Deed::pull};

[[nodiscard]] char32_t folded(char32_t one) {
    return one < 0x80 ? static_cast<char32_t>(std::tolower(static_cast<int>(one))) : one;
}


}

std::span<const Stroke> strokes() { return table; }

// Podpowiedź jak w mcedicie: `C-` Ctrl, `M-` Alt, `S-` Shift, potem litera małą albo nazwa
// klawisza — `C-u`, `M-r`, `S-F7`, `F2`, `C-Ins`, `S-Del`.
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

// Jedno miejsce, które czynność robi. Czynności na treści idą na kartkę bieżącego okna; czynności
// ekranu — do `EditScreen`.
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

// **Menu edytora** — jak w mcedicie: każda pozycja to drugie wejście do czynności, która ma
// klawisz (podpowiedź go nosi). `File` (otwarcie, zapis, wyjście), `Edit` (cofanie, blok, schowek),
// `Search` (szukanie, zamiana, skok), `Window` (okna). Pozycje okien **nie mają klawiszy**, tak
// jak w MC, gdzie `WindowMove` i reszta stoją w mapie zakomentowane — dochodzi się do nich z menu.
// Tytuły z `Lang` pod `editmenu`, pozycje pod `editfile`, `editedit`, `editsearch`, `editwindow`.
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

// Pasek klawiszy edytora — napisy MC z `Lang`, w porządku klawiszy. Blok jak w mcedit: F3 zaczyna
// i kończy (`Editor::block`), F5 wstawia blok przy kursorze, F6 przenosi, F8 usuwa — czynność bez
// bloku nic nie robi, jak w mcedit. F7 i F4 otwierają okno szukania i zamiany, F1 to pomoc, F9 pasek
// menu, F10 kończy ekran.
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

// Klawisz spoza paska: z tabeli, o ile nie należy do talcite. Pasek bierze swoje klawisze sam.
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
