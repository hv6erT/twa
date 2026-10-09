#include "twa/mailbox.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/message.hpp"
#include "talcite/modals.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/mailboxdialog.hpp"
#include "twa/mailboxesdialog.hpp"
#include "twa/panels.hpp"
#include "twa/plandialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/syncdialog.hpp"

#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// **Skrzynki na ekranie** (S2b): kiedy skrzynka pyta, co pokazuje okno zgody, co robią tryby, „Nie
// teraz" i „Synchronizuj teraz", nowa skrzynka z wykazu i skrzynka do biblioteki przez plan
// wrzucenia. Ustawienia leżą w katalogu próby — obok nich księgi skrzynek.

using namespace twa::mail;

namespace {

namespace stdfs = std::filesystem;

stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / talcite::fs::from_string(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

bool there(const stdfs::path& where) {
    std::error_code why;

    return stdfs::exists(stdfs::symlink_status(where, why));
}

twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// Katalog próby z ustawieniami i dwoma końcami skrzynki.
struct Office {
    stdfs::path root;
    stdfs::path here;
    stdfs::path there;
    twa::Settings settings;

    explicit Office(const std::string& name)
        : root(nooked(name)), here(root / "tu"), there(root / "tam"), settings(root / "ustawienia" / "settings.json") {
        std::error_code why;

        stdfs::create_directories(here, why);
        stdfs::create_directories(there, why);
        stdfs::create_directories(root / "ustawienia", why);
    }

    Mailbox opened(Kind kind, Mode mode) {
        Mailbox made = fresh(here, there, kind);

        made.mode = mode;

        set_mailboxes(settings, {made});

        return made;
    }
};

template <typename T>
bool showing(talcite::Loop& loop, const twa::ui::Panels& one) {
    return awaited(loop, [&one] { return dynamic_cast<T*>(one.modals()->current()) != nullptr; });
}

bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty(); });
}

talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

talcite::ui::Field* field(talcite::ui::Node& under) {
    if (auto* mine = dynamic_cast<talcite::ui::Field*>(&under); mine != nullptr) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Field* found = field(*under.children()[at]); found != nullptr) return found;

    return nullptr;
}

// Przycisk okna na wierzchu naciśnięty wprost. Okno trzymamy na czas naciśnięcia, jak trzyma je droga
// klawisza i myszy: przycisk, który okno zamyka, inaczej ginąłby razem z nim w środku własnego zdarzenia.
void picked(twa::ui::Panels& one, const std::string& text) {
    const std::shared_ptr<talcite::ui::Node> window = one.modals()->current()->shared_from_this();

    if (talcite::ui::Button* found = button(*window, text); found != nullptr) found->pick();
}

std::string screen(twa::ui::Panels& one) {
    const talcite::View made = one.render({{0, 0}, {120, 34}});

    std::string all;

    for (int y = 0; y < 34; ++y) all += read(made, y) + "\n";

    return all;
}

bool says(twa::ui::Panels& one, const std::string& what) { return screen(one).find(what) != std::string::npos; }

}

// Wejście do skrzynki nadawczej z nowym plikiem: tytuł panelu mówi, ile czeka, okno zgody pokazuje
// plik zaznaczony w sekcji nowych, a Synchronizuj kopiuje go na drugi koniec. Potem nic nie czeka.
TRIAL("Skrzynka na ekranie: wejście pyta, Synchronizuj kopiuje, tytuł gaśnie") {
    talcite::Loop loop;

    Office office{"twa-poczta-wejscie"};

    put(office.here, "film.mkv", "wideo");

    (void)office.opened(Kind::sending, Mode::asking);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(turned(loop, *one.left(), office.here));
    ought(showing<twa::ui::SyncDialog>(loop, one));
    same(one.left()->waiting(), std::size_t{1});

    ought(says(one, "Mailbox: tu → tam"));
    ought(says(one, "New (1)"));
    ought(says(one, "[x] film.mkv"));
    ought(says(one, "Mailbox: 1 waiting ·"));
    ought(button(*one.modals()->current(), "Sync 1") != nullptr);

    ought(pressed(one, U's'));
    ought(showing<talcite::ui::Message>(loop, one));
    ought(says(one, "Synced 1 of 1."));
    same(inside(office.there / "film.mkv"), std::string{"wideo"});
    same(inside(office.here / "film.mkv"), std::string{"wideo"});

    one.modals()->close();

    ought(awaited(loop, [&one] { return one.left()->waiting() == 0; }));
    ought(!says(one, "waiting"));

    settled(loop);
}

// „Nie teraz" pamięta, co czekało: wyjście i powrót nie pytają drugi raz, tytuł dalej mówi, ile
// czeka. Wykaz skrzynek (F9, Command, Mailboxes) pokazuje skrzynkę z liczbą, a Synchronizuj teraz
// pyta znowu. Nowy plik w skrzynce to nowy stan — pyta znowu sam.
TRIAL("Skrzynka na ekranie: Nie teraz pamięta, Synchronizuj teraz pyta znowu") {
    talcite::Loop loop;

    Office office{"twa-poczta-pozniej"};

    put(office.here, "film.mkv");

    (void)office.opened(Kind::sending, Mode::asking);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);
    one.visit(one.right(), office.root);

    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(pressed(one, U'n'));
    ought(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
    same(one.left()->waiting(), std::size_t{1});

    one.visit(one.left(), office.root);
    ought(turned(loop, *one.left(), office.root));
    // Poza skrzynką tytuł nie mówi o niej nic.
    same(one.left()->waiting(), std::size_t{0});
    one.visit(one.left(), office.here);
    ought(turned(loop, *one.left(), office.here));
    ought(awaited(loop, [&one] { return one.left()->waiting() == 1; }));
    settled(loop);
    ought(one.modals()->current() == nullptr);
    ought(!there(office.there / "film.mkv"));

    (void)one.render({{0, 0}, {120, 34}});
    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'C'));
    ought(pressed(one, U'M'));
    ought(showing<twa::ui::MailboxesDialog>(loop, one));
    ought(says(one, "tu → tam"));
    ought(says(one, "outgoing"));
    ought(says(one, "Here:"));

    ought(pressed(one, U's'));
    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(pressed(one, U'n'));
    ought(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));

    // Nowy plik — inny stan niż ten, o którym powiedziano „Nie teraz".
    put(office.here, "drugi.mkv");

    one.visit(one.left(), office.root);
    ought(turned(loop, *one.left(), office.root));
    one.visit(one.left(), office.here);
    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(says(one, "New (2)"));

    one.modals()->close();
    settled(loop);
}

// Tryb *sama*: bezpieczny plik przechodzi bez okna, a plik, który się uruchamia, czeka na zgodę
// w swojej sekcji, niezaznaczony. Wiersz podpowiedzi mówi, ile przeszło samo.
TRIAL("Skrzynka na ekranie: sama przenosi bezpieczne i pyta o plik uruchamiany") {
    talcite::Loop loop;

    Office office{"twa-poczta-sama"};

    put(office.here, "film.mkv", "wideo");
    put(office.here, "setup.exe", "program");

    (void)office.opened(Kind::sending, Mode::own);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(showing<twa::ui::SyncDialog>(loop, one));
    same(inside(office.there / "film.mkv"), std::string{"wideo"});
    ought(!there(office.there / "setup.exe"));
    ought(says(one, "Runnable files (1)"));
    ought(says(one, "[ ] setup.exe"));
    ought(!says(one, "New ("));
    ought(says(one, "files that went by themselves: 1"));

    // Pusty wybór gasi przycisk: zero zaznaczonych to nie jest zgoda.
    auto* sync = button(*one.modals()->current(), "Sync 0");

    ought(sync != nullptr && !sync->enabled());

    ought(pressed(one, U' '));
    ought(button(*one.modals()->current(), "Sync 1") != nullptr);
    ought(pressed(one, U's'));
    ought(showing<talcite::ui::Message>(loop, one));
    same(inside(office.there / "setup.exe"), std::string{"program"});

    one.modals()->close();
    settled(loop);
}

// Tryb *ręcznie*: wejście tylko liczy — tytuł mówi, ile czeka, okna nie ma.
TRIAL("Skrzynka na ekranie: ręcznie tylko liczy") {
    talcite::Loop loop;

    Office office{"twa-poczta-recznie"};

    put(office.there, "a.mkv");
    put(office.there, "b.mkv");

    (void)office.opened(Kind::receiving, Mode::manual);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);
    one.visit(one.right(), office.there);

    ought(awaited(loop, [&one] { return one.left()->waiting() == 2 && one.right()->waiting() == 2; }));
    settled(loop);
    ought(one.modals()->current() == nullptr);
    ought(says(one, "Mailbox: 2 waiting ·"));
}

// F5 do skrzynki: po kopiowaniu skrzynka sama pyta o wrzutkę — człowiek nie musi do niej wchodzić.
TRIAL("Skrzynka na ekranie: F5 do skrzynki pyta po kopiowaniu") {
    talcite::Loop loop;

    Office office{"twa-poczta-f5"};

    const stdfs::path outside = office.root / "obok";

    put(outside, "nowy.mkv", "wideo");

    (void)office.opened(Kind::sending, Mode::asking);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), outside);
    one.visit(one.right(), office.root);

    ought(turned(loop, *one.left(), outside));
    ought(turned(loop, *one.right(), office.root));
    settled(loop);
    ought(one.modals()->current() == nullptr);

    (void)one.render({{0, 0}, {120, 34}});

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::f5));
    ought(field(*one.modals()->current()) != nullptr);

    field(*one.modals()->current())->text(talcite::fs::to_string(office.here));

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&office] { return there(office.here / "nowy.mkv"); }));
    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(says(one, "[x] nowy.mkv"));

    one.modals()->close();
    settled(loop);
}

// Konflikt w dwustronnej: dwie pozycje — wygrywa tu, wygrywa tam — i zaznaczenie drugiej zdejmuje
// pierwszą. Wybrana strona przechodzi, stara wersja drugiej idzie do kosza.
TRIAL("Skrzynka na ekranie: konflikt to jedna z dwóch stron") {
    talcite::Loop loop;

    Office office{"twa-poczta-konflikt"};

    put(office.here, "spor.txt", "pierwsza");
    put(office.there, "spor.txt", "pierwsza");

    const Mailbox box = office.opened(Kind::both, Mode::asking);

    // Księga z chwili, gdy oba końce były takie same.
    const Post post{office.settings.where().parent_path() / "mailboxes", {}, twa::codecs::json()};
    const Survey first = surveyed(post, box).await();

    kept(post, box, advanced(first, {}, first.here, first.there)).await();

    put(office.here, "spor.txt", "tu dłużej");
    put(office.there, "spor.txt", "tam");

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(says(one, "Conflicts (1)"));
    ought(says(one, "× spor.txt"));

    ought(button(*one.modals()->current(), "Sync 0") != nullptr);

    ought(pressed(one, U'+'));
    ought(button(*one.modals()->current(), "Sync 1") != nullptr);

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, U' '));
    ought(button(*one.modals()->current(), "Sync 1") != nullptr);

    ought(pressed(one, U's'));
    ought(showing<talcite::ui::Message>(loop, one));

    const std::string here_now = inside(office.here / "spor.txt");
    const std::string there_now = inside(office.there / "spor.txt");

    // Druga zaznaczona — „wygrywa tam" — zdjęła pierwszą.
    same(here_now, std::string{"tam"});
    same(there_now, std::string{"tam"});
    ought(there(office.here / ".twa") || there(office.there / ".twa"));

    one.modals()->close();
    settled(loop);
}

// Nowa skrzynka z wykazu: koniec „tu" to katalog czynnego panelu, „tam" — drugiego. Koniec
// wewnątrz drugiego OK odrzuca zdaniem; poprawiony zapisuje się w ustawieniach, a skrzynka od razu
// mówi, co czeka.
TRIAL("Skrzynka na ekranie: nowa skrzynka z wykazu") {
    talcite::Loop loop;

    Office office{"twa-poczta-nowa"};

    put(office.here, "film.mkv");

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);
    one.visit(one.right(), office.there);

    ought(turned(loop, *one.left(), office.here));
    ought(awaited(loop, [&one, &office] { return one.right()->where() == office.there; }));

    (void)one.render({{0, 0}, {120, 34}});
    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'C'));
    ought(pressed(one, U'M'));
    ought(showing<twa::ui::MailboxesDialog>(loop, one));
    ought(says(one, "No mailboxes yet"));

    ought(pressed(one, U'n'));
    ought(showing<twa::ui::MailboxDialog>(loop, one));
    ought(says(one, "New mailbox"));

    talcite::ui::Field* far = field(*one.modals()->current());

    ought(far != nullptr);

    if (far == nullptr) return;

    same(far->text(), talcite::fs::to_string(office.there));

    far->text(talcite::fs::to_string(office.here / "w-srodku"));
    picked(one, "OK");

    ought(dynamic_cast<twa::ui::MailboxDialog*>(one.modals()->current()) != nullptr);
    ought(says(one, "cannot lie one inside the other"));
    ought(mailboxes(office.settings).empty());

    far->text("tam-wzglednie");
    picked(one, "OK");

    ought(says(one, "full path"));

    far->text(talcite::fs::to_string(office.there));
    picked(one, "OK");

    ought(showing<twa::ui::SyncDialog>(loop, one));

    const std::vector<Mailbox> made = mailboxes(office.settings);

    same(made.size(), std::size_t{1});
    ought(!made.empty() && made.front().here == office.here && made.front().there == office.there &&
          made.front().kind == Kind::sending && made.front().mode == Mode::asking);

    one.modals()->close();
    settled(loop);
}

// Nadawcza do biblioteki filmów: jedno zdanie zamiast okna zgody, a zgoda otwiera zwykłe okno planu
// wrzucenia (L8). Biblioteki nie ma w spisie ustawień — skrzynka poznaje ją z dysku. Po wrzuceniu
// księga wie, co przeszło: następne wejście nie pyta.
TRIAL("Skrzynka na ekranie: do biblioteki przez plan wrzucenia") {
    talcite::Loop loop;

    Office office{"twa-poczta-biblioteka"};

    const twa::shelf::Library on{office.there, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film, true};

    twa::shelf::founded(on, twa::codecs::json()).await();

    put(office.here, "Heat (1995).mkv", "wideo");

    (void)office.opened(Kind::sending, Mode::asking);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(showing<talcite::ui::Message>(loop, one));
    ought(says(one, "Items waiting: 1 — for the library"));
    ought(button(*one.modals()->current(), "Drop in...") != nullptr);

    ought(pressed(one, U'd'));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(says(one, "Heat (1995).mkv"));

    ought(pressed(one, U'd'));
    ought(showing<talcite::ui::Message>(loop, one));
    ought(says(one, "Dropped in 1 of 1 items."));
    same(inside(office.there / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});

    one.modals()->close();

    ought(awaited(loop, [&office] {
        std::error_code why;

        return stdfs::is_directory(office.settings.where().parent_path() / "mailboxes", why) &&
               !stdfs::is_empty(office.settings.where().parent_path() / "mailboxes", why);
    }));
    ought(awaited(loop, [&one] { return one.left()->waiting() == 0; }));

    one.visit(one.left(), office.root);
    ought(turned(loop, *one.left(), office.root));
    one.visit(one.left(), office.here);
    ought(turned(loop, *one.left(), office.here));
    settled(loop);
    ought(one.modals()->current() == nullptr);
    same(one.left()->waiting(), std::size_t{0});
}

// Jedno okno naraz: druga skrzynka czeka w kolejce, aż pierwsza skończy. Odświeżenie panelu w drugiej
// w tym czasie nie osłabia jej wejścia — po „Nie teraz" w pierwszej pyta druga.
TRIAL("Skrzynka na ekranie: kolejka — jedno okno naraz, wejście nie słabnie od odświeżenia") {
    talcite::Loop loop;

    Office office{"twa-poczta-kolejka"};

    const stdfs::path second = office.root / "drugie-tu";
    const stdfs::path far = office.root / "drugie-tam";

    put(office.here, "pierwszy.mkv");
    put(second, "drugi.mkv");

    std::error_code why;

    stdfs::create_directories(far, why);

    Mailbox first = fresh(office.here, office.there, Kind::sending);
    Mailbox other = fresh(second, far, Kind::sending);

    set_mailboxes(office.settings, {first, other});

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(showing<twa::ui::SyncDialog>(loop, one));

    one.visit(one.right(), second);

    ought(turned(loop, *one.right(), second));
    settled(loop, 40);

    const auto* shown = dynamic_cast<twa::ui::SyncDialog*>(one.modals()->current());

    ought(shown != nullptr && shown->survey().box.name == first.name);

    one.revisit(second);
    settled(loop, 40);

    ought(pressed(one, U'n'));
    ought(awaited(loop, [&one, &other] {
        const auto* now = dynamic_cast<twa::ui::SyncDialog*>(one.modals()->current());

        return now != nullptr && now->survey().box.name == other.name;
    }));

    one.modals()->close();
    settled(loop);
}

// Odświeżenie panelu — tu po pliku, który dopisał inny program — tylko liczy: tytuł mówi, ile czeka,
// okna nie ma.
TRIAL("Skrzynka na ekranie: odświeżenie tylko liczy") {
    talcite::Loop loop;

    Office office{"twa-poczta-odswiezenie"};

    put(office.here, "stary.mkv");
    put(office.there, "stary.mkv");

    const Mailbox box = office.opened(Kind::sending, Mode::asking);
    const Post post{office.settings.where().parent_path() / "mailboxes", {}, twa::codecs::json()};
    const Survey first = surveyed(post, box).await();

    kept(post, box, advanced(first, {}, first.here, first.there)).await();

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(turned(loop, *one.left(), office.here));
    settled(loop, 40);
    ought(one.modals()->current() == nullptr);
    same(one.left()->waiting(), std::size_t{0});

    put(office.here, "nowy.mkv");

    one.revisit(office.here);

    ought(awaited(loop, [&one] { return one.left()->waiting() == 1; }));
    settled(loop, 40);
    ought(one.modals()->current() == nullptr);
}

// Tryb *sama* przy „Synchronizuj teraz": wymuszenie zawsze pokazuje okno — także to, co tryb
// przeniósłby sam — bo człowiek prosił o zgodę, a nie o tło.
TRIAL("Skrzynka na ekranie: Synchronizuj teraz w trybie sama pokazuje okno") {
    talcite::Loop loop;

    Office office{"twa-poczta-sama-teraz"};

    put(office.here, "pierwszy.mkv", "jeden");

    (void)office.opened(Kind::sending, Mode::own);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(awaited(loop, [&office] { return there(office.there / "pierwszy.mkv"); }));
    ought(awaited(loop, [&one] { return one.left()->waiting() == 0; }));
    settled(loop, 40);

    put(office.here, "drugi.mkv", "dwa");

    (void)one.render({{0, 0}, {120, 34}});
    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'C'));
    ought(pressed(one, U'M'));
    ought(showing<twa::ui::MailboxesDialog>(loop, one));
    ought(pressed(one, U's'));
    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(says(one, "[x] drugi.mkv"));
    ought(!there(office.there / "drugi.mkv"));

    one.modals()->close();
    settled(loop);
}

// Odbiorcza do biblioteki: biblioteka leży na końcu „tu", a pozycje przychodzą z drugiego.
TRIAL("Skrzynka na ekranie: odbiorcza do biblioteki tu") {
    talcite::Loop loop;

    Office office{"twa-poczta-biblioteka-tu"};

    const twa::shelf::Library on{office.here, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film, true};

    twa::shelf::founded(on, twa::codecs::json()).await();

    put(office.there, "Heat (1995).mkv", "wideo");

    (void)office.opened(Kind::receiving, Mode::asking);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.there);

    ought(showing<talcite::ui::Message>(loop, one));
    ought(says(one, "Items waiting: 1 — for the library"));

    ought(pressed(one, U'd'));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(pressed(one, U'd'));
    ought(showing<talcite::ui::Message>(loop, one));
    same(inside(office.here / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});

    one.modals()->close();
    settled(loop);
}

// Plan wrzucenia do innej biblioteki, choć z plikami ze skrzynki — tu zwykłe F5 po porzuconym oknie
// skrzynki — nie jest odpowiedzią skrzynce: jej biblioteka dalej czeka.
TRIAL("Skrzynka na ekranie: wrzucenie do innej biblioteki nie zamyka skrzynki") {
    talcite::Loop loop;

    Office office{"twa-poczta-inna-biblioteka"};

    const stdfs::path elsewhere = office.root / "inna";

    for (const stdfs::path& root : {office.there, elsewhere})
        twa::shelf::founded(twa::shelf::Library{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film, true},
                            twa::codecs::json())
            .await();

    put(office.here, "Heat (1995).mkv", "wideo");

    (void)office.opened(Kind::sending, Mode::asking);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(showing<talcite::ui::Message>(loop, one));
    ought(pressed(one, U'd'));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(pressed(one, talcite::ui::Code::escape));
    ought(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));

    one.visit(one.right(), elsewhere);

    ought(awaited(loop, [&one, &elsewhere] { return one.right()->where() == elsewhere; }));
    settled(loop, 40);

    (void)one.render({{0, 0}, {120, 34}});

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(pressed(one, U'd'));
    ought(showing<talcite::ui::Message>(loop, one));
    same(inside(elsewhere / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});

    one.modals()->close();

    one.revisit(office.here);
    settled(loop, 60);

    same(one.left()->waiting(), std::size_t{1});
}

// Zamknięcie skrzynki z jej okna: wpis schodzi z ustawień, księga z dysku, tytuł panelu gaśnie,
// a pliki zostają, jakie były.
TRIAL("Skrzynka na ekranie: zamknięcie skrzynki") {
    talcite::Loop loop;

    Office office{"twa-poczta-zamkniecie"};

    put(office.here, "film.mkv", "wideo");

    const Mailbox box = office.opened(Kind::sending, Mode::manual);
    const Post post{office.settings.where().parent_path() / "mailboxes", {}, twa::codecs::json()};

    kept(post, box, Ledger{box.here, box.there, {}}).await();

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(awaited(loop, [&one] { return one.left()->waiting() == 1; }));

    (void)one.render({{0, 0}, {120, 34}});
    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'C'));
    ought(pressed(one, U'M'));
    ought(showing<twa::ui::MailboxesDialog>(loop, one));
    ought(pressed(one, U'c'));
    ought(showing<twa::ui::MailboxDialog>(loop, one));
    ought(says(one, "Close mailbox"));

    picked(one, "Close mailbox");

    ought(awaited(loop, [&office] { return mailboxes(office.settings).empty(); }));
    ought(awaited(loop, [&post, &box] { return !there(post.folder / (box.name + ".json")); }));
    ought(awaited(loop, [&one] { return one.left()->waiting() == 0; }));
    same(inside(office.here / "film.mkv"), std::string{"wideo"});
}

// Konflikt w nadawczej: jedna pozycja — wygrywa tu; nadawcza nie nadpisuje siebie wersją z drugiego końca.
TRIAL("Skrzynka na ekranie: konflikt w nadawczej ma jedną stronę") {
    talcite::Loop loop;

    Office office{"twa-poczta-konflikt-nadawcza"};

    put(office.here, "spor.txt", "pierwsza");
    put(office.there, "spor.txt", "pierwsza");

    const Mailbox box = office.opened(Kind::sending, Mode::asking);
    const Post post{office.settings.where().parent_path() / "mailboxes", {}, twa::codecs::json()};
    const Survey first = surveyed(post, box).await();

    kept(post, box, advanced(first, {}, first.here, first.there)).await();

    put(office.here, "spor.txt", "tu dłużej");
    put(office.there, "spor.txt", "tam");

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(says(one, "Conflicts (1)"));

    const std::string seen = screen(one);
    std::size_t rows = 0;

    for (std::size_t at = seen.find("[ ] "); at != std::string::npos; at = seen.find("[ ] ", at + 1)) ++rows;

    same(rows, std::size_t{1});

    ought(pressed(one, U' '));
    ought(pressed(one, U's'));
    ought(showing<talcite::ui::Message>(loop, one));
    same(inside(office.there / "spor.txt"), std::string{"tu dłużej"});

    one.modals()->close();
    settled(loop);
}
