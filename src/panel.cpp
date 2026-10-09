#include "twa/panel.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>

#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "talcite/event.hpp"
#include "talcite/root.hpp"
#include "talcite/skin.hpp"
#include "twa/event.hpp"
#include "twa/layout.hpp"
#include "twa/lang.hpp"
#include "cells.hpp"
#include "names.hpp"
#include "text.hpp"

namespace twa::ui {

namespace {

namespace stdfs = std::filesystem;

using talcite::fs::Entry;
using talcite::fs::Kind;

// Dolna krawędź ramki jak w MC (`display_total_marked_size`): `1,234 in 3 files` na środku, gdy
// coś jest zaznaczone; pusta, gdy nic. Katalogi liczą się jako wpisy, ich rozmiar to zero.
void totaled(Panel& one) {
    const std::vector<const Entry*> these = one.marked();

    if (these.empty()) {
        one.footer({});

        return;
    }

    std::uintmax_t much = 0;

    for (const Entry* each : these) much += each->size;

    std::string said = Lang::instance().get("panel", "marked", these.size() == 1 ? "one" : "many");

    for (const std::string& with : {cells::grouped(much), std::to_string(these.size())}) {
        const std::size_t at = said.find("{}");

        if (at != std::string::npos) said.replace(at, 2, with);
    }

    one.footer(said);
}

// Ukryte pliki przechodzą tylko wtedy, gdy o nie poproszono. `..` nie podlega ani temu, ani
// filtrowi — z korzenia i tak nie ma dokąd wyjść, a wyjście w górę nie jest treścią katalogu.
bool shown(const Entry& one, bool hidden) { return hidden || !one.attributes.hidden; }

// Pozycja półki pod wskazaniem mówi w wierszu stanu, czym jest: `Movie · 1995`, `Series ·
// 2001-2004`, `Episode S01E05`. Rodzaj z `Lang`, reszta z tożsamości — numer, gdy jest rodzic; lata,
// gdy są; sam rodzaj, gdy nie ma ani tego, ani tego.
std::string identified(const shelf::Item& one) {
    const Lang& said = Lang::instance();
    const shelf::Identity& who = one.card.identity;
    const std::string kind = said.get("kind", shelf::nature(who.kind).name);

    if (who.kind == shelf::Kind::season && who.number == 0) return said.get("shelf", "specials");

    // Odcinek mówi kodem, jak w nazwie pliku (L9): `Episode S01E05`, a podwójny — `S01E05-E06`.
    if (who.kind == shelf::Kind::episode && who.number.has_value() && who.parent != nullptr &&
        who.parent->number.has_value())
        return filled(said.get("shelf", "numbered"), {kind, shelf::coded(who)});

    if (who.number.has_value()) return filled(said.get("shelf", "numbered"), {kind, std::to_string(*who.number)});

    const std::string years = shelf::yeared(who.years, shelf::nature(who.kind).ranged);

    if (years.empty()) return kind;

    return filled(said.get("shelf", "dated"), {kind, years});
}

// Wiersz stanu jak w MC (`display_mini_info` przy układzie pełnym: `half type name`): nazwa
// z ukośnikiem przed katalogiem, dla `..` napis `UP--DIR`, dla dowiązania `-> cel`, nic bez
// wpisu; na półce — czym pozycja jest. Liczony po każdym ruchu w tabeli i po każdej podmianie
// treści, bo tabela nie zgłasza ruchu, gdy wskazanie zostaje na miejscu, a wpis pod nim jest
// już inny.
// Nazwa stanu soczewki w skórce i w `Lang`: `twa.state.certain`, `lens.certain`.
const char* state_name(shelf::Standing one) {
    switch (one) {
        case shelf::Standing::tidy: return "tidy";
        case shelf::Standing::certain: return "certain";
        case shelf::Standing::doubtful: return "doubtful";
        case shelf::Standing::unknown: return "unknown";
        case shelf::Standing::clashing: return "clashing";
    }

    return "unknown";
}

// Znak soczewki dla wiersza: stan pozycji, a gdy soczewka jeszcze liczy — „…" przy każdej pozycji,
// której stanu nie znamy. Wpis, który pozycją nie jest, znaku nie ma.
cells::Seen seen(const Panel& one, const Entry& entry, const shelf::Item* item) {
    cells::Seen made;

    made.judgment = one.judgment(entry.where);

    std::string name;

    if (made.judgment != nullptr) name = state_name(made.judgment->standing);
    else if (item != nullptr && one.lens_due()) name = "pending";

    if (name.empty()) return made;

    made.role = "twa.state." + name;
    made.mark = one.sign(made.role);

    return made;
}

// Wiersz stanu z soczewką: znak stanu i zdanie o tym, co Alt+U zrobiłby z pozycją — dokąd pójdzie,
// ilu ma kandydatów, że koliduje. W porządku i nieznana mówią tym, co bez soczewki.
std::string lensed_line(const Panel& one, const shelf::Judgment& judgment, std::string plain) {
    const Lang& said = Lang::instance();

    std::string mark;

    talcite::utf8::encode(one.sign(std::string{"twa.state."} + state_name(judgment.standing)), mark);

    const std::string shortcut = key_shown(said.get("command", "tidy", "shortcut"));

    switch (judgment.standing) {
        case shelf::Standing::certain:
            plain = filled(said.get("lens", "certain"), {talcite::fs::to_string(judgment.to)});
            break;
        case shelf::Standing::doubtful:
            plain = judgment.candidates > 0 ? filled(said.get("lens", "doubtful"), {std::to_string(judgment.candidates), shortcut})
                                            : filled(said.get("lens", "lonely"), {shortcut});
            break;
        case shelf::Standing::clashing: plain = filled(said.get("lens", "clashing"), {shortcut}); break;
        case shelf::Standing::tidy:
        case shelf::Standing::unknown: break;
    }

    return mark + " " + plain;
}

std::string stated(const Panel& one, bool upward) {
    // W trakcie szukania wiersz stanu pokazuje szukane po ukośniku — tak robi MC
    // (`display_mini_info` przy `quick_search.active`), i tak samo w barwie pola, nie panelu.
    if (!one.search().empty()) return "/" + one.search();

    // Na „Ten komputer" wiersz stanu mówi, gdzie miejsce leży — nazwa w kolumnie bywa słowem
    // („Pobrane"), a człowiek chce wiedzieć, dokąd wejdzie.
    if (one.computer()) {
        const Place* spot = one.place();

        return spot == nullptr ? std::string{} : talcite::fs::to_string(spot->where);
    }

    const Entry* held = one.current();

    if (held == nullptr) return {};

    if (upward && one.table()->which() == std::optional<std::size_t>{0})
        return Lang::instance().get("panel", "updir");

    if (held->kind == Kind::link && held->target)
        return "-> " + talcite::fs::to_string(*held->target);

    if (const shelf::Item* item = one.item(); item != nullptr) {
        if (const shelf::Judgment* judgment = one.judgment(); judgment != nullptr)
            return lensed_line(one, *judgment, identified(*item));

        return identified(*item);
    }

    // Wpis bez pozycji, a z wynikiem soczewki — film, którego półka nie poznała po nazwie.
    if (const shelf::Judgment* judgment = one.judgment(); judgment != nullptr)
        return lensed_line(one, *judgment, (held->kind == Kind::folder ? "/" : "") + talcite::fs::to_string(held->where.filename()));

    return (held->kind == Kind::folder ? "/" : "") + talcite::fs::to_string(held->where.filename());
}

}

// Nazwy kolumn, jakie panel zna — słownik dla okna opcji, żeby nie przepisywało tabeli.
std::vector<std::string> Panel::columns() { return cells::names(); }

// Panel to ramka z tytułem-ścieżką i tabelą w środku. Tabela jest **pusta od urodzenia** — układ
// najpierw, dane potem; wypełnia ją `hold`, a kto czyta katalog, ten jest poza panelem: panel nie
// robi wejścia-wyjścia, żeby dało się go sprawdzić bez dysku i bez pętli.
//
// W środku ramki, jak w MC, od dołu: wiersz stanu, nad nim kreska ze złączkami (dorysowuje je
// ramka po obrazie), resztę bierze tabela — stąd `BottomColumn`, a nie `Column`, który dałby tabeli
// wszystko. Wiersz stanu ma własną rolę `twa.panel.status`, bo MC maluje go `NORMAL_COLOR`,
// nie barwą ramki.
//
// **Rola idzie za ogniskiem tabeli**: `twa.panel` na co dzień, `twa.panel.focus` gdy tabela w środku
// ma ognisko — tak MC maluje tytuł czynnego panelu odwrotnie (`reverse`), a bierny zwyczajnie.
// Ramka bierze z roli linie i tło, a tytuł z roli z dopiskiem `.title`; kreska dostaje tę samą
// rolę, bo jest kawałkiem ramki. Ognisko ma tabela, nie panel, więc panel dowiaduje się o nim
// z jej zdarzeń; uchwyty nie biorą zdarzenia, żeby kto inny też mógł go słuchać.
Panel::Panel(stdfs::path where)
    : Frame(talcite::fs::to_string(where)), where_(std::move(where)),
      table_(std::make_shared<talcite::ui::Table>()),
      line_(std::make_shared<talcite::ui::Line>()),
      status_(std::make_shared<talcite::ui::Span>("")) {
    role("twa.panel");
    line_->role("twa.panel");
    status_->role("twa.panel.status");

    table_->columns(cells::Rows{cells::picked(columns_)}.headers());

    const auto column = std::make_shared<BottomColumn>();
    const auto strip = std::make_shared<Strip>();

    strip->children().add(status_);

    column->children().add(table_);
    column->children().add(line_);
    column->children().add(strip);

    children().add(column);

    (void)table_->on<talcite::ui::FocusEvent>([this](talcite::ui::FocusEvent&) {
        role("twa.panel.focus");
        line_->role("twa.panel.focus");

        return false;
    });

    (void)table_->on<talcite::ui::UnfocusEvent>([this](talcite::ui::UnfocusEvent&) {
        role("twa.panel");
        line_->role("twa.panel");

        return false;
    });

    // Ruch po tabeli kończy szukanie — strzałki dochodzą do tabeli przed panelem, więc panel
    // dowiaduje się o nich tędy. Samo przestawienie wskazania przez szukanie też tu wpada, ale
    // wtedy `search_` jest już ustawione i kończyć nie ma czego: kończymy tylko cudzy ruch.
    // **Klik w nagłówek kolumny sortuje** (U6), jak w MC: po tej kolumnie, a drugi klik na tej
    // samej — w odwrotnej kolejności. Panel nie zapisuje ustawień i nie zna drugiego panelu, więc
    // mówi `SortEvent`, a porządek obu paneli i zapis robi ekran — tą samą drogą co okno porządku.
    // Kolumny karty porządku nie mają i klik w nie nic nie robi; tabela i tak bierze klik (ognisko).
    (void)table_->on<talcite::ui::ClickEvent>([this](talcite::ui::ClickEvent& what) {
        if (computer_) return false;

        const std::optional<std::size_t> at = table_->column_under(what.where());
        const std::vector<cells::Column> laid = cells::picked(shelved_ ? shelf_columns_ : columns_);

        if (!at.has_value() || *at >= laid.size()) return false;

        const std::optional<Order> order = cells::order_of(laid[*at]);

        if (!order.has_value()) return false;

        Sort wanted = sort_;

        wanted.reverse = wanted.order == *order ? !wanted.reverse : false;
        wanted.order = *order;

        SortEvent told{wanted};

        (void)trigger(told);

        return true;
    });

    (void)table_->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        if (search_.empty()) told();
        else search({});

        return false;
    });
}


// **Katalog i jego treść wchodzą jednym wołaniem**, bo to jest jedna prawda o panelu. Osobne
// `where` zostawiało szparę, w której panel miał już nowy tytuł i nowy wpis w śladzie, a na stole
// starą treść i `upward_` policzone dla poprzedniego katalogu — niezmiennik trzymany kolejnością
// wołań, a nie budową.
//
// Wpisy wchodzą posortowane, z `..` na czele — chyba że panel stoi w korzeniu, bo z korzenia nie ma
// dokąd wyjść. Źródło wierszy czyta z `entries_` przy każdym malowaniu, więc podmiana wektora jest
// całą podmianą treści.
// Pozycje jako `optional`: pustka to „nie półka", pusty wektor to półka, na której skan niczego
// nie rozpoznał — bez tego rozróżnienia `only` na pustej półce nie miałoby czego ukrywać, a poza
// półką ukrywałoby wszystko.
void Panel::hold(stdfs::path where, std::vector<Entry> given, std::optional<std::vector<shelf::Item>> items) {
    // Soczewka mówi o katalogu, w którym ją liczono: inny katalog zaczyna bez niej, ten sam (odświeżenie)
    // trzyma dawne znaczki, dopóki nie przyjdą nowe.
    if (where != where_) {
        judgments_.clear();
        lens_due_ = false;
    }

    if (where != where_) waiting_ = 0;

    where_ = std::move(where);
    computer_ = false;
    places_.clear();
    shelved_ = items.has_value();
    items_ = items.has_value() ? std::move(*items) : std::vector<shelf::Item>{};

    // Pozycja wpisu po ścieżce — z indeksu, a nie przeszukaniem wszystkich pozycji dla każdego wpisu:
    // w bibliotece z tysiącem filmów przesianie kosztowało milion porównań ścieżek, dwa razy.
    placed_.clear();

    for (std::size_t at = 0; at < items_.size(); ++at) placed_.emplace(items_[at].path, at);

    entitle();

    trail_.went(where_);

    // `..` jest zawsze, także w korzeniu: z korzenia nośnika i z udziału prowadzi na „Ten komputer"
    // (`above` daje wtedy pustą ścieżkę), jak w Eksploratorze. Dawniej w korzeniu `..` nie było
    // i z `C:\` nie dało się dojść do `D:\` inaczej niż z wiersza polecenia, który liter nie bierze.
    upward_ = !where_.empty();

    sorted(given.begin(), given.end(), sort_);

    if (upward_) {
        Entry up;

        up.where = above(where_);
        up.kind = Kind::folder;
        up.reach = Kind::folder;

        given.insert(given.begin(), std::move(up));
    }

    // Całość zostaje w `whole_`, a na stół idzie to, co przechodzi przez filtr — zmiana filtra
    // sięga wtedy po całość bez czytania dysku. `..` nie podlega filtrowi.
    whole_ = std::move(given);

    sift();
}

// **„Ten komputer" jako treść panelu**: pusta ścieżka, miejsca zamiast wpisów. Panel zostaje
// panelem — ramka, tabela, wiersz stanu, ślad wędrówki — tylko wiersze idą z miejsc, a wpisów
// nie ma, więc wszystko, co działa na wpisach (F3–F8, zaznaczanie, filtr, porządek), nie ma tu
// na czym działać, bez osobnych straży. Wskazanie staje na miejscu, w którym leży `focus` —
// najgłębszym, bo dysk `D:\` i biblioteka `D:\Filmy` to dwa miejsca, a wyszliśmy z biblioteki.
void Panel::hold(std::vector<Place> given, const stdfs::path& focus) {
    judgments_.clear();
    lens_due_ = false;
    where_.clear();
    computer_ = true;
    shelved_ = false;
    upward_ = false;
    items_.clear();
    placed_.clear();
    whole_.clear();
    entries_.clear();
    lows_.clear();
    places_ = std::move(given);

    trail_.went(where_);

    spread(focus);
}

// Miejsca na stół; wskazanie na tym, w którym leży `focus`, albo na czele.
void Panel::spread(const stdfs::path& focus) {
    title(Lang::instance().get("places", "title"));

    table_->columns(cells::place_headers());

    table_->source(
        [this](std::size_t which, std::size_t most) {
            std::vector<talcite::ui::TableRow> made;

            for (std::size_t at = which; at < places_.size() && made.size() < most; ++at)
                made.push_back(cells::place_row(places_[at]));

            return made;
        },
        places_.size());

    std::optional<std::size_t> best;
    std::size_t deepest = 0;

    for (std::size_t at = 0; at < places_.size(); ++at) {
        if (!within(focus, places_[at].where)) continue;

        const auto depth = static_cast<std::size_t>(std::distance(places_[at].where.begin(), places_[at].where.end()));

        if (!best.has_value() || depth > deepest) {
            best = at;
            deepest = depth;
        }
    }

    if (best.has_value()) table_->which(*best);

    search_.clear();
    status_->role("twa.panel.status");
    told();

    footer({});
}

// Szczegóły miejsca, które doszły z puli — po ścieżce i rodzaju, bo ta sama ścieżka bywa nośnikiem
// i biblioteką naraz (`/` na Linuksie). Wskazanie i reszta zostają. Panel w katalogu miejsc nie ma,
// więc spóźnione szczegóły nie mają czego zmienić.
void Panel::detailed(const Place& one) {
    for (Place& mine : places_)
        if (mine.group == one.group && mine.where == one.where) mine = one;

    table_->refresh();

    told();
}

const Place* Panel::place() const {
    if (!computer_) return nullptr;

    const std::optional<std::size_t> which = table_->which();

    return which && *which < places_.size() ? &places_[*which] : nullptr;
}

// Panel, który jeszcze nic nie trzyma, a już wie, dokąd idzie — na starcie, gdy wolny udział
// sieciowy odpowiada sekundami. Tytuł mówi dokąd, wiersz stanu, że czekamy; treść i ślad przyjdą
// z `hold`, więc `where()` zostaje, jakie było.
void Panel::expect(const stdfs::path& where) {
    title(talcite::fs::to_string(where));

    status_->text(Lang::instance().get("panel", "reading"));
}

// **Skrzynka czeka** (S2): tytuł panelu stojącego w skrzynce mówi, ile zmian czeka na zgodę. Liczbę
// podaje ekran po przejrzeniu skrzynki; wejście do innego katalogu ją zdejmuje (`hold`).
void Panel::waiting(std::size_t much) {
    waiting_ = much;

    if (!computer_ && !where_.empty()) entitle();
}

// Znacznik stoi przed ścieżką: długą ścieżkę ramka ucina z prawej, a to, ile czeka, ma być widać zawsze.
void Panel::entitle() {
    std::string made = talcite::fs::to_string(where_);

    if (waiting_ > 0) made = filled(Lang::instance().get("mail", "waiting"), {std::to_string(waiting_)}) + " " + made;

    title(std::move(made));
}

// Ślad z poprzedniego uruchomienia — podaje go ekran z zapisanego stanu.
void Panel::trail(std::vector<stdfs::path> given) { trail_.laid(std::move(given)); }

// Nazwy wierszy tak, jak je widać — po nich szuka szybkie szukanie, także na „Ten komputer".
std::vector<std::string> Panel::spoken() const {
    std::vector<std::string> made;

    if (computer_) {
        for (const Place& one : places_) {
            std::string name = cells::place_name(one);

            if (!name.empty() && name.front() == '/' && one.group == Place::Group::folder) name.erase(0, 1);

            made.push_back(lowered(name));
        }

        return made;
    }

    for (const Entry& one : entries_) made.push_back(lowered(talcite::fs::to_string(one.where.filename())));

    return made;
}

// Przesianie całości na stół i wszystko, co z niego wynika: tabela, zaznaczenie, wskazanie, wiersz
// stanu i stopka. **Jedyna droga, którą treść trafia do tabeli** — dlatego `..` obsługiwane jest tu
// raz, a nie w każdym ustawiaczu z osobna, i dlatego porządek, filtr i ukrycie nie muszą już
// wracać przez `hold` z kopią całości.
void Panel::sift() {
    // Zaznaczenie **i wskazanie** przeżywają przesianie po nazwach, jak w MC przez odświeżenie
    // (`panel_set_current_by_name`): numery wierszy znaczą po podmianie co innego, nazwy to samo.
    // Zbieramy je, zanim tabela je zapomni — `Table::source` czyści `chosen()` i stawia wskazanie
    // na zerze. Nazwa wystarcza za ścieżkę, bo wszystko, co tu stoi, leży w jednym katalogu.
    std::unordered_set<std::string> kept;

    for (const Entry* each : marked()) kept.insert(talcite::fs::to_string(each->where.filename()));

    const Entry* held = current();
    const std::string current_name = held != nullptr ? talcite::fs::to_string(held->where.filename()) : std::string{};

    entries_.clear();
    lows_.clear();

    // Na półce z `only` zostają tylko wpisy z pozycją — po ścieżce, jak `item()`; `..` zawsze.
    const auto recognized = [this](const Entry& one) { return !only_ || !shelved_ || placed(one.where) != nullptr; };

    for (std::size_t at = 0; at < whole_.size(); ++at)
        if ((upward_ && at == 0) ||
            (passed(whole_[at], filter_) && shown(whole_[at], hidden_) && recognized(whole_[at])))
            entries_.push_back(whole_[at]);

    // Kolumny liczone przy każdym przesianiu, bo katalog mógł wejść na półkę albo z niej zejść;
    // pozycja wpisu dopasowana raz, po ścieżce, żeby wiersz nie szukał jej przy każdym malowaniu.
    const auto rows = std::make_shared<const cells::Rows>(cells::picked(shelved_ ? shelf_columns_ : columns_));
    const auto linked = std::make_shared<std::vector<const shelf::Item*>>(entries_.size(), nullptr);

    for (std::size_t at = 0; at < entries_.size(); ++at) (*linked)[at] = placed(entries_[at].where);

    table_->columns(rows->headers());

    table_->source(
        [this, rows, linked](std::size_t which, std::size_t most) {
            std::vector<talcite::ui::TableRow> made;

            for (std::size_t at = which; at < entries_.size() && made.size() < most; ++at) {
                const shelf::Item* item = at < linked->size() ? (*linked)[at] : nullptr;

                made.push_back(rows->row(entries_[at], item, upward_ && at == 0, seen(*this, entries_[at], item)));
            }

            return made;
        },
        entries_.size());

    for (std::size_t at = upward_ ? 1 : 0; at < entries_.size(); ++at)
        if (kept.contains(talcite::fs::to_string(entries_[at].where.filename()))) table_->chosen().add(at);

    // Wpis, który zniknął, zostawia wskazanie na czele — MC schodzi wtedy na sąsiada, ale to
    // wymaga pamiętania, który był sąsiadem, a nie tylko nazwy.
    if (!current_name.empty())
        for (std::size_t at = 0; at < entries_.size(); ++at)
            if (talcite::fs::to_string(entries_[at].where.filename()) == current_name) {
                table_->which(at);

                break;
            }

    told();

    totaled(*this);
}


// Zmiana porządku przesortowuje to, co panel trzyma, **w miejscu** — bez czytania dysku i bez
// kopiowania całości. `..` stoi na czele i nie sortuje się, więc porządek obejmuje resztę.
// Wskazanie zostaje na tym samym wpisie, bo `sift` odkłada je z powrotem po nazwie.
void Panel::sort(Sort given) {
    sort_ = given;

    if (whole_.empty()) return;

    sorted(whole_.begin() + (upward_ ? 1 : 0), whole_.end(), sort_);

    sift();
}

// Zmiana filtra przesiewa całość, bez dysku; wskazanie zostaje na tym samym wpisie, jeśli
// przeszedł — a gdy nie przeszedł, na pierwszym.
void Panel::filter(Filter given) {
    filter_ = std::move(given);

    if (whole_.empty()) return;

    sift();
}

// Zaznaczone wpisy w kolejności ze stołu; `..` nigdy, choćby ktoś je zaznaczył z zewnątrz.
std::vector<const Entry*> Panel::marked() const {
    std::vector<const Entry*> made;

    for (const std::size_t at : table_->chosen().all())
        if (at < entries_.size() && !(upward_ && at == 0)) made.push_back(&entries_[at]);

    return made;
}

// `+` i `-` z MC: po wzorcu, tymi samymi regułami, co filtr — katalogi omija, gdy `only`.
void Panel::mark(const Filter& how, bool on) {
    for (std::size_t at = upward_ ? 1 : 0; at < entries_.size(); ++at) {
        const Entry& one = entries_[at];

        // Filtr przepuszcza katalogi zawsze przy `only`; zaznaczanie ma je wtedy **omijać**.
        if (how.only && one.kind == Kind::folder) continue;

        if (!passed(one, how)) continue;

        if (on) table_->chosen().add(at);
        else table_->chosen().remove(at);
    }

    table_->refresh();

    totaled(*this);
}

// Ukrycie przesiewa całość, bez dysku — jak filtr, i tą samą drogą.
void Panel::hidden(bool given) {
    if (hidden_ == given) return;

    hidden_ = given;

    if (whole_.empty()) return;

    sift();
}

// Wykazy kolumn poza półką i na półce — jak `hidden`: panel ustawień nie zna, ekran podaje mu je
// z `panel.columns` i `shelf.columns`. Zmiana przesiewa od razu, więc ekran po opcjach nie musi
// czytać katalogów na nowo. Bez wykazu panel ma trzy kolumny z MC.
void Panel::columns(std::vector<std::string> plain, std::vector<std::string> shelved) {
    if (columns_ == plain && shelf_columns_ == shelved) return;

    columns_ = std::move(plain);
    shelf_columns_ = std::move(shelved);

    reword();
}

// Po zmianie języka: nagłówki kolumn, `UP--DIR` i `SUB-DIR`, wiersz stanu i suma zaznaczonych biorą
// się z `Lang` przy przesianiu, więc panel przesiewa to, co trzyma — bez dysku. Panel języka nie zna;
// woła go ekran, gdy `Lang` już mówi nowym.
void Panel::reword() {
    if (computer_) {
        const Place* held = place();

        spread(held != nullptr ? held->where : stdfs::path{});

        return;
    }

    if (whole_.empty()) {
        table_->columns(cells::Rows{cells::picked(columns_)}.headers());

        return;
    }

    sift();
}

// Tylko pozycje półki — jak `hidden`: przełącznik na panelu, ekran ustawia go z ustawień
// (`shelf.only`) na oba panele. Poza półką nic nie zmienia, więc i przesiewać nie ma czego.
void Panel::only(bool given) {
    if (only_ == given) return;

    only_ = given;

    if (whole_.empty() || !shelved_) return;

    sift();
}

// Szukanie: wskazanie skacze na pierwszy wpis, którego nazwa zaczyna się od wpisanego — bez
// wielkości liter, bo tak szuka MC i tak szuka człowiek. Nic pasującego zostawia wskazanie tam,
// gdzie było; pusty napis kończy szukanie i wiersz stanu wraca do bieżącego wpisu.
// Nazwy małymi literami liczą się raz na przesianie, przy pierwszym szukaniu — dawniej przy każdym
// klawiszu, dla wszystkich wpisów. Napis, który tylko urósł o znak, szuka od bieżącego trafienia:
// wszystko, co pasuje do dłuższego, pasuje i do krótszego, a pierwsze takie stoi tam, gdzie wskazanie.
void Panel::search(std::string given) {
    const std::string wanted = lowered(given);
    const bool longer = !search_.empty() && given.size() > search_.size() && given.starts_with(search_);

    const std::size_t rows = computer_ ? places_.size() : entries_.size();

    if (lows_.size() != rows) lows_ = spoken();

    // Ruch wywołany samym szukaniem nie ma go kończyć, a kończy je każdy inny ruch po tabeli —
    // dlatego na czas przestawienia wskazania `search_` jest puste. **Skutku to nie zmienia**
    // (napis i tak wchodzi niżej, więc uchwyt niczego by nie zepsuł), tylko oszczędza wołanie
    // `search` w środku `search` — i dlatego nie ma na to kontrprzykładu.
    search_.clear();

    const std::size_t first = upward_ ? 1 : 0;
    const std::size_t from = longer && table_->which().has_value() ? std::max(first, *table_->which()) : first;

    if (!wanted.empty())
        for (std::size_t at = from; at < lows_.size(); ++at)
            if (lows_[at].starts_with(wanted)) {
                table_->which(at);

                break;
            }

    search_ = std::move(given);

    status_->role(search_.empty() ? "twa.panel.status" : "twa.input");
    told();
}

// `*` z MC: odwrócenie zaznaczenia wszystkich poza `..`.
void Panel::invert() {
    for (std::size_t at = upward_ ? 1 : 0; at < entries_.size(); ++at) {
        if (table_->chosen().contains(at)) table_->chosen().remove(at);
        else table_->chosen().add(at);
    }

    table_->refresh();

    totaled(*this);
}

const Entry* Panel::current() const {
    const std::optional<std::size_t> which = table_->which();

    return which && *which < entries_.size() ? &entries_[*which] : nullptr;
}

// **Co stoi pod wskazaniem — w jednej sztuce**, dla szybkiego podglądu i Info (U6), które stoją
// w miejscu drugiego panelu i panelu nie znają. Kopia, nie wskaźniki: treść panelu podmienia się
// przy każdym odczycie katalogu, a podgląd czyta swoje na puli, długo po tej chwili.
Pointed Panel::pointed() const {
    Pointed made;

    if (const Place* spot = place()) made.place = *spot;

    if (const Entry* held = current()) made.entry = *held;

    if (const shelf::Item* one = item()) made.item = *one;

    made.state = stated(*this, upward_);
    made.upward = upward_ && table_->which() == std::optional<std::size_t>{0} && !computer_;

    return made;
}

// **Nagłówek mówi, jak panel stoi** (U6): kolumna porządku niesie znak kierunku ze skórki
// (`twa.panel.sort.up` i `.down`, jak `sort-sign-up` w MC — przed tytułem), a nazwa — wzorzec
// filtra w nawiasach, dopóki filtr działa; inaczej katalog z odsianymi plikami wygląda na niepełny.
// Liczone przy malowaniu, bo dopiero wtedy znana jest skórka, a porządek i filtr zmieniają się bez
// przesiewania nagłówków. Tabela dostaje nowe kolumny tylko przy różnicy — inaczej każda klatka
// liczyłaby wiersze od nowa.
talcite::View Panel::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    if (!computer_) {
        const std::vector<cells::Column> laid = cells::picked(shelved_ ? shelf_columns_ : columns_);

        std::vector<talcite::ui::TableColumn> heads = cells::Rows{laid}.headers();

        for (std::size_t at = 0; at < laid.size() && at < heads.size(); ++at) {
            if (cells::order_of(laid[at]) == sort_.order) {
                std::string sign;

                talcite::utf8::encode(skin().glyph(sort_.reverse ? "twa.panel.sort.down" : "twa.panel.sort.up"), sign);

                heads[at].title = sign + heads[at].title;
            }

            if (laid[at] == cells::Column::name && !filter_.pattern.empty())
                heads[at].title += " [" + filter_.pattern + "]";
        }

        const std::vector<talcite::ui::TableColumn>& now = table_->columns();

        const bool same = now.size() == heads.size() &&
                          std::equal(now.begin(), now.end(), heads.begin(), [](const auto& one, const auto& two) {
                              return one.title == two.title && one.wide == two.wide && one.justify == two.justify;
                          });

        if (!same) table_->columns(std::move(heads));
    }

    return Frame::paint(given, seen);
}

// Wiersz stanu na nowo i wieść, że wskazanie mogło się zmienić — jedno miejsce, bo każda zmiana
// wiersza stanu (ruch, nowa treść, wynik soczewki, szukanie) to dokładnie te chwile, w których
// podgląd obok ma spojrzeć jeszcze raz. Kto słucha, porównuje sam; panel nie wie, kto patrzy.
void Panel::told() {
    status_->text(stated(*this, upward_));

    PointedEvent what;

    (void)trigger(what);
}

// Wpisy, na których idzie czynność, jak w MC: zaznaczone, a bez zaznaczenia ten pod wskazaniem.
// Nigdy `..` — zaznaczone go nie zawierają (`marked`), a wskazanie na nim nie daje nic. Wiedza
// o `..` jest tu, bo tylko panel wie, czy pierwszy wiersz nim jest (`upward_`); ekran odtwarzał ją
// wcześniej po ścieżce.
std::vector<const Entry*> Panel::targets() const {
    std::vector<const Entry*> made = marked();

    if (!made.empty()) return made;

    const Entry* held = current();

    if (held != nullptr && !(upward_ && table_->which() == std::optional<std::size_t>{0})) made.push_back(held);

    return made;
}

// Pozycja półki pod wskazaniem — dopasowana po ścieżce wpisu, bo tyle panel wie o pozycjach:
// skan zobaczył ten sam katalog, co odczyt, więc wpis i pozycja mają tę samą ścieżkę. Pliki,
// których półka nie rozpoznaje, dają nic; `..` też, bo jego ścieżka to katalog nad — a pozycje
// leżą pod. Osobna straż na `..` była równoważnym mutantem i wypadła.
const shelf::Item* Panel::item() const {
    const Entry* held = current();

    return held == nullptr ? nullptr : placed(held->where);
}

// **Soczewka** (L4): liczenie w toku. Pozycje bez znanego stanu dostają „…", a dawne znaczki tego
// samego katalogu zostają, dopóki nie przyjdą nowe.
void Panel::lensed() {
    lens_due_ = true;

    table_->refresh();
}

// Wynik soczewki dla katalogu, który panel trzyma. Ścieżki planu są względne wobec korzenia
// biblioteki, a soczewka liczy się w korzeniu — wiersz to pierwszy człon ścieżki. Kilka pozycji pod
// jednym wierszem (worek z dwoma filmami) daje stan najpilniejszy: kolizja, do potwierdzenia,
// nieznana, pewna, w porządku.
void Panel::judged(std::vector<shelf::Judgment> given) {
    lens_due_ = false;
    judgments_.clear();

    const auto urgency = [](shelf::Standing one) {
        switch (one) {
            case shelf::Standing::clashing: return 0;
            case shelf::Standing::doubtful: return 1;
            case shelf::Standing::unknown: return 2;
            case shelf::Standing::certain: return 3;
            case shelf::Standing::tidy: return 4;
        }

        return 4;
    };

    for (shelf::Judgment& one : given) {
        if (one.from.empty()) continue;

        const bool inside = std::next(one.from.begin()) != one.from.end();
        const std::string row = talcite::fs::to_string(*one.from.begin());

        // Pozycja w środku katalogu-wiersza mówi o nim stanem, ale nie tożsamością ani celem.
        if (inside) {
            one.identity.reset();
            one.candidates = 0;
            one.to = one.from.parent_path();
        }

        const auto found = judgments_.find(row);

        if (found == judgments_.end()) judgments_.emplace(row, std::move(one));
        else if (urgency(one.standing) < urgency(found->second.standing)) found->second = std::move(one);
    }

    table_->refresh();

    if (search_.empty()) told();
}

const shelf::Judgment* Panel::judgment(const stdfs::path& where) const {
    if (judgments_.empty() || where.parent_path() != where_) return nullptr;

    const auto found = judgments_.find(talcite::fs::to_string(where.filename()));

    return found == judgments_.end() ? nullptr : &found->second;
}

// Znak ze skórki, którą panel nosi — dla soczewki, która rysuje znaki stanu w komórkach tabeli.
char32_t Panel::sign(std::string_view key) const { return skin().glyph(key); }

// `..` straży nie potrzebuje: jego ścieżka to katalog wyżej, a nie wpis tego katalogu.
const shelf::Judgment* Panel::judgment() const {
    const Entry* held = current();

    return held == nullptr ? nullptr : judgment(held->where);
}

const shelf::Item* Panel::placed(const stdfs::path& where) const {
    const auto found = placed_.find(where);

    return found == placed_.end() ? nullptr : &items_[found->second];
}

// Waga pojemnika, która doszła po skanie (`Panels::Scales`). Pozycja po ścieżce, jak w `item()`.
// Tabela pamięta pokazane wiersze, więc czyta je na nowo — kolumna rozmiaru pokazuje wagę.
void Panel::weighed(const stdfs::path& item, std::uintmax_t size) {
    const auto found = placed_.find(item);

    if (found == placed_.end()) return;

    items_[found->second].size = size;

    table_->refresh();
}

// Enter na katalogu **ogłasza się zdarzeniem**, a nie wywołaniem zwrotnym — tak samo jak
// `Button::pick` i `ListItem::pick` w talcite, i z tego samego powodu, który stoi tam w komentarzu:
// wywołanie zwrotne omijało cały mechanizm i było jedynym miejscem, gdzie zdarzenia nie było widać.
// `PickEvent` bąbelkuje, więc ekran słuchałby jednym uchwytem, choćby paneli było więcej,
// a `Event::target()` mówi który; ścieżki nieść nie trzeba, bo panel odpowiada `entry()`.
//
// Odsiew plików zostaje **tutaj**: prosi tylko katalog, bo tylko o katalog panel umie poprosić —
// także dowiązanie, które do katalogu prowadzi (`reach`), jak w MC.
// Gdy Enter na pliku dostanie znaczenie, warunek przeniesie się do ekranu — to jedna linijka.
void Panel::pick() {
    if (computer_) {
        if (place() == nullptr) return;

        talcite::ui::PickEvent one;

        (void)trigger(one);

        return;
    }

    const Entry* held = current();

    if (held == nullptr || (held->kind != Kind::folder && held->reach != Kind::folder)) return;

    talcite::ui::PickEvent one;

    (void)trigger(one);
}

// Litera, cyfra, kropka i podkreślenie zaczynają i przedłużają szukanie; Backspace skraca, a pusty
// napis i Esc je kończą. **Znaków `+`, `-` i `*` tu nie ma**: w MC zaznaczają, a zaznaczanie jest
// starsze niż szukanie i bardziej odruchowe. MC zaczyna szukanie Ctrl+S, bo litery należą tam do
// wiersza polecenia — nasz wiersz polecenia liter jeszcze nie bierze, a gdy weźmie, wróci i to.
namespace {

bool seekable(char32_t one) {
    return one == U'.' || one == U'_' ||
           (one < 128 && std::isalnum(static_cast<int>(one)) != 0) || one > 127;
}

}

// Insert przełącza zaznaczenie bieżącego wpisu i schodzi o wiersz, jak w MC; `..` się nie
// zaznacza, ale zejście jest.
bool Panel::handle(talcite::ui::KeyEvent& what) {
    const talcite::ui::Mods mods = what.mods();

    if (!mods.ctrl && !mods.alt) {
        if (what.key().code() == talcite::ui::Code::escape && !search_.empty()) {
            search({});

            return true;
        }

        if (what.key().code() == talcite::ui::Code::backspace && !search_.empty()) {
            std::string said = search_;

            while (!said.empty() && (static_cast<unsigned char>(said.back()) & 0xc0) == 0x80)
                said.pop_back();

            if (!said.empty()) said.pop_back();

            search(std::move(said));

            return true;
        }

        if (const char32_t letter = what.key().letter(); letter != 0 && seekable(letter)) {
            std::string said = search_;

            talcite::utf8::encode(letter, said);

            search(std::move(said));

            return true;
        }
    }

    if (what.key() == talcite::ui::Code::insert) {
        const std::optional<std::size_t> which = table_->which();

        if (!which.has_value()) return true;

        if (!computer_ && !(upward_ && *which == 0)) {
            if (table_->chosen().contains(*which)) table_->chosen().remove(*which);
            else table_->chosen().add(*which);

            totaled(*this);
        }

        table_->step(1);

        return true;
    }

    if (what.key() != talcite::ui::Code::enter) return Frame::handle(what);

    pick();

    return true;
}

// **Dwuklik na wierszu to Enter** (U5): tabela przepuszcza go tylko z wiersza danych i stawia ten
// wiersz bieżącym, a panel naciska Enter tą samą drogą co klawiatura — przez korzeń do ogniska,
// czyli do tej tabeli. Wejście do katalogu, uruchomienie pliku, `..` i miejsce z „Ten komputer"
// idą wtedy dokładnie tak, jak po Enterze, bez drugiego zapisu tego, co Enter znaczy.
bool Panel::handle(talcite::ui::DoubleClickEvent& what) {
    if (what.button() != talcite::ui::Mouse::left || root() == nullptr) return true;

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    (void)root()->dispatch(enter);

    return true;
}

}
