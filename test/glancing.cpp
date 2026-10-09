#include "twa/viewscreen.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

#include "talcite/bytes.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/image.hpp"
#include "talcite/legend.hpp"
#include "talcite/legenditem.hpp"
#include "talcite/loop.hpp"
#include "talcite/time.hpp"
#include "talcite/picture.hpp"
#include "talcite/pixels.hpp"
#include "talcite/seam.hpp"
#include "talcite/shape.hpp"
#include "talcite/view.hpp"
#include "talcite/viewer.hpp"
#include "twa/event.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "twa/skins.hpp"
#include "image.hpp"

#include "proving.hpp"
#include "stage.hpp"

using talcite::View;
using twa::ui::ViewScreen;

namespace {

namespace stdfs = std::filesystem;

// Katalog z plikiem `plik.txt` (`abc`), świeży przy każdym wołaniu.
stdfs::path nook() {
    const stdfs::path made = nooked("twa-podglad");

    std::ofstream{made / "plik.txt"} << "abc";

    return made;
}

// Obracamy pętlę **i malujemy**, aż podgląd dostanie treść: plik czyta się w tle, a kartka do tej
// pory pokazuje ramkę. Malowanie jest tu częścią czekania — to ono pyta szpulę o wiersze. Obraz
// dekoduje widżet po pierwszym malowaniu, a tekst poznajemy po tym, że szpula policzyła wiersze.
// Czekamy **warunkiem na dzwonku pętli**, z terminem na stoperze: pula dzwoni, gdy coś dochodzi,
// więc próba budzi się wtedy, a nie co dziesięć milisekund — i nie liczy prób, tylko czas.
bool viewed(talcite::Loop& loop, ViewScreen& one) {
    const talcite::Stopwatch clock;

    while (clock.spent() < std::chrono::seconds{10}) {
        (void)loop.turn();
        (void)one.render({{0, 0}, {80, 24}});

        if (!one.preview()->awaiting()) {
            // Obraz: klatki dochodzą z puli po pierwszym malowaniu — widżet dekoduje sam.
            if (one.preview()->format() != talcite::Format::none) {
                if (!one.preview()->image()->busy() && one.preview()->image()->frames() > 0) return true;
            } else if (one.preview()->viewer()->lines().has_value()) {
                return true;
            }
        }

        (void)loop.bell().wait(std::chrono::milliseconds{10});
    }

    return false;
}

std::string labeled(const ViewScreen& one, std::size_t which) {
    const auto& items = one.legend()->items();

    return which < items.size() ? items[which]->text() : std::string{"<brak>"};
}

bool abled(const ViewScreen& one, std::size_t which) {
    const auto& items = one.legend()->items();

    return which < items.size() && items[which]->enabled();
}

// Ile razy ekran powiedział, że odchodzi — tak, jak słucha go `Program`.
struct Heard {
    int done = 0;

    explicit Heard(ViewScreen& one) {
        (void)one.on<twa::ui::DoneEvent>([this](twa::ui::DoneEvent&) {
            ++done;

            return true;
        });
    }
};

// Dekoder, który czeka na pozwolenie: między nagłówkiem a pikselami jest wtedy chwila, w której
// ramka ma pokazać wymiary — prawdziwy dekoder na jednym pikselu nie dałby jej złapać.
class Slow : public talcite::ImageProvider {
public:
    std::atomic<bool> released{false};
    int frames = 1;
    std::chrono::milliseconds after{100};

    [[nodiscard]] std::string_view name() const override { return "slow"; }

    std::string decode(const talcite::Bytes&, const talcite::Taking& each) override {
        while (!released.load()) std::this_thread::sleep_for(std::chrono::milliseconds{1});

        const talcite::Bytes canvas(4, std::byte{0xff});

        for (int which = 0; which < frames; ++which)
            if (!each(canvas, {1, 1}, after)) break;

        return {};
    }
};

// PNG 1x1 z danymi — prawdziwy dekoder go przyjmie.
void pictured(const stdfs::path& where) {
    std::ofstream out{where, std::ios::binary};

    const unsigned char png[] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
                                 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
                                 0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xde, 0x00, 0x00, 0x00,
                                 0x0c, 0x49, 0x44, 0x41, 0x54, 0x08, 0xd7, 0x63, 0xf8, 0xcf, 0xc0, 0x00,
                                 0x00, 0x03, 0x01, 0x01, 0x00, 0x18, 0xdd, 0x8d, 0xb0, 0x00, 0x00, 0x00,
                                 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    out.write(reinterpret_cast<const char*>(png), sizeof png);
}

// Sam nagłówek PNG o podanych wymiarach — dla dekodera z próby, który pikseli z pliku nie bierze.
void headed(const stdfs::path& where, unsigned char wide_high, unsigned char wide_low, unsigned char high_high,
            unsigned char high_low) {
    std::ofstream out{where, std::ios::binary};

    const unsigned char png[] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
                                 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, wide_high, wide_low, 0x00, 0x00, high_high,
                                 high_low, 0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xde, 0x00, 0x00,
                                 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    out.write(reinterpret_cast<const char*>(png), sizeof png);
}

}

// --- Tekst, wyjście, odejście --------------------------------------------------------------------

TRIAL("Podgląd: view czyta w tle, pokazuje tekst z paskiem MC, F10 i F3 mówią DoneEvent") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    ViewScreen one;
    Heard heard{one};

    one.view(where / "plik.txt");

    // Do przyjścia pliku kartka czeka ramką i sama trzyma ognisko.
    ought(one.preview()->awaiting());
    ought(one.preview()->focused());

    View made = one.render({{0, 0}, {80, 24}});

    ought(read(made, 0).starts_with("plik.txt   loading"));

    ought(viewed(loop, one));

    made = one.render({{0, 0}, {80, 24}});

    // Wiersz stanu u góry z nazwą pliku, treść pod nim, pasek klawiszy podglądu na dole.
    ought(read(made, 0).starts_with("plik.txt   1/"));
    same(read(made, 1), std::string{"abc"});
    ought(read(made, 23).find("UnWrap") != std::string::npos);
    ought(read(made, 23).find("Hex") != std::string::npos);
    ought(one.preview()->viewer()->focused());
    same(one.preview()->where(), where / "plik.txt");

    // Ten sam plik drugi raz: nic — ani ramki, ani nowego czytania.
    one.view(where / "plik.txt");

    ought(!one.preview()->awaiting());

    // Tab nie ma tu dokąd iść i nie rusza ogniska.
    (void)pressed(one, talcite::ui::Code::tab);

    ought(one.preview()->viewer()->focused());

    // F10 odchodzi: treść zwolniona, `DoneEvent` raz.
    ought(pressed(one, talcite::ui::Code::f10));

    same(heard.done, 1);
    same(talcite::fs::to_string(one.preview()->where()), std::string{""});

    // I jeszcze raz, tym razem F3.
    one.view(where / "plik.txt");

    ought(viewed(loop, one));
    ought(pressed(one, talcite::ui::Code::f3));

    same(heard.done, 2);
    same(talcite::fs::to_string(one.preview()->where()), std::string{""});
}

// Inny plik zastępuje pokazany bez pytania — podgląd nie ma czego stracić.
TRIAL("Podgląd: view innego pliku zastępuje pokazany") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "def";

    ViewScreen one;
    Heard heard{one};

    one.view(where / "plik.txt");
    ought(viewed(loop, one));

    one.view(where / "drugi.txt");

    ought(one.preview()->awaiting());
    ought(viewed(loop, one));
    same(one.preview()->where(), where / "drugi.txt");
    same(read(one.render({{0, 0}, {80, 24}}), 1), std::string{"def"});
    same(heard.done, 0);
}

// Wyjście polecenia z podręcznika: tytuł i bajty, bez dysku — treść od razu, pasek tekstu.
TRIAL("Podgląd: show pokazuje bajty pod tytułem, bez czytania z dysku") {
    ViewScreen one;
    Heard heard{one};

    const std::string said = "hello\nExit code: 3\n";

    one.show("Echo file", talcite::bytes(said));

    ought(!one.preview()->awaiting());
    ought(one.preview()->viewer()->focused());

    const View made = one.render({{0, 0}, {80, 24}});

    ought(read(made, 0).starts_with("Echo file"));
    same(read(made, 1), std::string{"hello"});
    same(read(made, 2), std::string{"Exit code: 3"});
    same(labeled(one, 1), std::string{"UnWrap"});

    // Drugi bieg pod tym samym tytułem pokazuje się znowu — to nowe wyjście.
    const talcite::Bytes other = talcite::bytes("again\n");

    one.show("Echo file", other);

    same(read(one.render({{0, 0}, {80, 24}}), 1), std::string{"again"});

    // Tytuł to tekst, nie ścieżka: ukośnik w nazwie polecenia nie ucina go do ostatniego członu.
    one.show("Run tests/unit", other);

    same(one.preview()->title(), std::string{"Run tests/unit"});
    ought(read(one.render({{0, 0}, {80, 24}}), 0).starts_with("Run tests/unit"));

    // Odejście zwalnia treść razem z tytułem — pusta kartka nie ma czym się nazywać.
    ought(pressed(one, talcite::ui::Code::f10));
    same(heard.done, 1);
    ought(one.preview()->title().empty());
}

// Otwarcie idzie przez pulę, więc kartka najpierw czeka ramką; odmowa wraca przy obrocie pętli:
// kartka pusta, komunikat, a po jego zamknięciu ekran odchodzi — pusty podgląd nie ma czego
// pokazać.
TRIAL("Podgląd: plik nie do otwarcia — komunikat, po nim DoneEvent") {
    talcite::Loop loop;

    ViewScreen one;
    Heard heard{one};

    one.view(stdfs::temp_directory_path() / "twa-nie-ma-takiego-pliku.txt");

    ought(one.preview()->awaiting());

    ought(awaited(loop, [&] { return one.modals()->current() != nullptr; }));
    ought(!one.preview()->awaiting());
    same(talcite::fs::to_string(one.preview()->where()), std::string{""});
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Cannot open"));
    same(heard.done, 0);

    ought(pressed(one, talcite::ui::Code::enter));
    ought(one.modals()->current() == nullptr);
    same(heard.done, 1);

    // Komunikat stoi, a w międzyczasie przychodzi dobry plik (z listy ekranów da się wrócić do
    // paneli i nacisnąć F3): zamknięcie komunikatu nie odsyła już ekranu.
    const stdfs::path where = nook();

    one.view(stdfs::temp_directory_path() / "twa-nie-ma-takiego-pliku.txt");

    ought(awaited(loop, [&] { return one.modals()->current() != nullptr; }));

    one.view(where / "plik.txt");

    ought(viewed(loop, one));

    one.modals()->current()->close();

    ought(one.modals()->current() == nullptr);
    same(heard.done, 1);
    same(one.preview()->where(), where / "plik.txt");
}

// Spóźniona odpowiedź o pliku, którego już nikt nie ogląda, nie dochodzi wcale: obietnica
// w podglądzie jest zastąpiona, a obserwatorzy łańcucha w talcite są słabi. Zły plik i zaraz po
// nim dobry — ani komunikatu, ani odejścia; dobry i zaraz po nim wyjście polecenia — pasek tekstu
// zostaje, nie przestawia go spóźniony plik.
TRIAL("Podgląd: następny plik urywa odpowiedź poprzedniego") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    ViewScreen one;
    Heard heard{one};

    one.view(stdfs::temp_directory_path() / "twa-nie-ma-takiego-pliku.txt");
    one.view(where / "plik.txt");

    ought(viewed(loop, one));

    settled(loop, 30);

    ought(one.modals()->current() == nullptr);
    same(heard.done, 0);
    same(one.preview()->where(), where / "plik.txt");
}

// Odejście w trakcie czytania anuluje czytanie — i nie jest awarią: okna „Cannot open" nie ma,
// a spóźniony plik nie wraca na kartkę.
TRIAL("Podgląd: odejście w trakcie czytania nie mówi o błędzie") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    ViewScreen one;
    Heard heard{one};

    one.view(where / "plik.txt");

    ought(one.preview()->awaiting());

    one.leave();

    same(heard.done, 1);
    ought(one.modals()->current() == nullptr);

    settled(loop, 30);

    ought(one.modals()->current() == nullptr);
    ought(one.preview()->where().empty());
}

// **Łańcuch `view` obrót po obrocie.** `Loop::turn` bierze migawkę kolejki, więc każdy skok
// na pętlę to osobny obrót, a klatka malowana zaraz po nim pokazuje stan między skokami — bez
// powolnego dysku. Po pierwszym skoku (nagłówek) ramka ma długość pliku; po drugim (spełnienie)
// ramka schodzi, a **wiersze są w tej samej klatce** — z nagłówka, który poszedł ze źródłem jako
// pierwsze okno. Bez głowy ta klatka byłaby pusta, bo okno zerowe wróciłoby z puli o obrót później.
TRIAL("Podgląd: tekst — długość w ramce po nagłówku, wiersze w klatce, w której schodzi ramka") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    {
        std::ofstream out{where / "dlugi.txt"};

        for (int line = 0; line < 400; ++line) out << "wiersz " << line << "\n";
    }

    ViewScreen one;

    one.view(where / "dlugi.txt");

    ought(one.preview()->awaiting());
    same(one.preview()->where(), where / "dlugi.txt");

    View shown = one.render({{0, 0}, {80, 24}});

    ought(!anywhere(shown, "KB"));

    bool sized = false;
    bool landed = false;

    for (int tries = 0; tries < 500 && !landed; ++tries) {
        if (loop.turn() == 0) {
            (void)loop.bell().wait(std::chrono::milliseconds{5});

            continue;
        }

        shown = one.render({{0, 0}, {80, 24}});

        if (one.preview()->awaiting()) {
            // Między skokami: ramka z długością (400 wierszy po 10–11 bajtów to 4.x KB).
            if (anywhere(shown, "KB")) sized = true;

            continue;
        }

        landed = true;
    }

    ought(sized);
    ought(landed);

    // Ta sama klatka, w której zeszła ramka: wiersze już są.
    ought(!anywhere(shown, "KB"));
    same(read(shown, 1), std::string{"wiersz 0"});
    same(read(shown, 2), std::string{"wiersz 1"});
}

// --- Obrazy --------------------------------------------------------------------------------------

// Obraz poznaje się po nagłówku, nie po nazwie: plik `.txt` z bajtami PNG otwiera się jako obraz,
// a plik `.png` z tekstem — jako tekst. Bez szwu obrazów wszystko jest tekstem.
TRIAL("Podgląd: obraz po nagłówku pliku, a bez szwu obrazów tekst") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    pictured(where / "zdjecie.txt");

    std::ofstream{where / "obraz.png"} << "to nie obraz";

    ViewScreen one{talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}};

    one.view(where / "zdjecie.txt");

    ought(one.preview()->awaiting());
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "zdjecie.txt   loading"));
    ought(viewed(loop, one));
    same(one.preview()->format(), talcite::Format::png);
    ought(one.preview()->focused());
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "zdjecie.txt   PNG 1x1"));

    one.view(where / "obraz.png");

    ought(viewed(loop, one));
    same(one.preview()->format(), talcite::Format::none);
    ought(one.preview()->viewer()->focused());

    ought(awaited(loop, [&] { return anywhere(one.render({{0, 0}, {80, 24}}), "to nie obraz"); }));

    // Plik większy niż granica na bajty obrazu (32 MB) z nagłówkiem PNG: tekst, choć szew jest —
    // całości nikt nie czyta do pamięci. Plik rzadki, więc nie zajmuje dysku.
    pictured(where / "wielki.png");
    stdfs::resize_file(where / "wielki.png", (32u << 20) + 1);

    one.view(where / "wielki.png");

    ought(awaited(loop, [&] { return !one.preview()->awaiting(); }));
    same(one.preview()->format(), talcite::Format::none);
    ought(one.preview()->viewer()->focused());

    ViewScreen blind;

    blind.view(where / "zdjecie.txt");

    ought(viewed(loop, blind));
    same(blind.preview()->format(), talcite::Format::none);
    ought(blind.preview()->viewer()->focused());
}

// Zanim piksele dojdą, ramka mówi, ile obraz ma: wymiary z nagłówka idą na pętlę przed
// dekodowaniem. Dekoder w tej próbie czeka na pozwolenie, więc chwila „ramka z wymiarami" trwa,
// aż ją zobaczymy; po pozwoleniu obraz wchodzi, a napis znika razem z ramką. Pasek idzie za
// treścią: przy ramce `Help` i dwa `Quit`, przy obrazie klatki, przy tekście pasek MC.
TRIAL("Podgląd: wymiary w ramce, zanim dojdą piksele; pasek za treścią") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    headed(where / "zdjecie.png", 0x02, 0x80, 0x01, 0x60);

    const auto slow = std::make_shared<Slow>();

    ViewScreen one{talcite::Seam<talcite::ImageProvider>{slow}};

    one.view(where / "zdjecie.png");

    ought(one.preview()->awaiting());

    View shown;

    (void)awaited(loop, [&] {
        shown = one.render({{0, 0}, {80, 24}});

        return anywhere(shown, "640x352");
    });

    ought(anywhere(shown, "640x352"));
    ought(one.preview()->awaiting());
    ought(anywhere(shown, "zdjecie.png   loading"));

    // Pasek przy ramce: Help, dwa Quit, reszta pusta i wyłączona.
    same(labeled(one, 0), std::string{"Help"});
    ought(abled(one, 0));
    same(labeled(one, 1), std::string{});
    ought(!abled(one, 1));
    same(labeled(one, 2), std::string{"Quit"});
    same(labeled(one, 4), std::string{});
    same(labeled(one, 9), std::string{"Quit"});
    ought(abled(one, 9));

    slow->released.store(true);

    ought(viewed(loop, one));
    same(one.preview()->format(), talcite::Format::png);

    shown = one.render({{0, 0}, {80, 24}});

    // Wymiary zostają w wierszu stanu (z nagłówka), a z ramki schodzą razem z ramką.
    ought(!one.preview()->awaiting());
    ought(anywhere(shown, "zdjecie.png   PNG 640x352"));

    bool inscribed = false;

    for (int y = 2; y < 22; ++y)
        if (read(shown, y).find("640x352") != std::string::npos) inscribed = true;

    ought(!inscribed);

    // Pasek przy obrazie: Pause, Prev, Next, First — przy jednej klatce bez skutku.
    same(labeled(one, 0), std::string{"Help"});
    ought(abled(one, 0));
    same(labeled(one, 1), std::string{"Pause"});
    ought(abled(one, 1));
    same(labeled(one, 2), std::string{"Quit"});
    ought(abled(one, 2));
    same(labeled(one, 4), std::string{"Prev"});
    ought(abled(one, 4));

    one.legend()->items()[5]->pick();

    same(one.preview()->image()->still(), std::size_t{0});
    ought(one.preview()->image()->play());
    same(labeled(one, 5), std::string{"Next"});
    same(labeled(one, 6), std::string{"First"});
    same(labeled(one, 3), std::string{});
    same(labeled(one, 9), std::string{"Quit"});
    ought(abled(one, 9));

    // Tekst: pasek jak w MC, z UnWrap i Hex; przy ramce go jeszcze nie ma.
    one.view(where / "plik.txt");

    same(labeled(one, 1), std::string{});
    ought(viewed(loop, one));
    same(labeled(one, 0), std::string{"Help"});
    ought(abled(one, 0));
    same(labeled(one, 1), std::string{"UnWrap"});
    same(labeled(one, 2), std::string{"Quit"});
    ought(abled(one, 2));
    same(labeled(one, 3), std::string{"Hex"});
    ought(abled(one, 9));
}

// Przy animacji pola F2, F5, F6, F7 działają: F2 to spacja i etykieta idzie za stanem (`Pause`,
// gdy chodzi, `Play`, gdy stoi) — także po klawiszu na kartce; F5/F6 krokują z zatrzymaniem,
// F7 wraca do pierwszej klatki.
TRIAL("Podgląd: pasek przy animacji — F2 przełącza etykietę za stanem, F5/F6/F7 krokują") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    headed(where / "anim.png", 0x00, 0x01, 0x00, 0x01);

    const auto slow = std::make_shared<Slow>();

    // Klatki po godzinie: `still()` przy chodzącej animacji liczy klatkę z zegara, a próba nie może
    // zależeć od tego, ile trwało wczytanie. Dawniej klatki po sto milisekund i na wolnej maszynie
    // F6 zastawało drugą albo zerową klatkę zamiast pierwszej.
    slow->frames = 3;
    slow->after = std::chrono::hours{1};
    slow->released.store(true);

    ViewScreen one{talcite::Seam<talcite::ImageProvider>{slow}};

    one.view(where / "anim.png");

    ought(viewed(loop, one));
    same(one.preview()->image()->frames(), std::size_t{3});
    ought(one.preview()->image()->play());
    same(labeled(one, 1), std::string{"Pause"});
    ought(abled(one, 1));
    ought(abled(one, 4));

    talcite::ui::KeyEvent space{talcite::ui::Key{U' '}};

    ought(one.dispatch(space));
    ought(!one.preview()->image()->play());
    same(labeled(one, 1), std::string{"Play"});

    one.legend()->items()[1]->pick();

    ought(one.preview()->image()->play());
    same(labeled(one, 1), std::string{"Pause"});

    one.legend()->items()[5]->pick();

    ought(!one.preview()->image()->play());
    same(one.preview()->image()->still(), std::size_t{1});
    same(labeled(one, 1), std::string{"Play"});

    one.legend()->items()[5]->pick();

    same(one.preview()->image()->still(), std::size_t{2});

    one.legend()->items()[4]->pick();

    same(one.preview()->image()->still(), std::size_t{1});

    one.legend()->items()[6]->pick();

    same(one.preview()->image()->still(), std::size_t{0});

    // F3 i F10 z paska przy obrazie odchodzą.
    Heard heard{one};

    one.legend()->items()[9]->pick();

    same(heard.done, 1);
    same(talcite::fs::to_string(one.preview()->where()), std::string{""});
}

// --- Pomoc i ustawienia --------------------------------------------------------------------------

// F1 to pomoc w każdym z trzech pasków; skórkę zakłada `tune` — woła je `Program` przy urodzeniu
// ekranu i wtedy, gdy panele zgłoszą zatwierdzone opcje, ze skórką, którą noszą panele.
TRIAL("Podgląd: F1 otwiera pomoc, tune zakłada skórkę od programu") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    ViewScreen one;

    // Przy ramce i przy tekście.
    one.view(where / "plik.txt");

    ought(pressed(one, talcite::ui::Code::f1));
    ought(dynamic_cast<twa::ui::Help*>(one.modals()->current()) != nullptr);
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);

    ought(viewed(loop, one));

    ought(pressed(one, talcite::ui::Code::f1));
    ought(dynamic_cast<twa::ui::Help*>(one.modals()->current()) != nullptr);
    ought(pressed(one, talcite::ui::Code::escape));

    std::error_code why;

    std::filesystem::create_directories(twa::skins::where(), why);
    std::ofstream{twa::skins::where() / "proba-podglad.json", std::ios::binary}
        << R"({"styles":{"twa.normal":{"foreground":"brightred"}}})";

    ought(one.skin().style("talcite.normal").foreground.transparent);

    // Skórkę daje program — ta sama, którą noszą panele; podgląd jej nie czyta.
    one.tune(twa::skins::read("proba-podglad").await());

    const talcite::Style got = one.skin().style("talcite.normal");

    ought(!got.foreground.transparent);
    same(static_cast<int>(got.foreground.red), 255);

    std::filesystem::remove(twa::skins::where() / "proba-podglad.json", why);
}

// Język na żywo: `tune` składa pasek klawiszy z bieżącego `Lang` — ten, który pasuje do treści:
// ramka, gdy kartka czeka albo jest pusta, obraz przy obrazie, inaczej tekst.
TRIAL("Podgląd: tune składa pasek klawiszy z bieżącego języka, ten, który pasuje do treści") {
    talcite::Loop loop;

    const stdfs::path where = nook();

    pictured(where / "zdjecie.png");

    std::error_code why;

    std::filesystem::create_directories(twa::Lang::where(), why);
    std::ofstream{twa::Lang::where() / "xx-PL.json", std::ios::binary}
        << R"({"preview":{"help":"Pomoc","unwrap":"Zawiń","prev":"Wstecz"}})";

    const auto spoke = [&loop](const char* code) { same(outcome(loop, twa::Lang::instance().read(code)), std::string{}); };

    ViewScreen one{talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}};

    // Kartka czeka: pasek ramki, choć ścieżka już jest.
    one.view(where / "plik.txt");

    ought(one.preview()->awaiting());

    one.tune(one.skin());

    ought(!anywhere(one.render({{0, 0}, {80, 24}}), "UnWrap"));

    ought(viewed(loop, one));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "UnWrap"));

    spoke("xx-PL");

    one.tune(one.skin());

    View shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Pomoc"));
    ought(anywhere(shown, "Zawiń"));
    ought(!anywhere(shown, "Wstecz"));

    one.view(where / "zdjecie.png");

    ought(viewed(loop, one));
    same(one.preview()->format(), talcite::Format::png);

    spoke("en-US");

    one.tune(one.skin());

    shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Prev"));
    ought(!anywhere(shown, "Wstecz"));
    ought(!anywhere(shown, "UnWrap"));

    // Pusta kartka: pasek ramki.
    spoke("xx-PL");

    one.leave();

    spoke("en-US");

    one.tune(one.skin());

    shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Help"));
    ought(!anywhere(shown, "Pomoc"));
    ought(!anywhere(shown, "UnWrap"));
    ought(!anywhere(shown, "Prev"));

    std::filesystem::remove(twa::Lang::where() / "xx-PL.json", why);
}
