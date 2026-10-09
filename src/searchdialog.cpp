#include "twa/searchdialog.hpp"

#include <memory>
#include <string>
#include <utility>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"

namespace twa::ui {

// Okno szukania i zamiany — jak w mcedit: pole wzorca, przy zamianie drugie pole, pod nimi
// przełączniki (wielkość liter, wyrażenie regularne, całe słowa; przy szukaniu „wstecz", przy
// zamianie „wszystkie"), OK i Cancel. **Okno nie szuka.** Oddaje to, co człowiek wpisał (`Sought`),
// a szuka ekran na edytorze — okno nie zna edytora tak samo, jak karta nie zna półki. Wartości
// przychodzą z zewnątrz (`given`), bo ekran pamięta ostatnie szukanie: F7 drugi raz ma stać na
// tym, co było, a Shift+F7 powtarza bez okna.
//
// Enter w polu to OK (przycisk główny), Esc to Cancel — jak w każdym naszym oknie.

struct SearchDialog::Held {
    Mode mode = Mode::find;
    bool changed = false;

    std::shared_ptr<talcite::ui::Field> what;
    std::shared_ptr<talcite::ui::Field> with;
    std::shared_ptr<talcite::ui::Tick> cased;
    std::shared_ptr<talcite::ui::Tick> regex;
    std::shared_ptr<talcite::ui::Tick> whole;
    std::shared_ptr<talcite::ui::Tick> backwards;
    std::shared_ptr<talcite::ui::Tick> all;
};

namespace {

constexpr int lettering = 40;

}

SearchDialog::SearchDialog(Mode mode, Sought given)
    : talcite::ui::Form(Lang::instance().get("search", mode == Mode::replace ? "replace" : "title")),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    const bool replacing = mode == Mode::replace;

    kept_->mode = mode;

    kept_->what = std::make_shared<talcite::ui::Field>(lettering, given.what);
    kept_->cased = std::make_shared<talcite::ui::Tick>(said.get("search", "cased"), given.how.cased);
    kept_->regex = std::make_shared<talcite::ui::Tick>(said.get("search", "regex"), given.how.regex);
    kept_->whole = std::make_shared<talcite::ui::Tick>(said.get("search", "whole"), given.how.whole);

    if (replacing) {
        kept_->with = std::make_shared<talcite::ui::Field>(lettering, given.with);
        kept_->all = std::make_shared<talcite::ui::Tick>(said.get("search", "all"), given.all);
    } else {
        kept_->backwards = std::make_shared<talcite::ui::Tick>(said.get("search", "backwards"), given.backwards);
    }

    // Treść: etykieta, pole, [etykieta, pole], odstęp, przełączniki. Szerokość z pola, wysokość
    // z treści — okno jest krótkie i stałe. Szkielet — ramka, przyciski, Cancel i Esc — daje `Form`
    // z `okayed`; dawniej okno składało go po swojemu.
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("search", "what")));
    body()->children().add(kept_->what);

    if (replacing) {
        body()->children().add(std::make_shared<talcite::ui::Span>(said.get("search", "with")));
        body()->children().add(kept_->with);
    }

    body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    body()->children().add(kept_->cased);
    body()->children().add(kept_->regex);
    body()->children().add(kept_->whole);
    body()->children().add(replacing ? kept_->all : kept_->backwards);

    const Okayed buttons = okayed(*this, said);

    (void)buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        kept_->changed = true;
        close();

        return true;
    });

    // Ognisko trafia w pole wzorca samo: zasłona daje je oknu, okno pierwszemu, co je bierze —
    // a pole stoi pierwsze. Człowiek otworzył okno, żeby wpisać, nie żeby klikać — a Enter w polu
    // naciska OK, jak w każdym oknie z polem (`okayed`), w obu polach tak samo.
}

SearchDialog::~SearchDialog() = default;

SearchDialog::Mode SearchDialog::mode() const { return kept_->mode; }

Sought SearchDialog::value() const {
    Sought made;

    made.what = kept_->what->text();
    made.with = kept_->with ? kept_->with->text() : std::string{};
    made.how.cased = kept_->cased->ticked();
    made.how.regex = kept_->regex->ticked();
    made.how.whole = kept_->whole->ticked();
    made.backwards = kept_->backwards && kept_->backwards->ticked();
    made.all = kept_->all && kept_->all->ticked();

    return made;
}

bool SearchDialog::changed() const { return kept_->changed; }

}
