#include "twa/slate.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>

#include "talcite/column.hpp"
#include "talcite/fs.hpp"
#include "talcite/shape.hpp"
#include "twa/layout.hpp"
#include "twa/sizes.hpp"

namespace twa::ui {

// **Kartka na cały ekran zamiast paneli** — wspólna część podglądu i edytora. Obie były tą samą
// klasą napisaną dwa razy: ta sama baza, ten sam kształt `Column{Strip{status}, treść}`, te same
// pola, ten sam `wants` i to samo zwalnianie treści przy zamknięciu. Różnice są trzy: typ treści,
// nazwy ról i to, co pisze wiersz stanu — i tylko one zostają w potomkach.
//
// Ekran zyskuje na tym najwięcej: zamiast pytać dwa obiekty „czy to ty stoisz na ekranie?"
// (przez porównywanie rodzica z ciałem legendy) trzyma jeden wskaźnik `open_`. Rozgałęzienie i tak
// by rosło — w menu `Left`/`Right` stoją już `Quick view`, `Info` i `Tree`, czekające na treść.
//
// Treść wchodzi przez konstruktor, a nie przez osobne wołanie po nim, żeby nie powtórzyć błędu,
// który właśnie wyjęliśmy z panelu: niezmiennik trzymany kolejnością wołań, a nie budową. Potomek
// tworzy swój widżet w konstruktorze delegującym i przekazuje ten sam wskaźnik dwa razy — raz
// w górę do kartki, raz do własnego pola o właściwym typie. Treść stoi w pudełku na cały pokój
// (`holder_`) i potomek może ją **przepinać** (`content`), nie tworzyć od nowa — podgląd ma trzy
// treści i przełącza je przy każdym spełnieniu.
//
// **Każda treść wchodzi tak samo: zapowiedź, potem spełnienie.** `await(where, head)` stawia
// w pudełku ramkę z nazwą pliku i tym, co o nim wiadomo z nagłówka — długością, a w podglądzie
// obrazu wymiarami — i kartka sama bierze ognisko, żeby klawisze nie spadły pod spód; plik czyta
// się w tym czasie na puli. Spełnieniem jest `show`: wersja z bajtami jest wspólna i wirtualna,
// żeby ekran mógł wołać przez `Slate&`, podgląd dokłada źródła. Każde liczy się tylko dla
// ścieżki, na którą kartka czeka (`expects`) — wynik dla pliku już zamkniętego albo zamienionego
// na inny nie ma prawa wejść, dlatego `show` bez `await` nie robi nic. Treść z ręki idzie tą samą
// drogą: `await` i `show` jedno po drugim, ramka nie maluje się ani razu. `clear()` kończy czekanie.
//
// Ognisko: przy ramce trzyma je kartka (`focusable()`), poza nią potomek mówi, czy bierze je sam
// (obraz) czy oddaje treści (`entered()`: przeglądarka, edytor). Przepięcie treści przenosi
// ognisko za nią, żeby to, co stało pod ramką, było od razu pod ręką.
// **Wiersz stanu obu kartek ma jedną rolę**, `twa.status` — tak jak w MC, gdzie
// `mcview_display_status` i `edit_status` na pełnym ekranie ustawiają tę samą stałą
// `STATUSBAR_COLOR`. Rozchodzą się dopiero w edytorze w oknie, gdzie wiersz stanu jest kawałkiem
// ramki i bierze `EDITOR_FRAME_COLOR` — trybu okienkowego nie mamy. Osobne `twa.preview.status`
// stało w skórkach z wartościami co do wpisu takimi samymi, co `twa.status`, i wypadło.
//
// Sama kartka roli nie nadaje sobie wcale: `Node::paint` nie zamalowuje przydzielonego prostokąta
// własnym stylem, więc nikt jej nie czyta. MC też barwy pojemnika nie zna — treść maluje przez
// `VIEWER_NORMAL_COLOR` albo `EDITOR_NORMAL_COLOR`, a `EDITOR_BACKGROUND_COLOR` to tło pulpitu pod
// oknami edytora, czyli znów tryb okienkowy.
Slate::Slate(const std::shared_ptr<talcite::ui::Node>& inside)
    : status_(std::make_shared<talcite::ui::Span>("")),
      holder_(std::make_shared<talcite::ui::Box>()),
      frame_(std::make_shared<talcite::ui::Frame>()),
      inside_(inside) {
    const auto column = std::make_shared<talcite::ui::Column>();
    const auto strip = std::make_shared<Strip>();

    strip->children().add(status_);
    holder_->children().add(inside);
    frame_->role("twa.viewer");

    column->children().add(strip);
    column->children().add(holder_);

    children().add(column);
}

// Zapowiedź: to, co było, schodzi od razu — kartka nie ma prawa pokazywać starego pliku pod nową
// nazwą — a na jego miejsce wchodzi ramka z tym, co o pliku wiadomo (`foretold`). **Wołana dwa
// razy na ten sam plik jest jedną zapowiedzią, lepiej poinformowaną:** ekran woła ją z pustą głową
// w chwili wyboru, zanim cokolwiek przeczyta, i drugi raz z nagłówkiem, gdy ten wróci z puli —
// wtedy nic nie schodzi, dochodzi tylko podpis. Inaczej ramka migałaby pustką między jednym
// a drugim, a `emptied()` zwalniałoby nic.
void Slate::await(std::filesystem::path where, Head head) {
    std::string title = talcite::fs::to_string(where.filename());

    awaited(std::move(where), std::move(title), std::move(head));
}

// **Treść bez pliku** — wyjście polecenia — pod samym tytułem. Tytuł jest wtedy zarazem kluczem
// spełnienia (`show` z tą samą drogą z tekstu); dawniej szedł jako ścieżka i ramka pokazywała jego
// ostatni człon — „Run tests/unit" jako „unit". Osobna nazwa, a nie drugie `await`: przeciążenie
// na ścieżce i napisie jest dwuznaczne dla każdego literału i po cichu łapie `std::string`
// podany tam, gdzie chodziło o plik.
void Slate::announce(std::string title, Head head) {
    std::filesystem::path where = talcite::fs::from_string(title);

    awaited(std::move(where), std::move(title), std::move(head));
}

void Slate::awaited(std::filesystem::path where, std::string title, Head head) {
    if (!expects(where)) {
        stands(std::move(where));

        title_ = std::move(title);

        emptied();

        frame_->title(title_);
        frame_->children().clear();

        content(frame_);
    }

    inscribed(foretold(head));
}

// Co mówi ramka, zanim dojdzie treść: domyślnie długość pliku — plik sieciowy ładuje się chwilę
// i człowiek ma wiedzieć, na ile czeka. Bajty ani zero bajtów nic nie znaczą: nic nie czytaliśmy.
// Podgląd nadpisuje dla obrazu wymiarami.
std::string Slate::foretold(const Head& head) const { return head.whole > 0 ? spoken(head.whole) : std::string{}; }

// Straż spełnienia, jedna dla wszystkich `show`: czekamy, i to na ten plik. Wynik dla pliku już
// zamkniętego albo zamienionego na inny nie ma prawa wejść.
bool Slate::expects(const std::filesystem::path& where) const { return awaiting() && where == where_; }

// Napis pośrodku ramki — to, co o treści wiadomo, zanim dojdzie: wymiary obrazu, długość pliku.
// Wyśrodkowany w poziomie przez `Span`, w pionie przez pudełko-odstęp, które chce połowy wolnego
// miejsca; pusty napis opróżnia ramkę. Ramka jest jedna na całe życie kartki, więc wchodzi
// tu tylko przy czekaniu — po spełnieniu i tak nikt jej nie widzi.
void Slate::inscribed(std::string what) {
    frame_->children().clear();

    if (what.empty()) return;

    const auto column = std::make_shared<talcite::ui::Column>();
    const auto above = std::make_shared<talcite::ui::Box>(
        [](talcite::ui::Size room) { return talcite::ui::Size{room.wide, std::max(room.high - 1, 0) / 2}; });
    const auto said = std::make_shared<talcite::ui::Span>(std::move(what));

    said->justify(talcite::ui::Justify::center);

    column->children().add(above);
    column->children().add(said);

    frame_->children().add(column);
}

bool Slate::awaiting() const { return content() == frame_.get(); }

bool Slate::focusable() const { return awaiting(); }

void Slate::focus() {
    if (focusable()) Node::focus();
    else entered();
}

// Przepięcie treści: pudełko trzyma dokładnie jedno dziecko, a `Children::add` odmawia węzłowi,
// który ma już rodzica — dlatego najpierw zdejmujemy. Ognisko idzie za treścią.
void Slate::content(const std::shared_ptr<talcite::ui::Node>& inside) {
    if (content() == inside.get()) return;

    const bool had = focused() || (holder_->children().many() > 0 && holder_->children()[0]->focused());

    holder_->children().clear();
    holder_->children().add(inside);

    if (had && root() != nullptr) focus();
}

talcite::ui::Node* Slate::content() const {
    return holder_->children().many() > 0 ? holder_->children()[0].get() : nullptr;
}

// Ścieżka osobno od treści, ale **oba wołania stoją obok siebie w jednym `show`** potomka i nigdzie
// indziej — dlatego to `protected`, a nie publiczny ustawiacz w rodzaju tego, który w panelu
// zostawiał szparę między nową ścieżką a starą treścią.
void Slate::stands(std::filesystem::path given) { where_ = std::move(given); }

// Zamknięcie zwalnia treść: podgląd trzyma otwarty plik przez `Feed`, edytor cały dokument.
// Wiersz stanu gaśnie tutaj, a nie przy najbliższym malowaniu, bo zamknięta kartka wychodzi
// z drzewa i już się nie maluje.
void Slate::clear() {
    where_.clear();
    title_.clear();

    status_->text({});
    content(inside_);

    emptied();
}

// „Biorę wszystko, co dostanę" — domyślne `Node::wants` pyta pierwsze dziecko, a kartka ma zająć
// cały ekran pod paskiem klawiszy.
talcite::ui::Size Slate::wants(talcite::ui::Size room) const { return room; }

// **Wiersz stanu składa się przy każdej klatce** — bo tylko tu znana jest przydzielona szerokość,
// której edytor potrzebuje na rozepchnięcie nazwy i położenia do przeciwnych brzegów.
//
// Że podgląd i edytor odświeżały go dwiema drogami (podgląd z uchwytu na `ScrollEvent`, edytor
// w `paint`), było różnicą co do **chwili**, nie co do treści. Chwila jest teraz jedna, a koszt
// wyrównuje potomek: edytor składa napis na miejscu, bo `line()` i `column()` to sięgnięcie po
// pole, a podgląd oddaje napis złożony wcześniej, bo `Viewer::at()` pyta szpulę o bajt i przy
// oknie wysokim na kilkadziesiąt wierszy nie jest to sięgnięcie po pole.
talcite::View Slate::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    if (!where_.empty()) status_->text(says(given.wide));

    return Node::paint(given, seen);
}

}
