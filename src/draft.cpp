#include "twa/draft.hpp"

#include <cstddef>
#include <string>
#include <utility>

#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

// Edytor jak F4 w MC: ten sam kształt, co podgląd, i stąd wspólna `Slate`. Rola treści
// `twa.editor`, zaznaczenia `twa.editor.select` — obie stoją w skórkach od przeniesienia z MC.
// Wiersz stanu bierze `twa.status`, który przyszedł z `[statusbar]` i dotąd czekał nieużywany.
Draft::Draft(talcite::Seam<talcite::Clipboard> clipboard)
    : Draft(std::make_shared<talcite::ui::Editor>(std::move(clipboard))) {}

Draft::Draft(std::shared_ptr<talcite::ui::Editor> editor) : Slate(editor), editor_(std::move(editor)) {
    status()->role("twa.status");
    editor_->role("twa.editor");

    // Esc przy bloku zdejmuje blok — i tylko wtedy; bez bloku Esc idzie dalej, jak dotąd. To
    // zachowanie samej treści. Klawisze czynności (Ctrl+U cofa, Alt+R ponawia — jak w mcedicie;
    // talcite ma `undo`/`redo`, ale nie wiąże ich z klawiszem, bo to wybór aplikacji) wiąże ekran
    // edytora z jednej tabeli (`strokes.cpp`).
    (void)on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() == talcite::ui::Code::escape && !editor_->block().empty()) {
            editor_->block().clear();

            return true;
        }

        return false;
    });
}

// Spełnienie po zapowiedzi: dokument w całości, bo edytor jest rezydentny — plik czyta pula, a tu
// wchodzą gotowe bajty. Dla innej ścieżki albo bez zapowiedzi nic (`expects`), jak w podglądzie.
// `hold` sam zaczyna dziennik od czysta, więc `dirty()` po wczytaniu jest fałszem i nie trzeba go prać.
void Draft::show(std::filesystem::path where, talcite::Bytes what) {
    if (!expects(where)) return;

    editor_->hold(std::move(what));

    content(editor_);
}

void Draft::emptied() { editor_->hold(talcite::Bytes{}); }

void Draft::entered() { editor_->focus(); }

// Nazwa idzie do lewej (z gwiazdką, gdy są zmiany), położenie do prawej — a ile miejsca między
// nimi, mówi przydzielona szerokość, którą kartka podaje z `paint`. Kolumna liczy się w kratkach,
// nie w bajtach, więc za tabulatorem skacze o osiem: dokładnie tak, jak to widać.
//
// To jest stan **wyliczany, nie pamiętany**: wiersz i kolumna zmieniają się przy każdym wciśniętym
// znaku, a pisanie nie przewija, więc na zdarzeniu przewijania nic by się nie odświeżyło.
std::string Draft::says(int wide) const {
    std::string left = title();

    if (awaiting()) return left + "   " + Lang::instance().get("preview", "loading");

    if (editor_->dirty()) left += " *";

    if (editor_->busy()) left += "   " + Lang::instance().get("edit", "saving");

    // Blok się rozciąga: słowo w wierszu stanu, żeby było widać, że strzałki teraz zaznaczają.
    if (editor_->block().pending()) left += "   " + Lang::instance().get("edit", "marking");

    const std::string right =
        std::to_string(editor_->line() + 1) + ":" + std::to_string(editor_->column() + 1);

    const int room = wide - talcite::measured(left).wide - talcite::measured(right).wide;

    return left + std::string(room > 1 ? static_cast<std::size_t>(room) : 1, ' ') + right;
}

}
