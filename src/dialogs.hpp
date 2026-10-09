#pragma once

#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/form.hpp"
#include "talcite/historyfield.hpp"
#include "talcite/message.hpp"
#include "talcite/modal.hpp"
#include "talcite/modals.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "twa/order.hpp"
#include "twa/plan.hpp"
#include "twa/sharelogin.hpp"

namespace twa::ui {

// **Duże okno zostawia wiersz menu i wiersz klawiszy** (U1): karta, plan i historia z treścią na
// cały ekran nie zasłaniają ani jednego, ani drugiego. Okno pyta o rozmiar z pokojem o dwa wiersze
// niższym niż ekran — zasłona liczy pokój od ekranu, więc odpowiedź jest ta sama przy każdym
// pytaniu. Na bardzo małym ekranie treść wygrywa z odstępem: gdy zostałoby mniej niż dziesięć
// wierszy, okno bierze cały pokój.
void spare(talcite::ui::Modal& one);

// **Komunikat bez pudełek** (U2): treść i przyciski stoją wprost w ramce okna, pośrodku, jak
// w formularzach. Pudełka w środku to spadek po MC; w jednym programie dawały dwa wyglądy okien.
inline constexpr talcite::ui::MessageShape unboxed{talcite::ui::Border::twin, false, true};

void escapable(talcite::ui::Modal& one);

// **F1 w oknie** (U2) otwiera pomoc na rozdziale tego okna, nad nim; zamknięcie pomocy wraca do okna.
void helpful(talcite::ui::Modal& one, std::string section);

[[nodiscard]] talcite::ui::Modals* layered(talcite::ui::Node& one);

[[nodiscard]] std::string troubled(const std::exception& why, const Lang& said);

// Odmowa uścisku TLS jednym zdaniem z nazwą serwera — gdy przejściówka rozpoznała powód.
[[nodiscard]] std::string handshaken(talcite::net::TlsTrouble::Why why, const std::string& host, const Lang& said);

// Kłopot do pokazania wprost: odmowa uścisku z powodem — zdaniem z `Lang`, reszta — tym, co powiedziała.
[[nodiscard]] std::string explained(const std::exception& why, const Lang& said);

[[nodiscard]] std::string credited(const std::vector<shelf::Origin>& from, const Lang& said);

std::shared_ptr<talcite::ui::Message> noted(talcite::ui::Modals& modals, const std::string& title,
                                            const std::string& said, const char* role);

std::shared_ptr<talcite::ui::Message> failed(talcite::ui::Modals& modals, const std::string& said);

[[nodiscard]] std::shared_ptr<talcite::ui::Button> buttoned(talcite::ui::Message& one, const char* key);

// Przycisk okna — komunikatu albo formularza — z napisem i literą z dowolnej gałęzi `Lang`.
template <typename Window>
std::shared_ptr<talcite::ui::Button> buttoned_as(Window& one, const char* section, const char* key) {
    const Lang& said = Lang::instance();

    const std::shared_ptr<talcite::ui::Button> made = one.buttons().add(said.get(section, key, "text"));

    std::size_t at = 0;

    const std::string& letter = said.get(section, key, "key");

    if (!letter.empty()) made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

    return made;
}

struct Boxed {
    std::shared_ptr<talcite::ui::Form> form;
    std::shared_ptr<talcite::ui::Button> ok;
    std::shared_ptr<talcite::ui::Button> cancel;
};

struct Okayed {
    std::shared_ptr<talcite::ui::Button> ok;
    std::shared_ptr<talcite::ui::Button> cancel;
};

Okayed okayed(talcite::ui::Form& form, const Lang& said);

[[nodiscard]] Boxed boxed(const Lang& said, const std::string& title);

[[nodiscard]] std::shared_ptr<talcite::ui::Tick> ticked(const Lang& said, const char* section, const char* key,
                                                        bool on);

// Dziecko na środku w poziomie — rząd przycisków w oknie, które nie jest formularzem talcite.
class Centered : public talcite::ui::Node {
protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;
};

class Question : public talcite::ui::Message {
public:
    Question(std::string title, std::string said, bool alarming, const std::vector<const char*>& keys);

    [[nodiscard]] std::string value() const { return value_; }

    [[nodiscard]] bool changed() const { return changed_; }

private:
    std::string value_;
    bool changed_ = false;
};

class Prompt : public talcite::ui::Form {
public:
    Prompt(std::string title, const std::string& prompt, const std::string& given);

    [[nodiscard]] std::string value() const { return value_; }

    [[nodiscard]] bool changed() const { return changed_; }

private:
    std::shared_ptr<talcite::ui::Field> field_;
    std::string value_;
    bool changed_ = false;
};

class Destination : public talcite::ui::Form {
public:
    Destination(std::string title, const std::string& prompt, const std::string& given,
                const std::vector<std::filesystem::path>& history);

    [[nodiscard]] std::string value() const { return value_; }

    [[nodiscard]] bool changed() const { return changed_; }

private:
    std::shared_ptr<talcite::ui::HistoryField> field_;
    std::string value_;
    bool changed_ = false;
};

class Pattern : public talcite::ui::Form {
public:
    Pattern(std::string title, const Filter& given);

    [[nodiscard]] Filter value() const { return value_; }

    [[nodiscard]] bool changed() const { return changed_; }

private:
    std::shared_ptr<talcite::ui::Field> field_;
    std::shared_ptr<talcite::ui::Tick> only_;
    std::shared_ptr<talcite::ui::Tick> exact_;
    Filter value_;
    bool changed_ = false;
};

// **Pytanie przed porządkowaniem bez planu** (L10): ile pozycji pewnych pójdzie, pole „Nie pytaj więcej
// o tę bibliotekę" i trzy odpowiedzi — Wykonaj (`true`), Pokaż plan (`false`), Anuluj i Esc (pusto).
// Okno tylko pyta; zapis zgody w `library.json` i wykonanie należą do ekranu.
class Unshown : public talcite::ui::Form {
public:
    Unshown(std::string title, std::size_t many);

    [[nodiscard]] std::optional<bool> answer() const { return answer_; }

    [[nodiscard]] bool never() const;

private:
    std::shared_ptr<talcite::ui::Tick> never_;
    std::optional<bool> answer_;
};

}
