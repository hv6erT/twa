#include "twa/preview.hpp"
#include "talcite/fs.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <string>

#include "talcite/event.hpp"
#include "talcite/loop.hpp"
#include "talcite/picture.hpp"
#include "talcite/promise.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/skin.hpp"
#include "image.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

using talcite::Bytes;
using talcite::View;

// Źródło z pamięci, jak plik: oddaje tyle, ile poproszono, od zadanego bajtu — obietnicą, bo tak
// czyta `File::read`; okna wracają przez pętlę.
talcite::Feed fed(std::string said) {
    return [said](std::size_t at, std::size_t most) {
        Bytes made;

        if (at < said.size()) made = talcite::bytes(said.substr(at, most));

        return talcite::Promise<Bytes>{[made](auto resolve, auto) { resolve(made); }};
    };
}

// Obraca pętlę i maluje, aż warunek stanie się prawdą — jak `Term` między klatkami.
template <typename Fn>
bool turned(talcite::Loop& loop, talcite::ui::Root& top, Fn until) {
    for (int tries = 0; tries < 2000; ++tries) {
        (void)top.render({{0, 0}, {40, 8}});

        if (until()) return true;

        (void)loop.bell().wait(std::chrono::milliseconds{5});
        (void)loop.turn();
    }

    return false;
}

// Tekst przez zapowiedź i spełnienie, doprowadzony do pierwszej klatki z wierszami.
void texted(talcite::Loop& loop, talcite::ui::Root& top, twa::ui::Preview& one, const std::string& where,
            const std::string& text) {
    one.await(where);
    one.show(where, fed(text), twa::ui::Head{{}, text.size()});

    ought(turned(loop, top, [&] { return one.viewer()->lines().has_value() || !read(top.render({{0, 0}, {40, 8}}), 1).empty(); }));
}

// Czerwony PNG 4x2 i GIF 3x3 o trzech klatkach po 100 ms — najmniejsze pliki, jakie dekoder
// przyjmie; zrobione raz, wklejone bajtami, żeby próba nie czytała dysku.
const std::array<unsigned char, 73> reddish{0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x02, 0x08, 0x02, 0x00, 0x00, 0x00, 0xf0, 0xca, 0xea, 0x34, 0x00, 0x00, 0x00, 0x10, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xfc, 0xcf, 0x80, 0x00, 0x4c, 0x48, 0x6c, 0x06, 0x00, 0x19, 0x35, 0x01, 0x03, 0xf3, 0x2e, 0xe4, 0x9d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};
const std::array<unsigned char, 153> spinning{0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x03, 0x00, 0x03, 0x00, 0x81, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0xff, 0x0b, 0x4e, 0x45, 0x54, 0x53, 0x43, 0x41, 0x50, 0x45, 0x32, 0x2e, 0x30, 0x03, 0x01, 0x00, 0x00, 0x00, 0x21, 0xf9, 0x04, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x03, 0x00, 0x00, 0x08, 0x07, 0x00, 0x01, 0x08, 0x1c, 0x38, 0x30, 0x20, 0x00, 0x21, 0xf9, 0x04, 0x01, 0x0a, 0x00, 0x01, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x03, 0x00, 0x81, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x07, 0x00, 0x01, 0x08, 0x1c, 0x38, 0x30, 0x20, 0x00, 0x21, 0xf9, 0x04, 0x01, 0x0a, 0x00, 0x01, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x03, 0x00, 0x81, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x07, 0x00, 0x01, 0x08, 0x1c, 0x38, 0x30, 0x20, 0x00, 0x3b};

template <std::size_t N>
Bytes pictured(const std::array<unsigned char, N>& given) {
    Bytes made(N);

    for (std::size_t at = 0; at < N; ++at) made[at] = static_cast<std::byte>(given[at]);

    return made;
}

// Dekoder stb, jak w programie — szew idzie z bajtami do kartki, a dekoduje widżet, na puli,
// do rozmiaru, którego dowie się przy malowaniu.
talcite::Seam<talcite::ImageProvider> imaging() {
    return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()};
}

// Źródło obrazu, jakie przynosi ekran: bajty i szew w domknięciu. Podgląd nie decyduje, czy to
// obraz — kto woła `show(Figure)`, ten zdecydował.
template <std::size_t N>
talcite::Figure figure(const std::array<unsigned char, N>& given) {
    return talcite::figured(pictured(given), imaging());
}

// Obracamy i malujemy, aż widżet obrazu dostanie klatki — jak `texted` przy tekście.
bool pictured(talcite::Loop& loop, talcite::ui::Root& top, const twa::ui::Preview& one) {
    return turned(loop, top, [&one] { return !one.image()->busy() && one.image()->frames() > 0; });
}

}

// --- Zapowiedź i spełnienie ---------------------------------------------------------------------

// Przed zapowiedzią kartka jest pusta. Zapowiedź stawia ramkę z nazwą pliku i mówi, że plik się
// czyta; spełnienie tekstem zamienia ramkę na wiersze — po obrocie pętli, bo okna wracają przez nią.
TRIAL("Podgląd: pusty przed zapowiedzią, ramka po niej, wiersze po spełnieniu") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    View made = top.render({{0, 0}, {40, 8}});

    same(read(made, 0), std::string{""});
    same(read(made, 1), std::string{""});
    ought(!one->awaiting());

    one->await("/dom/plik.txt");

    ought(one->awaiting());
    same(one->format(), talcite::Format::none);
    same(talcite::fs::to_string(one->where()), std::string{"/dom/plik.txt"});

    made = top.render({{0, 0}, {40, 8}});

    same(read(made, 0), std::string{"plik.txt   loading…"});
    ought(read(made, 1).find("plik.txt") != std::string::npos);

    const std::string text = "pierwszy\ndrugi\ntrzeci\n";

    one->show("/dom/plik.txt", fed(text), twa::ui::Head{{}, text.size()});

    ought(!one->awaiting());
    ought(turned(loop, top, [&] { return read(top.render({{0, 0}, {40, 8}}), 1) == "pierwszy"; }));

    made = top.render({{0, 0}, {40, 8}});

    same(read(made, 2), std::string{"drugi"});
    same(read(made, 3), std::string{"trzeci"});
}

// Głowa ze źródłem rozgrzewa szpulę: pierwsza klatka po spełnieniu ma wiersze **bez obrotu pętli**
// — te bajty ekran już przeczytał jako nagłówek, więc plik sieciowy nie pokazuje pustki do
// pierwszego okna. Bez głowy klatka jest pusta, jak wyżej.
TRIAL("Podgląd: głowa ze źródłem daje wiersze w pierwszej klatce, bez obrotu pętli") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    const std::string text = "pierwszy\ndrugi\ntrzeci\n";
    const Bytes head = talcite::bytes(text.substr(0, 9));

    one->await("/dom/plik.txt", twa::ui::Head{head, text.size()});
    one->show("/dom/plik.txt", fed(text), twa::ui::Head{head, text.size()});

    const View made = top.render({{0, 0}, {40, 8}});

    same(read(made, 1), std::string{"pierwszy"});
    ought(one->viewer()->at().has_value());
    (void)loop;
}

// Spełnienie liczy się tylko dla ścieżki, na którą kartka czeka: bez zapowiedzi nic, dla innej
// ścieżki nic, po `clear()` nic — wynik dla zamkniętego pliku nie ma prawa wejść na kartkę.
TRIAL("Podgląd: spełnienie bez zapowiedzi, dla innej ścieżki i po clear jest ignorowane") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    const std::string text = "abc\n";

    one->show("/dom/plik.txt", fed(text), twa::ui::Head{{}, text.size()});

    ought(!one->awaiting());
    same(read(top.render({{0, 0}, {40, 8}}), 0), std::string{""});

    one->await("/dom/inny.txt");
    one->show("/dom/plik.txt", fed(text), twa::ui::Head{{}, text.size()});

    ought(one->awaiting());

    one->show("/dom/inny.txt", figure(reddish));

    ought(!one->awaiting());
    same(one->format(), talcite::Format::png);

    one->await("/dom/trzeci.txt");
    one->clear();

    ought(!one->awaiting());
    same(talcite::fs::to_string(one->where()), std::string{""});

    one->show("/dom/trzeci.txt", fed(text), twa::ui::Head{{}, text.size()});

    ought(!one->awaiting());
    same(read(top.render({{0, 0}, {40, 8}}), 0), std::string{""});
    same(*one->viewer()->whole(), std::size_t{0});
}

// --- Tekst ----------------------------------------------------------------------------------------

// Nazwa z lewej, dalej wiersz/wiersze, bajt/rozmiar i procent. Liczba wierszy jest pytajnikiem,
// dopóki szpula nie przeszła dokumentu do końca — nawet krótkiego, bo koniec poznaje się tylko
// czytając za nim (w MC stoi tam `+`); bajty i rozmiar są znane od razu.
TRIAL("Podgląd: wiersz stanu mówi, gdzie jesteśmy") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    texted(loop, top, *one, "/dom/plik.txt", "pierwszy\ndrugi\ntrzeci\n");

    const View made = top.render({{0, 0}, {40, 8}});

    ought(read(made, 0).starts_with("plik.txt   1/"));
    ought(read(made, 0).ends_with("0/22  0%"));
}

TRIAL("Podgląd: wiersz stanu idzie za przewijaniem") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    std::string text;

    for (int which = 0; which < 50; ++which) text += "wiersz " + std::to_string(which) + "\n";

    texted(loop, top, *one, "/dom/dlugi.txt", text);

    one->focus();

    ought(one->viewer()->focused());

    talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::down}};

    ought(top.dispatch(down));

    const View made = top.render({{0, 0}, {40, 8}});

    same(read(made, 1), std::string{"wiersz 1"});
    ought(read(made, 0).starts_with("dlugi.txt   2/"));
}

TRIAL("Podgląd: clear zwalnia źródło i czyści wiersz stanu") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    int asked = 0;

    one->await("/dom/plik.txt");
    one->show(
        "/dom/plik.txt",
        [&asked](std::size_t, std::size_t) {
            ++asked;

            return talcite::Promise<Bytes>{[](auto resolve, auto) { resolve(talcite::bytes("abc\n")); }};
        },
        twa::ui::Head{{}, 4});

    ought(turned(loop, top, [&] { return read(top.render({{0, 0}, {40, 8}}), 1) == "abc"; }));
    ought(asked > 0);

    one->clear();

    const int was = asked;

    const View made = top.render({{0, 0}, {40, 8}});

    same(asked, was);
    same(read(made, 0), std::string{""});
    same(read(made, 1), std::string{""});
    same(talcite::fs::to_string(one->where()), std::string{""});
}

TRIAL("Podgląd: role — twa.status na wierszu stanu, twa.viewer na treści") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    talcite::Style head{};
    talcite::Style body{};

    head.foreground = talcite::Color{false, 10, 20, 30};
    body.foreground = talcite::Color{false, 40, 50, 60};

    top.skin(talcite::ui::Skin{{{"twa.status", head}, {"twa.viewer", body}}});

    texted(loop, top, *one, "/dom/plik.txt", "abc\n");

    const View made = top.render({{0, 0}, {40, 8}});

    same(made.at({0, 0}).style.foreground.red, static_cast<std::uint8_t>(10));
    same(made.at({0, 1}).style.foreground.red, static_cast<std::uint8_t>(40));
}

// --- Obraz ----------------------------------------------------------------------------------------

// Obraz po bajtach ze szwem: rodzaj i wymiar z nagłówka w wierszu stanu od razu, klatki po
// zamówieniu na puli; ognisko na kartce (obraz go nie bierze), a kolejny tekst przepina treść
// z powrotem i oddaje ognisko przeglądarce. Bajty bez nagłówka obrazu albo bez szwu idą tekstem.
TRIAL("Podgląd: obraz po bajtach ze szwem — rodzaj i wymiar w wierszu stanu, ognisko na kartce") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);
    (void)top.render({{0, 0}, {40, 8}});

    ought(!one->focusable());

    one->await("/dom/obraz.png");

    // Ramka bierze ognisko jak obraz: klawisze nie mają spaść pod kartkę, gdy plik się czyta.
    ought(one->focusable());

    one->show("/dom/obraz.png", figure(reddish));

    ought(!one->awaiting());
    same(one->format(), talcite::Format::png);
    ought(one->focusable());

    View made = top.render({{0, 0}, {40, 8}});

    same(read(made, 0), std::string{"obraz.png   PNG 4x2"});
    ought(one->image()->busy());

    ought(pictured(loop, top, *one));
    same(one->image()->frames(), std::size_t{1});
    same(read(top.render({{0, 0}, {40, 8}}), 0), std::string{"obraz.png   PNG 4x2"});

    one->focus();

    same(top.focused_node(), static_cast<talcite::ui::Node*>(one.get()));

    texted(loop, top, *one, "/dom/plik.txt", "abc\n");

    same(one->format(), talcite::Format::none);
    ought(!one->focusable());

    made = top.render({{0, 0}, {40, 8}});

    same(read(made, 1), std::string{"abc"});

    one->focus();

    same(top.focused_node(), static_cast<talcite::ui::Node*>(one->viewer().get()));

    one->clear();

    same(one->format(), talcite::Format::none);
    ought(!one->image()->held());

    // Źródło bez dostawcy: obraz pusty, ale wciąż obraz — rodzaj z nagłówka dla wiersza stanu,
    // ognisko w kartce, jak przy każdym obrazie. Że to obraz, zdecydował wołający, nie podgląd.
    one->await("/dom/obraz.png");
    one->show("/dom/obraz.png", talcite::figured(pictured(reddish), {}));

    same(one->format(), talcite::Format::png);
    ought(!one->image()->held());
    ought(one->focusable());
    (void)loop;
}

// Animacja: klatki liczą się po pierwszym malowaniu; spacja zatrzymuje i puszcza, strzałki
// krokują z zatrzymaniem i zawijają, Home wraca do pierwszej. Przy jednej klatce klawisze nie
// znaczą nic i idą dalej.
// Między zapowiedzią a spełnieniem ramka mówi, co o pliku wiadomo z nagłówka: dla obrazu wymiary,
// dla reszty długość — pośrodku ramki. Zapowiedź z nagłówkiem na ten sam plik niczego nie zwalnia,
// tylko dopisuje; na inny plik jest nową zapowiedzią. Spełnienie zdejmuje ramkę razem z napisem,
// a następna zapowiedź bez nagłówka zaczyna od pustej ramki.
TRIAL("Podgląd: await z nagłówkiem pisze wymiary albo długość w ramce, po show znika") {
    // Nagłówek obrazu wraca przez `here()`, a to wymaga pętli wątku — jak w programie.
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);
    (void)top.render({{0, 0}, {40, 8}});

    // Nagłówek PNG 640x480: sygnatura, IHDR — tyle, ile `shaped` potrzebuje.
    const std::array<unsigned char, 24> heading{0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
                                                0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x02, 0x80, 0x00, 0x00, 0x01, 0xe0};

    one->await("/dom/obraz.png");
    one->await("/dom/obraz.png", twa::ui::Head{pictured(heading), 900000});

    ought(one->awaiting());

    View made = top.render({{0, 0}, {40, 8}});

    ought(anywhere(made, "640x480"));
    ought(!anywhere(made, "KB"));
    same(read(made, 0), std::string{"obraz.png   loading…"});

    // Pośrodku: ramka zajmuje wiersze 1–7, napis stoi w środku, nie pod tytułem.
    ought(read(made, 2).find("640x480") == std::string::npos);
    ought(read(made, 4).find("640x480") != std::string::npos);

    one->show("/dom/obraz.png", figure(reddish));

    ought(!anywhere(top.render({{0, 0}, {40, 8}}), "640x480"));

    // Tekst: nagłówek bez wymiarów, więc długość — i to długość mówi, na ile się czeka.
    one->await("/dom/plik.txt", twa::ui::Head{Bytes{std::byte{'a'}, std::byte{'b'}}, 12345});

    made = top.render({{0, 0}, {40, 8}});

    ought(anywhere(made, "12.1 KB"));
    same(read(made, 0), std::string{"plik.txt   loading…"});

    // Zapowiedź na inny plik bez nagłówka: pusta ramka.
    one->await("/dom/drugi.png");

    ought(!anywhere(top.render({{0, 0}, {40, 8}}), "12.1 KB"));

    // Bez długości i bez wymiarów nie ma co pisać: zero bajtów to „nic nie czytaliśmy".
    one->await("/dom/drugi.png", twa::ui::Head{});

    ought(!anywhere(top.render({{0, 0}, {40, 8}}), " B"));
}

TRIAL("Podgląd: animacja — spacja zatrzymuje, strzałki krokują z zatrzymaniem") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Preview>();

    top.children().add(one);

    one->await("/dom/ruch.gif");
    one->show("/dom/ruch.gif", figure(spinning));
    one->focus();

    ought(pictured(loop, top, *one));

    same(one->image()->frames(), std::size_t{3});
    ought(one->image()->play());

    pressed(top, U' ');

    ought(!one->image()->play());

    View made = top.render({{0, 0}, {40, 8}});

    ought(read(made, 0).find("GIF 3x3") != std::string::npos);
    ought(read(made, 0).find("/3") != std::string::npos);
    ought(read(made, 0).find("paused") != std::string::npos);

    one->image()->still(0);

    pressed(top, talcite::ui::Code::right);

    same(one->image()->still(), std::size_t{1});

    pressed(top, talcite::ui::Code::right);
    pressed(top, talcite::ui::Code::right);

    same(one->image()->still(), std::size_t{0});

    pressed(top, talcite::ui::Code::left);

    same(one->image()->still(), std::size_t{2});

    pressed(top, talcite::ui::Code::home);

    same(one->image()->still(), std::size_t{0});

    made = top.render({{0, 0}, {40, 8}});

    ought(read(made, 0).find("1/3") != std::string::npos);

    pressed(top, U' ');

    ought(one->image()->play());

    // Strzałka na chodzącej animacji zatrzymuje ją i robi krok.
    pressed(top, talcite::ui::Code::right);

    ought(!one->image()->play());

    // Obraz nieruchomy: klawisze nie są jego.
    one->await("/dom/obraz.png");
    one->show("/dom/obraz.png", figure(reddish));
    one->focus();

    talcite::ui::KeyEvent space{talcite::ui::Key{U' '}};

    ought(!top.dispatch(space));
}
