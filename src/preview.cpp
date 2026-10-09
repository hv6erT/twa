#include "twa/preview.hpp"

#include <optional>
#include <string>
#include <utility>

#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/pixels.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

namespace {

// Wiersz stanu jak w `mcview_display_status`: **nazwa pliku** (ostatni człon, jak MC; ścieżka
// stoi w tytule terminala i w panelu), dalej wiersz/wiersze, bajt/rozmiar i procent. Liczba
// wierszy jest znana dopiero, gdy szpula doszła do końca — do tej pory pytajnik (MC stawia tam
// `+`). Bez dokumentu wiersz jest pusty.
std::string stated(const std::string& name, const talcite::ui::Viewer& one) {

    const std::optional<std::size_t> first = one.first();

    if (!first.has_value()) return name;

    std::string made = std::to_string(*first + 1) + "/";

    const std::optional<std::size_t> lines = one.lines();

    made += lines.has_value() ? std::to_string(*lines) : std::string{"?"};

    const std::optional<std::size_t> at = one.at();
    const std::optional<std::size_t> whole = one.whole();

    if (at.has_value() && whole.has_value()) {
        made += "  " + std::to_string(*at) + "/" + std::to_string(*whole);

        const std::size_t percent = *whole == 0 ? 100 : *at * 100 / *whole;

        made += "  " + std::to_string(percent) + "%";
    }

    return name + "   " + made;
}

[[nodiscard]] const char* name_of(talcite::Format kind) {
    switch (kind) {
        case talcite::Format::gif: return "GIF";
        case talcite::Format::png: return "PNG";
        case talcite::Format::jpeg: return "JPEG";
        case talcite::Format::bmp: return "BMP";
        case talcite::Format::none: break;
    }

    return "";
}
// Wiersz stanu obrazu: nazwa, rodzaj i wymiary w pikselach; przy animacji klatka/klatki i słowo
// o zatrzymaniu.
std::string stated(const std::string& name, const talcite::ui::Image& one) {
    const Lang& said = Lang::instance();

    std::string made = name + "   " + name_of(one.format()) + " " +
                       std::to_string(one.size().wide) + "x" + std::to_string(one.size().high);

    if (one.frames() > 1) {
        made += "  " + filled(said.get("preview", "frames"), {std::to_string(one.still() + 1), std::to_string(one.frames())});

        if (!one.play()) made += "  " + said.get("preview", "paused");
    }

    return made;
}

}

// Podgląd jak F3 w MC: wiersz stanu u góry, treść pod nim. Kształt, pola, zapowiedź i zamykanie
// ma ze `Slate` wspólne z edytorem; własne zostaje to, co pisze wiersz stanu, i to, że treści są
// trzy — tyle, ile umie przeglądarka, plus obraz. **Podgląd nie robi wejścia-wyjścia, nie dekoduje
// i nie decyduje, czy plik jest obrazem.** Bajty to wartość: `Viewer` liczy wiersze przy podaniu
// i nic nie idzie przez pulę — tak wchodzi wyjście polecenia. `Feed` to źródło tekstu, `Figure`
// źródło obrazu — oba oddają obietnice, które rozstrzygają się na puli i wracają przez pętlę.
// Kto woła `show(Figure)`, ten zdecydował, że to obraz, i przyniósł źródło z szwem w domknięciu
// (`figured`); podgląd nie zna szwu wcale.
//
// Obraz nie bierze ogniska (nie ma czym odpowiadać na klawisze), więc przy obrazie ognisko bierze
// kartka i to ona słucha: spacja zatrzymuje i puszcza animację, `←`/`→` klatka wstecz i naprzód
// (z zatrzymaniem, bo krok w chodzącej animacji nie miałby sensu), Home pierwsza klatka. Przy
// tekście ognisko idzie do przeglądarki. „Co jest treścią" nie jest osobnym stanem: mówi o tym
// pudełko (`content()`), a rodzaj obrazu — widżet.
Preview::Preview() : Preview(std::make_shared<talcite::ui::Viewer>()) {}

// Konstruktor delegujący: ten sam wskaźnik idzie w górę do kartki i do własnego pola o właściwym
// typie. Inaczej trzeba by albo rzutować w dół to, co trzyma kartka, albo dokładać treść osobnym
// wołaniem po zbudowaniu — i wracać do niezmiennika trzymanego kolejnością.
Preview::Preview(std::shared_ptr<talcite::ui::Viewer> viewer)
    : Slate(viewer), viewer_(std::move(viewer)), image_(std::make_shared<talcite::ui::Image>()) {
    status()->role("twa.status");
    viewer_->role("twa.viewer");
    image_->role("twa.image");

    (void)on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (content() != image_.get() || image_->frames() < 2) return false;

        const talcite::ui::Code code = what.key().code();
        const std::size_t last = image_->frames() - 1;

        if (what.key().letter() == U' ') {
            image_->play(!image_->play());

            return true;
        }

        if (code == talcite::ui::Code::right || code == talcite::ui::Code::left) {
            const std::size_t now = image_->still();

            image_->play(false);
            image_->still(code == talcite::ui::Code::right ? (now == last ? 0 : now + 1)
                                                            : (now == 0 ? last : now - 1));

            return true;
        }

        if (code == talcite::ui::Code::home) {
            image_->play(false);
            image_->still(0);

            return true;
        }

        return false;
    });
}

void Preview::show(std::filesystem::path where, talcite::Bytes what) {
    if (!expects(where)) return;

    viewer_->hold(std::move(what));

    content(viewer_);
}

// Źródło tekstu z tym, co o pliku wiadomo: długość i pierwsze bajty — te same, które poszły do
// `await` — rozgrzewają szpulę, więc pierwsza klatka ma wiersze od razu, a nie pustkę do pierwszego
// okna z puli. Plik sieciowy ładuje się chwilę; nagłówek już mamy, szkoda go czytać drugi raz.
void Preview::show(std::filesystem::path where, talcite::Feed feed, Head head) {
    if (!expects(where)) return;

    viewer_->hold(std::move(feed), head.whole, std::move(head.bytes));

    content(viewer_);
}

// Źródło obrazu: widżet sam zamawia piksele, na puli, w rozmiarze, którego dowie się przy malowaniu.
// Obraz, którego źródło nie przyjęło, zostaje pustym obrazem z rodzajem z nagłówka, nie tekstem:
// widżet pokazuje, co może, a odmowa przychodzi po czasie, gdy pasek klawiszy już stoi.
void Preview::show(std::filesystem::path where, talcite::Figure figure) {
    if (!expects(where)) return;

    image_->hold(std::move(figure));
    image_->play(true);

    content(image_);
}

// Zapowiedź: między `await` a `show` ramka mówi „1920x1080" — to, co wiadomo z nagłówka, zanim
// piksele dojdą z puli. Nagłówek bez wymiarów (tekst, JPEG z wymiarami za blokami EXIF dłuższymi
// niż okno) dostaje to, co każda kartka: długość.
std::string Preview::foretold(const Head& head) const {
    if (const std::optional<talcite::ui::Size> shape = talcite::size_of(head.bytes); shape.has_value())
        return std::to_string(shape->wide) + "x" + std::to_string(shape->high);

    return Slate::foretold(head);
}

talcite::Format Preview::format() const { return content() == image_.get() ? image_->format() : talcite::Format::none; }

bool Preview::focusable() const { return Slate::focusable() || content() == image_.get(); }

void Preview::entered() { viewer_->focus(); }

// Zwolnienie treści: `Feed` trzyma otwarty plik, źródło obrazu cały plik w domknięciu, widżet
// klatki — zamknięta kartka nie ma trzymać niczego z tego; zapowiedź nowego pliku też zaczyna
// od pustki.
void Preview::emptied() {
    viewer_->hold(talcite::Bytes{});
    image_->clear();
}

// Wiersz stanu składany przy każdej klatce: tekstowi okna dochodzą z pętli bez zdarzenia, a klatka
// animacji zmienia się z zegara — w obu razach tylko malowanie wie, że coś się zmieniło.
std::string Preview::says(int) const {
    if (awaiting()) return title() + "   " + Lang::instance().get("preview", "loading");

    if (content() == image_.get()) return stated(title(), *image_);

    return stated(title(), *viewer_);
}

}
