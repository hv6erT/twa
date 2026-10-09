#include "twa/panels.hpp"

#include <atomic>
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
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/message.hpp"
#include "talcite/seam.hpp"
#include "talcite/select.hpp"
#include "talcite/tick.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/librarydialog.hpp"
#include "twa/plan.hpp"
#include "twa/plandialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// **Pewne same** (L10): przy `shelf.tidy = certain` Alt+U wykonuje pozycje pewne bez okna planu,
// a reszta czeka na „Pokaż" w komunikacie. Za pierwszym razem na bibliotece pytanie; zgoda na zawsze
// leży w `library.json` i okno biblioteki ją cofa. Wyjątek biblioteki wygrywa z ustawieniem ogólnym.
// Źródło to atrapa, która liczy pytania: „Pokaż" nie ma prawa jej pytać.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

twa::codecs::Xml xml() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

void put(const stdfs::path& root, const std::string& relative) {
    const stdfs::path where = root / talcite::fs::from_string(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << "wideo";
}

std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

Candidate movie(std::string title, int year, std::string id) {
    Candidate made;

    made.source = "tmdb";
    made.id = std::move(id);
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;

    return made;
}

// Atrapa pod nazwą TMDB: odpowiada z tabeli po tytule z rozpoznania i liczy pytania.
class Counted : public Source {
public:
    explicit Counted(std::map<std::string, std::vector<Candidate>> answers) : answers_(std::move(answers)) {}

    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::movie; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue) override {
        calls.fetch_add(1);

        const auto found = answers_.find(wanted.title);
        const std::vector<Candidate> given = found == answers_.end() ? std::vector<Candidate>{} : found->second;

        return talcite::Promise<std::vector<Candidate>>{[given](auto resolve, auto) { resolve(given); }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[one](auto resolve, auto) { resolve(one.card); }};
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};
    }

    std::atomic<int> calls{0};

private:
    std::map<std::string, std::vector<Candidate>> answers_;
};

std::shared_ptr<Counted> solaris() {
    return std::make_shared<Counted>(std::map<std::string, std::vector<Candidate>>{
        {"solaris", {movie("Solaris", 1972, "593"), movie("Solaris", 2002, "2103")}}});
}

std::vector<talcite::Seam<Source>> sourced(const std::shared_ptr<Counted>& one) { return {talcite::Seam<Source>{one}}; }

// Biblioteka bez NFO: dwie pozycje pewne z samych nazw i jedna do potwierdzenia.
stdfs::path shelved(std::string_view name, std::optional<Tidy> tidy = std::nullopt, bool trusted = false) {
    const stdfs::path root = nooked(name);

    put(root, "Alien (1979).mkv");
    put(root, "Heat (1995).mkv");
    put(root, "solaris.mkv");

    founded(Library{root, Layout::jellyfin, Realm::film, false, tidy, trusted}, twa::codecs::json()).await();

    return root;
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

// Węzeł danego typu w drzewie okna, n-ty w kolejności przejścia.
// Naciśnięcie przycisku o napisie; brak przycisku to porażka próby, a nie upadek. Okno trzymamy na
// czas naciśnięcia, jak trzyma je droga klawisza — zamknięte zdjęłoby przycisk spod jego własnego zdarzenia.
bool clicked(talcite::ui::Node& window, const std::string& text) {
    talcite::ui::Button* one = button(window, text);

    if (one == nullptr) return false;

    const std::shared_ptr<talcite::ui::Node> kept = window.shared_from_this();

    one->pick();

    return true;
}

template <typename T>
T* nested(talcite::ui::Node& under, std::size_t& skip) {
    if (auto* mine = dynamic_cast<T*>(&under); mine != nullptr && skip-- == 0) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (T* one = nested<T>(*under.children()[at], skip); one != nullptr) return one;

    return nullptr;
}

template <typename T>
T* nth(talcite::ui::Node& under, std::size_t which) {
    return nested<T>(under, which);
}

constexpr const char* question = "Carry them out without showing the plan?";

// Alt+T w korzeniu i czekanie, aż stanie pytanie, okno planu albo komunikat o wyniku.
enum class Outcome { asked, planned, done, none };

Outcome tidied(talcite::Loop& loop, twa::ui::Panels& one) {
    (void)one.render({{0, 0}, {140, 30}});

    if (!pressed(one, U't', talcite::ui::Mods{.alt = true})) return Outcome::none;

    Outcome made = Outcome::none;

    (void)awaited(loop, [&one, &made] {
        const talcite::View seen = one.render({{0, 0}, {140, 30}});

        if (anywhere(seen, question)) made = Outcome::asked;
        else if (dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr) made = Outcome::planned;
        else if (anywhere(seen, "Tidied up")) made = Outcome::done;

        return made != Outcome::none;
    });

    return made;
}

bool told(talcite::Loop& loop, twa::ui::Panels& one, const std::string& said) {
    return awaited(loop, [&one, &said] { return anywhere(one.render({{0, 0}, {140, 30}}), said); });
}

std::string described(const stdfs::path& root) { return inside(root / ".twa" / "library.json"); }

}

// Opis biblioteki niesie wyjątek i zgodę; opis sprzed L10 — jak w ustawieniach i z pytaniem, a słowo
// spoza słownika to brak wyjątku.
TRIAL("Pewne same: library.json niesie tidy i trusted, dawny opis i nieznane słowo to brak wyjątku") {
    const stdfs::path root = nooked("twa-pewne-opis");
    const twa::codecs::Json json = twa::codecs::json();

    founded(Library{root, Layout::jellyfin, Realm::film, true, Tidy::certain, true}, json).await();

    std::optional<Library> read = found(root, json).await();

    ought(read.has_value());
    ought(read->tidy == std::optional{Tidy::certain});
    ought(read->trusted);

    founded(Library{root, Layout::jellyfin, Realm::film, true, Tidy::plan, false}, json).await();

    read = found(root, json).await();

    ought(read->tidy == std::optional{Tidy::plan});
    ought(!read->trusted);

    founded(Library{root, Layout::jellyfin, Realm::film, true}, json).await();

    ought(described(root).find("\"tidy\"") == std::string::npos);
    ought(!found(root, json).await()->tidy.has_value());

    std::ofstream{root / ".twa" / "library.json", std::ios::binary | std::ios::trunc}
        << R"({"version": 1, "realm": "film", "layout": "jellyfin", "forgotten": false, "tidy": "always"})";

    read = found(root, json).await();

    ought(read.has_value());
    ought(!read->tidy.has_value());
    ought(!read->trusted);

    same(name_of(Tidy::certain), std::string_view{"certain"});
    ought(tidy("plan") == std::optional{Tidy::plan});
    ought(!tidy("show").has_value());
}

TRIAL("Pewne same: pierwszy raz pytanie, Wykonaj przenosi pewne, reszta zostaje, Pokaż daje ją bez sieci") {
    talcite::Loop loop;

    twa::Settings settings;

    settings.set("shelf", "tidy", std::string{"certain"});

    const stdfs::path root = shelved("twa-pewne-pytanie");
    const auto source = solaris();

    // Pozycja w porządku nie czeka na nic — nie liczy się ani do wykonania, ani do decyzji.
    put(root, "Gattaca (1997)/Gattaca (1997).mkv");

    twa::ui::Panels one{settings, xml(), sourced(source)};

    one.visit(one.left(), root);

    ought(turned(loop, *one.left(), root));
    ought(tidied(loop, one) == Outcome::asked);
    ought(anywhere(one.render({{0, 0}, {140, 30}}), "Certain items: 2. Carry them out without showing the plan?"));
    ought(stdfs::exists(root / "Alien (1979).mkv"));

    ought(clicked(*one.modals()->current(), "Carry out"));

    ought(told(loop, one, "Tidied up 2 of 2 items."));
    ought(told(loop, one, "Waiting for a decision: 1."));
    same(inside(root / "Alien (1979)" / "Alien (1979).mkv"), std::string{"wideo"});
    same(inside(root / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});
    same(inside(root / "solaris.mkv"), std::string{"wideo"});
    same(source->calls.load(), 1);
    ought(button(*one.modals()->current(), "Undo entry") != nullptr);
    ought(described(root).find("\"trusted\": true") == std::string::npos);

    ought(clicked(*one.modals()->current(), "Show"));

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr; }));

    const talcite::View plan = one.render({{0, 0}, {140, 30}});

    ought(anywhere(plan, "To confirm (1)"));
    ought(!anywhere(plan, "Certain ("));
    same(source->calls.load(), 1);

    one.modals()->close();

    // Nowa pozycja pewna: pytanie wraca — zgody nie było.
    put(root, "Zodiac (2007).mkv");

    ought(turned(loop, *one.left(), root));
    ought(tidied(loop, one) == Outcome::asked);

    one.modals()->close();
    settled(loop);
}

TRIAL("Pewne same: Nie pytaj więcej zapisuje zgodę, potem bez pytania, także po ponownym uruchomieniu") {
    talcite::Loop loop;

    twa::Settings settings;

    settings.set("shelf", "tidy", std::string{"certain"});

    const stdfs::path root = shelved("twa-pewne-zgoda");
    const auto source = solaris();

    {
        twa::ui::Panels one{settings, xml(), sourced(source)};

        one.visit(one.left(), root);

        ought(turned(loop, *one.left(), root));
        ought(tidied(loop, one) == Outcome::asked);

        // Klawiszami, jak człowiek: D zaznacza pole, o wykonuje.
        ought(pressed(one, U'D'));
        ought(nth<talcite::ui::Tick>(*one.modals()->current(), 0)->ticked());
        ought(pressed(one, U'o'));

        ought(told(loop, one, "Tidied up 2 of 2 items."));
        ought(awaited(loop, [&root] { return described(root).find("\"trusted\": true") != std::string::npos; }));
        ought(stdfs::exists(root / "Alien (1979)" / "Alien (1979).mkv"));

        one.modals()->close();
        settled(loop);
    }

    put(root, "Zodiac (2007).mkv");

    twa::ui::Panels again{settings, xml(), sourced(source)};

    again.visit(again.left(), root);

    ought(turned(loop, *again.left(), root));
    ought(tidied(loop, again) == Outcome::done);
    ought(told(loop, again, "Tidied up 1 of 1 items."));
    ought(stdfs::exists(root / "Zodiac (2007)" / "Zodiac (2007).mkv"));

    again.modals()->close();
    settled(loop);
}

TRIAL("Pewne same: Pokaż plan w pytaniu daje okno planu, Anuluj nic, bez pewnych od razu okno planu") {
    talcite::Loop loop;

    twa::Settings settings;

    settings.set("shelf", "tidy", std::string{"certain"});

    const stdfs::path root = shelved("twa-pewne-odmowa");
    const auto source = solaris();

    twa::ui::Panels one{settings, xml(), sourced(source)};

    one.visit(one.left(), root);

    ought(turned(loop, *one.left(), root));
    ought(tidied(loop, one) == Outcome::asked);

    ought(clicked(*one.modals()->current(), "Show the plan"));

    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr; }));
    ought(anywhere(one.render({{0, 0}, {140, 30}}), "Certain (2)"));
    ought(stdfs::exists(root / "Alien (1979).mkv"));

    one.modals()->close();

    ought(tidied(loop, one) == Outcome::asked);

    ought(clicked(*one.modals()->current(), "Cancel"));
    settled(loop);

    ought(one.modals()->current() == nullptr);
    ought(stdfs::exists(root / "Alien (1979).mkv"));
    ought(stdfs::exists(root / "Heat (1995).mkv"));

    // Bez pewnych: od razu okno planu.
    const stdfs::path lone = nooked("twa-pewne-bez-pewnych");

    put(lone, "solaris.mkv");

    founded(Library{lone, Layout::jellyfin, Realm::film, false}, twa::codecs::json()).await();

    one.visit(one.left(), lone);

    ought(turned(loop, *one.left(), lone));
    ought(tidied(loop, one) == Outcome::planned);

    one.modals()->close();
    settled(loop);
}

TRIAL("Pewne same: wyjątek biblioteki wygrywa z ustawieniem ogólnym w obie strony") {
    talcite::Loop loop;

    twa::Settings settings;

    const auto source = solaris();

    twa::ui::Panels one{settings, xml(), sourced(source)};

    // Ogólnie z planem, biblioteka — pewne same.
    const stdfs::path sure = shelved("twa-pewne-wyjatek-tak", Tidy::certain);

    one.visit(one.left(), sure);

    ought(turned(loop, *one.left(), sure));
    ought(tidied(loop, one) == Outcome::asked);

    one.modals()->close();
    settled(loop);

    // Ogólnie pewne same, biblioteka — z planem, choć zgoda jest.
    settings.set("shelf", "tidy", std::string{"certain"});

    const stdfs::path planned_one = shelved("twa-pewne-wyjatek-nie", Tidy::plan, true);

    one.visit(one.left(), planned_one);

    ought(turned(loop, *one.left(), planned_one));
    ought(tidied(loop, one) == Outcome::planned);

    one.modals()->close();

    // Bez wyjątku: ustawienie ogólne.
    const stdfs::path plain = shelved("twa-pewne-wyjatek-brak", std::nullopt, true);

    one.visit(one.left(), plain);

    ought(turned(loop, *one.left(), plain));
    ought(tidied(loop, one) == Outcome::done);

    one.modals()->close();
    settled(loop);

    // Słowo spoza słownika, wpisane w plik ręką, to plan — nic nie idzie bez okna.
    settings.set("shelf", "tidy", std::string{"zawsze"});

    const stdfs::path odd = shelved("twa-pewne-wyjatek-krzywe", std::nullopt, true);

    one.visit(one.left(), odd);

    ought(turned(loop, *one.left(), odd));
    ought(tidied(loop, one) == Outcome::planned);

    one.modals()->close();
    settled(loop);
}

// Okno biblioteki: wybór porządkowania i pole „Pytaj…" — odwrotność zgody. Nowa biblioteka:
// jak w opcjach i z pytaniem.
TRIAL("Pewne same: okno biblioteki pokazuje i zmienia wyjątek i zgodę") {
    const stdfs::path root = nooked("twa-pewne-okno");

    twa::ui::LibraryDialog fresh{root, Inspection{}, std::nullopt};

    ought(!fresh.value().tidy.has_value());
    ought(!fresh.value().trusted);
    ought(nth<talcite::ui::Tick>(fresh, 1)->ticked());

    twa::ui::LibraryDialog known{root, Inspection{}, Library{root, Layout::jellyfin, Realm::film, true, Tidy::certain, true}};

    ought(known.value().tidy == std::optional{Tidy::certain});
    ought(known.value().trusted);
    ought(!nth<talcite::ui::Tick>(known, 1)->ticked());

    nth<talcite::ui::Tick>(known, 1)->ticked(true);
    nth<talcite::ui::Select>(known, 2)->value("Always with the plan");

    ought(known.value().tidy == std::optional{Tidy::plan});
    ought(!known.value().trusted);

    nth<talcite::ui::Select>(known, 2)->value("As in the options");

    ought(!known.value().tidy.has_value());

    twa::ui::LibraryDialog asking_one{root, Inspection{}, Library{root, Layout::jellyfin, Realm::film, true, Tidy::plan, false}};

    ought(nth<talcite::ui::Tick>(asking_one, 1)->ticked());
    ought(!asking_one.value().trusted);
}

// Przerwane wykonanie bez planu nie mówi, ile czeka: pewne, które nie zdążyły, też czekają, a liczba
// mówiłaby tylko o reszcie. Przerwanie zaraz po starcie, jak w próbie przerwania okna planu.
TRIAL("Pewne same: Przerwij nie zostawia zdania o reszcie ani Pokaż") {
    talcite::Loop loop;

    twa::Settings settings;

    settings.set("shelf", "tidy", std::string{"certain"});

    const stdfs::path root = shelved("twa-pewne-przerwij", std::nullopt, true);
    const auto source = solaris();

    twa::ui::Panels one{settings, xml(), sourced(source)};

    one.visit(one.left(), root);

    ought(turned(loop, *one.left(), root));

    (void)one.render({{0, 0}, {140, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(awaited(loop, [&one] { return button(*one.modals()->current(), "Abort") != nullptr &&
                                        anywhere(one.render({{0, 0}, {140, 30}}), "Tidying up"); }));
    ought(pressed(one, U'A'));
    ought(told(loop, one, "Stopped after"));

    const talcite::View seen = one.render({{0, 0}, {140, 30}});

    ought(!anywhere(seen, "Waiting for a decision"));
    ought(button(*one.modals()->current(), "Show") == nullptr);

    one.modals()->close();
    settled(loop);
}
