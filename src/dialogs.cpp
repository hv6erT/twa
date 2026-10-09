#include "dialogs.hpp"

#include <algorithm>

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/share.hpp"
#include "talcite/span.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "twa/source.hpp"

// **Okna rozmowy oddają wynik tak jak każde okno twa**: `value()` i `changed()`, a wołający
// rejestruje się na `CloseEvent` okna — jak przy `Search`, `Library` i `Card`. Dawniej answering,
// asking i patterned brały od wołającego funkcję i same ją wołały; wtedy nikt poza tym jednym
// wołającym nie mógł się dowiedzieć, jak rozmowa się skończyła, i nie dało się przestać słuchać.
//
// Zamknięcie ogłasza się na oknie, zanim zejdzie ono z drzewa (`Layer::closing`), więc uchwyt
// wołającego widzi już ustawioną odpowiedź. Esc zamyka bez odpowiedzi — `changed()` zostaje
// fałszem. Uchwyty przycisków trzymają okno przez `this`: przycisk jest dzieckiem okna, więc
// uchwyt nie przeżyje okna; na czas zamknięcia okno trzyma samo siebie (`shared_from_this`), bo
// po zdjęciu z zasłon mogłoby zginąć w środku własnego uchwytu.
namespace twa::ui {

// Pytanie z przyciskami: napis i litera każdego z `Lang` (`dialog.<klucz>`), w barwach błędu, gdy
// pytanie ostrzega (nadpisanie, usunięcie, niezapisane zmiany). `value()` to klucz przycisku.
Question::Question(std::string title, std::string said, bool alarming, const std::vector<const char*>& keys)
    : talcite::ui::Message(std::move(title), std::move(said), unboxed) {
    if (alarming) role("twa.error");

    for (const char* key : keys) {
        (void)buttoned(*this, key)->on<talcite::ui::PickEvent>([this, key](talcite::ui::PickEvent&) {
            const auto kept = shared_from_this();

            value_ = key;
            changed_ = true;

            close();

            return true;
        });
    }

    escapable(*this);
}

// Okno z jednym polem — F7 (nazwa katalogu), F5 i F6 (dokąd), skok do wiersza, otwarcie pliku,
// pytania menu użytkownika. Enter w polu to OK; pusty napis nie jest odpowiedzią, jak w MC — okno
// się zamyka, a `changed()` zostaje fałszem.
Prompt::Prompt(std::string title, const std::string& prompt, const std::string& given)
    : talcite::ui::Form(std::move(title)), field_(std::make_shared<talcite::ui::Field>(50, given)) {
    const Okayed buttons = okayed(*this, Lang::instance());

    body()->children().add(std::make_shared<talcite::ui::Span>(prompt));
    body()->children().add(field_);

    (void)buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        value_ = field_->text();
        changed_ = !value_.empty();

        close();

        return true;
    });
}

// „Przejdź do…": jedno pole z historią — ostatnie wpisane miejsca pod strzałką, najnowsze na górze,
// jak historia pól w MC. Pole niesie katalog czynnego panelu, żeby dało się go poprawić zamiast
// przepisywać. Odpowiedzią jest napis; ścieżkę robi z niego ekran, bo on wie, od czego liczyć
// ścieżkę względną.
Destination::Destination(std::string title, const std::string& prompt, const std::string& given,
                         const std::vector<std::filesystem::path>& history)
    : talcite::ui::Form(std::move(title)), field_(std::make_shared<talcite::ui::HistoryField>(50, given)) {
    for (const std::filesystem::path& one : history) field_->options().add(talcite::fs::to_string(one));

    const Okayed buttons = okayed(*this, Lang::instance());

    body()->children().add(std::make_shared<talcite::ui::Span>(prompt));
    body()->children().add(field_);

    (void)buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        value_ = field_->text();
        changed_ = !value_.empty();

        close();

        return true;
    });
}

// Okno ze wzorcem — `Filter`, `Select` i `Unselect` w MC to to samo okno: pole na wzorzec (`*`,
// `?`, `[…]`), przełączniki „tylko pliki" i „wielkość liter", OK i Cancel. Enter w polu to OK.
Pattern::Pattern(std::string title, const Filter& given)
    : talcite::ui::Form(std::move(title)), field_(std::make_shared<talcite::ui::Field>(40, given.pattern)) {
    const Lang& said = Lang::instance();
    const Okayed buttons = okayed(*this, said);

    only_ = ticked(said, "filter", "only", given.only);
    exact_ = ticked(said, "filter", "exact", given.exact);

    body()->children().add(field_);
    body()->children().add(only_);
    body()->children().add(exact_);

    (void)buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        value_.pattern = field_->text();
        value_.only = only_->ticked();
        value_.exact = exact_->ticked();
        changed_ = true;

        close();

        return true;
    });
}

Unshown::Unshown(std::string title, std::size_t many) : talcite::ui::Form(std::move(title)) {
    const Lang& said = Lang::instance();

    never_ = ticked(said, "alone", "never", false);

    body()->children().add(std::make_shared<talcite::ui::Span>(filled(said.get("alone", "ask"), {std::to_string(many)})));
    body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    body()->children().add(never_);

    // Napisy i litery z `alone`; Anuluj ze wspólnych. Wykonaj jest podstawowy: Enter go naciska.
    const auto button = [this, &said](const char* section, const char* key) {
        const auto made = buttons().add(said.get(section, key, "text"));

        std::size_t at = 0;

        if (const std::string& letter = said.get(section, key, "key"); !letter.empty())
            made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

        return made;
    };

    const auto run = button("alone", "run");
    const auto show = button("alone", "show");
    const auto cancel = button("dialog", "cancel");

    run->primary(true);

    for (const auto& [one, given] : {std::pair{run, std::optional<bool>{true}}, std::pair{show, std::optional<bool>{false}},
                                     std::pair{cancel, std::optional<bool>{}}}) {
        (void)one->on<talcite::ui::PickEvent>([this, given](talcite::ui::PickEvent&) {
            const auto kept = shared_from_this();

            answer_ = given;

            close();

            return true;
        });
    }

    escapable(*this);
}

bool Unshown::never() const { return never_->ticked(); }

// **Logowanie do udziału** (U4): użytkownik, hasło w masce i — gdzie system umie trzymać
// poświadczenia — „Zapamiętaj w systemie", domyślnie wyłączone. Okno nie łączy; oddaje logowanie
// raz (`taken`), a hasło wychodzi z pola od razu przy OK i nie zostaje w oknie.
ShareLogin::ShareLogin(const std::string& address, const std::string& user, bool rememberable,
                       const std::string& trouble)
    : talcite::ui::Form(Lang::instance().get("share", "login", "title")),
      user_(std::make_shared<talcite::ui::Field>(40, user)),
      password_(std::make_shared<talcite::ui::Field>(40)) {
    const Lang& said = Lang::instance();
    const Okayed buttons = okayed(*this, said);

    password_->concealed(true);

    body()->children().add(std::make_shared<talcite::ui::Span>(filled(said.get("share", "login", "asks"), {address})));

    // Odmowa z poprzedniej próby stoi nad polami, w barwach błędu — po złym haśle okno wraca to samo.
    if (!trouble.empty()) {
        const auto told = std::make_shared<talcite::ui::Span>(trouble);

        told->role("twa.error");

        body()->children().add(told);
    }

    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("share", "login", "user")));
    body()->children().add(user_);
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("share", "login", "password")));
    body()->children().add(password_);

    if (rememberable) {
        remember_ = ticked(said, "share", "remember", false);

        body()->children().add(remember_);
    }

    (void)buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        login_ = Login{user_->text(), password_->text(), remember_ != nullptr && remember_->ticked()};

        password_->text(std::string{});

        close();

        return true;
    });
}

ShareLogin::~ShareLogin() {
    if (login_) talcite::fs::wiped(login_->password);
}

std::optional<Login> ShareLogin::taken() {
    std::optional<Login> made = std::move(login_);

    login_.reset();

    return made;
}

// **Części okien rozmowy**, wspólne dla ekranów: komunikaty, przycisk z `Lang`, Esc zamykające,
// formularz z OK i Cancel, przełącznik. Dawniej wolne funkcje `panels.cpp`, potem talk.cpp razem
// z polami pasków i pomocnikami obietnic; zostało tu to, co należy do okien. Wszystko bierze
// zasłony (`Modals&`), nie ekran — okno trzeba tylko gdzieś położyć.

// **„Źródła:" przy podpowiedzi** — w oknie kandydatów i w karcie: każde źródło, które coś do niej dało,
// nazwą z `Lang` i adresem wpisu, w kolejności z ustawień. Bez żadnego źródła — pusto.
std::string credited(const std::vector<shelf::Origin>& from, const Lang& said) {
    std::string listed;

    for (const shelf::Origin& one : from) {
        if (!listed.empty()) listed += " · ";

        listed += said.get("sources", one.source);

        if (!one.address.empty()) listed += " " + one.address;
    }

    return listed.empty() ? std::string{} : filled(said.get("card", "whence"), {listed});
}

// Kłopot ze źródłem jednym zdaniem — w oknie kandydatów i w karcie; bez nazwy źródła, bo szukanie
// pyta wszystkie naraz. Uścisk TLS z powodem mówi o serwerze po nazwie — to wskazuje źródło.
std::string troubled(const std::exception& why, const Lang& said) {
    if (const talcite::net::TlsTrouble* tls = shelf::insecure(why)) return handshaken(tls->why(), tls->host(), said);

    const auto* trouble = dynamic_cast<const shelf::SourceTrouble*>(&why);

    if (trouble == nullptr) return said.get("candidates", "hitch", "broken");

    switch (trouble->why()) {
        case shelf::SourceTrouble::Why::keyless: return said.get("candidates", "hitch", "keyless");
        case shelf::SourceTrouble::Why::refused: return said.get("candidates", "hitch", "refused");
        case shelf::SourceTrouble::Why::broken: break;
    }

    return said.get("candidates", "hitch", "broken");
}

// Klucze `handshake` w `Lang`: brak wspólnych szyfrów albo wersji, wystawca bez zaufania (na starszym
// Windows zwykle brak aktualnych certyfikatów głównych), termin świadectwa, świadectwo na inną nazwę.
// Powód „inny" tu nie przychodzi — `insecure` go odsiewa, a taki kłopot mówi się zwykłym zdaniem
// o źródle, które nie odpowiada.
std::string handshaken(talcite::net::TlsTrouble::Why why, const std::string& host, const Lang& said) {
    using Why = talcite::net::TlsTrouble::Why;

    const char* key = why == Why::ciphers     ? "ciphers"
                      : why == Why::untrusted ? "untrusted"
                      : why == Why::expired   ? "expired"
                                              : "misnamed";

    return filled(said.get("handshake", key), {host});
}

std::string explained(const std::exception& why, const Lang& said) {
    if (const talcite::net::TlsTrouble* tls = shelf::insecure(why)) return handshaken(tls->why(), tls->host(), said);

    return why.what();
}

// Zasłony, w których stoi okno — okno otwierane z okna (kandydaci z planu i z karty) staje nad nim.
talcite::ui::Modals* layered(talcite::ui::Node& one) {
    for (talcite::ui::Node* up = one.parent(); up != nullptr; up = up->parent())
        if (auto* found = dynamic_cast<talcite::ui::Modals*>(up)) return found;

    return nullptr;
}

void helpful(talcite::ui::Modal& one, std::string section) {
    (void)one.on<talcite::ui::KeyEvent>([&one, section](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::f1) return false;

        if (talcite::ui::Modals* modals = layered(one)) modals->open(std::make_shared<Help>(section));

        return true;
    });
}

// **Esc zamyka każde nasze okno** — to jest zasada twa, nie talcite: biblioteka oddała Escape
// wołającemu razem z domyślnym przyciskiem, żeby okno, które ma coś do stracenia, mogło
// zapytać. U nas żadne nie ma, więc jeden uchwyt dla wszystkich. Uchwyt wisi na samym oknie, więc
// go nie przeżyje — wystarczy mu referencja; na czas zamknięcia okno trzyma samo siebie.
void escapable(talcite::ui::Modal& one) {
    (void)one.on<talcite::ui::KeyEvent>([&one](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        const auto kept = one.shared_from_this();

        one.close();

        return true;
    });
}

// Komunikat błędu jak w MC: okno z rolą `twa.error`, tytuł `Error`, treść i przycisk `OK`.
// Zamyka go przycisk, Enter na przycisku i Esc; **zamknięcie woła wołający**, bo komunikat sam
// z ekranu nie schodzi. Uchwyt trzyma słabe wskazanie, bo mocne zrobiłoby pętlę: okno trzyma
// przycisk, a przycisk uchwyt. Treść nie idzie przez `Lang` w części, która mówi, **co** się
// stało — to `what()` wyjątku, po angielsku, bo błąd ma dać się przeczytać temu, komu użytkownik
// go pokaże.
std::shared_ptr<talcite::ui::Message> noted(talcite::ui::Modals& modals, const std::string& title, const std::string& said,
           const char* role) {
    const Lang& told = Lang::instance();

    const auto one = std::make_shared<talcite::ui::Message>(title, said, unboxed);

    if (role != nullptr) one->role(role);

    const std::weak_ptr<talcite::ui::Message> weak = one;

    (void)one->buttons().add(told.get("error", "ok"))
        ->on<talcite::ui::PickEvent>([weak](talcite::ui::PickEvent&) {
            if (const auto kept = weak.lock()) kept->close();

            return true;
        });

    escapable(*one);

    modals.open(one);

    return one;
}

void spare(talcite::ui::Modal& one) {
    if (one.children().empty()) return;

    const std::shared_ptr<talcite::ui::Node> inside = one.children()[0];
    const std::weak_ptr<talcite::ui::Node> weak = inside;

    one.children().clear();

    const auto box = std::make_shared<talcite::ui::Box>([weak](talcite::ui::Size room) {
        const talcite::ui::Size less{room.wide, room.high - 2 >= 10 ? room.high - 2 : room.high};
        const auto kept = weak.lock();

        return kept ? kept->wants(less) : less;
    });

    box->children().add(inside);
    one.children().add(box);
}

// Rząd przycisków pośrodku, jak w formularzu talcite: dziecko dostaje tyle, ile chce, i stoi
// w połowie tego, co zostało.
talcite::View Centered::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    if (children().empty()) return made;

    const talcite::ui::Size wants = children().front()->wants(given);
    const int wide = std::clamp(wants.wide, 0, given.wide);

    const talcite::ui::Area where{{std::max((given.wide - wide) / 2, 0), 0}, {wide, given.high}};
    const talcite::ui::Area part = talcite::ui::Area::crossed(seen, where);

    made.draw(children().front()->render(where, part - where.at), part.at - seen.at);

    return made;
}

std::shared_ptr<talcite::ui::Message> failed(talcite::ui::Modals& modals, const std::string& said) {
    return noted(modals, Lang::instance().get("error", "title"), said, "twa.error");
}

// Przycisk okna z napisem i literą z `Lang` (`dialog.<klucz>`). Czynności nie dostaje — kto go
// postawił, rejestruje się na jego `PickEvent`.
std::shared_ptr<talcite::ui::Button> buttoned(talcite::ui::Message& one, const char* key) {
    const Lang& told = Lang::instance();

    const std::shared_ptr<talcite::ui::Button> made = one.buttons().add(told.get("dialog", key, "text"));

    std::size_t at = 0;

    const std::string& letter = told.get("dialog", key, "key");

    if (!letter.empty()) made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

    return made;
}

// **Formularz z OK i Cancel** — pięć okien twa składało go po swojemu, po trzydzieści wierszy
// każde. `Form` talcite daje tytuł, gniazdo treści i rząd przycisków; tu dochodzi to, co jest
// nasze: napisy przycisków z `Lang`, OK podstawowy, Cancel i Esc zamykające, **Enter w polu
// naciska OK**. Wołający dokłada treść do `body()` i wiesza czynność na `ok`; zamknięcie po OK też
// jest jego, bo tylko on wie, czy czynność się udała. `okayed` dokłada przyciski do formularza,
// który już jest — także do okna, które samo jest formularzem (`Prompt`, `Pattern`); uchwyty
// wiszą na formularzu albo na jego przycisku, więc formularza nie przeżyją i wystarczy im
// referencja.
//
// Enter w polu talcite ogłasza jako `SubmitEvent`, a zdarzenie idzie w górę — jeden uchwyt na
// formularzu obejmuje każde pole, ile ich okno ma. Pole nie zna przycisku, a formularz zna. Enter
// na przycisku z ogniskiem bierze sam przycisk, więc `SubmitEvent` wtedy nie powstaje. Dawniej
// każde okno wieszało na każdym polu uchwyt klawisza ze słabym wskazaniem na OK (dawne entering).
Okayed okayed(talcite::ui::Form& form, const Lang& said) {
    Okayed made;

    made.ok = form.buttons().add(said.get("dialog", "ok", "text"));
    made.cancel = form.buttons().add(said.get("dialog", "cancel", "text"));

    for (const auto& [button, key] : {std::pair{made.ok, "ok"}, std::pair{made.cancel, "cancel"}}) {
        std::size_t at = 0;

        const std::string& letter = said.get("dialog", key, "key");

        if (!letter.empty()) button->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});
    }

    made.ok->primary(true);

    (void)form.on<talcite::ui::SubmitEvent>([&ok = *made.ok](talcite::ui::SubmitEvent&) {
        ok.pick();

        return true;
    });

    (void)made.cancel->on<talcite::ui::PickEvent>([&form](talcite::ui::PickEvent&) {
        const auto kept = form.shared_from_this();

        form.close();

        return true;
    });

    escapable(form);

    return made;
}

Boxed boxed(const Lang& said, const std::string& title) {
    Boxed made;

    made.form = std::make_shared<talcite::ui::Form>(title);

    const Okayed buttons = okayed(*made.form, said);

    made.ok = buttons.ok;
    made.cancel = buttons.cancel;

    return made;
}

// Przełącznik z napisem i literą z `Lang` (`sort.reverse.text`, `sort.reverse.key`).
std::shared_ptr<talcite::ui::Tick> ticked(const Lang& said, const char* section, const char* key, bool on) {
    const auto made = std::make_shared<talcite::ui::Tick>(said.get(section, key, "text"), on);

    std::size_t at = 0;

    const std::string& letter = said.get(section, key, "key");

    if (!letter.empty()) made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

    return made;
}

}
