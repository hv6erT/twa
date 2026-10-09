#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/seam.hpp"
#include "talcite/tick.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/librarydialog.hpp"
#include "twa/nfo.hpp"
#include "twa/shelf.hpp"

#include "image.hpp"
#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// NFO w planie i plakaty na życzenie (L7): krok NFO za kandydatem, jego wykonanie — nowe albo
// uzupełniane, z poprzednią wersją w `kept/` — cofnięcie i ponowienie, a przed wykonaniem opisy
// i plakaty (`readied`). Wszystko na puli, więc próby czekają na obietnice wprost; źródło to atrapa.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

bool there(const stdfs::path& root, const std::string& relative) {
    std::error_code why;

    return stdfs::exists(root / pathed(relative), why);
}

Library film(const stdfs::path& root, bool described = true) {
    return Library{root, Layout::jellyfin, Realm::film, described};
}

History chronicle(const stdfs::path& root) { return History{root, twa::codecs::json()}; }

// Karta kandydata z wyszukiwania: tytuł, rok, oryginalny i identyfikator — tyle daje TMDB w wynikach.
Candidate heat() {
    Candidate made;

    made.source = "atrapa";
    made.id = "949";
    made.poster = "https://obrazy/heat.jpg";
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = "Gorączka";
    made.card.identity.years.from = 1995;
    made.card.description.set(Trait::original, Value{std::string{"Heat"}});
    made.card.description.set(Trait::outline, Value{std::string{"Z wyszukiwania."}});
    made.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"atrapa", "949"}}});

    return made;
}

// Szczegóły: to, co `detail` dokłada do wyniku wyszukiwania.
Card detailed_card() {
    Card made = heat().card;

    made.description.set(Trait::outline, Value{std::string{"Ze szczegółów."}});
    made.description.set(Trait::director, Value{std::vector<std::string>{"Michael Mann"}});
    made.description.set(Trait::ids,
                         Value{std::map<std::string, std::string>{{"atrapa", "949"}, {"imdb", "tt0113277"}}});

    return made;
}

std::size_t index_of(const Plan& from, const std::string& relative) {
    for (std::size_t made = 0; made < from.placements.size(); ++made)
        if (slashed(from.placements[made].from) == relative) return made;

    throw std::runtime_error{"Nie ma pozycji " + relative + "."};
}

// Plan biblioteki z kandydatem wybranym dla jednej pozycji — tą samą drogą co wybór człowieka.
Plan chose(const Library& on, const std::string& relative, Candidate one = heat()) {
    Plan made = planned(on, coded()).await();

    const std::size_t at = index_of(made, relative);

    made.placements[at].candidates = {Ranked{std::move(one), 1.0}};

    return chosen(std::move(made), at, 0).await();
}

const Placement& at(const Plan& from, const std::string& relative) { return from.placements[index_of(from, relative)]; }

// Plan do wykonania: sama pozycja, pewna — tak oddaje go okno planu.
Plan only(Plan from, const std::string& relative) {
    Placement one = at(from, relative);

    one.standing = Standing::certain;

    from.placements = {one};
    from.clashes.clear();

    return from;
}

std::optional<Wrote> wrote_in(const std::vector<Step>& steps) {
    for (const Step& one : steps)
        if (const auto* made = std::get_if<Wrote>(&one)) return *made;

    return std::nullopt;
}

// NFO przeczytane na nowo: tytuł i opis.
struct Read {
    std::string title;
    Description description;
};

Read read_nfo(const stdfs::path& where) {
    Nfo one{coded()};

    one.bytes(talcite::bytes(inside(where)));

    return Read{one.title(), one.description()};
}

// PNG 20×8 — ten sam co logo w próbach okna „O programie".
talcite::Bytes picture() {
    constexpr unsigned char png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x14,
        0x00, 0x00, 0x00, 0x08, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf9, 0x9d, 0xdf, 0xed, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41,
        0x54, 0x78, 0xda, 0x63, 0xb0, 0xd9, 0x77, 0xf2, 0x3f, 0x35, 0x31, 0xc3, 0x08, 0x34, 0x70, 0x14, 0x50, 0x0c, 0x00, 0x95,
        0xa6, 0xdc, 0xa1, 0x9f, 0x6d, 0x4f, 0xb7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    talcite::Bytes made;

    for (const unsigned char one : png) made.push_back(std::byte{one});

    return made;
}

talcite::Bytes raw(std::initializer_list<unsigned char> these) {
    talcite::Bytes made;

    for (const unsigned char one : these) made.push_back(std::byte{one});

    return made;
}

talcite::Seam<talcite::ImageProvider> images() {
    return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()};
}

// Atrapa źródła: szczegóły (albo odmowa) i plakat z `picture` (albo odmowa); liczy pytania.
class Furnished : public Source {
public:
    explicit Furnished(std::string id = "atrapa") : id_(std::move(id)) {}

    [[nodiscard]] std::string_view name() const override { return "Atrapa"; }

    [[nodiscard]] std::string_view id() const override { return id_; }

    [[nodiscard]] bool suits(Kind) const override { return true; }

    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{heat()}); }};
    }

    [[nodiscard]] talcite::Promise<Card> detail(Candidate, Tongue) override {
        details.fetch_add(1);

        return talcite::Promise<Card>{[this](auto resolve, auto reject) {
            if (failing.load()) {
                reject(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, "Atrapa milczy."}));

                return;
            }

            resolve(detailed_card());
        }};
    }

    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate one) override {
        {
            const std::lock_guard<std::mutex> held{guard_};

            asked.push_back(one.poster);
        }

        return talcite::Promise<talcite::Bytes>{[this](auto resolve, auto reject) {
            const std::lock_guard<std::mutex> held{guard_};

            if (!picture) {
                reject(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, "Atrapa nie ma plakatu."}));

                return;
            }

            resolve(*picture);
        }};
    }

    std::atomic<int> details{0};
    std::atomic<bool> failing{false};
    std::optional<talcite::Bytes> picture;
    std::vector<std::string> asked;

private:
    std::string id_;
    std::mutex guard_;
};

Search searched(const std::shared_ptr<Source>& one) {
    Search made;

    made.sources.push_back(talcite::Seam<Source>{one});
    made.tongue = Tongue{"pl-PL", "en-US"};

    return made;
}

}

// --- Krok NFO w planie ---------------------------------------------------------------------------

// Za kandydatem idzie NFO z jego opisem — ostatni krok pozycji, po przenosinach. Nowe dostaje nazwę
// wideo; NFO, które jedzie z wideo jako towarzyszące, uzupełnia się pod nową nazwą; `movie.nfo`
// w katalogu filmu zostaje sobą. Rozpoznanie z dysku — bez kandydata — nie ma czego dopisać.
TRIAL("Plan: NFO idzie za kandydatem — nowe, jadące z wideo albo movie.nfo") {
    const stdfs::path root = nooked("twa-l7-krok");

    put(root, "heat.mkv", "film");
    put(root, "solaris/solaris.mkv", "film");
    put(root, "solaris/solaris.nfo", "<movie><title>Solaris</title></movie>");
    put(root, "rocky.1976/rocky.1976.mkv", "film");
    put(root, "rocky.1976/movie.nfo", "<movie><title>Rocky</title></movie>");
    put(root, "żywot/żywot.mkv", "film");
    put(root, "żywot/ŻYWOT.nfo", "<movie><title>Żywot</title></movie>");

    const Plan fresh = chose(film(root), "heat.mkv");
    const Placement& one = at(fresh, "heat.mkv");

    same(one.standing, Standing::certain);
    ought(std::holds_alternative<Wrote>(one.steps.back()));
    ought(std::get<Wrote>(one.steps.back()) == (Wrote{pathed("Heat (1995)/Heat (1995).nfo"), true}));

    const Plan riding = chose(film(root), "solaris");

    ought(std::get<Wrote>(at(riding, "solaris").steps.back()) ==
          (Wrote{pathed("Heat (1995)/Heat (1995).nfo"), false}));

    // NFO o tym samym trzonie, ale wielkimi literami spoza ASCII, to też NFO jadące z wideo.
    const Plan shouting = chose(film(root), "żywot");

    ought(std::get<Wrote>(at(shouting, "żywot").steps.back()) ==
          (Wrote{pathed("Heat (1995)/Heat (1995).nfo"), false}));

    const Plan staying = chose(film(root), "rocky.1976");

    ought(std::get<Wrote>(at(staying, "rocky.1976").steps.back()) == (Wrote{pathed("Heat (1995)/movie.nfo"), false}));

    // Rozpoznanie z dysku kroku NFO nie ma, także po odrzuceniu kandydatów.
    ought(!wrote_in(at(planned(film(root), coded()).await(), "rocky.1976").steps));

    Plan none = planned(film(root), coded()).await();

    none.placements[index_of(none, "heat.mkv")].candidates = {Ranked{heat(), 1.0}};

    ought(!wrote_in(at(chosen(none, index_of(none, "heat.mkv"), std::nullopt).await(), "heat.mkv").steps));
}

// Biblioteka bez NFO (`described` wyłączone) nie dostaje kroku. Pozycja w porządku, która idzie za
// kandydatem, ma sam krok NFO — i jest pewna, bo jest co zrobić. Film luzem nie bierze cudzego
// `movie.nfo` leżącego obok.
TRIAL("Plan: biblioteka bez NFO, pozycja w porządku z samym NFO, film luzem obok movie.nfo") {
    const stdfs::path root = nooked("twa-l7-krok-bez");

    put(root, "heat.mkv", "film");
    put(root, "movie.nfo", "<movie><title>Cudze</title></movie>");
    put(root, "Heat (1995)/Heat (1995).mkv", "film");

    ought(!wrote_in(at(chose(film(root, false), "heat.mkv"), "heat.mkv").steps));

    ought(std::get<Wrote>(at(chose(film(root), "heat.mkv"), "heat.mkv").steps.back()) ==
          (Wrote{pathed("Heat (1995)/Heat (1995).nfo"), true}));

    // Katalog bez filmu (sam zwiastun) nie ma wideo, więc nie ma pod czyją nazwą położyć NFO.
    put(root, "rocky/rocky-trailer.mkv", "zwiastun");

    ought(!wrote_in(at(chose(film(root), "rocky"), "rocky").steps));

    const Plan tidy = chose(film(root), "Heat (1995)");
    const Placement& one = at(tidy, "Heat (1995)");

    same(one.steps.size(), std::size_t{1});
    ought(std::get<Wrote>(one.steps.front()) == (Wrote{pathed("Heat (1995)/Heat (1995).nfo"), true}));
    same(one.standing, Standing::certain);
}

// --- Wykonanie -----------------------------------------------------------------------------------

// Nowe NFO z karty — ze szczegółów, gdy są, a bez nich z karty kandydata. Wpis mówi `Wrote` nowe.
TRIAL("Wykonanie: nowe NFO z opisu kandydata, wpis mówi Wrote nowe") {
    const stdfs::path root = nooked("twa-l7-nowe");

    put(root, "heat.mkv", "film");

    Plan plan = only(chose(film(root), "heat.mkv"), "heat.mkv");

    const Entry entry = carried(chronicle(root), plan, {}, coded()).await().value();

    ought(entry.missed.empty());
    ought(std::get<Wrote>(entry.steps.back()) == (Wrote{pathed("Heat (1995)/Heat (1995).nfo"), true}));

    const Read got = read_nfo(root / pathed("Heat (1995)/Heat (1995).nfo"));

    same(got.title, std::string{"Gorączka"});
    same(*got.description.get<std::string>(Trait::outline), std::string{"Z wyszukiwania."});
    using Ids = std::map<std::string, std::string>;

    same(got.description.get<Ids>(Trait::ids)->at("atrapa"), std::string{"949"});

    // Ze szczegółami — to, co przyniósł `readied`.
    const stdfs::path other = nooked("twa-l7-nowe-szczegoly");

    put(other, "heat.mkv", "film");

    plan = only(chose(film(other), "heat.mkv"), "heat.mkv");
    plan.placements.front().described = detailed_card();

    (void)carried(chronicle(other), plan, {}, coded()).await();

    const Read detailed = read_nfo(other / pathed("Heat (1995)/Heat (1995).nfo"));

    same(*detailed.description.get<std::string>(Trait::outline), std::string{"Ze szczegółów."});
    same(detailed.description.get<std::vector<std::string>>(Trait::director)->front(), std::string{"Michael Mann"});
}

// NFO, które już jest, tylko się uzupełnia: tytuł i cechy, które w nim stoją, zostają, dochodzą te,
// których nie ma, a identyfikatory łączą się. Poprzednia wersja leży w `kept/` wpisu, bajt w bajt.
TRIAL("Wykonanie: istniejące NFO się uzupełnia, a poprzednia wersja idzie do kept") {
    const stdfs::path root = nooked("twa-l7-uzupelnia");

    const std::string before = "<movie><title>Heat</title><outline>Mój zarys.</outline>"
                               "<uniqueid type=\"imdb\">tt9999999</uniqueid><uniqueid type=\"tvdb\">123</uniqueid></movie>";

    put(root, "heat/heat.mkv", "film");
    put(root, "heat/heat.nfo", before);

    History history = chronicle(root);

    Plan plan = only(chose(film(root), "heat"), "heat");

    plan.placements.front().described = detailed_card();

    const Entry entry = carried(history, plan, {}, coded()).await().value();

    ought(entry.missed.empty());

    const stdfs::path nfo = pathed("Heat (1995)/Heat (1995).nfo");

    ought(std::get<Wrote>(entry.steps.back()) == (Wrote{nfo, false}));

    const Read got = read_nfo(root / nfo);

    same(got.title, std::string{"Heat"});
    same(*got.description.get<std::string>(Trait::outline), std::string{"Mój zarys."});
    same(got.description.get<std::vector<std::string>>(Trait::director)->front(), std::string{"Michael Mann"});
    same(*got.description.get<std::string>(Trait::original), std::string{"Heat"});

    using Ids = std::map<std::string, std::string>;

    const auto* ids = got.description.get<Ids>(Trait::ids);

    // Identyfikatory się łączą, a tam, gdzie NFO i źródło mówią co innego, zostaje NFO.
    same(ids->at("atrapa"), std::string{"949"});
    same(ids->at("imdb"), std::string{"tt9999999"});
    same(ids->at("tvdb"), std::string{"123"});

    same(inside(history.kept(entry, nfo)), before);
}

// NFO, do którego źródło nie ma nic do dodania, zostaje nietknięte i nie trafia do wpisu. NFO, którego
// nie da się przeczytać, też zostaje nietknięte — a pozycja staje. Bez szwu XML kroku nie ma czym
// wykonać.
TRIAL("Wykonanie: NFO bez zmian nietknięte, NFO nieczytelne i brak XML to odmowa") {
    const stdfs::path root = nooked("twa-l7-bez-zmian");

    Candidate thin = heat();

    thin.card.description = {};
    thin.card.description.set(Trait::original, Value{std::string{"Heat"}});
    thin.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"atrapa", "949"}}});

    const std::string full =
        "<movie><title>Heat</title><originaltitle>Heat</originaltitle><uniqueid type=\"atrapa\">949</uniqueid></movie>";

    put(root, "Heat (1995)/Heat (1995).mkv", "film");
    put(root, "Heat (1995)/Heat (1995).nfo", full);

    const Plan plan = only(chose(film(root), "Heat (1995)", thin), "Heat (1995)");

    const std::optional<Entry> entry = carried(chronicle(root), plan, {}, coded()).await();

    ought(!entry || (!wrote_in(entry->steps) && entry->missed.empty()));
    same(inside(root / pathed("Heat (1995)/Heat (1995).nfo")), full);

    // Sam brakujący identyfikator to już coś do dodania.
    const stdfs::path other = nooked("twa-l7-sam-identyfikator");

    const std::string lacking = "<movie><title>Heat</title><originaltitle>Heat</originaltitle></movie>";

    put(other, "Heat (1995)/Heat (1995).mkv", "film");
    put(other, "Heat (1995)/Heat (1995).nfo", lacking);

    const Entry filled = carried(chronicle(other), only(chose(film(other), "Heat (1995)", thin), "Heat (1995)"), {}, coded())
                             .await()
                             .value();

    ought(wrote_in(filled.steps).has_value());

    using Ids = std::map<std::string, std::string>;

    same(read_nfo(other / pathed("Heat (1995)/Heat (1995).nfo")).description.get<Ids>(Trait::ids)->at("atrapa"),
         std::string{"949"});

    const std::string partly = "<movie><title>Heat</title><originaltitle>Heat</originaltitle>"
                               "<uniqueid type=\"imdb\">tt0113277</uniqueid></movie>";

    put(other, "Heat (1995)/Heat (1995).nfo", partly);

    const Entry merged = carried(chronicle(other), only(chose(film(other), "Heat (1995)", thin), "Heat (1995)"), {}, coded())
                             .await()
                             .value();

    ought(wrote_in(merged.steps).has_value());

    const stdfs::path broken = nooked("twa-l7-nieczytelne");

    put(broken, "Heat (1995)/Heat (1995).mkv", "film");
    put(broken, "Heat (1995)/Heat (1995).nfo", "<movie><title>Heat");

    const Plan spoiled = only(chose(film(broken), "Heat (1995)"), "Heat (1995)");
    const Entry refused = carried(chronicle(broken), spoiled, {}, coded()).await().value();

    same(refused.missed.size(), std::size_t{1});
    same(refused.missed.front().why, Amiss::refused);
    same(inside(broken / pathed("Heat (1995)/Heat (1995).nfo")), std::string{"<movie><title>Heat"});

    const stdfs::path blind = nooked("twa-l7-bez-xml");

    put(blind, "heat.mkv", "film");

    const Entry unbound = carried(chronicle(blind), only(chose(film(blind), "heat.mkv"), "heat.mkv")).await().value();

    same(unbound.missed.size(), std::size_t{1});
    ought(!there(blind, "Heat (1995)/Heat (1995).nfo"));
    ought(there(blind, "Heat (1995)/Heat (1995).mkv"));
}

// --- Cofnięcie i ponowienie ----------------------------------------------------------------------

// NFO założone przez twa cofnięcie wkłada do kosza, a ponowienie wyjmuje. Dysk po cofnięciu jest taki
// jak przed porządkowaniem, po ponowieniu — jak po nim.
TRIAL("Cofnięcie: nowe NFO idzie do kosza, ponowienie je przywraca") {
    const stdfs::path root = nooked("twa-l7-cofnij-nowe");

    put(root, "heat.mkv", "film");

    History history = chronicle(root);

    const Entry entry = carried(history, only(chose(film(root), "heat.mkv"), "heat.mkv"), {}, coded()).await().value();
    const std::string written = inside(root / pathed("Heat (1995)/Heat (1995).nfo"));

    const Plan back = reversed(history, entry).await();

    ought(back.clashes.empty());

    const Entry undone = carried(history, back).await().value();

    ought(undone.missed.empty());
    ought(there(root, "heat.mkv"));
    ought(!there(root, "Heat (1995)"));

    const Plan again = reversed(history, undone).await();

    ought(again.clashes.empty());

    const Entry redone = carried(history, again).await().value();

    ought(redone.missed.empty());
    same(inside(root / pathed("Heat (1995)/Heat (1995).nfo")), written);
    ought(there(root, "Heat (1995)/Heat (1995).mkv"));
}

// Uzupełnione NFO cofnięcie przywraca do wersji sprzed porządkowania — z `kept/` — razem ze starą
// nazwą, a ponowienie wraca do uzupełnionego.
TRIAL("Cofnięcie: uzupełnione NFO wraca do poprzedniej wersji, ponowienie do uzupełnionej") {
    const stdfs::path root = nooked("twa-l7-cofnij-uzupelnione");

    const std::string before = "<movie><title>Heat</title></movie>";

    put(root, "heat/heat.mkv", "film");
    put(root, "heat/heat.nfo", before);

    History history = chronicle(root);

    const Entry entry = carried(history, only(chose(film(root), "heat"), "heat"), {}, coded()).await().value();
    const std::string filled = inside(root / pathed("Heat (1995)/Heat (1995).nfo"));

    ought(filled != before);

    const Plan back = reversed(history, entry).await();

    ought(back.clashes.empty());

    for (const Placement& one : back.placements) same(one.standing, Standing::certain);

    const Entry undone = carried(history, back).await().value();

    ought(undone.missed.empty());
    same(inside(root / pathed("heat/heat.nfo")), before);
    ought(there(root, "heat/heat.mkv"));

    const Plan again = reversed(history, undone).await();

    ought(again.clashes.empty());

    const Entry redone = carried(history, again).await().value();

    ought(redone.missed.empty());
    same(inside(root / pathed("Heat (1995)/Heat (1995).nfo")), filled);
}

// Plan cofnięcia pyta, co pod ścieżką zdąży się zmienić przed krokiem: miejsce, które wcześniejszy
// krok opróżnia, a późniejszy zapełnia na nowo, jest zajęte — przez to, co tam przyjedzie. Wpis:
// `zet` → `r`, `r` → `p`, `q` → `r`; cofnięcie wraca `q` z `r`, potem `p` do `r`, i dopiero wtedy
// pyta, czy w `r` stoi to, co ma wrócić do `zet`.
TRIAL("Cofnięcie: miejsce opróżnione i zapełnione przed krokiem jest zajęte") {
    const stdfs::path root = nooked("twa-l7-oproznione");

    put(root, "zet", "zet");
    put(root, "q", "q");

    History history = chronicle(root);

    Plan plan;

    plan.library = film(root);

    Placement one;

    one.from = "zet";
    one.to = "p";
    one.steps = {Moved{"zet", "r"}, Moved{"r", "p"}, Moved{"q", "r"}};
    one.standing = Standing::certain;

    plan.placements = {one};

    const Entry entry = carried(history, plan).await().value();

    same(inside(root / "p"), std::string{"zet"});
    same(inside(root / "r"), std::string{"q"});

    const Plan back = reversed(history, entry).await();

    ought(back.clashes.empty());
    same(back.placements.front().standing, Standing::certain);

    const Entry undone = carried(history, back).await().value();

    ought(undone.missed.empty());
    same(inside(root / "zet"), std::string{"zet"});
    same(inside(root / "q"), std::string{"q"});
    ought(!there(root, "p") && !there(root, "r"));
}

// Wersji w `kept/` nie ma (ktoś sprzątnął `.twa`) — nie ma do czego wracać: pozycja jest nieznana,
// a uzupełnione NFO zostaje.
TRIAL("Cofnięcie: bez wersji w kept uzupełnione NFO zostaje") {
    const stdfs::path root = nooked("twa-l7-cofnij-bez-kept");

    put(root, "Heat (1995)/Heat (1995).mkv", "film");
    put(root, "Heat (1995)/Heat (1995).nfo", "<movie><title>Heat</title></movie>");

    History history = chronicle(root);

    const Entry entry =
        carried(history, only(chose(film(root), "Heat (1995)"), "Heat (1995)"), {}, coded()).await().value();

    std::error_code why;

    stdfs::remove_all(root / ".twa" / "kept", why);

    const Plan back = reversed(history, entry).await();

    same(back.placements.size(), std::size_t{1});
    same(back.placements.front().standing, Standing::unknown);
}

// --- Opisy i plakaty przed wykonaniem ------------------------------------------------------------

// `readied` pyta o szczegóły tylko pozycje z krokiem NFO, a gdy źródło milczy, zostawia je bez
// szczegółów — wykonanie weźmie kartę kandydata. Pozycja bez NFO i bez plakatu nie pyta o nic.
TRIAL("Przed wykonaniem: szczegóły dla NFO, bez nich karta kandydata") {
    const stdfs::path root = nooked("twa-l7-szczegoly");

    put(root, "heat.mkv", "film");

    const auto source = std::make_shared<Furnished>();

    const Plan plan = only(chose(film(root), "heat.mkv"), "heat.mkv");
    const Plan ready = readied(plan, searched(source), images()).await();

    same(source->details.load(), 1);
    ought(ready.placements.front().described == detailed_card());
    ought(source->asked.empty());

    source->failing.store(true);

    const Plan bare = readied(plan, searched(source), images()).await();

    ought(!bare.placements.front().described);

    const Plan none = readied(only(chose(film(root, false), "heat.mkv"), "heat.mkv"), searched(source), images()).await();

    same(source->details.load(), 2);
    ought(!none.placements.front().described);
}

// Plakat na życzenie: pobrany, sprawdzony i położony w `.twa/incoming`, a krok przenosi go do
// katalogu filmu jako `poster` z rozszerzeniem z tego, czym bajty są. Po wykonaniu leży w bibliotece,
// `incoming` jest pusty, a cofnięcie wkłada plakat do kosza.
TRIAL("Przed wykonaniem: plakat do incoming, wykonanie do biblioteki, cofnięcie do kosza") {
    const stdfs::path root = nooked("twa-l7-plakat");

    put(root, "heat.mkv", "film");

    const auto source = std::make_shared<Furnished>();

    source->picture = picture();

    Plan plan = only(chose(film(root), "heat.mkv"), "heat.mkv");

    plan.placements.front().pictured = true;

    const Plan ready = readied(plan, searched(source), images()).await();
    const Placement& one = ready.placements.front();

    same(source->asked, std::vector<std::string>{"https://obrazy/heat.jpg"});
    ought(one.pictured);

    const auto* moved = std::get_if<Moved>(&one.steps.back());

    ought(moved != nullptr);
    same(slashed(moved->to), std::string{"Heat (1995)/poster.png"});
    same(slashed(moved->from).rfind(".twa/incoming/", 0), std::size_t{0});
    ought(inside(root / moved->from) == std::string(reinterpret_cast<const char*>(picture().data()), picture().size()));

    History history = chronicle(root);

    const Entry entry = carried(history, ready, {}, coded()).await().value();

    ought(entry.missed.empty());
    ought(there(root, "Heat (1995)/poster.png"));
    ought(stdfs::is_empty(root / ".twa" / "incoming"));

    const Entry undone = carried(history, reversed(history, entry).await()).await().value();

    ought(undone.missed.empty());
    ought(!there(root, "Heat (1995)"));
    ought(!there(root, ".twa/incoming/" + slashed(moved->from.filename())));
    ought(there(root, "heat.mkv"));
}

// Plakat, który już jest — w katalogu albo jako plik towarzyszący — nie idzie z sieci: pozycja traci
// `pictured`. Plakat, który nie przyszedł, nie jest JPEG-iem ani PNG-iem albo się nie dekoduje, nie
// dochodzi; pozycja zostaje z `pictured`, żeby okno mogło to powiedzieć, a `incoming` jest pusty.
TRIAL("Przed wykonaniem: plakat, który jest, nie idzie; zły plakat nie dochodzi") {
    const stdfs::path root = nooked("twa-l7-plakat-zly");

    put(root, "heat/heat.mkv", "film");
    put(root, "heat/poster.jpg", "jest");
    put(root, "rocky.mkv", "film");
    put(root, "rocky-poster.png", "jest");
    put(root, "solaris.mkv", "film");

    const auto source = std::make_shared<Furnished>();

    source->picture = picture();

    const auto tried = [&](const std::string& relative) {
        Plan plan = only(chose(film(root), relative), relative);

        plan.placements.front().pictured = true;

        return readied(plan, searched(source), images()).await().placements.front();
    };

    const Placement folder = tried("heat");

    ought(!folder.pictured);
    ought(!std::holds_alternative<Moved>(folder.steps.back()) ||
          !slashed(std::get<Moved>(folder.steps.back()).from).starts_with(".twa"));

    ought(!tried("rocky.mkv").pictured);
    ought(source->asked.empty());

    const auto refused = [&](std::optional<talcite::Bytes> bytes, talcite::Seam<talcite::ImageProvider> decoder) {
        source->picture = std::move(bytes);

        Plan plan = only(chose(film(root), "solaris.mkv"), "solaris.mkv");

        plan.placements.front().pictured = true;

        const Placement one = readied(plan, searched(source), std::move(decoder)).await().placements.front();

        return one.pictured && std::holds_alternative<Wrote>(one.steps.back());
    };

    ought(refused(std::nullopt, images()));
    ought(refused(talcite::bytes("<html>to nie obraz</html>"), images()));
    ought(refused(raw({0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10}), images()));
    ought(refused(raw({0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00}), images()));
    ought(refused(picture(), {}));

    talcite::Bytes huge = picture();

    huge.resize((16u << 20) + 1);

    ought(refused(huge, images()));

    // Dobry plakat dochodzi — i tylko on zostaje w `incoming`, czekając na wykonanie.
    ought(!refused(picture(), images()));

    std::error_code why;

    std::size_t left = 0;

    for (const auto& one : stdfs::directory_iterator{root / ".twa" / "incoming", why}) {
        (void)one;
        ++left;
    }

    same(left, std::size_t{1});
}

// Czego `readied` nie rusza: pozycji niepewnej (wykonanie i tak jej nie weźmie), pozycji, która
// szczegóły już ma, i plakatu kandydata, który plakatu nie ma — takie pozycje nie wchodzą nawet do
// licznika. Plakat idzie od źródła, którego identyfikator nosi kandydat.
TRIAL("Przed wykonaniem: pewne, bez szczegółów, z plakatem — i od źródła kandydata") {
    const stdfs::path root = nooked("twa-l7-czego-nie");

    put(root, "heat.mkv", "film");

    const auto source = std::make_shared<Furnished>();
    const auto tally = std::make_shared<Tally>();

    Plan doubtful = only(chose(film(root), "heat.mkv"), "heat.mkv");

    doubtful.placements.front().standing = Standing::doubtful;

    (void)readied(doubtful, searched(source), images(), tally).await();

    same(source->details.load(), 0);
    same(tally->whole.load(), std::size_t{0});

    Plan described = only(chose(film(root), "heat.mkv"), "heat.mkv");

    described.placements.front().described = heat().card;
    described.placements.front().pictured = true;

    Candidate bare = heat();

    bare.poster.clear();

    Plan unposted = only(chose(film(root), "heat.mkv", bare), "heat.mkv");

    unposted.placements.front().described = heat().card;
    unposted.placements.front().pictured = true;

    (void)readied(unposted, searched(source), images(), tally).await();

    same(tally->whole.load(), std::size_t{0});
    ought(source->asked.empty());

    source->picture = picture();

    const Plan ready = readied(described, searched(source), images(), tally).await();

    same(source->details.load(), 0);
    ought(ready.placements.front().described == heat().card);
    same(source->asked.size(), std::size_t{1});

    // Dwa źródła: plakat daje to, którego identyfikator kandydat nosi, choć stoi drugie.
    const auto other = std::make_shared<Furnished>("inne");

    other->picture = picture();

    Search both = searched(other);

    both.sources.push_back(talcite::Seam<Source>{source});

    (void)readied(described, both, images()).await();

    ought(other->asked.empty());
    same(source->asked.size(), std::size_t{2});
}

// Plakatem nie jest katalog o nazwie plakatu ani plik z trzonem „poster", który obrazem nie jest.
TRIAL("Przed wykonaniem: katalog poster.jpg i poster.txt to nie plakat") {
    const stdfs::path root = nooked("twa-l7-nie-plakat");

    put(root, "heat/heat.mkv", "film");
    put(root, "heat/poster.txt", "notatka");

    std::error_code why;

    stdfs::create_directories(root / "heat" / "poster.jpg", why);

    const auto source = std::make_shared<Furnished>();

    source->picture = picture();

    Plan plan = only(chose(film(root), "heat"), "heat");

    plan.placements.front().pictured = true;

    const Plan ready = readied(plan, searched(source), images()).await();

    same(source->asked.size(), std::size_t{1});
    ought(std::holds_alternative<Moved>(ready.placements.front().steps.back()));
}

// Przerwanie przed startem nie pyta o nic; pozycje idą dalej bez szczegółów. Resztki w `incoming`
// starsze niż doba schodzą przy następnym przygotowaniu, świeże zostają.
TRIAL("Przed wykonaniem: przerwanie nie pyta, stare resztki w incoming schodzą") {
    const stdfs::path root = nooked("twa-l7-przerwane");

    put(root, "heat.mkv", "film");

    const stdfs::path stale = put(root, ".twa/incoming/stary.jpg", "stary");
    const stdfs::path fresh = put(root, ".twa/incoming/swiezy.jpg", "świeży");

    stdfs::last_write_time(stale, stdfs::file_time_type::clock::now() - std::chrono::hours{25});

    const auto source = std::make_shared<Furnished>();
    const auto tally = std::make_shared<Tally>();

    tally->halted.store(true);

    const Plan plan = only(chose(film(root), "heat.mkv"), "heat.mkv");
    const Plan ready = readied(plan, searched(source), images(), tally).await();

    same(source->details.load(), 0);
    ought(!ready.placements.front().described);
    same(tally->whole.load(), std::size_t{1});
    same(tally->done.load(), std::size_t{0});

    ought(!stdfs::exists(stale));
    ought(stdfs::exists(fresh));

    const auto counted = std::make_shared<Tally>();

    (void)readied(plan, searched(source), images(), counted).await();

    same(counted->done.load(), std::size_t{1});
}

// --- Biblioteka ----------------------------------------------------------------------------------

// `described` jedzie w `library.json`; opis sprzed L7 go nie ma i pisze NFO, jak każda nowa biblioteka.
TRIAL("Biblioteka: described w library.json, bez niego włączone") {
    const stdfs::path root = nooked("twa-l7-biblioteka");

    founded(film(root, false), twa::codecs::json()).await();

    ought(!found(root, twa::codecs::json()).await()->described);

    founded(film(root), twa::codecs::json()).await();

    ought(found(root, twa::codecs::json()).await()->described);

    put(root, ".twa/library.json", R"({"version": 1, "realm": "film", "layout": "jellyfin", "forgotten": false})");

    ought(found(root, twa::codecs::json()).await()->described);

    put(root, ".twa/library.json", R"({"version": 1, "realm": "film", "layout": "jellyfin", "described": "nie"})");

    ought(found(root, twa::codecs::json()).await()->described);
}

namespace {

talcite::ui::Tick* ticked(talcite::ui::Node& under) {
    if (auto* one = dynamic_cast<talcite::ui::Tick*>(&under)) return one;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Tick* found = ticked(*under.children()[at])) return found;

    return nullptr;
}

}

// Okno biblioteki ma pole „Write NFO from source descriptions": nowa biblioteka zaczyna z nim
// zaznaczonym, istniejąca — z tym, co ma w opisie; wartość okna niesie je dalej.
TRIAL("Biblioteka: okno pokazuje i oddaje described") {
    const stdfs::path root = nooked("twa-l7-okno-biblioteki");

    twa::ui::LibraryDialog fresh{root, Inspection{}, std::nullopt};

    talcite::ui::Tick* one = ticked(fresh);

    ought(one != nullptr);
    same(one->text(), std::string{"Write NFO from source descriptions"});
    ought(one->ticked());
    ought(fresh.value().described);

    twa::ui::LibraryDialog known{root, Inspection{}, film(root, false)};

    talcite::ui::Tick* other = ticked(known);

    ought(!other->ticked());
    ought(!known.value().described);

    other->pick();

    ought(known.value().described);
}
