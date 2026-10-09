#include "twa/plandialog.hpp"

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <tuple>
#include <functional>
#include <system_error>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/form.hpp"
#include "talcite/loop.hpp"
#include "talcite/message.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/tls.hpp"
#include "twa/codecs.hpp"
#include "twa/lang.hpp"
#include "twa/panels.hpp"
#include "twa/plan.hpp"
#include "twa/preferences.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

#include "image.hpp"
#include "proving.hpp"
#include "stage.hpp"
#include "xml.hpp"

// Źródła w porządkowaniu (L6c1): kłopoty ze źródłem nad widokiem planu, wiersz pochodzenia pod nim
// i dopasowanie z paskiem w oknie paneli — na atrapach źródła.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

Candidate movie(std::string title, std::optional<int> year, std::string id, std::string original = {}) {
    Candidate made;

    made.source = "tmdb";
    made.id = std::move(id);
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;

    if (!original.empty()) made.card.description.set(Trait::original, original);

    return made;
}

Recognition known(std::string title, int year) {
    Recognition made;

    made.identity.kind = Kind::movie;
    made.identity.title = std::move(title);
    made.identity.years.from = year;
    made.certainty = Certainty::low;
    made.evidence = {Evidence::name};

    return made;
}

Placement doubtful(std::string from, std::string title, int year) {
    Placement made;

    made.from = from;
    made.to = title + " (" + std::to_string(year) + ")";
    made.recognition = known(title, year);
    made.steps = {Moved{made.from, made.to / made.from}};
    made.standing = Standing::doubtful;

    return made;
}

Plan drawn(std::vector<Placement> placements, std::vector<Hitch> hitches = {}) {
    Plan made;

    made.library = Library{"/filmy", Layout::jellyfin, Realm::film};
    made.placements = std::move(placements);
    made.hitches = std::move(hitches);

    return made;
}

struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::PlanDialog> window;

    explicit Stage(Plan plan) : window(std::make_shared<twa::ui::PlanDialog>(std::move(plan))) {
        children().add(modals);
        (void)render({{0, 0}, {140, 30}});
        modals->open(window);
        (void)render({{0, 0}, {140, 30}});
    }

    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {140, 30}}); }
};

// Atrapa źródła pod nazwą TMDB: odpowiada tymi samymi kandydatami na każde pytanie albo kłopotem,
// a pamięta języki, w jakich ją pytano. Szczegóły trzymają atrapę przy życiu, bo wątek puli może je
// kończyć już po próbie.
class Answering : public Source, public std::enable_shared_from_this<Answering> {
public:
    // Plakat z `picture` albo odmowa.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{[picture = picture](auto resolve, auto reject) {
            if (picture) {
                resolve(*picture);

                return;
            }

            reject(std::make_exception_ptr(std::runtime_error{"No posters here."}));
        }};
    }

    explicit Answering(std::vector<Candidate> given, std::optional<SourceTrouble::Why> trouble = std::nullopt)
        : given_(std::move(given)), trouble_(trouble) {}

    [[nodiscard]] std::string_view name() const override { return "TMDB"; }


    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    [[nodiscard]] bool suits(Kind) const override { return true; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue tongue) override {
        calls.fetch_add(1);

        {
            const std::lock_guard<std::mutex> held{guard_};

            tongues_.push_back(tongue);
        }

        return talcite::Promise<std::vector<Candidate>>{[given = given_, trouble = trouble_](auto resolve, auto reject) {
            if (trouble) {
                reject(std::make_exception_ptr(SourceTrouble{*trouble, "Atrapa odmawia."}));

                return;
            }

            resolve(given);
        }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        details.fetch_add(1);

        return talcite::Promise<Card>{[self = shared_from_this(), one, silent = silent.load()](auto resolve, auto reject) {
            // Trzymane szczegóły czekają na `released` — próba przerywa wtedy przygotowanie.
            if (self->holding.load()) {
                const std::lock_guard<std::mutex> held{self->guard_};

                self->parked_.push_back([reject] {
                    reject(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, "Atrapa puszczona."}));
                });

                return;
            }

            if (silent) {
                reject(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, "Atrapa milczy."}));

                return;
            }

            Card made = one.card;

            made.description.set(Trait::director, Value{std::vector<std::string>{"Michael Mann"}});

            resolve(made);
        }};
    }

    [[nodiscard]] std::vector<Tongue> tongues() const {
        const std::lock_guard<std::mutex> held{guard_};

        return tongues_;
    }

    std::atomic<int> calls{0};
    std::atomic<int> details{0};
    std::atomic<bool> silent{false};
    std::atomic<bool> holding{false};
    std::optional<talcite::Bytes> picture;

    [[nodiscard]] std::size_t parked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return parked_.size();
    }

    void released() {
        std::vector<std::function<void()>> going;

        {
            const std::lock_guard<std::mutex> held{guard_};

            going.swap(parked_);
        }

        for (auto& one : going) one();
    }

private:
    std::vector<std::function<void()>> parked_;

    std::vector<Candidate> given_;
    std::optional<SourceTrouble::Why> trouble_;

    mutable std::mutex guard_;
    std::vector<Tongue> tongues_;
};

// Atrapa, która trzyma odpowiedzi, dopóki próba ich nie puści. Puszczone odpowiadają pustą listą.
class Parked : public Source {
public:
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{
            [](auto, auto reject) { reject(std::make_exception_ptr(std::runtime_error{"No posters here."})); }};
    }

    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    [[nodiscard]] bool suits(Kind) const override { return true; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        calls.fetch_add(1);

        return talcite::Promise<std::vector<Candidate>>{[this](auto resolve, auto) {
            const std::lock_guard<std::mutex> held{guard_};

            waiting_.push_back(std::move(resolve));
        }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[one](auto resolve, auto) { resolve(one.card); }};
    }

    [[nodiscard]] std::size_t parked() const {
        const std::lock_guard<std::mutex> held{guard_};

        return waiting_.size();
    }

    void released() {
        std::vector<talcite::Promise<std::vector<Candidate>>::Resolve> going;

        {
            const std::lock_guard<std::mutex> held{guard_};

            going.swap(waiting_);
        }

        for (auto& one : going) one(std::vector<Candidate>{});
    }

    std::atomic<int> calls{0};

private:
    mutable std::mutex guard_;
    std::vector<talcite::Promise<std::vector<Candidate>>::Resolve> waiting_;
};

// Atrapa, która pada od razu, zamiast oddać obietnicę — tak wygląda błąd programisty w źródle.
class Throwing : public Source {
public:
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{
            [](auto, auto reject) { reject(std::make_exception_ptr(std::runtime_error{"No posters here."})); }};
    }

    [[nodiscard]] std::string_view name() const override { return "TMDB"; }

    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    [[nodiscard]] bool suits(Kind) const override { return true; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        throw std::runtime_error{"Atrapa pada."};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate, Tongue) override {
        throw std::runtime_error{"Atrapa pada."};
    }
};

std::vector<talcite::Seam<Source>> sourced(std::shared_ptr<Source> one) {
    return {talcite::Seam<Source>{std::move(one)}};
}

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

// Spis bibliotek w ustawieniach pisze pula. Próba czeka, aż plik go ma — inaczej zapis spóźniony
// o kilka obrotów trafiłby w plik ustawień następnej próby.
bool stored(talcite::Loop& loop, const twa::Settings& settings) {
    return awaited(loop, [&settings] {
        std::ifstream input{settings.where(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        return text.find("\"libraries\"") != std::string::npos;
    });
}

// Porządkowanie katalogu z jednym plikiem przez Alt+T, aż do okna planu; po drodze próba patrzy przy
// każdym obrocie, czy stało okno z paskiem dopasowania.
struct Tidied {
    bool planned = false;
    bool matching = false;
};

Tidied tidied(talcite::Loop& loop, twa::ui::Panels& one) {
    Tidied made;

    (void)one.render({{0, 0}, {140, 30}});

    if (!pressed(one, U't', talcite::ui::Mods{.alt = true})) return made;

    made.planned = awaited(loop, [&one, &made] {
        if (anywhere(one.render({{0, 0}, {140, 30}}), "Matching")) made.matching = true;

        return dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) != nullptr;
    });

    return made;
}

}

// Kłopoty ze źródłami stoją nad widokiem, każdy swoim zdaniem z nazwą źródła, a widok i wiersz stanu
// zostają pod nimi. Plan bez kłopotów nie ma nad widokiem nic.
TRIAL("Plan: kłopoty ze źródłami stoją nad widokiem, każdy swoim zdaniem") {
    Stage stage{drawn({doubtful("zodiac.mkv", "Zodiac", 2007)},
                      {Hitch{"TMDB", SourceTrouble::Why::keyless, "There is no TMDB key."},
                       Hitch{"Atrapa", SourceTrouble::Why::refused, "No."},
                       Hitch{"Inna", SourceTrouble::Why::broken, "Down."},
                       Hitch{"Wikidata", SourceTrouble::Why::broken, "Refused.", talcite::net::TlsTrouble::Why::ciphers,
                             "query.wikidata.org"}})};

    const talcite::View seen = stage.seen();

    ought(anywhere(seen, "Without a TMDB key films are known only by their names on disk."));
    ought(anywhere(seen, "Atrapa refused the key."));
    ought(anywhere(seen, "Inna does not answer — the items stay as recognized from disk."));
    ought(anywhere(seen, "Wikidata: This system does not know the ciphers query.wikidata.org requires. The"));
    ought(anywhere(seen, "To confirm (1)"));
    ought(anywhere(seen, "Zodiac (2007) · recognized from the file name, certainty low"));
    ought(anywhere(seen, "Carry out 0"));

    // Zdania stoją nad widokiem, w kolejności przyjścia.
    const std::string first = row(seen, "Without a TMDB key");
    const std::string header = row(seen, "To confirm (1)");

    ought(!first.empty() && !header.empty());

    int above = -1;
    int view = -1;

    for (int y = 0; y < seen.size().high; ++y) {
        if (above < 0 && read(seen, y).find("Without a TMDB key") != std::string::npos) above = y;
        if (view < 0 && read(seen, y).find("To confirm (1)") != std::string::npos) view = y;
    }

    ought(above >= 0 && view > above);

    // Każde zdanie od nowego wiersza, przy lewej krawędzi.
    ought(anywhere(seen, "║Atrapa refused the key"));
    ought(anywhere(seen, "║Inna does not answer"));

    // Na wąskim ekranie zdanie się zawija, zamiast urwać.
    const talcite::View narrow = stage.render({{0, 0}, {50, 30}});

    int ends = 0;

    for (int y = 0; y < narrow.size().high; ++y)
        if (read(narrow, y).find("disk.") != std::string::npos) ++ends;

    // Trzy zdania kończą się na „disk.": bez klucza, źródło, które nie odpowiada, i odmowa uścisku.
    same(ends, 3);
    ought(anywhere(narrow, "║Without a TMDB key"));
    ought(!anywhere(narrow, "Without a TMDB key films are known only by their names on disk."));

    Stage calm{drawn({doubtful("zodiac.mkv", "Zodiac", 2007)})};

    const talcite::View quiet = calm.seen();

    ought(!anywhere(quiet, "key"));
    ought(!anywhere(quiet, "does not answer"));
}

// Wiersz pochodzenia: pozycja za kandydatem wybranym przez program mówi, za którym, skąd i ze zgodnością
// (zaokrągloną, nie uciętą), za wybranym przez człowieka — że ręcznie, a z kandydatami bez
// rozstrzygnięcia — ile ich i skąd, po rozpoznaniu z dysku.
TRIAL("Plan: wiersz stanu mówi, z którego kandydata i skąd pozycja wie, co jest czym") {
    Placement heat = doubtful("heat.mkv", "Heat", 1995);

    heat.candidates = {Ranked{movie("Gorączka", 1995, "949", "Heat"), 0.966}};
    heat.chosen = 0;

    Placement picked = doubtful("solaris.mkv", "Solaris", 2002);

    picked.candidates = {Ranked{movie("Solaris", 1972, "593", "Солярис"), 0.9}, Ranked{movie("Solaris", 2002, "2103"), 0.9}};
    picked.chosen = 1;
    picked.confirmed = true;

    Placement open = doubtful("zodiac.mkv", "Zodiac", 2007);

    open.candidates = {Ranked{movie("Zodiac", 2007, "1949"), 0.7}, Ranked{movie("Zodiac", 1996, "2"), 0.6},
                       Ranked{movie("Zodiac", std::nullopt, "3"), 0.5}};

    Stage stage{drawn({heat, picked, open})};

    ought(anywhere(stage.seen(), "Gorączka (Heat, 1995) — from TMDB, match 97%"));

    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "Solaris (2002) — from TMDB, chosen by hand"));

    ought(pressed(stage, talcite::ui::Code::down));
    ought(anywhere(stage.seen(), "Zodiac (2007) · recognized from the file name, certainty low · candidates from TMDB: 3, none decides"));
}

// Nazwa kandydata: oryginalny tytuł w nawiasie tylko wtedy, gdy jest i różni się od tytułu; rok, gdy
// jest; bez obu — sam tytuł. Wybór spoza listy kandydatów to brak wyboru.
TRIAL("Plan: kandydat w wierszu stanu bez zbędnych nawiasów, wybór spoza listy nic nie znaczy") {
    const auto described = [](Candidate one, std::optional<std::size_t> chosen) {
        Placement made = doubtful("x.mkv", "Iks", 2001);

        made.candidates = {Ranked{std::move(one), 0.85}};
        made.chosen = chosen;

        Stage stage{drawn({made})};

        return stage.seen();
    };

    const talcite::View same_title = described(movie("Solaris", std::nullopt, "1", "Solaris"), 0);

    ought(anywhere(same_title, "Solaris — from TMDB, match 85%"));
    ought(!anywhere(same_title, "(Solaris"));
    ought(!anywhere(same_title, "Solaris ()"));
    ought(anywhere(described(movie("Solaris", 1972, "1"), 0), "Solaris (1972) — from TMDB"));
    ought(anywhere(described(movie("Solaris", std::nullopt, "1", "Солярис"), 0), "Solaris (Солярис) — from TMDB"));

    // Kandydat złożony z kilku źródeł mówi każde, raz, w kolejności zlewania.
    Candidate joined = movie("Solaris", 1972, "1");

    joined.also = {"wikidata:Q1", "tvmaze:5", "wikidata:Q2"};

    ought(anywhere(described(joined, 0), "Solaris (1972) — from TMDB, Wikidata, TVmaze, match 85%"));

    Candidate blank = movie("Solaris", 1972, "1");

    blank.card.description.set(Trait::original, std::string{});

    ought(anywhere(described(blank, 0), "Solaris (1972) — from TMDB"));

    const talcite::View beyond = described(movie("Solaris", 1972, "1"), 3);

    ought(anywhere(beyond, "Iks (2001) · recognized from the file name, certainty low · candidates from TMDB: 1, none decides"));
}

// Kandydaci z kilku źródeł: każde źródło raz, po przecinku, w kolejności pierwszego kandydata.
TRIAL("Plan: kandydaci z kilku źródeł wymieniają każde raz") {
    talcite::Loop loop;

    std::error_code why;

    stdfs::create_directories(twa::Lang::where(), why);
    std::ofstream{twa::Lang::where() / "xx-SR.json", std::ios::binary} << R"({"sources":{"atrapa":"Atrapa"}})";

    same(outcome(loop, twa::Lang::instance().read("xx-SR")), std::string{});

    Candidate other = movie("Zodiak", 2007, "7");

    other.source = "atrapa";

    Placement open = doubtful("zodiac.mkv", "Zodiac", 2007);

    open.candidates = {Ranked{movie("Zodiac", 2007, "1949"), 0.7}, Ranked{other, 0.6}, Ranked{movie("Zodiac", 1996, "2"), 0.5}};

    const talcite::View seen = Stage{drawn({open})}.seen();

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});

    ought(anywhere(seen, "candidates from TMDB, Atrapa: 3, none decides"));
}

// Cofnięcie mówi o tym, dokąd rzecz wraca — kandydat zapisany w pozycji nie ma tu nic do rzeczy.
TRIAL("Plan: cofnięcie mówi, dokąd rzecz wraca, nawet z kandydatem w pozycji") {
    Placement heat = doubtful("heat.mkv", "Heat", 1995);

    heat.candidates = {Ranked{movie("Gorączka", 1995, "949", "Heat"), 1.0}};
    heat.chosen = 0;
    heat.standing = Standing::certain;

    Plan plan = drawn({heat});

    plan.cause = Cause::undo;

    Stage stage{std::move(plan)};

    ought(!anywhere(stage.seen(), "from TMDB"));
}

// **Dopasowanie w oknie paneli**: pozycje do potwierdzenia idą do źródła, a okno z paskiem mówi,
// ile przyszło. Przerwij kończy po pytaniach w locie — cztery naraz, piąta pozycja nie idzie do
// źródła wcale — i okno planu staje z tym, co zdążyło przyjść.
TRIAL("Uporządkuj: dopasowanie ma okno z paskiem, a Przerwij oddaje plan z tym, co przyszło") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-przerwa");

    for (const char* name : {"heat.mkv", "zodiac.mkv", "solaris.mkv", "ronin.mkv", "tron.mkv"}) std::ofstream{where / name} << "wideo";

    const auto source = std::make_shared<Parked>();

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {140, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(awaited(loop, [&source] { return source->parked() == 4; }));
    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "Matching 0 of 5..."); }));
    ought(button(*one.modals()->current(), "Abort") != nullptr);
    ought(dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) == nullptr);

    ought(pressed(one, U'A'));

    // Pytanie w locie dochodzi do końca — przerwanie nie zostawia go bez odpowiedzi.
    settled(loop, 10);

    ought(dynamic_cast<twa::ui::PlanDialog*>(one.modals()->current()) == nullptr);

    source->released();

    ought(showing<twa::ui::PlanDialog>(loop, one));

    const talcite::View plan = one.render({{0, 0}, {140, 30}});

    ought(anywhere(plan, "To confirm (5)"));
    ought(!anywhere(plan, "Matching"));
    same(source->calls.load(), 4);
    same(source->parked(), std::size_t{0});

    one.modals()->close();

    ought(one.modals()->current() == nullptr);
    ought(stored(loop, settings));
}

// Awaria dopasowania zamyka okno z paskiem i mówi komunikatem — pod komunikatem nic nie zostaje.
TRIAL("Uporządkuj: awaria dopasowania zamyka okno z paskiem") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-awaria");

    std::ofstream{where / "heat.mkv"} << "wideo";

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()},
                        sourced(std::make_shared<Throwing>())};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    (void)one.render({{0, 0}, {140, 30}});

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));
    ought(awaited(loop, [&one] { return anywhere(one.render({{0, 0}, {140, 30}}), "Atrapa pada."); }));
    ought(dynamic_cast<talcite::ui::Message*>(one.modals()->current()) != nullptr);

    one.modals()->close();

    ought(one.modals()->current() == nullptr);
    ought(stored(loop, settings));
}

// Pasek liczy odpowiedzi: po dojściu wszystkich okno z paskiem znika samo, a plan pokazuje
// kandydata, za którym poszła pozycja.
TRIAL("Uporządkuj: po odpowiedzi okno z paskiem znika, a plan mówi o kandydacie") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-odpowiedz");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Gorączka", 1995, "949", "Heat")});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    const Tidied got = tidied(loop, one);

    ought(got.planned);
    same(source->calls.load(), 1);

    const talcite::View plan = one.render({{0, 0}, {140, 30}});

    ought(anywhere(plan, "Certain (1)"));
    // Rok zna tylko kandydat, więc zgodność to sam tytuł i rodzaj: 0,6 + 0,3 · 0,5 + 0,1.
    ought(anywhere(plan, "Gorączka (Heat, 1995) — from TMDB, match 85%"));
    ought(!anywhere(plan, "Matching"));

    one.modals()->close();

    ought(stored(loop, settings));
}

// Szukanie bierze język, zapasowy i liczbę wyników z bieżących ustawień, przy każdym porządkowaniu;
// liczba wyników trzyma się granic 1–50, także gdy plik poprawiono ręką.
TRIAL("Uporządkuj: język, zapasowy i liczba wyników idą z bieżących ustawień") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-ustawienia");

    std::ofstream{where / "heat.mkv"} << "wideo";

    std::vector<Candidate> many;

    for (int one = 0; one < 60; ++one) many.push_back(movie("Kandydat " + std::to_string(one), 1900 + one, std::to_string(one)));

    const auto source = std::make_shared<Answering>(many);

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    const auto counted = [&one](const std::string& said) { return anywhere(one.render({{0, 0}, {140, 30}}), said); };

    for (const auto& [results, expected] : {std::pair{0, 1}, std::pair{2, 2}, std::pair{99, 50}}) {
        settings.set("metadata", "language", std::string{"de-DE"});
        settings.set("metadata", "fallback", std::string{"fr-FR"});
        settings.set("metadata", "results", results);

        ought(tidied(loop, one).planned);
        ought(counted("candidates from TMDB: " + std::to_string(expected) + ", none decides"));

        one.modals()->close();

        // Pamięć odpowiedzi zapamiętała listę; kolejne porządkowanie ma pytać źródło od nowa.
        std::error_code why;

        stdfs::remove(where / ".twa" / "matches.json", why);
    }

    const std::vector<Tongue> tongues = source->tongues();

    ought(!tongues.empty());

    for (const Tongue& one : tongues) {
        same(one.language, std::string{"de-DE"});
        same(one.fallback, std::string{"fr-FR"});
    }

    ought(stored(loop, settings));
}

// Kłopot ze źródłem dochodzi do okna planu jego zdaniem.
TRIAL("Uporządkuj: brak klucza mówi się zdaniem nad planem") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-klucz");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{}, SourceTrouble::Why::keyless);

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    ought(tidied(loop, one).planned);
    ought(anywhere(one.render({{0, 0}, {140, 30}}), "Without a TMDB key films are known only by their names on disk."));

    // „Wpisz klucz…" (U2) zamyka plan i otwiera Opcje od razu na Kluczach.
    ought(anywhere(one.render({{0, 0}, {140, 30}}), "Enter the key..."));
    ought(pressed(one, U'k'));
    ought(awaited(loop, [&one] { return dynamic_cast<twa::ui::Preferences*>(one.modals()->current()) != nullptr; }));
    same(dynamic_cast<twa::ui::Preferences*>(one.modals()->current())->shown(), std::string{"keys"});

    one.modals()->close();

    ought(stored(loop, settings));

    // Klucz, którego źródło nie przyjęło, też prowadzi do Kluczy; źródło, które milczy — nie.
    for (const auto& [why, keyed] :
         {std::pair{SourceTrouble::Why::refused, true}, std::pair{SourceTrouble::Why::broken, false}}) {
        const auto other = std::make_shared<Answering>(std::vector<Candidate>{}, why);

        twa::ui::Panels again{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(other)};

        again.visit(again.left(), where);

        ought(turned(loop, *again.left(), where));
        ought(tidied(loop, again).planned);

        // Poprzedni przebieg bez klucza nie zostawił w pamięci pustej odpowiedzi — źródło pytane jest
        // znowu.
        same(other->calls.load(), 1);
        same(anywhere(again.render({{0, 0}, {140, 30}}), "Enter the key..."), keyed);

        again.modals()->close();

        settled(loop);
    }
}

// Bez źródeł nie ma kogo pytać, więc nie ma okna z paskiem; bez pozycji do potwierdzenia — tak samo,
// a źródło nie słyszy ani jednego pytania.
TRIAL("Uporządkuj: bez źródeł albo bez pozycji niepewnych nie ma okna z paskiem") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path lone = nooked("twa-pytanie-bez-zrodel");

    std::ofstream{lone / "heat.mkv"} << "wideo";

    {
        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}};

        one.visit(one.left(), lone);

        ought(turned(loop, *one.left(), lone));

        const Tidied got = tidied(loop, one);

        ought(got.planned);
        ought(!got.matching);
        ought(anywhere(one.render({{0, 0}, {140, 30}}), "To confirm (1)"));

        one.modals()->close();
    }

    const stdfs::path sure = nooked("twa-pytanie-pewne");

    std::ofstream{sure / "Alien (1979).mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Obcy", 1979, "348", "Alien")});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), sure);

    ought(turned(loop, *one.left(), sure));

    const Tidied got = tidied(loop, one);

    ought(got.planned);
    ought(!got.matching);
    same(source->calls.load(), 0);
    ought(!stdfs::exists(sure / ".twa" / "matches.json"));

    one.modals()->close();

    ought(stored(loop, settings));
}

// **Źródła z ustawień** (L4): pytamy tylko te, które wymienia lista dziedziny (`metadata.films`), każde raz, a nazw,
// których program nie zna, nie ma. Pusta lista to „nigdzie" — bez okna z paskiem i bez jednego pytania.
TRIAL("Uporządkuj: pytamy tylko źródła z ustawień, a pusta lista nie pyta nikogo") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-pytanie-wybor-zrodel");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Gorączka", 1995, "949", "Heat")});

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));

    for (const std::vector<std::string>& listed : {std::vector<std::string>{}, std::vector<std::string>{"wikidata", "tvmaze"}}) {
        settings.set("metadata", "films", listed);

        const Tidied got = tidied(loop, one);

        ought(got.planned);
        ought(!got.matching);
        same(source->calls.load(), 0);
        ought(anywhere(one.render({{0, 0}, {140, 30}}), "To confirm (1)"));

        one.modals()->close();
    }

    settings.set("metadata", "films", std::vector<std::string>{"nieznane", "tmdb", "tmdb"});

    // Nieznane odpada, a dwa razy wymienione źródło pyta się raz — także o pozycję, której jego
    // odpowiedź nie rozstrzyga.
    std::ofstream{where / "solaris.mkv"} << "wideo";

    ought(tidied(loop, one).planned);
    same(source->calls.load(), 2);

    one.modals()->close();

    ought(stored(loop, settings));
}

// **Wykonanie z opisami i plakatami** (L7): po „Wykonaj" pozycje z NFO dostają szczegóły, a zaznaczone
// do plakatu — plakat; potem przenosiny i NFO. Komunikat mówi, ile NFO powstało bez szczegółów i ile
// plakatów nie przyszło. Bez NFO i bez plakatów etapu nie ma: szczegółów nikt nie pyta.
TRIAL("Uporządkuj: wykonanie pobiera opisy i plakaty, komunikat mówi, czego zabrakło") {
    twa::Settings settings;

    talcite::Loop loop;

    const auto run = [&settings, &loop](const std::string& name, bool silent, bool posters, bool pictured = false) {
        const stdfs::path where = nooked(name);

        std::ofstream{where / "heat.mkv"} << "wideo";

        Candidate heat = movie("Gorączka", 1995, "949", "Heat");

        heat.poster = "https://image.tmdb.org/t/p/original/heat.jpg";

        const auto source = std::make_shared<Answering>(std::vector<Candidate>{heat});

        source->silent.store(silent);

        if (pictured) {
            constexpr unsigned char png[] = {
                0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00,
                0x14, 0x00, 0x00, 0x00, 0x08, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf9, 0x9d, 0xdf, 0xed, 0x00, 0x00, 0x00, 0x16, 0x49,
                0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xb0, 0xd9, 0x77, 0xf2, 0x3f, 0x35, 0x31, 0xc3, 0x08, 0x34, 0x70, 0x14, 0x50,
                0x0c, 0x00, 0x95, 0xa6, 0xdc, 0xa1, 0x9f, 0x6d, 0x4f, 0xb7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae,
                0x42, 0x60, 0x82};

            talcite::Bytes made;

            for (const unsigned char one : png) made.push_back(std::byte{one});

            source->picture = made;
        }

        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source),
                            talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}};

        one.visit(one.left(), where);

        ought(turned(loop, *one.left(), where));
        ought(tidied(loop, one).planned);

        if (posters) ought(pressed(one, U'P'));

        ought(pressed(one, U'o'));

        std::string said;

        ought(awaited(loop, [&one, &said] {
            const talcite::View seen = one.render({{0, 0}, {140, 30}});

            if (!anywhere(seen, "Tidied up 1 of 1 items.")) return false;

            for (int y = 0; y < seen.size().high; ++y) said += read(seen, y) + "\n";

            return true;
        }));

        std::ifstream input{where / "Heat (1995)" / "Heat (1995).nfo", std::ios::binary};

        const std::string nfo{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        one.modals()->close();

        ought(stored(loop, settings));

        std::error_code why;

        const bool poster = std::filesystem::exists(where / "Heat (1995)" / "poster.png", why);

        return std::tuple{said, nfo, source->details.load(), poster};
    };

    {
        const auto [said, nfo, details, poster] = run("twa-l7-ekran-pelne", false, false);

        same(details, 1);
        ought(nfo.find("Michael Mann") != std::string::npos);
        ought(said.find("NFO without source details") == std::string::npos);
        ought(said.find("Posters that did not come") == std::string::npos);
    }

    {
        const auto [said, nfo, details, poster] = run("twa-l7-ekran-braki", true, true);

        same(details, 1);
        ought(nfo.find("Gorączka") != std::string::npos);
        ought(nfo.find("Michael Mann") == std::string::npos);
        ought(said.find("NFO without source details: 1") != std::string::npos);
        ought(said.find("Posters that did not come or are not images: 1.") != std::string::npos);
        ought(!poster);
    }

    {
        const auto [said, nfo, details, poster] = run("twa-l7-ekran-plakat", false, true, true);

        ought(poster);
        ought(said.find("Posters that did not come") == std::string::npos);
    }
}

// Przerwij w oknie wykonania, zanim przyszły opisy: nic nie rusza, a komunikat mówi o przerwaniu —
// nie o NFO bez szczegółów, bo żadne nie powstało.
TRIAL("Uporządkuj: Przerwij przy opisach nie wykonuje niczego") {
    twa::Settings settings;

    talcite::Loop loop;

    const stdfs::path where = nooked("twa-l7-ekran-przerwij");

    std::ofstream{where / "heat.mkv"} << "wideo";

    const auto source = std::make_shared<Answering>(std::vector<Candidate>{movie("Gorączka", 1995, "949", "Heat")});

    source->holding.store(true);

    twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source)};

    one.visit(one.left(), where);

    ought(turned(loop, *one.left(), where));
    ought(tidied(loop, one).planned);
    ought(pressed(one, U'o'));
    ought(awaited(loop, [&one, &source] {
        return source->parked() == 1 && anywhere(one.render({{0, 0}, {140, 30}}), "Fetching descriptions and posters");
    }));

    ought(pressed(one, U'A'));

    source->released();

    std::string said;

    ought(awaited(loop, [&one, &said] {
        const talcite::View seen = one.render({{0, 0}, {140, 30}});

        if (!anywhere(seen, "Stopped after 0 of")) return false;

        for (int y = 0; y < seen.size().high; ++y) said += read(seen, y) + "\n";

        return true;
    }));

    ought(said.find("NFO without source details") == std::string::npos);
    ought(std::filesystem::exists(where / "heat.mkv"));

    one.modals()->close();

    ought(stored(loop, settings));
}

namespace {

// Atrapa MusicBrainz z okładkami: jeden kandydat albumu na każde pytanie, a obraz dla każdej karty
// albumu (`pictures`) z `picture` albo odmowa — kandydat adresu plakatu nie ma, jak u MusicBrainz.
class Sung : public Source {
public:
    [[nodiscard]] std::string_view name() const override { return "MusicBrainz"; }

    [[nodiscard]] std::string_view id() const override { return "musicbrainz"; }

    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::album; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) {
            Candidate one;

            one.source = "musicbrainz";
            one.id = "g1";
            one.card.identity.kind = Kind::album;
            one.card.identity.title = "Album";
            one.card.identity.by = "Band";
            one.card.identity.years.from = 1999;
            one.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"musicbrainzreleasegroup", "g1"}}});

            resolve(std::vector<Candidate>{one});
        }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate one, Tongue) override {
        return talcite::Promise<Card>{[card = one.card](auto resolve, auto) { resolve(card); }};
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::Promise<talcite::Bytes>{[picture = picture](auto resolve, auto reject) {
            if (picture) {
                resolve(*picture);

                return;
            }

            reject(std::make_exception_ptr(std::runtime_error{"No covers here."}));
        }};
    }

    [[nodiscard]] bool pictures(const Card& one) const override { return one.identity.kind == Kind::album; }

    std::optional<talcite::Bytes> picture;
};

}

// **Okładki przy porządkowaniu muzyki** (L12d): album dopasowany do kandydata bez adresu plakatu dostaje
// okładkę od źródła obrazów, gdy pole „Covers for the ticked" jest zaznaczone; komunikat mówi
// o okładkach, które nie przyszły, a nie o plakatach.
TRIAL("Uporządkuj muzykę: okładka dla zaznaczonych, komunikat mówi o okładkach") {
    twa::Settings settings;

    talcite::Loop loop;

    const auto run = [&settings, &loop](const std::string& name, bool pictured) {
        const stdfs::path where = nooked(name);

        std::error_code why;

        stdfs::create_directories(where / "Band" / "album", why);

        std::ofstream{where / "Band" / "album" / "1 - Song.flac"} << "x";

        twa::shelf::founded(Library{where, Layout::jellyfin, Realm::music}, twa::codecs::json()).await();

        const auto source = std::make_shared<Sung>();

        if (pictured) {
            constexpr unsigned char png[] = {
                0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00,
                0x14, 0x00, 0x00, 0x00, 0x08, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf9, 0x9d, 0xdf, 0xed, 0x00, 0x00, 0x00, 0x16, 0x49,
                0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xb0, 0xd9, 0x77, 0xf2, 0x3f, 0x35, 0x31, 0xc3, 0x08, 0x34, 0x70, 0x14, 0x50,
                0x0c, 0x00, 0x95, 0xa6, 0xdc, 0xa1, 0x9f, 0x6d, 0x4f, 0xb7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae,
                0x42, 0x60, 0x82};

            talcite::Bytes made;

            for (const unsigned char one : png) made.push_back(std::byte{one});

            source->picture = made;
        }

        twa::ui::Panels one{settings, twa::codecs::Xml{talcite::adapters::pugixml::codec()}, sourced(source),
                            talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}};

        one.visit(one.left(), where);

        ought(turned(loop, *one.left(), where));
        ought(tidied(loop, one).planned);
        ought(anywhere(one.render({{0, 0}, {140, 30}}), "Covers for the ticked"));
        ought(!anywhere(one.render({{0, 0}, {140, 30}}), "Posters for the ticked"));
        ought(pressed(one, U'C'));
        ought(pressed(one, U'o'));

        std::string said;

        ought(awaited(loop, [&one, &said] {
            const talcite::View seen = one.render({{0, 0}, {140, 30}});

            if (!anywhere(seen, "Tidied up 1 of 1 items.")) return false;

            for (int y = 0; y < seen.size().high; ++y) said += read(seen, y) + "\n";

            return true;
        }));

        one.modals()->close();

        ought(stored(loop, settings));

        return std::pair{said, stdfs::exists(where / "Band" / "Album (1999)" / "folder.png", why)};
    };

    {
        const auto [said, covered] = run("twa-l12d-ekran-okladka", true);

        ought(covered);
        ought(said.find("Covers that did not come") == std::string::npos);
    }

    {
        const auto [said, covered] = run("twa-l12d-ekran-bez-okladki", false);

        ought(!covered);
        ought(said.find("Covers that did not come or are not images: 1.") != std::string::npos);
        ought(said.find("Posters") == std::string::npos);
    }
}
