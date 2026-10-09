#include "batch.hpp"
#include "mailroom.hpp"

#include <exception>
#include <utility>

#include "talcite/event.hpp"
#include "talcite/promise.hpp"
#include "twa/lang.hpp"
#include "cells.hpp"
#include "dialogs.hpp"
#include "promises.hpp"

// Kolejka czynności na plikach. **MC nie robi wszystkiego naraz i nie poddaje się przy pierwszej
// przeszkodzie**: pyta i czeka na odpowiedź. Odpowiedź przychodzi z pętli rysującej, więc łańcuch
// sklejony z góry (`then` po `then`) tu nie wystarcza — kolejka idzie krok po kroku, a następny
// rusza dopiero z zakończenia poprzedniego albo z naciśniętego przycisku.
//
// Kolejka **trzyma samą siebie**: ciągi dalsze obietnic i uchwyty okien niosą `shared_ptr` na nią,
// więc żyje dokładnie tak długo, jak ma co robić, i nie potrzebuje miejsca w ekranie. Obietnicy
// kroku nie trzyma — od tego jest `Panels::tend`, i stąd też odświeżanie panelu po każdym pliku:
// widać, jak przybywa, a nie ma cyklu, w którym kolejka trzyma obietnicę, a obietnica kolejkę.
// Ekran przeżywa kolejkę — ta żyje wyłącznie w jego zasłonach i obietnicach — więc trzymamy go
// referencją.
//
// **Wątek pętli nie dotyka dysku.** Czy cel jest katalogiem, czy plik docelowy już jest, czy to
// ten sam plik co źródło i jakie oba mają rozmiary — wszystko to mówi pula, a kolejka dostaje
// odpowiedź przez `here()`. Dawniej krok pytał dysk wprost (`exists`, `equivalent`, `file_size`,
// `is_directory`), czyli pętla stała, dopóki dysk nie odpowiedział.
namespace twa::ui {

namespace {

template <typename Value>
[[nodiscard]] talcite::Promise<Value> ready(Value given) {
    return talcite::Promise<Value>{[given](auto resolve, auto) { resolve(given); }};
}

// Wiersz opisu pliku w oknie nadpisania: nazwa i rozmiar, oba z wpisu, który przyniosła pula.
// MC pokazuje tam jeszcze czas zmiany; wpis go ma, więc dojdzie razem z formatem daty z panelu.
[[nodiscard]] std::string sided(const std::string& label, const talcite::fs::Entry& one) {
    return label + " " + talcite::fs::to_string(one.where.filename()) + "   " + cells::grouped(one.size);
}

}

// Słowo czynności w `Lang`: tytuły pytań, opisy i błędy stoją pod tym samym kluczem.
const char* Panels::Batch::key(Action one) {
    switch (one) {
        case Action::copy: return "copy";
        case Action::move: return "move";
        case Action::erase: return "erase";
    }

    return "copy";
}

Panels::Batch::Batch(Panels& panels, Action action, std::vector<std::filesystem::path> these,
                     std::filesystem::path to, std::shared_ptr<Panel> from)
    : panels_(panels), panel_(from ? std::move(from) : panels.active()), action_(action), these_(std::move(these)),
      to_(std::move(to)) {
    if (!these_.empty()) from_ = these_.front().parent_path();

    if (action_ == Action::erase) {
        to_ = from_;
        into_ = true;
    }
}

// Start kolejki. Cel będący katalogiem znaczy „pod swoją nazwą" — a przy wielu wpisach musi nim być;
// inaczej to nowa ścieżka jednego. Czy jest katalogiem, mówi pula, **idąc za dowiązaniem**, jak
// dawne `is_directory`: dowiązanie do katalogu to katalog, wiszące — nie.
// Panel, z którego kolejka rusza, podaje wołający, gdy start przyszedł z puli (`delivered`, L8) —
// czynny mógł się w tym czasie zmienić.
void Panels::Batch::start(Panels& panels, Action action, std::vector<std::filesystem::path> these,
                          std::filesystem::path to, std::shared_ptr<Panel> from) {
    if (these.empty()) return;

    const auto made = std::make_shared<Batch>(panels, action, std::move(these), std::move(to), std::move(from));

    if (action == Action::erase) {
        made->step();

        return;
    }

    const std::filesystem::path target = made->to_;

    panels.tend(talcite::fs::kind(target)
                    .then([target](talcite::fs::Kind kind) -> talcite::Promise<talcite::fs::Kind> {
                        if (kind != talcite::fs::Kind::link) return ready(kind);

                        return talcite::fs::canonical(target).then(
                            [](std::filesystem::path real) { return talcite::fs::kind(real); });
                    })
                    .here()
                    .then([made](talcite::fs::Kind kind) {
                        made->into_ = kind == talcite::fs::Kind::folder || made->these_.size() > 1;

                        made->step();
                    })
                    .fail([made](const std::exception& why) {
                        if (cancelled(why)) return;

                        made->into_ = made->these_.size() > 1;

                        made->step();
                    }),
                {});
}

// Jeden krok kolejki: następny plik albo koniec. Istnienie celu sprawdzamy sami, zanim ruszymy — bo
// rozróżnianie „cel już jest" od innych awarii po treści `what()` byłoby zgadywaniem. Ktoś może
// podłożyć plik między sprawdzeniem a kopiowaniem; wtedy `fs::Conflict::fail` odrzuci, wejdzie
// okno błędu i `Retry` zapyta już jak trzeba. MC ma ten sam wyścig i to samo wyjście.
//
// „Pomiń wszystkie" przestało być pętlą: każdy pominięty plik to jeden obrót pętli rysującej, bo
// odpowiedź o celu przychodzi z puli. Stosu w głąb to nie buduje — każdy krok wraca przez `here()`.
void Panels::Batch::step() {
    if (at_ >= these_.size()) {
        finish();

        return;
    }

    const std::filesystem::path from = these_[at_];

    if (action_ == Action::erase) {
        act(from, {}, talcite::fs::Conflict::fail);

        return;
    }

    const std::filesystem::path to = into_ ? to_ / from.filename() : to_;

    if (once_ || clash_ == Told::always) {
        once_ = false;

        act(from, to, talcite::fs::Conflict::overwrite);

        return;
    }

    const auto self = shared_from_this();
    const auto looked = std::make_shared<Looked>();

    // Wpis celu; gdy cel jest, jeszcze czy to nie ten sam plik co źródło, i wpis źródła do pytania.
    talcite::Promise<void> asked =
        talcite::fs::entry(to).then([looked, from, to](talcite::fs::Entry theirs) -> talcite::Promise<void> {
            looked->theirs = std::move(theirs);

            if (looked->theirs.kind == talcite::fs::Kind::none)
                return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};

            return talcite::fs::equivalent(from, to).then([looked, from](bool same) {
                looked->same = same;

                return talcite::fs::entry(from).then([looked](talcite::fs::Entry mine) { looked->mine = std::move(mine); });
            });
        });

    panels_.tend(asked.here()
                     .then([self, looked, from, to] {
                         // Cel, który **jest** źródłem: pytanie „zastąpić ten plik?" o ten sam plik
                         // nie ma sensu. Idziemy dalej, a talcite odmówi i powie, o co chodzi — kiedyś
                         // nie odmawiało i taka kopia ucinała plik do zera.
                         if (looked->theirs.kind == talcite::fs::Kind::none || looked->same) {
                             self->act(from, to, talcite::fs::Conflict::fail);

                             return;
                         }

                         if (self->clash_ == Told::never) {
                             ++self->at_;

                             self->step();

                             return;
                         }

                         self->clashed(*looked);
                     })
                     .fail([self, from](const std::exception& why) {
                         if (cancelled(why)) return;

                         self->troubled(from, why.what());
                     }),
                 {});
}

// Jedna obietnica: czynność razem z ciągiem dalszym. Anulowanie ogona dochodzi w talcite do
// źródła, więc czynności nie trzeba trzymać osobno — dawniej ekran trzymał obie, bo ogon anulował
// sam ciąg dalszy. Przerwana czynność nie jest awarią (`cancelled`).
void Panels::Batch::act(std::filesystem::path from, std::filesystem::path to, talcite::fs::Conflict how) {
    const auto self = shared_from_this();

    talcite::Promise<void> what = action_ == Action::erase ? talcite::fs::erase(from)
                                  : action_ == Action::move ? talcite::fs::move(from, to, how)
                                                            : talcite::fs::copy(from, to, how);

    const std::filesystem::path touched = action_ == Action::erase ? from.parent_path() : to.parent_path();

    panels_.tend(what.here()
                     .then([self] {
                         ++self->at_;

                         self->step();
                     })
                     .fail([self, from](const std::exception& why) {
                         if (cancelled(why)) return;

                         self->troubled(from, why.what());
                     }),
                 touched);
}

// Cel już istnieje. Pytamy jak MC: co z tym jednym (`Yes`, `No`) i co z wszystkimi (`All`,
// `None`), albo koniec (`Abort`). `Append`, `Reget` i wybory po dacie czy rozmiarze pominięte —
// nie ma czym ich obsłużyć, a przycisk, który kłamie, jest gorszy niż jego brak.
void Panels::Batch::clashed(const Looked& looked) {
    const Lang& said = Lang::instance();

    const std::string text = sided(said.get("clash", "new"), looked.mine) + "\n" +
                             sided(said.get("clash", "existing"), looked.theirs) + "\n\n" +
                             said.get("clash", "one") + "   " + said.get("clash", "many");

    const auto self = shared_from_this();
    const auto asked = std::make_shared<Question>(said.get(key(action_), "title"), text, true,
                                                  std::vector<const char*>{"yes", "no", "all", "none", "abort"});
    const std::weak_ptr<Question> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([self, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (!one || !one->changed()) return false;

        const std::string told = one->value();

        if (told == "yes") self->once_ = true;
        if (told == "no" || told == "none") ++self->at_;
        if (told == "all") self->clash_ = Told::always;
        if (told == "none") self->clash_ = Told::never;

        if (told == "abort") self->finish();
        else self->step();

        return false;
    });

    panels_.modals()->open(asked);
}

// Czynność się nie udała. MC pyta `Ignore`, `Ignore all`, `Retry`, `Abort` — i to jest jedyne
// miejsce, w którym błąd w połowie nie kończy całej kolejki.
void Panels::Batch::troubled(const std::filesystem::path& where, const std::string& why) {
    if (failing_ == Told::always) {
        ++at_;

        step();

        return;
    }

    const Lang& said = Lang::instance();

    const std::string text = filled(said.get("error", key(action_)), {talcite::fs::to_string(where)}) + "\n" + why;

    const auto self = shared_from_this();
    const auto asked = std::make_shared<Question>(said.get("error", "title"), text, true,
                                                  std::vector<const char*>{"ignore", "ignoreall", "retry", "abort"});
    const std::weak_ptr<Question> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([self, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (!one || !one->changed()) return false;

        const std::string told = one->value();

        if (told == "ignoreall") self->failing_ = Told::always;
        if (told == "ignore" || told == "ignoreall") ++self->at_;

        if (told == "abort") self->finish();
        else self->step();

        return false;
    });

    panels_.modals()->open(asked);
}

// Koniec kolejki — także przerwanej. Zaznaczenie schodzi, bo zrobione znaczy załatwione (tak MC
// kończy każdą czynność), a katalog źródła czyta się na nowo — przeniesienie zmienia go, a krok
// odświeża tylko katalog, do którego pisał (`tend` z `touched`); cel ma więc już swoje odświeżenie
// i drugie byłoby tym samym odczytem jeszcze raz. **Z panelu, z
// którego kolejka ruszyła**, nie z czynnego: kopiowanie trwa, a człowiek ma prawo przejść w tym
// czasie Tabem na drugi panel — odznaczało wtedy tamten, a zaznaczenie źródła zostawało.
void Panels::Batch::finish() {
    Filter whole;

    whole.pattern = "*";
    whole.only = false;

    panel_->mark(whole, false);

    panels_.revisit(from_);

    // Skrzynka (S2): wrzucone do niej albo z niej wyjęte przez twa — pyta o zgodę na wrzutkę.
    panels_.mailroom_->looked(from_, Mailroom::Why::written);

    if (action_ != Action::erase) panels_.mailroom_->looked(into_ ? to_ : to_.parent_path(), Mailroom::Why::written);
}

}
