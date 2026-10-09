#include "twa/setting.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/settings.hpp"
#include "twa/store.hpp"
#include "text.hpp"

namespace twa::ui {

// **Ustawienie jako węzeł, a `Settings` bez jednej zmiany.** Węzeł zna adres w magazynie i nic
// więcej: typ ma z `T`, wartość bieżącą bierze z kontrolki, wbudowaną z `plain<T>` — warstwa
// spodnia magazynu jest jedynym miejscem, gdzie wartość domyślna stoi, więc nie ma czego dublować
// tabelą. **Magazynu węzeł nie trzyma**: dostaje go na czas jednego wołania — do odczytu przy
// narodzinach i w `revert`, do zapisu w `apply`, a ten zapis woła ekran, który trzyma `Settings&`. Okno opcji (etap II) składa z tych węzłów strony i niczego o ustawieniach nie wie poza
// tym, co węzeł mu powie zdarzeniem.
//
// Kontrolka po typie: `bool` to `Tick`, `int` to pole cyfr (z zakresem, gdy podano), `std::string`
// to `Field`, a z listą słów `Select`; lista słów (`std::vector<std::string>`) to szersze pole
// ze słowami po przecinku, jak w karcie pozycji, a lista wartości jest wtedy słownikiem, nie wyborem.
// Wiersz: etykieta, kontrolka i gwiazdka, która **pojawia się tylko wtedy, gdy wartość odbiega** od
// wbudowanej — jeden rzut oka mówi, co człowiek zmienił. Co dostałby z powrotem (`fallback`), mówi
// wiersz podpowiedzi okna dla ustawienia z ogniskiem. Kolumna `default: …` w samym wierszu (do C2)
// nie mieściła się: etykieta, pole na 24 i wbudowana nie wchodzą w okno na 80 kolumn, więc
// wbudowana ucinała się bez śladu, a na sprzęcie wychodziła za ramkę.
//
// Wartość żyje w kontrolce (brudnopis): `value()` czyta ją stamtąd, `apply(into)` dopiero wpisuje do
// `Settings`. `restore()` przywraca wbudowaną i to jest jedyne przywracanie — zamiast przycisku
// „reset sekcji", który działał na coś, czego nie widać. Ctrl+D na kontrolce woła `restore()`.
//
// Zawiadomienie idzie mechanizmem `Handler`: `SettingEvent` wędruje w górę drzewa, a nadawcę
// i jego drogę daje `target()`, więc okno mogłoby je łapać na formularzu bez znajomości węzłów. **Dziś w programie nikt go nie
// łapie** — słucha tylko próba; okno opcji czyta wartości przy OK, a skórka zakłada się po
// zamknięciu. Zdarzenie zostaje na chwilę, gdy zmiana ma działać od razu. Zmianę z kontrolki poznajemy dwiema drogami, bo kontrolki mówią różnie:
// `Tick` i `Select` wysyłają `PickEvent`, a `Field` nic — tam porównujemy tekst po każdym
// klawiszu i wklejeniu z ostatnią znaną wartością. Ustawienie z programu (`value(T)`) też
// zawiadamia: wołają je `restore()` i okno, a to są zmiany, o których strona ma wiedzieć.
// Wypełnienie początkowe idzie inną drogą i nie zawiadamia — jak w `Tick::ticked`.

namespace {

constexpr int digits = 8;
constexpr int letters = 24;
constexpr int wordy = 40;

using Words = std::vector<std::string>;

template <typename T>
[[nodiscard]] std::string spelled(const T& one) {
    if constexpr (std::is_same_v<T, bool>) {
        return Lang::instance().get("settings", "value", one ? "on" : "off");
    } else if constexpr (std::is_same_v<T, int>) {
        return std::to_string(one);
    } else if constexpr (std::is_same_v<T, Words>) {
        return joined(one);
    } else {
        return one;
    }
}

}

template <typename T>
struct Setting<T>::Held {
    std::string label;
    std::vector<std::string> road;

    std::shared_ptr<talcite::ui::Row> row;
    std::shared_ptr<talcite::ui::Tick> tick;
    std::shared_ptr<talcite::ui::Field> field;
    std::shared_ptr<talcite::ui::Select> select;
    std::shared_ptr<talcite::ui::Span> mark;

    std::vector<std::string> options;
    std::vector<std::string> labels;
    std::optional<std::pair<int, int>> range;

    T last{};
    T plain{};

    [[nodiscard]] std::vector<std::string_view> roaded() const {
        return {road.begin(), road.end()};
    }

    void built(talcite::ui::Node& owner, const T& given);

    [[nodiscard]] T read() const {
        if constexpr (std::is_same_v<T, bool>) {
            return tick->ticked();
        } else if constexpr (std::is_same_v<T, int>) {
            const std::string& text = field->text();

            if (text.empty() || text == "-") return last;

            try {
                int made = std::stoi(text);

                if (range.has_value()) made = std::clamp(made, range->first, range->second);

                return made;
            } catch (const std::exception&) {
                return last;
            }
        } else if constexpr (std::is_same_v<T, Words>) {
            Words made = split(field->text(), ',');

            // Słownik: znane słowa zostają, reszta odpada — jak zakres przycina liczbę.
            if (!options.empty())
                std::erase_if(made, [this](const std::string& one) {
                    return std::find(options.begin(), options.end(), one) == options.end();
                });

            return made;
        } else {
            if (select) {
                const std::string which = select->value().value_or(std::string{});

                for (std::size_t at = 0; at < labels.size(); ++at)
                    if (labels[at] == which) return options[at];

                return which;
            }

            return field->text();
        }
    }

    void shown(const T& given) {
        if constexpr (std::is_same_v<T, bool>) {
            tick->ticked(given);
        } else if constexpr (std::is_same_v<T, int>) {
            field->text(std::to_string(given));
        } else if constexpr (std::is_same_v<T, Words>) {
            // Kursor na początek: pole krótsze niż lista pokazuje wtedy jej początek, nie ogon —
            // a przy długiej etykiecie obok pole bywa krótkie.
            field->text(joined(given));
            field->cursor(0);
        } else {
            if (select) {
                std::string which = given;

                for (std::size_t at = 0; at < options.size() && at < labels.size(); ++at)
                    if (options[at] == given) which = labels[at];

                select->value(which);
            } else {
                field->text(given);
            }
        }

        last = given;
    }
};

// Wiersz budowany od nowa przy każdej zmianie kształtu (`options`, `range`), bo kontrolka zmienia
// klasę, a nie tylko stan. Wartość przechodzi przez przebudowę: to, co było w starej kontrolce,
// staje w nowej.
template <typename T>
void Setting<T>::Held::built(talcite::ui::Node& owner, const T& given) {
    row = std::make_shared<talcite::ui::Row>(2);
    tick.reset();
    field.reset();
    select.reset();

    row->children().add(std::make_shared<talcite::ui::Span>(label));

    if constexpr (std::is_same_v<T, bool>) {
        tick = std::make_shared<talcite::ui::Tick>(std::string{});
        row->children().add(tick);
    } else if constexpr (std::is_same_v<T, int>) {
        field = std::make_shared<talcite::ui::Field>(digits);

        const bool negative = range.has_value() && range->first < 0;

        field->allows([negative](char32_t one) {
            return (one >= U'0' && one <= U'9') || (negative && one == U'-');
        });

        row->children().add(field);
    } else if constexpr (std::is_same_v<T, Words>) {
        field = std::make_shared<talcite::ui::Field>(wordy);
        row->children().add(field);
    } else {
        if (options.empty()) {
            field = std::make_shared<talcite::ui::Field>(letters);
            row->children().add(field);
        } else {
            // Wybór ma szerokość pola tekstu, a nie swojej najdłuższej pozycji: kontrolki strony
            // stoją wtedy jedną równą kolumną, a znak rozwinięcia — w jednym miejscu.
            select = std::make_shared<talcite::ui::Select>(labels.empty() ? options : labels);

            const auto sized = std::make_shared<talcite::ui::Box>(talcite::ui::Size{letters, 1});

            sized->children().add(select);
            row->children().add(sized);
        }
    }

    mark = std::make_shared<talcite::ui::Span>(std::string{});
    mark->role("twa.setting.plain");
    row->children().add(mark);

    owner.children().clear();
    owner.children().add(row);

    shown(given);
}

template <typename T>
Setting<T>::Setting(const Settings& from, std::string label, std::vector<std::string> road)
    : kept_(std::make_unique<Held>()) {
    if (road.size() < 2) throw std::invalid_argument{"A setting lives in a section."};

    kept_->label = std::move(label);
    kept_->road = std::move(road);

    role("twa.setting");

    const T now = from.get<T>(Store::Road{kept_->roaded()});

    kept_->plain = from.plain<T>(Store::Road{kept_->roaded()});

    kept_->built(*this, now);
    hinted();

    // Ctrl+D przywraca wbudowaną; wszystko inne, co doszło z kontrolki, może być zmianą — patrz
    // wyżej, dlaczego pole trzeba pytać po każdym klawiszu.
    (void)on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.mods().ctrl && !what.mods().alt && what.key().letter() == U'd') {
            restore();

            return true;
        }

        noted();

        return false;
    });

    (void)on<talcite::ui::PasteEvent>([this](talcite::ui::PasteEvent&) {
        noted();

        return false;
    });

    (void)on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        noted();

        return false;
    });
}

template <typename T>
Setting<T>::~Setting() = default;

// Lista słów zamienia pole na wybór; na innym typie niż napis to pomyłka programisty.
template <typename T>
void Setting<T>::options(std::vector<std::string> given) {
    options(std::move(given), {});
}

// Etykiety obok wartości: na liście stoi etykieta z Lang („16 colors"), a w magazynie wartość
// („16"). Bez etykiet lista pokazuje wartości. Wartość bieżąca spoza listy **dochodzi do niej**,
// żeby człowiek widział, co ma ustawione — jak skórka, której pliku już nie ma.
//
// Na liście słów lista wartości jest **słownikiem**, nie wyborem: pole zostaje polem, a `value()`
// odrzuca słowa spoza niej — literówka w nazwie kolumny nie idzie do pliku. Etykiety nie mają tu
// zastosowania. Wartość bieżąca **nie** dochodzi do słownika: to słownik mówi, co panel zna.
template <typename T>
void Setting<T>::options(std::vector<std::string> given, std::vector<std::string> labels) {
    if constexpr (std::is_same_v<T, Words>) {
        (void)labels;

        kept_->options = std::move(given);
        kept_->labels.clear();

        const T now = value();

        kept_->built(*this, now);
        hinted();
    } else if constexpr (!std::is_same_v<T, std::string>) {
        (void)given;
        (void)labels;

        throw std::logic_error{"Only a text setting takes options."};
    } else {
        const T now = value();

        if (labels.size() != given.size()) labels.clear();

        if (std::find(given.begin(), given.end(), now) == given.end()) {
            given.push_back(now);

            if (!labels.empty()) labels.push_back(now);
        }

        kept_->options = std::move(given);
        kept_->labels = std::move(labels);

        kept_->built(*this, now);
        hinted();
    }
}

template <typename T>
void Setting<T>::range(int least, int most) {
    if constexpr (!std::is_same_v<T, int>) {
        (void)least;
        (void)most;

        throw std::logic_error{"Only a number setting takes a range."};
    } else {
        if (least > most) std::swap(least, most);

        const T now = std::clamp(value(), least, most);

        kept_->range = std::pair{least, most};

        kept_->built(*this, now);
        hinted();
    }
}

// **Ustawienie ukryte** — klucz do usługi: pole rysuje kropki zamiast znaków. Tylko dla napisu
// bez listy wartości, bo wybór z listy nie ma czego ukrywać — wszystkie wartości widać na liście.
template <typename T>
void Setting<T>::concealed(bool on) {
    if constexpr (!std::is_same_v<T, std::string>) {
        (void)on;

        throw std::logic_error{"Only a text setting can be concealed."};
    } else {
        if (!kept_->options.empty()) throw std::logic_error{"A setting with options cannot be concealed."};

        kept_->field->concealed(on);
    }
}

template <typename T>
const std::string& Setting<T>::label() const {
    return kept_->label;
}

template <typename T>
const std::vector<std::string>& Setting<T>::road() const {
    return kept_->road;
}

template <typename T>
T Setting<T>::value() const {
    return kept_->read();
}

template <typename T>
void Setting<T>::value(T given) {
    if constexpr (std::is_same_v<T, int>) {
        if (kept_->range.has_value()) given = std::clamp(given, kept_->range->first, kept_->range->second);
    }

    kept_->shown(given);
    hinted();

    SettingEvent one;

    (void)trigger(one);
}

template <typename T>
T Setting<T>::plain() const {
    return kept_->plain;
}

template <typename T>
bool Setting<T>::differs() const {
    return value() != plain();
}

template <typename T>
void Setting<T>::restore() {
    value(plain());
}

// Plik trzyma same odstępstwa: wartość równa wbudowanej **zdejmuje** wpis, zamiast go
// postawić — inaczej każde otwarcie okna opcji zamrażałoby w pliku wartości domyślne, a to jest
// dokładnie to, przed czym dwie warstwy magazynu chronią.
template <typename T>
void Setting<T>::apply(Settings& into) const {
    if (differs()) into.set(Store::Road{kept_->roaded()}, value());
    else into.reset(Store::Road{kept_->roaded()});
}

// Powrót do tego, co stoi w magazynie — Cancel w oknie opcji. Wartość równa zapisanej nic nie
// zmienia, więc i nie zawiadamia.
template <typename T>
void Setting<T>::revert(const Settings& from) {
    const T stored = from.get<T>(Store::Road{kept_->roaded()});

    if (value() != stored) value(stored);
}

// Ognisko ustawienia to ognisko jego kontrolki: sam węzeł ogniska nie bierze, bo nie ma czym
// odpowiadać na klawisze — odpowiada `Tick`, pole albo wybór.
template <typename T>
void Setting<T>::focus() {
    if (kept_->tick) kept_->tick->focus();
    else if (kept_->select) kept_->select->focus();
    else if (kept_->field) kept_->field->focus();
}

// Wbudowana do pokazania — pusta, gdy wartość zgadza się z wbudowaną. Przy wyborze z etykietami mówi
// etykietą, tak jak lista (`16 colors`, nie `16`); wartość bez etykiety — sobą.
template <typename T>
std::string Setting<T>::fallback() const {
    if (!differs()) return {};

    std::string said = spelled(plain());

    if constexpr (std::is_same_v<T, std::string>) {
        const auto found = std::find(kept_->options.begin(), kept_->options.end(), plain());

        if (found != kept_->options.end() && kept_->labels.size() == kept_->options.size())
            said = kept_->labels[static_cast<std::size_t>(found - kept_->options.begin())];
    }

    return said;
}

// Gwiazdka za kontrolką, gdy wartość odbiega od wbudowanej. Samą wbudowaną mówi wiersz podpowiedzi
// okna, dla ustawienia z ogniskiem — w wierszu ustawienia nie było na nią miejsca.
template <typename T>
void Setting<T>::hinted() {
    kept_->mark->text(differs() ? std::string{"*"} : std::string{});
}

// Zmiana z kontrolki: wartość inna niż ostatnio znana to zawiadomienie; ta sama to nic.
template <typename T>
void Setting<T>::noted() {
    const T now = value();

    if (now == kept_->last) return;

    kept_->last = now;

    hinted();

    SettingEvent one;

    (void)trigger(one);
}

template class Setting<bool>;
template class Setting<int>;
template class Setting<std::string>;
template class Setting<std::vector<std::string>>;

}
