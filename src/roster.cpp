#include "twa/roster.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/list.hpp"
#include "talcite/listitem.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

// **Okno listy ekranów** — `Screen list` w MC (Alt+`). Dostaje same napisy i numer pokazanego,
// oddaje numer wybranego. Nie zna ani ekranów, ani listy, ani terminala: okno nie przełącza,
// tak samo jak okno szukania nie szuka. Przełącza ten, kto wie, co znaczą numery.
//
// Formularz bez przycisków, jak okno podręcznika: lista sama jest odpowiedzią — Enter wybiera,
// Esc zamyka. Kursor stoi od razu na pokazanym ekranie, żeby Enter bez ruchu niczego nie zmieniał.

struct Roster::Held {
    std::optional<std::size_t> chosen;
};

Roster::Roster(std::vector<std::string> titles, std::size_t shown)
    : Roster(Lang::instance().get("screens", "title"), std::move(titles), shown) {}

// To samo okno z innym tytułem — wykaz udziałów serwera (U4).
Roster::Roster(std::string title, std::vector<std::string> titles, std::size_t shown)
    : talcite::ui::Form(std::move(title)), kept_(std::make_unique<Held>()) {
    const auto list = std::make_shared<talcite::ui::List>(
        talcite::ui::plenty, static_cast<int>(std::clamp(titles.size(), std::size_t{1}, std::size_t{16})));

    for (std::size_t at = 0; at < titles.size(); ++at) {
        const auto item = std::make_shared<talcite::ui::ListItem>(std::move(titles[at]));

        (void)item->on<talcite::ui::PickEvent>([this, at](talcite::ui::PickEvent&) {
            kept_->chosen = at;

            close();

            return true;
        });

        list->children().add(item);

        if (at == shown) list->current(*item);
    }

    body()->children().add(list);

    // Esc zamyka, jak w każdym naszym oknie. Uchwyt na sobie, a nie `escapable`: to woła się
    // w konstruktorze, więc wskazania na siebie jeszcze nie ma komu oddać.
    (void)on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        close();

        return true;
    });
}

Roster::~Roster() = default;

std::optional<std::size_t> Roster::which() const { return kept_->chosen; }

}
