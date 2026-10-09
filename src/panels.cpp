#include "twa/panels.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/child.hpp"
#include "talcite/choice.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/fs.hpp"
#include "talcite/legenditem.hpp"
#include "talcite/list.hpp"
#include "talcite/listitem.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/menuseparator.hpp"
#include "talcite/message.hpp"
#include "talcite/pixels.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/share.hpp"
#include "talcite/tick.hpp"
#include "twa/codecs.hpp"
#include "twa/layout.hpp"
#include "twa/about.hpp"
#include "twa/help.hpp"
#include "twa/handbook.hpp"
#include "twa/lang.hpp"
#include "twa/carddialog.hpp"
#include "twa/history.hpp"
#include "twa/librarydialog.hpp"
#include "twa/places.hpp"
#include "twa/roster.hpp"
#include "twa/skins.hpp"
#include "twa/preferences.hpp"
#include "twa/searchdialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/sizes.hpp"
#include "cells.hpp"
#include "menus.hpp"
#include "scales.hpp"
#include "dialogs.hpp"
#include "searches.hpp"
#include "promises.hpp"
#include "usermenu.hpp"
#include "libraries.hpp"
#include "mailroom.hpp"
#include "postroom.hpp"
#include "shareroom.hpp"

namespace twa::ui {

namespace {

// Zapis rozmiarów z ustawień (U5). Wartość spoza wykazu to wartość domyślna — zapis z MC.
Sizes sizes_of(const Settings& settings) {
    return Sizes{settings.get<std::string>("panel", "sizes") == "short",
                        settings.get<std::string>("panel", "units") == "1000",
                        settings.get<std::string>("panel", "prefixes") == "norm"};
}

using talcite::ui::Size;

// Ten sam korzeń biblioteki po unormowaniu — wpis w ustawieniach i katalog panelu mogą różnić się
// pisownią (`a/./b`, ukośnik na końcu).
bool same(const std::filesystem::path& left, const std::filesystem::path& right) {
    return left.lexically_normal() == right.lexically_normal();
}

}

// Ekran jak w Midnight Commanderze: pasek menu u góry, dwa panele, wiersz podpowiedzi, wiersz
// polecenia, pasek klawiszy na dole — `layout.c` MC liczy wysokość paneli jako
// `lines - menubar - message - command - keybar`, i to jest ten sam podział. **Legenda jest oknem zewnętrznym, a pasek menu siedzi w niej** — dzięki temu
// rozwinięte menu dostaje wiersze do przedostatniego i nie ma jak zamalować paska klawiszy.
// Napisy w menu i na pasku idą z `Lang` — literałów tu nie ma.
Panels::Panels(Settings& settings, codecs::Readers readers, std::vector<talcite::Seam<shelf::Source>> sources,
               talcite::Seam<talcite::ImageProvider> images)
    : settings_(settings), readers_(std::move(readers)), sources_(std::move(sources)), images_(std::move(images)),
      modals_(std::make_shared<talcite::ui::Modals>()),
      legend_(std::make_shared<talcite::ui::Legend>()),
      menubar_(std::make_shared<talcite::ui::Menubar>()),
      left_(std::make_shared<Panel>()),
      right_(std::make_shared<Panel>()), active_(left_),
      hint_(std::make_shared<talcite::ui::Span>("")),
      command_(std::make_shared<talcite::ui::Field>(0)) {
    menubar_->keys().add(talcite::ui::Key{talcite::ui::Code::f9});

    mailroom_ = std::make_shared<Mailroom>(*this);
    shareroom_ = std::make_shared<Shareroom>(*this);
    postroom_ = std::make_shared<Postroom>(*this);

    // Dwa panele obok siebie: lewy w pudełku, które chce połowy, prawy w pudełku bez życzenia,
    // które bierze resztę — `Row` pyta dzieci po kolei o to, co zostało. Przedtem stał tu własny
    // węzeł `Split` na trzydzieści wierszy; `Box` robi to samo dwoma. Podział stały na pół;
    // suwak jak w MC dojdzie, gdy będzie czym go przestawiać.
    //
    // Pudełka stron pamiętamy (`sides_`): w pudełku stoi panel albo — w trybie szybkiego podglądu
    // czy Info (U6) — widok w jego miejscu, a panel czeka poza drzewem z całym swoim stanem.
    const auto split = std::make_shared<talcite::ui::Row>();
    const auto column = std::make_shared<BottomColumn>();

    sides_[0] = std::make_shared<talcite::ui::Box>([](Size room) { return Size{room.wide / 2, room.high}; });
    sides_[1] = std::make_shared<talcite::ui::Box>();
    quick_ = std::make_shared<QuickView>(images_);
    info_ = std::make_shared<InfoView>();

    sides_[0]->children().add(left_);
    sides_[1]->children().add(right_);
    split->children().add(sides_[0]);
    split->children().add(sides_[1]);

    hint_->role("twa.hint");
    command_->role("twa.command");

    const auto strip = std::make_shared<Strip>();

    strip->children().add(hint_);

    column->children().add(split);
    column->children().add(strip);
    column->children().add(command_);

    menubar_->content(column);
    legend_->content(menubar_);

    // Okno zasłon nad wszystkim: komunikat błędu zakrywa także pasek klawiszy, jak w MC.
    modals_->content(legend_);

    children().add(modals_);

    Menus::penned(*this);
    Menus::legended(*this);

    // Porządek, ukrycie, „tylko półka" i kolumny z ustawień, te same dla obu paneli — od urodzenia,
    // zanim cokolwiek wejdzie; rozwijanie menu od F9 (jak „Drop down menus" w MC) na pasek. Panel
    // ustawień nie zna: dostaje wartości.
    sizes(sizes_of(settings_));

    for (const std::shared_ptr<Panel>& one : {left_, right_}) {
        one->sort(settled(settings_));
        one->hidden(settings_.get<bool>("panel", "hidden"));
        one->only(settings_.get<bool>("shelf", "only"));
        one->columns(settings_.get<std::vector<std::string>>("panel", "columns"),
                     settings_.get<std::vector<std::string>>("shelf", "columns"));
    }

    menubar_->dropdown(settings_.get<bool>("appearance", "dropdown"));

    // Enter na panelu ogłasza się `PickEvent`, jak w przycisku i w pozycji listy talcite. Panel
    // prosi tylko o katalog i nie wie, że katalogi czyta się z dysku; ekran pyta `current()`, co
    // stoi pod wskazaniem, i wchodzi. Uchwyt bierze zdarzenie, bo wyżej nikt na nie nie czeka.
    // Panel w uchwycie **słabo**: uchwyt mieszka w samym panelu, a mocne wskazanie trzymałoby
    // panel przy życiu na zawsze.
    for (const std::shared_ptr<Panel>& one : {left_, right_})
        (void)one->on<talcite::ui::PickEvent>([this, weak = std::weak_ptr<Panel>{one}](talcite::ui::PickEvent&) {
            const std::shared_ptr<Panel> kept = weak.lock();

            if (!kept) return false;

            if (const Place* spot = kept->place()) {
                // Udział z „Ten komputer" idzie drogą adresu — z logowaniem, gdy system odmawia.
                if (spot->group == Place::Group::share)
                    if (const auto share = talcite::fs::addressed(talcite::fs::to_string(spot->where))) {
                        approach(kept, *share);

                        return true;
                    }

                visit(kept, spot->where);
            } else if (const talcite::fs::Entry* held = kept->current()) visit(kept, held->where);

            return true;
        });

    // **Czynny panel to ten, którego tabela ostatnio wzięła ognisko** — jak `current_panel` w MC.
    // Pamiętamy go tu, bo panel bez ogniska wraca do roli `twa.panel` i po fakcie nie ma tego
    // z czego odczytać; a podgląd zabiera ognisko Viewerowi i musi wiedzieć, dokąd je oddać.
    // Panel słabo: tabela jest w panelu, więc mocne wskazanie w jej uchwycie byłoby pętlą.
    for (const std::shared_ptr<Panel>& one : {left_, right_})
        (void)one->table()->on<talcite::ui::FocusEvent>([this, weak = std::weak_ptr<Panel>{one}](talcite::ui::FocusEvent&) {
            if (const std::shared_ptr<Panel> kept = weak.lock()) active_ = kept;

            Menus::governed(*this);

            return false;
        });

    // Wskazanie drugiego panelu mogło się zmienić — widok w miejscu tego panelu patrzy jeszcze raz.
    // Słuchamy na sobie: zdarzenie wędruje od panelu w górę, a panel poza drzewem i tak nie mówi.
    (void)on<PointedEvent>([this](PointedEvent&) {
        looked();

        return false;
    });

    // Klik w nagłówek kolumny (U6): porządek obu paneli i zapis — jak OK w oknie porządku.
    (void)on<SortEvent>([this](SortEvent& what) {
        left_->sort(what.sort());
        right_->sort(what.sort());

        Menus::settle(*this, what.sort());

        return true;
    });

    // Ognisko od urodzenia na lewym panelu — to ustawia też `active_`, przez ten sam uchwyt.
    left_->table()->focus();
}


// „Program ma się skończyć" i „ustawienia obrazu się zmieniły" — **zdarzenia, nie gniazda na
// funkcję**. Ekran nie wie i nie ma wiedzieć, co się z nimi stanie: terminal trzyma `Program`
// i to on go zatrzymuje, on też zna `Term`a, którego trzeba przestawić. Dawniej stało tu pole
// `std::function<void()> quit_` — jedno gniazdo, jeden słuchacz i sprawdzanie pustki przy każdym
// użyciu; zdarzenie nie ma żadnej z tych trzech wad i wędruje w górę drzewa jak każde inne.
//
// `Handler::trigger` jest chroniony, więc wywołać je może tylko `Panels` na sobie; menu i pasek
// klawiszy (`Panels::Menus`) wołają te metody jako klasa zagnieżdżona.
void Panels::quit() {
    QuitEvent what;

    (void)trigger(what);
}

// F3 na pliku: podgląd to osobny ekran, którego panele nie znają — mówimy, **co** człowiek chce
// obejrzeć, a ekran podglądu tworzy i pokazuje ten, kto trzyma ekrany.
void Panels::view(std::filesystem::path where) {
    ViewEvent what{std::move(where)};

    (void)trigger(what);
}

// F4 na pliku: edytor to osobny ekran, którego panele nie znają — mówimy, **co** człowiek chce
// edytować, a ekran edytora tworzy i pokazuje ten, kto trzyma ekrany.
void Panels::edit(std::filesystem::path where) {
    EditEvent what{std::move(where)};

    (void)trigger(what);
}

// Panele stojące w `folder` czytają się na nowo — po zapisie w edytorze, który leży w innym
// korzeniu i o panelach nie wie, po pracy w tle i po poleceniu z menu użytkownika. Pusta droga
// nie znaczy żadnego katalogu, więc nie odświeża nic — także panelu, który jeszcze nigdzie nie był.
//
// **Odświeżenia się sklejają.** F5 na tysiąc plików kończy tysiąc czynności, a każda prosiła
// o odczyt katalogu docelowego — razem ze skanem półki i ważeniem — i przerywała poprzedni. Dziś,
// gdy odczyt tego panelu już biegnie, prośba tylko się zapisuje (`again_`), a po jego końcu idzie
// jeden odczyt za wszystkie, które przyszły w międzyczasie.
void Panels::revisit(const std::filesystem::path& folder) {
    if (folder.empty()) return;

    for (const std::shared_ptr<Panel>& one : {left_, right_}) {
        if (one->where() != folder) continue;

        const std::size_t side = one == right_ ? 1 : 0;

        if (begun_[side] != ended_[side]) {
            again_[side] = true;

            continue;
        }

        visit(one, folder);
    }
}

// Koniec odczytu — udanego, nieudanego albo przerwanego nowszym. Liczy się tylko najnowszy; gdy
// w jego trakcie przyszły prośby o odświeżenie, idzie jeszcze jeden. Nowy odczyt rusza osobną
// obietnicą, a nie stąd: to jest ciąg dalszy obietnicy, którą `visit` by zastąpił.
void Panels::visited(std::size_t side, std::uint64_t which) {
    if (begun_[side] != which) return;

    ended_[side] = which;

    if (!again_[side]) return;

    again_[side] = false;

    tend(talcite::Promise<void>{[](auto resolve, auto) { resolve(); }}.here().then([this, side] {
        const std::shared_ptr<Panel>& one = side == 1 ? right_ : left_;

        visit(one, one->where());
    }),
         {});
}

void Panels::restyle() {
    SetupEvent what;

    (void)trigger(what);
}

// Wejście do katalogu: czytanie idzie w tle, a wynik wraca na pętlę rysującą przez `here()`, bo
// drzewa węzłów wolno dotykać tylko z niej. Obietnicę trzymamy, bo porzucona nigdy by nie
// zadziałała — po jednej na panel, a nowa zastępuje starą: kto weszedł dwa razy, chce drugiego.
// Katalog, którego nie da się przeczytać, zostawia panel tam, gdzie był i pokazuje komunikat —
// z pętli, bo `fail` idzie tą samą drogą co `then`, przez `here()`.
// Katalog na półce dostaje soczewkę: obok odczytu idzie skan półki, na tym samym wątku puli, zaraz
// po odczycie — jedna obietnica, jeden powrót na pętlę, jedno `hold` z obiema rzeczami naraz.
// **Bibliotekę mówi dysk** (`shelf::found`: katalog z `.twa`, od wchodzonego w górę) — na tej samej
// puli, przed odczytem. Przedtem wpisy ze starego spisu w ustawieniach, które `.twa` jeszcze nie
// mają, dostają je (`shelf::migrated`): kilka sprawdzeń istnienia na wejście, a przejście nie
// wyścigu się z pierwszym wejściem. Biblioteka wraca na pętlę razem z odczytem i zostaje przy
// panelu (`shelves_`) — okno karty bierze ją stamtąd, bez dysku. Pojemniki półki ważą się dopiero po
// pokazaniu pozycji (`Scales`), a nowe odwiedziny zdejmują wagi poprzednich razem z ich odczytem.
void Panels::visit(const std::shared_ptr<Panel>& one, std::filesystem::path where) {
    // Pusta ścieżka to „Ten komputer" — `..` z korzenia, odświeżenie i krok po śladzie trafiają tu
    // tą samą drogą co każde wejście. Wskazanie zostaje przy miejscu, z którego przyszliśmy.
    if (where.empty()) {
        const Place* spot = one->place();

        open_computer(one, one->computer() ? (spot != nullptr ? spot->where : std::filesystem::path{}) : one->where());

        return;
    }

    const std::size_t side = one == right_ ? 1 : 0;

    // Zdanie z wiersza podpowiedzi mówi o jednym panelu i schodzi przy jego następnym wejściu.
    if (hinted_ == side) {
        hint_->text({});
        hinted_.reset();
    }

    std::optional<talcite::Promise<void>>& kept = visits_[side];

    struct Read {
        std::vector<talcite::fs::Entry> entries;
        std::vector<shelf::Item> items;
        std::optional<shelf::Library> on;
    };

    const codecs::Readers readers = readers_;
    const codecs::Json json = codecs::json();

    // Poprzednie odwiedziny tego panelu **anulujemy**, a nie tylko porzucamy: porzucone nie
    // wróciłyby na panel, ale ich wykaz i skan półki biegłyby w puli do końca.
    // Numer nadajemy przed anulowaniem poprzednich: ich `finally` biegnie przy anulowaniu od razu
    // i ma już widzieć, że nie są najnowsze.
    const std::uint64_t which = ++begun_[side];
    again_[side] = false;

    dropped(kept);
    dropped(lenses_[side]);
    dropped(proposals_[side]);

    scales_[side].reset();

    kept.emplace(
        shelf::migrated(libraries(settings_), json)
            .then([where, json] { return shelf::found(where, json); })
            .then([where, readers](std::optional<shelf::Library> on) {
                return talcite::fs::list(where).then([where, readers, on](std::vector<talcite::fs::Entry> made) {
                    std::vector<shelf::Item> items = on ? shelf::scanned(where, made, *on, readers) : std::vector<shelf::Item>{};

                    return Read{std::move(made), std::move(items), on};
                });
            })
            .here()
            .then([this, one, where, side](Read made) {
                // Wejście do innego katalogu, nie odświeżenie tego samego — skrzynka pyta tylko wtedy.
                const bool arrived = one->computer() || one->where() != where;

                std::vector<std::filesystem::path> folders;

                for (const shelf::Item& item : made.items)
                    if (!item.size) folders.push_back(item.path);

                shelves_[side] = made.on;

                one->hold(where, std::move(made.entries),
                          made.on ? std::optional{std::move(made.items)} : std::nullopt);

                scales_[side] = std::make_shared<Scales>(one, std::move(folders));
                scales_[side]->start();

                lens(one, made.on);

                if (!made.on) propose(one);

                // Udział sieciowy, w którym byliśmy, staje potem na „Ten komputer" — inaczej, po
                // wyjściu z niego, nie byłoby którędy wrócić bez wpisywania ścieżki.
                if (const std::filesystem::path share = share_of(where); !share.empty()) {
                    std::erase(shares_, share);
                    shares_.insert(shares_.begin(), share);

                    if (shares_.size() > 8) shares_.resize(8);
                }

                Menus::governed(*this);

                placed();

                mailroom_->looked(where, arrived ? Mailroom::Why::arrival : Mailroom::Why::refresh);
            })
            .fail([this, one, where](const std::exception& why) {
                if (cancelled(why)) return;

                // Soczewka zerwana przez te odwiedziny już nie przyjdzie — „liczę" nie może zostać
                // na wierszach, które panel dalej pokazuje.
                if (one->lens_due()) one->judged({});

                failed(*modals_, filled(Lang::instance().get("error", "visit"), {talcite::fs::to_string(where)}) +
                                    "\n" + why.what());
            })
            .finally([this, side, which] { visited(side, which); }));

    kept->start();
}

// **Soczewka** (L4) po wejściu do korzenia biblioteki filmów: plan bez sieci na puli — pamięć zamiast
// źródeł, dysk tylko czytany — i jego wynik na wierszach panelu. Źródła i język z bieżących ustawień,
// bo pamięć pokazuje tylko kandydatów źródeł, które wolno pytać. Następne wejście tego panelu
// zrywa liczenie, jak odczyt katalogu; odświeżenie (Ctrl+R, obserwacja, koniec porządkowania) liczy
// od nowa, a do tego czasu zostają dawne znaczki. W środku biblioteki soczewki nie ma: plan mówi
// o pozycjach z korzenia, a wiersz podkatalogu nie jest pozycją.
void Panels::lens(const std::shared_ptr<Panel>& one, const std::optional<shelf::Library>& on) {
    const std::size_t side = one == right_ ? 1 : 0;

    dropped(lenses_[side]);

    if (!on || !shelf::tidies(on->realm) || on->root.lexically_normal() != one->where().lexically_normal()) return;

    one->lensed();

    const std::weak_ptr<Panel> weak = one;

    lenses_[side].emplace(shelf::reckoned(*on, readers_, searched(settings_, sources_, on->realm), codecs::json())
                              .then([](const shelf::Plan& made) { return shelf::judged(made); })
                              .here()
                              .then([weak](std::vector<shelf::Judgment> made) {
                                  if (const std::shared_ptr<Panel> held = weak.lock()) held->judged(std::move(made));
                              })
                              .fail([weak](const std::exception& why) {
                                  if (cancelled(why)) return;

                                  // Soczewka, której się nie udało policzyć, nic nie mówi — panel
                                  // zostaje bez znaczków, a Alt+U i tak pokaże plan ze zdaniem.
                                  if (const std::shared_ptr<Panel> held = weak.lock()) held->judged({});
                              }));

    lenses_[side]->start();
}

// **Propozycja** (L4): katalog spoza biblioteki, który wygląda na filmy, dostaje zdanie w wierszu
// podpowiedzi — „Wygląda na filmy, pozycji: 214. Alt+U — uporządkuj" — a przy `shelf.recognize = auto`
// od razu staje się biblioteką i dostaje soczewkę. Najpierw tani sprawdzian na tym, co panel już
// przeczytał (`promising`), dopiero potem zajrzenie głębiej na puli (`inspected`), zapamiętane do
// końca sesji, bo katalog na NAS-ie odwiedza się wiele razy. Pozycji jest tyle, ile katalogów i wideo
// w samym katalogu — z listy panelu, bez dysku. Następne wejście tego panelu zrywa zaglądanie, a zdanie
// schodzi jak każde zdanie podpowiedzi. `menu` milczy: biblioteka powstaje tylko z Alt+U.
void Panels::propose(const std::shared_ptr<Panel>& one) {
    const std::size_t side = one == right_ ? 1 : 0;

    dropped(proposals_[side]);

    const std::string how = settings_.get<std::string>("shelf", "recognize");

    if (how == "menu" || one->computer() || !shelf::promising(one->entries())) return;

    const std::filesystem::path where = one->where();

    std::size_t positions = 0;

    for (const talcite::fs::Entry& each : one->entries()) {
        const std::string name = talcite::fs::to_string(each.where.filename());

        if (name.empty() || name.front() == '.' || each.where == above(where)) continue;

        if (each.kind == talcite::fs::Kind::folder || shelf::media(each.where) == shelf::Media::video) ++positions;
    }

    const std::weak_ptr<Panel> weak = one;
    const codecs::Xml xml = readers_.xml;

    const auto known = inspections_.find(where);

    talcite::Promise<shelf::Inspection> looked =
        known != inspections_.end()
            ? talcite::Promise<shelf::Inspection>{[got = known->second](auto resolve, auto) { resolve(got); }}
            : talcite::Promise<shelf::Inspection>{[where, xml](auto resolve, auto) { resolve(shelf::inspected(where, xml)); }};

    proposals_[side].emplace(std::move(looked).here().then(
        [this, weak, side, where, how, positions](shelf::Inspection guess) -> talcite::Promise<void> {
            inspections_[where] = guess;

            const std::shared_ptr<Panel> held = weak.lock();

            if (!held || held->where() != where || guess.realm != shelf::Realm::film)
                return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};

            if (how == "auto")
                return established(where, guess).here().then([this, where](const shelf::Library&) { revisit(where); });

            const Lang& said = Lang::instance();

            hint_->text(filled(said.get("panel", "proposal"),
                               {std::to_string(positions), key_shown(said.get("command", "tidy", "shortcut"))}));
            hinted_ = side;

            return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
        })
        // Biblioteka, której nie dało się założyć (nośnik tylko do odczytu), mówi to w wierszu
        // podpowiedzi — bez okna, bo przy `auto` próbowałaby przy każdym wejściu.
        .fail([this, side](const std::exception& why) {
            if (cancelled(why)) return;

            hint_->text(why.what());
            hinted_ = side;
        }));

    proposals_[side]->start();
}

// **„Ten komputer" w panelu.** Wykaz miejsc idzie z puli (`places`) tą samą drogą co odczyt
// katalogu — obietnica w `visits_`, numer odczytu, anulowanie poprzedniego — a szczegóły nośników
// dochodzą po jednym (`detailed`), każde wprost do panelu. Złączenie szczegółów należy do tej samej
// obietnicy, więc wyjście z „Ten komputer" anuluje także pytania o nośniki, które jeszcze nie wróciły.
void Panels::open_computer(const std::shared_ptr<Panel>& one, std::filesystem::path focus) {
    const std::size_t side = one == right_ ? 1 : 0;

    std::optional<talcite::Promise<void>>& kept = visits_[side];

    const std::uint64_t which = ++begun_[side];
    again_[side] = false;

    dropped(kept);
    dropped(lenses_[side]);
    dropped(proposals_[side]);

    scales_[side].reset();

    const std::weak_ptr<Panel> weak = one;

    kept.emplace(places(libraries(settings_), shares_)
                     .here()
                     .then([this, one, side, weak, focus](std::vector<Place> got) {
                         shelves_[side].reset();

                         one->hold(got, focus);

                         Menus::governed(*this);

                         placed();

                         std::vector<talcite::Promise<void>> details;

                         for (Place& each : got)
                             if (each.group != Place::Group::folder)
                                 details.push_back(detailed(std::move(each)).here().then([weak](Place made) {
                                     if (const std::shared_ptr<Panel> held = weak.lock()) held->detailed(made);
                                 }));

                         return talcite::Promise<void>::all_settled(std::move(details));
                     })
                     .fail([this](const std::exception& why) {
                         if (cancelled(why)) return;

                         failed(*modals_, why.what());
                     })
                     .finally([this, side, which] { visited(side, which); }));

    kept->start();
}

// **Wejście z pamięci** — na starcie i z okna „Przejdź do…": miejsce, które mogło zniknąć od
// ostatniego razu. Szukanie najbliższego istniejącego katalogu idzie na puli, bo pytanie
// o wyłączony udział sieciowy czeka sekundami; panel, który jeszcze nic nie trzyma, mówi przez ten
// czas, dokąd idzie. Gdy trafiamy gdzie indziej, niż proszono, wiersz podpowiedzi mówi dlaczego —
// do następnego wejścia tego panelu. Wejście, które człowiek zrobił w międzyczasie, wygrywa: odpowiedź z puli
// przychodzi wtedy za późno i nic nie robi. Esc porzuca czekanie (`handle`).
void Panels::arrive(const std::shared_ptr<Panel>& one, std::filesystem::path where) {
    const std::size_t side = one == right_ ? 1 : 0;

    if (where.empty()) {
        dropped(arrivals_[side]);
        expected_[side] = false;

        open_computer(one, {});

        return;
    }

    if (!one->computer() && one->where().empty()) one->expect(where);

    const std::uint64_t which = begun_[side];

    dropped(arrivals_[side]);

    expected_[side] = true;

    arrivals_[side].emplace(reached(where)
                                .here()
                                .then([this, one, side, which, where](std::filesystem::path found) {
                                    expected_[side] = false;

                                    if (begun_[side] != which) return;

                                    if (found.empty()) open_computer(one, where);
                                    else visit(one, found);

                                    if (found != where) {
                                        hint_->text(filled(Lang::instance().get("places", "gone"),
                                                           {talcite::fs::to_string(where)}));
                                        hinted_ = side;
                                    }
                                })
                                .fail([this, side, which](const std::exception& why) { stranded(side, which, why); }));

    arrivals_[side]->start();
}

// Droga do miejsca, która odmówiła, zamiast odpowiedzieć: panel przestaje czekać, a zdanie
// o czekaniu schodzi — tak jak przy odpowiedzi. Komunikat tylko wtedy, gdy to wciąż ostatnia droga
// tego panelu.
void Panels::stranded(std::size_t side, std::uint64_t which, const std::exception& why) {
    if (cancelled(why)) return;

    expected_[side] = false;

    if (begun_[side] != which) return;

    if (hinted_ == side) {
        hint_->text({});
        hinted_.reset();
    }

    failed(*modals_, why.what());
}

void Panels::shares(std::vector<std::filesystem::path> given) { shares_ = std::move(given); }

void Panels::went(std::vector<std::filesystem::path> given) { went_ = std::move(given); }

// Panele stanęły gdzie indziej — mówimy, że stanęły, a zapamiętuje ten, kto trzyma stan programu.
void Panels::placed() {
    PlacedEvent what;

    (void)trigger(what);
}

// **„Przejdź do…"**: ścieżka wpisana albo wybrana z historii, także udział `\\serwer\zasób`, którego
// nie da się wyliczyć. Ukośniki w obie strony, bo człowiek pisze, jak mu wygodnie; ścieżka względna
// liczy się od katalogu czynnego panelu, jak w wierszu polecenia. Wejście idzie przez `arrive`, więc
// ścieżka, której nie ma, prowadzi do najbliższej, która jest — z wyjaśnieniem.
void Panels::open_destination() {
    const Lang& said = Lang::instance();

    const std::filesystem::path here = active_->where();

    const auto asked = std::make_shared<Destination>(said.get("destination", "title"), said.get("destination", "prompt"),
                                                     here.empty() ? std::string{} : talcite::fs::to_string(here), went_);
    const std::weak_ptr<Destination> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (!one || !one->changed()) return false;

        // Adres udziału — `\\NAS\filmy`, `//NAS/filmy`, `smb://NAS/filmy`, z IP i z użytkownikiem —
        // idzie do historii w zapisie systemu i drogą udziału, nie ścieżki: ścieżka `smb://`
        // po unormowaniu traci ukośnik.
        if (const auto share = talcite::fs::addressed(one->value())) {
            went_to(talcite::fs::from_string(talcite::fs::written(*share)));
            approach(active_, *share);

            return false;
        }

        std::filesystem::path wanted = talcite::fs::from_string(one->value());

        wanted.make_preferred();

        if (wanted.is_relative() && !active_->where().empty()) wanted = active_->where() / wanted;

        wanted = wanted.lexically_normal();

        // `kat/..` daje po unormowaniu ukośnik na końcu — ten sam katalog, ale inna ścieżka panelu.
        if (!wanted.has_filename() && wanted.has_relative_path()) wanted = wanted.parent_path();

        went_to(wanted);

        arrive(active_, wanted);

        return false;
    });

    modals_->open(asked);
}

// Historia „Przejdź do…": najnowsze na górze, bez powtórzeń, dwadzieścia.
void Panels::went_to(std::filesystem::path where) {
    std::erase(went_, where);
    went_.insert(went_.begin(), std::move(where));

    if (went_.size() > 20) went_.resize(20);
}

// **Wejście do udziału** (U4) — z „Przejdź do…", z historii i z „Ten komputer". Sam serwer daje
// wykaz udziałów do wyboru; udział — miejsce, do którego da się wejść (`arrive`, więc katalog,
// którego w udziale nie ma, prowadzi do najbliższego, który jest). Odmowa logowania otwiera okno
// logowania, każda inna — komunikat po ludzku. Pytanie idzie na puli, a wiersz podpowiedzi mówi,
// dokąd łączymy, bo serwer, który śpi albo go nie ma, odpowiada po sekundach. Esc porzuca czekanie,
// a wejście, które człowiek zrobił w międzyczasie, wygrywa — jak przy `arrive`.
void Panels::approach(const std::shared_ptr<Panel>& one, talcite::fs::Share share) {
    const std::size_t side = one == right_ ? 1 : 0;
    const std::uint64_t which = begun_[side];

    dropped(approaches_[side]);

    hint_->text(filled(Lang::instance().get("share", "reaching"), {talcite::fs::written(share)}));
    hinted_ = side;
    expected_[side] = true;

    // Koniec czekania: podpowiedź schodzi, chyba że w międzyczasie powiedziano coś nowego.
    const auto waited = [this, side] {
        if (hinted_ == side) {
            hint_->text({});
            hinted_.reset();
        }
    };

    if (share.name.empty()) {
        approaches_[side].emplace(talcite::fs::shares(share).here().then(
            [this, one, side, which, share, waited](talcite::fs::Offered got) {
                expected_[side] = false;

                if (begun_[side] != which) return;

                waited();

                if (got.refused == talcite::fs::Refused::login) {
                    ask_login(one, share, {});
                } else if (got.refused != talcite::fs::Refused::none) {
                    failed(*modals_, refusal(got.refused, share, got.told));
                } else if (got.names.empty()) {
                    failed(*modals_, filled(Lang::instance().get("share", "list", "empty"), {talcite::fs::written(share)}));
                } else {
                    pick_share(one, share, std::move(got.names));
                }
            }).fail([this, side, which](const std::exception& why) { stranded(side, which, why); }));
    } else {
        approaches_[side].emplace(talcite::fs::reach(share).here().then(
            [this, one, side, which, share, waited](talcite::fs::Reached got) {
                expected_[side] = false;

                if (begun_[side] != which) return;

                waited();

                if (got.refused == talcite::fs::Refused::login) ask_login(one, share, {});
                else if (got.refused != talcite::fs::Refused::none) failed(*modals_, refusal(got.refused, share, got.told));
                else arrive(one, got.where);
            }).fail([this, side, which](const std::exception& why) { stranded(side, which, why); }));
    }

    approaches_[side]->start();
}

// Wykaz udziałów serwera — okno listy ekranów z innym tytułem; wybrany udział idzie do historii
// i dalej drogą udziału.
void Panels::pick_share(const std::shared_ptr<Panel>& one, talcite::fs::Share server, std::vector<std::string> names) {
    const auto asked = std::make_shared<Roster>(
        filled(Lang::instance().get("share", "list", "title"), {talcite::fs::written(server)}), names, 0);
    const std::weak_ptr<Roster> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>(
        [this, weak, one, server, names = std::move(names)](talcite::ui::CloseEvent&) {
            const auto held = weak.lock();

            if (!held || !held->which() || *held->which() >= names.size()) return false;

            talcite::fs::Share chosen = server;

            chosen.name = names[*held->which()];

            went_to(talcite::fs::from_string(talcite::fs::written(chosen)));
            approach(one, chosen);

            return false;
        });

    modals_->open(asked);
}

// **Okno logowania** i połączenie z podanym. Hasło idzie prosto do `connect` i nie zostaje ani
// w oknie, ani tutaj; zła para wraca do tego samego okna z odmową nad polami i z wpisanym
// użytkownikiem. Udział bez nazwy to logowanie do samego serwera — po nim wykaz udziałów od nowa,
// z osobnego zadania, bo ciąg dalszy nie może zastąpić obietnicy, której jest ogniwem.
void Panels::ask_login(const std::shared_ptr<Panel>& one, talcite::fs::Share share, std::string trouble) {
    talcite::fs::Share root = share;

    root.rest.clear();

    const auto asked = std::make_shared<ShareLogin>(talcite::fs::written(root), share.user,
                                                    talcite::fs::keeps_logins(), trouble);
    const std::weak_ptr<ShareLogin> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([this, weak, one, share](talcite::ui::CloseEvent&) {
        const auto held = weak.lock();

        if (!held) return false;

        std::optional<Login> got = held->taken();

        if (!got) return false;

        const std::size_t side = one == right_ ? 1 : 0;
        const std::uint64_t which = begun_[side];

        talcite::fs::Share given = share;

        given.user = got->user;

        dropped(approaches_[side]);

        hint_->text(filled(Lang::instance().get("share", "reaching"), {talcite::fs::written(given)}));
        hinted_ = side;
        expected_[side] = true;

        approaches_[side].emplace(
            talcite::fs::connect(share, std::move(got->user), std::move(got->password), got->remember)
                .here()
                .then([this, one, side, which, given](talcite::fs::Reached made) {
                    expected_[side] = false;

                    if (begun_[side] != which) return;

                    if (hinted_ == side) {
                        hint_->text({});
                        hinted_.reset();
                    }

                    if (made.refused == talcite::fs::Refused::login) {
                        ask_login(one, given, refusal(made.refused, given, made.told));
                    } else if (made.refused != talcite::fs::Refused::none) {
                        failed(*modals_, refusal(made.refused, given, made.told));
                    } else if (given.name.empty()) {
                        tend(talcite::Promise<void>{[](auto resolve, auto) { resolve(); }}.here().then(
                                 [this, one, given] { approach(one, given); }),
                             {});
                    } else {
                        arrive(one, made.where);
                    }
                })
                .fail([this, side, which](const std::exception& why) { stranded(side, which, why); }));

        talcite::fs::wiped(got->password);

        approaches_[side]->start();

        return false;
    });

    modals_->open(asked);
}

// Czynność pod opieką ekranu: obietnica trzymana, bo porzucona nigdy by nie zadziałała; po niej —
// dobrze czy źle — panele stojące w dotkniętym katalogu czytają się na nowo, bo skopiowane pół
// pliku też jest na dysku. Komunikat o błędzie zostawiamy wołającemu — tylko on wie, co próbował
// zrobić. Pusty `touched` to czynność poza katalogami paneli (zapis ustawień): nie ma czego czytać
// na nowo, a panel jeszcze nigdzie nie stojący też ma pustą drogę.
//
// `Promise` nie mówi, czy już przeszła, i to jest decyzja talcite: gdyby mówiła, dałoby się napisać
// „sprawdź, potem działaj". Obietnica **popycha** — zaznacza się skończoną w swoim `finally` —
// a skończone przycina następne `tend`. Nie samo `finally`: ciąg dalszy, który usuwałby własną
// obietnicę, niszczyłby ogniwo w środku jego własnego biegu.
//
// Dawniej była tu klasa `Chores`, która trzymała osobno czynność i ogon, żeby anulować czynność
// (`stop()`, bez ani jednego wołającego). Od kroku 6c talcite anulowanie ogona dochodzi do źródła,
// więc wystarcza jedna obietnica; anulowanie wróci jako `Panels::cancel()`, gdy powstanie okno
// postępu.
void Panels::tend(talcite::Promise<void> work, std::filesystem::path touched) {
    std::erase_if(chores_, [](const Chore& one) { return *one.done; });

    const auto done = std::make_shared<bool>(false);

    talcite::Promise<void> kept = work.finally([this, touched, done] {
        *done = true;

        revisit(touched);
    });

    kept.start();

    chores_.push_back(Chore{std::move(kept), done});
}

// Biblioteka zdjęta ze spisu na stronie `Libraries` przestaje być biblioteką także na dysku: dostaje
// znacznik zapomnienia (`forgotten`), bo inaczej `found` dalej by ją widziało. Historia zostaje —
// ponowne założenie wraca z nią. Po zapisie czynny panel czyta się na nowo, żeby soczewka zgasła.
void Panels::unlisted(const std::vector<shelf::Library>& before) {
    const std::vector<shelf::Library> now = libraries(settings_);
    const codecs::Json json = codecs::json();

    talcite::Promise<void> work = after_library_writes();

    bool any = false;

    for (const shelf::Library& one : before)
        if (std::none_of(now.begin(), now.end(), [&one](const shelf::Library& mine) { return same(mine.root, one.root); })) {
            work = work.then([root = one.root, json] { return shelf::forgotten(root, json); });
            any = true;
        }

    if (!any) return;

    library_written(work);

    tend(work.here()
             .then([this] { visit(active_, active_->where()); })
             .fail([this](const std::exception& why) {
                 if (cancelled(why)) return;

                 failed(*modals_, why.what());
             }),
         {});
}

// **Zapisy opisu biblioteki idą po kolei, w porządku czynności człowieka.** OK w oknie biblioteki,
// a zaraz potem Forget, dawały dwa zapisy `library.json` na puli naraz — i wygrywał ten, który
// później doszedł do dysku, a nie ten, który człowiek zrobił później: biblioteka zapomniana wracała.
// Każdy następny zapis czeka więc na poprzedni, udany czy nie (`all_settled`).
talcite::Promise<void> Panels::after_library_writes() const {
    if (!library_writes_.has_value()) return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};

    return talcite::Promise<void>::all_settled(talcite::Promise<void>{*library_writes_});
}

void Panels::library_written(const talcite::Promise<void>& write) { library_writes_.emplace(write); }

// Pomoc pod F1 — **okno, nie kartka**, więc idzie drogą okna opcji, a nie podglądu: nowa zasłona
// przy każdym otwarciu, `modals_->open`, i tyle. Panele, menu i pasek klawiszy zostają na miejscu
// i widać je spod okna.
//
// Nowa przy każdym otwarciu, nie jedna trzymana na stałe: treść składa się z `Lang`, a język
// zmienia się w opcjach bez ponownego uruchomienia — okno trzymane w polu mówiłoby dalej po
// staremu.
void Panels::open_help() { modals_->open(std::make_shared<Help>()); }

// Okno „O programie" z szwem obrazów: logo czyta się z pliku dopiero teraz i rysuje zawsze, tak
// dobrze, jak pozwala terminal — o tym decyduje talcite.
void Panels::open_about() { modals_->open(std::make_shared<About>(images_)); }

// `Library settings`: rozpoznanie na puli — przez `fs::list`, żeby iść tą samą drogą co
// odwiedziny — i biblioteka tego korzenia z dysku (`found`, o ile to ten sam korzeń), potem okno
// z gotowym zgadnięciem i wpisem, który już jest. Okno oddaje wartość, a **prawdę pisze ekran na
// dysku**: po OK `.twa` z tym, co stoi w polach (`founded` — na istniejącej bibliotece to zmiana,
// historia zostaje), po Forget znacznik zapomnienia (`forgotten` — historii też nie rusza). Spis
// znanych korzeni w ustawieniach idzie za tym: wpis tego korzenia wypada i po OK wchodzi na nowo.
// Dopiero po zapisie katalog czynnego panelu idzie na nowo, żeby soczewka pokazała się (albo znikła)
// od razu. Puste `root` to katalog czynnego panelu; strona `Libraries` w opcjach prosi o to samo
// z korzeniem wpisu.
void Panels::open_library(std::filesystem::path root) {
    // Na „Ten komputer" korzeniem jest miejsce pod wskazaniem — bez niego nie ma czego zakładać.
    if (root.empty() && active_->computer()) {
        const Place* spot = active_->place();

        if (spot == nullptr) return;

        root = spot->where;
    }

    if (root.empty()) root = active_->where();

    const codecs::Xml xml = readers_.xml;

    // Obietnicę trzeba trzymać: ogniwa należą do obietnicy zwróconej z `then`, a gdy ta ginie,
    // giną z nią — jak przy odwiedzinach w `visits_`. Poprzednie rozpoznanie anulujemy, jak tam.
    dropped(inspection_);

    const codecs::Json json = codecs::json();

    inspection_.emplace(
        talcite::fs::list(root)
        .then([root, xml](std::vector<talcite::fs::Entry>) { return shelf::inspected(root, xml); })
        .then([root, json](shelf::Inspection guess) {
            return shelf::found(root, json).then([root, guess](std::optional<shelf::Library> on) {
                return std::pair{guess, on && same(on->root, root) ? on : std::nullopt};
            });
        })
        .here()
        .then([this, root, json](std::pair<shelf::Inspection, std::optional<shelf::Library>> made) {
            const auto dialog = std::make_shared<LibraryDialog>(root, made.first, made.second);
            const std::weak_ptr<LibraryDialog> weak = dialog;

            (void)dialog->on<talcite::ui::CloseEvent>([this, weak, root, json](talcite::ui::CloseEvent&) {
                const auto kept = weak.lock();

                if (!kept || !kept->changed()) return false;

                std::vector<shelf::Library> list = libraries(settings_);

                std::erase_if(list, [&root](const shelf::Library& one) { return same(one.root, root); });

                if (!kept->forgotten()) list.push_back(kept->value());

                set_libraries(settings_, list);
                Menus::stored(*this);

                talcite::Promise<void> written =
                    after_library_writes().then([forgot = kept->forgotten(), value = kept->value(), root, json] {
                        return forgot ? shelf::forgotten(root, json) : shelf::founded(value, json);
                    });

                library_written(written);

                tend(written.here()
                         .then([this] { visit(active_, active_->where()); })
                         .fail([this](const std::exception& why) {
                             if (cancelled(why)) return;

                             failed(*modals_, why.what());
                         }),
                     {});

                return false;
            });

            modals_->open(dialog);
        })
        .fail([this, root](const std::exception& why) {
            if (cancelled(why)) return;

            failed(*modals_, filled(Lang::instance().get("error", "visit"), {talcite::fs::to_string(root)}) +
                                "\n" + why.what());
        }));

    inspection_->start();
}

// Okno karty pozycji pod wskazaniem czynnego panelu (`Command → Card…`, Alt+C). Bez pozycji —
// `..`, plik nierozpoznany, katalog poza półką — nic: nie ma o czym mówić. Okno dostaje pozycję,
// półkę (układ do zapisu) i szew XML, a dysku przy otwarciu nie czyta. Po zapisie NFO katalog czyta
// się na nowo, żeby panel pokazał opis z pliku, a nie z nazwy.
void Panels::open_card() {
    const shelf::Item* item = active_->item();

    if (item == nullptr) return;

    const std::optional<shelf::Library>& on = shelves_[active_ == right_ ? 1 : 0];

    if (!on.has_value()) return;

    // Bez źródeł (pusta lista dziedziny w `metadata`) karta sama chowa szukanie w sieci.
    const auto made = std::make_shared<CardDialog>(*item, *on, readers_.xml, searched(settings_, sources_, on->realm), images_);
    const std::weak_ptr<CardDialog> weak = made;

    (void)made->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        if (const auto kept = weak.lock(); kept && kept->changed()) visit(active_, active_->where());

        return false;
    });

    modals_->open(made);
}

// Okno opcji. Wykazy skórek i języków leżą na dysku, więc czyta je pula (`skins::all`,
// `Lang::all`), a okno otwiera się dopiero z gotowymi (`Offers`) — samo niczego nie czyta.
//
// Ekran nie odróżnia OK od Cancel po samym zamknięciu, więc pyta okno (`changed`); po Cancel nie
// ma czego zakładać, bo magazyn się nie zmienił. **Zmiany nakłada ekran**: okno czyta ustawienia,
// a pisze tylko wtedy, gdy ekran każe mu to zrobić do swojego `Settings&` (`apply`). Skórka
// czyta się na puli i zakłada, gdy przyjdzie (`skins::read` i korzeń); **nowy język** tak samo
// (`Lang::read`), a gdy już mówi, ekran składa od nowa to, co ze słów zbudował raz: pasek menu,
// pasek klawiszy i przesianie obu paneli (nagłówki, wiersz stanu). Dopiero gdy oba odczyty się
// rozstrzygną, mówimy `PreferencesEvent`, bo `Program` stroi pozostałe ekrany (`tune`) skórką,
// którą noszą panele, a one składają wtedy swoje paski z bieżącego `Lang`. Języka, którego nie da
// się wczytać, nie ma — `Lang` zostaje przy dawnych słowach, a komunikat mówi, czego zabrakło.
// Barwność i znaki mieszkają w `Setup` biblioteki, którego ekran nie zna, więc mówimy, **co się
// stało** (`restyle`), a `Program` składa `Setup` od nowa. Skórki, której nie da się wczytać, nie
// zakładamy — zostaje komunikat z `what()`, który nazywa plik; w pliku ustawień nazwa zostaje, bo
// tak człowiek postanowił, a przy następnym starcie program spadnie na wbudowaną. Gdy okno
// zamknęło się, bo strona bibliotek prosiła o okno biblioteki (`shelved`), to okno otwiera się na
// końcu — z listą już po zmianach. Wołający może wskazać stronę, na której okno staje (U2: „Wpisz
// klucz…" z okna planu otwiera od razu Klucze).
void Panels::open_options(std::string section) {
    const auto offers = std::make_shared<Offers>();

    for (const talcite::Seam<shelf::Source>& one : sources_) {
        if (serves(one.provider(), shelf::Realm::film)) offers->films.emplace_back(one.provider().id());
        if (serves(one.provider(), shelf::Realm::music)) offers->music.emplace_back(one.provider().id());
    }

    talcite::Promise<void> skins =
        skins::all().then([offers](std::vector<std::string> made) { offers->skins = std::move(made); });
    talcite::Promise<void> languages =
        Lang::named().then([offers](std::vector<Spoken> made) { offers->languages = std::move(made); });

    // Wykaz skórek albo języków, który się nie przeczytał, nie zamyka drogi do opcji: okno otwiera się
    // z tym, co przyszło (`all_settled`), a nie wcale.
    tend(talcite::Promise<void>::all_settled(std::move(skins), std::move(languages))
             .here()
             .then([this, offers, section] {
                 const std::string colored = settings_.get<std::string>("appearance", "colors");
                 const std::string lettered = settings_.get<std::string>("appearance", "glyphs");
                 const std::string pictured = settings_.get<std::string>("appearance", "pictures");
                 const std::string spoken = settings_.get<std::string>("appearance", "language");

                 const auto made = std::make_shared<Preferences>(settings_, std::move(*offers));
                 const std::weak_ptr<Preferences> weak = made;

                 if (!section.empty()) made->show(section);

                 (void)made->on<talcite::ui::CloseEvent>([this, weak, colored, lettered, pictured,
                                                          spoken](talcite::ui::CloseEvent&) {
                     const auto kept = weak.lock();

                     if (!kept || !kept->changed()) return false;

                     const std::vector<shelf::Library> before = libraries(settings_);

                     kept->apply(settings_);

                     unlisted(before);

                     Menus::stored(*this);

                     const Settings& now = settings_;

                     // Opcje dotyczą też ekranów, których panele nie znają — edytora na liście
                     // ekranów. Mówimy, że zatwierdzono, gdy skórka i język już są (albo wiadomo, że
                     // ich nie będzie); kto trzyma ekrany, ten je stroi. Każdy odczyt zgłasza swój
                     // kłopot sam, a złączenie czeka na oba, jakkolwiek się skończą.
                     const auto noted = [this](const std::exception& why) {
                         if (!cancelled(why)) failed(*modals_, why.what());
                     };

                     talcite::Promise<void> dressed = skins::read(now.get<std::string>("appearance", "skin"))
                                                          .here()
                                                          .then([this](talcite::ui::Skin worn) { skin(std::move(worn)); })
                                                          .fail(noted);

                     const std::string language = now.get<std::string>("appearance", "language");

                     talcite::Promise<void> worded =
                         language == spoken ? talcite::Promise<void>{[](auto resolve, auto) { resolve(); }}
                                            : Lang::instance()
                                                  .read(language)
                                                  .here()
                                                  .then([this] {
                                                      menubar_->clear();
                                                      Menus::penned(*this);
                                                      Menus::legended(*this);
                                                      Menus::governed(*this);

                                                      for (const std::shared_ptr<Panel>& one : {left_, right_})
                                                          one->reword();
                                                  })
                                                  .fail(noted);

                     tend(talcite::Promise<void>::all_settled(std::move(dressed), std::move(worded))
                              .here()
                              .then([this] {
                                  PreferencesEvent what;

                                  (void)trigger(what);
                              }),
                          {});

                     if (now.get<std::string>("appearance", "colors") != colored ||
                         now.get<std::string>("appearance", "glyphs") != lettered ||
                         now.get<std::string>("appearance", "pictures") != pictured)
                         restyle();

                     // Przełączniki i kolumny z ustawień na oba panele — inaczej strona `Panel`
                     // w opcjach działałaby dopiero po ponownym uruchomieniu. Nowe kolumny panel
                     // przesiewa sam, katalogu nie czyta na nowo.
                     // Zapis rozmiarów (U5) jest wspólny dla całego programu; panele przesiewają
                     // się po zmianie, a ramka podglądu bierze go przy następnej zapowiedzi.
                     const Sizes was = sizes();
                     const Sizes wanted = sizes_of(now);

                     sizes(wanted);

                     const bool resized = was.brief != wanted.brief || was.thousand != wanted.thousand || was.norm != wanted.norm;

                     for (const std::shared_ptr<Panel>& one : {left_, right_}) {
                         if (resized) one->reword();

                         one->hidden(now.get<bool>("panel", "hidden"));
                         one->only(now.get<bool>("shelf", "only"));
                         one->columns(now.get<std::vector<std::string>>("panel", "columns"),
                                      now.get<std::vector<std::string>>("shelf", "columns"));
                     }

                     menubar_->dropdown(now.get<bool>("appearance", "dropdown"));
                     shareroom_->autostart(now.get<bool>("share", "autostart"));
                     shareroom_->sieved(share::sieve_of(now));

                     if (const std::optional<std::filesystem::path>& root = kept->shelved(); root.has_value())
                         open_library(*root);

                     return false;
                 });

                 modals_->open(made);
             }),
         {});
}

// F2: menu użytkownika — w `usermenu.cpp`.
void Panels::open_user_menu() {
    // Polecenia podręcznika biegną w katalogu panelu; „Ten komputer" katalogiem nie jest.
    if (active_->computer()) return;

    UserMenu::open(*this);
}

// F10 kończy z każdego miejsca — także wtedy, gdy ognisko siedzi w wierszu polecenia, który klawiszy
// funkcyjnych nie bierze. Tab przechodzi na drugi panel, jak w MC — bez wędrówki po wszystkim, co
// ognisko bierze: wiersz polecenia dostaje je inaczej. Oba dochodzą tu dopiero wtedy, gdy nikt niżej
// klawisza nie wziął, więc otwarte menu Tab i F10 dalej dostaje pierwsze.
bool Panels::handle(talcite::ui::KeyEvent& what) {
    // Alt+F1 i Alt+F2 — „Ten komputer" w lewym i prawym panelu, jak wybór dysku w Farze. Klawisz
    // stały, nie z `Lang`, bo mówi o stronie, a nie o czynności. Panel dostaje też ognisko.
    if (what.mods().alt && !what.mods().ctrl &&
        (what.key().code() == talcite::ui::Code::f1 || what.key().code() == talcite::ui::Code::f2)) {
        const std::shared_ptr<Panel>& one = what.key().code() == talcite::ui::Code::f1 ? left_ : right_;

        shown(one);
        one->table()->focus();

        visit(one, {});

        return true;
    }

    // „Przejdź do…" pod skrótem z `Lang`, jak karta i porządkowanie.
    if (struck(Lang::instance().get("panel", "destination", "shortcut"), what.key())) {
        open_destination();

        return true;
    }

    // Esc porzuca czekanie na miejsce z pamięci (`arrive`) i odczyt, który jeszcze biegnie — panel
    // zostaje tam, gdzie był, a panel, który nie był jeszcze nigdzie, staje na „Ten komputer".
    if (what.key() == talcite::ui::Code::escape && !what.mods().alt && !what.mods().ctrl) {
        const std::size_t side = active_ == right_ ? 1 : 0;

        if (expected_[side] || begun_[side] != ended_[side]) {
            dropped(arrivals_[side]);
            dropped(approaches_[side]);
            dropped(visits_[side]);

            expected_[side] = false;

            if (!active_->computer() && active_->where().empty()) open_computer(active_, {});

            return true;
        }
    }

    // Ctrl+R odświeża czynny panel — jak `Rescan` w menu, bo to ta sama czynność.
    if (what.key().letter() == U'r' && what.mods().ctrl && !what.mods().alt) {
        visit(active_, active_->where());

        return true;
    }

    // **Alt+kropka** przełącza ukryte pliki — tak ma to MC (`ShowHidden = alt-dot`), a Ctrl+H
    // nie ma jak: na terminalu to ten sam bajt, co Backspace, i dochodzi jako Backspace.
    // W MC to jedno ustawienie na oba panele, nie cecha panelu, więc przestawiamy oba i zapisujemy.
    if (what.key().letter() == U'.' && what.mods().alt && !what.mods().ctrl) {
        Settings& settings = settings_;

        const bool wanted = !settings.get<bool>("panel", "hidden");

        settings.set("panel", "hidden", wanted);
        Menus::stored(*this);

        for (const std::shared_ptr<Panel>& one : {left_, right_}) one->hidden(wanted);

        return true;
    }

    // Alt+strzałka chodzi po śladzie wędrówki panelu, jak w MC. Ślad wie, gdzie panel był;
    // czytanie katalogu należy do ekranu, więc przestawiamy numer i wchodzimy tam, gdzie każe.
    // Katalog, którego już nie ma, zostawia numer przestawiony — ślad jest zapisem wędrówki,
    // a nie obietnicą, że wszystko dalej stoi.
    if (what.mods().alt && !what.mods().ctrl) {
        const talcite::ui::Code code = what.key().code();

        if (code == talcite::ui::Code::up || code == talcite::ui::Code::down) {
            Trail& trail = active_->trail();

            if (trail.step(code == talcite::ui::Code::up ? -1 : 1))
                visit(active_, *trail.current());

            return true;
        }
    }

    // **Karta pod skrótem z `Lang`** — klawisz własny twa, więc mówi językiem człowieka: Alt+C
    // po angielsku, Alt+K po polsku. Stoi za klawiszami MC, więc skrót, który by w któryś z nich
    // trafił, przegrywa — i próba skrótu w danym języku to wychwytuje. Pytamy przy każdym klawiszu:
    // wpis jest krótki, a język przestawia się w opcjach bez ponownego uruchomienia.
    if (struck(Lang::instance().get("command", "card", "shortcut"), what.key())) {
        open_card();

        return true;
    }

    // Uporządkuj — skrót z `Lang` tak samo jak karta: Alt+T po angielsku, Alt+U po polsku.
    if (struck(Lang::instance().get("command", "tidy", "shortcut"), what.key())) {
        open_tidy();

        return true;
    }

    // Cofnij i ponów na bibliotece pod aktywnym panelem: Ctrl+Z i Ctrl+Y, też z `Lang`.
    if (struck(Lang::instance().get("command", "undo", "shortcut"), what.key())) {
        undo_library();

        return true;
    }

    if (struck(Lang::instance().get("command", "redo", "shortcut"), what.key())) {
        redo_library();

        return true;
    }

    // `+`, `-`, `*` jak w MC: zaznacz po wzorcu, odznacz po wzorcu, odwróć. Dochodzą tu tylko
    // wtedy, gdy ognisko ma tabela — wiersz polecenia bierze je jako litery.
    if (!what.mods().ctrl && !what.mods().alt && active_->table()->focused()) {
        switch (what.key().letter()) {
            case U'+': Menus::selecting(*this, true); return true;
            case U'-': Menus::selecting(*this, false); return true;
            case U'*': active_->invert(); return true;
            default: break;
        }
    }

    // Tab przy widoku w miejscu drugiego panelu przenosi ognisko do widoku (przewijanie podglądu,
    // jak w MC), a drugi Tab wraca do panelu, za którego wskazaniem widok idzie.
    if (what.key() == talcite::ui::Code::tab) {
        const std::size_t other = active_ == right_ ? 0 : 1;

        if (looks_[other] == Look::listing) {
            (other == 0 ? left_ : right_)->table()->focus();

            return true;
        }

        const talcite::ui::Node* focused = focused_node();

        if (focused != nullptr && watched(*focused)) active_->table()->focus();
        else if (looks_[other] == Look::quick) quick_->enter();
        else info_->enter();

        return true;
    }

    return Root::handle(what);
}

// **Tryb strony (U6)**: w pudełku strony staje panel, szybki podgląd albo Info. Widok jest jeden
// naraz, jak w MC — widok po drugiej stronie wraca wtedy do listy, bo patrzyłby na siebie. Panel
// zdjęty z drzewa niczego nie traci: ślad, porządek, zaznaczenia i treść czekają w nim samym,
// a odświeżenia z dysku dochodzą do niego jak zawsze. Czynny panel nie może zniknąć pod widokiem,
// więc ognisko idzie wtedy na drugi panel — tak robi MC przy `Quick view` z menu czynnej strony.
// Gdzie stoi demon udostępniania — dla prób; program znajduje go sam.
void Panels::sharing_at(std::filesystem::path runtime, std::optional<talcite::Command> daemon) {
    shareroom_->at(std::move(runtime), std::move(daemon));
}

void Panels::look(std::size_t side, Look how) {
    if (side > 1 || looks_[side] == how) return;

    const std::size_t other = 1 - side;
    const std::shared_ptr<Panel>& mine = side == 0 ? left_ : right_;
    const std::shared_ptr<Panel>& theirs = side == 0 ? right_ : left_;

    if (how != Look::listing && looks_[other] != Look::listing) look(other, Look::listing);

    const talcite::ui::Node* focused = focused_node();
    const bool inside = focused != nullptr && watched(*focused);

    std::shared_ptr<talcite::ui::Node> put = mine;

    if (how == Look::quick) put = quick_;
    else if (how == Look::info) put = info_;

    sides_[side]->children().clear();
    sides_[side]->children().add(put);

    looks_[side] = how;

    // Zdjęty widok mógł mieć ognisko; czynny panel mógł zostać przykryty.
    if (how != Look::listing && active_ == mine) theirs->table()->focus();
    else if (inside || focused_node() == nullptr) active_->table()->focus();

    looked();
}

// Panel, który ma dostać ognisko albo treść na oczach człowieka, wraca na swoją stronę.
void Panels::shown(const std::shared_ptr<Panel>& one) {
    const std::size_t side = one == left_ ? 0 : 1;

    if (looks_[side] != Look::listing) look(side, Look::listing);
}

// Widok po jednej stronie idzie za wskazaniem panelu po drugiej.
void Panels::looked() {
    for (std::size_t side = 0; side < 2; ++side) {
        if (looks_[side] == Look::listing) continue;

        const Pointed seen = (side == 0 ? right_ : left_)->pointed();

        if (looks_[side] == Look::quick) quick_->look(seen);
        else info_->look(seen);
    }
}

// Czy węzeł leży w widoku, który stoi teraz w miejscu panelu.
bool Panels::watched(const talcite::ui::Node& one) const {
    for (const talcite::ui::Handler* at = &one; at != nullptr; at = at->parent())
        if (at == quick_.get() || at == info_.get()) return true;

    return false;
}

// **Przedrostek Ctrl+X, jak w MC** (`mc.default.keymap`: `PanelQuickView = q`, `PanelInfo = i`
// pod `ctrl-x`). Klawisz po przedrostku należy do przedrostka, nie do ogniska — dlatego tu,
// w `foresee`, zanim zobaczy go panel, który literę wziąłby do szukania. Przedrostek trwa jeden
// klawisz: litera robi swoje, Esc i każdy inny klawisz tylko go porzuca. Wiersz podpowiedzi mówi,
// że czekamy. Przy otwartym oknie przedrostka nie ma — okno ma własne klawisze.
bool Panels::foresee(talcite::ui::KeyEvent& what) {
    const talcite::ui::Mods mods = what.mods();

    if (prefixed_) {
        prefixed_ = false;

        hint_->text(unhinted_);

        const char32_t letter = what.key().letter();
        const std::size_t other = active_ == left_ ? 1 : 0;

        if (letter == U'q' || letter == U'Q')
            look(other, looks_[other] == Look::quick ? Look::listing : Look::quick);
        else if (letter == U'i' || letter == U'I')
            look(other, looks_[other] == Look::info ? Look::listing : Look::info);

        return true;
    }

    if (mods.ctrl && !mods.alt && (what.key().letter() == U'x' || what.key().letter() == U'X') &&
        modals_->current() == nullptr) {
        prefixed_ = true;
        unhinted_ = hint_->text();

        hint_->text(talcite::ui::to_string(talcite::ui::Key{U'x', talcite::ui::Mods{.ctrl = true}}) + "…");

        return true;
    }

    return false;
}

}
