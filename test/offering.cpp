#include "twa/panels.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/field.hpp"
#include "talcite/loop.hpp"
#include "talcite/message.hpp"
#include "talcite/select.hpp"
#include "twa/acceptdialog.hpp"
#include "twa/codecs.hpp"
#include "twa/invitationsdialog.hpp"
#include "twa/invitedialog.hpp"
#include "twa/porter.hpp"
#include "twa/plandialog.hpp"
#include "twa/receiveddialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include "giving.hpp"
#include "proving.hpp"
#include "scanner.hpp"
#include "stage.hpp"
#include "xml.hpp"

// **Udostępnianie na ekranie** (S1c): menu Polecenia → Udostępnij..., Zaproszenia..., Przyjęte...,
// okna i rozmowa ekranu z prawdziwym demonem na pętli zwrotnej (`Panels::sharing_at`). Demon próby
// stoi już, więc ekran go nie budzi.

namespace {

namespace stdfs = std::filesystem;

using namespace sharing;
using namespace std::chrono_literals;

twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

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

void fields(talcite::ui::Node& under, std::vector<talcite::ui::Field*>& into) {
    if (auto* mine = dynamic_cast<talcite::ui::Field*>(&under)) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) fields(*under.children()[at], into);
}

void gathered_selects(talcite::ui::Node& under, std::vector<talcite::ui::Select*>& into) {
    if (auto* mine = dynamic_cast<talcite::ui::Select*>(&under)) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered_selects(*under.children()[at], into);
}

std::vector<talcite::ui::Field*> fields(twa::ui::Panels& one) {
    std::vector<talcite::ui::Field*> made;

    fields(*one.modals()->current(), made);

    return made;
}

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

bool soon_says(talcite::Loop& loop, twa::ui::Panels& one, const std::string& what) {
    return awaited(loop, [&one, &what] { return says(one, what); });
}

// Ustawienia próby w jej katalogu; biblioteka filmów, gdy próba jej potrzebuje.
struct Desk {
    stdfs::path root;
    twa::Settings settings;

    explicit Desk(const std::string& name)
        : root(nooked(name)), settings(root / "ustawienia" / "settings.json") {
        std::error_code why;

        stdfs::create_directories(root / "ustawienia", why);
    }

    stdfs::path library() {
        const stdfs::path made = root / "Filmy";

        std::error_code why;

        stdfs::create_directories(made, why);

        const std::vector<twa::shelf::Library> one{twa::shelf::Library{made}};

        settings.set("libraries", twa::shelf::listed(one));

        return made;
    }
};

std::vector<twa::share::Invitation> invitations_of(const talcite::json::Value* list) {
    std::vector<twa::share::Invitation> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const talcite::json::Value& each : *list->array())
        if (std::optional<twa::share::Invitation> one = twa::share::understood(each)) made.push_back(*one);

    return made;
}

// Router, który otwiera port pod podanym adresem zewnętrznym — od razu i zawsze.
class Doorman : public twa::share::Porter {
public:
    explicit Doorman(talcite::net::Address outside) : outside_(std::move(outside)) {}

    [[nodiscard]] talcite::Promise<talcite::net::Opening> opened(std::uint16_t inside, std::chrono::seconds lasting) override {
        const talcite::net::Opening made{talcite::net::Opener::upnp, talcite::net::Carrier::tcp, inside, outside_, lasting};

        return talcite::Promise<talcite::net::Opening>{[made](auto resolve, auto) { resolve(made); }};
    }

    [[nodiscard]] talcite::Promise<void> closed(talcite::net::Opening) override {
        return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
    }

private:
    talcite::net::Address outside_;
};

bool opened_door(const Giving& giving) {
    const auto until = std::chrono::steady_clock::now() + patience;

    while (std::chrono::steady_clock::now() < until) {
        const twa::share::Answer got = giving.asked("where");
        const talcite::json::Value* where = got.ok ? talcite::json::member(*got.ok, "where") : nullptr;
        const talcite::json::Value* door = where != nullptr ? talcite::json::member(*where, "door") : nullptr;

        if (door != nullptr && door->type() != talcite::json::Type::null) return true;

        std::this_thread::sleep_for(20ms);
    }

    return false;
}

void commanded(twa::ui::Panels& one, char32_t letter) {
    (void)one.render({{0, 0}, {120, 34}});
    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'C'));
    ought(pressed(one, letter));
}

}

TRIAL("Udostępnianie na ekranie: Udostępnij z panelu zakłada zaproszenie i pokazuje kod z adresami") {
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-udostepnij");
    const Giving giving{film.root};
    Desk desk{"twa-ekran-udostepnij-biurko"};

    twa::ui::Panels one{desk.settings, coded()};

    one.sharing_at(giving.runtime(), std::nullopt);
    one.visit(one.left(), film.folder.parent_path());

    ought(turned(loop, *one.left(), film.folder.parent_path()));

    one.left()->mark(twa::ui::Filter{"Heat (1995)", false}, true);

    commanded(one, U'a');

    ought(showing<twa::ui::InviteDialog>(loop, one));
    ought(says(one, "Share"));
    ought(says(one, "Heat (1995)"));

    picked(one, "OK");

    ought(soon_says(loop, one, "Code: "));
    ought(says(one, "Give the code"));
    ought(says(one, "The router did not open a port"));

    // Adresy z tej sieci takie, jakie zna demon — albo „none", gdy ten komputer żadnych nie ma.
    const twa::share::Answer where = giving.asked("where");
    const talcite::json::Value* place = where.ok ? talcite::json::member(*where.ok, "where") : nullptr;
    const talcite::json::Value* near = place != nullptr ? talcite::json::member(*place, "near") : nullptr;
    const bool none = near == nullptr || near->array() == nullptr || near->array()->empty();

    ought(says(one, none ? std::string{"In this network: none"} : "In this network: " + text_of(&near->array()->front())));

    const twa::share::Answer listed = giving.asked("list");
    const std::vector<twa::share::Invitation> all =
        invitations_of(listed.ok ? talcite::json::member(*listed.ok, "invitations") : nullptr);

    ought(all.size() == 1);

    if (all.size() == 1) {
        same(all.front().name, std::string{"Heat (1995)"});
        same(all.front().scope, std::vector<stdfs::path>{film.folder});
        ought(says(one, all.front().code.label + "-"));
    }
}

TRIAL("Udostępnianie na ekranie: okno zaproszenia pilnuje liczb i rodzajów") {
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-liczby");
    const Giving giving{film.root};
    Desk desk{"twa-ekran-liczby-biurko"};

    twa::ui::Panels one{desk.settings, coded()};

    one.sharing_at(giving.runtime(), std::nullopt);
    one.visit(one.left(), film.folder.parent_path());

    ought(turned(loop, *one.left(), film.folder.parent_path()));

    one.left()->mark(twa::ui::Filter{"Heat (1995)", false}, true);

    commanded(one, U'a');

    ought(showing<twa::ui::InviteDialog>(loop, one));

    const std::vector<talcite::ui::Field*> typed = fields(one);

    same(typed.size(), std::size_t{5});

    if (typed.size() != 5) return;

    typed[1]->text("dużo");
    picked(one, "OK");

    ought(dynamic_cast<twa::ui::InviteDialog*>(one.modals()->current()) != nullptr);
    ought(says(one, "Limits take whole numbers above zero."));

    typed[1]->text("0");
    picked(one, "OK");

    ought(says(one, "Limits take whole numbers above zero."));

    typed[1]->text("3");
    typed[2]->text("2");
    typed[3]->text("");
    typed[4]->text("500");
    picked(one, "OK");

    ought(soon_says(loop, one, "Code: "));

    const twa::share::Answer listed = giving.asked("list");
    const std::vector<twa::share::Invitation> all =
        invitations_of(listed.ok ? talcite::json::member(*listed.ok, "invitations") : nullptr);

    ought(all.size() == 1);

    if (all.size() == 1) {
        ought(all.front().limits.files == std::optional<std::uint64_t>{3});
        ought(all.front().limits.bytes == std::optional<std::uint64_t>{2'000'000'000});
        ought(!all.front().limits.persons.has_value());
        ought(all.front().limits.speed == std::optional<std::uint64_t>{500 * 1024});
        ought(all.front().limits.until.has_value());
    }
}

TRIAL("Udostępnianie na ekranie: bez wskazania i bez demona — zdanie, nie okno") {
    talcite::Loop loop;

    Desk desk{"twa-ekran-bez"};

    twa::ui::Panels one{desk.settings, coded()};

    const stdfs::path empty = desk.root / "pusto";

    std::error_code why;

    stdfs::create_directories(empty, why);

    one.sharing_at(desk.root / "nie-ma-demona", std::nullopt);
    one.visit(one.left(), empty);

    ought(awaited(loop, [&one, &empty] { return one.left()->where() == empty; }));

    commanded(one, U'a');

    ought(soon_says(loop, one, "First point at something in the panel to share."));

    one.modals()->close();

    // „Ten komputer" pokazuje miejsca, nie rzeczy do udostępnienia — kursor na nich to też nic.
    one.visit(one.left(), {});

    ought(awaited(loop, [&one] { return one.left()->computer(); }));

    commanded(one, U'a');

    ought(soon_says(loop, one, "First point at something in the panel to share."));

    one.modals()->close();

    commanded(one, U'I');

    ought(soon_says(loop, one, "Sharing refused"));
}

TRIAL("Udostępnianie na ekranie: wykaz zaproszeń wstrzymuje, wznawia i odwołuje") {
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-wykaz");
    const Giving giving{film.root};
    const auto [id, code] = giving.invited(proposed_for(film));
    Desk desk{"twa-ekran-wykaz-biurko"};

    twa::ui::Panels one{desk.settings, coded()};

    one.sharing_at(giving.runtime(), std::nullopt);

    commanded(one, U'I');

    ought(showing<twa::ui::InvitationsDialog>(loop, one));
    ought(says(one, "Dla Ani"));
    ought(says(one, code.label));
    ought(says(one, "active"));

    // Zmiana spoza okna (inna kopia twa, wygaśnięcie) przychodzi zdarzeniem do otwartego okna.
    const auto* open = one.modals()->current();

    ought(giving.asked("extend", talcite::json::Object{{"invitation", talcite::json::Value{id}}, {"until", talcite::json::Value{std::int64_t{1}}}}).ok.has_value());
    ought(soon_says(loop, one, "expired"));
    ought(one.modals()->current() == open);
    ought(giving.asked("extend", talcite::json::Object{{"invitation", talcite::json::Value{id}}, {"until", talcite::json::Value{}}}).ok.has_value());
    ought(soon_says(loop, one, "active"));

    picked(one, "Pause");

    ought(awaited(loop, [&giving, id = id] { return giving.invitation(id) && giving.invitation(id)->paused; }));
    ought(showing<twa::ui::InvitationsDialog>(loop, one));
    ought(soon_says(loop, one, "paused"));

    picked(one, "Resume");

    ought(awaited(loop, [&giving, id = id] { return giving.invitation(id) && !giving.invitation(id)->paused; }));

    ought(showing<twa::ui::InvitationsDialog>(loop, one));

    picked(one, "Show code");

    ought(soon_says(loop, one, "Code: " + twa::share::spelled(code)));

    one.modals()->close();
    commanded(one, U'I');

    ought(showing<twa::ui::InvitationsDialog>(loop, one));

    picked(one, "Revoke");

    ought(awaited(loop, [&giving, id = id] { return giving.invitation(id) && giving.invitation(id)->revoked; }));
    ought(soon_says(loop, one, "revoked"));

    // Inny demon (inny katalog ulotny): ekran rozmawia odtąd z nim, nie ze starym.
    one.modals()->close();

    const Film other = filmed("twa-ekran-wykaz-drugi");
    const Giving second{other.root};
    twa::share::Proposal named = proposed_for(other);

    named.name = "Dla Basi";
    static_cast<void>(second.invited(named));

    one.sharing_at(second.runtime(), std::nullopt);

    commanded(one, U'I');

    ought(showing<twa::ui::InvitationsDialog>(loop, one));
    ought(soon_says(loop, one, "Dla Basi"));
    ought(!says(one, "Dla Ani"));
}

// Pobranie, które przyszło puste (w zakresie nie było nic z wybranych rodzajów): „Do biblioteki"
// mówi, że nic nie przyszło, zamiast otwierać pusty plan.
TRIAL("Udostępnianie na ekranie: puste pobranie nie idzie do biblioteki") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-ekran-puste");
    const stdfs::path folder = root / "Notatki";

    written(folder / "notatka.txt", "nie do udostępnienia");

    const Giving giving{root};
    const auto [id, code] = giving.invited(twa::share::Proposal{"Puste", {folder}, twa::share::usual_media(), {}, twa::share::Alphabet::mixed});
    Desk desk{"twa-ekran-puste-biurko"};
    const stdfs::path library = desk.library();
    const Taker taker{nooked("twa-ekran-puste-biorca"), std::nullopt};
    const std::string fetch = taker.fetched(code, giving.address().spelled(), library);

    ought(awaited(loop, [&taker, &fetch] { return taker.stage(fetch) == "done"; }));

    twa::ui::Panels one{desk.settings, coded()};

    one.sharing_at(taker.runtime(), std::nullopt);

    commanded(one, U'e');

    ought(showing<twa::ui::ReceivedDialog>(loop, one));
    ought(soon_says(loop, one, "done"));

    picked(one, "Into the library");

    ought(soon_says(loop, one, "nothing arrived"));
    ought(dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) == nullptr);
}

// Router dał adres, który sam nie jest publiczny (CGNAT): okno kodu mówi wprost, że ze świata nikt
// tu nie wejdzie, a ostrzeżenia o zamkniętym porcie już nie ma.
TRIAL("Udostępnianie na ekranie: kod za CGNAT ostrzega, że ze świata nikt nie wejdzie") {
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-cgnat");
    const Giving giving{film.root, Arranged{0, std::nullopt, std::make_shared<Doorman>(talcite::net::Address{"100.64.0.9", 50000})}};
    const auto [id, code] = giving.invited(proposed_for(film));
    Desk desk{"twa-ekran-cgnat-biurko"};

    ought(opened_door(giving));

    twa::ui::Panels one{desk.settings, coded()};

    one.sharing_at(giving.runtime(), std::nullopt);

    commanded(one, U'I');

    ought(showing<twa::ui::InvitationsDialog>(loop, one));

    picked(one, "Show code");

    ought(soon_says(loop, one, "Code: " + twa::share::spelled(code)));
    ought(says(one, "nobody gets here"));
    ought(!says(one, "did not open a port"));
}

// Pobieranie, które właśnie idzie, wykaz pokazuje jako „pobiera"; „Odwołaj" z okna je kończy.
TRIAL("Udostępnianie na ekranie: trwające pobieranie widać w przyjętych i da się je odwołać") {
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-trwa");
    twa::share::Limits slow;

    slow.speed = 64 * 1024;

    const Giving giving{film.root};
    const auto [id, code] = giving.invited(proposed_for(film, slow));
    Desk desk{"twa-ekran-trwa-biurko"};
    const stdfs::path library = desk.library();
    const Taker taker{nooked("twa-ekran-trwa-biorca"), std::nullopt};
    const std::string fetch = taker.fetched(code, giving.address().spelled(), library);

    ought(awaited(loop, [&taker, &fetch] {
        const std::optional<talcite::json::Value> one = taker.fetch(fetch);
        const talcite::json::Value* running = one ? talcite::json::member(*one, "running") : nullptr;

        return running != nullptr && running->boolean() != nullptr && *running->boolean();
    }));

    twa::ui::Panels one{desk.settings, coded()};

    one.sharing_at(taker.runtime(), std::nullopt);

    commanded(one, U'e');

    ought(showing<twa::ui::ReceivedDialog>(loop, one));
    ought(soon_says(loop, one, "fetching"));

    picked(one, "Pause");

    ought(awaited(loop, [&taker, &fetch] { return taker.stage(fetch) == "paused"; }));
    ought(showing<twa::ui::ReceivedDialog>(loop, one));
    ought(soon_says(loop, one, "paused"));

    picked(one, "Resume");

    ought(awaited(loop, [&taker, &fetch] { return taker.stage(fetch) == "waiting"; }));
    ought(showing<twa::ui::ReceivedDialog>(loop, one));

    picked(one, "Stop");

    ought(awaited(loop, [&taker, &fetch] { return taker.stage(fetch) == "cancelled"; }));
    ought(soon_says(loop, one, "cancelled"));
    ought(showing<twa::ui::ReceivedDialog>(loop, one));

    picked(one, "Forget");

    ought(awaited(loop, [&taker, &fetch] { return !taker.fetch(fetch).has_value(); }));
    ought(soon_says(loop, one, "Nothing received yet"));
}

// Z drugiej strony: przyjęcie zaproszenia z okna, postęp w wykazie i wrzucenie do biblioteki.
TRIAL("Udostępnianie na ekranie: przyjęte przychodzi i idzie do biblioteki przez plan") {
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-przyjete");
    const Giving giving{film.root};
    const auto [id, code] = giving.invited(proposed_for(film));
    Desk desk{"twa-ekran-przyjete-biurko"};
    const stdfs::path first = desk.library();
    const stdfs::path library = desk.root / "Inne filmy";
    const stdfs::path series = desk.root / "Muzyka";

    // Dwie biblioteki filmów i jedna muzyki: okno przyjęcia daje wybór tylko spośród filmów, a gotowe
    // idzie do tej, którą wybrano, nie do pierwszej z brzegu.
    for (const stdfs::path& each : {library, series}) {
        std::error_code why;

        stdfs::create_directories(each, why);
    }

    twa::shelf::Library music{series};

    music.realm = twa::shelf::Realm::music;

    desk.settings.set("libraries", twa::shelf::listed(std::vector<twa::shelf::Library>{music, twa::shelf::Library{first},
                                                                                       twa::shelf::Library{library}}));

    const Taker taker{nooked("twa-ekran-przyjete-biorca"), std::nullopt};

    twa::ui::Panels one{desk.settings, coded()};

    one.sharing_at(taker.runtime(), std::nullopt);

    commanded(one, U'e');

    ought(showing<twa::ui::ReceivedDialog>(loop, one));
    ought(says(one, "Nothing received yet"));

    picked(one, "Accept invitation...");

    ought(showing<twa::ui::AcceptDialog>(loop, one));

    std::vector<talcite::ui::Field*> typed = fields(one);

    same(typed.size(), std::size_t{2});

    if (typed.size() != 2) return;

    typed[0]->text("to-nie-kod!");
    picked(one, "OK");

    ought(says(one, "This is not a code from an invitation"));

    typed[0]->text(twa::share::spelled(code));
    typed[1]->text("127.0.0.1");
    picked(one, "OK");

    ought(says(one, "An address goes with its port"));

    std::vector<talcite::ui::Select*> chosen;

    gathered_selects(*one.modals()->current(), chosen);

    same(chosen.size(), std::size_t{1});

    if (chosen.size() != 1) return;

    same(chosen[0]->options().many(), std::size_t{2});
    chosen[0]->which(1);

    typed[1]->text(giving.address().spelled());
    picked(one, "OK");

    ought(showing<twa::ui::ReceivedDialog>(loop, one));
    ought(awaited(loop, [&one] { return says(one, "done"); }));
    ought(says(one, code.label));
    ought(says(one, "100%"));

    picked(one, "Into the library");

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr; }));

    if (const auto* plan = dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current())) same(plan->plan().library.root, library);
}

TRIAL("Udostępnianie na ekranie: przyjęte z plikiem, który program antywirusowy uznał za groźny, nie idzie do biblioteki") {
#ifndef _WIN32
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-zaraza");

    written(film.folder / "Heat.srt", "ZARAZA");

    const Giving giving{film.root};
    const auto [id, code] = giving.invited(proposed_for(film));
    Desk desk{"twa-ekran-zaraza-biurko"};
    const Taker taker{nooked("twa-ekran-zaraza-biorca"), std::nullopt};
    const std::string fetch = taker.fetched(code, giving.address().spelled(), desk.library());

    ought(taker.reached(fetch, "done"));

    const Scanner scanner{desk.root / "skaner"};

    twa::ui::Panels one{desk.settings, coded()};

    one.sharing_at(taker.runtime(), std::nullopt);

    commanded(one, U'e');

    ought(showing<twa::ui::ReceivedDialog>(loop, one));
    ought(awaited(loop, [&one] { return says(one, "done"); }));

    picked(one, "Into the library");

    ought(awaited(loop, [&one] { return says(one, "flagged: Heat.srt"); }));

    // Pod zdaniem nie czeka plan: jedyny korzeń trzyma groźny plik, więc nie ma czego wrzucać. Plan
    // liczy się chwilę, więc czekamy dłużej niż kilka obrotów.
    one.modals()->close();

    for (int turn = 0; turn < 100; ++turn) {
        static_cast<void>(loop.turn());
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
    }

    ought(dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) == nullptr);

    // Skan wyłączony: to samo przyjęte idzie prosto do planu, bez pytania i bez skanera.
    desk.settings.set("share", "scan", std::string{"off"});

    commanded(one, U'e');

    ought(showing<twa::ui::ReceivedDialog>(loop, one));
    ought(awaited(loop, [&one] { return says(one, "done"); }));

    picked(one, "Into the library");

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr; }));
#endif
}
