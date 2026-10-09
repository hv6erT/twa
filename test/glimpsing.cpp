#include "twa/quickview.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menubar.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/view.hpp"
#include "image.hpp"
#include "twa/infoview.hpp"
#include "twa/panel.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"

#include "proving.hpp"
#include "stage.hpp"

// **U6a: szybki podgląd i Info w miejscu drugiego panelu.** Przedrostek Ctrl+X jak w MC, widok,
// który idzie za wskazaniem czynnego panelu, ostatnie wskazanie wygrywa, pozycja półki to plakat
// i karta, Tab do widoku i z powrotem, a panel pod widokiem czeka ze swoim stanem.
namespace {

namespace stdfs = std::filesystem;

using twa::ui::Look;

constexpr talcite::ui::Mods ctrl{.ctrl = true};

bool stood(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& where) {
    return awaited(loop, [&one, &where] { return !one.computer() && one.where() == where && !one.entries().empty(); });
}

// Katalog z dwoma plikami tekstowymi i podkatalogiem — po nazwach wiadomo, który wiersz który.
stdfs::path laid(std::string_view name) {
    const stdfs::path base = nooked(name);

    // Binarnie: na Windows tryb tekstowy dopisałby `\r` i rozmiar nie byłby tym samym.
    stdfs::create_directories(base / "kat");
    std::ofstream{base / "a.txt", std::ios::binary} << "pierwsza treść\n";
    std::ofstream{base / "b.txt", std::ios::binary} << "druga treść\n";

    return base;
}

// Wiersz pod wskazaniem na plik o nazwie — wskazanie przez tabelę, jak strzałkami.
void pointed_at(twa::ui::Panel& one, std::string_view name) {
    for (std::size_t at = 0; at < one.entries().size(); ++at)
        if (one.entries()[at].where.filename() == stdfs::path{name}) one.table()->which(at);
}

bool seen(talcite::Loop& loop, twa::ui::Panels& one, std::string_view said) {
    return awaited(loop, [&one, said] { return anywhere(one.render({{0, 0}, {80, 24}}), said); });
}

talcite::Seam<talcite::ImageProvider> imaging() {
    return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()};
}

// Czerwony PNG 4x2 — najmniejszy, jaki dekoder przyjmie (ten sam, co w próbach podglądu).
constexpr std::array<unsigned char, 73> reddish{
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00,
    0x04, 0x00, 0x00, 0x00, 0x02, 0x08, 0x02, 0x00, 0x00, 0x00, 0xf0, 0xca, 0xea, 0x34, 0x00, 0x00, 0x00, 0x10, 0x49,
    0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xfc, 0xcf, 0x80, 0x00, 0x4c, 0x48, 0x6c, 0x06, 0x00, 0x19, 0x35, 0x01, 0x03,
    0xf3, 0x2e, 0xe4, 0x9d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

}

// --- Przedrostek -----------------------------------------------------------------------------------

// Ctrl+X Q stawia szybki podgląd po drugiej stronie, drugi raz zdejmuje; Ctrl+X I — Info. Litera
// po przedrostku nie trafia do szukania w panelu, a obcy klawisz i Esc tylko porzucają przedrostek.
TRIAL("Ctrl+X: Q i I przełączają widok drugiej strony, obcy klawisz i Esc porzucają") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-przedrostek");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    ought(pressed(one, U'x', ctrl));
    ought(one.prefixed());
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "…"));

    ought(pressed(one, U'q'));
    ought(!one.prefixed());
    ought(one.look(1) == Look::quick);
    ought(one.look(0) == Look::listing);
    same(one.left()->search(), std::string{});

    ought(pressed(one, U'x', ctrl));
    ought(pressed(one, U'Q'));
    ought(one.look(1) == Look::listing);

    ought(pressed(one, U'x', ctrl));
    ought(pressed(one, U'i'));
    ought(one.look(1) == Look::info);

    // Obcy klawisz: przedrostek znika, nic się nie dzieje, litera nie szuka.
    ought(pressed(one, U'x', ctrl));
    ought(pressed(one, U'b'));
    ought(!one.prefixed());
    ought(one.look(1) == Look::info);
    same(one.left()->search(), std::string{});

    ought(pressed(one, U'x', ctrl));
    ought(pressed(one, talcite::ui::Code::escape));
    ought(!one.prefixed());
    ought(one.look(1) == Look::info);

    // Szybki podgląd w miejscu Info — jeden widok naraz po tej stronie.
    ought(pressed(one, U'x', ctrl));
    ought(pressed(one, U'q'));
    ought(one.look(1) == Look::quick);

    // Bez przedrostka litera wraca do szukania.
    ought(pressed(one, U'b'));
    same(one.left()->search(), std::string{"b"});
}

// Przy otwartym oknie Ctrl+X nie jest przedrostkiem — okno ma własne klawisze.
TRIAL("Ctrl+X: przy otwartym oknie nie ma przedrostka") {
    twa::Settings settings;
    twa::ui::Panels one{settings};

    ought(pressed(one, talcite::ui::Code::f1));
    ought(one.modals()->current() != nullptr);

    (void)pressed(one, U'x', ctrl);

    ought(!one.prefixed());
}

// --- Szybki podgląd --------------------------------------------------------------------------------

// Widok idzie za wskazaniem: plik — jego treść, inny plik — inna, katalog — sama nazwa w ramce.
TRIAL("Szybki podgląd: idzie za wskazaniem czynnego panelu") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-szybki");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    pointed_at(*one.left(), "a.txt");

    ought(pressed(one, U'x', ctrl));
    ought(pressed(one, U'q'));

    ought(seen(loop, one, "pierwsza"));
    same(one.quick()->where(), base / "a.txt");

    pointed_at(*one.left(), "b.txt");

    ought(seen(loop, one, "druga"));
    ought(!anywhere(one.render({{0, 0}, {80, 24}}), "pierwsza"));

    pointed_at(*one.left(), "kat");

    ought(one.quick()->blank());
    same(one.quick()->title(), std::string{"kat"});

    // `..` — nic, nawet nazwy.
    one.left()->table()->which(0);

    ought(one.quick()->blank());
    same(one.quick()->title(), std::string{});
}

// Szybkie przewijanie: każde wskazanie anuluje czytanie poprzedniego, a zostaje ostatnie.
TRIAL("Szybki podgląd: ostatnie wskazanie wygrywa") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-szybki-ostatnie");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    ought(pressed(one, U'x', ctrl));
    ought(pressed(one, U'q'));

    for (int round = 0; round < 5; ++round) {
        pointed_at(*one.left(), "a.txt");
        pointed_at(*one.left(), "b.txt");
    }

    ought(seen(loop, one, "druga"));

    settled(loop);

    same(one.quick()->where(), base / "b.txt");
    ought(!anywhere(one.render({{0, 0}, {80, 24}}), "pierwsza"));
}

// Plik, którego nie da się otworzyć: napis w środku, bez okna — podgląd idzie za wskazaniem
// i okno wyskakiwałoby przy samym przewijaniu.
TRIAL("Szybki podgląd: plik nie do otwarcia — napis zamiast okna") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto view = std::make_shared<twa::ui::QuickView>();

    top.children().add(view);

    twa::ui::Pointed what;

    talcite::fs::Entry gone;

    gone.where = nooked("twa-szybki-brak") / "nie-ma.txt";
    gone.kind = talcite::fs::Kind::file;
    gone.reach = talcite::fs::Kind::file;

    what.entry = gone;

    view->look(what);

    ought(awaited(loop, [&view] { return view->blank(); }));
    ought(anywhere(top.render({{0, 0}, {60, 10}}), "Cannot open"));
}

// Pozycja półki: karta tekstem (tytuł z rokiem, rodzaj, cechy, fabuła akapitem) i plakat nad nią.
TRIAL("Szybki podgląd: pozycja półki to plakat i karta") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const stdfs::path base = nooked("twa-szybki-polka");
    const stdfs::path folder = base / "Heat (1995)";

    stdfs::create_directories(folder);

    {
        std::ofstream poster{folder / "poster.png", std::ios::binary};

        for (const unsigned char one : reddish) poster.put(static_cast<char>(one));
    }

    const auto view = std::make_shared<twa::ui::QuickView>(imaging());

    top.children().add(view);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Heat";
    film.card.identity.years.from = 1995;
    film.card.description.set(twa::shelf::Trait::director, std::vector<std::string>{"Michael Mann"});
    film.card.description.set(twa::shelf::Trait::plot, std::string{"Złodziej i policjant."});
    film.path = folder;
    film.poster = folder / "poster.png";

    twa::ui::Pointed what;

    what.item = film;

    view->look(what);

    ought(view->carded());

    const talcite::View shown = top.render({{0, 0}, {60, 30}});

    ought(anywhere(shown, "Heat (1995)"));
    ought(anywhere(shown, "Michael Mann"));
    ought(anywhere(shown, "Złodziej i policjant."));

    ought(awaited(loop, [&view, &top] {
        (void)top.render({{0, 0}, {60, 30}});

        return view->poster()->held() && !view->poster()->busy();
    }));

    // Ta sama pozycja z inną kartą — tekst się przepisuje, plakat zostaje.
    film.card.description.set(twa::shelf::Trait::plot, std::string{"Inna fabuła."});
    what.item = film;

    view->look(what);

    ought(anywhere(top.render({{0, 0}, {60, 30}}), "Inna fabuła."));
    ought(view->poster()->held());
}

// Bez plakatu karta bierze cały pokój; bez szwu obrazów plakatu nikt nie czyta.
TRIAL("Szybki podgląd: pozycja bez plakatu — sama karta") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto view = std::make_shared<twa::ui::QuickView>();

    top.children().add(view);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Ronin";
    film.card.identity.years.from = 1998;
    film.path = "/dom/Ronin (1998)";
    film.poster = "/dom/Ronin (1998)/poster.jpg";

    twa::ui::Pointed what;

    what.item = film;

    view->look(what);

    ought(view->carded());
    ought(!view->poster()->held());
    ought(anywhere(top.render({{0, 0}, {60, 10}}), "Ronin (1998)"));
}

// --- Info ------------------------------------------------------------------------------------------

// Info o pliku: nazwa, rozmiar dokładnie i zapisem z U5, czas zmiany; nośnik dochodzi z puli.
TRIAL("Info: plik i nośnik") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-info");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    pointed_at(*one.left(), "a.txt");

    ought(pressed(one, U'x', ctrl));
    ought(pressed(one, U'i'));

    const std::string& text = one.info()->text();

    ought(text.find("a.txt") != std::string::npos);
    ought(text.find("17 B") != std::string::npos);
    ought(text.find("Modified") != std::string::npos);

    ought(awaited(loop, [&one] { return one.info()->text().find("File system") != std::string::npos; }));
    ought(seen(loop, one, "Free space"));

    // Nośnik to korzeń, na którym plik leży, a nie sam plik.
    {
        const std::string& all = one.info()->text();
        const std::size_t from = all.find("Volume");
        const std::string volume = from == std::string::npos ? std::string{} : all.substr(from, all.find('\n', from) - from);

        ought(!volume.empty());
        ought(volume.find("a.txt") == std::string::npos);
    }

#ifndef _WIN32
    ought(one.info()->text().find("rw") != std::string::npos);
#endif

    pointed_at(*one.left(), "b.txt");

    ought(one.info()->text().find("b.txt") != std::string::npos);
    ought(one.info()->text().find("a.txt") == std::string::npos);
}

// Pozycja półki w Info: wiersz stanu panelu i skład.
TRIAL("Info: pozycja półki mówi stanem i składem") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto view = std::make_shared<twa::ui::InfoView>();

    top.children().add(view);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Heat";
    film.path = "/dom/Heat";
    film.cuts.push_back(twa::shelf::Cut{});
    film.cuts.push_back(twa::shelf::Cut{"Director's Cut", {}});
    film.extras.push_back(twa::shelf::Extra{});

    talcite::fs::Entry entry;

    entry.where = film.path;
    entry.kind = talcite::fs::Kind::folder;

    twa::ui::Pointed what;

    what.entry = entry;
    what.item = film;
    what.state = "Film 1995";

    view->look(what);

    ought(view->text().find("Film 1995") != std::string::npos);
    ought(view->text().find("Director's Cut") != std::string::npos);
    ought(view->text().find("Extras: 1") != std::string::npos);

    settled(loop);
}

// --- Strony, ognisko i menu ------------------------------------------------------------------------

// Tab przy widoku przenosi ognisko do widoku, drugi Tab wraca do panelu.
TRIAL("Widok: Tab do widoku i z powrotem") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-tab");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    pointed_at(*one.left(), "a.txt");

    ought(pressed(one, U'x', ctrl));
    ought(pressed(one, U'q'));
    ought(seen(loop, one, "pierwsza"));

    ought(pressed(one, talcite::ui::Code::tab));
    ought(!one.left()->table()->focused());
    ought(one.active() == one.left());

    ought(pressed(one, talcite::ui::Code::tab));
    ought(one.left()->table()->focused());

    // Ctrl+X Q z ogniskiem w widoku też go zdejmuje, a ognisko wraca do panelu.
    ought(pressed(one, talcite::ui::Code::tab));
    ought(pressed(one, U'x', ctrl));
    ought(pressed(one, U'q'));
    ought(one.look(1) == Look::listing);
    ought(one.left()->table()->focused());
}

// Menu „Lewy" → „Szybki widok" przy czynnym lewym: lewa strona staje się podglądem prawego panelu,
// a ognisko przechodzi na prawy. „Lista plików" przywraca panel z jego katalogiem.
TRIAL("Widok: z menu strony, a panel pod widokiem czeka ze swoim katalogiem") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-menu-widok");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);
    one.visit(one.right(), base / "kat");

    ought(stood(loop, *one.left(), base));
    ought(awaited(loop, [&one, &base] { return one.right()->where() == base / "kat"; }));

    auto* quick = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[0]->children()[1].get());
    auto* listing = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[0]->children()[0].get());

    ought(quick != nullptr && listing != nullptr);

    if (quick == nullptr || listing == nullptr) return;

    quick->pick();

    ought(one.look(0) == Look::quick);
    ought(one.active() == one.right());
    ought(one.right()->table()->focused());

    listing->pick();

    ought(one.look(0) == Look::listing);
    same(one.left()->where(), base);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "a.txt"));

    // Widok jest jeden naraz: Info po prawej, potem szybki widok z menu lewego — prawy wraca do listy,
    // a ognisko na nim.
    one.left()->table()->focus();
    one.look(1, Look::info);

    ought(one.look(1) == Look::info);

    quick->pick();

    ought(one.look(0) == Look::quick);
    ought(one.look(1) == Look::listing);
    ought(one.right()->table()->focused());
}

// Alt+F1 na stronie z widokiem przywraca panel i daje mu ognisko — „Ten komputer" ma być widać.
TRIAL("Widok: Alt+F1 przywraca lewy panel") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-altf1-widok");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.right(), base);

    ought(awaited(loop, [&one, &base] { return one.right()->where() == base; }));

    one.right()->table()->focus();
    one.look(0, Look::info);

    ought(one.look(0) == Look::info);

    ought(pressed(one, talcite::ui::Code::f1, talcite::ui::Mods{.alt = true}));

    ought(one.look(0) == Look::listing);
    ought(one.left()->table()->focused());
}
