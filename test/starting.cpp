#include "twa/places.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/historyfield.hpp"
#include "talcite/legend.hpp"
#include "talcite/legenditem.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menubar.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/span.hpp"
#include "talcite/table.hpp"
#include "talcite/term.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/panel.hpp"
#include "twa/panels.hpp"
#include "twa/program.hpp"
#include "twa/session.hpp"
#include "twa/settings.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

namespace stdfs = std::filesystem;

using twa::Place;

// Zmienna środowiska podstawiona na czas jednej próby i oddana po niej — pusta wartość to brak.
class Planted {
public:
    Planted(const char* name, const std::string& value) : name_(name) {
        if (const char* was = std::getenv(name)) was_ = was;

        put(value);
    }

    Planted(const Planted&) = delete;
    Planted& operator=(const Planted&) = delete;

    ~Planted() { put(was_.value_or(std::string{})); }

private:
    void put(const std::string& value) const {
#ifdef _WIN32
        (void)::_putenv_s(name_, value.c_str());
#else
        if (value.empty()) ::unsetenv(name_);
        else ::setenv(name_, value.c_str(), 1);
#endif
    }

    const char* name_;
    std::optional<std::string> was_;
};

// Dom podstawiony na czas próby: `fs::home()` i foldery znane idą za nim.
#ifdef _WIN32
constexpr const char* housed = "USERPROFILE";
#else
constexpr const char* housed = "HOME";
#endif

std::string spelled(const stdfs::path& one) { return talcite::fs::to_string(one); }

Place placed(Place::Group group, const stdfs::path& where) {
    Place made;

    made.group = group;
    made.where = where;

    return made;
}

bool listed(const std::vector<Place>& these, Place::Group group, const stdfs::path& where) {
    return std::any_of(these.begin(), these.end(),
                       [&](const Place& one) { return one.group == group && one.where == where; });
}

// Plik ustawień i stan programu próby — świeże; język wprost angielski, bo próby czytają napisy.
stdfs::path aside(const std::string& start) {
    const stdfs::path made = nooked("twa-start-ustawienia") / "settings.json";

    std::ofstream{made, std::ios::binary} << R"({"appearance": {"language": "en-US"}, "panel": {"start": ")"
                                          << start << "\"}}\n";

    return made;
}

void stated(const stdfs::path& settings, const std::string& json) {
    std::ofstream{settings.parent_path() / "state.json", std::ios::binary} << json;
}

std::string quoted(const stdfs::path& one) {
    std::string made;

    for (const char each : spelled(one)) {
        if (each == '\\' || each == '"') made += '\\';

        made += each;
    }

    return '"' + made + '"';
}

twa::ui::Panels& begun(talcite::Loop& loop, talcite::Term& term, twa::ui::Program& program) {
    ought(awaited(loop, [&term, &program] {
        try {
            return term.shown() == &program.panels();
        } catch (const std::logic_error&) {
            return false;
        }
    }));

    return program.panels();
}

bool stood(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& where) {
    return awaited(loop, [&one, &where] { return !one.computer() && one.where() == where && !one.entries().empty(); });
}

bool computed(talcite::Loop& loop, const twa::ui::Panel& one) {
    return awaited(loop, [&one] { return one.computer() && !one.places().empty(); });
}

// Korzeń nośnika, na którym leży katalog tymczasowy — `/` na POSIX-ie, litera dysku na Windows.
stdfs::path rooted() { return stdfs::temp_directory_path().root_path(); }

}

// --- Ścieżki: co jest nad czym ------------------------------------------------------------------

TRIAL("Miejsca: nad korzeniem jest Ten komputer, nad katalogiem jego rodzic") {
    ought(twa::topmost(stdfs::path{}));
    ought(twa::topmost(stdfs::path{"/"}));
    ought(!twa::topmost(stdfs::path{"/dom"}));

    same(twa::above(stdfs::path{"/"}), stdfs::path{});
    same(twa::above(stdfs::path{"/dom"}), stdfs::path{"/"});
    same(twa::above(stdfs::path{"/dom/kat/"}), stdfs::path{"/dom"});
    same(twa::above(stdfs::path{"/dom/./kat"}), stdfs::path{"/dom"});
    same(twa::above(stdfs::path{}), stdfs::path{});

#ifdef _WIN32
    ought(twa::topmost(stdfs::path{"C:\\"}));
    ought(twa::topmost(stdfs::path{"C:"}));
    ought(twa::topmost(stdfs::path{"\\\\nas\\filmy"}));
    ought(twa::topmost(stdfs::path{"\\\\nas\\filmy\\"}));
    ought(!twa::topmost(stdfs::path{"\\\\nas\\filmy\\Heat"}));

    same(twa::above(stdfs::path{"C:\\Filmy"}), stdfs::path{"C:\\"});
    same(twa::above(stdfs::path{"\\\\nas\\filmy\\Heat"}), stdfs::path{"\\\\nas\\filmy"});
    same(twa::above(stdfs::path{"\\\\nas\\filmy"}), stdfs::path{});
#endif
}

TRIAL("Miejsca: udział i zawieranie po członach") {
    same(twa::share_of(stdfs::path{"/dom/kat"}), stdfs::path{});

    ought(twa::within(stdfs::path{"/dom/kat"}, stdfs::path{"/dom"}));
    ought(twa::within(stdfs::path{"/dom"}, stdfs::path{"/dom/"}));
    ought(twa::within(stdfs::path{"/dom"}, stdfs::path{"/"}));
    ought(!twa::within(stdfs::path{"/domek"}, stdfs::path{"/dom"}));
    ought(!twa::within(stdfs::path{"/dom"}, stdfs::path{"/dom/kat"}));
    ought(!twa::within(stdfs::path{"/dom"}, stdfs::path{}));

#ifdef _WIN32
    same(twa::share_of(stdfs::path{"\\\\nas\\filmy\\Heat"}), stdfs::path{"\\\\nas\\filmy"});
    same(twa::share_of(stdfs::path{"C:\\Filmy"}), stdfs::path{});

    ought(twa::within(stdfs::path{"c:\\filmy\\heat"}, stdfs::path{"C:\\Filmy"}));
    ought(twa::within(stdfs::path{"C:/Filmy"}, stdfs::path{"C:\\"}));
    ought(!twa::within(stdfs::path{"D:\\Filmy"}, stdfs::path{"C:\\"}));
#endif
}

// Język z wykazu najbliższy wskazanemu: ten sam znacznik, a gdy go nie ma — ten sam język.
TRIAL("Język: najbliższy z wykazu") {
    const std::vector<std::string> known{"en-US", "pl-PL", "en-GB"};

    same(twa::Lang::nearest("pl-PL", known), std::string{"pl-PL"});
    same(twa::Lang::nearest("PL-pl", known), std::string{"pl-PL"});
    same(twa::Lang::nearest("pl", known), std::string{"pl-PL"});
    same(twa::Lang::nearest("en-GB", known), std::string{"en-GB"});
    same(twa::Lang::nearest("en-AU", known), std::string{"en-US"});
    same(twa::Lang::nearest("de-DE", known), std::string{});
    same(twa::Lang::nearest("", known), std::string{});

    same(twa::Lang::spoken("de-DE"), std::string{"de-DE"});
    ought(!twa::Lang::spoken("auto").empty());
}

#ifndef _WIN32

TRIAL("Język: opisy przy auto idą za systemem, a bez języka — po angielsku") {
    const Planted all{"LC_ALL", ""};
    const Planted messages{"LC_MESSAGES", ""};

    {
        const Planted lang{"LANG", "pl_PL.UTF-8"};

        same(twa::Lang::spoken("auto"), std::string{"pl-PL"});
    }

    const Planted lang{"LANG", "C"};

    same(twa::Lang::spoken("auto"), std::string{"en-US"});
}

#endif

// --- „Ten komputer": wykaz i szczegóły ----------------------------------------------------------

TRIAL("Miejsca: foldery, nośniki, udziały i biblioteki — po kolei, bez powtórek") {
    talcite::Loop loop;

    const stdfs::path house = nooked("twa-start-dom");

    stdfs::create_directories(house / "Videos");

    const Planted home{housed, spelled(house)};

    const stdfs::path shelf = nooked("twa-start-polka");

    twa::shelf::Library library;

    library.root = shelf;

    const stdfs::path share = rooted() / "udzial";

    std::vector<Place> made;

    same(outcome(loop, twa::places({library}, {share, share, stdfs::path{}}).then([&made](std::vector<Place> got) {
             made = std::move(got);
         })),
         std::string{});

    // Każde miejsce ma ścieżkę — folder znany, którego nie ma, i pusty udział nie stają w wykazie.
    for (const Place& one : made) ought(!one.where.empty());

    ought(!made.empty());

    if (made.empty()) return;

    // Dom jest pierwszy. Na Windows mówi o nim system (folder znany profilu), a nie zmienna środowiska.
    same(made.front().group, Place::Group::folder);
#ifdef _WIN32
    same(std::optional<stdfs::path>{made.front().where}, talcite::fs::folder(talcite::fs::Known::home).await());
#else
    same(made.front().where, house);
#endif
    ought(made.front().known == talcite::fs::Known::home);

    ought(listed(made, Place::Group::volume, rooted()));
    ought(listed(made, Place::Group::library, shelf));
    same(std::count_if(made.begin(), made.end(), [](const Place& one) { return one.group == Place::Group::share; }),
         std::ptrdiff_t{1});

    // Porządek grup: foldery, nośniki, udziały, biblioteki.
    for (std::size_t at = 1; at < made.size(); ++at) ought(made[at - 1].group <= made[at].group);

    same(made.back().group, Place::Group::library);
    ought(made.back().realm == twa::shelf::Realm::film);
}

TRIAL("Miejsca: szczegóły nośnika i dostępność biblioteki") {
    talcite::Loop loop;

    const stdfs::path shelf = nooked("twa-start-polka");

    std::optional<Place> volume;
    std::optional<Place> present;
    std::optional<Place> absent;
    std::optional<Place> folder;
    std::optional<Place> file;

    std::ofstream{shelf / "plik.txt"} << "x";

    same(outcome(loop, twa::detailed(placed(Place::Group::volume, rooted())).then([&volume](Place got) { volume = got; })),
         std::string{});
    same(outcome(loop, twa::detailed(placed(Place::Group::library, shelf)).then([&present](Place got) { present = got; })),
         std::string{});
    same(outcome(loop, twa::detailed(placed(Place::Group::library, shelf / "nie ma")).then([&absent](Place got) {
             absent = got;
         })),
         std::string{});
    same(outcome(loop, twa::detailed(placed(Place::Group::folder, shelf)).then([&folder](Place got) { folder = got; })),
         std::string{});
    same(outcome(loop, twa::detailed(placed(Place::Group::library, shelf / "plik.txt")).then([&file](Place got) {
             file = got;
         })),
         std::string{});

    ought(volume && volume->reachable && volume->volume.has_value() && volume->volume->space.total > 0);
    ought(present && present->reachable);
    ought(absent && !absent->reachable);
    ought(folder && folder->reachable && !folder->volume.has_value());

    // Biblioteka, której korzeń jest plikiem, nie jest biblioteką.
    ought(file && !file->reachable);
}

#ifdef _WIN32

// Litera, której nie ma, jest niedostępna — tak wygląda odłączony dysk sieciowy.
TRIAL("Miejsca: nośnik, o którym system nic nie wie, jest niedostępny") {
    talcite::Loop loop;

    const std::vector<stdfs::path> roots = talcite::fs::roots().await();

    std::wstring letter;

    for (wchar_t one = L'Z'; one >= L'D' && letter.empty(); --one)
        if (std::find(roots.begin(), roots.end(), stdfs::path{std::wstring{one} + L":\\"}) == roots.end())
            letter = std::wstring{one} + L":\\";

    ought(!letter.empty());

    std::optional<Place> got;

    same(outcome(loop, twa::detailed(placed(Place::Group::volume, stdfs::path{letter})).then([&got](Place made) {
             got = made;
         })),
         std::string{});

    ought(got && !got->reachable);
}

#else

// Dowiązanie do katalogu jest miejscem, do którego da się wejść.
TRIAL("Miejsca: dowiązanie do katalogu jest najbliższym katalogiem") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-dowiazanie");

    stdfs::create_directories(base / "prawdziwy");
    stdfs::create_directory_symlink(base / "prawdziwy", base / "skrot");

    stdfs::path found;

    same(outcome(loop, twa::reached(base / "skrot").then([&found](stdfs::path got) { found = got; })), std::string{});
    same(found, base / "skrot");
}

#endif

// Najbliższy istniejący katalog: sam, a gdy go nie ma — przodek; korzeń zostaje korzeniem.
TRIAL("Miejsca: najbliższy istniejący katalog") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-przodek");

    stdfs::create_directories(base / "a");

    stdfs::path found;

    same(outcome(loop, twa::reached(base / "a").then([&found](stdfs::path got) { found = got; })), std::string{});
    same(found, base / "a");

    same(outcome(loop, twa::reached(base / "a" / "b" / "c").then([&found](stdfs::path got) { found = got; })),
         std::string{});
    same(found, base / "a");

    same(outcome(loop, twa::reached(stdfs::path{}).then([&found](stdfs::path got) { found = got; })), std::string{});
    same(found, stdfs::path{});
}

// --- Panel na „Ten komputer" ---------------------------------------------------------------------

TRIAL("Panel: Ten komputer — wiersze, wskazanie na miejscu, szukanie i Enter") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>();

    top.children().add(one);

    Place home = placed(Place::Group::folder, stdfs::path{"/dom/ala"});

    home.known = talcite::fs::Known::home;

    Place disk = placed(Place::Group::volume, stdfs::path{"/"});
    Place films = placed(Place::Group::library, stdfs::path{"/dom/ala/Filmy"});

    films.realm = twa::shelf::Realm::film;

    // Panel stoi na ekranie, zanim przyjdzie treść — tabela zna wtedy swoją wysokość.
    (void)top.render({{0, 0}, {40, 10}});

    one->hold(std::vector<Place>{home, disk, films}, stdfs::path{"/dom/ala/Filmy/Heat (1995)"});

    ought(one->computer());
    ought(one->where().empty());
    ought(one->current() == nullptr);
    ought(one->entries().empty());
    ought(one->targets().empty());

    // Wskazanie na najgłębszym miejscu, w którym leży `focus` — bibliotece, nie domu ani dysku.
    ought(one->place() != nullptr && one->place()->where == films.where);

    const talcite::View view = top.render({{0, 0}, {40, 10}});

    ought(anywhere(view, "This computer"));
    ought(anywhere(view, "/Home"));
    ought(anywhere(view, "Free"));
    ought(anywhere(view, "Films"));
    ought(anywhere(view, "/dom/ala/Filmy"));

    // Szczegóły nośnika dochodzą później i stają w swoim wierszu.
    Place detailed = disk;

    talcite::fs::Volume volume;

    volume.where = disk.where;
    volume.space.total = 2048ull * 1024 * 1024;
    volume.space.free = 1024ull * 1024 * 1024;

    detailed.volume = volume;

    one->detailed(detailed);

    ought(anywhere(top.render({{0, 0}, {40, 10}}), "1024M"));

    // Nośnik bez odpowiedzi mówi, że jest niedostępny.
    detailed.reachable = false;

    one->detailed(detailed);

    ought(anywhere(top.render({{0, 0}, {40, 10}}), "unreachable"));

    // Szukanie po nazwach wierszy, bez ukośnika folderu.
    one->table()->focus();

    ought(pressed(top, U'h'));
    ought(one->place() != nullptr && one->place()->where == home.where);

    ought(pressed(top, talcite::ui::Code::escape));

    // Insert niczego nie zaznacza — miejsca nie są plikami.
    ought(pressed(top, talcite::ui::Code::insert));
    ought(one->table()->chosen().empty());

    // Enter na miejscu prosi o wejście, jak Enter na katalogu.
    int asked = 0;

    (void)one->on<talcite::ui::PickEvent>([&asked](talcite::ui::PickEvent&) {
        ++asked;

        return true;
    });

    ought(pressed(top, talcite::ui::Code::enter));
    same(asked, 1);

    // Zmiana języka składa wiersze na nowo — nagłówki miejsc, nie plików — a wskazanie zostaje.
    const twa::Place* before = one->place();

    one->reword();

    ought(one->place() != nullptr && before != nullptr && one->place()->where == before->where);
    ought(anywhere(top.render({{0, 0}, {40, 10}}), "Free"));

    // Katalog zdejmuje „Ten komputer" z panelu, a ślad pamięta „Ten komputer" jako miejsce wędrówki.
    one->hold(stdfs::path{"/dom"}, {});

    ought(!one->computer());
    ought(one->places().empty());
    ought(one->place() == nullptr);

    same(one->trail().many(), std::size_t{2});

    if (one->trail().many() == 2) ought((*one->trail().current()) == stdfs::path{"/dom"} && one->trail().front().empty());

    // Bez miejsc Enter nie prosi o nic.
    one->hold(std::vector<Place>{});

    asked = 0;

    ought(pressed(top, talcite::ui::Code::enter));
    same(asked, 0);
}

// Ta sama ścieżka bywa nośnikiem i biblioteką naraz; szczegóły nośnika nie zabierają wiersza
// biblioteki. Nazwa nośnika: urządzenie `/dev/…` nic nie mówi i nie stoi, etykieta stoi, za dyskiem
// sieciowym stoi jego udział, a ukośnik na końcu korzenia odpada. Nośnik bez odpowiedzi ma barwę
// zerwanego dowiązania.
TRIAL("Panel: Ten komputer — nazwy nośników, ta sama ścieżka dwa razy, barwa niedostępnego") {
    talcite::ui::Root top;

    talcite::Style red;

    red.foreground.transparent = false;
    red.foreground.red = 255;

    top.skin(talcite::ui::Skin{{{"twa.file.stalelink", red}}});

    const auto one = std::make_shared<twa::ui::Panel>();

    top.children().add(one);

    (void)top.render({{0, 0}, {60, 12}});

    Place root = placed(Place::Group::volume, stdfs::path{"/"});
    Place usb = placed(Place::Group::volume, stdfs::path{"/media/usb/"});
    Place nas = placed(Place::Group::volume, stdfs::path{"/mnt/nas"});
    Place shelf = placed(Place::Group::library, stdfs::path{"/"});

    shelf.realm = twa::shelf::Realm::film;

    one->hold(std::vector<Place>{root, usb, nas, shelf});

    talcite::fs::Volume device;

    device.label = "/dev/sda1";
    device.space.total = 1024;

    root.volume = device;

    talcite::fs::Volume labelled;

    labelled.label = "Dane";

    usb.volume = labelled;

    talcite::fs::Volume remote;

    remote.mount = talcite::fs::Mount::remote;
    remote.source = stdfs::path{"//serwer/filmy"};

    nas.volume = remote;
    nas.reachable = false;

    one->detailed(root);
    one->detailed(usb);
    one->detailed(nas);

    same(std::count_if(one->places().begin(), one->places().end(),
                       [](const Place& each) { return each.group == Place::Group::library; }),
         std::ptrdiff_t{1});

    const talcite::View view = top.render({{0, 0}, {60, 12}});

    ought(!anywhere(view, "/dev/sda1"));
    ought(anywhere(view, "/media/usb  Dane"));
    ought(!anywhere(view, "/media/usb/"));
    ought(anywhere(view, "/mnt/nas  //serwer/filmy"));

    // Wiersze: 2 — `/`, 3 — `/media/usb`, 4 — `/mnt/nas` (niedostępny).
    same(view.at({1, 4}).style.foreground, red.foreground);
    ought(!(view.at({1, 3}).style.foreground == red.foreground));
}

// --- Ekran ----------------------------------------------------------------------------------------

// `..` w korzeniu prowadzi na „Ten komputer" ze wskazaniem na nośniku, z którego wyszliśmy;
// pasek gasi F2–F8, a przejście na drugi panel w katalogu je zapala.
TRIAL("Ekran: .. z korzenia otwiera Ten komputer, pasek gasi czynności na plikach") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    const stdfs::path root = rooted();

    one.visit(one.left(), root);
    one.visit(one.right(), root);

    ought(stood(loop, *one.left(), root));
    ought(stood(loop, *one.right(), root));

    int placed = 0;

    (void)one.on<twa::ui::PlacedEvent>([&placed](twa::ui::PlacedEvent&) {
        ++placed;

        return true;
    });

    one.left()->table()->which(0);

    ought(pressed(one, talcite::ui::Code::enter));
    ought(computed(loop, *one.left()));
    ought(placed >= 1);

    ought(one.left()->place() != nullptr && one.left()->place()->group == Place::Group::volume);
    ought(one.left()->place() != nullptr && twa::within(root, one.left()->place()->where));

    const auto& items = one.legend()->items();

    ought(items.size() == 10);

    if (items.size() != 10) return;

    ought(items[0]->enabled());

    for (std::size_t at = 1; at <= 7; ++at) ought(!items[at]->enabled());

    ought(items[8]->enabled() && items[9]->enabled());

    // F7 i F2 na „Ten komputer" niczego nie otwierają.
    (void)pressed(one, talcite::ui::Code::f7);
    (void)pressed(one, talcite::ui::Code::f2);
    ought(one.modals()->current() == nullptr);

    ought(pressed(one, talcite::ui::Code::tab));

    for (std::size_t at = 1; at <= 7; ++at) ought(items[at]->enabled());

    ought(pressed(one, talcite::ui::Code::tab));

    // Szczegóły nośników dochodzą do wierszy.
    ought(awaited(loop, [&one] {
        for (const Place& each : one.left()->places())
            if (each.group == Place::Group::volume && each.volume.has_value()) return true;

        return false;
    }));

    // Enter na miejscu wchodzi do niego — pasek wraca, a ekran mówi, że panel stanął.
    const int before = placed;

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return !one.left()->computer() && !one.left()->entries().empty(); }));

    for (std::size_t at = 1; at <= 7; ++at) ought(items[at]->enabled());

    ought(placed > before);
}

// Alt+F1 i Alt+F2 — „Ten komputer" w swoim panelu, z ogniskiem; odświeżenie zostawia go na miejscu.
TRIAL("Ekran: Alt+F1 i Alt+F2 otwierają Ten komputer w swoim panelu") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    const stdfs::path where = nooked("twa-start-ekran");

    one.visit(one.left(), where);
    one.visit(one.right(), where);

    ought(awaited(loop, [&one, &where] { return one.left()->where() == where && one.right()->where() == where; }));

    ought(pressed(one, talcite::ui::Code::f2, talcite::ui::Mods{.alt = true}));
    ought(computed(loop, *one.right()));
    ought(one.active() == one.right());
    ought(!one.left()->computer());

    // Wskazanie na nośniku, na którym leży katalog, z którego przyszliśmy.
    ought(one.right()->place() != nullptr && twa::within(where, one.right()->place()->where));

    ought(pressed(one, U'r', talcite::ui::Mods{.ctrl = true}));
    ought(computed(loop, *one.right()));

    ought(pressed(one, talcite::ui::Code::f1, talcite::ui::Mods{.alt = true}));
    ought(computed(loop, *one.left()));
    ought(one.active() == one.left());
}

// Wejście z pamięci do katalogu, którego już nie ma: najbliższy przodek i zdanie w wierszu
// podpowiedzi — do następnego wejścia.
TRIAL("Ekran: arrive — zniknięty katalog prowadzi do przodka i mówi dlaczego") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    const stdfs::path base = nooked("twa-start-przyjscie");

    stdfs::create_directories(base / "a");
    std::ofstream{base / "a" / "plik.txt"} << "x";

    one.arrive(one.left(), base / "a" / "nie ma");

    ought(stood(loop, *one.left(), base / "a"));
    ought(one.hint()->text().find("nie ma") != std::string::npos);
    ought(one.hint()->text().find("unreachable") != std::string::npos);

    // Wejście drugiego panelu zdania nie rusza — mówi o lewym; zdejmuje je następne wejście lewego.
    one.visit(one.right(), base);

    ought(stood(loop, *one.right(), base));
    ought(!one.hint()->text().empty());

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));
    ought(one.hint()->text().empty());

    // Pusta ścieżka to „Ten komputer".
    one.arrive(one.right(), {});

    ought(computed(loop, *one.right()));
}

// Esc porzuca czekanie na miejsce z pamięci: panel, który nie był jeszcze nigdzie, staje na
// „Ten komputer", a spóźniona odpowiedź z puli nic już nie robi.
TRIAL("Ekran: Esc porzuca czekanie na miejsce") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    const stdfs::path base = nooked("twa-start-esc");

    std::ofstream{base / "plik.txt"} << "x";

    one.arrive(one.left(), base);

    // Panel, który jeszcze nic nie trzyma, mówi, dokąd idzie i że czyta.
    const talcite::View waiting = one.render({{0, 0}, {100, 30}});

    // Tytuł z pełną ścieżką: w ramce długa ścieżka tymczasowa Windows się nie mieści.
    same(one.left()->title(), talcite::fs::to_string(base));
    ought(anywhere(waiting, "Reading"));

    ought(pressed(one, talcite::ui::Code::escape));
    ought(computed(loop, *one.left()));

    settled(loop);

    ought(one.left()->computer());

    // Bez czekania Esc nie jest ekranu.
    ought(!pressed(one, talcite::ui::Code::escape) || one.left()->computer());
}

// Wejście, które człowiek zrobił w czasie czekania na miejsce z pamięci, wygrywa — spóźniona
// odpowiedź z puli nic już nie robi.
TRIAL("Ekran: wejście w czasie czekania wygrywa z miejscem z pamięci") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    const stdfs::path base = nooked("twa-start-wyprzedzenie");

    stdfs::create_directories(base / "pamiec");
    stdfs::create_directories(base / "teraz");
    std::ofstream{base / "pamiec" / "plik.txt"} << "x";
    std::ofstream{base / "teraz" / "plik.txt"} << "x";

    one.arrive(one.left(), base / "pamiec");
    one.visit(one.left(), base / "teraz");

    ought(stood(loop, *one.left(), base / "teraz"));

    settled(loop);

    same(one.left()->where(), base / "teraz");
}

// Polecenia, które wzięłyby pustą ścieżkę za katalog bieżący programu, na „Ten komputer" wracają
// od razu — także z menu, gdzie pasek klawiszy ich nie gasi. Ustawienia biblioteki biorą miejsce pod
// wskazaniem, a „Ten komputer" z menu strony daje tej stronie ognisko.
TRIAL("Ekran: menu na Ten komputer — co wraca, a co bierze miejsce pod wskazaniem") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    const auto item = [&one](std::size_t menu, const std::string& text) -> talcite::ui::MenuItem* {
        const talcite::ui::Menu& among = *one.menubar()->menus()[menu];

        for (std::size_t at = 0; at < among.children().many(); ++at)
            if (auto* found = dynamic_cast<talcite::ui::MenuItem*>(among.children()[at].get());
                found != nullptr && found->text() == text)
                return found;

        return nullptr;
    };

    talcite::ui::MenuItem* computer = item(4, "This computer");

    ought(computer != nullptr);

    if (computer == nullptr) return;

    computer->pick();

    ought(computed(loop, *one.right()));
    ought(one.active() == one.right());

    for (const char* text : {"Mkdir"})
        if (talcite::ui::MenuItem* found = item(1, text)) found->pick();

    if (talcite::ui::MenuItem* user = item(2, "User menu")) user->pick();

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));

    settled(loop);

    ought(one.modals()->current() == nullptr);

    // Ustawienia biblioteki — dla miejsca pod wskazaniem.
    talcite::ui::MenuItem* library = item(2, "Library settings...");

    ought(library != nullptr);

    if (library == nullptr) return;

    library->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    ought(one.right()->place() != nullptr &&
          anywhere(one.render({{0, 0}, {100, 30}}), talcite::fs::to_string(one.right()->place()->where)));
}

// „Przejdź do…": ścieżka z pola, także względna; historia pola to dawne wejścia, najnowsze na górze.
TRIAL("Ekran: Ctrl+G przechodzi pod wpisaną ścieżkę i pamięta ją") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    const stdfs::path base = nooked("twa-start-przejdz");

    stdfs::create_directories(base / "podkatalog");
    std::ofstream{base / "podkatalog" / "plik.txt"} << "x";

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    ought(pressed(one, U'g', talcite::ui::Mods{.ctrl = true}));
    ought(one.modals()->current() != nullptr);

    // Pole niesie katalog czynnego panelu — dopisujemy podkatalog.
    typed(one, native("/podkatalog"));

    ought(pressed(one, talcite::ui::Code::enter));

    ought(stood(loop, *one.left(), base / "podkatalog"));

    same(one.went().size(), std::size_t{1});

    if (!one.went().empty()) same(one.went().front(), base / "podkatalog");

    // Ścieżka względna liczy się od katalogu panelu.
    ought(pressed(one, U'g', talcite::ui::Mods{.ctrl = true}));

    const auto* field = dynamic_cast<talcite::ui::Form*>(one.modals()->current());

    ought(field != nullptr);

    // Pole wyczyszczone do zera i `..` — w górę.
    for (std::size_t at = 0; at < spelled(base / "podkatalog").size() + 2; ++at)
        ought(pressed(one, talcite::ui::Code::backspace));

    typed(one, "..");

    ought(pressed(one, talcite::ui::Code::enter));

    ought(stood(loop, *one.left(), base));
    same(one.went().size(), std::size_t{2});

    if (one.went().size() == 2) {
        same(one.went().front(), base);
        same(one.went().back(), base / "podkatalog");
    }

    // Historia pola to dawne wejścia; to samo miejsce drugi raz nie powtarza się, tylko idzie na górę.
    ought(pressed(one, U'g', talcite::ui::Mods{.ctrl = true}));

    std::vector<talcite::ui::HistoryField*> fields;

    const std::function<void(talcite::ui::Node&)> gather = [&](talcite::ui::Node& under) {
        if (auto* mine = dynamic_cast<talcite::ui::HistoryField*>(&under)) fields.push_back(mine);

        for (std::size_t at = 0; at < under.children().many(); ++at) gather(*under.children()[at]);
    };

    if (one.modals()->current() != nullptr) gather(*one.modals()->current());

    ought(fields.size() == 1 && fields.front()->options().many() == 2);

    typed(one, native("/podkatalog"));

    ought(pressed(one, talcite::ui::Code::enter));
    ought(stood(loop, *one.left(), base / "podkatalog"));
    same(one.went().size(), std::size_t{2});

    if (!one.went().empty()) same(one.went().front(), base / "podkatalog");

    // Pusta odpowiedź niczego nie zmienia — ani Esc, ani OK z pustym polem.
    ought(pressed(one, U'g', talcite::ui::Mods{.ctrl = true}));
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);
    same(one.went().size(), std::size_t{2});

    // Panel stoi w katalogu, którego historia nie zna — puste OK nie dopisuje go do niej.
    stdfs::create_directories(base / "inny");
    std::ofstream{base / "inny" / "plik.txt"} << "x";

    one.visit(one.left(), base / "inny");

    ought(stood(loop, *one.left(), base / "inny"));

    ought(pressed(one, U'g', talcite::ui::Mods{.ctrl = true}));

    for (std::size_t at = 0; at < spelled(base / "inny").size() + 2; ++at)
        ought(pressed(one, talcite::ui::Code::backspace));

    ought(pressed(one, talcite::ui::Code::enter));
    ought(one.modals()->current() == nullptr);

    settled(loop);

    same(one.left()->where(), base / "inny");
    same(one.went().size(), std::size_t{2});
}

// --- Program: gdzie panele stają na starcie --------------------------------------------------------

TRIAL("Program: pierwszy start — lewy w domu, prawy na Ten komputer") {
    talcite::Loop loop;

    const stdfs::path house = nooked("twa-start-dom");

    std::ofstream{house / "plik.txt"} << "x";

    const Planted home{housed, spelled(house)};

    twa::Settings settings{aside("last")};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(stood(loop, *one.left(), house));
    ought(computed(loop, *one.right()));
    ought(one.active() == one.left());
}

TRIAL("Program: computer — oba panele na Ten komputer") {
    talcite::Loop loop;

    twa::Settings settings{aside("computer")};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(computed(loop, *one.left()));
    ought(computed(loop, *one.right()));
}

// `last`: panele, ślad, czynny panel, historia „Przejdź do…" i udziały z poprzedniego razu.
TRIAL("Program: last — wszystko tam, gdzie było przy wyjściu") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-ostatnio");

    stdfs::create_directories(base / "a");
    stdfs::create_directories(base / "b");
    std::ofstream{base / "a" / "plik.txt"} << "x";

    const stdfs::path file = aside("last");

    stated(file, "{\"left\": {\"where\": " + quoted(base / "a") + ", \"trail\": [" + quoted(base / "b") + ", " +
                     quoted(base / "a") + "]}, \"right\": {\"where\": \"\"}, \"panels\": {\"active\": \"right\", "
                     "\"went\": [" + quoted(base / "b") + "], \"shares\": [" + quoted(base / "udzial") + "]}}");

    twa::Settings settings{file};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(stood(loop, *one.left(), base / "a"));
    ought(computed(loop, *one.right()));
    ought(one.active() == one.right());

    same(one.left()->trail().many(), std::size_t{2});

    if (one.left()->trail().many() == 2) same(one.left()->trail().front(), base / "b");

    same(one.went().size(), std::size_t{1});

    // Udziały z poprzedniego razu stoją na „Ten komputer".
    ought(listed(one.right()->places(), Place::Group::share, base / "udzial"));

    // Alt+↑ na lewym idzie po wczytanym śladzie.
    one.left()->table()->focus();

    ought(pressed(one, talcite::ui::Code::up, talcite::ui::Mods{.alt = true}));
    ought(awaited(loop, [&one, &base] { return one.left()->where() == base / "b"; }));
}

// Filtr panelu (U6) wraca razem z katalogiem: zapisany przy wejściu, odczytany przy starcie `last`.
TRIAL("Program: last — filtr wraca razem z katalogiem") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-filtr");

    std::ofstream{base / "film.mkv"} << "x";
    std::ofstream{base / "notatka.txt"} << "x";

    const stdfs::path file = aside("last");
    const stdfs::path state = file.parent_path() / "state.json";

    stated(file, "{\"left\": {\"where\": " + quoted(base) + ", \"filter\": \"*.mkv\", \"files\": true, "
                 "\"exact\": false}, \"right\": {\"where\": \"\"}}");

    twa::Settings settings{file};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(stood(loop, *one.left(), base));

    same(one.left()->filter().pattern, std::string{"*.mkv"});
    same(one.left()->entries().size(), std::size_t{2});
    same(one.right()->filter().pattern, std::string{});

    // Zmieniony filtr idzie do stanu przy następnym zapisie.
    one.left()->filter(twa::ui::Filter{"*.txt", true, true});
    one.visit(one.left(), base);

    std::string written;

    ought(awaited(loop, [&] {
        written = peeked(state);

        return written.find("*.txt") != std::string::npos;
    }));

    twa::Session read{state};

    same(outcome(loop, read.read()), std::string{});
    same(read.get<std::string>("left", "filter"), std::string{"*.txt"});
    ought(read.get<bool>("left", "exact"));
}

// Katalog o nazwie spoza UTF-8 (Latin-1 ze starego archiwum): stan trzyma go postacią przechowaną,
// panel staje w nim po starcie, a zapis stanu znów daje tę postać — dawniej zapis odmawiał w całości.
TRIAL("Program: last — katalog o nazwie spoza UTF-8 wraca po starcie i zapisuje się") {
#ifndef _WIN32
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-latin");
    const stdfs::path odd = base / stdfs::path{std::string{"Am\xE9lie"}};

    std::error_code why;

    stdfs::create_directories(odd, why);

    if (!stdfs::exists(odd, why)) return;

    std::ofstream{odd / "film.mkv"} << "x";
    std::ofstream{base / "inny.txt"} << "x";

    const std::string kept = talcite::fs::stored(odd);

    ought(kept.find('"') == std::string::npos && kept.find('\\') == std::string::npos);

    const stdfs::path file = aside("last");
    const stdfs::path state = file.parent_path() / "state.json";

    // Ślad niesie inny katalog spoza UTF-8 niż ten, w którym panel staje — inaczej znalazłby się
    // w śladzie i bez odczytu, bo panel dopisuje miejsce, w którym stoi.
    const stdfs::path other = base / stdfs::path{std::string{"Ren\xE9" "e"}};

    stdfs::create_directories(other, why);

    const std::string remembered = talcite::fs::stored(other);

    stated(file, "{\"left\": {\"where\": \"" + kept + "\", \"trail\": [\"" + remembered + "\", \"" + kept +
                     "\"]}, \"right\": {\"where\": \"\"}}");

    twa::Settings settings{file};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(stood(loop, *one.left(), odd));

    ought(one.left()->trail().contains(other));

    // Stan bez tej nazwy — dopiero potem wraca ona do zapisu, więc widać, że zapis ją niesie.
    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));
    ought(awaited(loop, [&] { return peeked(state).find("\"where\": " + quoted(base)) != std::string::npos; }));

    one.visit(one.left(), odd);

    ought(stood(loop, *one.left(), odd));
    ought(awaited(loop, [&] { return peeked(state).find("\"where\": \"" + kept) != std::string::npos; }));
    ought(awaited(loop, [&] {
        const std::string now = peeked(state);
        const std::size_t first = now.find(kept);

        return first != std::string::npos && now.find(kept, first + 1) != std::string::npos;
    }));

    twa::Session read{state};

    same(outcome(loop, read.read()), std::string{});
    ought(talcite::fs::restored(read.get<std::string>("left", "where")) == odd);
#endif
}

// Zapisany katalog zniknął: najbliższy przodek, a wiersz podpowiedzi mówi dlaczego.
TRIAL("Program: last — zniknięty katalog prowadzi do przodka") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-zniknal");

    std::ofstream{base / "plik.txt"} << "x";

    const stdfs::path file = aside("last");

    stated(file, "{\"left\": {\"where\": " + quoted(base / "nie ma") + ", \"trail\": [" + quoted(base) + ", " +
                     quoted(base / "nie ma") + "]}, \"right\": {\"where\": " + quoted(base) + "}}");

    twa::Settings settings{file};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(stood(loop, *one.left(), base));
    ought(stood(loop, *one.right(), base));
    ought(one.hint()->text().find("nie ma") != std::string::npos);

    // Ślad zostaje cały, z miejscem, którego już nie ma, a przodek staje za nim — Alt+↑ wraca tam,
    // gdzie człowiek naprawdę był.
    same(one.left()->trail().many(), std::size_t{3});
}

// Odczyt stanu zaczyna od czysta — drugi odczyt nie zostawia nic z pierwszego.
TRIAL("Stan: odczyt zaczyna od czysta") {
    talcite::Loop loop;

    const stdfs::path where = nooked("twa-start-stan-odczyt") / "state.json";

    std::ofstream{where, std::ios::binary} << R"({"left": {"where": "/a"}, "panels": {"active": "right"}})";

    twa::Session one{where};

    same(outcome(loop, one.read()), std::string{});
    same(one.get<std::string>("panels", "active"), std::string{"right"});

    std::ofstream{where, std::ios::binary | std::ios::trunc} << R"({"left": {"where": "/b"}})";

    same(outcome(loop, one.read()), std::string{});
    same(one.get<std::string>("left", "where"), std::string{"/b"});
    same(one.get<std::string>("panels", "active"), std::string{"left"});
}

// Ścieżki z wiersza poleceń wygrywają z ustawieniem; druga strona idzie za ustawieniem.
TRIAL("Program: ścieżka z wiersza poleceń wygrywa, względna liczy się od katalogu bieżącego") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-argument");

    stdfs::create_directories(base / "kat");
    std::ofstream{base / "kat" / "plik.txt"} << "x";

    std::error_code why;

    const stdfs::path was = stdfs::current_path(why);

    stdfs::current_path(base, why);

    {
        twa::Settings settings{aside("computer")};

        talcite::Term term{{}, muted()};
        twa::ui::Program program{term, settings, {}, {}, pocketed(), {}, {stdfs::path{"kat"}}};

        twa::ui::Panels& one = begun(loop, term, program);

        ought(stood(loop, *one.left(), base / "kat"));
        ought(computed(loop, *one.right()));
    }

    stdfs::current_path(was, why);
}

// Stan idzie na dysk sekundę po wejściu i jeszcze raz przy wyjściu — z czynnym panelem.
TRIAL("Program: stan zapisuje się po wejściu i przy wyjściu") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-stan");

    stdfs::create_directories(base / "kat");
    std::ofstream{base / "kat" / "plik.txt"} << "x";

    const stdfs::path file = aside("computer");
    const stdfs::path state = file.parent_path() / "state.json";

    twa::Settings settings{file};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(computed(loop, *one.left()));

    one.visit(one.left(), base / "kat");

    ought(stood(loop, *one.left(), base / "kat"));

    std::string written;

    ought(awaited(loop, [&] {
        written = peeked(state);

        return written.find("kat") != std::string::npos;
    }));

    ought(pressed(one, talcite::ui::Code::tab));
    ought(pressed(one, talcite::ui::Code::f10));

    written = peeked(state);

    ought(written.find("\"right\"") != std::string::npos);

    twa::Session read{state};

    same(outcome(loop, read.read()), std::string{});
    same(read.get<std::string>("left", "where"), spelled(base / "kat"));
    same(read.get<std::string>("panels", "active"), std::string{"right"});
}

// Zepsuty plik stanu nie zatrzymuje startu — program staje jak za pierwszym razem.
TRIAL("Program: zepsuty stan to pierwszy raz") {
    talcite::Loop loop;

    const stdfs::path house = nooked("twa-start-dom");

    std::ofstream{house / "plik.txt"} << "x";

    const Planted home{housed, spelled(house)};

    const stdfs::path file = aside("last");

    stated(file, "{\"left\": {\"where\": ");

    twa::Settings settings{file};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(stood(loop, *one.left(), house));
    ought(computed(loop, *one.right()));
}

#ifndef _WIN32

// Język programu `auto` idzie za systemem — a próba wraca potem do angielskiego, którym mówią inne.
TRIAL("Program: język auto mówi językiem systemu") {
    talcite::Loop loop;

    const Planted all{"LC_ALL", ""};
    const Planted messages{"LC_MESSAGES", ""};
    const Planted lang{"LANG", "pl_PL.UTF-8"};

    const stdfs::path file = nooked("twa-start-ustawienia") / "settings.json";

    std::ofstream{file, std::ios::binary} << R"({"panel": {"start": "computer"}})";

    // Polski w katalogu języków użytkownika — tak, jak trafiłby tam przy instalacji.
    const Bundled tongue{"pl-PL"};

    {
        twa::Settings settings{file};

        talcite::Term term{{}, muted()};
        twa::ui::Program program{term, settings, {}, {}, pocketed()};

        (void)begun(loop, term, program);

        same(twa::Lang::instance().code(), std::string{"pl-PL"});

        // Z powrotem po angielsku, póki terminal żyje — pętla obraca się wtedy jeszcze z jego pracą.
        same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
    }
}

#endif
