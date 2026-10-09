#include "twa/viewscreen.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "talcite/feed.hpp"
#include "talcite/fs.hpp"
#include "talcite/image.hpp"
#include "talcite/pixels.hpp"
#include "twa/event.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "bars.hpp"
#include "dialogs.hpp"
#include "loading.hpp"
#include "promises.hpp"

namespace twa::ui {

// **Podgląd jako osobny ekran**, jak mcview w MC: własny korzeń z zasłonami, paskiem klawiszy
// i kartką podglądu. Panele leżą w innym korzeniu i podgląd ich nie zna — F3 i F10 mówią
// `DoneEvent` (to samo zdarzenie, co edytor), a który ekran widać, wie tylko `Term`; spina to
// `Program`. Dawniej podgląd był kartką w `Panels` (`open_`), a panele wisiały wtedy poza
// drzewem.
//
// Szew obrazów wchodzi tu argumentem konstruktora, bo używa go tylko podgląd: to on rozstrzyga,
// czy plik pokazać obrazem (tylko gdy ktoś umie go zdekodować), i to on składa `Figure`, której
// `fetch` widżet woła później z rozmiarem poznanym przy malowaniu.

namespace {

// **Czynność pola paska to nazwa, nie funkcja** — jak `Deed` edytora. Trzy paski podglądu mówią
// tymi samymi nazwami, a robi je jedno miejsce (`did`). Dawniej każde pole dostawało własną funkcję
// (calling, keyed), a pomoc i dwa wyjścia stały w trzech kopiach.
enum class Deed : std::uint8_t { none, help, leave, pause, previous, next, first };

// Pole paska: klawisz, napis z `Lang` (brak — pole puste, jak F6 w MC) i czynność (brak — pole
// z napisem, ale martwe, dopóki jego czynność nie dojdzie).
struct Field {
    talcite::ui::Code key;
    const char* text;
    Deed deed;
};

using talcite::ui::Code;

// Przy ramce jest na co patrzeć, nie ma na czym działać: `Help`, dwa `Quit`, reszta pusta.
constexpr std::array<Field, 10> at_frame{{{Code::f1, "help", Deed::help},
                                          {Code::f2, nullptr, Deed::none},
                                          {Code::f3, "quit", Deed::leave},
                                          {Code::f4, nullptr, Deed::none},
                                          {Code::f5, nullptr, Deed::none},
                                          {Code::f6, nullptr, Deed::none},
                                          {Code::f7, nullptr, Deed::none},
                                          {Code::f8, nullptr, Deed::none},
                                          {Code::f9, nullptr, Deed::none},
                                          {Code::f10, "quit", Deed::leave}}};

// Przy obrazie: `Help Pause Quit  Prev Next First   Quit`. F2 to spacja, F5/F6 strzałki, F7 Home
// — klawisze kartki, więc pole posyła kartce ten sam klawisz, którego ona już słucha, zamiast
// powtarzać u siebie krok po klatkach. Przy jednej klatce kartka te klawisze puszcza mimo siebie
// i pola nic nie robią — wyłączyć ich nie ma jak, bo liczba klatek przychodzi z puli po pierwszym
// malowaniu, a pasek składa się przy spełnieniu.
constexpr std::array<Field, 10> at_image{{{Code::f1, "help", Deed::help},
                                          {Code::f2, "pause", Deed::pause},
                                          {Code::f3, "quit", Deed::leave},
                                          {Code::f4, nullptr, Deed::none},
                                          {Code::f5, "prev", Deed::previous},
                                          {Code::f6, "next", Deed::next},
                                          {Code::f7, "first", Deed::first},
                                          {Code::f8, nullptr, Deed::none},
                                          {Code::f9, nullptr, Deed::none},
                                          {Code::f10, "quit", Deed::leave}}};

// Przy tekście, jak w MC: `Help UnWrap Quit Hex Goto  Search Raw Format Quit`. Działają F1, F3
// i F10 (oba ostatnie zamykają podgląd, jak w MC); reszta stoi, dopóki nie dojdą jej czynności.
// Pole F6 jest w MC puste i tu też.
constexpr std::array<Field, 10> at_text{{{Code::f1, "help", Deed::help},
                                         {Code::f2, "unwrap", Deed::none},
                                         {Code::f3, "quit", Deed::leave},
                                         {Code::f4, "hex", Deed::none},
                                         {Code::f5, "goto", Deed::none},
                                         {Code::f6, nullptr, Deed::none},
                                         {Code::f7, "search", Deed::none},
                                         {Code::f8, "raw", Deed::none},
                                         {Code::f9, "format", Deed::none},
                                         {Code::f10, "quit", Deed::leave}}};

// Jedno miejsce, które czynność robi. Klawisze kartki idą przez `dispatch` korzenia jak każdy inny,
// więc etykietę F2 poprawia potem `handle`.
void did(ViewScreen& one, Deed deed) {
    const auto sent = [&one](talcite::ui::Key key) {
        talcite::ui::KeyEvent what{key};

        (void)one.dispatch(what);
    };

    switch (deed) {
        case Deed::none: return;
        case Deed::help: one.open_help(); return;
        case Deed::leave: one.leave(); return;
        case Deed::pause: sent(talcite::ui::Key{U' '}); return;
        case Deed::previous: sent(talcite::ui::Key{Code::left}); return;
        case Deed::next: sent(talcite::ui::Key{Code::right}); return;
        case Deed::first: sent(talcite::ui::Key{Code::home}); return;
    }
}

// **Pasek klawiszy idzie za treścią, nie za kartką.** Kartka podglądu ma trzy stany — ramka,
// tekst, obraz — i trzy paski, wybierane w chwili, gdy treść dochodzi: `UnWrap` i `Hex` przy
// obrazie nie znaczą nic, a `Pause` przy tekście tym bardziej. F1 to pomoc we wszystkich trzech.
void laid(ViewScreen& one, std::span<const Field> fields) {
    talcite::ui::Legend& legend = *one.legend();

    legend.clear();

    for (const Field& field : fields) {
        if (field.text == nullptr) {
            blank(legend, field.key);

            continue;
        }

        if (field.deed == Deed::none) {
            (void)tagged(legend, "preview", field.key, field.text);

            continue;
        }

        (void)lively(legend, "preview", field.key, field.text)
            ->on<talcite::ui::PickEvent>([&one, deed = field.deed](talcite::ui::PickEvent&) {
                did(one, deed);

                return true;
            });
    }
}

// Etykieta F2 przy obrazie idzie za stanem animacji — `Pause`, gdy chodzi, `Play`, gdy stoi — jak
// `UnWrap`/`Wrap` w MC. Wołane po każdym klawiszu na ekranie (`handle`) i przy składaniu paska.
void relabeled(ViewScreen& one) {
    const Lang& said = Lang::instance();
    const std::vector<std::shared_ptr<talcite::ui::LegendItem>>& items = one.legend()->items();

    if (items.size() < 2 || one.preview()->format() == talcite::Format::none) return;

    items[1]->text(said.get("preview", one.preview()->image()->play() ? "pause" : "play"));
}

void awaited(ViewScreen& one) { laid(one, at_frame); }

void imaged(ViewScreen& one) {
    laid(one, at_image);

    relabeled(one);
}

void previewed(ViewScreen& one) { laid(one, at_text); }

}

// Układ stały od urodzenia: zasłony → legenda → kartka. Wymienia się tylko pasek klawiszy.
ViewScreen::ViewScreen(talcite::Seam<talcite::ImageProvider> images)
    : images_(std::move(images)), modals_(std::make_shared<talcite::ui::Modals>()),
      legend_(std::make_shared<talcite::ui::Legend>()), preview_(std::make_shared<Preview>()) {
    legend_->content(preview_);

    // Okno zasłon nad wszystkim: komunikat zakrywa także pasek klawiszy, jak w MC.
    modals_->content(legend_);

    children().add(modals_);

    awaited(*this);
}

// Skórka od programu — ta sama, którą noszą panele — przy urodzeniu i wtedy, gdy panele zgłoszą
// zatwierdzone opcje (`PreferencesEvent`); do tego pasek klawiszy z bieżącego `Lang`, bo język
// mógł się zmienić — ten, który pasuje do treści: ramka, gdy kartka czeka albo jest pusta, obraz,
// gdy stoi obraz, inaczej tekst. Własne ustawienia podglądu (w MC: zawijanie, hex) dojdą tutaj.
void ViewScreen::tune(const talcite::ui::Skin& worn) {
    skin(worn);

    if (preview_->awaiting() || preview_->where().empty()) awaited(*this);
    else if (preview_->format() != talcite::Format::none) imaged(*this);
    else previewed(*this);
}

// F3 na pliku, jak w MC — cały ekran pod paskiem klawiszy. **Jedno synchronicznie: zapowiedź.**
// Reszta idzie na puli, bo `talcite::fs` jest asynchroniczne w całości i plik sieciowy nie ma prawa
// zatrzymać wątku głównego: `fs::open`, rozmiar, okno nagłówka. Nagłówek wraca na pętlę drugą
// zapowiedzią — tą samą, lepiej poinformowaną: ramka dostaje długość, a dla obrazu wymiary, zanim
// dojdzie treść.
//
// **Czy to obraz, decyduje się tu, raz** — po nagłówku (`guessed`), nie po nazwie — bo tu jest
// szew: obraz przy związanym szwie i nie większy niż `pictured` (granica na bajty pliku; `ceiling`
// talcite ogranicza piksele) czyta się w całości na puli i idzie do podglądu jako źródło
// (`figured`: bajty i szew w domknięciu, dekodowanie na zamówienie widżetu). Wszystko inne to
// tekst: `Feed` na `File::read`, więc i okna tekstu idą przez pulę — a nagłówek idzie ze źródłem
// jako pierwsze okno, więc pierwsza klatka tekstu ma wiersze od razu.
//
// Ten sam plik, co pokazany: nic — F3 na nim ma tylko wrócić do tego ekranu. Inny: zastępuje bez
// pytania, podgląd nie ma czego stracić. Plik nie do otwarcia: kartka pusta, komunikat, a po jego
// zamknięciu ekran odchodzi (`DoneEvent`) — chyba że w międzyczasie przyszedł inny plik.
//
// **Obietnica w `viewing_` to jedyna straż spóźnionych odpowiedzi.** Kto ją zastępuje (następne
// `view`, `show`) albo zwalnia (`leave`), ten ją **anuluje**: ciąg dalszy starego pliku nie biegnie,
// a czytanie w puli staje. Dlatego spełnienie i odmowa nie pytają, czy kartka wciąż czeka na ten
// plik — nie ma innej drogi, żeby nie czekała. Anulowanie wykonuje odmowę od razu, na tym wątku,
// więc odmowa najpierw pyta, czy to nie przerwanie (`cancelled`) — inaczej każde odejście w trakcie
// czytania kończyłoby się oknem „Cannot open". Z tego samego powodu anulujemy, **zanim** kartka
// zapowie nowy plik. Próba: plik nie do otwarcia, zaraz po nim dobry — komunikatu nie ma.
void ViewScreen::view(std::filesystem::path where) {
    if (preview_->where() == where) return;

    dropped(viewing_);

    preview_->await(where);
    awaited(*this);
    preview_->focus();

    const talcite::Seam<talcite::ImageProvider> images = images_;

    // Trzy skoki: pula (otwarcie, rozmiar, nagłówek oknem 64 KB), pętla (zapowiedź z nagłówkiem
    // i decyzja, czy to obraz), znów pula (odczyt całości dla obrazu — obietnica zwrócona z `then`
    // biegnie tam, gdzie się rozstrzyga), pętla (spełnienie).
    viewing_.emplace(
        headed(where)
            .here()
            .then([this, where, images](Headed got) {
                preview_->await(where, got.head);

                return loaded(got, images);
            })
            .here()
            .then([this, where](Loaded made) {
                if (made.figure.has_value()) preview_->show(where, std::move(*made.figure));
                else preview_->show(where, std::move(made.feed), std::move(made.head));

                (preview_->format() != talcite::Format::none ? imaged : previewed)(*this);
            })
            .fail([this, where](const std::exception& why) {
                if (cancelled(why)) return;

                preview_->clear();
                awaited(*this);

                (void)failed(*modals_, filled(Lang::instance().get("error", "open"), {talcite::fs::to_string(where)}))
                    ->on<talcite::ui::CloseEvent>([this](talcite::ui::CloseEvent&) {
                        if (!preview_->where().empty()) return false;

                        DoneEvent what;

                        (void)trigger(what);

                        return false;
                    });
            }));

    viewing_->start();
}

// Podgląd treści z pamięci — wyjścia polecenia — pod podanym tytułem. Ta sama droga, co `view`:
// zapowiedź i spełnienie, jedno po drugim, bo treść jest w ręku; ramka nie maluje się ani razu.
// Bajty to wartość, nie źródło: przeglądarka liczy wiersze przy podaniu i nic nie idzie przez pulę.
// Każde wyjście pokazuje się, także pod tym samym tytułem — to nowy bieg polecenia.
void ViewScreen::show(std::string title, talcite::Bytes what) {
    dropped(viewing_);

    preview_->announce(title);
    preview_->show(talcite::fs::from_string(title), std::move(what));

    previewed(*this);
    preview_->focus();
}

// F3 i F10: zwolnienie treści — podgląd trzyma otwarty plik — i `DoneEvent`. Ekran nie zdejmuje
// się sam z listy, bo nie wie, że na jakiejś stoi. Podgląd nie ma o co pytać, więc odchodzi zawsze:
// `StayEvent` od niego nie przychodzi nigdy.
void ViewScreen::leave() {
    dropped(viewing_);
    preview_->clear();
    awaited(*this);

    DoneEvent what;

    (void)trigger(what);
}

// Pomoc pod F1 — okno w zasłonach tego ekranu, nowe przy każdym otwarciu, jak przy panelach.
void ViewScreen::open_help() { modals_->open(std::make_shared<Help>()); }

// Klawisz przy obrazie mógł zatrzymać albo puścić animację — etykieta F2 idzie za stanem. Tu,
// a nie w uchwycie `on<>`: kartka bierze spację uchwytem, a uchwyt, który wziął, zamyka drogę
// uchwytom wyżej; `handle` korzenia i tak dostaje klawisz, bo żaden widżet go nie wziął.
bool ViewScreen::handle(talcite::ui::KeyEvent& what) {
    relabeled(*this);

    return Root::handle(what);
}

}
