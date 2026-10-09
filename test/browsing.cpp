#include "twa/panel.hpp"
#include "talcite/fs.hpp"
#include "twa/event.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/modal.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/menuseparator.hpp"
#include "talcite/loop.hpp"
#include "talcite/picture.hpp"
#include "talcite/pool.hpp"
#include "talcite/root.hpp"
#include "talcite/skin.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

namespace stdfs = std::filesystem;

using talcite::View;
using talcite::fs::Entry;
using talcite::fs::Kind;

Entry made(const char* name, Kind kind, std::uintmax_t size = 0,
           std::chrono::sys_seconds written = {}) {
    Entry one;

    // Nazwa przez `from_string`: `path` z gołego `const char*` MSVC czyta w stronie kodowej ANSI,
    // więc „Abecadło" wychodziło jako „AbecadĹ‚o".
    one.where = stdfs::path{"/dom"} / talcite::fs::from_string(name);
    one.kind = kind;
    one.size = size;
    one.modified = written;

    return one;
}

// Panel na korzeniu 40×10: wiersz 0 to ramka, 1 nagłówek, 2–6 wpisy, 7 kreska, 8 wiersz stanu,
// 9 ramka — jak w MC.
std::shared_ptr<twa::ui::Panel> shown(talcite::ui::Root& top, std::vector<Entry> given,
                                     const char* where = "/dom") {
    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{where});

    top.children().add(one);

    one->hold(stdfs::path{where}, std::move(given));

    return one;
}

// Chwila, która **na zegarze tego komputera** wypada o podanej porze — panel pokazuje czas lokalny,
// więc próba nie może zależeć od strefy, w której biegnie.
std::chrono::sys_seconds dated(int year, unsigned month, unsigned day, int hour, int minute) {
    std::tm local{};

    local.tm_year = year - 1900;
    local.tm_mon = static_cast<int>(month) - 1;
    local.tm_mday = static_cast<int>(day);
    local.tm_hour = hour;
    local.tm_min = minute;
    local.tm_isdst = -1;

    return std::chrono::sys_seconds{std::chrono::seconds{std::mktime(&local)}};
}

}

TRIAL("Panel: katalogi przed plikami, po nazwie bez wielkości liter, .. na czele") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("b.txt", Kind::file), made("A.txt", Kind::file),
                                 made("zz", Kind::folder), made("Aa", Kind::folder)});

    const std::vector<Entry>& held = one->entries();

    same(held.size(), std::size_t{5});
    same(talcite::fs::to_string(held[0].where), std::string{"/"});
    same(talcite::fs::to_string(held[1].where.filename()), std::string{"Aa"});
    same(talcite::fs::to_string(held[2].where.filename()), std::string{"zz"});
    same(talcite::fs::to_string(held[3].where.filename()), std::string{"A.txt"});
    same(talcite::fs::to_string(held[4].where.filename()), std::string{"b.txt"});
}

// `..` stoi w każdym katalogu, także w korzeniu — tam prowadzi na „Ten komputer" (pusta ścieżka),
// jak w Eksploratorze; dawniej w korzeniu go nie było i z `C:\` nie dało się dojść do `D:\`.
TRIAL("Panel: w korzeniu .. prowadzi na Ten komputer") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("x", Kind::file)}, "/");

    same(one->entries().size(), std::size_t{2});
    ought(one->entries()[0].where.empty());
    same(talcite::fs::to_string(one->entries()[1].where.filename()), std::string{"x"});
}

TRIAL("Panel: wiersze jak w MC — ukośnik przed katalogiem, UP--DIR i SUB-DIR") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("obraz", Kind::folder), made("plik.txt", Kind::file, 1234,
                                                                   dated(2020, 6, 7, 8, 9))});

    const View view = top.render({{0, 0}, {40, 10}});

    const std::string first = read(view, 2);
    const std::string second = read(view, 3);
    const std::string third = read(view, 4);

    ought(first.starts_with("│.."));
    ought(first.find("UP--DIR") != std::string::npos);
    ought(second.starts_with("│/obraz"));
    ought(second.find("SUB-DIR") != std::string::npos);
    ought(third.starts_with("│plik.txt"));
    ought(third.find("1234") != std::string::npos);
    ought(third.find("Jun  7  2020") != std::string::npos);

    // Rozmiar i czas stoją w prawo w kolumnach stałej szerokości, jak w MC — liczba przylega do
    // czasu, a czas do ramki, a nie do nazwy.
    ought(third.find("   1234 Jun  7  2020│") != std::string::npos);
}

// Słownik kolumn dla okna opcji: wszystkie dziewięć, w porządku tabeli — okno nie przepisuje go u siebie.
// Stan z soczewki (L4) stoi na końcu słownika, choć na półce domyślnie idzie pierwszy.
TRIAL("Panel: columns — słownik wszystkich kolumn, jakie panel zna") {
    same(twa::ui::Panel::columns(), (std::vector<std::string>{"name", "size", "written", "title", "year", "genre",
                                                              "runtime", "rated", "state"}));
}

TRIAL("Panel: rozmiar mieści się w siedmiu kratkach — bajty, potem K, M, G") {
    talcite::ui::Root top;

    const auto one =
        shown(top, {made("a", Kind::file, 9999999), made("b", Kind::file, 12345678),
                    made("c", Kind::file, 123456789012ULL)});

    const View view = top.render({{0, 0}, {40, 10}});

    ought(read(view, 3).find("9999999") != std::string::npos);
    ought(read(view, 4).find("12056K") != std::string::npos);
    ought(read(view, 5).find("117737M") != std::string::npos);
}

TRIAL("Panel: czas z bieżącego roku pokazuje godzinę, starszy rok") {
    talcite::ui::Root top;

    const std::chrono::year_month_day today{
        std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now())};

    const int year = static_cast<int>(today.year());

    const auto one = shown(top, {made("a", Kind::file, 1, dated(year, 1, 5, 3, 4)),
                                 made("b", Kind::file, 1, dated(year - 3, 12, 31, 23, 59))});

    const View view = top.render({{0, 0}, {40, 10}});

    ought(read(view, 3).find("Jan  5 03:04") != std::string::npos);
    ought(read(view, 4).find("Dec 31  " + std::to_string(year - 3)) != std::string::npos);
}

#ifndef _WIN32

// Czas w panelu i w oknie historii jest lokalny, z przesunięciem dla **tamtej** chwili: 8:09 UTC to
// w Warszawie 10:09 w czerwcu (czas letni) i 9:09 w styczniu. Strefa jako reguła POSIX, bez plików
// stref — próba nie zależy od tego, co zainstalowano.
TRIAL("Panel: czas pliku po lokalnemu, z czasem letnim tamtej chwili") {
    const char* was = std::getenv("TZ");
    const std::string kept = was != nullptr ? was : "";

    ::setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    ::tzset();

    const int year = static_cast<int>(
        std::chrono::year_month_day{std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now())}.year());

    const auto at = [](int whole, unsigned month, unsigned day, int hour, int minute) {
        return std::chrono::sys_days{std::chrono::year_month_day{std::chrono::year{whole}, std::chrono::month{month},
                                                                 std::chrono::day{day}}} +
               std::chrono::hours{hour} + std::chrono::minutes{minute};
    };

    talcite::ui::Root top;

    const auto one = shown(top, {made("a", Kind::file, 1, at(year, 6, 7, 8, 9)),
                                 made("b", Kind::file, 1, at(year, 1, 5, 8, 9)),
                                 made("c", Kind::file, 1, at(year - 1, 12, 31, 23, 30))});

    const View view = top.render({{0, 0}, {40, 10}});

    const std::string summer = read(view, 3);
    const std::string winter = read(view, 4);
    const std::string night = read(view, 5);

    if (was != nullptr) ::setenv("TZ", kept.c_str(), 1);
    else ::unsetenv("TZ");

    ::tzset();

    ought(summer.find("Jun  7 10:09") != std::string::npos);
    ought(winter.find("Jan  5 09:09") != std::string::npos);
    ought(night.find("Jan  1 00:30") != std::string::npos);
}

#endif

TRIAL("Panel: wykonywalny i wiszące dowiązanie przed rozszerzeniem, jak w MC") {
    talcite::ui::Root top;

    talcite::Style red;

    red.foreground.transparent = false;
    red.foreground.red = 255;

    talcite::Style green;

    green.foreground.transparent = false;
    green.foreground.green = 255;

    top.skin(talcite::ui::Skin{{{"twa.file.executable", red}, {"twa.file.stalelink", green}}});

    Entry program = made("skrypt.sh", Kind::file);

    program.attributes.executable = true;

    Entry hanging = made("wiszace", Kind::link);

    hanging.attributes.stale = true;

    const auto one = shown(top, {program, hanging}, "/");

    const View view = top.render({{0, 0}, {40, 10}});

    // `skrypt.sh` ma rozszerzenie ze źródeł, ale bit wykonywania jest przed rozszerzeniem. Wiersz
    // pierwszy to `..`.
    same(view.at({1, 3}).style.foreground, red.foreground);
    same(view.at({1, 4}).style.foreground, green.foreground);
}

TRIAL("Panel: rola nazwy po rodzaju i po rozszerzeniu") {
    talcite::ui::Root top;

    talcite::Style red;

    red.foreground.transparent = false;
    red.foreground.red = 255;

    talcite::Style green;

    green.foreground.transparent = false;
    green.foreground.green = 255;

    talcite::Style blue;

    blue.foreground.transparent = false;
    blue.foreground.blue = 255;

    top.skin(talcite::ui::Skin{
        {{"twa.file.directory", red}, {"twa.file.archive", green}, {"twa.file.symlink", blue}}});

    const auto one = shown(top, {made("kat", Kind::folder), made("paczka.TAR", Kind::file),
                                 made("skrot", Kind::link), made("zwykly.xyz", Kind::file)},
                           "/");

    const View view = top.render({{0, 0}, {40, 10}});

    // Kolejność: `..`, katalog, potem pliki po nazwie — `paczka.TAR` przed `skrot` przed `zwykly.xyz`.
    same(view.at({1, 3}).style.foreground, red.foreground);
    same(view.at({1, 4}).style.foreground, green.foreground);
    same(view.at({1, 5}).style.foreground, blue.foreground);
    ought(view.at({1, 6}).style.foreground.transparent);
}

TRIAL("Panel: entry() to bieżący wpis, Enter na katalogu prosi o wejście, na pliku milczy") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("kat", Kind::folder), made("plik", Kind::file)});

    std::vector<stdfs::path> asked;

    twa::ui::Panel* const at = one.get();

    (void)one->on<talcite::ui::PickEvent>([&asked, at](talcite::ui::PickEvent&) {
        asked.push_back(at->current()->where);

        return true;
    });

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();

    // Wiersz 0 to `..` — prosi o katalog nadrzędny.
    ought(one->current() != nullptr);
    same(talcite::fs::to_string(one->current()->where), std::string{"/"});

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(top.dispatch(enter));
    same(asked.size(), std::size_t{1});
    same(talcite::fs::to_string(asked[0]), std::string{"/"});

    one->table()->which(1);

    talcite::ui::KeyEvent again{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(top.dispatch(again));
    same(asked.size(), std::size_t{2});
    same(talcite::fs::to_string(asked[1]), talcite::fs::to_string(stdfs::path{"/dom"} / "kat"));

    one->table()->which(2);

    talcite::ui::KeyEvent third{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(top.dispatch(third));
    same(asked.size(), std::size_t{2});
}

TRIAL("Panel: rola idzie za ogniskiem tabeli — twa.panel bez, twa.panel.focus z ogniskiem") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("plik", Kind::file)});

    same(one->role(), std::string{"twa.panel"});

    one->table()->focus();

    same(one->role(), std::string{"twa.panel.focus"});

    one->table()->unfocus();

    same(one->role(), std::string{"twa.panel"});
}

// Tytuł czynnego panelu ma własną barwę — w MC odwrotną (`reverse`), gdy bierny idzie zwyczajnie.
TRIAL("Panel: tytuł czynnego panelu bierze twa.panel.focus.title, biernego twa.panel.title") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("plik", Kind::file)});

    talcite::Style still{};
    talcite::Style lit{};

    still.foreground = talcite::Color{false, 10, 20, 30};
    lit.foreground = talcite::Color{false, 40, 50, 60};

    top.skin(talcite::ui::Skin{{{"twa.panel.title", still}, {"twa.panel.focus.title", lit}}});

    // Tytuł `/dom` stoi gdzieś na środku górnej krawędzi — szukamy kratki z ukośnikiem, bo
    // krawędź jest z liter wielobajtowych i pozycja w napisie nie jest numerem kolumny.
    const View first = top.render({{0, 0}, {40, 10}});

    int x = 0;

    while (x < 40 && first.at({x, 0}).letter != U'/') ++x;

    ought(x > 0 && x < 40);
    same(top.render({{0, 0}, {40, 10}}).at({x, 0}).style.foreground.red, static_cast<std::uint8_t>(10));

    one->table()->focus();

    same(top.render({{0, 0}, {40, 10}}).at({x, 0}).style.foreground.red, static_cast<std::uint8_t>(40));
}

// Wiersz stanu MC: nad dolną krawędzią, pod kreską ze złączkami — nie w krawędzi.
TRIAL("Panel: wiersz stanu pod kreską pokazuje bieżący wpis — UP--DIR, /katalog, plik, -> cel") {
    talcite::ui::Root top;

    Entry link = made("skrot", Kind::link);

    link.target = stdfs::path{"/gdzie/indziej"};

    const auto one = shown(top, {made("kat", Kind::folder), made("plik", Kind::file), link});

    View view = top.render({{0, 0}, {40, 10}});

    same(read(view, 7), std::string{"├──────────────────────────────────────┤"});
    same(read(view, 8), std::string{"│UP--DIR                               │"});
    same(read(view, 9), std::string{"└──────────────────────────────────────┘"});

    one->table()->which(1);

    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│/kat                                  │"});

    one->table()->which(2);

    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│plik                                  │"});

    one->table()->which(3);

    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│-> /gdzie/indziej                     │"});

    // Nowa treść stawia wskazanie na pierwszym wierszu — wiersz stanu ma iść za treścią, nie za
    // ruchem, bo tabela ruchu tu nie zgłasza.
    one->hold("/", {made("inny", Kind::file)});

    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│UP--DIR                               │"});

    // Bez wierszy nie ma czego pokazać, ale wiersz stanu zostaje — jak w MC. Wierszy nie ma tylko
    // „Ten komputer" bez miejsc, bo katalog ma zawsze `..`.
    one->hold(std::vector<twa::Place>{});

    view = top.render({{0, 0}, {40, 10}});

    same(read(view, 7), std::string{"├──────────────────────────────────────┤"});
    same(read(view, 8), std::string{"│                                      │"});
}

// Pozycja półki pod wskazaniem: dopasowana po ścieżce wpisu, milczy dla `..` i dla wpisu, którego
// półka nie rozpoznaje; przeżywa przesianie, bo dopasowanie idzie po ścieżce, nie po numerze
// wiersza. Wiersz stanu mówi wtedy, czym pozycja jest, zamiast powtarzać nazwę.
TRIAL("Panel: item() to pozycja pod wskazaniem, a wiersz stanu mówi, czym jest") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    top.children().add(one);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Heat";
    film.card.identity.years.from = 1995;
    film.path = stdfs::path{"/dom"} / "Heat (1995)";

    twa::shelf::Item show;

    show.card.identity.kind = twa::shelf::Kind::series;
    show.card.identity.title = "Show";
    show.card.identity.years = {2001, 2004};
    show.path = stdfs::path{"/dom"} / "Show (2001-2004)";

    twa::shelf::Item part;

    part.card.identity.kind = twa::shelf::Kind::episode;
    part.card.identity.number = 5;
    part.card.identity.parent = std::make_shared<const twa::shelf::Identity>(show.card.identity);
    part.path = stdfs::path{"/dom"} / "Show S01E05.mkv";

    twa::shelf::Item specials;

    specials.card.identity.kind = twa::shelf::Kind::season;
    specials.card.identity.number = 0;
    specials.card.identity.parent = std::make_shared<const twa::shelf::Identity>(show.card.identity);
    specials.path = stdfs::path{"/dom"} / "Specials";

    one->hold(stdfs::path{"/dom"},
              {made("Heat (1995)", Kind::folder), made("Show (2001-2004)", Kind::folder),
               made("Show S01E05.mkv", Kind::file), made("notes.txt", Kind::file), made("Specials", Kind::folder)},
              std::vector<twa::shelf::Item>{film, show, part, specials});

    same(one->items().size(), std::size_t{4});

    ought(one->item() == nullptr);
    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│UP--DIR                               │"});

    one->table()->which(1);

    ought(one->item() != nullptr);
    same(one->item()->card.identity.title, std::string{"Heat"});
    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│Movie · 1995                          │"});

    one->table()->which(2);

    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│Series · 2001-2004                    │"});

    // Sezon zerowy słowem, nie „Season 0" (katalogi przed plikami: `Specials` jest trzeci).
    one->table()->which(3);

    ought(one->item() != nullptr);
    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│Specials                              │"});

    one->table()->which(4);

    ought(one->item() == nullptr);
    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│notes.txt                             │"});

    one->table()->which(5);

    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│Episode 5                             │"});

    one->filter({"Show*", false, false});
    one->table()->which(1);

    ought(one->item() != nullptr);
    same(one->item()->card.identity.kind, twa::shelf::Kind::series);

    one->hold(stdfs::path{"/dom"}, {made("Heat (1995)", Kind::folder)});

    ought(one->items().empty());

    one->table()->which(1);

    ought(one->item() == nullptr);

    // Odcinek pod sezonem mówi kodem, jak w nazwie pliku (L9a), a plik z dwoma odcinkami — zakresem.
    twa::shelf::Identity season;

    season.kind = twa::shelf::Kind::season;
    season.number = 1;
    season.parent = std::make_shared<const twa::shelf::Identity>(show.card.identity);

    twa::shelf::Item pilot;

    pilot.card.identity.kind = twa::shelf::Kind::episode;
    pilot.card.identity.number = 5;
    pilot.card.identity.parent = std::make_shared<const twa::shelf::Identity>(season);
    pilot.path = stdfs::path{"/dom"} / "Show S01E05.mkv";

    twa::shelf::Item twin = pilot;

    twin.card.identity.number = 6;
    twin.card.identity.through = 7;
    twin.path = stdfs::path{"/dom"} / "Show S01E06-E07.mkv";

    one->hold(stdfs::path{"/dom"}, {made("Show S01E05.mkv", Kind::file), made("Show S01E06-E07.mkv", Kind::file)},
              std::vector<twa::shelf::Item>{pilot, twin});

    one->table()->which(1);

    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│Episode S01E05                        │"});

    one->table()->which(2);

    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│Episode S01E06-E07                    │"});
}

// Pozycje jako `optional`: pustka to „nie półka", pusty wektor to półka bez rozpoznanych pozycji.
// `only` na półce zostawia tylko wpisy z pozycją i `..`; poza półką nic nie zmienia, także gdy
// półka jest pusta — wtedy nie ma czego ukrywać, ale wszystko znika, bo tak brzmi przełącznik.
// Wskazanie i zaznaczenie przeżywają przesianie po nazwach, jak przy filtrze.
TRIAL("Panel: shelved mówi o półce, a only zostawia na niej tylko rozpoznane pozycje") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    top.children().add(one);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Heat";
    film.card.identity.years.from = 1995;
    film.path = stdfs::path{"/dom"} / "Heat (1995)";

    const std::vector<talcite::fs::Entry> entries{made("Heat (1995)", Kind::folder), made("notes.txt", Kind::file),
                                                  made("poster.jpg", Kind::file)};

    one->hold(stdfs::path{"/dom"}, entries);

    ought(!one->shelved());
    ought(!one->only());
    same(one->entries().size(), std::size_t{4});

    one->only(true);

    ought(one->only());
    same(one->entries().size(), std::size_t{4});

    one->hold(stdfs::path{"/dom"}, entries, std::vector<twa::shelf::Item>{film});

    ought(one->shelved());
    same(one->entries().size(), std::size_t{2});
    same(one->entries()[0].where, stdfs::path{"/dom"}.parent_path());
    same(talcite::fs::to_string(one->entries()[1].where.filename()), std::string{"Heat (1995)"});

    one->table()->which(1);

    ought(one->item() != nullptr);

    one->only(false);

    same(one->entries().size(), std::size_t{4});
    ought(one->item() != nullptr);
    same(one->item()->card.identity.title, std::string{"Heat"});

    one->only(true);

    same(one->entries().size(), std::size_t{2});

    one->hold(stdfs::path{"/dom"}, entries, std::vector<twa::shelf::Item>{});

    ought(one->shelved());
    same(one->entries().size(), std::size_t{1});

    one->hold(stdfs::path{"/dom"}, entries);

    ought(!one->shelved());
    same(one->entries().size(), std::size_t{4});
}

// Waga pojemnika dochodzi po skanie: do tego czasu katalog pozycji ma w kolumnie rozmiaru napis
// katalogu, potem swoją wagę — jak katalog w MC po Ctrl+Space. Waga dla ścieżki, której panel nie
// zna (poprzednie odwiedziny), nie zmienia niczego. Na półce kolumny idą z `shelf.columns`, gdzie
// rozmiaru domyślnie nie ma — próba go dokłada.
TRIAL("Panel: waga pojemnika staje w kolumnie rozmiaru, gdy dojdzie") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    one->columns({}, {"name", "size"});

    top.children().add(one);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Heat";
    film.path = stdfs::path{"/dom"} / "Heat (1995)";

    one->hold(stdfs::path{"/dom"}, {made("Heat (1995)", Kind::folder)}, std::vector<twa::shelf::Item>{film});

    ought(read(top.render({{0, 0}, {40, 10}}), 3).find("SUB-DIR") != std::string::npos);

    one->weighed(stdfs::path{"/dom"} / "Alien (1979)", 777);

    ought(read(top.render({{0, 0}, {40, 10}}), 3).find("SUB-DIR") != std::string::npos);
    ought(!one->items().front().size);

    one->weighed(stdfs::path{"/dom"} / "Heat (1995)", 12345);

    const std::string shown = read(top.render({{0, 0}, {40, 10}}), 3);

    ought(shown.find("SUB-DIR") == std::string::npos);
    ought(shown.find("  12345│") != std::string::npos);
    same(one->items().front().size.value_or(0), std::uintmax_t{12345});
}

// Kolumny z ustawień: poza półką `panel.columns`, na półce `shelf.columns` — tytuł i rok z karty,
// wpis bez pozycji ma pustkę. Nazwa nieznana schodzi, pusty wykaz daje trzy kolumny z MC. Wykazy
// podaje panelowi ekran (`columns`), a nowe wchodzą od razu — panel przesiewa, katalogu nie czyta.
TRIAL("Panel: kolumny z ustawień, na półce z karty, nieznane schodzą, puste dają domyślne") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    // Wykazy wbudowane — panel ustawień nie zna, podaje mu je ekran.
    one->columns({"name", "size", "written"}, {"name", "title", "year"});

    top.children().add(one);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Gorączka";
    film.card.identity.years.from = 1995;
    film.path = stdfs::path{"/dom"} / "Heat (1995)";
    film.card.description.set(twa::shelf::Trait::genre, twa::shelf::Value{std::vector<std::string>{"Crime", "Drama"}});
    film.card.description.set(twa::shelf::Trait::runtime, twa::shelf::Value{std::chrono::minutes{170}});
    film.card.description.set(twa::shelf::Trait::rated, twa::shelf::Value{std::string{"R"}});

    twa::shelf::Item show;

    show.card.identity.kind = twa::shelf::Kind::series;
    show.card.identity.title = "Show";
    show.card.identity.years = {2001, 2004};
    show.path = stdfs::path{"/dom"} / "Show (2001-2004)";

    const std::vector<talcite::fs::Entry> entries{made("Heat (1995)", Kind::folder, 0, dated(2020, 6, 7, 8, 9)),
                                                  made("Show (2001-2004)", Kind::folder),
                                                  made("notes.txt", Kind::file, 1234)};

    one->hold(stdfs::path{"/dom"}, entries);

    View view = top.render({{0, 0}, {60, 10}});

    ought(read(view, 1).find("Name") != std::string::npos);
    ought(read(view, 1).find("Size") != std::string::npos);
    ought(read(view, 1).find("Modify time") != std::string::npos);
    ought(read(view, 1).find("Title") == std::string::npos);

    one->hold(stdfs::path{"/dom"}, entries, std::vector<twa::shelf::Item>{film, show});

    view = top.render({{0, 0}, {60, 10}});

    ought(read(view, 1).find("Name") != std::string::npos);
    ought(read(view, 1).find("Title") != std::string::npos);
    ought(read(view, 1).find("Year") != std::string::npos);
    ought(read(view, 1).find("Size") == std::string::npos);
    ought(read(view, 3).starts_with("│/Heat (1995)"));
    ought(read(view, 3).find("Gorączka") != std::string::npos);
    ought(read(view, 3).find("1995") != std::string::npos);
    ought(read(view, 4).find("Show") != std::string::npos);
    ought(read(view, 4).find("2001-2004") != std::string::npos);
    ought(read(view, 5).starts_with("│notes.txt"));
    ought(read(view, 5).find("notes.txt") == read(view, 5).rfind("notes.txt"));
    same(read(view, 5), std::string{"│notes.txt                                                 │"});

    // Serial, który trwa, ma zakres otwarty — w kolumnie tak samo jak w polu karty: `2001-`.
    show.card.identity.years = {2001, std::nullopt};

    one->hold(stdfs::path{"/dom"}, entries, std::vector<twa::shelf::Item>{film, show});

    view = top.render({{0, 0}, {60, 10}});

    ought(read(view, 4).ends_with(" 2001-│"));
    ought(read(view, 3).ends_with(" 1995│"));

    show.card.identity.years = {2001, 2004};

    one->columns({"name", "size", "written"}, {"name", "genre", "runtime", "rated", "nonsense"});

    view = top.render({{0, 0}, {60, 10}});

    ought(read(view, 1).find("Genre") != std::string::npos);
    ought(read(view, 1).find("Min") != std::string::npos);
    ought(read(view, 1).find("Rated") != std::string::npos);
    ought(read(view, 1).find("Title") == std::string::npos);
    ought(read(view, 3).find("Crime, Drama") != std::string::npos);
    ought(read(view, 3).find("170") != std::string::npos);
    ought(read(view, 3).find(" R ") != std::string::npos);

    one->columns({"name", "size", "written"}, {"nonsense"});

    view = top.render({{0, 0}, {60, 10}});

    ought(read(view, 1).find("Size") != std::string::npos);
    ought(read(view, 1).find("Modify time") != std::string::npos);

    one->hold(stdfs::path{"/dom"}, entries);
    one->columns({"name", "year"}, {"nonsense"});

    view = top.render({{0, 0}, {60, 10}});

    ought(read(view, 1).find("Year") != std::string::npos);
    ought(read(view, 1).find("Size") == std::string::npos);
}

// Kreska nad wierszem stanu jest kawałkiem ramki i idzie za jej rolą; wiersz stanu ma własną.
TRIAL("Panel: kreska bierze rolę panelu, wiersz stanu twa.panel.status") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("plik", Kind::file)});

    talcite::Style still{};
    talcite::Style lit{};
    talcite::Style said{};

    still.foreground = talcite::Color{false, 10, 20, 30};
    lit.foreground = talcite::Color{false, 40, 50, 60};
    said.foreground = talcite::Color{false, 70, 80, 90};

    top.skin(talcite::ui::Skin{
        {{"twa.panel", still}, {"twa.panel.focus", lit}, {"twa.panel.status", said}}});

    View view = top.render({{0, 0}, {40, 10}});

    same(view.at({5, 7}).style.foreground.red, static_cast<std::uint8_t>(10));
    same(view.at({1, 8}).style.foreground.red, static_cast<std::uint8_t>(70));

    one->table()->focus();

    view = top.render({{0, 0}, {40, 10}});

    same(view.at({5, 7}).style.foreground.red, static_cast<std::uint8_t>(40));
    same(view.at({1, 8}).style.foreground.red, static_cast<std::uint8_t>(70));
}

namespace {

// Nazwy wpisów pod `..` — `..` stoi na czele każdego katalogu, także korzenia, więc pomijamy
// pierwszy wiersz; tam, gdzie chodzi o samo `..`, próba pyta o nie wprost.
std::vector<std::string> names(const twa::ui::Panel& one) {
    std::vector<std::string> made;

    for (std::size_t at = one.where().empty() ? 0 : 1; at < one.entries().size(); ++at)
        made.push_back(talcite::fs::to_string(one.entries()[at].where.filename()));

    return made;
}

Entry sized(const char* name, std::uintmax_t size, int day = 1) {
    return made(name, Kind::file, size, dated(2024, 1, static_cast<unsigned>(day), 12, 0));
}

}

// Równe rozszerzenia idą po nazwie — i to jest widoczne tylko wtedy, gdy wejście stoi w odwrotnej
// kolejności, bo sortowanie jest stabilne i bez tej reguły zostawiłoby je, jak były. Rozszerzenie
// porównuje się bez wielkości liter, chyba że `exact`: wtedy `.TXT` stoi przed `.txt`.
TRIAL("Panel: równe rozszerzenia idą po nazwie, a wielkość liter rozszerzenia liczy się przy exact") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("b.TXT", 1), sized("a.txt", 2), sized("c.md", 3)}, "/");

    twa::ui::Sort how;

    // Najpierw po rozmiarze, żeby równe rozszerzenia stały w kolejności innej niż po nazwie —
    // inaczej stabilne sortowanie ukryłoby brak reguły „a przy równych — nazwa".
    how.order = twa::ui::Order::size;
    one->sort(how);
    same(names(*one), (std::vector<std::string>{"b.TXT", "a.txt", "c.md"}));

    how.order = twa::ui::Order::extension;
    one->sort(how);
    same(names(*one), (std::vector<std::string>{"c.md", "a.txt", "b.TXT"}));

    how.exact = true;
    one->sort(how);
    same(names(*one), (std::vector<std::string>{"b.TXT", "c.md", "a.txt"}));
}

// Porządek jak w MC: katalogi zawsze przed plikami, klucz w obrębie stopnia, `reverse` odwraca
// sam klucz — nie podział na katalogi i pliki.
TRIAL("Panel: sorting — klucze, odwrócenie, wielkość liter, wykonywalne najpierw") {
    talcite::ui::Root top;

    Entry program = sized("run.sh", 5, 3);

    program.attributes.executable = true;

    const auto one = shown(top, {sized("b.txt", 30, 2), sized("a.md", 10, 4), program,
                                 sized("C.txt", 20, 1), made("kat", Kind::folder)},
                           "/");

    same(names(*one), (std::vector<std::string>{"kat", "a.md", "b.txt", "C.txt", "run.sh"}));

    twa::ui::Sort how;

    how.order = twa::ui::Order::extension;
    one->sort(how);
    same(names(*one), (std::vector<std::string>{"kat", "a.md", "run.sh", "b.txt", "C.txt"}));

    how.order = twa::ui::Order::size;
    one->sort(how);
    same(names(*one), (std::vector<std::string>{"kat", "run.sh", "a.md", "C.txt", "b.txt"}));

    how.order = twa::ui::Order::modified;
    one->sort(how);
    same(names(*one), (std::vector<std::string>{"kat", "C.txt", "b.txt", "run.sh", "a.md"}));

    how.reverse = true;
    one->sort(how);
    same(names(*one), (std::vector<std::string>{"kat", "a.md", "run.sh", "b.txt", "C.txt"}));

    how = twa::ui::Sort{};
    how.exact = true;
    one->sort(how);
    same(names(*one), (std::vector<std::string>{"kat", "C.txt", "a.md", "b.txt", "run.sh"}));

    how = twa::ui::Sort{};
    how.runnable = true;
    one->sort(how);
    same(names(*one), (std::vector<std::string>{"kat", "run.sh", "a.md", "b.txt", "C.txt"}));

    // Ustawiony porządek obowiązuje też dla nowej treści.
    one->hold(one->where(), {sized("z", 1), sized("y", 2)});
    same(names(*one), (std::vector<std::string>{"y", "z"}));
}

TRIAL("Panel: sorting — none zostawia kolejność z dysku, .. zostaje na czele") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("c", 1), sized("a", 2), sized("b", 3)});

    // Pierwszy to `..` — jego ścieżka to korzeń.
    same(talcite::fs::to_string(one->entries().front().where), std::string{"/"});
    same(names(*one), (std::vector<std::string>{"a", "b", "c"}));

    twa::ui::Sort how;

    how.order = twa::ui::Order::none;
    one->sort(how);

    // Przesortowanie po nazwie nie zna już kolejności z dysku — stabilne sortowanie zostawia
    // to, co było; dopiero nowa treść wchodzi w kolejności podania.
    one->hold(one->where(), {sized("c", 1), sized("a", 2), sized("b", 3)});
    same(talcite::fs::to_string(one->entries().front().where), std::string{"/"});
    same(names(*one), (std::vector<std::string>{"c", "a", "b"}));
}

TRIAL("Panel: sorting zostawia wskazanie na tym samym wpisie") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("a", 3), sized("b", 2), sized("c", 1)}, "/");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->which(3);

    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"c"});

    twa::ui::Sort how;

    how.order = twa::ui::Order::size;
    one->sort(how);

    same(names(*one), (std::vector<std::string>{"c", "b", "a"}));
    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"c"});
    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│c                                     │"});
}

// --- Ekran czyta katalog naprawdę ---------------------------------------------------------------

namespace {

stdfs::path nook() {
    const stdfs::path made = nooked("twa-przegladanie");

    stdfs::create_directories(made / "podkatalog");

    std::ofstream{made / "plik.txt"} << "abc";
    std::ofstream{made / "podkatalog" / "wewnatrz.md"} << "x";

    return made;
}

// Ciąg dalszy obietnicy wraca **na pętlę bieżącego wątku** — więc dopóki jej nie obrócimy, panel
// ma prawo się nie zmienić, choćby katalog był dawno przeczytany. Najpierw to sprawdzamy, czekając
// bez obracania; dopiero potem obracamy, aż panel się zapełni.
bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    for (int tries = 0; tries < 20; ++tries) {
        if (one.where() == until) return false;

        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }

    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty(); });
}

}

TRIAL("Ekran: visit czyta katalog w tle i wypełnia panel na pętli") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    const std::vector<Entry>& held = one.left()->entries();

    same(held.size(), std::size_t{3});
    same(talcite::fs::to_string(held[1].where.filename()), std::string{"podkatalog"});
    same(talcite::fs::to_string(held[2].where.filename()), std::string{"plik.txt"});
    same(held[2].size, std::uintmax_t{3});
}

TRIAL("Ekran: Enter w panelu wchodzi do katalogu") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    one.left()->table()->which(1);

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(enter));
    ought(turned(loop, *one.left(), where / "podkatalog"));

    same(one.left()->entries().size(), std::size_t{2});
    same(talcite::fs::to_string(one.left()->entries()[1].where.filename()),
         std::string{"wewnatrz.md"});
    same(one.left()->title(), talcite::fs::to_string((where / "podkatalog")));
}

// Dowiązanie do katalogu to katalog do wejścia, jak w MC: talcite podaje, dokąd wpis prowadzi
// (`Entry::reach`), a panel prosi o wejście także wtedy. Dowiązanie do pliku milczy jak plik.
// Dawniej panel przepuszczał tylko prawdziwe katalogi, a talcite i tak odmawiał listy.
TRIAL("Ekran: Enter na dowiązaniu do katalogu wchodzi, na dowiązaniu do pliku milczy") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    if (!symlinked(where / "skrót", where / "podkatalog", true)) return;
    if (!symlinked(where / "zakładka", where / "plik.txt")) return;

    one.visit(one.left(), where);

    ought(awaited(loop, [&one] { return one.left()->entries().size() == 5; }));

    (void)one.render({{0, 0}, {80, 24}});

    // `..`, `podkatalog`, `plik.txt`, `skrót`, `zakładka`.
    one.left()->table()->which(4);

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    (void)one.dispatch(enter);

    settled(loop);
    same(one.left()->where(), where);

    one.left()->table()->which(3);

    ought(one.dispatch(enter));
    ought(turned(loop, *one.left(), where / "skrót"));

    same(one.left()->entries().size(), std::size_t{2});
    same(talcite::fs::to_string(one.left()->entries()[1].where.filename()), std::string{"wewnatrz.md"});
}

// Pojemniki półki ważą się **po** pokazaniu pozycji: w chwili, gdy panel dostaje pozycje, żaden
// katalog nie ma jeszcze rozmiaru, a wagi dochodzą w kolejnych obrotach pętli — wszystkie, choć
// katalogów jest więcej niż szalek (`Scales::most`). Pozycja-plik ma rozmiar od razu, ze skanu.
TRIAL("Ekran: pojemniki półki ważą się po pokazaniu pozycji, wszystkie, po kilka naraz") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = stdfs::temp_directory_path() / "twa-wagi";

    std::error_code why;

    stdfs::remove_all(where, why);

    for (int at = 1; at <= 7; ++at) {
        const stdfs::path folder = where / ("Film " + std::to_string(at) + " (200" + std::to_string(at) + ")");

        stdfs::create_directories(folder / "extras", why);

        const std::string content(static_cast<std::size_t>(at), 'x');

        std::ofstream{folder / ("Film " + std::to_string(at) + ".mkv")} << content;
        std::ofstream{folder / "extras" / "poster.jpg"} << "yy";
    }

    std::ofstream{where / "Solo (2010).mkv"} << "12345";

    settings.set(
        "libraries", std::vector<std::map<std::string, std::string>>{
                         {{"root", talcite::fs::to_string(where)}, {"layout", "jellyfin"}, {"realm", "film"}}});

    // Panel w osobnym bloku: obserwuje katalog, a usuwanie katalogu spod otwartej obserwacji
    // zapętlało `remove_all` z MinGW pod Wine na zawsze.
    {
        twa::ui::Panels one{settings};

        one.visit(one.left(), where);

        ought(turned(loop, *one.left(), where));

        const std::vector<twa::shelf::Item>& items = one.left()->items();

        same(items.size(), std::size_t{8});

        for (const twa::shelf::Item& item : items)
            if (item.content != item.path) ought(!item.size);

        same(items.back().size.value_or(0), std::uintmax_t{5});

        const auto weighed = [&items] {
            for (const twa::shelf::Item& item : items)
                if (!item.size) return false;

            return true;
        };

        ought(awaited(loop, [&] { return weighed(); }));

        for (std::size_t at = 0; at < 7; ++at) same(items[at].size.value_or(0), std::uintmax_t{at + 1 + 2});
    }

    stdfs::remove_all(where, why);
}

// --- Podgląd F3 i komunikaty --------------------------------------------------------------------

TRIAL("Ekran: F3 na pliku mówi ViewEvent ze ścieżką, panele zostają, F10 dalej kończy") {
    twa::Settings settings;

    talcite::Loop loop;

    int ended = 0;

    twa::ui::Panels one{settings};

    (void)one.on<twa::ui::QuitEvent>([&ended](twa::ui::QuitEvent&) {
        ++ended;

        return true;
    });

    std::vector<stdfs::path> asked;

    (void)one.on<twa::ui::ViewEvent>([&asked](twa::ui::ViewEvent& what) {
        asked.push_back(what.where());

        return true;
    });

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    // Wiersz 2 to `plik.txt` (po `..` i `podkatalog`).
    one.left()->table()->which(2);

    talcite::ui::KeyEvent view{talcite::ui::Key{talcite::ui::Code::f3}};

    ought(one.dispatch(view));

    // Podgląd to osobny ekran: panele mówią, który plik, i zostają, jak były.
    same(asked.size(), std::size_t{1});
    same(asked[0], where / "plik.txt");
    ought(one.left()->table()->focused());

    const View made = one.render({{0, 0}, {80, 24}});

    ought(anywhere(made, "Left  File"));
    ought(read(made, 23).find("View") != std::string::npos);

    talcite::ui::KeyEvent last{talcite::ui::Key{talcite::ui::Code::f10}};

    ought(one.dispatch(last));
    same(ended, 1);
}

TRIAL("Ekran: F3 na katalogu i na .. nic nie robi") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    int asked = 0;

    (void)one.on<twa::ui::ViewEvent>([&asked](twa::ui::ViewEvent&) {
        ++asked;

        return true;
    });

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    for (const std::size_t which : {std::size_t{0}, std::size_t{1}}) {
        one.left()->table()->which(which);

        talcite::ui::KeyEvent view{talcite::ui::Key{talcite::ui::Code::f3}};

        ought(one.dispatch(view));
        ought(one.left()->table()->focused());
    }

    same(asked, 0);
}

TRIAL("Ekran: katalog, którego nie da się przeczytać, daje komunikat i zostawia panel") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    one.visit(one.left(), where / "nie-ma-takiego");

    // Komunikat wraca na pętlę tak samo jak treść: bez obrotu nic się nie dzieje.
    ought(awaited(loop, [&] { return one.modals()->current() != nullptr; }));
    same(one.left()->where(), where);

    View made = one.render({{0, 0}, {80, 24}});

    ought(anywhere(made, "Error"));
    ought(anywhere(made, "Cannot change directory to"));
    ought(anywhere(made, "OK"));

    // Esc zamyka komunikat, ognisko wraca do panelu.
    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);
    ought(one.left()->table()->focused());

    made = one.render({{0, 0}, {80, 24}});

    ought(!anywhere(made, "Error"));
}

TRIAL("Ekran: Rescan z menu i Ctrl+R czytają czynny panel na nowo") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    std::ofstream{where / "nowy.txt"} << "x";

    // Ctrl+R: panel czyta katalog jeszcze raz i widzi nowy plik.
    talcite::ui::KeyEvent again{talcite::ui::Key{U'r', talcite::ui::Mods{.ctrl = true}}};

    ought(one.dispatch(again));

    (void)awaited(loop, [&] { return one.left()->entries().size() == 4; });

    same(one.left()->entries().size(), std::size_t{4});

    // Z menu `Left`: ostatnia pozycja to `Rescan`.
    std::ofstream{where / "drugi.txt"} << "y";

    const auto& menu = *one.menubar()->menus().front();

    auto* rescan = dynamic_cast<talcite::ui::MenuItem*>(menu.children()[menu.children().many() - 1].get());

    ought(rescan != nullptr);

    rescan->pick();

    (void)awaited(loop, [&] { return one.left()->entries().size() == 5; });

    same(one.left()->entries().size(), std::size_t{5});
}

// Okno `Sort order`: z menu `Left`, OK ustawia oba panele i ustawienia, Esc niczego nie rusza.
TRIAL("Ekran: Sort order z menu ustawia porządek obu paneli i zapisuje go") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    const auto& menu = *one.menubar()->menus().front();

    auto* sort = dynamic_cast<talcite::ui::MenuItem*>(menu.children()[7].get());

    ought(sort != nullptr);
    same(sort->text(), std::string{"Sort order..."});

    sort->pick();

    ought(one.modals()->current() != nullptr);

    // OK jest podstawowy (klamra ze strzałkami), Cancel zwykły — jak w MC.
    const View shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Sort order"));
    ought(anywhere(shown, "[< OK >]"));
    ought(anywhere(shown, "[ Cancel ]"));

    // Esc: nic się nie zmienia.
    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);
    ought(one.left()->sort().order == twa::ui::Order::name);

    // Cancel literą: też zamyka i też niczego nie rusza — po przełączeniu „Reverse".
    sort->pick();

    talcite::ui::KeyEvent flipped{talcite::ui::Key{U'R'}};

    ought(one.dispatch(flipped));

    talcite::ui::KeyEvent cancel{talcite::ui::Key{U'C'}};

    ought(one.dispatch(cancel));
    ought(one.modals()->current() == nullptr);
    ought(!one.left()->sort().reverse);

    // Jeszcze raz: litera `R` przełącza „Reverse", `O` naciska OK.
    sort->pick();

    talcite::ui::KeyEvent reverse{talcite::ui::Key{U'R'}};

    ought(one.dispatch(reverse));

    talcite::ui::KeyEvent ok{talcite::ui::Key{U'O'}};

    ought(one.dispatch(ok));
    ought(one.modals()->current() == nullptr);
    ought(one.left()->sort().reverse);
    ought(one.right()->sort().reverse);
    ought(settings.get<bool>("panel", "reverse"));
    ought(settings.changed("panel", "reverse"));

    // Zapis idzie w puli, więc plik dochodzi po kilku obrotach pętli.
    ought(awaited(loop, [&settings] {
        std::ifstream input{settings.where(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        return text.find("\"reverse\"") != std::string::npos;
    }));

    std::error_code gone;

    stdfs::remove(settings.where(), gone);
}

TRIAL("Panel: filter — wzorce powłoki, tylko pliki, wielkość liter, wskazanie zostaje") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("Notes.TXT", 1), sized("a.txt", 2), sized("b.md", 3),
                                 sized("łódź.txt", 4), made("kat", Kind::folder)},
                           "/");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->which(3);
    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"b.md"});

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one->filter(how);

    // Katalog przechodzi, bo filtr jest na same pliki; wielkość liter bez znaczenia.
    same(names(*one), (std::vector<std::string>{"kat", "a.txt", "Notes.TXT", "łódź.txt"}));
    same(one->filter().pattern, std::string{"*.txt"});

    // Wpis pod wskazaniem odpadł — wskazanie na pierwszym, czyli na `..`.
    ought(one->current()->where.empty());

    how.exact = true;
    one->filter(how);
    same(names(*one), (std::vector<std::string>{"kat", "a.txt", "łódź.txt"}));

    how.only = false;
    one->filter(how);
    same(names(*one), (std::vector<std::string>{"a.txt", "łódź.txt"}));

    // `?` zjada cały znak, także wielobajtowy; `[…]` jeden z podanych, `[!…]` spoza.
    how = twa::ui::Filter{};
    how.pattern = "????.txt";
    one->filter(how);
    same(names(*one), (std::vector<std::string>{"kat", "łódź.txt"}));

    how.pattern = "[ab].*";
    one->filter(how);
    same(names(*one), (std::vector<std::string>{"kat", "a.txt", "b.md"}));

    how.pattern = "[!ab]*";
    one->filter(how);
    same(names(*one), (std::vector<std::string>{"kat", "Notes.TXT", "łódź.txt"}));

    how.pattern = "*o*e*";
    one->filter(how);
    same(names(*one), (std::vector<std::string>{"kat", "Notes.TXT"}));

    // Pusty wzorzec zdejmuje filtr — wraca całość, bez czytania dysku.
    one->table()->which(2);
    one->filter(twa::ui::Filter{});
    same(one->entries().size(), std::size_t{6});
    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"Notes.TXT"});

    // Filtr obowiązuje też dla nowej treści.
    how.pattern = "*.md";
    one->filter(how);
    one->hold(one->where(), {sized("x.md", 1), sized("y.txt", 2)});
    same(names(*one), (std::vector<std::string>{"x.md"}));
}

// Okno `Filter`: z menu, Enter w polu przyjmuje, filtr jest na czynny panel i nie idzie do ustawień.
TRIAL("Ekran: Filter z menu przesiewa czynny panel") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    const auto& menu = *one.menubar()->menus().front();

    auto* filter = dynamic_cast<talcite::ui::MenuItem*>(menu.children()[8].get());

    ought(filter != nullptr);
    same(filter->text(), std::string{"Filter..."});

    // Zmieniony filtr idzie do stanu paneli (U6): ekran ogłasza zapis tak, jak po wejściu.
    int placed = 0;

    (void)one.on<twa::ui::PlacedEvent>([&placed](twa::ui::PlacedEvent&) {
        ++placed;

        return false;
    });

    filter->pick();

    ought(one.modals()->current() != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Files only"));

    for (const char letter : std::string{"*.md"}) {
        talcite::ui::KeyEvent typed{talcite::ui::Key{static_cast<char32_t>(letter)}};

        ought(one.dispatch(typed));
    }

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(enter));
    ought(one.modals()->current() == nullptr);

    same(one.left()->filter().pattern, std::string{"*.md"});
    same(placed, 1);
    same(one.left()->entries().size(), std::size_t{2});
    same(talcite::fs::to_string(one.left()->entries()[1].where.filename()), std::string{"podkatalog"});
    ought(one.right()->filter().pattern.empty());
    ought(!settings.changed("panel", "sort"));

    // Przełącznik „tylko pliki" idzie z okna do panelu: Tab na niego, spacja, dwa Taby do OK, Enter.
    filter->pick();

    talcite::ui::KeyEvent tab{talcite::ui::Key{talcite::ui::Code::tab}};
    talcite::ui::KeyEvent space{talcite::ui::Key{U' '}};

    ought(one.dispatch(tab));
    ought(one.dispatch(space));
    ought(one.dispatch(tab));
    ought(one.dispatch(tab));
    ought(one.dispatch(enter));
    ought(one.modals()->current() == nullptr);

    ought(!one.left()->filter().only);
    same(one.left()->filter().pattern, std::string{"*.md"});
}

// --- F5–F8 -------------------------------------------------------------------------------------

namespace {

// Pierwsze pole pod węzłem — pole celu w oknie F5 i F6.
talcite::ui::Field* fielded(talcite::ui::Node& under) {
    if (auto* one = dynamic_cast<talcite::ui::Field*>(&under)) return one;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Field* found = fielded(*under.children()[at])) return found;

    return nullptr;
}

// Pytanie o nadpisanie przychodzi po obrocie pętli: czy cel jest, mówi pula, a nie wątek pętli.
bool clashed(talcite::Loop& loop, twa::ui::Panels& one) {
    return awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "Overwrite this file?"); });
}

std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    std::ostringstream held;

    held << input.rdbuf();

    return held.str();
}

bool listed(const twa::ui::Panel& one, const char* name) {
    for (const Entry& each : one.entries())
        if (each.where.filename() == name) return true;

    return false;
}

}

// Nowe odwiedziny panelu anulują poprzednie, a przerwanie nie jest awarią: pierwsze szło do katalogu,
// którego nie ma, i gdyby dobiegło, stanęłoby okno błędu. Panel stoi tam, dokąd poszedł ostatnio.
TRIAL("Ekran: nowe odwiedziny anulują poprzednie bez okna błędu") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where / "nie ma takiego");
    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    settled(loop, 30);

    ought(one.modals()->current() == nullptr);
    same(one.left()->where(), where);
}

TRIAL("Ekran: F7 tworzy katalog i panel go widzi") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    pressed(one, talcite::ui::Code::f7);

    ought(one.modals()->current() != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Enter directory name:"));

    typed(one, "nowy");
    pressed(one, talcite::ui::Code::enter);

    ought(one.modals()->current() == nullptr);
    ought(awaited(loop, [&one] { return listed(*one.left(), "nowy"); }));
    ought(stdfs::is_directory(where / "nowy"));

    // Pusta nazwa nic nie robi — ani katalogu, ani okna błędu po obrocie pętli; Esc też.
    pressed(one, talcite::ui::Code::f7);
    pressed(one, talcite::ui::Code::enter);
    ought(one.modals()->current() == nullptr);

    settled(loop);

    ought(one.modals()->current() == nullptr);

    pressed(one, talcite::ui::Code::f7);
    typed(one, "drugi");
    pressed(one, talcite::ui::Code::escape);
    ought(one.modals()->current() == nullptr);
    ought(!stdfs::exists(where / "drugi"));
}

TRIAL("Ekran: F8 pyta i usuwa, No i Esc zostawiają, na .. nic") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    // Na `..` F8 nic nie robi.
    pressed(one, talcite::ui::Code::f8);
    ought(one.modals()->current() == nullptr);

    // Wiersz 2: `plik.txt`. Pytanie z nazwą, `No` zostawia.
    one.left()->table()->which(2);
    pressed(one, talcite::ui::Code::f8);
    ought(one.modals()->current() != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Delete file"));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "\"plik.txt\"?"));

    // Usuwanie idzie przez pulę, więc „zostawia" sprawdzamy po obrotach pętli, a nie od razu.
    pressed(one, U'N');
    ought(one.modals()->current() == nullptr);
    settled(loop);
    ought(stdfs::exists(where / "plik.txt"));

    pressed(one, talcite::ui::Code::f8);
    pressed(one, talcite::ui::Code::escape);
    ought(one.modals()->current() == nullptr);
    settled(loop);
    ought(stdfs::exists(where / "plik.txt"));

    // `Yes` usuwa; panel czyta się na nowo.
    pressed(one, talcite::ui::Code::f8);
    pressed(one, U'Y');
    ought(one.modals()->current() == nullptr);
    ought(awaited(loop, [&one] { return !listed(*one.left(), "plik.txt"); }));
    ought(!stdfs::exists(where / "plik.txt"));

    // Katalog: inne pytanie, ten sam skutek.
    one.left()->table()->which(1);
    pressed(one, talcite::ui::Code::f8);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Delete directory"));
    pressed(one, U'Y');
    ought(awaited(loop, [&one] { return !listed(*one.left(), "podkatalog"); }));
    ought(!stdfs::exists(where / "podkatalog"));
}

// Rodzaj w pytaniu idzie z samego wpisu, także zaznaczonego. Przedtem brany był z wpisu pod
// wskazaniem i tylko bez zaznaczenia — jeden zaznaczony katalog dawał `Delete file`.
TRIAL("Ekran: jeden zaznaczony katalog to katalog w pytaniu F8, F5 i F6") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    // Wiersze: `..`, `podkatalog`, `plik.txt`. Zaznaczony katalog, wskazanie na pliku.
    one.left()->table()->chosen().add(1);
    one.left()->table()->which(2);

    pressed(one, talcite::ui::Code::f8);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Delete directory"));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "\"podkatalog\"?"));
    pressed(one, talcite::ui::Code::escape);
    ought(one.modals()->current() == nullptr);

    pressed(one, talcite::ui::Code::f5);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Copy directory \"podkatalog\" to:"));
    pressed(one, talcite::ui::Code::escape);

    pressed(one, talcite::ui::Code::f6);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Move directory \"podkatalog\" to:"));
    pressed(one, talcite::ui::Code::escape);

    ought(one.modals()->current() == nullptr);
    ought(stdfs::exists(where / "podkatalog"));
}

TRIAL("Ekran: F5 kopiuje do katalogu drugiego panelu, F6 przenosi, istniejący cel daje komunikat") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "cel", why);

    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    ought(turned(loop, *one.left(), where));
    ought(awaited(loop, [&one, where] { return one.right()->where() == where / "cel"; }));

    (void)one.render({{0, 0}, {80, 24}});

    // Lewy: `..`, `cel`, `podkatalog`, `plik.txt`.
    one.left()->table()->which(3);
    same(talcite::fs::to_string(one.left()->current()->where.filename()), std::string{"plik.txt"});

    pressed(one, talcite::ui::Code::f5);
    ought(one.modals()->current() != nullptr);

    const View asked = one.render({{0, 0}, {80, 24}});

    ought(anywhere(asked, "Copy file \"plik.txt\" to:"));

    // Cel sprawdzamy w polu, nie na ekranie: długa ścieżka katalogu tymczasowego na Windows
    // (`C:\Users\…\AppData\Local\Temp\…`) nie mieści się w polu i przewija się poza widok.
    const talcite::ui::Field* aim = fielded(*one.modals()->current());

    ought(aim != nullptr);
    same(aim->text(), talcite::fs::to_string(where / "cel"));

    pressed(one, talcite::ui::Code::enter);
    ought(one.modals()->current() == nullptr);
    ought(awaited(loop, [&one] { return listed(*one.right(), "plik.txt"); }));
    ought(stdfs::exists(where / "cel" / "plik.txt"));
    ought(stdfs::exists(where / "plik.txt"));

    // Drugi raz: cel już jest — pytanie o nadpisanie zamiast komunikatu, bo istnienie sprawdzamy
    // przed ruszeniem. Sprawdza pula, więc pytanie staje po obrocie pętli. Esc niczego nie rusza.
    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);
    ought(clashed(loop, one));
    pressed(one, talcite::ui::Code::escape);

    // Przeniesienie pyta o istniejący cel tak samo jak kopia — tylko usuwanie celu nie ma.
    one.left()->table()->which(3);
    pressed(one, talcite::ui::Code::f6);
    pressed(one, talcite::ui::Code::enter);
    ought(clashed(loop, one));
    pressed(one, talcite::ui::Code::escape);
    ought(stdfs::exists(where / "plik.txt"));

    // F6: przeniesienie znika ze źródła i pojawia się w celu; oba panele czytają się na nowo.
    one.left()->table()->which(2);
    same(talcite::fs::to_string(one.left()->current()->where.filename()), std::string{"podkatalog"});

    pressed(one, talcite::ui::Code::f6);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Move directory \"podkatalog\" to:"));
    pressed(one, talcite::ui::Code::enter);
    ought(awaited(loop, [&one] {
        return listed(*one.right(), "podkatalog") && !listed(*one.left(), "podkatalog");
    }));
    ought(stdfs::exists(where / "cel" / "podkatalog" / "wewnatrz.md"));
    ought(!stdfs::exists(where / "podkatalog"));
}

// --- Zaznaczanie -------------------------------------------------------------------------------

// Na czym idzie czynność, wie panel: zaznaczone, a bez zaznaczenia wpis pod wskazaniem — nigdy
// `..`. Ekran odtwarzał to wcześniej po ścieżce.
TRIAL("Panel: targets — zaznaczone, a bez nich bieżący, nigdy ..") {
    talcite::ui::Root top;

    const auto one = shown(top, {made("a.txt", Kind::file), made("b.txt", Kind::file), made("kat", Kind::folder)});

    (void)top.render({{0, 0}, {40, 10}});

    // Wiersze: `..`, `kat`, `a.txt`, `b.txt`. Na `..` nie ma czego ruszać.
    one->table()->which(0);
    ought(one->targets().empty());

    one->table()->which(2);
    same(one->targets().size(), std::size_t{1});
    same(talcite::fs::to_string(one->targets().front()->where.filename()), std::string{"a.txt"});

    // Zaznaczone wygrywają z bieżącym; `..` zaznaczone wprost w tabeli się nie liczy.
    one->table()->chosen().add(0);
    one->table()->chosen().add(1);
    one->table()->chosen().add(3);

    const std::vector<const Entry*> marked = one->targets();

    same(marked.size(), std::size_t{2});
    same(talcite::fs::to_string(marked[0]->where.filename()), std::string{"kat"});
    same(talcite::fs::to_string(marked[1]->where.filename()), std::string{"b.txt"});

    // W korzeniu `..` też jest (prowadzi na „Ten komputer") i też nie jest celem; wpis pod nim jest.
    talcite::ui::Root other;

    const auto root = shown(other, {made("a.txt", Kind::file)}, "/");

    (void)other.render({{0, 0}, {40, 10}});

    root->table()->which(0);
    same(root->targets().size(), std::size_t{0});

    root->table()->which(1);
    same(root->targets().size(), std::size_t{1});
}

TRIAL("Panel: Insert przełącza zaznaczenie i schodzi, .. się nie zaznacza, stopka liczy") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("a.txt", 100), sized("b.txt", 2000), made("kat", Kind::folder)});

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();

    ought(one->marked().empty());
    same(one->footer(), std::string{""});

    // Na `..`: nic się nie zaznacza — także w tabeli, która malowałaby je jako zaznaczone —
    // ale wskazanie schodzi.
    talcite::ui::KeyEvent first{talcite::ui::Key{talcite::ui::Code::insert}};

    ought(top.dispatch(first));
    ought(one->marked().empty());
    ought(!one->table()->chosen().contains(0));
    same(*one->table()->which(), std::size_t{1});

    // Zaznaczone z zewnątrz, wprost w tabeli, `..` i tak nie liczy się jako zaznaczone.
    one->table()->chosen().add(0);

    ought(one->marked().empty());

    one->table()->chosen().remove(0);

    // Odwrócenie też omija `..` — w tabeli, nie tylko w `marked()`, bo tabela malowałaby je
    // jako zaznaczone. Dwa odwrócenia wracają do stanu sprzed.
    one->invert();

    ought(!one->table()->chosen().contains(0));
    same(one->marked().size(), std::size_t{3});

    one->invert();

    ought(one->marked().empty());

    // Wiersze: `..`, `kat`, `a.txt`, `b.txt`.
    talcite::ui::KeyEvent second{talcite::ui::Key{talcite::ui::Code::insert}};
    talcite::ui::KeyEvent third{talcite::ui::Key{talcite::ui::Code::insert}};

    ought(top.dispatch(second));
    ought(top.dispatch(third));

    same(one->marked().size(), std::size_t{2});
    same(talcite::fs::to_string(one->marked()[0]->where.filename()), std::string{"kat"});
    same(talcite::fs::to_string(one->marked()[1]->where.filename()), std::string{"a.txt"});
    same(one->footer(), std::string{"100 in 2 files"});

    // Jeszcze raz na tym samym — odznacza.
    one->table()->which(2);

    talcite::ui::KeyEvent again{talcite::ui::Key{talcite::ui::Code::insert}};

    ought(top.dispatch(again));
    same(one->marked().size(), std::size_t{1});
    same(one->footer(), std::string{"0 in 1 file"});

    // Duże liczby z odstępami tysięcy.
    one->table()->which(3);

    talcite::ui::KeyEvent big{talcite::ui::Key{talcite::ui::Code::insert}};

    ought(top.dispatch(big));
    same(one->footer(), std::string{"2,000 in 2 files"});

    // Rysuje się w dolnej krawędzi.
    ought(read(top.render({{0, 0}, {40, 10}}), 9).find("2,000 in 2 files") != std::string::npos);
}

TRIAL("Panel: mark po wzorcu, invert, zaznaczenie przeżywa sortowanie i odświeżenie po nazwach") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("a.txt", 1), sized("b.md", 2), sized("c.txt", 3),
                                 made("kat", Kind::folder)},
                           "/");

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one->mark(how, true);

    same(one->marked().size(), std::size_t{2});
    same(talcite::fs::to_string(one->marked()[0]->where.filename()), std::string{"a.txt"});

    // `only` omija katalogi przy zaznaczaniu — inaczej niż filtr, który je przepuszcza.
    how.pattern = "*";
    one->mark(how, true);
    same(one->marked().size(), std::size_t{3});

    how.only = false;
    one->mark(how, true);
    same(one->marked().size(), std::size_t{4});

    how.pattern = "*.md";
    one->mark(how, false);
    same(one->marked().size(), std::size_t{3});

    one->invert();
    same(one->marked().size(), std::size_t{1});
    same(talcite::fs::to_string(one->marked()[0]->where.filename()), std::string{"b.md"});


    // Sortowanie przestawia wiersze — zaznaczenie idzie za nazwą.
    twa::ui::Sort order;

    order.reverse = true;
    one->sort(order);
    same(one->marked().size(), std::size_t{1});
    same(talcite::fs::to_string(one->marked()[0]->where.filename()), std::string{"b.md"});

    // Nowa treść z tą samą nazwą — zaznaczona; bez niej — nic.
    one->hold(one->where(), {sized("b.md", 9), sized("z", 1)});
    same(one->marked().size(), std::size_t{1});
    same(talcite::fs::to_string(one->marked()[0]->where.filename()), std::string{"b.md"});

    one->hold(one->where(), {sized("z", 1)});
    ought(one->marked().empty());
    same(one->footer(), std::string{""});
}

TRIAL("Ekran: * odwraca, + zaznacza po wzorcu, F8 usuwa zaznaczone z pytaniem o liczbę") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    std::ofstream{where / "drugi.txt"} << "yy";

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    // `*`: wszystko poza `..` — katalog i dwa pliki.
    pressed(one, U'*');
    same(one.left()->marked().size(), std::size_t{3});

    pressed(one, U'*');
    ought(one.left()->marked().empty());

    // `+` z wzorcem `*.txt`.
    pressed(one, U'+');
    ought(one.modals()->current() != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Select"));

    // Pole zaczyna od `*`; dopisujemy `.txt`.
    typed(one, ".txt");
    pressed(one, talcite::ui::Code::enter);
    ought(one.modals()->current() == nullptr);
    same(one.left()->marked().size(), std::size_t{2});

    // F8: `Delete 2 files?`, `Yes` usuwa oba.
    pressed(one, talcite::ui::Code::f8);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Delete 2 files?"));
    pressed(one, U'Y');
    ought(awaited(loop, [&one] {
        return !listed(*one.left(), "plik.txt") && !listed(*one.left(), "drugi.txt");
    }));
    ought(stdfs::exists(where / "podkatalog"));
    ought(one.left()->marked().empty());
}

TRIAL("Ekran: F5 kopiuje zaznaczone do katalogu drugiego panelu") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "cel", why);
    std::ofstream{where / "drugi.txt"} << "yy";

    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    ought(turned(loop, *one.left(), where));
    ought(awaited(loop, [&one, where] { return one.right()->where() == where / "cel"; }));

    (void)one.render({{0, 0}, {80, 24}});

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);
    same(one.left()->marked().size(), std::size_t{2});

    pressed(one, talcite::ui::Code::f5);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Copy 2 files to:"));
    pressed(one, talcite::ui::Code::enter);

    ought(awaited(loop, [&one] {
        return listed(*one.right(), "plik.txt") && listed(*one.right(), "drugi.txt");
    }));
    ought(stdfs::exists(where / "plik.txt"));
    ought(stdfs::exists(where / "cel" / "drugi.txt"));
}

// Kolejka odznacza **swój** panel, nie czynny: kopiowanie trwa, a człowiek ma prawo przejść
// w tym czasie Tabem na drugi. Odznaczało wtedy tamten, a zaznaczenie źródła zostawało — i
// odwrotnie, zaznaczenie w celu, którego nikt nie kopiował, znikało.
TRIAL("Ekran: kolejka odznacza panel, z którego ruszyła, choć czynny jest już inny") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "cel", why);
    std::ofstream{where / "drugi.txt"} << "yy";
    std::ofstream{where / "cel" / "swoj.txt"} << "zz";

    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    ought(turned(loop, *one.left(), where));
    ought(awaited(loop, [&one, where] {
        return one.right()->where() == where / "cel" && listed(*one.right(), "swoj.txt");
    }));

    (void)one.render({{0, 0}, {80, 24}});

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);
    one.right()->mark(how, true);
    same(one.left()->marked().size(), std::size_t{2});
    same(one.right()->marked().size(), std::size_t{1});

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    // Zanim kolejka skończy, ognisko przechodzi na prawy panel.
    one.right()->table()->focus();
    same(one.active(), one.right());

    ought(awaited(loop, [&one] {
        return listed(*one.right(), "plik.txt") && listed(*one.right(), "drugi.txt") &&
               one.left()->marked().empty();
    }));

    // Prawy panel czytał się na nowo jako cel, więc jego zaznaczenie i tak schodzi z odczytem —
    // pytamy więc o lewy: to on ma być odznaczony, choć czynny jest prawy.
    ought(one.left()->marked().empty());
}

// --- Kolejka: nadpisanie i błędy ---------------------------------------------------------------

namespace {

// Katalog z dwoma plikami i podkatalogiem `cel`, w którym stoją pliki o tych samych nazwach.
stdfs::path twinned() {
    const stdfs::path made = stdfs::temp_directory_path() / "twa-kolejka";

    std::error_code why;

    stdfs::remove_all(made, why);
    stdfs::create_directories(made / "cel", why);

    std::ofstream{made / "a.txt"} << "nowy a";
    std::ofstream{made / "b.txt"} << "nowy b";
    std::ofstream{made / "cel" / "a.txt"} << "stary a";
    std::ofstream{made / "cel" / "b.txt"} << "stary b";

    return made;
}

// Ekran z lewym panelem w `where` i prawym w `where/cel`, oba wczytane.
void twain(talcite::Loop& loop, twa::ui::Panels& one, const stdfs::path& where) {
    one.visit(one.left(), where);
    one.visit(one.right(), where / "cel");

    ought(turned(loop, *one.left(), where));
    ought(awaited(loop, [&one, where] { return one.right()->where() == where / "cel"; }));

    (void)one.render({{0, 0}, {80, 24}});
}

}

TRIAL("Ekran: nadpisanie — No pomija, Yes nadpisuje jeden, reszta pyta osobno") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    // Pierwszy: pytanie z oboma rozmiarami i nazwą.
    ought(clashed(loop, one));

    View asked = one.render({{0, 0}, {80, 24}});

    ought(anywhere(asked, "Overwrite this file?"));
    ought(anywhere(asked, "New: a.txt"));
    ought(anywhere(asked, "Existing: a.txt"));

    // Rozmiary z wpisów, które przyniosła pula: sześć bajtów nowego, siedem starego.
    ought(anywhere(asked, "New: a.txt 6"));
    ought(anywhere(asked, "Existing: a.txt 7"));

    pressed(one, U'N');

    // Drugi pyta osobno — „nie" dotyczyło jednego pliku.
    ought(awaited(loop, [&one] {
        return one.modals()->current() != nullptr &&
               anywhere(one.render({{0, 0}, {80, 24}}), "New: b.txt");
    }));

    pressed(one, U'Y');

    ought(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
    ought(awaited(loop, [where] { return inside(where / "cel" / "b.txt") == "nowy b"; }));

    same(inside(where / "cel" / "a.txt"), std::string{"stary a"});

    // Plik na dysku jest gotowy, zanim pętla obróci ciąg dalszy, który kończy kolejkę i zdejmuje
    // zaznaczenie — pytanie bez czekania trafiało w tę szczelinę raz na kilkadziesiąt biegów.
    ought(awaited(loop, [&one] { return one.left()->marked().empty(); }));
}

#ifndef _WIN32
// Cel F5 będący dowiązaniem do katalogu to katalog — jak dawne `is_directory`, które szło za
// dowiązaniem. Pula mówi `link`, więc pytamy dalej o to, na co wskazuje.
TRIAL("Ekran: cel F5 będący dowiązaniem do katalogu kopiuje do środka") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    std::error_code why;

    stdfs::create_directory(where / "gdzie", why);
    stdfs::create_directory_symlink(where / "gdzie", where / "cel" / "skrot", why);

    ought(!why);

    twain(loop, one, where);

    // Wiersze: `..`, `cel`, `gdzie`, `a.txt`, `b.txt`.
    one.left()->table()->which(3);
    same(talcite::fs::to_string(one.left()->current()->where.filename()), std::string{"a.txt"});

    pressed(one, talcite::ui::Code::f5);

    talcite::ui::Field* field = fielded(*one.modals()->current());

    ought(field != nullptr);

    field->text(talcite::fs::to_string(where / "cel" / "skrot"));

    pressed(one, talcite::ui::Code::enter);

    ought(awaited(loop, [where] { return inside(where / "gdzie" / "a.txt") == "nowy a"; }));
    ought(stdfs::is_symlink(where / "cel" / "skrot"));
}
#endif

TRIAL("Ekran: All nadpisuje resztę bez pytania, None pomija resztę") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    ought(clashed(loop, one));

    pressed(one, U'l');

    ought(awaited(loop, [where] {
        return inside(where / "cel" / "a.txt") == "nowy a" &&
               inside(where / "cel" / "b.txt") == "nowy b";
    }));

    ought(one.modals()->current() == nullptr);

    // Teraz na odwrót: `None` nie pyta więcej i nie rusza niczego.
    std::ofstream{where / "a.txt"} << "jeszcze nowszy";
    std::ofstream{where / "b.txt"} << "jeszcze nowszy";

    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);
    ought(clashed(loop, one));
    pressed(one, U'e');

    ought(awaited(loop, [&one] { return one.left()->marked().empty(); }));

    same(inside(where / "cel" / "a.txt"), std::string{"nowy a"});
    same(inside(where / "cel" / "b.txt"), std::string{"nowy b"});
    ought(one.modals()->current() == nullptr);
}

TRIAL("Ekran: błąd w połowie pyta, Ignore all dokańcza bez pytań") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);

    // Katalog, którego nie ma — kopiowanie musi paść na obu plikach.
    for (const char letter : talcite::fs::to_string((where / "nie-ma" / "takiego"))) {
        talcite::ui::KeyEvent typed{talcite::ui::Key{static_cast<char32_t>(letter)}};

        (void)one.dispatch(typed);
    }

    pressed(one, talcite::ui::Code::enter);

    ought(awaited(loop, [&one] {
        return one.modals()->current() != nullptr &&
               anywhere(one.render({{0, 0}, {80, 24}}), "Cannot copy");
    }));

    // `Ignore all` — drugi plik też padnie, ale bez pytania.
    pressed(one, U'g');

    ought(awaited(loop, [&one] { return one.left()->marked().empty(); }));
    ought(one.modals()->current() == nullptr);
}

// „Yes" dotyczy jednego pliku: następny kolidujący znów pyta.
TRIAL("Ekran: Yes nadpisuje tylko jeden, następny znów pyta") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    ought(clashed(loop, one));

    pressed(one, U'Y');

    ought(awaited(loop, [&one] {
        return one.modals()->current() != nullptr && anywhere(one.render({{0, 0}, {80, 24}}), "New: b.txt");
    }));

    pressed(one, U'N');

    ought(awaited(loop, [&one] { return one.left()->marked().empty(); }));

    same(inside(where / "cel" / "a.txt"), std::string{"nowy a"});
    same(inside(where / "cel" / "b.txt"), std::string{"stary b"});
}

// Cel czyta się na nowo po każdym pliku, nie dopiero na końcu kolejki — widać, jak przybywa, także
// wtedy, gdy kolejka stoi na pytaniu o następny.
TRIAL("Ekran: kolejka odświeża katalog celu po każdym pliku") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    std::error_code why;

    stdfs::remove(where / "cel" / "a.txt", why);

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    // `a.txt` przeszło bez pytania, `b.txt` czeka na odpowiedź — a prawy panel już widzi `a.txt`.
    ought(clashed(loop, one));
    ought(awaited(loop, [&one] { return listed(*one.right(), "a.txt"); }));

    pressed(one, U'A');

    ought(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
}

// `Retry` powtarza ten sam plik — gdy przyczyna zniknęła, plik przechodzi.
TRIAL("Ekran: Retry po błędzie powtarza ten sam plik") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    // Wiersze: `..`, `cel`, `a.txt`, `b.txt`.
    one.left()->table()->which(2);

    pressed(one, talcite::ui::Code::f5);

    talcite::ui::Field* field = fielded(*one.modals()->current());

    ought(field != nullptr);

    field->text(talcite::fs::to_string(where / "brak" / "a.txt"));

    pressed(one, talcite::ui::Code::enter);

    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "Cannot copy"); }));

    std::error_code why;

    stdfs::create_directory(where / "brak", why);

    pressed(one, U'R');

    ought(awaited(loop, [where] { return inside(where / "brak" / "a.txt") == "nowy a"; }));
    ought(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
}

// Wiele plików to zawsze „do katalogu" — także gdy celu jeszcze nie ma. Nie zlewają się w jeden plik
// o nazwie celu; kopiowanie pada i mówi dlaczego.
TRIAL("Ekran: wiele plików na cel, którego nie ma, nie zlewa się w jeden plik") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    twa::ui::Filter how;

    how.pattern = "*.txt";
    one.left()->mark(how, true);

    pressed(one, talcite::ui::Code::f5);

    talcite::ui::Field* field = fielded(*one.modals()->current());

    ought(field != nullptr);

    field->text(talcite::fs::to_string(where / "nowe"));

    pressed(one, talcite::ui::Code::enter);

    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "Cannot copy"); }));

    pressed(one, U'A');

    ought(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
    ought(!stdfs::exists(where / "nowe"));
}

// Kopiowanie pliku na samego siebie kasowało go — talcite odmawia od tej zmiany, a ekran nie
// pyta o zastąpienie pliku nim samym, tylko od razu pokazuje, co jest nie tak.
TRIAL("Ekran: kopiowanie na samego siebie nie pyta i nie kasuje pliku") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = twinned();

    twain(loop, one, where);

    // Oba panele w tym samym katalogu — cel wypada na źródle.
    one.visit(one.right(), where);

    ought(awaited(loop, [&one, where] { return one.right()->where() == where; }));

    // Wiersze: `..`, `/cel`, `a.txt`, `b.txt`.
    one.left()->table()->which(2);
    same(talcite::fs::to_string(one.left()->current()->where.filename()), std::string{"a.txt"});

    pressed(one, talcite::ui::Code::f5);
    pressed(one, talcite::ui::Code::enter);

    // Bez pytania o zastąpienie — od razu wiadomo, że tak się nie da.
    ought(!anywhere(one.render({{0, 0}, {80, 24}}), "Overwrite this file?"));
    ought(awaited(loop, [&one] {
        return one.modals()->current() != nullptr &&
               anywhere(one.render({{0, 0}, {80, 24}}), "onto itself");
    }));

    pressed(one, U'A');

    same(inside(where / "a.txt"), std::string{"nowy a"});
}

// --- Ukryte, szukanie, ślad --------------------------------------------------------------------

namespace {

Entry secret(const char* name) {
    Entry one = sized(name, 1);

    one.attributes.hidden = true;

    return one;
}

}

TRIAL("Panel: ukryte pliki przechodzą dopiero na życzenie, bez czytania dysku") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("widok.txt", 1), secret(".skryty"), secret(".drugi"),
                                 made("kat", Kind::folder)},
                           "/");

    same(names(*one), (std::vector<std::string>{"kat", "widok.txt"}));

    one->hidden(true);
    same(names(*one), (std::vector<std::string>{"kat", ".drugi", ".skryty", "widok.txt"}));

    // Wskazanie zostaje na tym samym wpisie, choć numer wiersza się zmienił: `widok.txt` stał
    // za `..` i katalogiem, a teraz stoi jeszcze za dwoma ukrytymi.
    one->table()->which(4);
    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"widok.txt"});

    one->hidden(false);
    same(names(*one), (std::vector<std::string>{"kat", "widok.txt"}));
    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"widok.txt"});

    // Ukryte wracają razem z filtrem — jedno sito, dwa pytania.
    twa::ui::Filter how;

    how.pattern = "*.txt";
    one->filter(how);
    one->hidden(true);

    same(names(*one), (std::vector<std::string>{"kat", "widok.txt"}));
}

TRIAL("Panel: szukanie skacze na wpis, Backspace skraca, Esc i ruch kończą") {
    talcite::ui::Root top;

    // Wskazanie stoi na `..`, a `_notes.txt` pierwsze pod nim, więc skok na `Abecadło.txt` jest
    // naprawdę skokiem — mutant szukający z wielkością liter zostawiał wskazanie na pierwszym wierszu
    // i tego nie było widać, dopóki pierwszym wierszem był sam cel.
    const auto one = shown(top, {sized("Abecadło.txt", 1), sized("brzask.md", 2),
                                 sized("brzoza.txt", 3), sized("cis.txt", 4), sized("_notes.txt", 5)},
                           "/");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();

    ought(one->search().empty());
    ought(one->current()->where.empty());
    same(names(*one).front(), std::string{"_notes.txt"});

    // Litera zaczyna — bez wielkości liter: małe `a` trafia w wielkie `A`.
    talcite::ui::KeyEvent first{talcite::ui::Key{U'a'}};

    ought(top.dispatch(first));
    same(one->search(), std::string{"a"});
    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"Abecadło.txt"});

    // Wiersz stanu pokazuje szukane po ukośniku, jak w MC.
    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│/a                                    │"});

    // Dalsze litery przedłużają; nic pasującego zostawia wskazanie.
    for (const char32_t letter : {U'b', U'e', U'x'}) {
        talcite::ui::KeyEvent next{talcite::ui::Key{letter}};

        ought(top.dispatch(next));
    }

    same(one->search(), std::string{"abex"});
    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"Abecadło.txt"});

    // Backspace skraca — także o cały znak wielobajtowy.
    talcite::ui::KeyEvent shorter{talcite::ui::Key{talcite::ui::Code::backspace}};

    ought(top.dispatch(shorter));
    same(one->search(), std::string{"abe"});

    // Esc kończy, a wiersz stanu wraca do wpisu.
    talcite::ui::KeyEvent done{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(top.dispatch(done));
    ought(one->search().empty());
    same(read(top.render({{0, 0}, {40, 10}}), 8), std::string{"│Abecadło.txt                          │"});

    // Podkreślenie też szuka — nazwy plików zaczynają się od niego częściej, niż by się chciało.
    talcite::ui::KeyEvent underscore{talcite::ui::Key{U'_'}};

    ought(top.dispatch(underscore));
    same(one->search(), std::string{"_"});
    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"_notes.txt"});

    ought(top.dispatch(done));

    // Nowe szukanie i ruch po tabeli, który je kończy.
    talcite::ui::KeyEvent again{talcite::ui::Key{U'b'}};

    ought(top.dispatch(again));
    same(one->search(), std::string{"b"});
    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"brzask.md"});

    talcite::ui::KeyEvent down{talcite::ui::Key{talcite::ui::Code::down}};

    ought(top.dispatch(down));
    ought(one->search().empty());
    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"brzoza.txt"});
}

TRIAL("Panel: szukanie nie zjada + - i *, bo one zaznaczają") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("a.txt", 1)}, "/");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();

    for (const char32_t letter : {U'+', U'-', U'*'}) {
        talcite::ui::KeyEvent what{talcite::ui::Key{letter}};

        ought(!top.dispatch(what));
        ought(one->search().empty());
    }
}

TRIAL("Panel: ślad wędrówki dopisuje nowe miejsca, a odświeżenie nie jest wędrówką") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>(stdfs::path{"/dom"});

    top.children().add(one);

    same(one->trail().many(), std::size_t{0});
    ought(one->trail().empty());

    // Pusty ślad nie ma kursora: nic zamiast umownego zera, które wskazywałoby miejsce, którego nie ma.
    ought(!one->trail().which().has_value());
    ought(one->trail().current() == nullptr);

    one->hold("/dom", {});
    same(one->trail().many(), std::size_t{1});
    same(one->trail().which(), std::optional<std::size_t>{0});

    one->hold("/dom", {});
    same(one->trail().many(), std::size_t{1});

    one->hold("/dom/kat", {});
    one->hold("/dom/kat/glebiej", {});

    same(one->trail().many(), std::size_t{3});
    same(one->trail().which(), std::optional<std::size_t>{2});
    same(talcite::fs::to_string(one->trail()[0]), std::string{"/dom"});
    same(talcite::fs::to_string(one->trail().back()), std::string{"/dom/kat/glebiej"});
    same(talcite::fs::to_string(one->trail().front()), std::string{"/dom"});
    ought(one->trail().contains(stdfs::path{"/dom/kat"}));
    ought(!one->trail().contains(stdfs::path{"/gdzie/indziej"}));

    // Cofnięcie przestawia numer, ale nic nie kasuje; `current()` idzie za numerem.
    ought(one->trail().step(-1));
    same(one->trail().which(), std::optional<std::size_t>{1});
    ought(one->trail().current() != nullptr);
    same(talcite::fs::to_string(*one->trail().current()), std::string{"/dom/kat"});
    same(one->trail().many(), std::size_t{3});

    ought(one->trail().step(1));
    same(one->trail().which(), std::optional<std::size_t>{2});

    ought(!one->trail().step(1));

    // Krok o zero nie jest ruchem, a krok poza ślad staje na jego brzegu.
    ought(!one->trail().step(0));
    ought(one->trail().step(-9));
    same(one->trail().which(), std::optional<std::size_t>{0});
    ought(one->trail().step(9));
    same(one->trail().which(), std::optional<std::size_t>{2});

    // Wejście gdzie indziej po cofnięciu ucina gałąź, którą zostawiliśmy.
    ought(one->trail().step(-1));
    one->hold("/dom/kat", {});
    one->hold("/dom/inny", {});

    same(one->trail().many(), std::size_t{3});
    same(talcite::fs::to_string(one->trail().back()), std::string{"/dom/inny"});

    ought(!one->trail().step(1));

    threw((void)one->trail()[9]);

    // Wyczyszczony ślad znów nie ma kursora — choć wektor pod spodem ma już zarezerwowane miejsce.
    one->trail().clear();

    ought(!one->trail().which().has_value());
    ought(one->trail().current() == nullptr);
}

TRIAL("Ekran: Alt+kropka przestawia oba panele i zapisuje, Alt+strzałka chodzi po śladzie") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    std::ofstream{where / ".skryty"} << "x";

#ifdef _WIN32
    // Na Windows ukrywa atrybut, nie kropka — jak w Eksploratorze i na udziale z Samby.
    talcite::fs::Attributes veiled = talcite::fs::attributes(where / ".skryty").await();

    veiled.hidden = true;

    talcite::fs::attributes(where / ".skryty", veiled).await();
#endif

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    ought(!listed(*one.left(), ".skryty"));

    talcite::ui::KeyEvent hidden{talcite::ui::Key{U'.', talcite::ui::Mods{.alt = true}}};

    ought(one.dispatch(hidden));
    ought(listed(*one.left(), ".skryty"));
    ought(one.right()->hidden());
    ought(settings.get<bool>("panel", "hidden"));

    ought(one.dispatch(hidden));
    ought(!listed(*one.left(), ".skryty"));
    ought(!settings.get<bool>("panel", "hidden"));

    // Ślad: wejście do podkatalogu i z powrotem Alt+↑, potem Alt+↓.
    one.left()->table()->which(1);

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(enter));
    ought(turned(loop, *one.left(), where / "podkatalog"));

    same(one.left()->trail().many(), std::size_t{2});

    talcite::ui::KeyEvent back{
        talcite::ui::Key{talcite::ui::Code::up, talcite::ui::Mods{.alt = true}}};

    ought(one.dispatch(back));
    ought(awaited(loop, [&one, where] { return one.left()->where() == where; }));

    // Cofnięcie nie jest nową wędrówką — ślad ma dalej dwa miejsca.
    same(one.left()->trail().many(), std::size_t{2});
    same(one.left()->trail().which(), std::optional<std::size_t>{0});

    talcite::ui::KeyEvent ahead{
        talcite::ui::Key{talcite::ui::Code::down, talcite::ui::Mods{.alt = true}}};

    ought(one.dispatch(ahead));
    ought(awaited(loop, [&one, where] { return one.left()->where() == where / "podkatalog"; }));
    same(one.left()->trail().many(), std::size_t{2});

    // Dalej wstecz już nie ma dokąd — ale klawisz jest wzięty, żeby nie poszedł gdzie indziej.
    ought(one.dispatch(ahead));
    same(one.left()->trail().which(), std::optional<std::size_t>{1});
}

// Szukanie, które tylko urosło o znak, idzie od bieżącego trafienia; skrócone szuka od początku —
// inaczej po `bc` i Backspace zostałoby na `bc`, a pierwszym `b` jest `ba`.
TRIAL("Panel: dłuższe szukanie idzie od trafienia, krótsze od początku") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("ba.txt", 1), sized("bb.txt", 2), sized("bc.txt", 3), sized("cd.txt", 4)}, "/");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();

    for (const char32_t letter : {U'b', U'c'}) {
        talcite::ui::KeyEvent typed{talcite::ui::Key{letter}};

        ought(top.dispatch(typed));
    }

    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"bc.txt"});

    talcite::ui::KeyEvent back{talcite::ui::Key{talcite::ui::Code::backspace}};

    ought(top.dispatch(back));
    same(one->search(), std::string{"b"});
    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"ba.txt"});
}

// Nazwy do szukania liczą się na nowo po każdym przesianiu — po zmianie porządku te same wiersze
// stoją gdzie indziej.
TRIAL("Panel: szukanie po zmianie porządku trafia w nowe miejsce") {
    talcite::ui::Root top;

    const auto one = shown(top, {sized("ab.txt", 1), sized("ba.txt", 2), sized("cc.txt", 3)}, "/");

    (void)top.render({{0, 0}, {40, 10}});

    one->table()->focus();

    one->search("b");

    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"ba.txt"});

    one->search("");

    twa::ui::Sort backwards;
    backwards.reverse = true;

    one->sort(backwards);

    one->search("a");

    same(talcite::fs::to_string(one->current()->where.filename()), std::string{"ab.txt"});
}

// Po zapisie w edytorze — który leży w innym korzeniu — panele stojące w katalogu pliku czytają się
// na nowo (`revisit`); panel stojący gdzie indziej zostaje, jak był.
TRIAL("Ekran: revisit czyta na nowo panele stojące w katalogu, inne zostawia") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);
    ought(turned(loop, *one.left(), where));

    one.visit(one.right(), where / "podkatalog");
    ought(turned(loop, *one.right(), where / "podkatalog"));

    std::ofstream{where / "nowy.txt"} << "x";
    std::ofstream{where / "podkatalog" / "nowy.txt"} << "x";

    one.revisit(where);

    ought(awaited(loop, [&one] { return listed(*one.left(), "nowy.txt"); }));

    settled(loop);

    ought(!listed(*one.right(), "nowy.txt"));
}

// **Prośby o odświeżenie w trakcie odczytu sklejają się w jeden odczyt po nim.** Odczyt przeczytał już
// katalog (pula stoi), ale jego wynik czeka na pętli; plik, który pojawił się potem, i dwie prośby
// o odświeżenie dają jeszcze jeden odczyt — dawniej każda prośba przerywała poprzedni i zaczynała od
// nowa, przy F5 na tysiąc plików tysiąc razy.
TRIAL("Ekran: prośby o odświeżenie w trakcie odczytu dają jeden odczyt po nim") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);
    ought(turned(loop, *one.left(), where));

    one.visit(one.left(), where);

    talcite::pooling().drain();

    std::ofstream{where / "pozny.txt"} << "x";

    one.revisit(where);
    one.revisit(where);

    ought(awaited(loop, [&one] { return listed(*one.left(), "pozny.txt"); }));
}

// Zaległe odświeżenie należy do odczytu, który przerwano — nowe odwiedziny gdzie indziej zabierają je
// ze sobą, a panel zostaje tam, dokąd wszedł.
TRIAL("Ekran: odwiedziny gdzie indziej w trakcie odczytu nie wracają po zaległe odświeżenie") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);
    ought(turned(loop, *one.left(), where));

    one.visit(one.left(), where);

    talcite::pooling().drain();

    one.revisit(where);

    one.visit(one.left(), where / "podkatalog");

    ought(turned(loop, *one.left(), where / "podkatalog"));

    settled(loop);

    same(one.left()->where(), where / "podkatalog");
}
