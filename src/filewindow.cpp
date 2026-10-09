#include "filewindow.hpp"

#include <cstddef>
#include <exception>
#include <string>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/skin.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/rewrite.hpp"
#include "dialogs.hpp"
#include "promises.hpp"

namespace twa::ui {

namespace {

// Najmniejsze okno edytora — tyle, co w mcedicie: dwie krawędzie i dwa wiersze tekstu w pionie,
// dwie krawędzie i szerokość stanu wiersza (osiem kolumn) w poziomie.
constexpr talcite::ui::Size smallest{2 + 8 + 2, 2 + 2};

// Role ramki okna, jak `editframe`, `editframeactive` i `editframedrag` w MC: okno niebieżące,
// bieżące i w trybie strzałek. Tytuł ramki bierze tę samą rolę z dopiskiem `.title`, a w skórkach
// stoi tam wiersz stanu — mcedit pisze nazwę pliku na ramce barwą paska stanu.
constexpr const char* plain = "twa.editor.frame";
constexpr const char* active = "twa.editor.frame.active";
constexpr const char* grabbed = "twa.editor.frame.drag";

}

// Czynności na treści mają sens, gdy treść jest: plik doszedł i nie czeka.
bool held(const Draft& editor) { return !editor.where().empty() && !editor.awaiting(); }

// **Tryb strzałek** — `Window → Move` i `Window → Resize` z mcedita. Strzałka przesuwa okno albo
// zmienia jego rozmiar o jedną kratkę, Enter i Esc kończą, a wszystko inne przepada, póki tryb
// trwa. W mcedicie Esc w trybie trafia do okna dialogowego jako `Quit` i zamyka edytor, a F9
// otwiera menu; u nas tryb połyka i jedno, i drugie, a Esc tylko kończy — wyjście z edytora
// w połowie przesuwania nie jest niczyim zamiarem.
//
// Tryb jest **zasłoną**, bo jest modalny: zasłona zabiera ognisko, połyka klawisze i mysz, a przy
// zamknięciu oddaje ognisko tam, gdzie było. Uchwyt na kartce edytora tego nie umie — w talcite
// ognisko dostaje klawisz przed uchwytami, więc strzałka ruszyłaby i oknem, i kursorem. Zasłona nie
// ma treści, więc niczego nie rysuje — cienia też nie, bo cień pada od pudełka; widać tylko barwę
// ramki.
//
// Okno trzymamy słabo: zasłona nad nim nie powinna go przeżywać, ale gdyby ktoś zamknął je spod
// niej, klawisz ma zastać pustkę, a nie zwolnioną pamięć.
Grip::Grip(const std::shared_ptr<talcite::ui::Window>& window, How how) : window_(window), how_(how) {}

bool Grip::handle(talcite::ui::KeyEvent& what) {
    const talcite::ui::Code code = what.key().code();

    if (code == talcite::ui::Code::enter || code == talcite::ui::Code::escape) {
        close();

        return true;
    }

    const std::shared_ptr<talcite::ui::Window> window = window_.lock();

    if (!window || what.mods().shift || what.mods().ctrl || what.mods().alt) return true;

    const int across = code == talcite::ui::Code::left ? -1 : code == talcite::ui::Code::right ? 1 : 0;
    const int down = code == talcite::ui::Code::up ? -1 : code == talcite::ui::Code::down ? 1 : 0;

    if (how_ == How::move)
        window->move(across, down);
    else
        window->resize(across, down);

    return true;
}

// Kliknięcie gdziekolwiek kończy tryb, jak w mcedicie.
bool Grip::handle(talcite::ui::ClickEvent&) {
    close();

    return true;
}

// **Jedno okno to jeden plik**: okno, jego ramka, kartka i obietnice, które do niej należą.
// Obietnice są tu, a nie w ekranie, bo dwa pliki mogą się czytać i zapisywać naraz, a porzucona
// obietnica urywa swój łańcuch — więc trzyma ją ten, kogo dotyczy.
//
// **Ramkę okno liczy przy każdej klatce** z tego, co wie o sobie: pełne czy postawione, bieżące czy
// nie, w trybie strzałek czy nie — tak jak wiersz stanu składa się na miejscu. Pamiętany wygląd
// trzeba by poprawiać po każdej zmianie okna bieżącego, a tę robi także talcite, bez wiedzy twa:
// kliknięcie w ramkę niższego okna podnosi je w `Window::handle`. Wygląd jak w mcedicie: pełne okno
// nie ma krawędzi ani tytułu; postawione ma nazwę pliku w tytule, bieżące — podwójną linię i barwę
// `editframeactive`, pozostałe — pojedynczą i `editframe`, a w trybie strzałek — podwójną
// i `editframedrag`. Podwójna jest taka, jaką daje skórka: gdzie jej znaki są pojedyncze, tam i ona.
//
// **Mysz na ramce**, też jak w mcedicie. Ciągnięcie za górny wiersz i za róg robi okno talcite;
// tu są ikony `[*][X]` w górnym wierszu, dwie kratki od prawego brzegu — przełączenie pełni
// i zamknięcie, każda łapie też kratkę obok z obu stron — dwuklik w górny wiersz, który
// przełącza pełnię, i znacznik w prawym dolnym rogu: pojedynczy róg w barwie trybu, „tu się
// łapie rozmiar", póki nic nie jest ciągnięte. Znaki ikon daje skórka. Wciśnięcie na ikonie nie
// dochodzi do okna talcite, bo tam zaczęłoby przesuwanie. Obie czynności okno ogłasza (`FlipEvent`,
// `ShutEvent`), a robi je ekran.
//
// **Zasłony okno trzyma słabo**, bo to one — przez legendę, stos i pojemnik okien — trzymają okno;
// mocne wskazanie zamykało koło i żaden ekran edytora nie ginął (pokazał to sanitizer).
FileWindow::FileWindow(std::shared_ptr<talcite::ui::Modals> modals, talcite::Seam<talcite::Clipboard> clipboard)
    : modals_(modals), frame_(std::make_shared<talcite::ui::Frame>()), draft_(std::make_shared<Draft>(std::move(clipboard))) {
    least(smallest);

    frame_->children().add(draft_);
    children().add(frame_);
}

// Słabe wskazanie na siebie dla łańcuchów obietnic: okno trzyma obietnicę, więc mocne zamknęłoby
// koło i zamknięte okno nigdy by nie zginęło.
std::weak_ptr<FileWindow> FileWindow::weak() { return std::static_pointer_cast<FileWindow>(shared_from_this()); }

// Plik do okna. Edytor jest rezydentny, więc plik wchodzi w całości — ale czyta go pula, a kartka
// do tego czasu stoi ramką: najpierw długość (drugą zapowiedzią, po `size()`), żeby przy pliku
// sieciowym było wiadomo, na ile się czeka, potem treść.
//
// Łańcuch trzyma okno **słabo**: okno trzyma obietnicę, więc mocne wskazanie zamknęłoby koło
// i zamknięte okno nigdy by nie zginęło. Ogniwo, które biegnie, ma okno na pewno — okno, które
// zginęło, zabiera obietnicę ze sobą, a porzucona obietnica urywa łańcuch. Inaczej komunikat: ten
// żyje na zasłonach, nie w oknie, i do jego zamknięcia okno może już zejść.
//
// Plik nie do otwarcia: kartka pusta i komunikat, a po jego zamknięciu okno **ogłasza**
// `LostEvent`. Zdjąć okno czy odejść, rozstrzyga ekran, który się na to zarejestrował.
void FileWindow::read(std::filesystem::path where) {
    const std::weak_ptr<FileWindow> kept = weak();

    draft_->await(where);

    reading_.emplace(
        talcite::fs::open(where)
            .then([](talcite::fs::File file) {
                return file.size().then(
                    [file](std::uintmax_t whole) { return std::pair{file, static_cast<std::size_t>(whole)}; });
            })
            .here()
            .then([kept, where](std::pair<talcite::fs::File, std::size_t> got) {
                kept.lock()->draft_->await(where, Head{{}, got.second});

                return got.first.read(0, got.second);
            })
            .here()
            .then([kept, where](talcite::Bytes got) { kept.lock()->draft_->show(where, std::move(got)); })
            .fail([kept, where](const std::exception& why) {
                if (cancelled(why)) return;

                const std::shared_ptr<FileWindow> self = kept.lock();

                self->draft_->clear();

                const std::shared_ptr<talcite::ui::Modals> modals = self->modals_.lock();

                if (!modals) return;

                (void)failed(*modals,
                             filled(Lang::instance().get("error", "open"), {talcite::fs::to_string(where)}))
                    ->on<talcite::ui::CloseEvent>([kept](talcite::ui::CloseEvent&) {
                        const std::shared_ptr<FileWindow> gone = kept.lock();

                        if (!gone) return false;

                        LostEvent lost;

                        (void)gone->trigger(lost);

                        return false;
                    });
            }));

    reading_->start();
}

// Urwanie czytania — przy odejściu ekranu: plik, który dojdzie po odejściu, nie ma prawa wrócić na
// kartkę.
void FileWindow::unread() { dropped(reading_); }

// Zapis edytowanego pliku, cały przez pulę: `Editor::save` podaje kawałki obietnicą, jeden po
// drugim, ujście pisze je przez `Rewrite`, a **pusty kawałek na końcu** — tak edytor mówi „to
// wszystko" — domyka plik (`seal`). Dziennik pierze edytor dopiero po spełnieniu tej ostatniej
// obietnicy, więc „czysty" znaczy „na dysku, pod właściwą nazwą".
//
// Edytor jest zajęty **od naciśnięcia F2**, nie od otwarcia pliku: `Editor::save` woła się od
// razu, a plik otwiera pierwszy kawałek, gdy po niego przychodzi — inaczej między F2 a otwarciem
// drugie F2 zaczynałoby drugi zapis. Pusty dokument ma tylko kawałek końcowy, więc otwarcie
// i domknięcie idą razem i plik wychodzi pusty.
//
// **Jak piszemy, mówi ustawienie `editor.save`** — sposób podaje ekran, który ustawienia zna
// (`Rewrite::way_of`): obok i przemianowanie, wprost,
// albo — domyślnie — obok, chyba że przemianowanie zerwałoby twarde dowiązanie albo zmieniło
// właściciela. Za dowiązaniem symbolicznym `Rewrite` idzie do celu, prawa celu przechodzą na nowy
// plik, a nazwa pliku obok jest losowa.
//
// Wynik okno **ogłasza**: po udanym zapisie `SavedEvent` — to samo zdarzenie, którego słucha
// `Program`, żeby panele przeczytały katalog na nowo — a po błędzie komunikat i `UnsavedEvent`.
// Kto czeka na zapis (ekran przy „zapisz i zamknij"), rejestruje się na jedno i drugie.
void FileWindow::write(Rewrite::Way way) {
    if (!held(*draft_) || draft_->editor()->busy()) return;

    const std::weak_ptr<FileWindow> kept = weak();
    const std::filesystem::path where = draft_->where();

    const Rewrite rewrite{where, way};
    const auto opened = std::make_shared<bool>(false);

    saving_.emplace(
        draft_->editor()
            ->save([rewrite, opened](talcite::Bytes got) -> talcite::Promise<void> {
                auto next = [rewrite, got = std::move(got)]() mutable {
                    return got.empty() ? rewrite.seal() : rewrite.write(std::move(got));
                };

                if (*opened) return next();

                *opened = true;

                return rewrite.open().then(std::move(next));
            })
            .here()
            .then([kept, where] {
                const std::shared_ptr<FileWindow> self = kept.lock();

                if (!self) return;

                SavedEvent saved{where};

                (void)self->trigger(saved);
            })
            .fail([kept, where, rewrite](const std::exception&) {
                rewrite.drop();

                const std::shared_ptr<FileWindow> self = kept.lock();

                if (!self) return;

                if (const std::shared_ptr<talcite::ui::Modals> modals = self->modals_.lock())
                    (void)failed(*modals, filled(Lang::instance().get("error", "save"), {talcite::fs::to_string(where)}));

                UnsavedEvent unsaved;

                (void)self->trigger(unsaved);
            }));

    saving_->start();
}

talcite::View FileWindow::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    const bool whole = full();

    frame_->top(!whole);
    frame_->bottom(!whole);
    frame_->left(!whole);
    frame_->right(!whole);

    frame_->title(whole ? std::string{} : talcite::fs::to_string(draft_->where().filename()));

    // Tryb strzałek trwa zawsze na oknie bieżącym, bo jest modalny — linia zostaje więc
    // podwójna, a zmienia się barwa.
    const bool now = current();

    const bool drag = gripped_ || dragged();
    const char* role = drag ? grabbed : now ? active : plain;

    frame_->role(role);
    frame_->border(now ? talcite::ui::Border::twin : talcite::ui::Border::thin);

    talcite::View made = talcite::ui::Window::paint(given, seen);

    if (whole) return made;

    const talcite::ui::Skin& look = skin();
    const talcite::Style tone = look.style(role);

    const auto put = [&made, seen](int x, int y, char32_t what, const talcite::Style& how) {
        const talcite::ui::Spot at{x - seen.at.x, y - seen.at.y};

        if (at.x < 0 || at.y < 0 || at.x >= seen.size.wide || at.y >= seen.size.high) return;

        made.put(at, what, how);
    };

    const int from = given.wide - 8;
    const std::u32string icons{U'[', look.glyph("twa.editor.window.full"), U']', U'[',
                               look.glyph("twa.editor.window.close"), U']'};

    for (std::size_t at = 0; at < icons.size(); ++at) put(from + static_cast<int>(at), 0, icons[at], tone);

    if (!drag)
        put(given.wide - 1, given.high - 1, look.glyph("talcite.line.thin.lower.right"),
            look.style(grabbed));

    return made;
}

// Wciśnięcie na ikonie tylko podnosi okno — czynność przychodzi z kliknięciem, jak w mcedicie.
bool FileWindow::handle(talcite::ui::MouseEvent& what) {
    if (what.press() == talcite::ui::Press::down && what.button() == talcite::ui::Mouse::left &&
        iconed(what.where()) != Icon::none) {
        raise();

        return true;
    }

    return talcite::ui::Window::handle(what);
}

bool FileWindow::handle(talcite::ui::ClickEvent& what) {
    if (what.button() == talcite::ui::Mouse::left && acted(iconed(what.where()))) return true;

    return talcite::ui::Window::handle(what);
}

// Dwuklik na ikonie to drugi klik w nią, jak w mcedicie; gdzie indziej na górnym wierszu
// przełącza pełnię.
bool FileWindow::handle(talcite::ui::DoubleClickEvent& what) {
    if (what.button() != talcite::ui::Mouse::left) return false;

    if (acted(iconed(what.where()))) return true;

    const std::optional<talcite::ui::Area> here = screen_area();

    if (!here || what.where().y != here->at.y) return false;

    raise();

    FlipEvent flipped;

    (void)trigger(flipped);

    return true;
}

// Która ikona leży pod kursorem. Pełnia nie wymaga sprawdzania: pełne okno nie ma ramki, więc
// całą mysz bierze treść, a tu dochodzi tylko to, co trafiło w ramkę okna postawionego.
FileWindow::Icon FileWindow::iconed(talcite::ui::Spot where) const {
    const std::optional<talcite::ui::Area> here = screen_area();

    if (!here || where.y != here->at.y) return Icon::none;

    const int x = where.x - here->at.x;
    const int close = here->size.wide - 4;
    const int state = close - 3;

    if (x >= close - 1 && x <= close + 1) return Icon::close;

    if (x >= state - 1 && x <= state + 1) return Icon::full;

    return Icon::none;
}

bool FileWindow::acted(Icon which) {
    if (which == Icon::none) return false;

    raise();

    if (which == Icon::close) {
        ShutEvent shut;

        (void)trigger(shut);
    } else {
        FlipEvent flipped;

        (void)trigger(flipped);
    }

    return true;
}

// **Ikony pełnego okna w wierszu paska menu**, jak w mcedicie (edit_draw_window_icons
// i edit_dialog_mouse_callback): pełne okno nie ma ramki, więc jego `[*][X]` stoją w ostatnich
// sześciu kolumnach paska, w barwie paska stanu. Pokazujemy ikony **najwyższego pełnego okna** —
// mcedit rysuje je dla każdego pełnego i wygrywa to na wierzchu — nawet gdy nad nim stoi okno
// postawione. Klik podnosi to okno; pierwsze trzy kratki przełączają pełnię, ostatnie trzy
// zamykają. Bez pełnego okna nie rysujemy nic i nic nie bierzemy.
//
// Miejsce mówi węzeł sam, przez `placement`, jak wszystko, co w `Stack` stoi w jednym miejscu na
// treści — więc pasek menu dostaje mysz wszędzie poza tymi sześcioma kratkami. MC działa tu na
// wciśnięciu, ikony na ramce na kliknięciu; u nas oba miejsca działają na kliknięciu, a dwuklik
// jest drugim kliknięciem — tak samo jak na ramce.
WindowIcons::WindowIcons(std::shared_ptr<talcite::ui::Windows> windows) : windows_(std::move(windows)) {}

talcite::ui::Area WindowIcons::placement(talcite::ui::Size room) const { return {{room.wide - 6, 0}, {6, 1}}; }

talcite::View WindowIcons::paint(talcite::ui::Size, talcite::ui::Area seen) {
    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    if (shown() == nullptr) return made;

    const talcite::ui::Skin& look = skin();
    const talcite::Style tone = look.style("twa.status");
    const std::u32string icons{U'[', look.glyph("twa.editor.window.full"), U']', U'[',
                               look.glyph("twa.editor.window.close"), U']'};

    for (int x = 0; x < static_cast<int>(icons.size()); ++x) {
        const talcite::ui::Spot at{x - seen.at.x, -seen.at.y};

        if (at.x >= 0 && at.y >= 0 && at.x < seen.size.wide && at.y < seen.size.high)
            made.put(at, icons[static_cast<std::size_t>(x)], tone);
    }

    return made;
}

bool WindowIcons::handle(talcite::ui::ClickEvent& what) { return acted(what.where(), what.button()); }

bool WindowIcons::handle(talcite::ui::DoubleClickEvent& what) { return acted(what.where(), what.button()); }

// Najwyższe pełne okno, w kolejności ułożenia.
talcite::ui::Window* WindowIcons::shown() const {
    for (std::size_t at = windows_->children().many(); at > 0; --at)
        if (auto* one = dynamic_cast<talcite::ui::Window*>(windows_->children()[at - 1].get());
            one != nullptr && one->full())
            return one;

    return nullptr;
}

bool WindowIcons::acted(talcite::ui::Spot where, talcite::ui::Mouse button) {
    talcite::ui::Window* one = shown();
    const std::optional<talcite::ui::Area> here = screen_area();

    if (one == nullptr || button != talcite::ui::Mouse::left || !here) return false;

    one->raise();

    // Ikona ogłasza, co człowiek chce, o oknie, które przed chwilą podniosła — tak samo jak ikony
    // na ramce postawionego okna.
    if (where.x - here->at.x <= 2) {
        FlipEvent flipped;

        (void)trigger(flipped);
    } else {
        ShutEvent shut;

        (void)trigger(shut);
    }

    return true;
}


}
