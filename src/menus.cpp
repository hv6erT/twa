#include "menus.hpp"
#include "mailroom.hpp"
#include "shareroom.hpp"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/choice.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/fs.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/menuseparator.hpp"
#include "talcite/row.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "twa/settings.hpp"
#include "dialogs.hpp"
#include "bars.hpp"
#include "promises.hpp"

// Pasek menu, pasek klawiszy i okienka czynności ekranu paneli. Wszystko to statyczne składowe
// `Panels::Menus`, prywatnej klasy zagnieżdżonej ekranu: budowniczowie i okna nie mają stanu —
// co trzeba pamiętać, pamięta ekran albo okno — a zagnieżdżenie daje im dostęp do prywatnych
// czynności ekranu (`quit`, `view`, `edit`, `help`, `handbook`, `card`, `options`, `tend`), których
// nikt spoza ekranu wołać nie ma.
namespace twa::ui {

namespace {

// Podpowiedź skrótu z `Lang` — z tego samego wpisu, z którego czyta obsługa klawisza, więc menu
// nie obieca innego klawisza, niż działa. Zapis krzywy daje pustą podpowiedź: czynność jest wtedy
// tylko w menu.
std::string shortcut(const Lang& said, const char* item) { return key_shown(said.get("command", item, "shortcut")); }

// Klucz sortowania w ustawieniach stoi słowem, nie liczbą — plik pisze i czyta człowiek.
constexpr std::array<std::pair<Order, const char*>, 5> orders{{{Order::name, "name"},
                                                              {Order::extension, "extension"},
                                                              {Order::size, "size"},
                                                              {Order::modified, "written"},
                                                              {Order::none, "none"}}};

Order ordered(const std::string& said) {
    for (const auto& [order, name] : orders)
        if (said == name) return order;

    return Order::name;
}

const char* named(Order order) {
    for (const auto& [one, name] : orders)
        if (one == order) return name;

    return "name";
}

// Komunikat o nieudanej czynności: zdanie z `Lang` (`error.copy` itd.) ze ścieżką, a pod nim
// `what()` — po angielsku, jak każdy błąd. Oddaje sam uchwyt dla `fail` obietnicy — mechanizm
// talcite — a nie funkcję do przekazywania dalej.
auto blamed(Panels& panels, const char* key, const std::filesystem::path& where) {
    return [&panels, key, where](const std::exception& why) {
        if (cancelled(why)) return;

        failed(*panels.modals(),
               filled(Lang::instance().get("error", key), {talcite::fs::to_string(where)}) + "\n" + why.what());
    };
}

// Ścieżki wpisów, na których idzie czynność (`Panel::targets`). Kolejka pracuje na ścieżkach, bo
// wpisy panelu żyją tylko do następnego przesiania, a kolejka trwa dłużej.
std::vector<std::filesystem::path> pathed(const std::vector<const talcite::fs::Entry*>& these) {
    std::vector<std::filesystem::path> made;

    for (const talcite::fs::Entry* each : these) made.push_back(each->where);

    return made;
}

// Pytanie o czynność: dla jednego wpisu z nazwą i rodzajem (`Copy file "x"`), dla wielu z liczbą
// (`Copy 3 files`) — jak `one_format` i `many_format` w MC. Rodzaj z samego wpisu, także
// zaznaczonego: przedtem brany był z wpisu pod wskazaniem i tylko bez zaznaczenia, więc jeden
// zaznaczony katalog dawał `Delete file`.
std::string phrased(const char* what, const std::vector<const talcite::fs::Entry*>& these) {
    const Lang& said = Lang::instance();

    if (these.size() == 1)
        return filled(said.get(what, these.front()->kind == talcite::fs::Kind::folder ? "directory" : "file"), {talcite::fs::to_string(these.front()->where.filename())});

    return filled(said.get(what, "many"), {std::to_string(these.size())});
}

}

// Porządek z ustawień: `panel.sort` słowem, trzy prawdy obok. Jedno ustawienie na oba panele,
// jak `sort_order` w MC — osobny porządek na panel trzyma tylko sesja.
Sort settled(const Settings& settings) {
    Sort made;

    made.order = ordered(settings.get<std::string>("panel", "sort"));
    made.reverse = settings.get<bool>("panel", "reverse");
    made.exact = settings.get<bool>("panel", "exact");
    made.runnable = settings.get<bool>("panel", "runnable");

    return made;
}

// Ustawienia na dysk **pod opieką ekranu**: okna, które je zmieniają, zamykają się od razu, a
// obietnica zapisu musi przeżyć okno — trzymają ją obowiązki ekranu. Odmowa dysku albo pliku
// uszkodzonego kończy się komunikatem, zamiast przepaść po cichu.
void Panels::Menus::stored(Panels& panels) {
    panels.tend(panels.settings_.write().here().fail([&panels](const std::exception& why) {
        if (cancelled(why)) return;

        failed(*panels.modals(),
               filled(Lang::instance().get("error", "save"), {talcite::fs::to_string(panels.settings_.where())}) + "\n" +
                   why.what());
    }),
                {});
}

void Panels::Menus::settle(Panels& panels, const Sort& given) {
    Settings& settings = panels.settings_;

    settings.set("panel", "sort", std::string{named(given.order)});
    settings.set("panel", "reverse", given.reverse);
    settings.set("panel", "exact", given.exact);
    settings.set("panel", "runnable", given.runnable);

    stored(panels);
}

// Okno `Sort order` jak w MC: wybór klucza, trzy przełączniki, OK i Cancel. OK ustawia porządek
// obu panelom i zapisuje go w ustawieniach; Cancel i Esc niczego nie ruszają. Okno zamyka
// wołający, jak przy komunikacie; uchwyty trzymają słabe wskazanie, bo mocne robiłoby pętlę.
void Panels::Menus::sorting(Panels& panels) {
    const Lang& said = Lang::instance();

    const Sort now = panels.active()->sort();

    const Boxed made = boxed(said, said.get("sort", "title"));
    const auto row = std::make_shared<talcite::ui::Row>(2);
    const auto keys = std::make_shared<talcite::ui::Column>();
    const auto flags = std::make_shared<talcite::ui::Column>();

    std::vector<std::string> options;

    for (const auto& [order, name] : orders) options.push_back(said.get("sort", name));

    const auto choice = std::make_shared<talcite::ui::Choice>(std::move(options));

    choice->value(said.get("sort", named(now.order)));

    const auto runnable = ticked(said, "sort", "runnable", now.runnable);
    const auto exact = ticked(said, "sort", "exact", now.exact);
    const auto reverse = ticked(said, "sort", "reverse", now.reverse);

    keys->children().add(choice);
    flags->children().add(runnable);
    flags->children().add(exact);
    flags->children().add(reverse);

    row->children().add(keys);
    row->children().add(flags);

    made.form->body()->children().add(row);

    const std::weak_ptr<talcite::ui::Form> weak = made.form;

    (void)made.ok->on<talcite::ui::PickEvent>(
        [weak, &panels, choice, runnable, exact, reverse](talcite::ui::PickEvent&) {
            const Lang& told = Lang::instance();

            Sort chosen;

            for (const auto& [order, name] : orders)
                if (choice->value() == told.get("sort", name)) chosen.order = order;

            chosen.runnable = runnable->ticked();
            chosen.exact = exact->ticked();
            chosen.reverse = reverse->ticked();

            panels.left()->sort(chosen);
            panels.right()->sort(chosen);

            settle(panels, chosen);

            if (const auto kept = weak.lock()) kept->close();

            return true;
        });

    panels.modals()->open(made.form);
}

// `Filter...`: filtr jest **na panel**, jak w MC, i nie idzie do ustawień — stan pracy, nie
// upodobanie. Pusty wzorzec go zdejmuje. Od U6 idzie do stanu paneli razem z katalogiem, więc po
// ponownym uruchomieniu wraca tam, gdzie był; zapis zamawia ta sama wieść co wejście do katalogu.
void Panels::Menus::filtering(Panels& panels) {
    const std::shared_ptr<Panel> panel = panels.active();

    const auto asked = std::make_shared<Pattern>(Lang::instance().get("filter", "title"), panel->filter());
    const std::weak_ptr<Pattern> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([&panels, panel, weak](talcite::ui::CloseEvent&) {
        if (const auto one = weak.lock(); one && one->changed()) {
            panel->filter(one->value());
            panels.placed();
        }

        return false;
    });

    panels.modals()->open(asked);
}

// `+` i `-`: zaznacz albo odznacz po wzorcu; okno zaczyna od `*`, jak w MC. Pusty wzorzec nic
// nie robi.
void Panels::Menus::selecting(Panels& panels, bool on) {
    const std::shared_ptr<Panel> panel = panels.active();

    Filter start;

    start.pattern = "*";

    const auto asked = std::make_shared<Pattern>(Lang::instance().get("select", on ? "on" : "off"), start);
    const std::weak_ptr<Pattern> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([panel, on, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (one && one->changed() && !one->value().pattern.empty()) panel->mark(one->value(), on);

        return false;
    });

    panels.modals()->open(asked);
}

// Menu `Command` jak w MC (`create_command_menu`): `User menu`, `Library settings…`, `Card…`,
// `Tidy up…`, `Undo`, `Redo` i `Library history…` — reszta dojdzie razem ze swoimi czynnościami.
void Panels::Menus::command_menu(talcite::ui::Menu& one, Panels& panels) {
    const Lang& said = Lang::instance();

    const std::shared_ptr<talcite::ui::MenuItem> made =
        itemed(said.get("command", "user", "text"), said.get("command", "user", "key"), "F2");

    one.children().add(made);

    (void)made->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_user_menu();

        return true;
    });

    const std::shared_ptr<talcite::ui::MenuItem> initialized =
        itemed(said.get("command", "initialize", "text"), said.get("command", "initialize", "key"), "");

    one.children().add(initialized);

    (void)initialized->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_library();

        return true;
    });

    const std::shared_ptr<talcite::ui::MenuItem> carded =
        itemed(said.get("command", "card", "text"), said.get("command", "card", "key"), shortcut(said, "card"));

    one.children().add(carded);

    (void)carded->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_card();

        return true;
    });

    const std::shared_ptr<talcite::ui::MenuItem> tidied =
        itemed(said.get("command", "tidy", "text"), said.get("command", "tidy", "key"), shortcut(said, "tidy"));

    one.children().add(tidied);

    (void)tidied->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_tidy();

        return true;
    });

    const std::shared_ptr<talcite::ui::MenuItem> undone =
        itemed(said.get("command", "undo", "text"), said.get("command", "undo", "key"), shortcut(said, "undo"));

    one.children().add(undone);

    (void)undone->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.undo_library();

        return true;
    });

    const std::shared_ptr<talcite::ui::MenuItem> redone =
        itemed(said.get("command", "redo", "text"), said.get("command", "redo", "key"), shortcut(said, "redo"));

    one.children().add(redone);

    (void)redone->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.redo_library();

        return true;
    });

    const std::shared_ptr<talcite::ui::MenuItem> chronicled =
        itemed(said.get("command", "history", "text"), said.get("command", "history", "key"), "");

    one.children().add(chronicled);

    (void)chronicled->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_history();

        return true;
    });

    // Skrzynki (S2): wykaz, nowa skrzynka i „Synchronizuj teraz".
    const std::shared_ptr<talcite::ui::MenuItem> mailed =
        itemed(said.get("command", "mail", "text"), said.get("command", "mail", "key"), "");

    one.children().add(mailed);

    (void)mailed->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.mailroom_->open_list();

        return true;
    });

    // Udostępnianie (S1): zaproszenie z tego, co wskazane w panelu, wykaz zaproszeń i to, co
    // przyjęte od innych; znajomi (S2c).
    const auto shared = [&one, &said](const char* key) {
        const std::shared_ptr<talcite::ui::MenuItem> item =
            itemed(said.get("command", key, "text"), said.get("command", key, "key"), "");

        one.children().add(item);

        return item;
    };

    (void)shared("share")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.shareroom_->open_share();

        return true;
    });

    (void)shared("invitations")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.shareroom_->open_invitations();

        return true;
    });

    (void)shared("received")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.shareroom_->open_received();

        return true;
    });

    (void)shared("friends")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.shareroom_->open_friends();

        return true;
    });

    // `Screen list` jak w MC. Lista ekranów nie należy do paneli — panele wysyłają sobie ten sam
    // klawisz, którego nasłuchuje `Program`, tak jak pola paska podglądu wysyłają kartce spację.
    const std::shared_ptr<talcite::ui::MenuItem> listed =
        itemed(said.get("command", "screens", "text"), said.get("command", "screens", "key"), "Alt+`");

    one.children().add(listed);

    (void)listed->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        talcite::ui::KeyEvent what{talcite::ui::Key{U'`', talcite::ui::Mods{.alt = true}}};

        (void)panels.dispatch(what);

        return true;
    });
}

// Menu `Options` jak w MC (`create_options_menu`), ale z jednym oknem opcji: MC ma tu dziewięć
// osobnych okien, my jedno z listą sekcji — otwiera się na `appearance`, bo tam było dawne
// okno `Appearance`, które ono zastąpiło. Pod nim „O programie".
void Panels::Menus::options_menu(talcite::ui::Menu& one, Panels& panels) {
    const Lang& said = Lang::instance();

    const std::shared_ptr<talcite::ui::MenuItem> made =
        itemed(said.get("options", "open", "text"), said.get("options", "open", "key"));

    (void)made->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_options();

        return true;
    });

    one.children().add(made);

    // „O programie" stoi tu, bo pasek jest paskiem MC i menu pomocy nie ma; wykaz klawiszy to F1.
    const std::shared_ptr<talcite::ui::MenuItem> about =
        itemed(said.get("options", "about", "text"), said.get("options", "about", "key"));

    (void)about->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.open_about();

        return true;
    });

    one.children().add(about);
}

// Menu `Left` i `Right` jak w MC (`create_panel_menu` w `filemanager.c`): tryby panelu, potem
// format, porządek, filtr i kodowanie, potem połączenia, na końcu odświeżenie. Działa dziś
// `Rescan`; reszta stoi na swoim miejscu i czeka na to, co ma robić — jak F1–F8 w pasku klawiszy.
void Panels::Menus::panel_menu(talcite::ui::Menu& one, Panels& panels, const std::shared_ptr<Panel>& panel) {
    const Lang& said = Lang::instance();

    const auto put = [&one, &said](const char* key, std::string hint = {}) {
        const std::shared_ptr<talcite::ui::MenuItem> made =
            itemed(said.get("panel", key, "text"), said.get("panel", key, "key"), std::move(hint));

        one.children().add(made);

        return made;
    };

    // Tryb strony jak w MC: „Szybki widok" i „Informacje" stawiają w miejscu tego panelu podgląd
    // tego, co pod wskazaniem drugiego; „Lista plików" przywraca panel. Ten sam skutek co Ctrl+X Q
    // i Ctrl+X I, tylko z czynnym panelem po drugiej stronie, a nie po tej.
    const std::size_t at = panel == panels.left() ? 0 : 1;

    (void)put("listing")->on<talcite::ui::PickEvent>([&panels, at](talcite::ui::PickEvent&) {
        panels.look(at, Look::listing);

        return true;
    });
    (void)put("quick", "C-x q")->on<talcite::ui::PickEvent>([&panels, at](talcite::ui::PickEvent&) {
        panels.look(at, Look::quick);

        return true;
    });
    (void)put("info", "C-x i")->on<talcite::ui::PickEvent>([&panels, at](talcite::ui::PickEvent&) {
        panels.look(at, Look::info);

        return true;
    });
    (void)put("tree");
    (void)put("panelize");
    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());
    (void)put("format");

    (void)put("sort")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        sorting(panels);

        return true;
    });
    (void)put("filter")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        filtering(panels);

        return true;
    });
    (void)put("encoding");
    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());
    (void)put("ftp");
    (void)put("shell");
    (void)put("sftp");
    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    // „Ten komputer" pod klawiszem strony, a „Przejdź do…" pod skrótem z `Lang` — podpowiedź mówi to,
    // co działa bez menu.
    const talcite::ui::Code side = panel == panels.left() ? talcite::ui::Code::f1 : talcite::ui::Code::f2;

    (void)put("computer", talcite::ui::to_string(talcite::ui::Key{side, talcite::ui::Mods{.alt = true}}))
        ->on<talcite::ui::PickEvent>([&panels, panel](talcite::ui::PickEvent&) {
            panels.shown(panel);
            panel->table()->focus();
            panels.visit(panel, {});

            return true;
        });

    (void)put("destination", key_shown(said.get("panel", "destination", "shortcut")))
        ->on<talcite::ui::PickEvent>([&panels, panel](talcite::ui::PickEvent&) {
            panels.shown(panel);
            panel->table()->focus();
            panels.open_destination();

            return true;
        });

    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    (void)put("rescan", "C-r")->on<talcite::ui::PickEvent>(
        [&panels, panel](talcite::ui::PickEvent&) {
            panels.visit(panel, panel->where());

            return true;
        });
}

// F7: nazwa katalogu względem czynnego panelu (bezwzględna też przejdzie — `/` wie, co robi).
void Panels::Menus::making(Panels& panels) {
    if (panels.active()->computer()) return;

    const Lang& said = Lang::instance();

    const auto asked = std::make_shared<Prompt>(said.get("make", "title"), said.get("make", "prompt"), "");
    const std::weak_ptr<Prompt> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([&panels, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (!one || !one->changed()) return false;

        // Pole oddaje UTF-8, a `path{std::string}` pod MSVC czyta bajty jako ANSI — bez
        // `from_string` katalog wpisany po polsku dostaje inną nazwę, niż wpisał człowiek.
        const std::filesystem::path where = panels.active()->where() / talcite::fs::from_string(one->value());

        panels.tend(talcite::fs::make_folder(where).here().fail(blamed(panels, "make", where)), where.parent_path());

        return false;
    });

    panels.modals()->open(asked);
}

// F8: pytanie jak w MC — `Delete file` / `Delete directory` z nazwą, albo `Delete 3 files?` —
// i kolejka usuwania.
void Panels::Menus::erasing(Panels& panels) {
    const std::vector<const talcite::fs::Entry*> targets = panels.active()->targets();

    if (targets.empty()) return;

    const std::vector<std::filesystem::path> these = pathed(targets);

    const Lang& said = Lang::instance();

    // Pytanie tak/nie w barwach błędu — tak MC pyta przed usunięciem.
    const auto asked = std::make_shared<Question>(said.get("erase", "title"), phrased("erase", targets), true,
                                                  std::vector<const char*>{"yes", "no"});
    const std::weak_ptr<Question> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([&panels, these, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (one && one->changed() && one->value() == "yes") Batch::start(panels, Batch::Action::erase, these, {});

        return false;
    });

    panels.modals()->open(asked);
}

// F5 i F6: `Copy file "nazwa" to:` (albo `Copy 3 files to:`) i pole z katalogiem **drugiego**
// panelu, jak w MC. Cel będący katalogiem znaczy „pod swoją nazwą" — a przy wielu wpisach musi
// nim być; inaczej to nowa ścieżka jednego. Cel w bibliotece filmów może zamienić kopiowanie we
// wrzucenie z planem (L8) — to rozstrzyga ekran (`delivered`).
void Panels::Menus::carrying(Panels& panels, Batch::Action action) {
    const std::vector<const talcite::fs::Entry*> targets = panels.active()->targets();

    if (targets.empty()) return;

    const std::vector<std::filesystem::path> these = pathed(targets);

    const Lang& said = Lang::instance();

    const char* what = Batch::key(action);

    const std::shared_ptr<Panel>& other =
        panels.active() == panels.left() ? panels.right() : panels.left();

    const auto asked =
        std::make_shared<Prompt>(said.get(what, "title"), phrased(what, targets), talcite::fs::to_string(other->where()));
    const std::weak_ptr<Prompt> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([&panels, these, action, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (one && one->changed())
            panels.delivered(these, talcite::fs::from_string(one->value()), action == Batch::Action::move);

        return false;
    });

    panels.modals()->open(asked);
}

// F3 i F4 na pliku: podgląd albo edytor — oba to osobne ekrany, więc panele mówią tylko, który plik
// (`ViewEvent`, `EditEvent`). Na katalogu i na `..` nic — MC wchodzi wtedy do
// katalogu, ale to dojdzie razem z resztą czynności na katalogach; katalogu się nie pisze.
// **Jedno wejście dla paska i dla menu**: pozycje `View` i `Edit` w menu `File` wołały
// `previewed` i `edited`, czyli same napisy paska klawiszy — pasek zmieniał się na podglądowy,
// a podgląd nie otwierał się wcale. Próba menu pytała o napisy pozycji, nie o to, co robią.
void Panels::Menus::viewing(Panels& panels) {
    const talcite::fs::Entry* held = panels.active()->current();

    if (held != nullptr && held->kind == talcite::fs::Kind::file) panels.view(held->where);
}

void Panels::Menus::editing(Panels& panels) {
    const talcite::fs::Entry* held = panels.active()->current();

    if (held != nullptr && held->kind == talcite::fs::Kind::file) panels.edit(held->where);
}

// Pasek menu jak w MC: `Left`, `File`, `Command`, `Options`, `Right`.
void Panels::Menus::penned(Panels& panels) {
    const Lang& said = Lang::instance();

    // Tytuł w pasku dostaje literę aktywną tak samo jak pozycja w menu — `menu.file.text`
    // i `menu.file.key`. Talcite **ma to gotowe od zawsze**: `Menubar::handle` w gałęzi
    // domyślnej rozdaje klawisz tytułom, a `Menu` dziedziczy z `KeyedNode` i sam go łapie.
    // Brakowało jednego: nikt tym tytułom klawisza nie dawał, więc `marking` nie miało czego
    // podkreślić i po F9 żadna litera nie otwierała swojego menu.
    //
    // Litera działa dopiero przy czynnym pasku, czyli po F9 — tak stanowi talcite i tak jest
    // w Midnight Commanderze. Gdyby działała stale, `P` nad panelem rozwijałoby `Plik`.
    for (const char* title : {"left", "file", "command", "options", "right"}) {
        const std::shared_ptr<talcite::ui::Menu> one =
            panels.menubar()->add(said.get("menu", title, "text"));

        const std::string& key = said.get("menu", title, "key");

        std::size_t at = 0;

        if (!key.empty()) one->keys().add(talcite::ui::Key{talcite::utf8::decode(key, at)});

        if (std::string_view{title} == "left") panel_menu(*one, panels, panels.left());
        if (std::string_view{title} == "right") panel_menu(*one, panels, panels.right());
        if (std::string_view{title} == "file") file_menu(*one, panels);
        if (std::string_view{title} == "command") command_menu(*one, panels);
        if (std::string_view{title} == "options") options_menu(*one, panels);
    }
}

// Pasek klawiszy paneli — napisy MC z `Lang`. Składa się przy urodzeniu i po zmianie języka
// w opcjach, razem z paskiem menu; podgląd i edytor to osobne ekrany z własnymi paskami.
void Panels::Menus::legended(Panels& one) {
    using talcite::ui::Code;

    talcite::ui::Legend& legend = *one.legend();

    legend.clear();

    constexpr std::array<std::pair<Code, const char*>, 10> fields{{{Code::f1, "help"},
                                                                   {Code::f2, "menu"},
                                                                   {Code::f3, "view"},
                                                                   {Code::f4, "edit"},
                                                                   {Code::f5, "copy"},
                                                                   {Code::f6, "move"},
                                                                   {Code::f7, "mkdir"},
                                                                   {Code::f8, "delete"},
                                                                   {Code::f9, "pull"},
                                                                   {Code::f10, "quit"}}};

    for (const auto& [key, text] : fields)
        (void)lively(legend, "legend", key, text)->on<talcite::ui::PickEvent>([&one, key](talcite::ui::PickEvent&) {
            switch (key) {
                case Code::f1: one.open_help(); break;
                // F2 to menu użytkownika — `Handbook` z `handbook.json`, jak `.mc.menu` w MC, tylko w JSON-ie.
                case Code::f2: one.open_user_menu(); break;
                case Code::f3: viewing(one); break;
                case Code::f4: editing(one); break;
                case Code::f5: carrying(one, Batch::Action::copy); break;
                case Code::f6: carrying(one, Batch::Action::move); break;
                case Code::f7: making(one); break;
                case Code::f8: erasing(one); break;
                // Pole robi dokładnie to, co klawisz F9: przełącza pasek. Wołało `Menu::focus()`, które
                // od etapu 3 znaczy „rozwiń", więc klik rozwijał `Left`, a klawisz brał pasek zwinięty.
                case Code::f9:
                    if (one.menubar()->current() == nullptr) one.menubar()->enter();
                    else one.menubar()->leave();

                    break;
                case Code::f10: one.quit(); break;
                default: break;
            }

            return true;
        });
}

// **Pasek mówi prawdę o czynnym panelu.** Na „Ten komputer" nie ma plików, więc F2–F8 nie mają
// na czym działać — pola gasną, a wracają, gdy czynny panel znów stoi w katalogu. Wołane po każdej
// zmianie czynnego panelu i po każdym wejściu.
void Panels::Menus::governed(Panels& one) {
    const bool files = !one.active()->computer();

    const auto& items = one.legend()->items();

    for (std::size_t at = 1; at <= 7 && at < items.size(); ++at) items[at]->enabled(files);
}

// Menu `File` jak w MC (`create_file_menu` w `filemanager.c`): te same czynności, co w pasku
// klawiszy, plus zaznaczanie grupami. **Nie dokłada ani jednej nowej czynności** — każda z nich
// działa dziś pod swoim klawiszem, brakowało tylko drugiego wejścia. Przedtem menu miało jedną
// pozycję, `Quit`, choć pasek obiecywał dziesięć.
//
// Kolumna podpowiedzi nosi ten klawisz, którym to samo robi się bez menu — tak jak `C-r` przy
// `Rescan`. Pozycji, które w MC są, a u nas nie robią nic (Chmod, Link, Quick cd), tu nie ma:
// menu ma prowadzić do czynności, a nie ogłaszać zamiary.
void Panels::Menus::file_menu(talcite::ui::Menu& one, Panels& panels) {
    const Lang& said = Lang::instance();

    const auto put = [&one, &said](const char* key, std::string hint = {}) {
        const std::shared_ptr<talcite::ui::MenuItem> made =
            itemed(said.get("file", key, "text"), said.get("file", key, "key"), std::move(hint));

        one.children().add(made);

        return made;
    };

    (void)put("view", "F3")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        viewing(panels);

        return true;
    });
    (void)put("edit", "F4")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        editing(panels);

        return true;
    });
    (void)put("copy", "F5")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        carrying(panels, Batch::Action::copy);

        return true;
    });
    (void)put("move", "F6")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        carrying(panels, Batch::Action::move);

        return true;
    });
    (void)put("mkdir", "F7")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        making(panels);

        return true;
    });
    (void)put("delete", "F8")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        erasing(panels);

        return true;
    });

    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    (void)put("select", "+")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        selecting(panels, true);

        return true;
    });
    (void)put("unselect", "-")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        selecting(panels, false);

        return true;
    });
    (void)put("invert", "*")->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.active()->invert();

        return true;
    });

    one.children().add(std::make_shared<talcite::ui::MenuSeparator>());

    const auto leaving =
        std::make_shared<talcite::ui::MenuItem>(said.get("menu", "quit"), "F10");

    (void)leaving->on<talcite::ui::PickEvent>([&panels](talcite::ui::PickEvent&) {
        panels.quit();

        return true;
    });

    one.children().add(leaving);
}

}
