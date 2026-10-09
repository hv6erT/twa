#include "finder.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>

#include "talcite/comb.hpp"
#include "talcite/event.hpp"
#include "twa/lang.hpp"
#include "filewindow.hpp"
#include "dialogs.hpp"

// Szukanie, zamiana, powtórzenie i skok do wiersza na kartce edytora. **Wzorzec jest jeden na
// ekran**, nie na okno — tak samo działa mcedit. Edytor, na którym okno szukania działa, trzymamy
// słabo: okno pliku zamknięte w międzyczasie nie ma czego przeszukiwać.
namespace twa::ui {

Finder::Finder(std::shared_ptr<talcite::ui::Modals> modals) : modals_(std::move(modals)) {}

// Szukanie na edytorze z tego, co człowiek wpisał. Od kursora — w przód od końca zaznaczenia,
// żeby drugie szukanie nie stawało na tym samym trafieniu, w tył od początku. Bez zawijania:
// koniec dokumentu mówi „nie znaleziono", jak mcedit. Zły wzorzec (wyrażenie, którego grzebień
// nie przyjął) mówi swoim zdaniem.
bool Finder::found(Draft& draft, const Sought& how) {
    const Lang& said = Lang::instance();
    talcite::ui::Editor& page = *draft.editor();

    const talcite::Comb comb{how.what, how.how};

    if (!comb.ready()) {
        failed(*modals_, comb.wrong());

        return false;
    }

    const std::size_t from = how.backwards ? std::min(page.cursor(), page.selection().anchor())
                                           : std::max(page.cursor(), page.selection().anchor());

    if (page.find(comb, from, how.backwards).has_value()) return true;

    noted(*modals_, said.get("search", "title"), said.get("search", "missing"), nullptr);

    return false;
}

// F7 i F4: okno szukania albo zamiany na tym, co było ostatnio (`sought_`), a po OK — szukanie
// albo zamiana na kartce, na której okno otwarto. Zamiana bez „wszystkie" zamienia to, co świeci,
// jeśli jest dopasowaniem, i pokazuje następne; z „wszystkie" liczba zamian w komunikacie.
void Finder::search(const std::shared_ptr<Draft>& draft, SearchDialog::Mode mode) {
    if (!held(*draft)) return;

    const auto made = std::make_shared<SearchDialog>(mode, sought_);
    const std::weak_ptr<SearchDialog> weak = made;
    const std::weak_ptr<Draft> aimed = draft;

    (void)made->on<talcite::ui::CloseEvent>([this, weak, aimed](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();
        const auto target = aimed.lock();

        if (!kept || !target || !kept->changed()) return false;

        sought_ = kept->value();

        if (sought_.what.empty()) return false;

        if (kept->mode() == SearchDialog::Mode::find) {
            (void)found(*target, sought_);

            return false;
        }

        const Lang& said = Lang::instance();
        talcite::ui::Editor& page = *target->editor();
        const talcite::Comb comb{sought_.what, sought_.how};

        if (!comb.ready()) {
            (void)failed(*modals_, comb.wrong());

            return false;
        }

        if (sought_.all) {
            const std::size_t much = page.replace_all(comb, sought_.with);

            (void)noted(*modals_, said.get("search", "replace"),
                        filled(said.get("search", "replaced"), {std::to_string(much)}), nullptr);

            return false;
        }

        if (page.selection().empty() && !found(*target, Sought{sought_.what, {}, sought_.how, false, false}))
            return false;

        (void)page.replace(comb, sought_.with);

        return false;
    });

    modals_->open(made);
}

// Shift+F7: ostatnie szukanie raz jeszcze, bez okna. Bez ostatniego — okno, jak F7.
void Finder::repeat(const std::shared_ptr<Draft>& draft) {
    if (!held(*draft)) return;

    if (sought_.what.empty()) {
        search(draft, SearchDialog::Mode::find);

        return;
    }

    (void)found(*draft, sought_);
}

// Alt+L: okno z jednym polem, numer wiersza liczony od jedynki, jak w wierszu stanu; w pole
// wchodzi bieżący. Nie-liczba i zero nic nie robią — pusty napis i tak nie dochodzi (`Prompt`).
void Finder::jump(const std::shared_ptr<Draft>& draft) {
    if (!held(*draft)) return;

    const Lang& said = Lang::instance();
    const std::weak_ptr<Draft> aimed = draft;

    const auto asked = std::make_shared<Prompt>(said.get("jump", "title"), said.get("jump", "prompt"),
                                                std::to_string(draft->editor()->line() + 1));
    const std::weak_ptr<Prompt> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([aimed, weak](talcite::ui::CloseEvent&) {
        const std::shared_ptr<Prompt> one = weak.lock();
        const std::shared_ptr<Draft> target = aimed.lock();

        if (!one || !target || !one->changed()) return false;

        std::size_t which = 0;

        for (const char sign : one->value()) {
            if (sign < '0' || sign > '9' || which > 100'000'000) return false;

            which = which * 10 + static_cast<std::size_t>(sign - '0');
        }

        if (which != 0) target->editor()->line(which - 1);

        return false;
    });

    modals_->open(asked);
}

}
