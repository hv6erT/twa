#include "twa/editscreen.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/message.hpp"
#include "talcite/stack.hpp"
#include "twa/event.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "twa/roster.hpp"
#include "twa/settings.hpp"
#include "finder.hpp"
#include "filewindow.hpp"
#include "strokes.hpp"
#include "dialogs.hpp"
#include "promises.hpp"

namespace twa::ui {

// **Edytor jako osobny ekran**, jak mcedit w MC: własny korzeń z zasłonami, paskiem klawiszy,
// paskiem menu i oknami. Panele leżą w innym korzeniu i EditScreen ich nie zna — mówi, co się stało
// (`DoneEvent` po ostatnim oknie, `SavedEvent` po zapisie), a który ekran widać, wie tylko `Term`.
//
// **Każdy plik ma swoje okno** (`talcite::ui::Windows`), tak jak w mcedicie. Okno jest domyślnie
// pełne i wtedy jego ramka nie ma krawędzi — widać sam tekst i wiersz stanu, dokładnie jak przy
// jednym pliku. `Fullscreen` z menu zdejmuje pełnię i okno dostaje ramkę z nazwą pliku oraz
// miejsce schodkiem, żeby dwa nie stanęły dokładnie na sobie.
//
// Układ stały od urodzenia: zasłony → legenda → stos, a w nim pasek menu (→ okna → ramka →
// kartka) i nad nim ikony pełnego okna.
//
// Pliki edytora: okno pliku z oprawą (`window.cpp`), szukanie (`finder.cpp`) i jedna tabela
// czynności, z której budują się menu, pasek i klawisze (`strokes.cpp`). **Części mówią
// zdarzeniami**, nie wołają podanych funkcji: okno ogłasza `FlipEvent`, `ShutEvent`, `LostEvent`,
// `SavedEvent` i `UnsavedEvent`, a ekran rejestruje się na nie w konstruktorze. Ekran z kolei
// ogłasza `DoneEvent`, gdy odszedł, i `StayEvent`, gdy miał odejść, a zostaje.

namespace {

// Ustawienia edytora na stronę talcite: zawijanie długich wierszy i pasek przewijania z boku —
// oba ma `Page`, twa tylko podaje wartości.
void tuned(talcite::ui::Editor& page, const Settings& mine) {
    page.wrapped(mine.get<bool>("editor", "wrap"));
    page.scrollbar(mine.get<bool>("editor", "scrollbar"));
}

}

// Ekran edytora: zasłony, legenda, pasek menu i okna — po jednym na plik (`FileWindow`).
struct EditScreen::Held {
    // Co ma się stać z oknem po zgodzie — i po zapisie, gdy padło „Yes". Jeden zamiar naraz, bo
    // pytanie jest modalne. Zamiar zamiast podanej funkcji: pytanie, zapis i jego wynik to
    // zdarzenia, a ekran pamięta tylko, do czego zmierzał.
    enum class Aim : std::uint8_t { none, close, leave };

    EditScreen& owner;
    const Settings& settings;

    // Jeden schowek na wszystkie okna: wycięte w jednym wkleja się w drugim. Podany z zewnątrz,
    // żeby próby nie sięgały do schowka systemowego.
    talcite::Seam<talcite::Clipboard> clipboard;

    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<talcite::ui::Legend> legend = std::make_shared<talcite::ui::Legend>();
    std::shared_ptr<talcite::ui::Menubar> menubar = std::make_shared<talcite::ui::Menubar>();
    std::shared_ptr<talcite::ui::Windows> windows = std::make_shared<talcite::ui::Windows>();
    std::shared_ptr<talcite::ui::Stack> top = std::make_shared<talcite::ui::Stack>();

    std::vector<std::shared_ptr<FileWindow>> files;

    Finder finder{modals};

    std::weak_ptr<FileWindow> aimed;
    Aim aim = Aim::none;

    Held(EditScreen& given, const Settings& read, talcite::Seam<talcite::Clipboard> kept)
        : owner(given), settings(read), clipboard(std::move(kept)) {}

    // Sposób zapisu z `editor.save` — okno pliku ustawień nie zna, dostaje sposób.
    [[nodiscard]] Rewrite::Way way() const { return Rewrite::way_of(settings.get<std::string>("editor", "save")); }

    // Bieżące okno; przy urodzeniu jest jedno, a ostatnie nigdy nie znika bez odejścia ekranu.
    [[nodiscard]] FileWindow& current() const {
        const talcite::ui::Window* now = windows->current();

        for (const std::shared_ptr<FileWindow>& one : files)
            if (one.get() == now) return *one;

        return *files.front();
    }

    // Numer okna na liście albo nic — okno, które zeszło z listy, nie udaje pierwszego.
    [[nodiscard]] std::optional<std::size_t> which(const FileWindow& one) const {
        for (std::size_t at = 0; at < files.size(); ++at)
            if (files[at].get() == &one) return at;

        return std::nullopt;
    }

    // Okno, od którego przyszło zdarzenie — albo nic, gdy już go nie ma na liście.
    [[nodiscard]] std::shared_ptr<FileWindow> from(const talcite::ui::Event& what) const {
        for (const std::shared_ptr<FileWindow>& one : files)
            if (static_cast<talcite::ui::Handler*>(one.get()) == what.target()) return one;

        return nullptr;
    }

    // Tryb strzałek na bieżącym oknie. Pełne okno nie ma czego przesuwać — jak w mcedicie, gdzie
    // pełnia wyłącza tryb. Okno wie o trybie od jego początku do zamknięcia zasłony, jakkolwiek do
    // niego doszło — i z tego liczy barwę ramki.
    void gripped(Grip::How how) {
        const std::optional<std::size_t> at = which(current());

        if (!at) return;

        const std::shared_ptr<FileWindow> kept = files[*at];

        if (kept->full()) return;

        const auto grip = std::make_shared<Grip>(kept, how);
        const std::weak_ptr<FileWindow> watched = kept;

        (void)grip->on<talcite::ui::CloseEvent>([watched](talcite::ui::CloseEvent&) {
            if (const std::shared_ptr<FileWindow> window = watched.lock()) window->gripped(false);

            return false;
        });

        kept->gripped(true);
        modals->open(grip);
    }

    // Nowe okno z pustą kartką. Kliknięcie w tekst podnosi okno — samo okno kliknięcia w treść nie
    // widzi, bo bierze je treść.
    FileWindow& opened() {
        const auto one = std::make_shared<FileWindow>(modals, clipboard);

        const std::weak_ptr<FileWindow> clicked = one;

        (void)one->draft()->on<talcite::ui::ClickEvent>([clicked](talcite::ui::ClickEvent&) {
            if (const std::shared_ptr<FileWindow> window = clicked.lock()) window->raise();

            return false;
        });

        files.push_back(one);
        windows->open(one);

        tuned(*one->draft()->editor(), settings);

        return *one;
    }

    // Zdjęcie okna: samo okno z pojemnika i wpis z listy. Ostatniego się tak nie zdejmuje —
    // ekran bez okna nie miałby czego pokazać, więc zamknięcie ostatniego jest odejściem ekranu.
    void dropped(FileWindow& one) {
        const std::optional<std::size_t> at = which(one);

        if (!at) return;

        const std::shared_ptr<FileWindow> kept = files[*at];

        files.erase(files.begin() + static_cast<std::ptrdiff_t>(*at));
        windows->close(*kept);
    }

    // Zamiar wobec okna: bez niezapisanych zmian idzie od razu, z nimi — przez pytanie. Zamiar, który
    // już trwa (pytanie otwarte albo zapis po „Yes" w toku), nie ustępuje drugiemu: F10 w trakcie
    // nie robi nic, a pierwszy skończy się `DoneEvent` albo `StayEvent`. Okno, które zapisuje bez
    // żadnego zamiaru, nie da się zamknąć ani opuścić teraz: ekran zostaje i mówi to (`StayEvent`),
    // żeby ten, kto czekał na odejście, nie czekał w nieskończoność.
    void intended(FileWindow& one, Aim wanted) {
        if (aim != Aim::none && !aimed.expired()) return;

        if (one.draft()->editor()->busy()) {
            stayed();

            return;
        }

        if (!held(*one.draft()) || !one.draft()->editor()->dirty()) {
            proceeded(one, wanted);

            return;
        }

        one.raise();

        const std::optional<std::size_t> at = which(one);

        if (!at) return;

        aimed = files[*at];
        aim = wanted;

        asked();
    }

    // Pytanie o niezapisane zmiany, jak w MC — i to jedyne, w którym „nie" znaczy „wyjdź, tracąc",
    // a Esc znaczy „zostań". **Co dalej, rozstrzyga zamknięcie okna** (`Question` niesie klucz
    // przycisku) — jedno miejsce dla trzech przycisków i dla Esc. Odpowiedź dotyczy okna, o które
    // pytano (`aimed`), a nie tego, które jest bieżące, gdy pada: pytanie nie trzyma ekranu
    // w miejscu, bo F4 w panelach podnosi inne okno.
    void asked() {
        const Lang& said = Lang::instance();

        const auto one = std::make_shared<Question>(said.get("edit", "title"), said.get("edit", "changed"), true,
                                                    std::vector<const char*>{"yes", "no", "cancel"});
        const std::weak_ptr<Question> weak = one;

        (void)one->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
            const auto kept = weak.lock();

            answered(kept && kept->changed() ? kept->value() : std::string{});

            return false;
        });

        modals->open(one);
    }

    void answered(const std::string& reply) {
        const std::shared_ptr<FileWindow> window = aimed.lock();

        if (!window || (reply != "yes" && reply != "no")) {
            stayed();

            return;
        }

        // „Yes": zamiar czeka na wynik zapisu — `SavedEvent` albo `UnsavedEvent` z tego okna.
        if (reply == "yes") {
            window->write(way());

            return;
        }

        proceeded(*window, aim);
    }

    // Zgoda padła (albo nie było o co pytać): zamknięcie zdejmuje okno, a ostatnie kończy ekran;
    // odejście zdejmuje okna **po kolei**, od ostatniego otwartego, i każde pyta o swoje.
    void proceeded(FileWindow& one, Aim wanted) {
        aimed.reset();
        aim = Aim::none;

        if (files.size() == 1) {
            finished();

            return;
        }

        dropped(one);

        if (wanted == Aim::leave) intended(*files.back(), Aim::leave);
    }

    // Ekran zostaje: zamiar przepada, a kto czekał na odejście, słyszy `StayEvent`.
    void stayed() {
        aimed.reset();
        aim = Aim::none;

        StayEvent what;

        (void)owner.trigger(what);
    }

    // Odejście ekranu — zawsze z ostatniego okna: czytanie urwane (jak w podglądzie; plik, który
    // dojdzie po odejściu, nie ma prawa wrócić na kartkę), kartka pusta i `DoneEvent`. Ekran nie
    // zdejmuje się sam z listy ekranów, bo nie wie, że na jakiejś stoi.
    void finished() {
        files.front()->unread();
        files.front()->draft()->clear();

        DoneEvent what;

        (void)owner.trigger(what);
    }
};

EditScreen::EditScreen(const Settings& settings, talcite::Seam<talcite::Clipboard> clipboard)
    : kept_(std::make_unique<Held>(*this, settings, std::move(clipboard))) {
    Held& held = *kept_;

    held.menubar->keys().add(talcite::ui::Key{talcite::ui::Code::f9});
    held.menubar->content(held.windows);
    held.top->children().add(held.menubar);
    held.top->children().add(std::make_shared<WindowIcons>(held.windows));
    held.legend->content(held.top);

    // Okno zasłon nad wszystkim: komunikat zakrywa także pasek klawiszy, jak w MC.
    held.modals->content(held.legend);

    children().add(held.modals);

    // Ekran rejestruje się na to, co ogłaszają jego części. Ikony i dwuklik działają na oknie,
    // które przed chwilą podniosły, czyli na bieżącym — tak samo z ramki i z paska menu (`WindowIcons`).
    (void)on<FlipEvent>([this](FlipEvent&) {
        fullscreen();

        return true;
    });

    (void)on<ShutEvent>([this](ShutEvent&) {
        close();

        return true;
    });

    // Plik nie do otwarcia: okno znika, a gdy było jedyne — ekran odchodzi, bo pusty edytor nie ma
    // nic do pokazania.
    (void)on<LostEvent>([this](LostEvent& what) {
        const std::shared_ptr<FileWindow> gone = kept_->from(what);

        if (!gone) return true;

        if (kept_->files.size() == 1) kept_->finished();
        else kept_->dropped(*gone);

        return true;
    });

    // Wynik zapisu okna, na które czekał zamiar. `SavedEvent` idzie dalej — słucha go też `Program`,
    // żeby panele przeczytały katalog na nowo — więc uchwyt go nie bierze.
    (void)on<SavedEvent>([this](SavedEvent& what) {
        const std::shared_ptr<FileWindow> window = kept_->from(what);

        if (window && window == kept_->aimed.lock() && kept_->aim != Held::Aim::none) kept_->proceeded(*window, kept_->aim);

        return false;
    });

    (void)on<UnsavedEvent>([this](UnsavedEvent& what) {
        const std::shared_ptr<FileWindow> window = kept_->from(what);

        if (window && window == kept_->aimed.lock() && kept_->aim != Held::Aim::none) kept_->stayed();

        return true;
    });

    // Klawisze spoza paska — z tabeli czynności, jeden uchwyt na wierzchu ekranu zamiast osobnego na
    // kartce każdego okna.
    (void)held.top->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) { return struck(*this, what); });

    (void)held.opened();

    penned(*this);
    legended(*this);

    held.menubar->dropdown(settings.get<bool>("appearance", "dropdown"));
}

EditScreen::~EditScreen() = default;

const std::shared_ptr<Draft>& EditScreen::draft() const { return kept_->current().draft(); }

const std::shared_ptr<Draft>& EditScreen::draft(std::size_t which) const { return kept_->files.at(which)->draft(); }

std::size_t EditScreen::many() const { return kept_->files.size(); }

const std::shared_ptr<talcite::ui::Windows>& EditScreen::windows() const { return kept_->windows; }

const std::shared_ptr<talcite::ui::Menubar>& EditScreen::menubar() const { return kept_->menubar; }

const std::shared_ptr<talcite::ui::Legend>& EditScreen::legend() const { return kept_->legend; }

const std::shared_ptr<talcite::ui::Modals>& EditScreen::modals() const { return kept_->modals; }

// Po zatwierdzonych opcjach: skórka od programu — ta sama, którą noszą panele, więc edytor jej
// nie czyta — i to, co ekran bierze z ustawień: rozwijanie menu od F9, zawijanie i pasek
// przewijania, to ostatnie dla **każdego** okna, bo ustawienie dotyczy edytora, nie pliku. Pasek
// menu i pasek klawiszy składają się od nowa z bieżącego `Lang`, bo język mógł się zmienić; ekran
// nie pyta, czy się zmienił — złożenie nic nie kosztuje, a pytanie wymagałoby pamiętania kodu.
void EditScreen::tune(const talcite::ui::Skin& worn) {
    skin(worn);

    kept_->menubar->clear();
    penned(*this);
    legended(*this);

    kept_->menubar->dropdown(kept_->settings.get<bool>("appearance", "dropdown"));

    for (const std::shared_ptr<FileWindow>& one : kept_->files) tuned(*one->draft()->editor(), kept_->settings);
}

// Plik do edycji. Edytor jest rezydentny, więc plik wchodzi w całości — ale czyta go pula, a kartka
// do tego czasu stoi ramką: najpierw długość (drugą zapowiedzią, po `size()`), żeby przy pliku
// sieciowym było wiadomo, na ile się czeka, potem treść.
//
// **Plik już otwarty wraca na wierzch**, zamiast otwierać się drugi raz — jak w mcedicie. Pusta
// kartka bieżącego okna przyjmuje plik u siebie (tak zaczyna się praca, gdy ekran dopiero powstał);
// każdy następny plik dostaje **własne okno**.
//
// Nowe okno staje na wierzchu samo, bo `Windows::open` podnosi to, co otwiera; okno, które już
// jest bieżące, podnosić drugi raz nie ma po co.
//
// Plik nie do otwarcia: okno znika, a gdy było jedyne — ekran odchodzi, bo pusty edytor nie ma nic
// do pokazania. Tylko wtedy, gdy kartka wciąż czeka na ten właśnie plik: obietnica w oknie jest
// jedyną strażą spóźnionych odpowiedzi, a zastąpienie jej urywa łańcuch.
void EditScreen::edit(std::filesystem::path where) {
    Held& held = *kept_;

    for (const std::shared_ptr<FileWindow>& one : held.files)
        if (one->draft()->where() == where) {
            one->raise();

            return;
        }

    FileWindow& one = held.current().draft()->where().empty() && !held.current().draft()->editor()->dirty() &&
                        !held.current().draft()->awaiting()
                    ? held.current()
                    : held.opened();

    tuned(*one.draft()->editor(), held.settings);

    one.read(std::move(where));
}

// `File → Open...`: okno z jedną ścieżką, jak `Go to line` z jednym numerem. Pusty napis nie
// dochodzi (`Prompt`), a plik nie do otwarcia powie to samo, co przy F4 z paneli.
void EditScreen::open() {
    const Lang& said = Lang::instance();

    const auto asked = std::make_shared<Prompt>(said.get("openfile", "title"), said.get("openfile", "prompt"), "");
    const std::weak_ptr<Prompt> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        if (const auto one = weak.lock(); one && one->changed()) edit(talcite::fs::from_string(one->value()));

        return false;
    });

    kept_->modals->open(asked);
}

// F2 i „Save" z menu: bieżące okno. Wynik ogłasza okno (`SavedEvent`, `UnsavedEvent`).
void EditScreen::save() { kept_->current().write(kept_->way()); }

// `Window → Close`: bieżące okno, z pytaniem o niezapisane zmiany. **Ostatnie okno zamyka ekran**,
// jak w mcedicie — edytor bez pliku nie ma czego pokazywać.
void EditScreen::close() { kept_->intended(kept_->current(), Held::Aim::close); }

// F10: koniec ekranu. Okna schodzą **po kolei**, a każde pyta o swoje niezapisane zmiany — tak
// robi MC, zamykając ekran edytora. Koniec ogłasza ekran: `DoneEvent`, gdy odszedł, `StayEvent`,
// gdy w którymkolwiek pytaniu padło „Cancel" albo zapis się nie udał.
void EditScreen::leave() { kept_->intended(*kept_->files.back(), Held::Aim::leave); }

// F7 i F4, Shift+F7 i Alt+L — szukanie ma swój obiekt (`Finder`), a ekran podaje mu kartkę
// bieżącego okna.
void EditScreen::search(SearchDialog::Mode mode) { kept_->finder.search(draft(), mode); }

void EditScreen::repeat() { kept_->finder.repeat(draft()); }

void EditScreen::jump() { kept_->finder.jump(draft()); }

// Pomoc pod F1 — okno w zasłonach tego ekranu, nowe przy każdym otwarciu, jak przy panelach.
void EditScreen::open_help() { kept_->modals->open(std::make_shared<Help>()); }

void EditScreen::next() { kept_->windows->next(); }

void EditScreen::previous() { kept_->windows->previous(); }

// `Window → List`: to samo okno, co lista ekranów, tylko z nazwami otwartych plików. Okno dostaje
// napisy i oddaje numer — nie zna ani okien, ani ekranu.
void EditScreen::list() {
    std::vector<std::string> these;
    std::size_t shown = 0;

    for (std::size_t which = 0; which < kept_->files.size(); ++which) {
        const std::filesystem::path& where = kept_->files[which]->draft()->where();

        these.push_back(where.empty() ? Lang::instance().get("editwindow", "none")
                                      : talcite::fs::to_string(where.filename()));

        if (kept_->files[which].get() == &kept_->current()) shown = which;
    }

    const auto made = std::make_shared<Roster>(std::move(these), shown);
    const std::weak_ptr<Roster> weak = made;

    (void)made->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();

        if (!kept) return false;

        if (const std::optional<std::size_t> which = kept->which();
            which.has_value() && *which < kept_->files.size())
            kept_->files[*which]->raise();

        return false;
    });

    kept_->modals->open(made);
}

// `Window → Move` i `Window → Resize`: tryb strzałek na bieżącym oknie (`Grip`).
void EditScreen::move() { kept_->gripped(Grip::How::move); }

void EditScreen::resize() { kept_->gripped(Grip::How::resize); }

// `Window → Fullscreen`: pełne okno zajmuje wszystko i nie ma ramki; zdjęcie pełni stawia je
// **schodkiem**, w trzech czwartych pokoju, żeby dwa nie stanęły dokładnie na sobie. Rozmiar jest
// stanem okna, więc raz postawione zostaje takie, dopóki człowiek go nie ruszy.
void EditScreen::fullscreen() {
    FileWindow& one = kept_->current();

    if (!one.full()) {
        one.full(true);

        return;
    }

    const talcite::ui::Size room = kept_->windows->area().size;
    const int step = static_cast<int>(kept_->which(one).value_or(0) % 4) * 2;

    const talcite::ui::Size least = one.least();
    const talcite::ui::Size size{std::max(room.wide * 3 / 4, least.wide), std::max(room.high * 3 / 4, least.high)};

    one.seat({std::min(step, std::max(room.wide - size.wide, 0)), std::min(step / 2, std::max(room.high - size.high, 0))},
             size);
}

}
