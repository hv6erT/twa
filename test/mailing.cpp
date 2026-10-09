#include "twa/mailbox.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/plan.hpp"
#include "twa/settings.hpp"

#include "proving.hpp"
#include "stage.hpp"

// **Foldery zsynchronizowane — skrzynki, rdzeń** (S2a). Porównanie trzech stanów (każda strona
// dziś wobec księgi) liczy się bez dysku; plany, księga i wrzutka — na prawdziwych katalogach.

namespace {

namespace stdfs = std::filesystem;

using namespace twa::mail;

using Seconds = std::chrono::sys_seconds;

Seconds at(long long seconds) { return Seconds{std::chrono::seconds{seconds}}; }

Found found(std::uintmax_t size, long long seconds, bool runnable = false) { return Found{Stamp{size, at(seconds)}, runnable}; }

Stamp stamp(std::uintmax_t size, long long seconds) { return Stamp{size, at(seconds)}; }

Mailbox box(Kind kind, stdfs::path here = "/tu", stdfs::path there = "/tam") {
    return Mailbox{"probna", std::move(here), std::move(there), kind, Mode::asking, {}, false};
}

const Difference* difference(const Survey& one, const stdfs::path& where) {
    for (const Difference& each : one.differences)
        if (each.at == where) return &each;

    return nullptr;
}

void written(const stdfs::path& where, const std::string& what) {
    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << what;
}

std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

Post post(const stdfs::path& folder, std::vector<twa::shelf::Library> shelves = {}) {
    return Post{folder / "skrzynki", std::move(shelves), twa::codecs::json()};
}

bool has(const std::vector<Choice>& these, const stdfs::path& where) {
    return std::any_of(these.begin(), these.end(), [&where](const Choice& one) { return one.at == where; });
}

}

// --- Porównanie ----------------------------------------------------------------------------------

TRIAL("Skrzynka: nadawcza widzi nowe, zmienione i usunięte po swojej stronie") {
    const Ledger base{"/tu", "/tam",
                      {Record{"zmieniony.mkv", stamp(10, 100), stamp(10, 100)},
                       Record{"usuniety.mkv", stamp(5, 100), stamp(5, 100)},
                       Record{"spokojny.mkv", stamp(7, 100), stamp(7, 100)},
                       // Był tylko tu, nigdy nie przeszedł, a teraz go nie ma — nie ma czego usuwać.
                       Record{"zniknal.mkv", stamp(4, 100), std::nullopt}}};

    const Survey made = compared(box(Kind::sending), base,
                                 {{"nowy.mkv", found(3, 200)}, {"zmieniony.mkv", found(11, 300)}, {"spokojny.mkv", found(7, 100)}},
                                 {{"zmieniony.mkv", found(10, 100)}, {"usuniety.mkv", found(5, 100)}, {"spokojny.mkv", found(7, 100)}});

    same(made.differences.size(), std::size_t{3});

    const Difference* fresh = difference(made, "nowy.mkv");
    const Difference* altered = difference(made, "zmieniony.mkv");
    const Difference* removed = difference(made, "usuniety.mkv");

    ought(fresh != nullptr && fresh->change == Change::fresh && fresh->from == Side::here);
    ought(altered != nullptr && altered->change == Change::altered && altered->from == Side::here);
    ought(removed != nullptr && removed->change == Change::removed && removed->from == Side::here);
}

// Zmiana po stronie, z której skrzynka nie niesie, nie jest zmianą do wrzutki — nadawcza nie bierze
// niczego z drugiego końca, odbiorcza niczego nie wysyła.
TRIAL("Skrzynka: zmiana po drugiej stronie nie płynie wbrew rodzajowi") {
    const Ledger base{"/tu", "/tam", {Record{"film.mkv", stamp(10, 100), stamp(10, 100)}}};

    const Listing here{{"film.mkv", found(10, 100)}};
    const Listing there{{"film.mkv", found(12, 300)}, {"obcy.mkv", found(1, 1)}};

    ought(compared(box(Kind::sending), base, here, there).differences.empty());

    const Survey receiving = compared(box(Kind::receiving), base, here, there);

    same(receiving.differences.size(), std::size_t{2});
    ought(difference(receiving, "film.mkv")->from == Side::there);
    ought(difference(receiving, "obcy.mkv")->change == Change::fresh);

    const Survey both = compared(box(Kind::both), base, Listing{{"film.mkv", found(10, 100)}, {"nasz.mkv", found(2, 2)}}, there);

    same(both.differences.size(), std::size_t{3});
    ought(difference(both, "nasz.mkv")->from == Side::here);
    ought(difference(both, "obcy.mkv")->from == Side::there);
}

// Obie strony zmienione różnie — konflikt, w każdym rodzaju: nadpisanie zabrałoby czyjąś zmianę.
// Obie tak samo — nic. Obie usunięte — nic.
TRIAL("Skrzynka: zmiana po obu stronach to konflikt, zbieżna — nic") {
    const Ledger base{"/tu", "/tam",
                      {Record{"a.mkv", stamp(1, 100), stamp(1, 100)}, Record{"b.mkv", stamp(1, 100), stamp(1, 100)},
                       Record{"c.mkv", stamp(1, 100), stamp(1, 100)}}};

    const Survey made = compared(box(Kind::sending), base, {{"a.mkv", found(2, 200)}, {"b.mkv", found(3, 300)}},
                                 {{"a.mkv", found(5, 500)}, {"b.mkv", found(3, 300)}});

    same(made.differences.size(), std::size_t{1});

    const Difference* clash = difference(made, "a.mkv");

    ought(clash != nullptr && clash->change == Change::clash);
    ought(clash->here == std::optional<Stamp>{stamp(2, 200)} && clash->there == std::optional<Stamp>{stamp(5, 500)});
}

// Bez księgi (pierwszy raz albo zgubiona): to, co jest po jednej stronie, jest nowe; ten sam plik
// po obu stronach — nic; różny — konflikt. Nic nie wygląda na usunięte.
TRIAL("Skrzynka: bez księgi nic nie jest usuwane, różny plik po obu stronach to konflikt") {
    const Survey made = compared(box(Kind::both), Ledger{"/tu", "/tam", {}},
                                 {{"tylko-tu.mkv", found(1, 1)}, {"ten-sam.mkv", found(4, 100)}, {"rozny.mkv", found(4, 100)}},
                                 {{"tylko-tam.mkv", found(1, 1)}, {"ten-sam.mkv", found(4, 101)}, {"rozny.mkv", found(9, 100)}});

    same(made.differences.size(), std::size_t{3});
    ought(difference(made, "tylko-tu.mkv")->change == Change::fresh);
    ought(difference(made, "tylko-tam.mkv")->change == Change::fresh);
    ought(difference(made, "rozny.mkv")->change == Change::clash);
    ought(difference(made, "ten-sam.mkv") == nullptr);
}

// Czas z tolerancją nośnika: dwie sekundy (FAT) i godzina zmiany czasu (FAT32) to ten sam plik.
TRIAL("Skrzynka: ziarno FAT i przesunięcie o godzinę to nie zmiana") {
    const Ledger base{"/tu", "/tam", {Record{"film.mkv", stamp(10, 1000), stamp(10, 1000)}}};

    ought(compared(box(Kind::both), base, {{"film.mkv", found(10, 1002)}}, {{"film.mkv", found(10, 1000 + 3600)}})
              .differences.empty());
    same(compared(box(Kind::both), base, {{"film.mkv", found(10, 1003)}}, {{"film.mkv", found(10, 1000)}}).differences.size(),
         std::size_t{1});
}

// Do wyboru bez pytania idą tylko nowe i zmienione bez plików, które się uruchamiają; usunięcie,
// konflikt i plik wykonywalny czekają na człowieka.
TRIAL("Skrzynka: bez pytania tylko bezpieczne zmiany") {
    const Ledger base{"/tu", "/tam",
                      {Record{"stary.mkv", stamp(1, 1), stamp(1, 1)}, Record{"spor.mkv", stamp(1, 1), stamp(1, 1)}}};

    const Survey made = compared(box(Kind::both), base,
                                 {{"nowy.mkv", found(1, 1)}, {"setup.exe", found(1, 1, true)}, {"spor.mkv", found(2, 2)}},
                                 {{"stary.mkv", found(1, 1)}, {"spor.mkv", found(3, 3)}});

    const std::vector<Choice> safe = unasked(made);

    same(safe.size(), std::size_t{1});
    ought(has(safe, "nowy.mkv"));
    ought(difference(made, "setup.exe")->risky);
    ought(offered(made) == safe);
}

TRIAL("Skrzynka: plik, który się uruchamia, po prawdziwym rozszerzeniu i bicie wykonania") {
    for (const char* one : {"setup.exe", "SETUP.EXE", "a.BaT", "skrypt.ps1", "x.sh", "skrot.lnk", "app.AppImage", "lib.dll"})
        ought(risky(one, false));

    for (const char* one : {"film.mkv", "napisy.srt", "plakat.jpg", "exe", "film.exe.mkv"}) ought(!risky(one, false));

    ought(risky("film.mkv", true));

    // Znak odwracający kierunek pisma zmienia obraz nazwy, nie jej rozszerzenie: „film", U+202E,
    // „4pm.exe" to na ekranie „…exe.mp4", a w bajtach — plik .exe.
    ought(risky(talcite::fs::from_string("film\xE2\x80\xAE" "4pm.exe"), false));

    // Ryzyko pliku liczy się po stronie, z której płynie: w odbiorczej — po drugim końcu.
    const Survey incoming = compared(box(Kind::receiving), {}, {{"film.mkv", found(2, 2, true)}},
                                     {{"program", found(1, 1, true)}, {"film.mkv", found(3, 3, false)}});

    const Difference* runnable = difference(incoming, "program");

    ought(runnable != nullptr && runnable->risky && runnable->from == Side::there);
}

// Pozycje do planu wrzucenia: to, co leży wprost w skrzynce i w czym coś czeka — film z napisami
// to jedna pozycja.
TRIAL("Skrzynka: pozycje do biblioteki to katalogi i pliki wprost w skrzynce") {
    const Survey made = compared(box(Kind::sending), Ledger{"/tu", "/tam", {}},
                                 {{stdfs::path{"Heat (1995)"} / "Heat.mkv", found(1, 1)},
                                  {stdfs::path{"Heat (1995)"} / "Heat.srt", found(1, 1)},
                                  {"solaris.mkv", found(1, 1)}},
                                 {});

    const std::vector<stdfs::path> made_items = items(made);

    same(made_items.size(), std::size_t{2});
    ought(std::find(made_items.begin(), made_items.end(), stdfs::path{"/tu"} / "Heat (1995)") != made_items.end());
    ought(std::find(made_items.begin(), made_items.end(), stdfs::path{"/tu"} / "solaris.mkv") != made_items.end());
}

// --- Plan wrzutki --------------------------------------------------------------------------------

// Nowy plik: katalogi po drodze, potem przyniesienie. Zmieniony: stara wersja do kosza, potem
// przyniesienie. Usunięty: sam kosz. Wybór spoza różnic i wbrew rodzajowi nic nie robi.
TRIAL("Skrzynka: plan wrzutki — katalogi, kosz i przyniesienie") {
    const Ledger base{"/tu", "/tam",
                      {Record{"zmieniony.mkv", stamp(1, 1), stamp(1, 1)}, Record{"usuniety.mkv", stamp(1, 1), stamp(1, 1)}}};

    const Survey made = compared(box(Kind::sending), base,
                                 {{stdfs::path{"a"} / "b" / "nowy.mkv", found(1, 1)}, {"zmieniony.mkv", found(2, 2)}},
                                 {{"zmieniony.mkv", found(1, 1)}, {"usuniety.mkv", found(1, 1)}});

    const std::vector<Choice> chosen{Choice{stdfs::path{"a"} / "b" / "nowy.mkv", Side::here},
                                     Choice{"zmieniony.mkv", Side::here}, Choice{"usuniety.mkv", Side::here},
                                     Choice{"nie-ma.mkv", Side::here}, Choice{"zmieniony.mkv", Side::there}};

    const std::vector<twa::shelf::Plan> plans = planned(made, chosen, {});

    same(plans.size(), std::size_t{1});

    if (plans.size() != 1) return;

    const twa::shelf::Plan& plan = plans.front();

    same(plan.library.root, stdfs::path{"/tam"});
    ought(plan.cause == twa::shelf::Cause::sync);
    same(plan.placements.size(), std::size_t{3});

    using twa::shelf::Brought;
    using twa::shelf::Made;
    using twa::shelf::Trashed;

    const std::vector<twa::shelf::Step> fresh{Made{"a"}, Made{stdfs::path{"a"} / "b"},
                                              Brought{stdfs::path{"/tu"} / "a" / "b" / "nowy.mkv",
                                                      stdfs::path{"a"} / "b" / "nowy.mkv", false}};

    ought(plan.placements[0].steps == fresh);
    ought(plan.placements[1].steps ==
          (std::vector<twa::shelf::Step>{Trashed{"zmieniony.mkv"}, Brought{stdfs::path{"/tu"} / "zmieniony.mkv", "zmieniony.mkv", false}}));
    ought(plan.placements[2].steps == (std::vector<twa::shelf::Step>{Trashed{"usuniety.mkv"}}));

    for (const twa::shelf::Placement& one : plan.placements) ought(one.standing == twa::shelf::Standing::certain);

    // Dwa nowe pliki w jednym nowym katalogu: katalog powstaje raz, przy pierwszym.
    const Survey pair = compared(box(Kind::sending), {},
                                 {{stdfs::path{"a"} / "jeden.mkv", found(1, 1)}, {stdfs::path{"a"} / "dwa.mkv", found(2, 2)}}, {});
    const std::vector<twa::shelf::Plan> paired =
        planned(pair, std::vector<Choice>{Choice{stdfs::path{"a"} / "jeden.mkv", Side::here}, Choice{stdfs::path{"a"} / "dwa.mkv", Side::here}}, {});

    ought(paired.size() == 1 && paired.front().placements.size() == 2);

    if (paired.size() == 1 && paired.front().placements.size() == 2) {
        ought(paired.front().placements[0].steps.front() == twa::shelf::Step{Made{"a"}});
        ought(std::holds_alternative<Brought>(paired.front().placements[1].steps.front()));
    }

    // W dwustronnej nowy plik płynie tylko ze strony, na której powstał — wybór z drugiej nic nie robi.
    const Survey fresh_here = compared(box(Kind::both), {}, {{"nowy.mkv", found(1, 1)}}, {});

    ought(planned(fresh_here, std::vector<Choice>{Choice{"nowy.mkv", Side::there}}, {}).empty());
}

// Konflikt rozstrzyga człowiek stroną: wersja z drugiego końca płynie do skrzynki, a plan i jego
// historia należą do skrzynki. Cel w bibliotece — historia biblioteki i ścieżki od jej korzenia.
TRIAL("Skrzynka: konflikt płynie w stronę wybraną, a cel w bibliotece bierze jej historię") {
    const Ledger base{"/tu", "/tam", {Record{"spor.mkv", stamp(1, 1), stamp(1, 1)}}};

    const Survey made = compared(box(Kind::both, "/tu", stdfs::path{"/nas"} / "filmy" / "nowe"), Ledger{"/tu", "/nas/filmy/nowe", base.records},
                                 {{"spor.mkv", found(2, 2)}}, {{"spor.mkv", found(3, 3)}});

    const std::vector<twa::shelf::Library> shelves{twa::shelf::Library{stdfs::path{"/nas"} / "filmy"}};

    const std::vector<twa::shelf::Plan> into_here = planned(made, std::vector<Choice>{Choice{"spor.mkv", Side::there}}, shelves);

    same(into_here.size(), std::size_t{1});
    ought(!into_here.empty() && into_here.front().library.root == stdfs::path{"/tu"});

    const std::vector<twa::shelf::Plan> into_there = planned(made, std::vector<Choice>{Choice{"spor.mkv", Side::here}}, shelves);

    same(into_there.size(), std::size_t{1});

    if (into_there.empty()) return;

    same(into_there.front().library.root, stdfs::path{"/nas"} / "filmy");
    ought(into_there.front().placements.front().steps.back() ==
          twa::shelf::Step{twa::shelf::Brought{stdfs::path{"/tu"} / "spor.mkv", stdfs::path{"nowe"} / "spor.mkv", false}});
}

// Konflikt w skrzynce nadawczej: wolno nadpisać tylko drugi koniec — wybór „z tamtej strony"
// nie nadpisuje źródła. Dwa wybory tej samej ścieżki: liczy się pierwszy, w planie i w księdze.
TRIAL("Skrzynka: konflikt w jednostronnej płynie tylko z jej źródła, a ścieżka ma jeden wybór") {
    const Ledger base{"/tu", "/tam", {Record{"spor.mkv", stamp(1, 1), stamp(1, 1)}}};

    const Survey made = compared(box(Kind::sending), base, {{"spor.mkv", found(2, 2)}}, {{"spor.mkv", found(3, 3)}});

    same(made.differences.size(), std::size_t{1});
    ought(!made.differences.empty() && made.differences.front().change == Change::clash);

    ought(planned(made, std::vector<Choice>{Choice{"spor.mkv", Side::there}}, {}).empty());

    const Ledger kept = advanced(made, std::vector<Choice>{Choice{"spor.mkv", Side::there}},
                                 {{"spor.mkv", found(3, 3)}}, {{"spor.mkv", found(3, 3)}});

    same(kept.records.size(), std::size_t{1});
    ought(!kept.records.empty() && kept.records.front().here == stamp(1, 1));

    const Survey both = compared(box(Kind::both), base, {{"spor.mkv", found(2, 2)}}, {{"spor.mkv", found(3, 3)}});
    const std::vector<twa::shelf::Plan> plans =
        planned(both, std::vector<Choice>{Choice{"spor.mkv", Side::there}, Choice{"spor.mkv", Side::here}}, {});

    same(plans.size(), std::size_t{1});
    ought(!plans.empty() && plans.front().library.root == stdfs::path{"/tu"});

    const Ledger first = advanced(both, std::vector<Choice>{Choice{"spor.mkv", Side::there}, Choice{"spor.mkv", Side::here}},
                                  {{"spor.mkv", found(3, 3)}}, {{"spor.mkv", found(3, 3)}});

    same(first.records.size(), std::size_t{1});
    ought(!first.records.empty() && first.records.front().here == stamp(3, 3));
}

// --- Księga --------------------------------------------------------------------------------------

// Po wrzutce: zmiana, która przeszła — dzisiejsza; niewybrana albo nieudana — dawna, żeby czekała
// dalej; bez zmian — dzisiejsza.
TRIAL("Skrzynka: księga po wrzutce trzyma niewybrane i nieudane") {
    const Ledger base{"/tu", "/tam", {Record{"czeka.mkv", stamp(1, 1), stamp(1, 1)}}};

    const Survey made = compared(box(Kind::sending), base,
                                 {{"poszedl.mkv", found(5, 5)}, {"czeka.mkv", found(2, 2)}, {"nie-wyszlo.mkv", found(3, 3)},
                                  {"urwany.mkv", found(9, 9)}},
                                 {});

    const std::vector<Choice> chosen{Choice{"poszedl.mkv", Side::here}, Choice{"nie-wyszlo.mkv", Side::here},
                                     Choice{"urwany.mkv", Side::here}};

    // Kopia o innym rozmiarze niż źródło — urwana — nie przeszła.
    const Ledger after = advanced(made, chosen,
                                  {{"poszedl.mkv", found(5, 5)}, {"czeka.mkv", found(2, 2)}, {"nie-wyszlo.mkv", found(3, 3)},
                                   {"urwany.mkv", found(9, 9)}},
                                  {{"poszedl.mkv", found(5, 6)}, {"urwany.mkv", found(4, 9)}});

    const auto record = [&after](const stdfs::path& where) -> std::optional<Record> {
        for (const Record& one : after.records)
            if (one.at == where) return one;

        return std::nullopt;
    };

    ought(record("poszedl.mkv") == std::optional<Record>{Record{"poszedl.mkv", stamp(5, 5), stamp(5, 6)}});
    ought(record("czeka.mkv") == std::optional<Record>{Record{"czeka.mkv", stamp(1, 1), stamp(1, 1)}});
    ought(!record("nie-wyszlo.mkv").has_value());
    ought(!record("urwany.mkv").has_value());

    // Druga ankieta po tej księdze widzi dalej to, co czekało, a tego, co przeszło — już nie.
    const Survey again = compared(box(Kind::sending), after,
                                  {{"poszedl.mkv", found(5, 5)}, {"czeka.mkv", found(2, 2)}, {"nie-wyszlo.mkv", found(3, 3)}},
                                  {{"poszedl.mkv", found(5, 6)}});

    same(again.differences.size(), std::size_t{2});
    ought(difference(again, "poszedl.mkv") == nullptr);

    // Usunięcie przeszło, gdy drugiej strony już nie ma — wpis schodzi z księgi. Przeniesienie, gdy
    // plik jest tylko u celu — w księdze jest sam cel.
    const Ledger gone{"/tu", "/tam", {Record{"stary.mkv", stamp(1, 1), stamp(1, 1)}}};
    const Survey removal = compared(box(Kind::sending), gone, {}, {{"stary.mkv", found(1, 1)}});

    ought(advanced(removal, std::vector<Choice>{Choice{"stary.mkv", Side::here}}, {}, {}).records.empty());

    Mailbox moving = box(Kind::sending);

    moving.moving = true;

    const Survey moved = compared(moving, {}, {{"film.mkv", found(4, 4)}}, {});
    const Ledger carried = advanced(moved, std::vector<Choice>{Choice{"film.mkv", Side::here}}, {}, {{"film.mkv", found(4, 4)}});

    same(carried.records.size(), std::size_t{1});
    ought(!carried.records.empty() && !carried.records.front().here && carried.records.front().there == stamp(4, 4));
}

// Księga po wrzuceniu do biblioteki: przyniesione pliki znane z kroków wpisu, reszta czeka dalej.
TRIAL("Skrzynka: do biblioteki księga zna to, co przyniósł wpis") {
    const Survey made =
        compared(box(Kind::sending), Ledger{"/tu", "/tam", {}}, {{"heat.mkv", found(1, 1)}, {"solaris.mkv", found(2, 2)}}, {});

    twa::shelf::Entry entry;

    entry.steps = {twa::shelf::Brought{stdfs::path{"/tu"} / "heat.mkv", stdfs::path{"Heat (1995)"} / "Heat (1995).mkv", false}};

    const Ledger after = received(made, entry);

    same(after.records.size(), std::size_t{1});
    ought(!after.records.empty() && after.records.front() == Record{"heat.mkv", stamp(1, 1), std::nullopt});

    const Survey again = compared(box(Kind::sending), after, {{"heat.mkv", found(1, 1)}, {"solaris.mkv", found(2, 2)}}, {});

    same(again.differences.size(), std::size_t{1});
    ought(difference(again, "solaris.mkv") != nullptr);
}

TRIAL("Skrzynka: księga na dysk i z powrotem, także z nazwą spoza UTF-8") {
    const stdfs::path root = nooked("twa-skrzynka-ksiega");
    const Mailbox one = box(Kind::both, root / "tu", root / "tam");

#ifdef _WIN32
    const stdfs::path odd = "film.mkv";
#else
    const stdfs::path odd = stdfs::path{std::string{"Am\xE9lie.mkv"}};
#endif

    const Ledger written_one{one.here, one.there,
                             {Record{stdfs::path{"a"} / odd, stamp(1, 100), std::nullopt},
                              Record{"b.mkv", std::nullopt, stamp(2, 200)}}};

    const Post office = post(root);

    kept(office, one, written_one).await();

    ought(recalled(office, one).await() == written_one);

    // Inne końce (skrzynkę przestawiono) i zepsuty plik to księga pusta — porównanie od zera.
    Mailbox moved = one;

    moved.there = root / "gdzie-indziej";

    ought(recalled(office, moved).await().records.empty());

    // Znacznik spoza kształtu — ujemny rozmiar, trzy liczby zamiast dwóch — nie jest znacznikiem;
    // wpis bez żadnego wypada, a reszta zostaje.
    const auto quoted = [](const stdfs::path& where) {
        std::string made;

        for (const char each : talcite::fs::stored(where)) {
            if (each == '\\' || each == '"') made += '\\';

            made += each;
        }

        return "\"" + made + "\"";
    };

    written(office.folder / (one.name + ".json"),
            "{\"version\": 1, \"here\": " + quoted(one.here) + ", \"there\": " + quoted(one.there) +
                ", \"records\": [{\"at\": \"c.mkv\", \"here\": [-1, 5]}, {\"at\": \"d.mkv\", \"here\": [1, 5, 7]},"
                " {\"at\": \"\", \"here\": [1, 5]}, {\"at\": \"e.mkv\", \"here\": [1, 5], \"there\": [2, 6, 0]}]}");

    const Ledger shaped = recalled(office, one).await();

    same(shaped.records.size(), std::size_t{1});
    ought(!shaped.records.empty() && shaped.records.front().at == stdfs::path{"e.mkv"} &&
          shaped.records.front().here == stamp(1, 5) && !shaped.records.front().there);

    // Inna wersja księgi — od zera, choć końce się zgadzają.
    written(office.folder / (one.name + ".json"),
            "{\"version\": 2, \"here\": " + quoted(one.here) + ", \"there\": " + quoted(one.there) +
                ", \"records\": [{\"at\": \"e.mkv\", \"here\": [1, 5]}]}");

    ought(recalled(office, one).await().records.empty());

    written(office.folder / (one.name + ".json"), "{ zepsute");

    ought(recalled(office, one).await().records.empty());

    forgotten(office, one).await();

    ought(!stdfs::exists(office.folder / (one.name + ".json")));
}

// Spis końca: zwykłe pliki w głąb, bez `.twa`, bez kopii w toku, tylko rodzaje, które skrzynka niesie.
TRIAL("Skrzynka: spis końca pomija .twa, kopię w toku i obce rodzaje") {
    const stdfs::path root = nooked("twa-skrzynka-spis");

    written(root / "Heat (1995)" / "Heat.mkv", "wideo");
    written(root / "Heat (1995)" / "Heat.srt", "napisy");
    written(root / "notatka.txt", "x");
    written(root / ".twa" / "history" / "00000001.json", "{}");
    written(root / ".Heat.mkv.a1B2c3.part", "w toku");
    // Podobne, ale nie kopie w toku: bez kropki na początku i z kropką nie tam, gdzie stawia ją talcite.
    written(root / "xHeat.mkv.a1B2c3.part", "plik");
    written(root / ".Heat.mkv.a1B2c3x.part", "plik");

    const Listing all = listed(root, {}).await();

    same(all.size(), std::size_t{5});
    ought(all.count("xHeat.mkv.a1B2c3.part") == 1);
    ought(all.count(".Heat.mkv.a1B2c3x.part") == 1);
    ought(all.count(stdfs::path{"Heat (1995)"} / "Heat.mkv") == 1);
    same(all.at(stdfs::path{"Heat (1995)"} / "Heat.mkv").stamp.size, std::uintmax_t{5});

    const Listing films = listed(root, {twa::shelf::Media::video, twa::shelf::Media::subtitle}).await();

    same(films.size(), std::size_t{2});
    ought(films.count("notatka.txt") == 0);
}

// --- Ustawienia ----------------------------------------------------------------------------------

TRIAL("Skrzynka: ustawienia w obie strony, zepsuty wpis wypada") {
    const stdfs::path root = nooked("twa-skrzynka-ustawienia");

    twa::Settings settings{root / "settings.json"};

    ought(mailboxes(settings).empty());

    Mailbox one = fresh(root / "tu", root / "tam", Kind::sending);

    same(one.name.size(), std::size_t{16});
    ought(fresh(root / "tu", root / "tam", Kind::sending).name != one.name);

    one.mode = Mode::own;
    one.media = {twa::shelf::Media::video, twa::shelf::Media::subtitle};
    one.moving = true;

    Mailbox two = fresh(root / "a", root / "b", Kind::both);

    two.moving = true;

    set_mailboxes(settings, {one, two});

    const std::vector<Mailbox> back = mailboxes(settings);

    same(back.size(), std::size_t{2});
    ought(!back.empty() && back.front() == one);
    ought(back.size() == 2 && !back[1].moving);

    // Wpis bez końca albo z nieznanym słowem nie jest skrzynką.
    settings.set("mailboxes", std::vector<std::map<std::string, std::string>>{
                                  {{"name", "x"}, {"here", "/a"}, {"there", ""}, {"kind", "sending"}, {"mode", "ask"}},
                                  {{"name", "y"}, {"here", "/a"}, {"there", "/b"}, {"kind", "wszedzie"}, {"mode", "ask"}},
                                  {{"name", ""}, {"here", "/a"}, {"there", "/b"}, {"kind", "sending"}, {"mode", "ask"}},
                                  {{"name", "z"}, {"here", "/a"}, {"there", "/b"}, {"kind", "both"}, {"mode", "ask"}, {"media", "video,bzdura"},
                                   {"moving", "true"}}});

    const std::vector<Mailbox> sane = mailboxes(settings);

    same(sane.size(), std::size_t{1});
    ought(!sane.empty() && sane.front().media == std::vector<twa::shelf::Media>{twa::shelf::Media::video});
    // Dwustronna nie przenosi, nawet gdy plik ustawień tak mówi.
    ought(!sane.empty() && !sane.front().moving);

    // Pusty wykaz to wartość wbudowana: wpis schodzi z pliku ustawień, zamiast stać w nim pustą listą.
    ought(settings.changed("mailboxes"));

    set_mailboxes(settings, {});

    ought(mailboxes(settings).empty());
    ought(!settings.changed("mailboxes"));
}

TRIAL("Skrzynka: skrzynki dotykające miejsca — koniec i to, co pod nim") {
    const std::vector<Mailbox> all{Mailbox{"a", "/laptop/skrzynka", "/nas/filmy", Kind::sending, Mode::asking, {}, false},
                                   Mailbox{"b", "/inne", "/jeszcze", Kind::both, Mode::asking, {}, false}};

    same(touching(all, "/laptop/skrzynka").size(), std::size_t{1});
    same(touching(all, "/nas/filmy/Heat (1995)").size(), std::size_t{1});
    ought(touching(all, "/laptop").empty());
    ought(touching(all, "/laptop/skrzynka-druga").empty());
}

// --- Wrzutka na dysku ----------------------------------------------------------------------------

// Nadawcza między dwoma katalogami: nowy plik idzie z katalogami po drodze, zmieniony — stara wersja
// do kosza historii po stronie celu, usunięty — tylko za zgodą. Druga ankieta po wrzutce nie widzi
// już nic poza tym, czego nie wybrano.
TRIAL("Skrzynka: wrzutka nadawczej z historią po stronie celu") {
    const stdfs::path root = nooked("twa-skrzynka-wrzutka");
    const Mailbox one = box(Kind::sending, root / "tu", root / "tam");
    const Post office = post(root);

    written(one.here / "a" / "nowy.mkv", "nowy");
    written(one.here / "zmieniany.mkv", "stary");
    written(one.here / "znika.mkv", "z");

    std::error_code made;

    stdfs::create_directories(one.there, made);

    const Survey first = surveyed(office, one).await();

    same(first.differences.size(), std::size_t{3});

    const Delivery initial = delivered(office, first, offered(first)).await();

    same(initial.entries.size(), std::size_t{1});
    same(inside(one.there / "a" / "nowy.mkv"), std::string{"nowy"});
    ought(surveyed(office, one).await().differences.empty());

    // Zmiana i usunięcie po stronie skrzynki.
    written(one.here / "zmieniany.mkv", "nowa wersja");

    std::error_code why;

    stdfs::remove(one.here / "znika.mkv", why);

    const Survey second = surveyed(office, one).await();

    same(second.differences.size(), std::size_t{2});
    ought(difference(second, "znika.mkv")->change == Change::removed);
    same(offered(second).size(), std::size_t{1});

    const Delivery update = delivered(office, second, offered(second)).await();

    same(inside(one.there / "zmieniany.mkv"), std::string{"nowa wersja"});
    ought(stdfs::exists(one.there / "znika.mkv"));
    ought(!update.entries.empty() && update.entries.front().cause == twa::shelf::Cause::sync);

    // Stara wersja leży w koszu wpisu po stronie celu.
    if (!update.entries.empty()) {
        const twa::shelf::History history{one.there, twa::codecs::json()};

        same(inside(history.trash(update.entries.front(), "zmieniany.mkv")), std::string{"stary"});
    }

    // Usunięcie czeka dalej, a za zgodą — idzie do kosza.
    const Survey third = surveyed(office, one).await();

    same(third.differences.size(), std::size_t{1});

    (void)delivered(office, third, std::vector<Choice>{Choice{"znika.mkv", Side::here}}).await();

    ought(!stdfs::exists(one.there / "znika.mkv"));
    ought(surveyed(office, one).await().differences.empty());
}

// Wrzutka cofa się jak każdy wpis historii: przyniesione do kosza, stara wersja wraca z kosza.
TRIAL("Skrzynka: wrzutkę da się cofnąć") {
    const stdfs::path root = nooked("twa-skrzynka-cofniecie");
    const Mailbox one = box(Kind::sending, root / "tu", root / "tam");
    const Post office = post(root);

    written(one.here / "film.mkv", "nowy");
    written(one.there / "film.mkv", "stary");

    // Bez księgi różny plik po obu stronach to konflikt — człowiek bierze wersję ze skrzynki.
    const Survey first = surveyed(office, one).await();

    same(first.differences.size(), std::size_t{1});
    ought(!first.differences.empty() && first.differences.front().change == Change::clash);

    const Delivery made = delivered(office, first, std::vector<Choice>{Choice{"film.mkv", Side::here}}).await();

    same(inside(one.there / "film.mkv"), std::string{"nowy"});
    same(made.entries.size(), std::size_t{1});

    if (made.entries.empty()) return;

    const twa::shelf::History history{one.there, twa::codecs::json()};

    // Wpis z dysku mówi o sobie „skrzynka", a nie „wrzucenie".
    const std::vector<twa::shelf::Entry> read = history.entries().await();

    ought(!read.empty() && read.back().cause == twa::shelf::Cause::sync);

    const twa::shelf::Plan undo = twa::shelf::reversed(history, made.entries.front()).await();

    // Pozycją cofnięcia jest jej pierwszy krok, jak przy wrzuceniu: stara wersja wraca z kosza na
    // swoje miejsce.
    ought(!undo.placements.empty() && undo.placements.front().to == stdfs::path{"film.mkv"} &&
          undo.placements.front().from != stdfs::path{"film.mkv"});

    (void)twa::shelf::carried(history, undo).await();

    same(inside(one.there / "film.mkv"), std::string{"stary"});
}

// Odbiorcza z przenoszeniem: pliki przychodzą z drugiego końca, tam znikają, a puste katalogi po
// nich schodzą — sam koniec zostaje.
TRIAL("Skrzynka: odbiorcza z przenoszeniem opróżnia drugi koniec") {
    const stdfs::path root = nooked("twa-skrzynka-odbiorcza");

    Mailbox one = box(Kind::receiving, root / "tu", root / "tam");

    one.moving = true;

    const Post office = post(root);

    written(one.there / "Pobrane" / "film.mkv", "film");

    std::error_code why;

    stdfs::create_directories(one.here, why);

    const Survey first = surveyed(office, one).await();

    same(first.differences.size(), std::size_t{1});

    (void)delivered(office, first, offered(first)).await();

    same(inside(one.here / "Pobrane" / "film.mkv"), std::string{"film"});
    ought(!stdfs::exists(one.there / "Pobrane"));
    ought(stdfs::exists(one.there));
    ought(surveyed(office, one).await().differences.empty());
}

// Nadawcza do biblioteki niesie planem wrzucenia (L8) — ankieta nie czyta strony biblioteki,
// a wrzutka zwykłą drogą odmawia.
// Usunięcie z przenoszącej skrzynki, której katalogu po stronie źródła już nie ma: sprzątanie pustych
// katalogów nie ma czego czytać, ale wrzutka idzie do końca i księga zapisuje, co przeszło.
// Przeniesienie zdejmuje po sobie tylko puste katalogi: plik, którego człowiek nie wybrał, zostaje
// razem ze swoim katalogiem.
TRIAL("Skrzynka: przeniesienie zostawia katalog, w którym coś zostało") {
    const stdfs::path root = nooked("twa-skrzynka-zostaje");

    Mailbox one = box(Kind::receiving, root / "tu", root / "tam");

    one.moving = true;

    const Post office = post(root);

    written(one.there / "Pobrane" / "film.mkv", "film");
    written(one.there / "Pobrane" / "drugi.mkv", "drugi");

    std::error_code why;

    stdfs::create_directories(one.here, why);

    const Survey first = surveyed(office, one).await();

    (void)delivered(office, first, std::vector<Choice>{Choice{stdfs::path{"Pobrane"} / "film.mkv", Side::there}}).await();

    same(inside(one.here / "Pobrane" / "film.mkv"), std::string{"film"});
    ought(!stdfs::exists(one.there / "Pobrane" / "film.mkv"));
    same(inside(one.there / "Pobrane" / "drugi.mkv"), std::string{"drugi"});
}

// Strona celu, na której historii nie da się zapisać (w miejscu `.twa` stoi plik): wrzutka odmawia,
// ale księga i tak się zapisuje — z tego, co widać na dysku, więc nic nie udaje, że przeszło.
TRIAL("Skrzynka: odmowa w środku wrzutki wraca po zapisie księgi") {
    const stdfs::path root = nooked("twa-skrzynka-odmowa");
    const Mailbox one = box(Kind::sending, root / "tu", root / "tam");
    const Post office = post(root);

    written(one.here / "film.mkv", "film");
    written(one.there / ".twa", "plik");

    const Survey first = surveyed(office, one).await();

    threw(delivered(office, first, offered(first)).await());

    ought(stdfs::exists(office.folder / (one.name + ".json")));
    ought(!stdfs::exists(one.there / "film.mkv"));
    same(surveyed(office, one).await().differences.size(), std::size_t{1});
}

TRIAL("Skrzynka: brak katalogu do sprzątania nie gubi księgi") {
    const stdfs::path root = nooked("twa-skrzynka-sprzatanie");

    Mailbox one = box(Kind::sending, root / "tu", root / "tam");

    one.moving = true;

    const Post office = post(root);

    written(one.here / "a" / "b" / "film.mkv", "film");
    written(one.there / "a" / "b" / "film.mkv", "film");

    const Survey first = surveyed(office, one).await();

    kept(office, one, advanced(first, {}, first.here, first.there)).await();

    std::error_code why;

    stdfs::remove_all(one.here / "a", why);

    const Survey second = surveyed(office, one).await();

    same(second.differences.size(), std::size_t{1});
    ought(!second.differences.empty() && second.differences.front().change == Change::removed);

    const Delivery made =
        delivered(office, second, std::vector<Choice>{Choice{stdfs::path{"a"} / "b" / "film.mkv", Side::here}}).await();

    ought(!stdfs::exists(one.there / "a" / "b" / "film.mkv"));
    same(made.entries.size(), std::size_t{1});
    ought(made.ledger.records.empty());
    ought(surveyed(office, one).await().differences.empty());
}

TRIAL("Skrzynka: do biblioteki ankieta zna bibliotekę, a zwykła wrzutka odmawia") {
    const stdfs::path root = nooked("twa-skrzynka-biblioteka");
    const Mailbox one = box(Kind::sending, root / "tu", root / "filmy" / "nowe");
    const Post office = post(root, {twa::shelf::Library{root / "filmy"}});

    written(one.here / "heat.mkv", "x");
    written(one.there / "obcy.mkv", "y");

    const Survey made = surveyed(office, one).await();

    ought(made.library.has_value() && made.library->root == root / "filmy");
    ought(made.there.empty());
    same(made.differences.size(), std::size_t{1});

    threw(delivered(office, made, offered(made)).await());

    // Biblioteka muzyki nie ma planu wrzucenia: skrzynka do niej to zwykła wrzutka, z drugą stroną
    // czytaną jak zawsze.
    const Post music = post(root, {twa::shelf::Library{root / "filmy", twa::shelf::Layout::neutral, twa::shelf::Realm::music}});
    const Survey tunes = surveyed(music, one).await();

    ought(!tunes.library.has_value());
    same(tunes.there.size(), std::size_t{1});
}

// Koniec, którego nie ma (dysk odłączony), to odmowa ankiety, a nie pusta skrzynka — pusta znaczyłaby
// „wszystko usunięto".
TRIAL("Skrzynka: niedostępny koniec to odmowa, nie pustka") {
    const stdfs::path root = nooked("twa-skrzynka-brak");
    const Mailbox one = box(Kind::both, root / "tu", root / "nie-ma");

    written(one.here / "film.mkv", "x");

    threw(surveyed(post(root), one).await());
}
