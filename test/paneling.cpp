#include "twa/carddialog.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/preferences.hpp"
#include "twa/setting.hpp"
#include "twa/panels.hpp"
#include "twa/searchdialog.hpp"
#include "talcite/fs.hpp"
#include "twa/event.hpp"

#include <algorithm>
#include <atomic>
#include <functional>
#include <string>
#include <tuple>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/legenditem.hpp"
#include "talcite/legend.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/menuseparator.hpp"
#include "talcite/message.hpp"
#include "talcite/tick.hpp"
#include "talcite/seam.hpp"
#include "xml.hpp"
#include <filesystem>
#include <fstream>
#include <system_error>

#include "talcite/shape.hpp"
#include "twa/lang.hpp"
#include "twa/skins.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include <map>
#include <optional>

#include "proving.hpp"
#include "stage.hpp"

namespace {

// Rozwinięte menu paska: pasek mówi, które menu jest bieżące, a menu — czy jest rozwinięte.
talcite::ui::Menu* unfolded(const talcite::ui::Menubar& bar) {
    talcite::ui::Menu* one = bar.current();

    return one != nullptr && one->opened() ? one : nullptr;
}

using talcite::View;

void planted(const std::string& name, const std::string& what) {
    std::error_code why;

    std::filesystem::create_directories(twa::skins::where(), why);

    std::ofstream output{twa::skins::where() / (name + ".json"), std::ios::binary};

    output << what;
}

namespace stdfs = std::filesystem;

// Katalog z plikiem i podkatalogiem, świeży przy każdym wołaniu — jak w próbach przeglądania.
stdfs::path nook() {
    const stdfs::path made = nooked("twa-ekran");

    stdfs::create_directories(made / "podkatalog");

    std::ofstream{made / "plik.txt"} << "abc";

    return made;
}

bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty(); });
}

// Przycisk po napisie, gdziekolwiek pod węzłem — tak, jak widzi go człowiek.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text)
        return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// Naciśnięcie przez korzeń, tak jak robi to człowiek: ognisko na przycisk i Enter. `Root` trzyma
// zdjęte węzły do końca zdarzenia, a Add i Edit w opcjach zamykają okno, w którym same stoją —
// gołe `pick()` omijało korzeń i zdarzenie szło w górę przez zwolnione okno.
void pressed(talcite::ui::Root& top, talcite::ui::Button& one) {
    one.focus();

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    (void)top.dispatch(enter);
}

template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* one = dynamic_cast<T*>(&under)) into.push_back(one);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered<T>(*under.children()[at], into);
}

template <typename T>
std::vector<T*> all(talcite::ui::Node& under) {
    std::vector<T*> made;

    gathered<T>(under, made);

    return made;
}

std::string labeled(const twa::ui::Panels& one, std::size_t which) {
    const auto& items = one.legend()->items();

    return which < items.size() ? items[which]->text() : std::string{"<brak>"};
}

bool abled(const twa::ui::Panels& one, std::size_t which) {
    const auto& items = one.legend()->items();

    return which < items.size() && items[which]->enabled();
}

// Okno biblioteki otwiera się po rozpoznaniu na puli, komunikat o zapisie po odmowie dysku — pętla
// musi się obrócić, zanim zasłona cokolwiek pokaże.
bool opened(talcite::Loop& loop, const twa::ui::Panels& one) {
    return awaited(loop, [&one] { return one.modals()->current() != nullptr; });
}

}

TRIAL("Ekran: pasek menu na górze, panele w środku, wiersz polecenia, pasek klawiszy na dole") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    one.left()->hold("/lewy", {});
    one.right()->hold("/prawy", {});

    const View made = one.render({{0, 0}, {80, 24}});

    // Wiersz 0: tytuły menu.
    const std::string top = read(made, 0);

    ought(top.find("Left") != std::string::npos);
    ought(top.find("File") != std::string::npos);
    ought(top.find("Right") != std::string::npos);

    // Wiersz 1: górne krawędzie obu paneli, każdy na połowie szerokości, z tytułem-ścieżką.
    const std::string edge = read(made, 1);

    same(made.at({0, 1}).letter, U'┌');
    same(made.at({39, 1}).letter, U'┐');
    same(made.at({40, 1}).letter, U'┌');
    same(made.at({79, 1}).letter, U'┐');
    ought(edge.find("/lewy") != std::string::npos);
    ought(edge.find("/prawy") != std::string::npos);

    // Wiersz 2: nagłówki kolumn w obu panelach.
    const std::string head = read(made, 2);

    ought(head.find("Name") != std::string::npos);
    ought(head.find("Size") != std::string::npos);
    ought(head.find("Modify time") != std::string::npos);

    // Wiersz 20: dolne krawędzie; 21: wiersz podpowiedzi; 22: wiersz polecenia; 23: pasek klawiszy.
    // Jak w `layout.c` MC: wysokość paneli to `lines - menubar - message - command - keybar`.
    same(made.at({0, 20}).letter, U'└');
    same(made.at({79, 20}).letter, U'┘');
    same(read(made, 21), std::string{});

    const std::string bottom = read(made, 23);

    ought(bottom.find("1") != std::string::npos && bottom.find("Help") != std::string::npos);
    ought(bottom.find("10") != std::string::npos && bottom.find("Quit") != std::string::npos);
}

TRIAL("Ekran: lewy panel ma ognisko od urodzenia") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    ought(one.left()->table()->focused());
}

TRIAL("Ekran: F10 kończy z ogniskiem w panelu i w wierszu polecenia") {
    twa::Settings settings;

    int ended = 0;

    twa::ui::Panels one{settings};

    (void)one.on<twa::ui::QuitEvent>([&ended](twa::ui::QuitEvent&) {
        ++ended;

        return true;
    });

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent first{talcite::ui::Key{talcite::ui::Code::f10}};

    ought(one.dispatch(first));
    same(ended, 1);

    one.command()->focus();

    talcite::ui::KeyEvent second{talcite::ui::Key{talcite::ui::Code::f10}};

    ought(one.dispatch(second));
    same(ended, 2);
}

TRIAL("Ekran: ścieżka panelu jest jego tytułem") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    one.left()->hold("/dom/hubert", {});

    same(talcite::fs::to_string(one.left()->where()), std::string{"/dom/hubert"});
    same(one.left()->title(), std::string{"/dom/hubert"});
}

TRIAL("Ekran: Tab przechodzi na drugi panel i z powrotem") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    ought(one.left()->table()->focused());

    talcite::ui::KeyEvent first{talcite::ui::Key{talcite::ui::Code::tab}};

    ought(one.dispatch(first));
    ought(one.right()->table()->focused());
    same(one.right()->role(), std::string{"twa.panel.focus"});
    same(one.left()->role(), std::string{"twa.panel"});

    talcite::ui::KeyEvent second{talcite::ui::Key{talcite::ui::Code::tab}};

    ought(one.dispatch(second));
    ought(one.left()->table()->focused());

    // Z wiersza polecenia Tab też idzie do panelu — do tego, który nie jest prawy, czyli lewego.
    one.command()->focus();

    talcite::ui::KeyEvent third{talcite::ui::Key{talcite::ui::Code::tab}};

    ought(one.dispatch(third));
    ought(one.right()->table()->focused());
}

// Wejście do paska z klawiatury — i **pełne**, nie połowiczne. `F9` bierze pasek zwinięty, a litera
// tytułu rozwija swoje menu jednym naciśnięciem. Dopóki `F9` rozwijało pierwsze menu od razu,
// otwarty `Left` połykał `L`, `F` i `R` na rzecz swoich pozycji — czyli trzy litery tytułów z pięciu
// były nieosiągalne, a wejście po literze działało w dwóch przypadkach na pięć.
//
// Próba pyta **najpierw o literę przy bezczynnym pasku**, bo to jest ta połowa mechanizmu, którą
// najłatwiej zgubić przy naprawianiu drugiej: `F` nad panelem nie ma prawa rozwinąć `File`.
TRIAL("Ekran: F9 wchodzi w pasek, a litera tytułu rozwija swoje menu") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent early{talcite::ui::Key{U'F'}};

    (void)one.dispatch(early);

    ought(unfolded(*one.menubar()) == nullptr);
    ought(one.left()->table()->focused());

    talcite::ui::KeyEvent pull{talcite::ui::Key{talcite::ui::Code::f9}};

    ought(one.dispatch(pull));

    // Pasek czynny, ale **nic nie rozwinięte** — i to jest ten stan, którego przedtem nie było.
    same(one.menubar()->current(), one.menubar()->menus()[0].get());
    ought(unfolded(*one.menubar()) == nullptr);
    ought(!one.menubar()->expanded());

    // `File` stoi drugie, a jego litera dochodzi teraz do tytułu, bo nie połyka jej żadna pozycja.
    talcite::ui::KeyEvent letter{talcite::ui::Key{U'F'}};

    ought(one.dispatch(letter));
    same(unfolded(*one.menubar()), one.menubar()->menus()[1].get());
    ought(one.menubar()->expanded());

    // Każdy tytuł ma swoją literę i żadna się nie powtarza.
    const std::vector<talcite::ui::Key> these{
        talcite::ui::Key{U'L'}, talcite::ui::Key{U'F'}, talcite::ui::Key{U'C'},
        talcite::ui::Key{U'O'}, talcite::ui::Key{U'R'}};

    for (std::size_t which = 0; which < these.size(); ++which)
        ought(one.menubar()->menus()[which]->keys().contains(these[which]));

    // Ponowne F9 zamyka, jak w MC.
    talcite::ui::KeyEvent again{talcite::ui::Key{talcite::ui::Code::f9}};

    ought(one.dispatch(again));
    ought(unfolded(*one.menubar()) == nullptr);
    ought(one.left()->table()->focused());
}

// Pole F9 w pasku klawiszy i klawisz F9 to **jedno wejście**. Pole wołało `Menu::focus()`, które po
// przebudowie menu znaczy „rozwiń" — więc klik rozwijał `Left`, a klawisz brał pasek zwinięty,
// i żadna próba tego nie widziała, bo próby naciskają klawisz, nie klikają pola.
TRIAL("Ekran: pole F9 paska klawiszy bierze pasek zwinięty i zamyka, jak klawisz") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    const auto& fields = one.legend()->items();

    ought(fields.size() >= 9);

    const std::shared_ptr<talcite::ui::LegendItem> pull = fields[8];

    ought(pull->keys().contains(talcite::ui::Key{talcite::ui::Code::f9}));

    pull->pick();

    same(one.menubar()->current(), one.menubar()->menus()[0].get());
    ought(unfolded(*one.menubar()) == nullptr);
    ought(!one.menubar()->expanded());
    ought(!one.left()->table()->focused());

    pull->pick();

    ought(one.menubar()->current() == nullptr);
    ought(one.left()->table()->focused());
}

// Pierwszeństwo pozycji nad tytułem **zostaje** — zmieniło się tylko to, kiedy w ogóle dochodzi do
// głosu. Przy menu rozwiniętym `F` należy do `Filter…`, a nie do tytułu `File`; przy zwiniętym
// należy do tytułu. Midnight Commander rozdziela to samo jedną zmienną `is_dropped`:
// `menubar_try_exec_menu` pyta pozycji, `menubar_try_drop_menu` pyta tytułów, nigdy obie naraz.
TRIAL("Ekran: przy rozwiniętym menu litera należy do pozycji, nie do tytułu") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent pull{talcite::ui::Key{talcite::ui::Code::f9}};

    ought(one.dispatch(pull));

    talcite::ui::KeyEvent drop{talcite::ui::Key{talcite::ui::Code::down}};

    ought(one.dispatch(drop));
    same(unfolded(*one.menubar()), one.menubar()->menus()[0].get());

    // `Left` ma pozycję na `F` (`Filter…`), więc litera nie przenosi na tytuł `File`.
    talcite::ui::KeyEvent letter{talcite::ui::Key{U'F'}};

    ought(one.dispatch(letter));
    ought(unfolded(*one.menubar()) != one.menubar()->menus()[1].get());
}

// Menu `Left` i `Right` jak w MC: pięć trybów, kreska, cztery ustawienia, kreska, trzy połączenia,
// kreska, a przed odświeżeniem — własne twa — „Ten komputer" i „Przejdź do…" z kreską. Litera
// aktywna z osobnego wpisu `Lang` trafia do klawiszy pozycji, a podpowiedź mówi klawisz strony.
TRIAL("Ekran: Left i Right mają pozycje jak w MC, z literą aktywną w klawiszach") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    const std::vector<std::shared_ptr<talcite::ui::Menu>>& menus = one.menubar()->menus();

    same(menus.size(), std::size_t{5});

    for (const std::size_t which : {std::size_t{0}, std::size_t{4}}) {
        const talcite::ui::Menu& menu = *menus[which];

        same(menu.children().many(), std::size_t{19});

        const auto* first = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[0].get());
        const auto* computer = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[15].get());
        const auto* destination = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[16].get());
        const auto* last = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[18].get());

        ought(first != nullptr && last != nullptr && computer != nullptr && destination != nullptr);
        same(first->text(), std::string{"File listing"});
        same(last->text(), std::string{"Rescan"});
        ought(first->keys().contains(talcite::ui::Key{U'g'}));
        ought(dynamic_cast<const talcite::ui::MenuSeparator*>(menu.children()[5].get()) != nullptr);
        ought(dynamic_cast<const talcite::ui::MenuSeparator*>(menu.children()[17].get()) != nullptr);

        if (computer == nullptr || destination == nullptr) continue;

        same(computer->text(), std::string{"This computer"});
        same(computer->hint(), std::string{which == 0 ? "Alt+F1" : "Alt+F2"});
        ought(computer->keys().contains(talcite::ui::Key{U'c'}));
        same(destination->text(), std::string{"Go to..."});
        same(destination->hint(), std::string{"Ctrl+G"});
        ought(destination->keys().contains(talcite::ui::Key{U'o'}));
    }

    // `Command` ma dziś trzynaście pozycji — `User menu` (drugie wejście do F2), `Library
    // settings...`, `Card...` (Alt+C), `Tidy up...` (Alt+T), `Undo` (Ctrl+Z), `Redo` (Ctrl+Y),
    // `Library history...`, `Mailboxes...` (S2), `Share...`, `Invitations...` i `Received...` (S1),
    // `Friends...` (S2c) oraz `Screen list` (Alt+`) — bo tylko one mają co robić: zamiany paneli, wyszukiwania pliku
    // ani porównywania katalogów jeszcze nie ma.
    same(menus[2]->children().many(), std::size_t{13});

    const auto* user = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[0].get());
    const auto* library = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[1].get());
    const auto* card = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[2].get());

    ought(user != nullptr && library != nullptr && card != nullptr);
    same(user->text(), std::string{"User menu"});
    same(user->hint(), std::string{"F2"});
    ought(user->keys().contains(talcite::ui::Key{U'U'}));
    same(library->text(), std::string{"Library settings..."});
    ought(library->keys().contains(talcite::ui::Key{U'L'}));

    const auto* tidy = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[3].get());

    ought(tidy != nullptr);
    same(tidy->text(), std::string{"Tidy up..."});
    same(tidy->hint(), std::string{"Alt+T"});
    ought(tidy->keys().contains(talcite::ui::Key{U'T'}));

    const auto* undo = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[4].get());
    const auto* redo = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[5].get());
    const auto* history = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[6].get());

    ought(undo != nullptr && redo != nullptr && history != nullptr);
    same(undo->text(), std::string{"Undo"});
    same(undo->hint(), std::string{"Ctrl+Z"});
    ought(undo->keys().contains(talcite::ui::Key{U'n'}));
    same(redo->text(), std::string{"Redo"});
    same(redo->hint(), std::string{"Ctrl+Y"});
    ought(redo->keys().contains(talcite::ui::Key{U'R'}));
    same(history->text(), std::string{"Library history..."});
    same(history->hint(), std::string{});
    ought(history->keys().contains(talcite::ui::Key{U'h'}));

    const auto* mailed = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[7].get());

    ought(mailed != nullptr);
    same(mailed->text(), std::string{"Mailboxes..."});
    ought(mailed->keys().contains(talcite::ui::Key{U'M'}));

    for (const auto& [at, text, key] : {std::tuple{8, "Share...", U'a'}, std::tuple{9, "Invitations...", U'I'},
                                         std::tuple{10, "Received...", U'e'}, std::tuple{11, "Friends...", U'F'}}) {
        const auto* shared = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[static_cast<std::size_t>(at)].get());

        ought(shared != nullptr);

        if (shared == nullptr) continue;

        same(shared->text(), std::string{text});
        ought(shared->keys().contains(talcite::ui::Key{key}));
    }

    const auto* listed = dynamic_cast<const talcite::ui::MenuItem*>(menus[2]->children()[12].get());

    ought(listed != nullptr);
    same(listed->text(), std::string{"Screen list"});
    same(listed->hint(), std::string{"Alt+`"});
    ought(listed->keys().contains(talcite::ui::Key{U'S'}));
    same(card->text(), std::string{"Card..."});
    same(card->hint(), std::string{"Alt+C"});
    ought(card->keys().contains(talcite::ui::Key{U'C'}));

    same(menus[3]->children().many(), std::size_t{2});

    const auto* about = dynamic_cast<const talcite::ui::MenuItem*>(menus[3]->children()[1].get());

    ought(about != nullptr);
    same(about->text(), std::string{"About..."});
    ought(about->keys().contains(talcite::ui::Key{U'A'}));
}

// Menu `File` jak w MC: sześć czynności z paska klawiszy, kreska, trzy zaznaczenia, kreska,
// wyjście. **Ani jedna nie jest nowa** — każda działa pod swoim klawiszem, a menu jest drugim
// wejściem do tej samej czynności, dlatego kolumna podpowiedzi nosi właśnie ten klawisz.
TRIAL("Ekran: File ma czynności z paska klawiszy, a podpowiedź nosi ich klawisz") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    const talcite::ui::Menu& menu = *one.menubar()->menus()[1];

    same(menu.children().many(), std::size_t{12});

    const auto* first = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[0].get());
    const auto* last = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[11].get());

    ought(first != nullptr && last != nullptr);
    same(first->text(), std::string{"View"});
    same(last->text(), std::string{"Quit"});

    ought(first->keys().contains(talcite::ui::Key{U'V'}));

    // Kreski stoją po czynnościach z paska i po zaznaczaniu, jak w MC.
    ought(dynamic_cast<const talcite::ui::MenuSeparator*>(menu.children()[6].get()) != nullptr);
    ought(dynamic_cast<const talcite::ui::MenuSeparator*>(menu.children()[10].get()) != nullptr);

    const auto* mkdir = dynamic_cast<const talcite::ui::MenuItem*>(menu.children()[4].get());

    ought(mkdir != nullptr);
    same(mkdir->text(), std::string{"Mkdir"});
    same(mkdir->hint(), std::string{"F7"});
}

// Pozycja menu ma **prowadzić do czynności**, a nie ją ogłaszać — więc pytamy o to, co się dzieje
// po wybraniu, a nie o sam napis. Mkdir otwiera to samo okno, co F7.
TRIAL("Ekran: Mkdir z menu File otwiera okno nazwy katalogu") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    auto* mkdir =
        dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[1]->children()[4].get());

    ought(mkdir != nullptr);

    mkdir->pick();

    ought(one.modals()->current() != nullptr);
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "directory"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);
}

// `View` i `Edit` z menu **otwierają** podgląd i edytor — a nie tylko przebierają pasek klawiszy.
// Tak właśnie było: pozycje wołały `previewed` i `edited`, czyli same napisy paska, i menu
// obiecywało podgląd, którego nie otwierało. Próba wyżej pytała o napisy, nie o czynność.
TRIAL("Ekran: View i Edit z menu File otwierają podgląd i edytor") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    // Wiersz 2 to `plik.txt` (po `..` i `podkatalog`).
    one.left()->table()->which(2);

    auto* view = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[1]->children()[0].get());
    auto* edit = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[1]->children()[1].get());

    ought(view != nullptr && edit != nullptr);

    // Podgląd i edytor to osobne ekrany: pozycje mówią tylko, który plik.
    std::vector<stdfs::path> viewed;
    std::vector<stdfs::path> asked;

    (void)one.on<twa::ui::ViewEvent>([&viewed](twa::ui::ViewEvent& what) {
        viewed.push_back(what.where());

        return true;
    });

    (void)one.on<twa::ui::EditEvent>([&asked](twa::ui::EditEvent& what) {
        asked.push_back(what.where());

        return true;
    });

    view->pick();

    same(viewed.size(), std::size_t{1});
    same(viewed[0], where / "plik.txt");
    ought(asked.empty());

    edit->pick();

    same(viewed.size(), std::size_t{1});
    same(asked.size(), std::size_t{1});
    same(asked[0], where / "plik.txt");
}

// To samo od drugiej strony: `Quit` z menu ogłasza koniec tak samo jak F10, bo woła to samo
// `Panels::quit`.
TRIAL("Ekran: Quit z menu File ogłasza koniec programu") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    int ended = 0;

    (void)one.on<twa::ui::QuitEvent>([&ended](twa::ui::QuitEvent&) {
        ++ended;

        return true;
    });

    (void)one.render({{0, 0}, {80, 24}});

    auto* leaving =
        dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[1]->children()[11].get());

    ought(leaving != nullptr);

    leaving->pick();

    same(ended, 1);
}

// Okno `Preferences` z menu `Options` — jedno, z listą sekcji, otwarte na `appearance`. Esc zamyka
// bez śladu w ustawieniach. OK bez zmian też nie zostawia śladu: plik trzyma same odstępstwa,
// a „ustawiłem świadomie to, co i tak było" nie jest odstępstwem — to zmiana wobec dawnego okna
// `Appearance`, które zapisywało nietknięty wybór. Barwność i znaki mieszkają w `Setup` biblioteki,
// więc `SetupEvent` idzie tylko wtedy, gdy się zmieniły.
TRIAL("Ekran: Options z menu otwiera okno na wyglądzie, Esc i OK bez zmian nie zostawiają śladu") {
    twa::Settings settings;

    shipped("twilight-dark");

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    const auto& menu = *one.menubar()->menus()[3];

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(menu.children()[0].get());

    ought(wanted != nullptr);
    same(wanted->text(), std::string{"Options..."});
    ought(wanted->keys().contains(talcite::ui::Key{U'O'}));

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    ought(one.modals()->current() != nullptr);

    const View shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Options"));
    ought(anywhere(shown, "Appearance"));
    ought(anywhere(shown, "Skin"));
    ought(anywhere(shown, "Colors"));
    ought(anywhere(shown, "Characters"));
    ought(anywhere(shown, "Find:"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);
    ought(!settings.changed("appearance", "skin"));

    int heard = 0;

    (void)one.on<twa::ui::SetupEvent>([&heard](twa::ui::SetupEvent&) {
        ++heard;

        return true;
    });

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    // Enter w polu Find to OK — ognisko stoi tam przy otwarciu, więc litera `O` poszłaby w szukanie.
    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(ok));
    ought(one.modals()->current() == nullptr);

    ought(!settings.changed("appearance", "skin"));
    ought(!settings.changed("appearance", "colors"));
    same(heard, 0);

    // Zmiana barwności przez okno: `SetupEvent` idzie raz, a wartość ląduje w pliku.
    wanted->pick();
    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    settings.set("appearance", "colors", "rgb");
    window->revert();

    ought(one.dispatch(ok));

    same(settings.get<std::string>("appearance", "colors"), std::string{"rgb"});
    same(heard, 1);

    // Obrazy (c78, G1) też mieszkają w `Setup`: zmiana przestraja terminal od razu.
    wanted->pick();
    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    settings.set("appearance", "pictures", "sextants");
    window->revert();

    ought(one.dispatch(ok));

    same(settings.get<std::string>("appearance", "pictures"), std::string{"sextants"});
    same(heard, 2);
}

// Kolumny z okna opcji wchodzą na panele po OK, bez ponownego uruchomienia — jak `hidden`
// i `only`: panele odwiedzają swoje katalogi na nowo, a przesianie liczy kolumny z ustawień.
TRIAL("Ekran: OK w Options z nowymi kolumnami przestawia nagłówek panelu") {
    twa::Settings settings;

    shipped("twilight-dark");

    talcite::Loop loop;

    const stdfs::path where = nook();

    twa::ui::Panels one{settings};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    // Nagłówek lewego panelu: wiersz pod ramką, lewa połowa ekranu.
    const auto header = [&one] { return read(one.render({{0, 0}, {80, 24}}), 2).substr(0, 40); };

    ought(header().find("Size") != std::string::npos);
    ought(header().find("Year") == std::string::npos);

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    settings.set("panel", "columns", std::vector<std::string>{"name", "year"});
    window->revert();

    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(ok));

    // Odwiedziny idą przez pulę: obracamy, aż nagłówek się przestawi.
    ought(awaited(loop, [&] { return header().find("Year") != std::string::npos; }));
    ought(header().find("Size") == std::string::npos);
}

// „Drop down menus" jak w MC: domyślnie F9 bierze pasek z samym tytułem, z flagą rozwija
// pierwsze menu od razu — i flaga wchodzi po OK w opcjach, bez ponownego uruchomienia.
TRIAL("Ekran: appearance.dropdown rozwija menu od F9 i wchodzi po OK w Options") {
    twa::Settings settings;

    shipped("twilight-dark");

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    ought(!one.menubar()->dropdown());

    talcite::ui::KeyEvent pull{talcite::ui::Key{talcite::ui::Code::f9}};
    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(pull));
    ought(one.menubar()->current() != nullptr);
    ought(unfolded(*one.menubar()) == nullptr);
    ought(one.dispatch(escape));

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    settings.set("appearance", "dropdown", true);
    window->revert();

    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(ok));
    ought(one.menubar()->dropdown());

    ought(one.dispatch(pull));
    ought(unfolded(*one.menubar()) == one.menubar()->menus()[0].get());
    ought(one.dispatch(escape));

    settings.reset();

    // Od urodzenia też: nowy ekran czyta flagę z magazynu.
    settings.set("appearance", "dropdown", true);

    twa::ui::Panels other{settings};

    (void)other.render({{0, 0}, {80, 24}});

    ought(other.menubar()->dropdown());
}

// Zapisanie wyboru to nie to samo, co jego założenie — i o to drugie trzeba zapytać osobno,
// bo to ono jest widoczne. Skórka wchodzi na korzeń po OK, jeszcze zanim plik ustawień dotknie
// dysku. Wartość wchodzi do okna za jego plecami przez `revert()`, bo okno bierze wartości
// z magazynu — tak samo jak zrobiłby wybór z listy.
TRIAL("Ekran: OK w Options zakłada wybraną skórkę na korzeń, a nie tylko ją zapisuje") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    planted("proba", R"({"styles":{"twa.normal":{"foreground":"brightred"}}})");

    (void)one.render({{0, 0}, {80, 24}});

    ought(one.skin().style("talcite.normal").foreground.transparent);

    auto* wanted =
        dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    settings.set("appearance", "skin", "proba");
    window->revert();

    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(ok));

    // Skórkę czyta pula — zakłada się, gdy przyjdzie.
    ought(awaited(loop, [&one] { return !one.skin().style("talcite.normal").foreground.transparent; }));

    const talcite::Style got = one.skin().style("talcite.normal");

    ought(!got.foreground.transparent);
    same(static_cast<int>(got.foreground.red), 255);
    same(static_cast<int>(got.foreground.green), 0);

    std::error_code why;

    std::filesystem::remove(twa::skins::where() / "proba.json", why);
}

// Wykaz w oknie pokazuje to, co stoi w ustawieniach, także wtedy, gdy pliku tej skórki nie ma —
// inaczej okno po cichu przestawiłoby człowieka na pierwszą z brzegu, a OK by to utrwaliło.
// OK na skórce bez pliku zapisuje ją (tak człowiek postanowił) i mówi komunikatem z nazwą pliku,
// że założyć się jej nie dało.
TRIAL("Ekran: Options pokazuje wybraną skórkę, choćby jej pliku nie było") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    settings.set("appearance", "skin", "nie-ma-takiej");

    (void)one.render({{0, 0}, {80, 24}});

    auto* wanted =
        dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    ought(anywhere(one.render({{0, 0}, {80, 24}}), "nie-ma-takiej"));

    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(ok));

    same(settings.get<std::string>("appearance", "skin"), std::string{"nie-ma-takiej"});
    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {80, 24}}), "Cannot read the skin file"); }));
}

// --- Półka ------------------------------------------------------------------------------------

// Katalog na półce dostaje soczewkę razem z treścią — jednym `hold`, przez pętlę. Bez półki
// w ustawieniach ten sam katalog jest zwykłym katalogiem i `item()` milczy.
TRIAL("Ekran: visit na półce oddaje panelowi pozycje, poza półką nie") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "x";

    twa::ui::Panels one{settings};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));
    ought(one.left()->items().empty());
    ought(!one.left()->shelved());

    settings.set(
        "libraries", std::vector<std::map<std::string, std::string>>{
                       {{"root", talcite::fs::to_string(where)}, {"layout", "jellyfin"}, {"realm", "film"}}});

    one.visit(one.left(), where / "podkatalog");

    ought(turned(loop, *one.left(), where / "podkatalog"));
    ought(one.left()->shelved());
    ought(one.left()->items().empty());

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));
    ought(one.left()->shelved());
    same(one.left()->items().size(), std::size_t{1});
    same(one.left()->items().front().card.identity.title, std::string{"Heat"});
}

// Okno `Library settings...` z menu `Command`: rozpoznanie na puli, potem okno z dziedziną
// i układem; OK zakłada `.twa` w katalogu czynnego panelu, dopisuje go do spisu w ustawieniach
// i po zapisie odwiedza katalog na nowo, więc soczewka pokazuje się od razu; Esc nie zmienia
// niczego. Bez NFO układ to
// `neutral`, a wiersz pod polami mówi, że NFO nie znaleziono.
TRIAL("Ekran: Library settings z menu Command rozpoznaje katalog i zakłada bibliotekę") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "Alien (1979).mkv"} << "x";

    twa::ui::Panels one{settings};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));
    ought(one.left()->items().empty());

    (void)one.render({{0, 0}, {80, 24}});

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[1].get());

    ought(wanted != nullptr);
    same(wanted->text(), std::string{"Library settings..."});

    wanted->pick();

    ought(opened(loop, one));

    const View shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Library settings"));
    ought(anywhere(shown, "Layout"));
    ought(anywhere(shown, "Realm"));
    ought(anywhere(shown, "Neutral"));
    ought(anywhere(shown, "Films"));
    ought(anywhere(shown, "guessed from content"));
    ought(anywhere(shown, "no NFO files found"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);
    ought(!settings.changed("libraries"));

    wanted->pick();

    ought(opened(loop, one));

    talcite::ui::KeyEvent ok{talcite::ui::Key{U'O'}};

    ought(one.dispatch(ok));
    ought(one.modals()->current() == nullptr);
    ought(settings.changed("libraries"));

    // Plik ustawień pisze pula — dochodzi po kilku obrotach pętli.
    ought(awaited(loop, [&settings] {
        const std::string text = peeked(settings.where());

        return text.find("\"libraries\"") != std::string::npos;
    }));

    const std::vector<twa::shelf::Library> made =
        twa::shelf::libraries(settings.get<std::vector<std::map<std::string, std::string>>>("libraries"));

    same(made.size(), std::size_t{1});
    same(made.front().root, where);
    same(made.front().layout, twa::shelf::Layout::neutral);
    same(made.front().realm, twa::shelf::Realm::film);

    (void)awaited(loop, [&] { return !one.left()->items().empty(); });

    same(one.left()->items().size(), std::size_t{1});

    // Drugi raz na tym samym katalogu zastępuje wpis, nie dokłada drugiego; okno mówi już
    // o istniejącej bibliotece.
    wanted->pick();

    ought(opened(loop, one));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Library"));
    ought(one.dispatch(ok));
    ought(one.modals()->current() == nullptr);

    same((settings.get<std::vector<std::map<std::string, std::string>>>("libraries").size()),
         std::size_t{1});

    // Forget na jedynej bibliotece: lista wraca do wbudowanej, a wpis schodzi z magazynu — plik trzyma
    // same odstępstwa, więc nie `"libraries": []`.
    wanted->pick();

    ought(opened(loop, one));

    talcite::ui::KeyEvent forget{talcite::ui::Key{U'F'}};

    ought(one.dispatch(forget));
    ought(one.modals()->current() == nullptr);
    ought(settings.get<std::vector<std::map<std::string, std::string>>>("libraries").empty());
    ought(!settings.changed("libraries"));

    // **Zapomnienie nie niszczy historii**: `.twa` zostaje ze znacznikiem, a soczewka gaśnie.
    // Ponowne założenie wraca do tego samego katalogu — z historią, która w nim leżała.
    ought(awaited(loop, [&where] {
        const std::string text = peeked(where / ".twa" / "library.json");

        return text.find("\"forgotten\": true") != std::string::npos;
    }));

    (void)awaited(loop, [&] { return one.left()->items().empty(); });

    ought(one.left()->items().empty());

    std::error_code why;

    stdfs::create_directories(where / ".twa" / "history", why);
    std::ofstream{where / ".twa" / "history" / "00000001.json"} << "{}";

    wanted->pick();

    ought(opened(loop, one));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Library settings"));
    ought(one.dispatch(ok));

    ought(awaited(loop, [&] { return !one.left()->items().empty(); }));
    ought(stdfs::exists(where / ".twa" / "history" / "00000001.json"));

    // Wpis w spisie zapisany inną pisownią tej samej ścieżki (`…/./nazwa`) to ta sama biblioteka:
    // okno mówi o istniejącej, a OK zastępuje wpis, zamiast dołożyć drugi.
    const std::string spelled = talcite::fs::to_string(where.parent_path() / "." / where.filename());

    settings.set("libraries", std::vector<std::map<std::string, std::string>>{
                                  {{"root", spelled}, {"layout", "kodi"}, {"realm", "music"}}});

    wanted->pick();

    ought(opened(loop, one));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Library"));
    ought(!anywhere(one.render({{0, 0}, {80, 24}}), "Library settings"));
    ought(one.dispatch(ok));

    const std::vector<twa::shelf::Library> again =
        twa::shelf::libraries(settings.get<std::vector<std::map<std::string, std::string>>>("libraries"));

    same(again.size(), std::size_t{1});
    same(again.front().root, where);
}

// Okno karty: `Command → Card...` i Alt+C na pozycji pod wskazaniem otwierają je bez czytania
// dysku; na `..` i poza półką nic. `Write` idzie przez pętlę, a po zamknięciu ekran czyta
// katalog na nowo — panel pokazuje tytuł z NFO, nie z nazwy.
TRIAL("Ekran: Card z menu Command i Alt+C otwiera kartę pozycji, a po zapisie panel widzi NFO") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "x";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    talcite::ui::KeyEvent carded{talcite::ui::Key{U'c', talcite::ui::Mods{.alt = true}}};

    // Poza półką i na `..` nic się nie otwiera.
    ought(one.dispatch(carded));
    ought(one.modals()->current() == nullptr);

    settings.set(
        "libraries", std::vector<std::map<std::string, std::string>>{
                       {{"root", talcite::fs::to_string(where)}, {"layout", "jellyfin"}, {"realm", "film"}}});

    one.visit(one.left(), where / "podkatalog");

    ought(turned(loop, *one.left(), where / "podkatalog"));

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));
    same(one.left()->items().size(), std::size_t{1});

    ought(one.dispatch(carded));
    ought(one.modals()->current() == nullptr);

    for (std::size_t at = 0; at < one.left()->entries().size(); ++at)
        if (one.left()->entries()[at].where.filename() == "Heat (1995)") one.left()->table()->which(at);

    ought(one.left()->item() != nullptr);

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[2].get());

    ought(wanted != nullptr);
    same(wanted->text(), std::string{"Card..."});

    wanted->pick();

    ought(one.modals()->current() != nullptr);

    View shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Card"));
    ought(anywhere(shown, "Movie"));
    ought(anywhere(shown, "Heat"));
    ought(anywhere(shown, "Write"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);
    ought(!stdfs::exists(where / "Heat (1995)" / "Heat (1995).nfo"));

    ought(one.dispatch(carded));
    ought(one.modals()->current() != nullptr);

    auto* card = dynamic_cast<twa::ui::CardDialog*>(one.modals()->current());

    ought(card != nullptr);

    // Tytuł z pola idzie do NFO; po zapisie panel czyta katalog na nowo i pokazuje go zamiast nazwy.
    std::vector<talcite::ui::Field*> fields;

    const std::function<void(talcite::ui::Node&)> gathered = [&](talcite::ui::Node& under) {
        if (auto* mine = dynamic_cast<talcite::ui::Field*>(&under); mine != nullptr) fields.push_back(mine);

        for (std::size_t at = 0; at < under.children().many(); ++at) gathered(*under.children()[at]);
    };

    gathered(*card);

    ought(!fields.empty());

    fields[0]->text("Gorączka");

    // Ognisko stoi w polu tytułu, więc litera aktywna poszłaby w tekst — jak w opcjach z polem
    // Find; `Write` idzie przyciskiem (Tab do niego albo mysz).
    talcite::ui::Button* write = nullptr;

    const std::function<void(talcite::ui::Node&)> sought = [&](talcite::ui::Node& under) {
        if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == "Write")
            write = mine;

        for (std::size_t at = 0; at < under.children().many(); ++at) sought(*under.children()[at]);
    };

    sought(*card);

    ought(write != nullptr);

    write->pick();

    ought(card->busy());

    ought(awaited(loop, [&] { return one.modals()->current() == nullptr; }));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).nfo"));

    (void)awaited(loop, [&] { return one.left()->items().front().card.identity.title == "Gorączka"; });

    same(one.left()->items().front().card.identity.title, std::string{"Gorączka"});
}

// Strona `Libraries` w opcjach: `Add` zamyka opcje i prosi ekran o okno biblioteki dla katalogu
// czynnego panelu; `Edit` — dla korzenia wpisu, i okno mówi wtedy o istniejącej bibliotece.
// Zdarzenie idzie z okna w zasłonach w górę do ekranu — tylko on ma pulę i zasłony.
TRIAL("Ekran: Add i Edit ze strony bibliotek w opcjach otwierają okno biblioteki") {
    twa::Settings settings;

    shipped("twilight-dark");

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::ofstream{where / "Alien (1979).mkv"} << "x";

    twa::ui::Panels one{settings};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    auto* options = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(options != nullptr);

    options->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    window->show("libraries");

    talcite::ui::Button* add = button(*window, "Add...");

    ought(add != nullptr);

    pressed(one, *add);

    ought(one.modals()->current() == nullptr);
    ought(opened(loop, one));

    View shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Library settings"));
    ought(anywhere(shown, "Alien") || anywhere(shown, talcite::fs::to_string(where.filename())));

    talcite::ui::KeyEvent ok{talcite::ui::Key{U'O'}};

    ought(one.dispatch(ok));
    ought(one.modals()->current() == nullptr);

    using Listed = std::vector<std::map<std::string, std::string>>;

    same(settings.get<Listed>("libraries").size(), std::size_t{1});

    // Opis biblioteki kładzie się w puli; `Edit` pyta dysk, więc czekamy, aż opis stanie — inaczej
    // okno bywało jeszcze oknem zakładania (co kilkadziesiąt przebiegów, pod obciążeniem częściej).
    ought(awaited(loop, [&where] { return stdfs::exists(where / ".twa" / "library.json"); }));

    options->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    window->show("libraries");

    talcite::ui::Button* edit = button(*window, "Edit...");

    ought(edit != nullptr);

    pressed(one, *edit);

    ought(opened(loop, one));

    shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Library"));
    ought(anywhere(shown, "Forget"));

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);
    same(settings.get<Listed>("libraries").size(), std::size_t{1});

    // `Forget` na stronie i OK: biblioteka schodzi ze spisu i **z dysku** — `.twa` dostaje znacznik
    // zapomnienia, bo inaczej panel dalej by ją widział. Historia leży dalej.
    ought(awaited(loop, [&] { return !one.left()->items().empty(); }));

    options->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

    ought(window != nullptr);

    window->show("libraries");

    talcite::ui::Button* forget = button(*window, "Forget");

    ought(forget != nullptr);

    pressed(one, *forget);

    talcite::ui::Button* confirmed = button(*window, "OK");

    ought(confirmed != nullptr);

    pressed(one, *confirmed);

    ought(settings.get<Listed>("libraries").empty());

    ought(awaited(loop, [&] {
        const std::string text = peeked(where / ".twa" / "library.json");

        return text.find("\"forgotten\": true") != std::string::npos;
    }));

    ought(awaited(loop, [&] { return one.left()->items().empty(); }));
}

// F4 na pliku: edytor to osobny ekran, którego panele nie znają — ekran mówi `EditEvent` ze
// ścieżką, a ekran edytora tworzy ten, kto trzyma ekrany. Na katalogu nic. Panele zostają
// w drzewie i dalej biorą klawisze.
TRIAL("Ekran: F4 na pliku mówi EditEvent ze ścieżką, na katalogu nic") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    const stdfs::path where = nook();

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {80, 24}});

    std::vector<stdfs::path> asked;

    (void)one.on<twa::ui::EditEvent>([&asked](twa::ui::EditEvent& what) {
        asked.push_back(what.where());

        return true;
    });

    talcite::ui::KeyEvent edit{talcite::ui::Key{talcite::ui::Code::f4}};

    // Wiersz 1 to `podkatalog`.
    one.left()->table()->which(1);

    ought(one.dispatch(edit));
    ought(asked.empty());

    // Wiersz 2 to `plik.txt`.
    one.left()->table()->which(2);

    ought(one.dispatch(edit));
    same(asked.size(), std::size_t{1});
    same(asked[0], where / "plik.txt");
    ought(one.left()->table()->focused());
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Left"));
}

// Po OK w opcjach ekran mówi `PreferencesEvent` — opcje dotyczą też edytora, którego panele nie znają.
// Cancel nic nie mówi.
TRIAL("Ekran: OK w Options mówi PreferencesEvent, Cancel nic") {
    twa::Settings settings;

    shipped("twilight-dark");

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    int told = 0;

    (void)one.on<twa::ui::PreferencesEvent>([&told](twa::ui::PreferencesEvent&) {
        ++told;

        return true;
    });

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    ought(dynamic_cast<twa::ui::Preferences*>(one.modals()->current()) != nullptr);

    talcite::ui::KeyEvent escape{talcite::ui::Key{talcite::ui::Code::escape}};

    ought(one.dispatch(escape));
    ought(one.modals()->current() == nullptr);
    same(told, 0);

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

    talcite::ui::KeyEvent ok{talcite::ui::Key{talcite::ui::Code::enter}};

    ought(one.dispatch(ok));
    ought(one.modals()->current() == nullptr);

    // `PreferencesEvent` idzie, gdy skórka po opcjach już przyszła — ekrany stroją się tą samą.
    ought(awaited(loop, [&told] { return told == 1; }));
    same(told, 1);

    // Skórka, której nie da się wczytać: komunikat, a opcje i tak są zatwierdzone — ekrany stroją
    // się resztą ustawień, a skórka zostaje, jaka była.
    settings.set("appearance", "skin", "nie-ma-takiej");

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    ought(one.dispatch(ok));
    ought(awaited(loop, [&told] { return told == 2; }));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Cannot read the skin file"));
}

// Język na żywo: OK z innym językiem czyta go na puli, a gdy już mówi, ekran składa od nowa pasek
// menu, pasek klawiszy i przesianie paneli (nagłówki, `UP--DIR` w wierszu i w wierszu stanu).
// `PreferencesEvent` idzie po tym, więc ekrany strojone przez `Program` składają swoje paski już
// z nowego. Język, którego nie da się wczytać (bez angielskiego): komunikat, dawne słowa zostają,
// opcje i tak są zatwierdzone.
TRIAL("Ekran: OK z innym językiem składa menu, pasek klawiszy i panele od nowa") {
    twa::Settings settings;

    // OK zakłada skórkę z ustawień, więc jej plik musi być — dawniej zostawiały go próby, które biegły
    // wcześniej, a próba puszczona sama dostawała okno błędu zamiast opcji.
    shipped("twilight-dark");

    talcite::Loop loop;

    std::error_code why;

    stdfs::create_directories(twa::Lang::where(), why);
    std::ofstream{twa::Lang::where() / "xx-PL.json", std::ios::binary}
        << R"({"menu":{"left":{"text":"Lewy"}},"legend":{"quit":"Wyjdź"},"panel":{"name":"Nazwa","updir":"W-GÓRĘ"}})";

    const stdfs::path where = nook();

    twa::ui::Panels one{settings};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    one.left()->table()->which(0);

    int told = 0;

    (void)one.on<twa::ui::PreferencesEvent>([&told](twa::ui::PreferencesEvent&) {
        ++told;

        return true;
    });

    const auto opened = [&one, &loop] {
        auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

        ought(wanted != nullptr);

        wanted->pick();

        ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));

        auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

        ought(window != nullptr);

        return window;
    };

    ought(!anywhere(one.render({{0, 0}, {80, 24}}), "Lewy"));

    twa::ui::Preferences* window = opened();

    settings.set("appearance", "language", "xx-PL");
    window->revert();

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&told] { return told == 1; }));

    same(twa::Lang::instance().code(), std::string{"xx-PL"});

    View shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Lewy"));
    ought(anywhere(shown, "Wyjdź"));
    ought(anywhere(shown, "Nazwa"));
    ought(anywhere(shown, "W-GÓRĘ"));

    // Złożone od nowa, nie dołożone: tyle samo menu i pól co przy urodzeniu.
    same(one.menubar()->menus().size(), std::size_t{5});
    same(one.legend()->items().size(), std::size_t{10});

    // Bez angielskiego: `Lang` odrzuca i zostaje przy dawnych słowach, a ekran to mówi. Plik znika
    // po otwarciu okna, bo inaczej angielskiego nie byłoby na liście wyboru.
    window = opened();

    stdfs::rename(twa::Lang::where() / "en-US.json", twa::Lang::where() / "en-US.json.odlozony", why);

    settings.set("appearance", "language", "en-US");
    window->revert();

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&told] { return told == 2; }));

    shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Cannot load the language file"));
    ought(anywhere(shown, "Lewy"));
    same(twa::Lang::instance().code(), std::string{"xx-PL"});

    stdfs::rename(twa::Lang::where() / "en-US.json.odlozony", twa::Lang::where() / "en-US.json", why);
    stdfs::remove(twa::Lang::where() / "xx-PL.json", why);

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// Karta ma skrót własny twa, więc w języku człowieka: po polsku Alt+K, a Alt+C nic nie robi.
// Menu i pomoc pokazują ten sam klawisz. Skrót, który trafiłby w któryś z klawiszy MC, przegrałby
// z nim i karta by się nie otworzyła — ta próba jest więc też próbą zderzeń dla polskiego.
TRIAL("Ekran: po polsku karta jest pod Alt+K, a menu i pomoc mówią to samo") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "x";

    settings.set(
        "libraries", std::vector<std::map<std::string, std::string>>{
                       {{"root", talcite::fs::to_string(where)}, {"layout", "jellyfin"}, {"realm", "film"}}});

    const Bundled tongue{"pl-PL"};

    same(outcome(loop, twa::Lang::instance().read("pl-PL")), std::string{});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    for (std::size_t at = 0; at < one.left()->entries().size(); ++at)
        if (one.left()->entries()[at].where.filename() == "Heat (1995)") one.left()->table()->which(at);

    ought(one.left()->item() != nullptr);

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[2].get());

    ought(wanted != nullptr);
    same(wanted->text(), std::string{"Karta..."});
    same(wanted->hint(), std::string{"Alt+K"});

    talcite::ui::KeyEvent latin{talcite::ui::Key{U'c', talcite::ui::Mods{.alt = true}}};

    (void)one.dispatch(latin);

    ought(one.modals()->current() == nullptr);

    talcite::ui::KeyEvent polish{talcite::ui::Key{U'k', talcite::ui::Mods{.alt = true}}};

    ought(one.dispatch(polish));
    ought(dynamic_cast<twa::ui::CardDialog*>(one.modals()->current()) != nullptr);

    one.modals()->close();

    ought(pressed(one, talcite::ui::Code::f1));
    ought(anywhere(one.render({{0, 0}, {80, 40}}), "Alt+K"));
    ought(anywhere(one.render({{0, 0}, {80, 40}}), "Karta pozycji pod wskazaniem"));

    one.modals()->close();

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// **Każdy dołączony język od startu do karty** (C1). Ekran staje, menu i pomoc się otwierają,
// a karta jest pod skrótem z pliku języka — skrót, który trafiłby w któryś z klawiszy MC,
// przegrałby z nim i karta by się nie otworzyła. To ta sama próba zderzeń, co po polsku,
// dla każdego języka naraz; ten, który przyjdzie z nowym plikiem, przechodzi przez nią sam.
TRIAL("Ekran: w każdym dołączonym języku ekran staje, a karta jest pod skrótem z pliku") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "x";

    settings.set(
        "libraries", std::vector<std::map<std::string, std::string>>{
                       {{"root", talcite::fs::to_string(where)}, {"layout", "jellyfin"}, {"realm", "film"}}});

    std::vector<std::string> tongues;

    for (const auto& file : stdfs::directory_iterator{stdfs::path{__FILE__}.parent_path().parent_path() / "lang", why})
        if (file.path().extension() == ".json") tongues.push_back(talcite::fs::to_string(file.path().stem()));

    ought(tongues.size() >= 14);

    for (const std::string& code : tongues) {
        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        same(outcome(loop, twa::Lang::instance().read(code)), std::string{});
        same(twa::Lang::instance().code(), code);

        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

        one.visit(one.left(), where);

        ought(turned(loop, *one.left(), where));

        for (std::size_t at = 0; at < one.left()->entries().size(); ++at)
            if (one.left()->entries()[at].where.filename() == "Heat (1995)") one.left()->table()->which(at);

        ought(one.left()->item() != nullptr);

        // Każdy klawisz wpisu — w rosyjskim i ukraińskim drugi to litera cyrylicy na tym samym
        // klawiszu fizycznym.
        const std::vector<talcite::ui::Key> cards = twa::keys_from(twa::Lang::instance().get("command", "card", "shortcut"));

        ought(!cards.empty());

        for (const talcite::ui::Key card : cards) {
            talcite::ui::KeyEvent asked{card};

            if (!one.dispatch(asked) || dynamic_cast<twa::ui::CardDialog*>(one.modals()->current()) == nullptr)
                ::proving::fell(__FILE__, __LINE__, code + ": karta nie otwiera się pod " + to_string(card));

            one.modals()->close();
        }

        ought(pressed(one, talcite::ui::Code::f1));
        ought(anywhere(one.render({{0, 0}, {80, 40}}), twa::Lang::instance().get("help", "title")));

        one.modals()->close();

        // F9 bierze pasek, strzałka w dół rozwija pierwsze menu — lewego panelu — a w nim stoi
        // lista plików.
        ought(!anywhere(one.render({{0, 0}, {80, 24}}), twa::Lang::instance().get("panel", "listing", "text")));
        ought(pressed(one, talcite::ui::Code::f9));
        ought(pressed(one, talcite::ui::Code::down));
        ought(anywhere(one.render({{0, 0}, {80, 24}}), twa::Lang::instance().get("panel", "listing", "text")));
    }

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// **Nagłówki kolumn i napisy w kolumnie rozmiaru mieszczą się w każdym języku** (C2). Kolumny poza
// nazwą i tytułem mają stałą szerokość (rozmiar 7, czas 12, rok 9, gatunek 16, minuty 5,
// klasyfikacja 7), a za długi nagłówek ucina się wielokropkiem — tak wyszły na sprzęcie
// „Änderungszeit" i „Dimensione". Wszystkie kolumny naraz, w panelu na tyle szerokim, że nazwa
// i tytuł mają miejsce, z katalogiem nadrzędnym i podkatalogiem w wykazie, bo ich napisy stoją
// w kolumnie rozmiaru. Kolumna wolnego miejsca w „Ten komputer" ma szerokość rozmiaru.
TRIAL("Ekran: w każdym dołączonym języku nagłówki kolumn się mieszczą") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook() / "plain";

    std::error_code why;

    stdfs::create_directories(where / "inside", why);

    std::ofstream{where / "file.txt"} << "x";

    settings.set("panel", "columns",
                 std::vector<std::string>{"state", "name", "size", "written", "title", "year", "genre", "runtime", "rated"});

    std::vector<std::string> tongues;

    for (const auto& file : stdfs::directory_iterator{stdfs::path{__FILE__}.parent_path().parent_path() / "lang", why})
        if (file.path().extension() == ".json") tongues.push_back(talcite::fs::to_string(file.path().stem()));

    ought(tongues.size() >= 14);

    for (const std::string& code : tongues) {
        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        same(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

        one.visit(one.left(), where);

        ought(turned(loop, *one.left(), where));

        const View shown = one.render({{0, 0}, {240, 24}});

        if (anywhere(shown, "…")) ::proving::fell(__FILE__, __LINE__, code + ": " + row(shown, "…"));

        for (const char* key : {"name", "size", "time", "title", "year", "genre", "runtime", "rated", "updir", "subdir"})
            if (!anywhere(shown, twa::Lang::instance().get("panel", key)))
                ::proving::fell(__FILE__, __LINE__, code + ": " + twa::Lang::instance().get("panel", key));

        if (talcite::measured(twa::Lang::instance().get("places", "free")).wide > 7)
            ::proving::fell(__FILE__, __LINE__, code + ": " + twa::Lang::instance().get("places", "free"));
    }

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// **Nagłówek z porządkiem i odstęp między kolumnami** (U6). Kolumna porządku niesie znak kierunku
// przed tytułem, więc nagłówek kolumny o stałej szerokości, po której da się sortować (rozmiar,
// czas), zostawia na niego kratkę — inaczej ucinałby się wielokropkiem. Ta sama kratka trzyma
// odstęp: dwie kolumny wyrównane do prawej stykały się jedną spacją i „Размер Время правки"
// czytało się jak jeden napis. Każdy język, porządek po rozmiarze i po czasie, w obie strony.
TRIAL("Ekran: nagłówek z porządkiem mieści się i nie styka z sąsiednim w każdym języku") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook() / "sorted";

    std::error_code why;

    stdfs::create_directories(where / "inside", why);

    std::ofstream{where / "file.txt"} << "x";

    std::vector<std::string> tongues;

    for (const auto& file : stdfs::directory_iterator{stdfs::path{__FILE__}.parent_path().parent_path() / "lang", why})
        if (file.path().extension() == ".json") tongues.push_back(talcite::fs::to_string(file.path().stem()));

    ought(tongues.size() >= 14);

    for (const std::string& code : tongues) {
        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        same(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        for (const char* key : {"size", "time"}) {
            const int wide = std::string_view{key} == "size" ? 7 : 12;

            if (talcite::measured(twa::Lang::instance().get("panel", key)).wide > wide - 1)
                ::proving::fell(__FILE__, __LINE__, code + ": " + twa::Lang::instance().get("panel", key));
        }

        for (const twa::ui::Order order : {twa::ui::Order::size, twa::ui::Order::modified})
            for (const bool reverse : {false, true}) {
                twa::ui::Panels one{settings};

                twa::ui::Sort sort;

                sort.order = order;
                sort.reverse = reverse;

                one.left()->sort(sort);
                one.visit(one.left(), where);

                ought(turned(loop, *one.left(), where));

                const View shown = one.render({{0, 0}, {120, 24}});

                if (anywhere(shown, "…")) ::proving::fell(__FILE__, __LINE__, code + ": " + row(shown, "…"));
            }
    }

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// Każdy panel ma swoją bibliotekę: karta z prawego panelu idzie z biblioteki prawego, nawet gdy
// lewy stoi poza wszelką półką.
TRIAL("Ekran: karta z prawego panelu bierze bibliotekę prawego") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();
    const stdfs::path outside = nooked("twa-ekran-poza");

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);

    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "x";
    std::ofstream{outside / "plik.txt"} << "x";

    twa::shelf::founded(twa::shelf::Library{where, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film},
                        twa::codecs::json())
        .await();

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), outside);
    one.visit(one.right(), where);

    ought(turned(loop, *one.left(), outside));
    ought(turned(loop, *one.right(), where));

    (void)one.render({{0, 0}, {80, 24}});

    ought(pressed(one, talcite::ui::Code::tab));
    ought(one.active() == one.right());

    for (std::size_t at = 0; at < one.right()->entries().size(); ++at)
        if (one.right()->entries()[at].where.filename() == "Heat (1995)") one.right()->table()->which(at);

    ought(one.right()->item() != nullptr);

    talcite::ui::KeyEvent carded{talcite::ui::Key{U'c', talcite::ui::Mods{.alt = true}}};

    ought(one.dispatch(carded));
    ought(dynamic_cast<twa::ui::CardDialog*>(one.modals()->current()) != nullptr);
}

// Katalog w głębi biblioteki nie jest nią samą: okno mówi o zakładaniu nowej, zagnieżdżonej,
// a nie o bibliotece, w której leży.
TRIAL("Ekran: okno biblioteki w podkatalogu biblioteki zakłada nową, zagnieżdżoną") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nook();

    std::error_code why;

    stdfs::create_directories(where / "Seriale", why);

    std::ofstream{where / "Seriale" / "plik.txt"} << "x";

    twa::shelf::founded(twa::shelf::Library{where, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film},
                        twa::codecs::json())
        .await();

    twa::ui::Panels one{settings};

    one.visit(one.left(), where / "Seriale");

    ought(turned(loop, *one.left(), where / "Seriale"));

    (void)one.render({{0, 0}, {80, 24}});

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[1].get());

    ought(wanted != nullptr);

    wanted->pick();

    ought(opened(loop, one));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Library settings"));
}

// Kolumny z ustawień od urodzenia: ekran podaje je panelom, zanim cokolwiek wejdzie, więc nagłówek
// stoi już przy pierwszej klatce, bez czytania katalogu.
TRIAL("Ekran: kolumny z ustawień od urodzenia, przed pierwszym katalogiem") {
    twa::Settings settings;

    settings.set("panel", "columns", std::vector<std::string>{"name", "year"});

    twa::ui::Panels one{settings};

    const View shown = one.render({{0, 0}, {80, 24}});

    ought(anywhere(shown, "Year"));
    ought(!anywhere(shown, "Size"));
}

// Okno opcji ustawień nie pisze: zmiana w oknie trafia do magazynu dopiero wtedy, gdy ekran po OK
// każe oknu nałożyć ją na swoje `Settings&` — a po Cancel nie trafia wcale.
TRIAL("Ekran: zmianę z okna opcji nakłada ekran po OK, po Cancel nic") {
    twa::Settings settings;

    shipped("twilight-dark");

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[3]->children()[0].get());

    ought(wanted != nullptr);

    const auto flipped = [&one](talcite::ui::Code code) {
        auto* window = dynamic_cast<twa::ui::Preferences*>(one.modals()->current());

        ought(window != nullptr);

        for (twa::ui::Setting<bool>* node : all<twa::ui::Setting<bool>>(*window))
            if (node->road() == std::vector<std::string>{"appearance", "dropdown"}) node->value(true);

        talcite::ui::KeyEvent closed{talcite::ui::Key{code}};

        ought(one.dispatch(closed));
        ought(one.modals()->current() == nullptr);
    };

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    flipped(talcite::ui::Code::escape);

    ought(!settings.get<bool>("appearance", "dropdown"));
    ought(!one.menubar()->dropdown());

    wanted->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    flipped(talcite::ui::Code::enter);

    ought(settings.get<bool>("appearance", "dropdown"));
    ought(one.menubar()->dropdown());

    // Zapis po OK idzie pulą. Próba czeka, aż plik go ma — spóźniony trafiłby w plik ustawień
    // następnej próby (tak padała pod ASan próba uszkodzonego pliku).
    ought(awaited(loop, [&settings] {
        const std::string text = peeked(settings.where());

        return text.find("\"dropdown\"") != std::string::npos;
    }));
}

// Zmiana ustawień z ekranu przy uszkodzonym pliku: plik zostaje nietknięty, a człowiek dostaje
// komunikat, zamiast dowiedzieć się przy następnym starcie, że zmiana przepadła.
TRIAL("Ekran: zapis ustawień przy uszkodzonym pliku kończy się komunikatem") {
    twa::Settings settings;

    talcite::Loop loop;

    const std::string broken = "{\"panel\": {\"hidden\": tru";

    std::error_code why;

    stdfs::create_directories(settings.where().parent_path(), why);
    std::ofstream{settings.where(), std::ios::binary | std::ios::trunc} << broken;

    same(outcome(loop, settings.read()), std::string{});
    ought(settings.damaged());

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    // Alt+kropka przełącza ukryte i zapisuje.
    talcite::ui::KeyEvent hide{talcite::ui::Key{U'.', talcite::ui::Mods{.alt = true}}};

    ought(one.dispatch(hide));

    ought(opened(loop, one));
    ought(anywhere(one.render({{0, 0}, {80, 24}}), "Cannot write"));

    const std::string kept = peeked(settings.where());

    same(kept, broken);

    stdfs::remove(settings.where(), why);
}
