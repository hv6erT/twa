#include "twa/sizes.hpp"

#include <chrono>
#include <cstdint>
#include <limits>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menubar.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/modals.hpp"
#include "talcite/view.hpp"
#include "twa/help.hpp"
#include "twa/panel.hpp"
#include "twa/panels.hpp"
#include "twa/preferences.hpp"
#include "twa/order.hpp"
#include "twa/settings.hpp"

#include "proving.hpp"
#include "stage.hpp"

// **U5: mysz i zapis rozmiarów.** Zapis sprawdzamy wprost — każda postać, dzielnik i przedrostki,
// granice zaokrągleń, siedem kratek — a potem na panelu z ustawień. Mysz: dwuklik w panelu to Enter
// na klikniętym wierszu, `[✕]` na ramce pomocy zamyka ją jak Esc.
namespace {

namespace stdfs = std::filesystem;

using twa::ui::Sizes;

constexpr Sizes mc{false, false, false};
constexpr Sizes mc_thousand{false, true, false};
constexpr Sizes norm{false, false, true};
constexpr Sizes norm_thousand{false, true, true};

constexpr std::uintmax_t gibi = std::uintmax_t{1} << 30;

Sizes brief(Sizes one) {
    one.brief = true;

    return one;
}

bool stood(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& where) {
    return awaited(loop, [&one, &where] { return !one.computer() && one.where() == where && !one.entries().empty(); });
}

// Klik tak, jak przychodzi z terminala: wciśnięcie i puszczenie w jednej kratce. Dwa szybko po sobie
// korzeń składa w dwuklik.
void clicked(talcite::ui::Root& top, talcite::ui::Spot at) {
    for (const talcite::ui::Press press : {talcite::ui::Press::down, talcite::ui::Press::up}) {
        talcite::ui::MouseEvent what{at, press, talcite::ui::Mouse::left};

        (void)top.dispatch(what);
    }
}

void doubled(talcite::ui::Root& top, talcite::ui::Spot at) {
    clicked(top, at);
    clicked(top, at);
}

// Wiersz ekranu, w którym w lewej połowie stoi napis.
int line_of(const talcite::View& shown, std::string_view said) {
    for (int y = 0; y < shown.size().high; ++y)
        if (const std::string row = read(shown, y); row.substr(0, 40).find(said) != std::string::npos) return y;

    return -1;
}

}

// --- Zapis rozmiarów ------------------------------------------------------------------------------

TRIAL("Rozmiar: cała liczba, póki się mieści, potem jednostka — w każdym zapisie") {
    const std::uintmax_t big = 3601 * gibi;

    same(twa::ui::sized(big, 7, mc, "."), std::string{"3601G"});
    same(twa::ui::sized(big, 7, norm, "."), std::string{"3601Gi"});
    same(twa::ui::sized(big, 7, mc_thousand, "."), std::string{"3866g"});
    same(twa::ui::sized(big, 7, norm_thousand, "."), std::string{"3866G"});

    // Bajty, póki się mieszczą; siedem cyfr to jeszcze bajty.
    same(twa::ui::sized(512, 7, mc, "."), std::string{"512"});
    same(twa::ui::sized(1234567, 7, norm, "."), std::string{"1234567"});
    same(twa::ui::sized(12345678, 7, mc, "."), std::string{"12056K"});
    same(twa::ui::sized(12345678, 7, mc_thousand, "."), std::string{"12345k"});
    same(twa::ui::sized(12345678, 7, norm_thousand, "."), std::string{"12345k"});
}

TRIAL("Rozmiar: postać krótka — trzy cyfry, przecinek z języka, zaokrąglenie przez granicę") {
    const std::uintmax_t big = 3601 * gibi;

    same(twa::ui::sized(big, 7, brief(mc), ","), std::string{"3,5T"});
    same(twa::ui::sized(big, 7, brief(norm), ","), std::string{"3,5Ti"});
    same(twa::ui::sized(big, 7, brief(mc_thousand), "."), std::string{"3.9t"});
    same(twa::ui::sized(big, 7, brief(norm_thousand), "."), std::string{"3.9T"});

    same(twa::ui::sized(980 * gibi, 7, brief(mc), ","), std::string{"980G"});
    same(twa::ui::sized(999, 7, brief(norm_thousand), ","), std::string{"999"});
    same(twa::ui::sized(5, 7, brief(mc), ","), std::string{"5"});
    same(twa::ui::spoken(99, norm, ","), std::string{"99 B"});
    same(twa::ui::sized(1000, 7, brief(norm_thousand), ","), std::string{"1,0k"});
    same(twa::ui::sized(1000, 7, brief(norm), ","), std::string{"1,0Ki"});
    same(twa::ui::sized(1023, 7, brief(mc), ","), std::string{"1,0K"});

    // 99,949 zostaje z przecinkiem, 99,95 zaokrągla się do stu i traci go; 999,5 idzie do następnej.
    same(twa::ui::sized(99949, 7, brief(norm_thousand), ","), std::string{"99,9k"});
    same(twa::ui::sized(99950, 7, brief(norm_thousand), ","), std::string{"100k"});
    same(twa::ui::sized(999499, 7, brief(norm_thousand), ","), std::string{"999k"});
    same(twa::ui::sized(999500, 7, brief(norm_thousand), ","), std::string{"1,0M"});
    same(twa::ui::sized(12583 * std::uintmax_t{1024}, 7, brief(norm), ","), std::string{"12,3Mi"});
}

TRIAL("Rozmiar: żaden zapis nie wychodzi poza siedem kratek") {
    std::uintmax_t much = 1;

    // Aż do granicy `uintmax_t` — eksabajty mają jeszcze swój przedrostek.
    while (much < UINTMAX_MAX / 7) {
        for (const Sizes how : {mc, mc_thousand, norm, norm_thousand, brief(mc), brief(mc_thousand), brief(norm),
                                brief(norm_thousand)}) {
            const std::string made = twa::ui::sized(much, 7, how, ",");

            ought(!made.empty() && made.size() <= 7);
        }

        much = much * 7 / 3 + 1;
    }
}

TRIAL("Rozmiar: ramka podglądu mówi krótko, z jednostką B") {
    same(twa::ui::spoken(12345, mc, "."), std::string{"12.1 KB"});
    same(twa::ui::spoken(12345, norm, ","), std::string{"12,1 KiB"});
    same(twa::ui::spoken(12345, norm_thousand, ","), std::string{"12,3 kB"});
    same(twa::ui::spoken(12345, mc_thousand, "."), std::string{"12.3 kB"});
    same(twa::ui::spoken(512, norm, ","), std::string{"512 B"});
}

// Ustawienia trafiają na panel: kolumna rozmiaru mówi zapisem z `panel.sizes`, `panel.units`
// i `panel.prefixes`. Plik bez treści, ale z długością — rzadki, więc nic nie zajmuje.
TRIAL("Rozmiar: panel pisze zapisem z ustawień") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-rozmiar-panel");

    {
        std::ofstream{base / "duzy.bin"} << "";
    }

    std::error_code why;

    stretched(base / "duzy.bin", 5 * gibi, why);

    if (why) return;

    twa::Settings settings;

    settings.set("panel", "sizes", std::string{"short"});
    settings.set("panel", "prefixes", std::string{"norm"});

    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "5.0Gi"));

    settings.set("panel", "sizes", std::string{"long"});
    settings.set("panel", "prefixes", std::string{"mc"});

    twa::ui::Panels other{settings};

    other.visit(other.left(), base);

    ought(stood(loop, *other.left(), base));
    ought(anywhere(other.render({{0, 0}, {80, 24}}), "5120M"));

    twa::ui::sizes({});
}

// Zmiana w opcjach przestawia zapis od razu: panel przesiewa się bez czytania katalogu na nowo.
TRIAL("Rozmiar: OK w Options przestawia zapis na panelu") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-rozmiar-opcje");

    {
        std::ofstream{base / "duzy.bin"} << "";
    }

    std::error_code why;

    stretched(base / "duzy.bin", 5 * gibi, why);

    if (why) return;

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "5120M"));

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    if (wanted == nullptr) return;

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    if (window == nullptr) return;

    settings.set("panel", "sizes", std::string{"short"});
    settings.set("panel", "units", std::string{"1000"});
    window->revert();

    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(ok));
    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "5.4g"); }));

    twa::ui::sizes({});
}

// --- Mysz ---------------------------------------------------------------------------------------

// Dwuklik na wierszu robi to, co Enter: katalog — wejście, `..` — w górę. Na nagłówku kolumn nic.
TRIAL("Mysz: dwuklik w panelu to Enter na klikniętym wierszu") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-dwuklik");

    stdfs::create_directories(base / "kat");
    std::ofstream{base / "kat" / "plik.txt"} << "x";
    std::ofstream{base / "inny.txt"} << "x";

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    talcite::View shown = one.render({{0, 0}, {80, 24}});

    // Nagłówek kolumn: nic.
    const int head = line_of(shown, "Name");

    ought(head > 0);

    doubled(one, {5, head});
    settled(loop);

    same(one.left()->where(), base);

    const int folder = line_of(shown, "/kat");

    ought(folder > 0);

    // Dwuklik prawym przyciskiem Enterem nie jest.
    talcite::ui::DoubleClickEvent right{{5, folder}, talcite::ui::Mouse::right};

    (void)one.dispatch(right);
    settled(loop);

    same(one.left()->where(), base);

    doubled(one, {5, folder});

    ought(stood(loop, *one.left(), base / "kat"));

    shown = one.render({{0, 0}, {80, 24}});

    const int up = line_of(shown, "..");

    ought(up > 0);

    doubled(one, {5, up});

    ought(stood(loop, *one.left(), base));

    // Dwa kliki daleko od siebie w czasie to dwa kliki, nie dwuklik.
    shown = one.render({{0, 0}, {80, 24}});

    const int again = line_of(shown, "/kat");

    talcite::ui::MouseEvent first_down{{5, again}, talcite::ui::Press::down, talcite::ui::Mouse::left};
    talcite::ui::MouseEvent first_up{{5, again}, talcite::ui::Press::up, talcite::ui::Mouse::left};
    talcite::ui::MouseEvent late_down{{5, again}, talcite::ui::Press::down, talcite::ui::Mouse::left, {},
                                      std::chrono::steady_clock::now() + std::chrono::seconds{5}};
    talcite::ui::MouseEvent late_up{{5, again}, talcite::ui::Press::up, talcite::ui::Mouse::left, {},
                                    std::chrono::steady_clock::now() + std::chrono::seconds{5}};

    (void)one.dispatch(first_down);
    (void)one.dispatch(first_up);
    (void)one.dispatch(late_down);
    (void)one.dispatch(late_up);

    settled(loop);

    same(one.left()->where(), base);
}

// Dwuklik w „Ten komputer" wchodzi w miejsce, jak Enter.
TRIAL("Mysz: dwuklik w Ten komputer wchodzi w miejsce") {
    talcite::Loop loop;

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.arrive(one.left(), {});

    ought(awaited(loop, [&one] { return one.left()->computer() && !one.left()->places().empty(); }));

    const talcite::View shown = one.render({{0, 0}, {80, 24}});

    // Pierwszy wiersz miejsca: pod nagłówkiem.
    const int head = line_of(shown, "Name");

    ought(head > 0);

    doubled(one, {5, head + 1});

    ought(awaited(loop, [&one] { return !one.left()->computer() && !one.left()->where().empty(); }));
}

// `[✕]` stoi w prawym rogu górnej ramki pomocy, tuż przed narożnikiem (znak ze skórki — w próbie
// bez skórki zastępczy); klik zamyka pomoc, klik obok — nie.
TRIAL("Mysz: [✕] na ramce zamyka pomoc") {
    twa::Settings settings;
    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent open{talcite::ui::Key{talcite::ui::Code::f1}};

    ought(one.dispatch(open));
    ought(one.modals()->current() != nullptr);

    const talcite::View shown = one.render({{0, 0}, {80, 24}});

    int x = -1;
    int y = -1;

    for (int row = 0; row < 24 && y < 0; ++row)
        for (int at = 0; at + 2 < 80; ++at)
            if (shown.at({at, row}).letter == U'[' && shown.at({at + 2, row}).letter == U']' &&
                shown.at({at + 3, row}).letter == U'╗') {
                x = at;
                y = row;

                break;
            }

    ought(x > 0 && y >= 0);

    if (x < 0) return;

    // Klik na ramce obok znaku nic nie robi.
    clicked(one, {x - 2, y});

    ought(one.modals()->current() != nullptr);

    clicked(one, {x + 1, y});

    ought(one.modals()->current() == nullptr);
}

// --- Nagłówek kolumny (U6) ------------------------------------------------------------------------

// Klik w nagłówek kolumny sortuje po niej oba panele i zapisuje porządek; drugi klik — odwrotnie.
// Kolumna porządku niesie znak kierunku przed tytułem. Klik w nagłówek kolumny bez porządku nic.
TRIAL("Mysz: klik w nagłówek sortuje, drugi odwraca, znak kierunku w nagłówku") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-naglowek");

    std::ofstream{base / "a.txt"} << "xxxxxxxxx";
    std::ofstream{base / "b.txt"} << "x";

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    talcite::View shown = one.render({{0, 0}, {80, 24}});

    const int head = line_of(shown, "Name");

    ought(head > 0);

    // Kolumna rozmiaru: tam, gdzie w nagłówku stoi „Size".
    const std::string line = read(shown, head);
    const std::size_t at = line.find("Size");

    ought(at != std::string::npos);

    if (at == std::string::npos) return;

    const int x = talcite::measured(line.substr(0, at)).wide + 1;

    clicked(one, {x, head});
    settled(loop);

    ought(one.left()->sort().order == twa::ui::Order::size);
    ought(!one.left()->sort().reverse);
    ought(one.right()->sort().order == twa::ui::Order::size);
    same(settings.get<std::string>("panel", "sort"), std::string{"size"});

    // Mniejszy pierwszy: b.txt przed a.txt.
    shown = one.render({{0, 0}, {80, 24}});

    ought(line_of(shown, "b.txt") < line_of(shown, "a.txt"));

    // Znak kierunku stoi teraz przed „Size", a nie przed „Name".
    const std::string marked = read(shown, head);
    const std::size_t size_at = marked.find("Size");

    ought(size_at != std::string::npos && size_at > 0 && marked[size_at - 1] != ' ');
    ought(marked.find(" Name") != std::string::npos || marked.find("│Name") != std::string::npos);

    // Drugi klik w tę samą kolumnę — odwrotnie.
    clicked(one, {x + 2, head});
    settled(loop);

    ought(one.left()->sort().reverse);
    ought(settings.get<bool>("panel", "reverse"));

    shown = one.render({{0, 0}, {80, 24}});

    ought(line_of(shown, "a.txt") < line_of(shown, "b.txt"));

    // Klik w nagłówek nazwy: po nazwie, znowu w zwykłej kolejności.
    clicked(one, {3, head});
    settled(loop);

    ought(one.left()->sort().order == twa::ui::Order::name);
    ought(!one.left()->sort().reverse);
}

// Na „Ten komputer" nagłówek nie sortuje — porządek dotyczy plików, nie miejsc.
TRIAL("Mysz: klik w nagłówek Ten komputer nie sortuje") {
    talcite::Loop loop;

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.arrive(one.left(), {});

    ought(awaited(loop, [&one] { return one.left()->computer() && !one.left()->places().empty(); }));

    const talcite::View shown = one.render({{0, 0}, {80, 24}});
    const int head = line_of(shown, "Name");

    ought(head > 0);

    for (const int x : {3, 25, 32, 37}) clicked(one, {x, head});

    settled(loop);

    ought(one.left()->sort().order == twa::ui::Order::name);
    same(settings.get<std::string>("panel", "sort"), std::string{"name"});
}

// Filtr stoi w nagłówku nazwy, dopóki działa; pusty wzorzec go zdejmuje.
TRIAL("Filtr: wzorzec w nagłówku nazwy") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-filtr-naglowek");

    std::ofstream{base / "a.mkv"} << "x";
    std::ofstream{base / "b.txt"} << "x";

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    one.left()->filter(twa::ui::Filter{"*.mkv", true, false});

    talcite::View shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Name [*.mkv]"));
    ought(!anywhere(shown, "b.txt"));

    one.left()->filter(twa::ui::Filter{});

    shown = one.render({{0, 0}, {80, 24}});

    ought(!anywhere(shown, "[*.mkv]"));
    ought(anywhere(shown, "b.txt"));
}
