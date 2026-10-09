#include "twa/plandialog.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/diff.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/message.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/historydialog.hpp"
#include "twa/lang.hpp"
#include "twa/panels.hpp"
#include "twa/plan.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include "proving.hpp"
#include "stage.hpp"
#include "xml.hpp"

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

Recognition known(std::string title, int year, Certainty certainty, std::vector<Evidence> evidence) {
    Recognition made;

    made.identity.kind = Kind::movie;
    made.identity.title = std::move(title);
    made.identity.years.from = year;
    made.certainty = certainty;
    made.evidence = std::move(evidence);

    return made;
}

// Plan z każdą sekcją: dwie pewne (film luzem z napisami i katalog filmu z wideo w środku), jedna do
// potwierdzenia, kolizja, nieznana i jedna w porządku.
Plan drawn() {
    Plan made;

    made.library = Library{"/filmy", Layout::jellyfin, Realm::film};

    Placement alien;
    alien.from = "Alien (1979).mkv";
    alien.to = "Alien (1979)";
    alien.recognition = known("Alien", 1979, Certainty::high, {Evidence::name});
    alien.steps = {Made{"Alien (1979)"}, Moved{"Alien (1979).mkv", "Alien (1979)/Alien (1979).mkv"},
                   Moved{"Alien (1979).srt", "Alien (1979)/Alien (1979).srt"}};
    alien.standing = Standing::certain;

    Placement heat;
    heat.from = "Heat.1995";
    heat.to = "Heat (1995)";
    heat.recognition = known("Heat", 1995, Certainty::fair, {Evidence::folder, Evidence::nfo});
    heat.steps = {Moved{"Heat.1995", "Heat (1995)"}, Moved{"Heat (1995)/Heat.1995.mkv", "Heat (1995)/Heat (1995).mkv"}};
    heat.standing = Standing::certain;

    Placement zodiac;
    zodiac.from = "zodiac.mkv";
    zodiac.to = "Zodiac";
    zodiac.recognition = known("Zodiac", 2007, Certainty::low, {Evidence::name});
    zodiac.steps = {Made{"Zodiac"}, Moved{"zodiac.mkv", "Zodiac/Zodiac.mkv"}};
    zodiac.standing = Standing::doubtful;

    Placement gladiator;
    gladiator.from = "gladiator.mkv";
    gladiator.to = "Gladiator (2000)";
    gladiator.recognition = known("Gladiator", 2000, Certainty::high, {Evidence::name});
    gladiator.steps = {Moved{"gladiator.mkv", "Gladiator (2000)/Gladiator (2000).mkv"}};
    gladiator.standing = Standing::clashing;

    Placement stranger;
    stranger.from = "x.mkv";
    stranger.standing = Standing::unknown;

    Placement tidy;
    tidy.from = "Rocky (1976)";
    tidy.to = "Rocky (1976)";
    tidy.standing = Standing::tidy;

    made.placements = {alien, gladiator, heat, tidy, stranger, zodiac};
    made.clashes = {Clash{"Gladiator (2000)", {"gladiator.mkv", "Gladiator.mkv"}}};

    return made;
}

struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::PlanDialog> window;

    explicit Stage(Plan plan) : window(std::make_shared<twa::ui::PlanDialog>(std::move(plan))) {
        children().add(modals);
        (void)render({{0, 0}, {100, 30}});
        modals->open(window);
        (void)render({{0, 0}, {100, 30}});
    }

    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {100, 30}}); }
};

talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

bool opened(talcite::Loop& loop, const twa::ui::Panels& one) {
    return awaited(loop, [&one] { return one.modals()->current() != nullptr; });
}

template <typename T>
bool showing(talcite::Loop& loop, const twa::ui::Panels& one) {
    return awaited(loop, [&one] { return dynamic_cast<T*>(one.modals()->current()) != nullptr; });
}

bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty(); });
}

// Spis bibliotek w ustawieniach pisze pula. Próba czeka, aż plik go ma — inaczej zapis spóźniony
// o kilka obrotów trafiłby w plik ustawień następnej próby.
bool stored(talcite::Loop& loop, const twa::Settings& settings) {
    return awaited(loop, [&settings] {
        std::ifstream input{settings.where(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        return text.find("\"libraries\"") != std::string::npos;
    });
}

}

// **Okno planu to widok różnic w sekcjach**: pewne zaznaczone, do potwierdzenia nie, kolizje
// i nieznane bez pól, w porządku sam nagłówek z liczbą. Katalog filmu przenosi się w całości,
// a wideo w nim pokazuje się pod **dzisiejszą** nazwą katalogu po lewej. Wiersz pod widokiem mówi,
// skąd wzięło się rozpoznanie pozycji pod kursorem; przycisk liczy zaznaczone.
TRIAL("Plan: okno dzieli pozycje na sekcje, pewne zaznaczone, wiersz stanu idzie za kursorem") {
    Stage stage{drawn()};

    const talcite::View seen = stage.seen();

    ought(anywhere(seen, "Tidy up: filmy"));
    ought(anywhere(seen, "Now"));
    ought(anywhere(seen, "After"));
    ought(anywhere(seen, "Certain (2)"));
    ought(anywhere(seen, "To confirm (1)"));
    ought(anywhere(seen, "Clashes (1)"));
    ought(anywhere(seen, "Unknown (1) — they stay where they are"));
    ought(anywhere(seen, "In order (1)"));
    ought(anywhere(seen, "[x] Alien (1979).mkv"));
    ought(anywhere(seen, native("[x] Heat.1995/")));
    ought(anywhere(seen, "[ ] zodiac.mkv"));
    ought(anywhere(seen, native("Heat (1995)/")));
    ought(anywhere(seen, "Alien (1979) · recognized from the file name, certainty high"));
    ought(button(*stage.window, "Carry out 2") != nullptr);

    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "Heat (1995) · recognized from the folder name, the NFO file, certainty medium"));

    ought(pressed(stage, talcite::ui::Code::right));
    ought(anywhere(stage.seen(), native("Heat.1995/Heat.1995.mkv")));
    ought(anywhere(stage.seen(), native("Heat (1995)/Heat (1995).mkv")));

    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "Zodiac (2007) · recognized from the file name, certainty low"));

    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "Target taken: Gladiator (2000)"));

    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "Not recognized — stays where it is"));
}

// Spacja odznacza pewną i zaznacza tę do potwierdzenia, przycisk liczy na bieżąco, a „Carry out"
// oddaje kopię planu z samymi zaznaczonymi — obie jako pewne, bo tylko pewne się wykonuje.
TRIAL("Plan: pola wybierają pozycje, a chosen oddaje zaznaczone jako pewne") {
    Stage stage{drawn()};

    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, U' '));
    ought(button(*stage.window, "Carry out 1") != nullptr);

    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, U' '));
    ought(button(*stage.window, "Carry out 2") != nullptr);

    ought(!stage.window->chosen().has_value());

    ought(pressed(stage, U'o'));

    const std::optional<Plan> chosen = stage.window->chosen();

    ought(chosen.has_value());
    same(chosen->placements.size(), std::size_t{2});
    same(chosen->placements[0].from, stdfs::path{"Alien (1979).mkv"});
    same(chosen->placements[1].from, stdfs::path{"zodiac.mkv"});
    ought(chosen->placements[1].standing == Standing::certain);
    ought(chosen->clashes.empty());
    same(chosen->library.root, stdfs::path{"/filmy"});
    ought(stage.modals->current() == nullptr);
}

// Bez niczego zaznaczonego przycisk jest wyłączony; Esc zamyka bez wyboru.
TRIAL("Plan: nic zaznaczone to wyłączony przycisk, Esc to brak wyboru") {
    Stage stage{drawn()};

    ought(pressed(stage, U'-'));

    talcite::ui::Button* carry = button(*stage.window, "Carry out 0");

    ought(carry != nullptr && !carry->enabled());

    ought(pressed(stage, talcite::ui::Code::escape));
    ought(!stage.window->chosen().has_value());
    ought(stage.modals->current() == nullptr);
}

// **Uporządkuj na katalogu, który nie jest biblioteką, ale wygląda na filmy**: Alt+T zakłada
// bibliotekę bez okna (`.twa` i wpis w spisie), plan pokazuje film luzem z napisami, „Carry out"
// przenosi je na pulę, a komunikat mówi, ile się udało. Drugi raz na tym samym katalogu wszystko
// jest w porządku — nie ma czego wykonać.
TRIAL("Uporządkuj: Alt+T zakłada bibliotekę, plan przenosi film, komunikat mówi wynik") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-porzadek");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";
    std::ofstream{where / "Alien (1979).srt"} << "napisy";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(stdfs::exists(where / ".twa" / "library.json"));
    same(twa::shelf::libraries(settings.get<std::vector<std::map<std::string, std::string>>>("libraries")).size(),
         std::size_t{1});

    const talcite::View plan = one.render({{0, 0}, {100, 30}});

    ought(anywhere(plan, "Certain (1)"));
    ought(anywhere(plan, "Carry out 1"));

    ought(pressed(one, U'o'));

    ought(showing<talcite::ui::Message>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Tidied up 1 of 1 items."));
    ought(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));
    ought(stdfs::exists(where / "Alien (1979)" / "Alien (1979).srt"));
    ought(!stdfs::exists(where / "Alien (1979).mkv"));
    ought(stdfs::exists(where / ".twa" / "history" / "00000001.json"));

    one.modals()->close();

    ought(awaited(loop, [&one, &where] {
        for (const auto& entry : one.left()->entries())
            if (entry.where == where / "Alien (1979)") return true;

        return false;
    }));

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const talcite::View again = one.render({{0, 0}, {100, 30}});

    ought(anywhere(again, "In order (1)"));

    talcite::ui::Button* carry = button(*one.modals()->current(), "Carry out 0");

    ought(carry != nullptr && !carry->enabled());

    ought(stored(loop, settings));
}

// Katalog z książkami nie staje się biblioteką: komunikat mówi, że porządkowanie jest na razie dla
// filmów i muzyki, a na dysku nic się nie zmienia.
TRIAL("Uporządkuj: katalog z książkami dostaje komunikat, a nie bibliotekę") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-ksiazki");

    std::error_code why;

    stdfs::create_directories(where / "Autor", why);

    std::ofstream{where / "Autor" / "Pierwsza.epub"} << "x";
    std::ofstream{where / "Autor" / "Druga.epub"} << "x";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));

    ought(awaited(loop, [&one] {
        return one.modals()->current() != nullptr &&
               anywhere(one.render({{0, 0}, {100, 30}}), "Tidying up works for film and music libraries only for now.");
    }));

    // Komunikat bez pudełek (U2): tytuł na ramce, treść tuż pod nią, w środku żadnej ramki MC.
    const talcite::View told = one.render({{0, 0}, {100, 30}});

    int title = -1;

    for (int y = 0; y < told.size().high && title < 0; ++y)
        if (read(told, y).find("═ Tidy up: twa-ksiazki ═") != std::string::npos) title = y;

    ought(title > 0);
    ought(read(told, title + 1).find("Tidying up works") != std::string::npos);

    for (int y = title; y < title + 5; ++y) ought(read(told, y).find("║┌") == std::string::npos);

    ought(!stdfs::exists(where / ".twa"));
    ought(twa::shelf::libraries(settings.get<std::vector<std::map<std::string, std::string>>>("libraries")).empty());
}

// Katalog z muzyką staje się biblioteką muzyki (L12d), a plan stawia utwory pod nazwy z układu.
// Panel nie ma szwu znaczników, więc album i utwory idą z nazw.
TRIAL("Uporządkuj: katalog z muzyką zakłada bibliotekę muzyki, plan nazywa utwory, komunikat mówi wynik") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-muzyka");

    std::error_code why;

    stdfs::create_directories(where / "Band" / "Album (1999)", why);

    std::ofstream{where / "Band" / "Album (1999)" / "1 - Song.flac"} << "x";
    std::ofstream{where / "Band" / "Album (1999)" / "1 - Song.lrc"} << "x";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const std::vector<twa::shelf::Library> known =
        twa::shelf::libraries(settings.get<std::vector<std::map<std::string, std::string>>>("libraries"));

    same(known.size(), std::size_t{1});

    if (!known.empty()) same(static_cast<int>(known.front().realm), static_cast<int>(Realm::music));

    const talcite::View plan = one.render({{0, 0}, {100, 30}});

    // Album, którego katalog zostaje, zaczyna się katalogiem, a zmiany nazw utworów stoją pod „+2".
    ought(anywhere(plan, "Certain (1)"));
    ought(anywhere(plan, "+2"));

    ought(pressed(one, U'o'));

    ought(showing<talcite::ui::Message>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Tidied up 1 of 1 items."));
    ought(stdfs::exists(where / "Band" / "Album (1999)" / "01 - Song.flac"));
    ought(stdfs::exists(where / "Band" / "Album (1999)" / "01 - Song.lrc"));
    ought(!stdfs::exists(where / "Band" / "Album (1999)" / "1 - Song.flac"));

    one.modals()->close();

    ought(stored(loop, settings));
}

// Po polsku Uporządkuj jest pod Alt+U, a menu mówi to samo; Cofnij i Ponów zostają pod Ctrl+Z
// i Ctrl+Y, a pomoc je wymienia.
TRIAL("Uporządkuj: po polsku pod Alt+U, menu i pomoc mówią to samo") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-porzadek-pl");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    const Bundled tongue{"pl-PL"};

    same(outcome(loop, twa::Lang::instance().read("pl-PL")), std::string{});

    {
        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

        one.visit(one.left(), where);

        ought(turned(loop, *one.left(), where));

        auto* wanted = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[3].get());

        ought(wanted != nullptr);
        same(wanted->text(), std::string{"Uporządkuj..."});
        same(wanted->hint(), std::string{"Alt+U"});

        auto* undo = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[4].get());
        auto* redo = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[5].get());
        auto* history = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[6].get());

        ought(undo != nullptr && redo != nullptr && history != nullptr);
        same(undo->text(), std::string{"Cofnij"});
        same(undo->hint(), std::string{"Ctrl+Z"});
        same(redo->text(), std::string{"Ponów"});
        same(redo->hint(), std::string{"Ctrl+Y"});
        same(history->text(), std::string{"Historia biblioteki..."});

        ought(pressed(one, U'u', talcite::ui::Mods{.alt = true}));
        ought(showing<twa::ui::PlanDialog>(loop, one));
        ought(anywhere(one.render({{0, 0}, {100, 30}}), "Wykonaj 1"));

        one.modals()->close();

        ought(pressed(one, talcite::ui::Code::f1));
        ought(anywhere(one.render({{0, 0}, {100, 40}}), "Alt+U"));
        ought(anywhere(one.render({{0, 0}, {100, 40}}), "Uporządkowanie biblioteki"));
        ought(anywhere(one.render({{0, 0}, {100, 40}}), "Cofnięcie ostatniego porządkowania biblioteki"));
        ought(anywhere(one.render({{0, 0}, {100, 40}}), "Ponowienie tego, co cofnięto"));

        one.modals()->close();

        ought(stored(loop, settings));
    }

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}

// Biblioteka, która już jest, ale z książkami, też dostaje komunikat — plan umie dziś filmy i muzykę.
TRIAL("Uporządkuj: biblioteka książek dostaje komunikat, a nie plan") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-ksiazki-biblioteka");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    same(outcome(loop, twa::shelf::founded(Library{where, Layout::jellyfin, Realm::book}, twa::codecs::json())),
         std::string{});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));

    ought(awaited(loop, [&one] {
        return one.modals()->current() != nullptr &&
               anywhere(one.render({{0, 0}, {100, 30}}), "Tidying up works for film and music libraries only for now.");
    }));

    ought(stdfs::exists(where / "Alien (1979).mkv"));
}

TRIAL("Uporządkuj: przerwanie i panel spoza biblioteki") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-porzadek-przerwa");
    const stdfs::path aside = nooked("twa-porzadek-obok");

    std::ofstream{aside / "plik.txt"} << "x";

    for (int one = 0; one < 12; ++one) std::ofstream{where / ("Film " + std::to_string(one) + " (" + std::to_string(1970 + one) + ").mkv")} << "x";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);
    one.visit(one.right(), aside);

    ought(turned(loop, *one.left(), where));
    ought(turned(loop, *one.right(), aside));

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    ought(pressed(one, U'o'));

    // Wykonanie rusza po zapisie wyborów do pamięci dopasowania — okno z paskiem staje chwilę później.
    ought(opened(loop, one));

    talcite::ui::Button* halt = button(*one.modals()->current(), "Abort");

    ought(halt != nullptr);

    ought(pressed(one, U'A'));

    ought(showing<talcite::ui::Message>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Stopped after"));

    one.modals()->close();

    // Odczyt panelu idzie przez pulę: obracamy pętlę, żeby ewentualna przeprowadzka zdążyła dojść.
    settled(loop, 60);

    same(one.right()->where(), aside);

    ought(stored(loop, settings));
}

// Miejsce zajęte po policzeniu planu pomija pozycję — reszta idzie dalej — a komunikat to mówi.
TRIAL("Uporządkuj: zajęte miejsce pomija pozycję, a komunikat to mówi") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-porzadek-zajete");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";
    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    std::error_code why;

    stdfs::create_directories(where / "Alien (1979)", why);
    std::ofstream{where / "Alien (1979)" / "Alien (1979).mkv"} << "ktoś inny";

    ought(pressed(one, U'o'));

    ought(showing<talcite::ui::Message>(loop, one));

    const talcite::View said = one.render({{0, 0}, {100, 30}});

    ought(anywhere(said, "Skipped 1"));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    ought(stdfs::exists(where / "Alien (1979).mkv"));

    one.modals()->close();

    ought(stored(loop, settings));
}

// --- Cofnij, ponów, historia ----------------------------------------------------------------------

namespace {

twa::codecs::Xml xml() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

Library film(const stdfs::path& where) { return Library{where, Layout::jellyfin, Realm::film}; }

// Biblioteka filmów z jednym porządkowaniem zrobionym bez ekranu.
History tidied_by_hand(const stdfs::path& where) {
    (void)founded(film(where), twa::codecs::json()).await();

    History history{where, twa::codecs::json()};

    (void)carried(history, planned(film(where), xml()).await()).await();

    return history;
}

bool said_in(talcite::Loop& loop, twa::ui::Panels& one, const std::string& text) {
    return awaited(loop, [&one, &text] {
        return one.modals()->current() != nullptr && anywhere(one.render({{0, 0}, {100, 30}}), text);
    });
}

bool undo_pressed(twa::ui::Panels& one) { return pressed(one, U'z', talcite::ui::Mods{.ctrl = true}); }

bool redo_pressed(twa::ui::Panels& one) { return pressed(one, U'y', talcite::ui::Mods{.ctrl = true}); }

// Pozycja menu `Command` pod numerem: 4 — Undo, 5 — Redo, 6 — Library history.
talcite::ui::MenuItem* commanded(twa::ui::Panels& one, std::size_t at) {
    return dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[2]->children()[at].get());
}

// Okno historii z menu, z kursorem na wierszu `row` (od najnowszego).
bool chronicle_at(talcite::Loop& loop, twa::ui::Panels& one, int row) {
    talcite::ui::MenuItem* wanted = commanded(one, 6);

    if (wanted == nullptr) return false;

    wanted->pick();

    if (!showing<twa::ui::HistoryDialog>(loop, one)) return false;

    (void)one.render({{0, 0}, {100, 30}});

    for (int at = 0; at < row; ++at)
        if (!pressed(one, talcite::ui::Code::down)) return false;

    return true;
}

struct Chronicle : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::HistoryDialog> window;

    explicit Chronicle(std::vector<Entry> entries)
        : window(std::make_shared<twa::ui::HistoryDialog>(std::move(entries), "/filmy")) {
        children().add(modals);
        (void)render({{0, 0}, {100, 30}});
        modals->open(window);
        (void)render({{0, 0}, {100, 30}});
    }

    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {100, 30}}); }
};

Entry entered(std::uint64_t number, Cause cause, std::vector<Step> steps, std::vector<std::size_t> starts) {
    Entry made;

    made.number = number;
    made.cause = cause;
    made.steps = std::move(steps);
    made.starts = std::move(starts);
    made.finished = true;

    return made;
}

// Sześć wpisów: porządkowanie z granicami (film luzem i zmiana nazwy katalogu), cofnięcie drugiej
// pozycji, zmiana spoza twa, przerwane porządkowanie sprzed granic pozycji, przerwane ponowienie
// z wyjęciem z kosza i przerwane porządkowanie z samym założonym katalogiem i granicą otwartej
// pozycji na końcu.
std::vector<Entry> chronicled() {
    Entry undo = entered(2, Cause::undo,
                         {Moved{"Heat (1995)/Heat (1995).mkv", "Heat (1995)/heat.mkv"}, Moved{"Heat (1995)", "heat"}}, {0});

    undo.reverts = 1;

    Entry legacy = entered(4, Cause::tidy, {Moved{"a.mkv", "A.mkv"}, Moved{"b.mkv", "B.mkv"}}, {});

    legacy.finished = false;

    Entry redo = entered(5, Cause::redo,
                         {Moved{".twa/trash/2/Alien (1979)", "Alien (1979)"},
                          Moved{"Alien (1979).mkv", "Alien (1979)/Alien (1979).mkv"}},
                         {0, 2});

    redo.reverts = 2;
    redo.finished = false;

    Entry open = entered(6, Cause::tidy, {Moved{"c.mkv", "C.mkv"}, Made{"Dom"}}, {0, 1, 2});

    open.finished = false;

    return {entered(1, Cause::tidy,
                    {Made{"Alien (1979)"}, Moved{"Alien (1979).mkv", "Alien (1979)/Alien (1979).mkv"},
                     Moved{"Alien (1979).srt", "Alien (1979)/Alien (1979).srt"}, Moved{"heat", "Heat (1995)"},
                     Moved{"Heat (1995)/heat.mkv", "Heat (1995)/Heat (1995).mkv"}},
                    {0, 3}),
            undo,
            entered(3, Cause::outside, {Seen{Noticed::appeared, "x.mkv"}, Seen{Noticed::vanished, "y.mkv"}}, {}),
            legacy,
            redo,
            open};
}

// Plan cofnięcia z pozycją do cofnięcia, taką, której już nie ma, i taką, która już wróciła.
Plan retraced() {
    Plan made;

    made.library = Library{"/filmy", Layout::jellyfin, Realm::film};
    made.cause = Cause::undo;
    made.reverts = 7;

    Placement back;
    back.from = "Alien (1979)/Alien (1979).mkv";
    back.to = "Alien (1979).mkv";
    back.steps = {Moved{"Alien (1979)/Alien (1979).mkv", "Alien (1979).mkv"}};
    back.standing = Standing::certain;

    Placement gone;
    gone.from = "Heat (1995)/Heat (1995).mkv";
    gone.to = "heat.mkv";
    gone.standing = Standing::unknown;

    Placement home;
    home.from = "Rocky (1976)/Rocky (1976).mkv";
    home.to = "rocky.mkv";
    home.standing = Standing::tidy;

    made.placements = {back, gone, home};

    return made;
}

}

// **Okno cofnięcia to okno planu, które mówi swoimi słowami**: sekcja do cofnięcia, rzeczy, których
// już nie ma, i tych, które już wróciły; prawa strona to stan po cofnięciu, wiersz stanu mówi, dokąd
// rzecz wraca albo że jej już nie ma, a przycisk — „Undo".
TRIAL("Plan: cofnięcie mówi swoimi sekcjami, a nieznane to rzeczy, których już nie ma") {
    Stage stage{retraced()};

    const talcite::View seen = stage.seen();

    ought(anywhere(seen, "To undo (1)"));
    ought(anywhere(seen, "Gone (1)"));
    ought(anywhere(seen, "Already back (1)"));
    ought(anywhere(seen, "After undo"));
    ought(anywhere(seen, "Goes back to: Alien (1979).mkv"));
    ought(button(*stage.window, "Undo 1") != nullptr);

    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "It is no longer on disk"));
}

// **Po porządkowaniu komunikat proponuje cofnięcie**: „Undo entry" otwiera okno planu z tytułem
// mówiącym, który wpis cofa, pozycje są do cofnięcia i zaznaczone, wiersz stanu mówi, dokąd rzecz
// wraca. Po cofnięciu dysk jest jak przedtem, komunikat — pod nazwą historii — nie proponuje już nic,
// a Undo z menu mówi, że nie ma czego cofać — wpis cofnięty w całości daje plan bez niczego do
// zrobienia.
TRIAL("Cofnij: przycisk po porządkowaniu cofa wpis przez okno planu, a potem nie ma czego cofać") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-przycisk");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";
    std::ofstream{where / "Alien (1979).srt"} << "napisy";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(pressed(one, U'o'));
    ought(said_in(loop, one, "Tidied up 1 of 1 items."));
    ought(!anywhere(one.render({{0, 0}, {100, 30}}), "Skipped"));
    ought(button(*one.modals()->current(), "Undo entry") != nullptr);

    ought(pressed(one, U'U'));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const talcite::View plan = one.render({{0, 0}, {100, 30}});

    ought(anywhere(plan, "Undo entry 1: Tidy up, items: 1"));
    ought(anywhere(plan, "To undo (1)"));
    ought(anywhere(plan, "After undo"));
    ought(anywhere(plan, native("[x] Alien (1979)/Alien (1979).mkv")));
    ought(anywhere(plan, "Goes back to: Alien (1979).mkv"));
    ought(button(*one.modals()->current(), "Undo 1") != nullptr);

    ought(pressed(one, U'U'));
    ought(said_in(loop, one, "Undid 1 of 1 items."));

    const talcite::View said = one.render({{0, 0}, {100, 30}});

    ought(anywhere(said, "History: twa-cofnij-przycisk"));
    ought(button(*one.modals()->current(), "Undo entry") == nullptr);
    ought(stdfs::exists(where / "Alien (1979).mkv"));
    ought(stdfs::exists(where / "Alien (1979).srt"));
    ought(!stdfs::exists(where / "Alien (1979)"));

    one.modals()->close();

    ought(commanded(one, 4) != nullptr);

    commanded(one, 4)->pick();

    ought(said_in(loop, one, "Nothing to undo."));

    one.modals()->close();

    ought(stored(loop, settings));
}

// Porządkowanie, z którego nic się nie udało, nie proponuje cofnięcia — nie ma czego.
TRIAL("Cofnij: porządkowanie bez skutku nie proponuje cofnięcia") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-bez-skutku");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    std::error_code why;

    stdfs::create_directories(where / "Alien (1979)", why);
    std::ofstream{where / "Alien (1979)" / "Alien (1979).mkv"} << "ktoś inny";

    ought(pressed(one, U'o'));
    ought(said_in(loop, one, "Skipped 1"));
    ought(button(*one.modals()->current(), "Undo entry") == nullptr);

    one.modals()->close();

    ought(stored(loop, settings));
}

// **Ctrl+Z i Ctrl+Y**: cofnięcie bierze najnowszą czynność, ponowienie — cofnięcie zrobione po
// ostatniej czynności. Ponowione cofnięcie nie ma już czego ponawiać, a cofnięcie ponowienia to
// znowu Ctrl+Z — i to cofnięcie da się ponowić. Wyjęcie z kosza i włożenie do niego nie jest
// miejscem pozycji ani wierszem z koszem. Nowe porządkowanie ucina gałąź ponowień, jak nowa zmiana
// w edytorze.
TRIAL("Cofnij i ponów: Ctrl+Z i Ctrl+Y idą przez okno planu, a nowe porządkowanie ucina ponowienia") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-ponow");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    ought(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(undo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 1: Tidy up, items: 1"));
    ought(pressed(one, U'U'));
    ought(said_in(loop, one, "Undid 1 of 1 items."));
    ought(stdfs::exists(where / "Alien (1979).mkv"));

    one.modals()->close();

    ought(redo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const talcite::View redo = one.render({{0, 0}, {100, 30}});

    ought(anywhere(redo, "Redo entry 2: Undid entry 1"));
    ought(anywhere(redo, "To redo (1)"));
    ought(anywhere(redo, "After redo"));
    ought(anywhere(redo, native("Goes again to: Alien (1979)/Alien (1979).mkv")));
    ought(button(*one.modals()->current(), "Redo 1") != nullptr);

    ought(pressed(one, talcite::ui::Code::right));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), native("Alien (1979)/")));
    ought(!anywhere(one.render({{0, 0}, {100, 30}}), ".twa"));

    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Redid 1 of 1 items."));
    ought(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));

    one.modals()->close();

    ought(redo_pressed(one));
    ought(said_in(loop, one, "Nothing to redo."));

    one.modals()->close();

    ought(undo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));

    const talcite::View back = one.render({{0, 0}, {100, 30}});

    ought(anywhere(back, "Undo entry 3: Redid: undid entry 2"));
    ought(anywhere(back, native("[x] Alien (1979)/Alien (1979).mkv")));
    ought(anywhere(back, "Goes back to: Alien (1979).mkv"));

    ought(pressed(one, talcite::ui::Code::right));
    ought(!anywhere(one.render({{0, 0}, {100, 30}}), ".twa"));

    ought(pressed(one, U'U'));
    ought(said_in(loop, one, "Undid 1 of 1 items."));

    one.modals()->close();

    ought(redo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Redo entry 4: Undid entry 3"));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), native("Goes again to: Alien (1979)/Alien (1979).mkv")));
    ought(pressed(one, talcite::ui::Code::escape));

    (void)carried(history, planned(film(where), xml()).await()).await();

    ought(commanded(one, 5) != nullptr);

    commanded(one, 5)->pick();

    ought(said_in(loop, one, "Nothing to redo."));

    one.modals()->close();

    same(history.entries().await().size(), std::size_t{5});
}

// Wrzucenie z zewnątrz (L8) jest czynnością jak porządkowanie: Ctrl+Z je cofa, a wrzucenie po
// cofnięciu ucina gałąź ponowień.
TRIAL("Cofnij i ponów: wrzucenie jest czynnością") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-wrzucenie");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    const Entry first = history.entries().await().back();

    (void)carried(history, reversed(history, first).await()).await();

    std::error_code why;

    stdfs::create_directories(where / "Heat (1995)", why);
    std::ofstream{where / "Heat (1995)" / "Heat (1995).mkv"} << "wideo";

    (void)history.inventoried().await();

    Entry dropped = history.begun(Cause::drop).await();

    dropped.steps = {Moved{"heat.mkv", "Heat (1995)/Heat (1995).mkv"}};
    dropped.starts = {0};
    dropped.finished = true;

    history.noted(dropped).await();

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(redo_pressed(one));
    ought(said_in(loop, one, "Nothing to redo."));

    one.modals()->close();

    ought(undo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 3: Drop in, items: 1"));
    ought(pressed(one, talcite::ui::Code::escape));
}

// Cofnięcie, którego jedyną pozycją jest kolizja, pokazuje się w oknie — człowiek ma wiedzieć, czemu
// nic się nie cofnie — zamiast mówić, że nie ma czego.
TRIAL("Cofnij: sama kolizja pokazuje się w oknie") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-kolizja");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    (void)tidied_by_hand(where);

    std::ofstream{where / "Alien (1979).mkv"} << "ktoś inny";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(undo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Clashes (1)"));
    ought(pressed(one, talcite::ui::Code::escape));
}

// Poza biblioteką Ctrl+Z i Ctrl+Y nic nie robią — nie ma historii, którą dałoby się pokazać.
TRIAL("Cofnij i ponów: poza biblioteką nic się nie dzieje") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-poza");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    ought(undo_pressed(one));
    settled(loop, 40);
    ought(one.modals()->current() == nullptr);

    ought(redo_pressed(one));
    settled(loop, 40);
    ought(one.modals()->current() == nullptr);
    ought(!stdfs::exists(where / ".twa"));
}

// **Okno historii**: wpisy od najnowszego, każdy jednym zdaniem; pod nimi kroki wpisu pod kursorem
// w widoku różnic, po pozycji na kawałek, a pierwszym wierszem pozycji jest jej przeniesienie —
// w cofnięciu ostatnie, wyjęcie z kosza się nie liczy; pozycja z samym założonym katalogiem to
// wiersz z samą prawą stroną. Wpisu spoza twa nie da się cofnąć, a do stanu po najnowszym nie ma po
// co wracać — przyciski gasną. Okno tylko wybiera numer wpisu, a główny przycisk to „Undo entry".
TRIAL("Historia: okno pokazuje wpisy i kroki, a przyciski oddają wybrany wpis") {
    {
        Chronicle stage{chronicled()};

        const talcite::View seen = stage.seen();

        ought(anywhere(seen, "History: filmy"));
        ought(anywhere(seen, "Tidy up, items: 2 (unfinished)"));
        ought(anywhere(seen, "Redid: undid entry 2 (unfinished)"));
        ought(anywhere(seen, "Tidy up, moves: 2 (unfinished)"));
        ought(anywhere(seen, "Changes outside twa: 2"));
        ought(anywhere(seen, "Undid entry 1"));
        ought(anywhere(seen, "Tidy up, items: 2"));
        ought(anywhere(seen, "Before"));
        ought(anywhere(seen, "C.mkv"));
        ought(anywhere(seen, native("Dom/")));
        ought(anywhere(seen, "[< Undo entry >]"));

        ought(button(*stage.window, "Undo entry") != nullptr && button(*stage.window, "Undo entry")->enabled());
        ought(button(*stage.window, "Return to this state") != nullptr &&
              !button(*stage.window, "Return to this state")->enabled());

        ought(pressed(stage, talcite::ui::Code::down));
        ought(anywhere(stage.seen(), native("Alien (1979)/Alien (1979).mkv")));
        ought(!anywhere(stage.seen(), ".twa"));
        ought(button(*stage.window, "Return to this state")->enabled());

        ought(pressed(stage, talcite::ui::Code::down));
        ought(anywhere(stage.seen(), "a.mkv"));
        ought(anywhere(stage.seen(), "B.mkv"));

        ought(pressed(stage, talcite::ui::Code::down));
        ought(anywhere(stage.seen(), "x.mkv"));
        ought(anywhere(stage.seen(), "y.mkv"));
        ought(!button(*stage.window, "Undo entry")->enabled());

        ought(pressed(stage, talcite::ui::Code::down));
        ought(anywhere(stage.seen(), native("Heat (1995)/")));
        ought(anywhere(stage.seen(), native("heat/")));
        ought(button(*stage.window, "Undo entry")->enabled());

        ought(pressed(stage, talcite::ui::Code::down));
        ought(anywhere(stage.seen(), native("Alien (1979)/Alien (1979).mkv")));
        ought(anywhere(stage.seen(), native("Heat (1995)/")));

        ought(pressed(stage, U'U'));
        same(stage.window->reverting(), std::optional<std::uint64_t>{1});
        ought(!stage.window->returning().has_value());
        ought(stage.modals->current() == nullptr);
    }

    {
        Chronicle stage{chronicled()};

        ought(pressed(stage, talcite::ui::Code::down));
        ought(pressed(stage, talcite::ui::Code::down));
        ought(pressed(stage, talcite::ui::Code::down));
        ought(pressed(stage, U'R'));
        same(stage.window->returning(), std::optional<std::uint64_t>{3});
        ought(!stage.window->reverting().has_value());
    }

    {
        Chronicle stage{chronicled()};

        ought(pressed(stage, talcite::ui::Code::escape));
        ought(!stage.window->returning().has_value());
        ought(!stage.window->reverting().has_value());
        ought(stage.modals->current() == nullptr);
    }
}

// Biblioteka bez wpisów mówi, że historii jeszcze nie ma; poza biblioteką okna nie ma wcale.
TRIAL("Historia: bez wpisów komunikat, poza biblioteką nic") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-historia-pusta");
    const stdfs::path aside = nooked("twa-historia-obok");

    same(outcome(loop, founded(film(where), twa::codecs::json())), std::string{});

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), aside);

    ought(awaited(loop, [&one, &aside] { return one.left()->where() == aside; }));
    ought(commanded(one, 6) != nullptr);

    commanded(one, 6)->pick();
    settled(loop, 40);
    ought(one.modals()->current() == nullptr);

    one.visit(one.left(), where);

    ought(awaited(loop, [&one, &where] { return one.left()->where() == where; }));

    commanded(one, 6)->pick();

    ought(said_in(loop, one, "No history yet."));
}

// Drugie Ctrl+Z sięga wcześniejszego wpisu: ostatni jest już cofnięty w całości, więc szukanie idzie
// dalej. Okno historii cofa wskazany wpis, choćby nie był najnowszy — a wpis cofnięty w całości mówi,
// że nie ma czego cofać.
TRIAL("Cofnij: drugie Ctrl+Z sięga wcześniejszego wpisu, a okno historii cofa wskazany") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-cofnij-dalej");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    (void)carried(history, planned(film(where), xml()).await()).await();

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(undo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 3: Tidy up, items: 1"));
    ought(pressed(one, U'U'));
    ought(said_in(loop, one, "Undid 1 of 1 items."));

    one.modals()->close();

    ought(chronicle_at(loop, one, 1));
    ought(pressed(one, U'U'));
    ought(said_in(loop, one, "Nothing to undo."));

    one.modals()->close();

    ought(chronicle_at(loop, one, 3));
    ought(pressed(one, U'U'));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 1: Tidy up, items: 1"));
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);

    ought(undo_pressed(one));
    ought(showing<twa::ui::PlanDialog>(loop, one));
    ought(anywhere(one.render({{0, 0}, {100, 30}}), "Undo entry 1: Tidy up, items: 1"));
    ought(pressed(one, talcite::ui::Code::escape));
}

// **Wróć do tego stanu**: późniejsze wpisy cofają się po kolei od najnowszego, każdy własnym wpisem —
// cofnięcie cofnięcia to ponowienie, a zmianę spoza twa (tu: film dołożony przed drugim
// porządkowaniem) się przeskakuje. Okno pyta raz; komunikat mówi, do którego stanu wrócono, a panel
// widzi nowy stan.
TRIAL("Historia: powrót do stanu cofa późniejsze wpisy po kolei, łącznie z cofnięciami") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-historia-powrot");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    const Entry second = carried(history, planned(film(where), xml()).await()).await().value();

    (void)carried(history, reversed(history, second).await()).await();

    ought(stdfs::exists(where / "Heat (1995).mkv"));

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(chronicle_at(loop, one, 1));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Return to the state after entry 3? Entries to undo: 1."));
    ought(pressed(one, U'Y'));
    ought(said_in(loop, one, "Back to the state after entry 3."));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));

    one.modals()->close();

    ought(awaited(loop, [&one, &where] {
        for (const auto& entry : one.left()->entries())
            if (entry.where == where / "Heat (1995)") return true;

        return false;
    }));

    ought(chronicle_at(loop, one, 4));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 3."));
    ought(pressed(one, U'Y'));
    ought(said_in(loop, one, "Back to the state after entry 1."));
    ought(stdfs::exists(where / "Heat (1995).mkv"));
    ought(stdfs::exists(where / "Alien (1979)" / "Alien (1979).mkv"));

    const std::vector<Entry> all = history.entries().await();

    same(all.size(), std::size_t{8});
    same(all[1].cause, Cause::outside);
    same(all[4].cause, Cause::redo);
    same(all[4].reverts, std::optional<std::uint64_t>{4});
    same(all[5].cause, Cause::undo);
    same(all[5].reverts, std::optional<std::uint64_t>{5});
    same(all[6].cause, Cause::redo);
    same(all[6].reverts, std::optional<std::uint64_t>{4});
    same(all[7].cause, Cause::undo);
    same(all[7].reverts, std::optional<std::uint64_t>{3});

    one.modals()->close();
}

// Powrót nie pyta, gdy późniejsze są same zmiany spoza twa, a „No" niczego nie rusza. Wpis, który
// już wrócił sam (tu: film przeniesiony z powrotem ręką), przeskakuje się, zamiast zapisywać pusty
// wpis.
TRIAL("Historia: powrót bez pytania, odmowa i wpis, który już wrócił") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-historia-bez-pytania");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    (void)carried(history, planned(film(where), xml()).await()).await();

    std::error_code why;

    stdfs::rename(where / "Heat (1995)" / "Heat (1995).mkv", where / "Heat (1995).mkv", why);
    stdfs::remove(where / "Heat (1995)", why);

    ought(history.noticed().await().has_value());

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(chronicle_at(loop, one, 1));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Back to the state after entry 3."));
    ought(!anywhere(one.render({{0, 0}, {100, 30}}), "Entries to undo"));

    one.modals()->close();

    ought(chronicle_at(loop, one, 3));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 1."));
    ought(pressed(one, U'N'));
    settled(loop, 40);
    ought(one.modals()->current() == nullptr);

    ought(chronicle_at(loop, one, 3));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 1."));
    ought(pressed(one, U'Y'));
    ought(said_in(loop, one, "Back to the state after entry 1."));
    same(history.entries().await().size(), std::size_t{4});

    one.modals()->close();
}

// Abort zaraz po „Yes" zatrzymuje powrót przed pierwszym wpisem: nic się nie cofa, w historii nie
// przybywa pustego wpisu, a komunikat mówi, ile wpisów zdążyło.
TRIAL("Historia: przerwanie zatrzymuje powrót") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-historia-przerwa");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    (void)carried(history, planned(film(where), xml()).await()).await();

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(chronicle_at(loop, one, 2));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 1."));
    ought(pressed(one, U'Y'));
    ought(pressed(one, U'A'));
    ought(said_in(loop, one, "Stopped after 0 of 1 entries."));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    same(history.entries().await().size(), std::size_t{3});

    one.modals()->close();
}

// Kolizja zatrzymuje powrót przed wykonaniem wpisu, na którym stanęła, a komunikat mówi gdzie.
TRIAL("Historia: kolizja zatrzymuje powrót, a komunikat mówi gdzie") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-historia-kolizja");

    std::ofstream{where / "Alien (1979).mkv"} << "wideo";

    History history = tidied_by_hand(where);

    std::ofstream{where / "Heat (1995).mkv"} << "wideo";

    (void)carried(history, planned(film(where), xml()).await()).await();

    std::ofstream{where / "Heat (1995).mkv"} << "ktoś inny";

    twa::ui::Panels one{settings, xml()};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(chronicle_at(loop, one, 2));
    ought(pressed(one, U'R'));
    ought(said_in(loop, one, "Return to the state after entry 1? Entries to undo: 1."));
    ought(pressed(one, U'Y'));
    ought(said_in(loop, one, "Stopped at entry 3: a clash at Heat (1995).mkv."));
    ought(stdfs::exists(where / "Heat (1995)" / "Heat (1995).mkv"));
    same(history.entries().await().size(), std::size_t{3});

    one.modals()->close();
}

// Pytanie (F8 i inne) też jest komunikatem bez pudełek (U2): tytuł na ramce, w środku bez ramek MC.
TRIAL("Pytanie: tytuł na ramce, bez pudełek w środku") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-f8");

    std::ofstream{where / "plik.txt"} << "x";

    twa::ui::Panels one{settings};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {100, 30}});

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::f8));
    ought(opened(loop, one));

    const talcite::View asked = one.render({{0, 0}, {100, 30}});

    int title = -1;

    for (int y = 0; y < asked.size().high && title < 0; ++y)
        if (read(asked, y).find("═ Delete ═") != std::string::npos) title = y;

    ought(title > 0);

    for (int y = title; y < title + 5; ++y) ought(read(asked, y).find("║┌") == std::string::npos);

    one.modals()->close();
    settled(loop);
}

// Zator Pleksa (L11c) mówi swój powód w wierszu pod widokiem, za rozpoznaniem.
TRIAL("Plan: zator części mówi powód w oknie") {
    Plan made;

    made.library = Library{"/filmy", Layout::plex, Realm::film};

    Placement heat;
    heat.from = "Heat (1995)";
    heat.to = "Heat (1995)";
    heat.recognition = known("Heat", 1995, Certainty::high, {Evidence::folder});
    heat.standing = Standing::doubtful;
    heat.doubts = {Doubt::parts_many};

    made.placements = {heat};

    Stage stage{made};

    ought(anywhere(stage.seen(), "Plex plays at most 8 parts"));

    made.placements.front().doubts = {Doubt::parts_mixed};

    Stage mixed{made};

    ought(anywhere(mixed.seen(), "· Plex needs every part"));
}

namespace {

// Źródło obrazów dla okna planu: nie szuka, ma obraz dla każdej karty albumu.
class Pictured : public twa::shelf::Source {
public:
    [[nodiscard]] std::string_view name() const override { return "Okładki"; }

    [[nodiscard]] std::string_view id() const override { return "okladki"; }

    [[nodiscard]] bool suits(Kind) const override { return false; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[card = one.card](auto resolve, auto) { resolve(card); }};
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};
    }

    [[nodiscard]] bool pictures(const Card& one) const override { return one.identity.kind == Kind::album; }
};

}

// Album w oknie planu (L12d): wykonawca przed tytułem, wątpliwości ze znaczników, a przy kandydacie
// z obrazem — pole okładek zamiast plakatów.
TRIAL("Plan: album mówi wykonawcą i wątpliwościami ze znaczników, a obraz to okładki") {
    Plan made;

    made.library = Library{"/muzyka", Layout::plex, Realm::music};

    Placement wall;
    wall.from = "pink floyd/the wall";
    wall.to = "Pink Floyd/The Wall (1979)";
    wall.steps = {Moved{wall.from, wall.to}};
    wall.recognition = known("The Wall", 1979, Certainty::low, {Evidence::tags});
    wall.recognition->identity.kind = Kind::album;
    wall.recognition->identity.by = "Pink Floyd";
    wall.standing = Standing::doubtful;
    wall.doubts = {Doubt::tags_mixed};
    wall.parts = {Part{"pink floyd/the wall/a.mp3", Identity{Kind::track, "A"}, {}},
                  Part{"pink floyd/the wall/b.mp3", Identity{Kind::track, "B"}, {}}};

    made.placements = {wall};

    // Okno szerokie, bo zdanie o albumie z wątpliwością jest dłuższe niż sto kolumn.
    const auto seen_in = [](const Plan& plan, std::optional<Search> search) {
        talcite::ui::Root root;

        const auto modals = std::make_shared<talcite::ui::Modals>();
        const auto window = std::make_shared<twa::ui::PlanDialog>(plan, std::move(search));

        root.children().add(modals);
        (void)root.render({{0, 0}, {160, 30}});
        modals->open(window);

        return root.render({{0, 0}, {160, 30}});
    };

    ought(anywhere(seen_in(made, std::nullopt), "Pink Floyd — The Wall (1979)"));
    ought(anywhere(seen_in(made, std::nullopt), "· the tracks disagree on the album"));
    ought(anywhere(seen_in(made, std::nullopt), "· 2 tracks"));
    ought(!anywhere(seen_in(made, std::nullopt), "episodes"));

    // Album z utworami w kolizji mówi, które miejsce zajęte — jak film, nie jak serial.
    {
        Plan clashing = made;

        clashing.placements.front().standing = Standing::clashing;

        ought(anywhere(seen_in(clashing, std::nullopt), "Target taken: " + native("Pink Floyd/The Wall (1979)")));
    }

    made.placements.front().doubts = {Doubt::tags_unlike};

    ought(anywhere(seen_in(made, std::nullopt), "· the tags disagree with the folder name"));

    Candidate lead;

    lead.source = "musicbrainz";
    lead.id = "f2026101";
    lead.card.identity.kind = Kind::album;
    lead.card.identity.title = "The Wall";
    lead.card.identity.by = "Pink Floyd";
    lead.card.identity.years.from = 1979;

    made.placements.front().doubts.clear();
    made.placements.front().steps.push_back(Wrote{"Pink Floyd/The Wall (1979)/album.nfo", true});
    made.placements.front().candidates = {Ranked{lead, 0.95}};
    made.placements.front().chosen = 0;
    made.placements.front().standing = Standing::certain;

    Search search;

    search.sources = {talcite::Seam<twa::shelf::Source>{std::make_shared<Pictured>()}};

    const talcite::View seen = seen_in(made, search);

    ought(anywhere(seen, "Pink Floyd — The Wall (1979) — from MusicBrainz"));
    ought(anywhere(seen, "Covers for the ticked"));
    ought(!anywhere(seen, "Posters for the ticked"));

    // Album ma jedno NFO — wiersz stanu mówi jego nazwą, a nie licznikiem jak przy odcinkach.
    ought(anywhere(seen, "· new NFO: album.nfo"));
    ought(!anywhere(seen, "NFO new:"));
}

// **Raport planu** (przed próbą na NAS-ie): sekcje w porządku okna, pozycja skąd i dokąd, zdanie
// o rozpoznaniu i każdy krok znakiem; w porządku — sama liczba.
TRIAL("Plan: raport mówi to, co okno, cały naraz") {
    const std::string text = twa::ui::reported(drawn());

    ought(text.find("Tidy up: filmy") != std::string::npos);
    ought(text.find("Certain (2)") != std::string::npos);
    ought(text.find("To confirm (1)") != std::string::npos);
    ought(text.find("Clashes (1)") != std::string::npos);
    ought(text.find("In order (1)") != std::string::npos);
    ought(text.find(talcite::fs::to_string(drawn().library.root) + "\n") != std::string::npos);
    ought(text.find("\n  Alien (1979).mkv → Alien (1979)\n") != std::string::npos);
    ought(text.find("Alien (1979) · recognized from the file name, certainty high") != std::string::npos);
    ought(text.find("+ Alien (1979)") != std::string::npos);
    ought(text.find(native("Alien (1979).srt → Alien (1979)/Alien (1979).srt")) != std::string::npos);
    ought(text.find("Not recognized — stays where it is") != std::string::npos);

    // Sekcje w porządku okna: pewne, do potwierdzenia, kolizje, nieznane.
    ought(text.find("Certain (2)") < text.find("To confirm (1)"));
    ought(text.find("To confirm (1)") < text.find("Clashes (1)"));
    ought(text.find("Clashes (1)") < text.find("Unknown (1)"));
}

// Przycisk zapisuje raport do `.twa/reports` w korzeniu biblioteki i mówi, gdzie; gdy się nie da —
// mówi dlaczego.
TRIAL("Plan: przycisk Report zapisuje raport w bibliotece") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-raport");

    Plan made = drawn();

    made.library.root = root;

    Stage stage{made};

    talcite::ui::Button* report = button(*stage.window, "Report");

    ought(report != nullptr);

    if (report == nullptr) return;

    report->focus();

    ought(pressed(stage, talcite::ui::Code::enter));

    ought(awaited(loop, [&] { return anywhere(stage.seen(), "Report saved:"); }));
    ought(!anywhere(stage.seen(), "Cannot save"));

    std::error_code why;

    std::vector<stdfs::path> found;

    for (const auto& one : stdfs::directory_iterator{root / ".twa" / "reports", why}) found.push_back(one.path());

    same(found.size(), std::size_t{1});

    if (found.size() == 1) {
        ought(talcite::fs::to_string(found.front().filename()).starts_with("plan-"));
        ought(talcite::fs::to_string(found.front().extension()) == ".txt");

        std::ifstream input{found.front(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        same(text, twa::ui::reported(made));
    }

    // Biblioteka, której nie ma, nie dostaje raportu — okno mówi dlaczego.
    Plan nowhere = drawn();

    nowhere.library.root = root / "plik.txt";

    std::ofstream{root / "plik.txt"} << "x";

    Stage failing{nowhere};

    talcite::ui::Button* other = button(*failing.window, "Report");

    ought(other != nullptr);

    if (other == nullptr) return;

    other->focus();

    ought(pressed(failing, talcite::ui::Code::enter));
    ought(awaited(loop, [&] { return anywhere(failing.seen(), "Cannot save the report:"); }));
}
