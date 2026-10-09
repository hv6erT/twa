#include "shelves.hpp"

#include <string>

#include "talcite/button.hpp"
#include "talcite/fs.hpp"
#include "talcite/row.hpp"
#include "talcite/span.hpp"
#include "twa/lang.hpp"
#include "libraries.hpp"

// **Strona bibliotek w oknie opcji — wykaz, nie pola.** Dwa wiersze na bibliotekę: korzeń w swoim,
// bo ścieżki są długie, a pod nim `Edit`, `Forget` i dziedzina z układem — przycisk obcięty przez
// ścieżkę byłby nie do użycia. Pod spodem `Add`. `Forget` zdejmuje wpis z **brudnopisu**, który
// OK dopiero zapisuje, a Cancel porzuca — jak każde inne ustawienie, bo strona jest `Knob`
// i okno idzie po niej tą samą pętlą, co po polach. Dawniej brudnopis i wiersze stały w oknie opcji
// jako trzy szczególne przypadki (`paged`, `apply`, `revert`).
//
// `Add` i `Edit` idą przez okno `Library settings`, a to ma tylko ekran. Strona mówi więc
// `ShelfEvent` z korzeniem (pusty — katalog czynnego panelu), a okno opcji, które go słucha,
// zapamiętuje korzeń i zamyka się jak po OK; ekran nakłada brudnopis i dopiero wtedy otwiera okno
// biblioteki. Strona, jak każdy `Knob`, magazynu nie trzyma — dostaje go na czas wołania.
namespace twa::ui {

Shelves::Shelves(const Settings& from) : draft_(libraries(from)), rows_(std::make_shared<talcite::ui::Column>()) {
    children().add(rows_);

    listed();
}

void Shelves::apply(Settings& into) const { set_libraries(into, draft_); }

void Shelves::revert(const Settings& from) {
    draft_ = libraries(from);

    listed();
}

// Wiersze od nowa, z brudnopisu.
void Shelves::listed() {
    const Lang& said = Lang::instance();

    rows_->children().clear();

    for (const shelf::Library& one : draft_) {
        const auto row = std::make_shared<talcite::ui::Row>(2);
        const auto edit = std::make_shared<talcite::ui::Button>(said.get("settings", "libraries", "edit"));
        const auto forget = std::make_shared<talcite::ui::Button>(said.get("settings", "libraries", "forget"));

        row->children().add(edit);
        row->children().add(forget);
        row->children().add(std::make_shared<talcite::ui::Span>(
            said.get("realm", std::string{shelf::name_of(one.realm)}) + " · " +
            said.get("layout", std::string{shelf::convention(one.layout).name})));

        rows_->children().add(std::make_shared<talcite::ui::Span>(talcite::fs::to_string(one.root)));
        rows_->children().add(row);

        (void)edit->on<talcite::ui::PickEvent>([this, root = one.root](talcite::ui::PickEvent&) {
            ShelfEvent asked{root};

            (void)trigger(asked);

            return true;
        });

        (void)forget->on<talcite::ui::PickEvent>([this, root = one.root](talcite::ui::PickEvent&) {
            std::erase_if(draft_, [&root](const shelf::Library& mine) { return mine.root == root; });

            listed();

            return true;
        });
    }

    if (draft_.empty()) rows_->children().add(std::make_shared<talcite::ui::Span>(said.get("settings", "none")));

    const auto add = std::make_shared<talcite::ui::Button>(said.get("settings", "libraries", "add"));

    (void)add->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        ShelfEvent asked{{}};

        (void)trigger(asked);

        return true;
    });

    // Przycisk w wierszu, jak przyciski wpisów: kolumna dałaby mu całą szerokość strony, a przycisk
    // ma być tak szeroki jak jego napis (U1).
    const auto adding = std::make_shared<talcite::ui::Row>();

    adding->children().add(add);

    rows_->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    rows_->children().add(adding);
}

}
