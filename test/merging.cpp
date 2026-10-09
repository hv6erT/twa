#include "twa/match.hpp"
#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <regex>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/shelf.hpp"

#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// **Kilka źródeł naraz** (L4): kandydaci jednego utworu z różnych źródeł zlewają się w jednego,
// kolejność źródeł to pierwszeństwo i koniec pytań, gdy już coś rozstrzyga, a pamięć odpowiedzi
// trzyma się na źródło. Źródła to atrapy z tabelą odpowiedzi; nikt nie idzie do sieci.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

using Ids = std::map<std::string, std::string>;

Candidate made(std::string source, std::string id, std::string title, std::optional<int> year, Ids ids = {},
               Kind kind = Kind::movie) {
    Candidate one;

    one.source = std::move(source);
    one.id = std::move(id);
    one.card.identity.kind = kind;
    one.card.identity.title = std::move(title);
    one.card.identity.years.from = year;

    if (!ids.empty()) one.card.description.set(Trait::ids, std::move(ids));

    return one;
}

const Ids* ids_of(const Candidate& one) { return one.card.description.get<Ids>(Trait::ids); }

// Atrapa źródła o podanej nazwie: odpowiada z tabeli po tytule z rozpoznania i liczy pytania.
class Named : public Source {
public:
    Named(std::string id, std::map<std::string, std::vector<Candidate>> answers)
        : id_(std::move(id)), answers_(std::move(answers)) {}

    [[nodiscard]] std::string_view name() const override { return id_; }

    [[nodiscard]] std::string_view id() const override { return id_; }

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
    std::string id_;
    std::map<std::string, std::vector<Candidate>> answers_;
};

Search search(std::vector<std::shared_ptr<Named>> sources, bool offline = false) {
    Search made;

    for (const std::shared_ptr<Named>& one : sources) made.sources.push_back(talcite::Seam<Source>{one});

    made.tongue = Tongue{"pl-PL", "en-US"};
    made.offline = offline;

    return made;
}

Library film(const stdfs::path& root) { return Library{root, Layout::jellyfin, Realm::film}; }

Plan hunted(const stdfs::path& root, Search given) {
    return matched(planned(film(root), twa::codecs::Xml{talcite::adapters::pugixml::codec()}).await(), std::move(given),
                   twa::codecs::json())
        .await();
}

std::string remembered(const stdfs::path& root) {
    std::ifstream input{root / ".twa" / "matches.json", std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

}

TRIAL("Zlewanie: wspólny identyfikator łączy, inny rozdziela, a rodzaj musi się zgadzać") {
    const Candidate tmdb = made("tmdb", "949", "Gorączka", 1995, {{"tmdb", "949"}});
    const Candidate wiki = made("wikidata", "Q496255", "Heat", 1995, {{"tmdb", "949"}, {"imdb", "tt0113277"}});

    ought(alike(tmdb, wiki));
    ought(alike(wiki, tmdb));

    // Wspólny klucz z inną wartością rozstrzyga w drugą stronę, choć tytuł i rok się zgadzają.
    ought(!alike(made("tmdb", "1", "Heat", 1995, {{"tmdb", "1"}}), made("wikidata", "Q1", "Heat", 1995, {{"tmdb", "2"}})));

    // TMDB numeruje filmy i seriale osobno: ten sam numer przy innym rodzaju to inny utwór.
    ought(!alike(made("tmdb", "1399", "Gra o tron", 2011, {{"tmdb", "1399"}}),
                 made("wikidata", "Q23572", "Game of Thrones", 2011, {{"tmdb", "1399"}}, Kind::series)));

    // Pusta wartość nie jest wspólnym kluczem.
    ought(!alike(made("tmdb", "1", "Heat", 1995, {{"imdb", ""}}), made("wikidata", "Q1", "Gorączka", 1995, {{"imdb", ""}})));
}

TRIAL("Zlewanie: bez wspólnego identyfikatora tytuł i ten sam rok, a różne lata zostają osobno") {
    Candidate tvmaze = made("tvmaze", "169", "Breaking Bad", 2008, {{"tvmaze", "169"}}, Kind::series);
    const Candidate tmdb = made("tmdb", "1396", "Breaking Bad", 2008, {{"tmdb", "1396"}}, Kind::series);

    ought(alike(tvmaze, tmdb));

    // Tytuł oryginalny po jednej stronie trafia w zwykły po drugiej, po ujednoliceniu.
    Candidate polish = made("tmdb", "949", "Gorączka", 1995);

    polish.card.description.set(Trait::original, std::string{"Heat"});

    ought(alike(polish, made("wikidata", "Q1", "HEAT!", 1995)));

    // Remake: ten sam tytuł, inny rok.
    ought(!alike(made("tmdb", "593", "Solaris", 1972), made("wikidata", "Q2", "Solaris", 2002)));

    // Bez roku po którejś stronie nie zgadujemy.
    ought(!alike(made("tmdb", "593", "Solaris", std::nullopt), made("wikidata", "Q2", "Solaris", 1972)));

    // Pusty tytuł — także taki, z którego po ujednoliceniu nic nie zostaje — niczego nie łączy.
    ought(!alike(made("tmdb", "1", "", 1995), made("wikidata", "Q1", "", 1995)));
    ought(!alike(made("tmdb", "1", "?!", 1995), made("wikidata", "Q1", "…", 1995)));

    tvmaze.card.identity.kind = Kind::movie;

    ought(!alike(tvmaze, tmdb));
}

TRIAL("Zlewanie: prowadzi źródło wcześniejsze, późniejsze dopełnia braki, a klucze wchłoniętych zostają") {
    Candidate tmdb = made("tmdb", "949", "Gorączka", 1995, {{"tmdb", "949"}});

    tmdb.poster = "/949.jpg";

    Candidate wiki = made("wikidata", "Q496255", "Heat", 1995, {{"tmdb", "949"}, {"imdb", "tt0113277"}});

    wiki.card.description.set(Trait::original, std::string{"Heat"});
    wiki.card.description.set(Trait::director, std::vector<std::string>{"Michael Mann"});

    const std::vector<std::string> order{"tmdb", "wikidata"};

    // Kolejność odpowiedzi nie gra roli — prowadzi kolejność z ustawień. Plakat prowadzącego zostaje,
    // choćby wchłonięty miał własny.
    Candidate pictured = wiki;

    pictured.poster = "/inny.jpg";

    const std::vector<Candidate> one = merged({pictured, tmdb}, order);

    same(one.size(), std::size_t{1});
    same(one.front().source, std::string{"tmdb"});
    same(one.front().card.identity.title, std::string{"Gorączka"});
    same(one.front().poster, std::string{"/949.jpg"});
    same(*one.front().card.description.get<std::string>(Trait::original), std::string{"Heat"});
    same(*one.front().card.description.get<std::vector<std::string>>(Trait::director),
         std::vector<std::string>{"Michael Mann"});
    same(*ids_of(one.front()), (Ids{{"tmdb", "949"}, {"imdb", "tt0113277"}}));
    same(one.front().also, std::vector<std::string>{"wikidata:Q496255"});

    // Odwrotna kolejność: prowadzi Wikidata, a TMDB dokłada tylko braki.
    const std::vector<std::string> back{"wikidata", "tmdb"};
    const std::vector<Candidate> two = merged({tmdb, wiki}, back);

    same(two.size(), std::size_t{1});
    same(two.front().source, std::string{"wikidata"});
    same(two.front().card.identity.title, std::string{"Heat"});

    // Prowadzący bez plakatu bierze plakat wchłoniętego razem z nazwą jego źródła — tylko ono umie go pobrać.
    same(two.front().poster, std::string{"/949.jpg"});
    same(two.front().pictured, std::string{"tmdb"});
    same(two.front().also, std::vector<std::string>{"tmdb:949"});

    // Źródło spoza kolejności idzie na koniec; trzeci wchłonięty dokłada swój klucz.
    const Candidate other = made("inne", "7", "Gorączka", 1995, {{"tmdb", "949"}});
    const std::vector<Candidate> three = merged({other, wiki, tmdb}, order);

    same(three.size(), std::size_t{1});
    same(three.front().source, std::string{"tmdb"});
    same(three.front().also, (std::vector<std::string>{"wikidata:Q496255", "inne:7"}));

    // Różne utwory zostają osobno, w kolejności źródeł.
    const std::vector<Candidate> apart = merged({made("wikidata", "Q2", "Solaris", 2002), made("tmdb", "593", "Solaris", 1972)}, order);

    same(apart.size(), std::size_t{2});
    same(apart.front().source, std::string{"tmdb"});
}

TRIAL("Zlewanie: dwa wpisy jednego źródła zostają osobno, także przez trzeciego") {
    const std::vector<std::string> order{"tvmaze", "wikidata"};

    const std::vector<Candidate> same_source =
        merged({made("tvmaze", "1", "Fargo", 2014), made("tvmaze", "2", "Fargo", 2014)}, order);

    same(same_source.size(), std::size_t{2});

    // Wikidata pasuje do obu; wchłania ją pierwszy, a drugi wpis TVmaze nie wchodzi już do pierwszego.
    const std::vector<Candidate> bridged = merged(
        {made("tvmaze", "1", "Fargo", 2014), made("tvmaze", "2", "Fargo", 2014), made("wikidata", "Q1", "Fargo", 2014)}, order);

    same(bridged.size(), std::size_t{2});
    same(bridged.front().also, std::vector<std::string>{"wikidata:Q1"});
    ought(bridged.back().also.empty());

    // Wikidata prowadzi: wchłania pierwszy wpis TVmaze, a drugiego już nie — wchłonięty stoi w `also`.
    const std::vector<std::string> first{"wikidata", "tvmaze"};

    const std::vector<Candidate> led = merged(
        {made("tvmaze", "1", "Fargo", 2014), made("tvmaze", "2", "Fargo", 2014), made("wikidata", "Q1", "Fargo", 2014)}, first);

    same(led.size(), std::size_t{2});
    same(led.front().source, std::string{"wikidata"});
    same(led.front().also, std::vector<std::string>{"tvmaze:1"});
    same(led.back().id, std::string{"2"});
}

// Usterka z L9b, którą zlewanie zdejmuje: ten sam utwór z dwóch źródeł stał na liście dwa razy z równą
// oceną, przewagi nie było i nic nie rozstrzygało — w szukaniu ręcznym, które pyta wszystkie źródła,
// i w pamięci, która trzyma odpowiedzi obu. Późniejsze źródło dopełnia przy tym tytuł oryginalny,
// więc kandydat, który sam nie rozstrzygał, rozstrzyga zlany.
TRIAL("Źródła: ten sam utwór z dwóch źródeł to jeden kandydat i rozstrzyga") {
    const auto tmdb = std::make_shared<Named>("tmdb", std::map<std::string, std::vector<Candidate>>{
                                                          {"Heat", {made("tmdb", "949", "Heat", 1995, {{"tmdb", "949"}})}}});

    Candidate wiki_heat = made("wikidata", "Q496255", "Gorączka", 1995, {{"tmdb", "949"}, {"imdb", "tt0113277"}});

    wiki_heat.card.description.set(Trait::original, std::string{"Heat"});

    const auto wiki =
        std::make_shared<Named>("wikidata", std::map<std::string, std::vector<Candidate>>{{"Heat", {wiki_heat}}});

    Identity wanted;

    wanted.title = "Heat";
    wanted.years.from = 1995;

    const std::vector<Ranked> found = sought(search({tmdb, wiki}), wanted).await();

    same(found.size(), std::size_t{1});
    ought(decisive(found));
    same(*ids_of(found.front().candidate), (Ids{{"tmdb", "949"}, {"imdb", "tt0113277"}}));

    // Pierwsze źródło daje sam tytuł polski bez oryginału — za słabo; Wikidata dokłada oryginał.
    const stdfs::path root = nooked("twa-zrodla-dwa");

    std::ofstream{root / "Heat.1995.mkv"} << "wideo";

    const auto polish = std::make_shared<Named>("tmdb", std::map<std::string, std::vector<Candidate>>{
                                                            {"Heat", {made("tmdb", "949", "Gorączka", 1995, {{"tmdb", "949"}})}}});
    const auto bridge = std::make_shared<Named>("wikidata", std::map<std::string, std::vector<Candidate>>{{"Heat", {wiki_heat}}});

    const Plan both = hunted(root, search({polish, bridge}));

    same(both.placements.front().standing, Standing::certain);
    same(both.placements.front().candidates.size(), std::size_t{1});
    same(both.placements.front().candidates.front().candidate.source, std::string{"tmdb"});
    same(polish->calls.load(), 1);
    same(bridge->calls.load(), 1);
}

TRIAL("Źródła: gdy wcześniejsze rozstrzyga, dalszych się nie pyta, a pamięć ich potem nie dopytuje") {
    const stdfs::path root = nooked("twa-zrodla-kolejnosc");

    std::ofstream{root / "Heat.1995.mkv"} << "wideo";

    const auto first = std::make_shared<Named>("tmdb", std::map<std::string, std::vector<Candidate>>{
                                                           {"Heat", {made("tmdb", "949", "Heat", 1995)}}});
    const auto second = std::make_shared<Named>("wikidata", std::map<std::string, std::vector<Candidate>>{
                                                                {"Heat", {made("wikidata", "Q1", "Heat", 1995)}}});

    const Plan once = hunted(root, search({first, second}));

    same(once.placements.front().standing, Standing::certain);
    same(first->calls.load(), 1);
    same(second->calls.load(), 0);

    // Drugi przebieg: pamięć rozstrzyga, więc nikt nie słyszy pytania — ani to, które odpowiedziało,
    // ani to, którego nie pytano.
    const Plan again = hunted(root, search({first, second}));

    same(again.placements.front().standing, Standing::certain);
    same(first->calls.load(), 1);
    same(second->calls.load(), 0);

    // Odwrotna kolejność: pamięć dalej rozstrzyga, a prowadzi to, co zapamiętane.
    (void)hunted(root, search({second, first}));

    same(second->calls.load(), 0);
}

TRIAL("Pamięć: źródło dołożone później dopytuje się samo, a odpowiedzi pozostałych zostają") {
    const stdfs::path root = nooked("twa-zrodla-dolozone");

    std::ofstream{root / "solaris.mkv"} << "wideo";

    const auto first = std::make_shared<Named>(
        "tmdb", std::map<std::string, std::vector<Candidate>>{
                    {"solaris", {made("tmdb", "593", "Solaris", 1972), made("tmdb", "2103", "Solaris", 2002)}}});
    const auto later = std::make_shared<Named>(
        "wikidata", std::map<std::string, std::vector<Candidate>>{{"solaris", {made("wikidata", "Q1", "Solaris", 1972)}}});

    (void)hunted(root, search({first}));

    same(first->calls.load(), 1);

    // Remake — nic nie rozstrzyga, więc dołożone źródło dopytuje się samo, a odpowiedzi pierwszego
    // przychodzą z pamięci.
    const Plan grown = hunted(root, search({first, later}));

    same(first->calls.load(), 1);
    same(later->calls.load(), 1);
    same(grown.placements.front().candidates.size(), std::size_t{2});
    ought(remembered(root).find("\"answered\"") != std::string::npos);
    ought(remembered(root).find("Q1") != std::string::npos);
    ought(remembered(root).find("2103") != std::string::npos);

    // Oba odpowiedziały — trzeci przebieg nie pyta nikogo i nie przepisuje wpisu: czas pytania,
    // cofnięty tu ręcznie, zostaje.
    const std::string before = std::regex_replace(remembered(root), std::regex{"\"asked\" *: *[0-9]+"}, "\"asked\": 7");

    ought(before.find("\"asked\": 7") != std::string::npos);

    std::ofstream{root / ".twa" / "matches.json", std::ios::binary | std::ios::trunc} << before;

    (void)hunted(root, search({first, later}));

    same(first->calls.load(), 1);
    same(later->calls.load(), 1);
    same(remembered(root), before);
}

// Wpis sprzed L4 nie wie, kto odpowiedział — liczy się tak jak dotąd, jakby odpowiedziały wszystkie.
TRIAL("Pamięć: wpis bez listy odpowiedzi nie dopytuje źródeł") {
    const stdfs::path root = nooked("twa-zrodla-dawny-wpis");

    std::ofstream{root / "solaris.mkv"} << "wideo";

    const auto tmdb = std::make_shared<Named>(
        "tmdb", std::map<std::string, std::vector<Candidate>>{
                    {"solaris", {made("tmdb", "593", "Solaris", 1972), made("tmdb", "2103", "Solaris", 2002)}}});

    (void)hunted(root, search({tmdb}));

    const std::string old = std::regex_replace(remembered(root), std::regex{",\\s*\"answered\"\\s*:\\s*\\[[^\\]]*\\]"}, "");

    ought(old.find("answered") == std::string::npos);
    ought(old.find("2103") != std::string::npos);

    std::ofstream{root / ".twa" / "matches.json", std::ios::binary | std::ios::trunc} << old;

    const Plan again = hunted(root, search({tmdb}));

    same(tmdb->calls.load(), 1);
    same(again.placements.front().candidates.size(), std::size_t{2});
}

// Wybór zapisany pod kluczem źródła, które potem zostało wchłonięte przez wcześniejsze, dalej trafia:
// klucz wchłoniętego idzie do `also`.
TRIAL("Pamięć: wybór człowieka trafia także w kandydata wchłoniętego przez wcześniejsze źródło") {
    const stdfs::path root = nooked("twa-zrodla-wchloniety-wybor");

    std::ofstream{root / "solaris.mkv"} << "wideo";

    const auto wiki = std::make_shared<Named>(
        "wikidata", std::map<std::string, std::vector<Candidate>>{
                        {"solaris", {made("wikidata", "Q1", "Solaris", 1972), made("wikidata", "Q2", "Solaris", 2002)}}});
    const auto tmdb = std::make_shared<Named>(
        "tmdb", std::map<std::string, std::vector<Candidate>>{
                    {"solaris", {made("tmdb", "593", "Solaris", 1972), made("tmdb", "2103", "Solaris", 2002)}}});

    Plan first = hunted(root, search({wiki}));

    const std::vector<Ranked>& offered = first.placements.front().candidates;
    const auto old = std::find_if(offered.begin(), offered.end(), [](const Ranked& one) { return one.candidate.id == "Q1"; });

    ought(old != offered.end());

    first = chosen(std::move(first), 0, static_cast<std::size_t>(old - offered.begin())).await();

    memorized(first, twa::codecs::json()).await();

    // TMDB przed Wikidata: prowadzi TMDB, a wybór „wikidata:Q1" siedzi w jego `also`.
    const Plan led = hunted(root, search({tmdb, wiki}));
    const Placement& one = led.placements.front();

    same(tmdb->calls.load(), 1);
    same(one.candidates.size(), std::size_t{2});
    ought(one.chosen.has_value());
    ought(one.confirmed);
    same(one.candidates[*one.chosen].candidate.id, std::string{"593"});
}

TRIAL("Pamięć: kandydaci źródła wyłączonego nie wracają, wybór człowieka zostaje, a włączone z powrotem wraca bez sieci") {
    const stdfs::path root = nooked("twa-zrodla-wylaczone");

    std::ofstream{root / "solaris.mkv"} << "wideo";

    const auto tmdb = std::make_shared<Named>(
        "tmdb", std::map<std::string, std::vector<Candidate>>{
                    {"solaris", {made("tmdb", "593", "Solaris", 1972), made("tmdb", "2103", "Solaris", 2002)}}});
    const auto wiki = std::make_shared<Named>("wikidata", std::map<std::string, std::vector<Candidate>>{});

    Plan first = hunted(root, search({tmdb}));

    same(first.placements.front().candidates.size(), std::size_t{2});

    // Wyłączone TMDB: jego kandydatów nie ma, a Wikidata dopytuje się, bo jeszcze nie odpowiadała.
    const Plan off = hunted(root, search({wiki}));

    ought(off.placements.front().candidates.empty());
    same(wiki->calls.load(), 1);

    // TMDB z powrotem: jego odpowiedź leży w pamięci, więc nikt nie pyta sieci.
    const Plan back = hunted(root, search({tmdb, wiki}));

    same(back.placements.front().candidates.size(), std::size_t{2});
    same(tmdb->calls.load(), 1);
    same(wiki->calls.load(), 1);

    // Wybór człowieka zostaje, choćby jego źródło było wyłączone.
    first = chosen(std::move(first), 0, std::size_t{1}).await();

    memorized(first, twa::codecs::json()).await();

    const Plan kept = hunted(root, search({wiki}));

    same(kept.placements.front().candidates.size(), std::size_t{1});
    same(kept.placements.front().candidates.front().candidate.id, std::string{"2103"});
    ought(kept.placements.front().chosen.has_value());
}

// Wybrany kandydat źródła wyłączonego jest w przebiegu (wybór człowieka zostaje) i w dawnym wpisie —
// wpis zapisany na nowo, gdy pyta się nowe źródło, ma go raz.
TRIAL("Pamięć: wybrany kandydat wyłączonego źródła staje we wpisie raz") {
    const stdfs::path root = nooked("twa-zrodla-wybor-wylaczonego");

    std::ofstream{root / "solaris.mkv"} << "wideo";

    const auto tmdb = std::make_shared<Named>(
        "tmdb", std::map<std::string, std::vector<Candidate>>{
                    {"solaris", {made("tmdb", "593", "Солярис", 1972), made("tmdb", "2103", "Solaris", 2002)}}});
    const auto wiki = std::make_shared<Named>("wikidata", std::map<std::string, std::vector<Candidate>>{});

    Plan first = hunted(root, search({tmdb}));

    const std::vector<Ranked>& offered = first.placements.front().candidates;
    const auto old = std::find_if(offered.begin(), offered.end(), [](const Ranked& one) { return one.candidate.id == "593"; });

    ought(old != offered.end());

    first = chosen(std::move(first), 0, static_cast<std::size_t>(old - offered.begin())).await();

    memorized(first, twa::codecs::json()).await();

    // Sam wybór po tytule cyrylicą nie rozstrzyga, więc Wikidata, która jeszcze nie odpowiadała, słyszy pytanie.
    (void)hunted(root, search({wiki}));

    same(wiki->calls.load(), 1);

    const Plan all = hunted(root, search({tmdb, wiki}));

    same(tmdb->calls.load(), 1);
    same(all.placements.front().candidates.size(), std::size_t{2});
    ought(all.placements.front().chosen.has_value());
}

// Pamięć trzyma identyfikatory kandydatów, bo po nich się zlewają: dwa tytuły różne, wspólny numer TMDB.
TRIAL("Pamięć: zlewanie po identyfikatorach działa także z pamięci") {
    const stdfs::path root = nooked("twa-zrodla-pamiec-numerow");

    std::ofstream{root / "Heat.1995.mkv"} << "wideo";

    const auto tmdb = std::make_shared<Named>("tmdb", std::map<std::string, std::vector<Candidate>>{
                                                          {"Heat", {made("tmdb", "949", "Gorączka", 1995, {{"tmdb", "949"}})}}});
    const auto wiki = std::make_shared<Named>(
        "wikidata", std::map<std::string, std::vector<Candidate>>{{"Heat", {made("wikidata", "Q496255", "Fieber", 1995, {{"tmdb", "949"}})}}});

    const Plan asked = hunted(root, search({tmdb, wiki}));

    same(wiki->calls.load(), 1);
    same(asked.placements.front().candidates.size(), std::size_t{1});

    const Plan again = hunted(root, search({tmdb, wiki}));

    same(tmdb->calls.load(), 1);
    same(wiki->calls.load(), 1);
    same(again.placements.front().candidates.size(), std::size_t{1});
    same(*ids_of(again.placements.front().candidates.front().candidate), (Ids{{"tmdb", "949"}}));
}

TRIAL("Bez sieci: pamięć odpowiada, a źródła nie słyszą pytania") {
    const stdfs::path root = nooked("twa-zrodla-bez-sieci");

    std::ofstream{root / "Heat.1995.mkv"} << "wideo";
    std::ofstream{root / "solaris.mkv"} << "wideo";

    const auto tmdb = std::make_shared<Named>(
        "tmdb", std::map<std::string, std::vector<Candidate>>{
                    {"Heat", {made("tmdb", "949", "Heat", 1995)}},
                    {"solaris", {made("tmdb", "593", "Solaris", 1972), made("tmdb", "2103", "Solaris", 2002)}}});

    const Plan offline = hunted(root, search({tmdb}, true));

    same(tmdb->calls.load(), 0);

    for (const Placement& one : offline.placements) {
        same(one.standing, Standing::doubtful);
        ought(one.candidates.empty());
    }

    (void)hunted(root, search({tmdb}));

    same(tmdb->calls.load(), 2);

    // Z pamięcią: bez sieci rozstrzyga to, co rozstrzygało, a reszta czeka z kandydatami.
    const Plan remembered_plan = hunted(root, search({tmdb}, true));

    same(tmdb->calls.load(), 2);

    std::size_t certain = 0;

    for (const Placement& one : remembered_plan.placements) {
        if (one.standing == Standing::certain) ++certain;

        ought(!one.candidates.empty());
    }

    same(certain, std::size_t{1});

    // Bez żadnego źródła pamięć też odpowiada — źródła TMDB nikt nie wyłączył, ale go nie ma, więc
    // jego kandydatów nie pokazujemy (tak samo jak wyłączonego).
    const Plan none = hunted(root, search({}, true));

    for (const Placement& one : none.placements) ought(one.candidates.empty());
}
