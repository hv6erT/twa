#include "twa/history.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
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

#include "proving.hpp"
#include "stage.hpp"

// Historia biblioteki i biblioteka jako katalog z `.twa`. Wszystko tu biegnie na puli i nie wraca
// na pętlę, więc próby czekają na obietnice wprost (`await`).

namespace {

namespace stdfs = std::filesystem;

using twa::shelf::Amiss;
using twa::shelf::Cause;
using twa::shelf::Entry;
using twa::shelf::History;
using twa::shelf::Library;
using twa::shelf::Made;
using twa::shelf::Missed;
using twa::shelf::Moved;
using twa::shelf::Noticed;
using twa::shelf::Seen;
using twa::shelf::Trashed;
using twa::shelf::Wrote;

std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

void written(const stdfs::path& where, const std::string& what) {
    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << what;
}

Library film(const stdfs::path& root) { return Library{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}; }

std::optional<Library> found(const stdfs::path& where) { return twa::shelf::found(where, twa::codecs::json()).await(); }

}

// --- Biblioteka na dysku -------------------------------------------------------------------------

TRIAL("Historia: założenie kładzie opis i pliki wykluczeń czterech serwerów") {
    const stdfs::path root = nooked("twa-historia-zalozenie");

    twa::shelf::founded(film(root), twa::codecs::json()).await();

    const std::string told = inside(root / ".twa" / "library.json");

    ought(told.find("\"film\"") != std::string::npos);
    ought(told.find("\"jellyfin\"") != std::string::npos);

    same(inside(root / ".twa" / ".plexignore"), std::string{"*\n"});
    same(inside(root / ".twa" / ".embyignore"), std::string{"*\n"});
    ought(stdfs::exists(root / ".twa" / ".ignore"));
    ought(stdfs::exists(root / ".twa" / ".nomedia"));
    same(inside(root / ".twa" / ".ignore"), std::string{});
}

TRIAL("Historia: powtórzone założenie zmienia opis i zostawia historię") {
    const stdfs::path root = nooked("twa-historia-powtorka");

    twa::shelf::founded(film(root), twa::codecs::json()).await();

    written(root / ".twa" / "history" / "00000001.json", "{}");

    twa::shelf::founded(Library{root, twa::shelf::Layout::kodi, twa::shelf::Realm::music}, twa::codecs::json()).await();

    const std::optional<Library> got = found(root);

    ought(got.has_value());
    ought(got.has_value() && got->layout == twa::shelf::Layout::kodi);
    ought(got.has_value() && got->realm == twa::shelf::Realm::music);
    ought(stdfs::exists(root / ".twa" / "history" / "00000001.json"));
}

TRIAL("Historia: biblioteki szuka się od katalogu w górę, a wygrywa najgłębsza") {
    const stdfs::path root = nooked("twa-historia-szukanie");

    std::error_code why;

    stdfs::create_directories(root / "Seriale" / "Firefly (2002)" / "Season 01", why);
    stdfs::create_directories(root / "Luzem", why);

    twa::shelf::founded(film(root), twa::codecs::json()).await();
    twa::shelf::founded(film(root / "Seriale"), twa::codecs::json()).await();

    const std::optional<Library> deep = found(root / "Seriale" / "Firefly (2002)" / "Season 01");
    const std::optional<Library> shallow = found(root / "Luzem");

    ought(deep.has_value() && deep->root == (root / "Seriale").lexically_normal());
    ought(shallow.has_value() && shallow->root == root.lexically_normal());

    ought(!found(root.parent_path()).has_value() || found(root.parent_path())->root != root);
}

// Zapomniana biblioteka nie zasłania tej, w której leży, a sama nie jest już znajdowana. Ponowne
// założenie przywraca ją — z historią.
TRIAL("Historia: zapomnienie gasi bibliotekę, nie ruszając historii, a założenie ją przywraca") {
    const stdfs::path root = nooked("twa-historia-zapomnienie");

    std::error_code why;

    stdfs::create_directories(root / "Filmy", why);

    twa::shelf::founded(film(root), twa::codecs::json()).await();
    twa::shelf::founded(film(root / "Filmy"), twa::codecs::json()).await();

    written(root / "Filmy" / ".twa" / "history" / "00000001.json", "{}");

    twa::shelf::forgotten(root / "Filmy", twa::codecs::json()).await();

    const std::optional<Library> outer = found(root / "Filmy");

    ought(outer.has_value() && outer->root == root.lexically_normal());
    ought(stdfs::exists(root / "Filmy" / ".twa" / "history" / "00000001.json"));

    twa::shelf::founded(film(root / "Filmy"), twa::codecs::json()).await();

    const std::optional<Library> back = found(root / "Filmy");

    ought(back.has_value() && back->root == (root / "Filmy").lexically_normal());
}

TRIAL("Historia: zapomnienie katalogu bez .twa nie zakłada niczego") {
    const stdfs::path root = nooked("twa-historia-bez-twa");

    twa::shelf::forgotten(root, twa::codecs::json()).await();

    ought(!stdfs::exists(root / ".twa"));
}

// Opis nie do odczytu to zwykły katalog, a nie wyjątek — panel nie może stanąć przez jeden zepsuty plik.
TRIAL("Historia: uszkodzony opis biblioteki to brak biblioteki") {
    const stdfs::path root = nooked("twa-historia-uszkodzony-opis");

    written(root / ".twa" / "library.json", "{\"realm\": \"film\", \"layout\": 5");
    ought(!found(root).has_value());

    written(root / ".twa" / "library.json", "{\"realm\": \"teatr\", \"layout\": \"kodi\"}");
    ought(!found(root).has_value());
}

// Przejście ze starego spisu w ustawieniach: korzeń, który istnieje, a nie ma `.twa`, dostaje je;
// nieistniejący — dysk odpięty — zostaje w spokoju; zapomniany zostaje zapomniany.
TRIAL("Historia: przejście ze spisu zakłada .twa tylko tam, gdzie go brak i gdzie katalog jest") {
    const stdfs::path root = nooked("twa-historia-przejscie");

    std::error_code why;

    stdfs::create_directories(root / "Stara", why);
    stdfs::create_directories(root / "Zapomniana", why);

    twa::shelf::founded(film(root / "Zapomniana"), twa::codecs::json()).await();
    twa::shelf::forgotten(root / "Zapomniana", twa::codecs::json()).await();

    twa::shelf::migrated({Library{root / "Stara", twa::shelf::Layout::plex, twa::shelf::Realm::film},
                          film(root / "Odpieta"), film(root / "Zapomniana")},
                         twa::codecs::json())
        .await();

    const std::optional<Library> old = found(root / "Stara");

    ought(old.has_value() && old->layout == twa::shelf::Layout::plex);
    ought(!stdfs::exists(root / "Odpieta"));
    ought(!found(root / "Zapomniana").has_value());
}

// `.twa` bez opisu to założenie w pół drogi — katalog już jest, opis jeszcze się pisze. Przejście
// pyta o opis, nie o katalog: dawniej drugie odwiedziny w tej samej chwili widziały `.twa`, pomijały
// założenie i nie znajdowały biblioteki (próba ekranu z kartą padała tak pod obciążeniem).
TRIAL("Historia: przejście zakłada bibliotekę, której .twa stoi bez opisu") {
    const stdfs::path root = nooked("twa-historia-bez-opisu");

    std::error_code why;

    stdfs::create_directories(root / ".twa", why);

    twa::shelf::migrated({film(root)}, twa::codecs::json()).await();

    ought(found(root).has_value());
}

// Korzeń ze spisu, któremu nie da się założyć `.twa` — tu w miejscu katalogu stoi plik, jak na
// nośniku tylko do odczytu nie stanie nic — nie wywraca przejścia: następne korzenie dostają swoje,
// a odwiedziny, które czekają na przejście, idą dalej.
TRIAL("Historia: korzeń bez możliwości zapisu nie zatrzymuje przejścia") {
    const stdfs::path root = nooked("twa-historia-przejscie-opor");

    std::error_code why;

    stdfs::create_directories(root / "Oporna", why);
    stdfs::create_directories(root / "Dobra", why);

    std::ofstream{root / "Oporna" / ".twa", std::ios::binary} << "plik";

    twa::shelf::migrated({film(root / "Oporna"), film(root / "Dobra")}, twa::codecs::json()).await();

    ought(!found(root / "Oporna").has_value());
    ought(found(root / "Dobra").has_value());
}

// --- Wpisy ---------------------------------------------------------------------------------------

TRIAL("Historia: wpis powstaje niedokończony i wraca z każdym rodzajem kroku") {
    const stdfs::path root = nooked("twa-historia-wpisy");

    History one{root, twa::codecs::json()};

    Entry made = one.begun(Cause::tidy).await();

    same(made.number, std::uint64_t{1});
    ought(!made.finished);
    ought(stdfs::exists(root / ".twa" / "history" / "00000001.json"));

    made.steps = {Made{"Heat (1995)"},
                  Moved{"heat.mkv", stdfs::path{"Heat (1995)"} / "Heat (1995).mkv"},
                  Wrote{stdfs::path{"Heat (1995)"} / "Heat (1995).nfo", false},
                  Trashed{"sample.mkv"},
                  Seen{Noticed::altered, "Łódź nocą (1970).mkv"}};
    made.starts = {0, 3, 5};
    made.finished = true;

    one.noted(made).await();

    const std::vector<Entry> all = one.entries().await();

    same(all.size(), std::size_t{1});
    ought(all.size() == 1 && all.front() == made);

    same(one.begun(Cause::undo).await().number, std::uint64_t{2});

    Entry again = one.begun(Cause::redo).await();

    again.finished = true;

    one.noted(again).await();

    same(one.entries().await().back().cause, Cause::redo);
}

// Dwa okna twa albo dwa komputery na jednej bibliotece: każdy ma własną historię w pamięci, a numery
// liczą się z dysku. Dawniej oba brały ten sam „najwyższy + 1" i drugi wpis zastępował pierwszy.
// Dziś numer zajmuje plik utworzony wyłącznie nowy, więc szesnaście zakładanych naraz dostaje
// szesnaście różnych numerów i każdy plik należy do swojego wpisu.
TRIAL("Historia: wpisy zakładane naraz z wielu historii dostają różne numery") {
    const stdfs::path root = nooked("twa-historia-naraz");

    std::vector<History> many;

    for (int at = 0; at < 16; ++at) many.emplace_back(root, twa::codecs::json());

    std::vector<talcite::Promise<Entry>> going;

    for (History& one : many) {
        going.push_back(one.begun(Cause::tidy));
        going.back().start();
    }

    std::vector<std::uint64_t> numbers;

    for (talcite::Promise<Entry>& one : going) numbers.push_back(one.await().number);

    std::sort(numbers.begin(), numbers.end());

    same(static_cast<std::size_t>(std::unique(numbers.begin(), numbers.end()) - numbers.begin()), std::size_t{16});
    same(many.front().entries().await().size(), std::size_t{16});
}

// Ścieżka w pliku historii jest względna i zawsze z ukośnikiem — ta sama historia na każdym systemie.
// Wpis w trakcie trzyma nowe kroki w dzienniku, zamknięty — w pliku wpisu; oba piszą tak samo.
TRIAL("Historia: ścieżki w pliku są względne i z ukośnikiem") {
    const stdfs::path root = nooked("twa-historia-ukosnik");

    History one{root, twa::codecs::json()};

    Entry made = one.begun(Cause::tidy).await();

    made.steps = {Moved{"a.mkv", stdfs::path{"Heat (1995)"} / "Heat (1995).mkv"}};

    one.noted(made).await();

    const std::string journaled = inside(root / ".twa" / "history" / "00000001.steps");

    ought(journaled.find("Heat (1995)/Heat (1995).mkv") != std::string::npos);
    ought(journaled.find(talcite::fs::to_string(root)) == std::string::npos);

    made.finished = true;

    one.noted(made).await();

    const std::string told = inside(root / ".twa" / "history" / "00000001.json");

    ought(told.find("Heat (1995)/Heat (1995).mkv") != std::string::npos);
    ought(told.find(talcite::fs::to_string(root)) == std::string::npos);
}

// Nazwa ze znakami składni JSON-u to dane: wpis wraca z nią co do znaku. Nazwa spoza UTF-8 (na
// POSIX-ie bajty Latin-1 ze starego archiwum) nie wywraca zapisu wpisu, wraca ta sama ścieżka,
// a w pliku leży poprawny UTF-8 — nlohmann przy złym bajcie rzucał i wpis przepadał.
TRIAL("Historia: nazwy ze składnią JSON-u i spoza UTF-8 wracają co do bajtu") {
    const stdfs::path root = nooked("twa-historia-obce-nazwy");

    History one{root, twa::codecs::json()};

    Entry made = one.begun(Cause::tidy).await();

    const stdfs::path hostile = talcite::fs::from_string("a\"}, \"steps\": [], \"x\": \"\\\n.mkv");

#ifdef _WIN32
    const stdfs::path broken = stdfs::path{std::wstring{L"Am"} + wchar_t{0xD800} + L"lie.mkv"};
#else
    const stdfs::path broken = stdfs::path{std::string{"Am\xE9lie.mkv"}};
#endif

    made.steps = {Moved{hostile, stdfs::path{"Heat (1995)"} / "Heat (1995).mkv"}, Trashed{broken}};
    made.finished = true;

    one.noted(made).await();

    const std::vector<Entry> all = one.entries().await();

    same(all.size(), std::size_t{1});
    ought(!all.empty() && all.front().steps == made.steps);
}

// Spis biblioteki z plikiem o nazwie spoza UTF-8: zapis przechodzi, a drugie spisanie nie widzi
// zmiany — ścieżka z pliku to dokładnie ta sama ścieżka co na dysku.
TRIAL("Historia: spis z nazwą spoza UTF-8 zapisuje się i nie zgłasza zmiany") {
#ifdef _WIN32
    const std::wstring name = std::wstring{L"Am"} + wchar_t{0xD800} + L"lie.mkv";
#else
    const std::string name = "Am\xE9lie.mkv";
#endif

    const stdfs::path root = nooked("twa-historia-spis-obcy");

    {
        std::ofstream making{root / stdfs::path{name}, std::ios::binary};

        making << "x";
    }

    std::error_code why;

    if (!stdfs::exists(root / stdfs::path{name}, why)) return;

    History one{root, twa::codecs::json()};

    ought(!one.noticed().await().has_value());
    ought(stdfs::exists(root / ".twa" / "inventory.json"));
    ought(!one.noticed().await().has_value());
}

// Wpis uszkodzony jest pomijany, jego plik zostaje nietknięty, a numer dalej należy do niego.
TRIAL("Historia: uszkodzony wpis nie zabiera reszty ani swojego numeru") {
    const stdfs::path root = nooked("twa-historia-uszkodzony-wpis");

    History one{root, twa::codecs::json()};

    (void)one.begun(Cause::tidy).await();

    written(root / ".twa" / "history" / "00000002.json", "{ zepsute");

    Entry third = one.begun(Cause::tidy).await();

    same(third.number, std::uint64_t{3});

    const std::vector<Entry> all = one.entries().await();

    same(all.size(), std::size_t{2});
    ought(all.size() == 2 && all.front().number == 1 && all.back().number == 3);
    same(inside(root / ".twa" / "history" / "00000002.json"), std::string{"{ zepsute"});
}

// --- Zmiany spoza twa ----------------------------------------------------------------------------

TRIAL("Historia: pierwsze spisanie niczego nie zgłasza, a bez zmian nie ma wpisu") {
    const stdfs::path root = nooked("twa-historia-pierwszy-spis");

    written(root / "Heat (1995)" / "Heat (1995).mkv", "x");

    History one{root, twa::codecs::json()};

    ought(!one.noticed().await().has_value());
    ought(stdfs::exists(root / ".twa" / "inventory.json"));
    ought(!one.noticed().await().has_value());
    ought(one.entries().await().empty());
}

TRIAL("Historia: pojawienie, zniknięcie i zmiana spoza twa to jeden wpis, bez .twa") {
    const stdfs::path root = nooked("twa-historia-zmiany");

    written(root / "stary.mkv", "x");
    written(root / "zmieniany.mkv", "x");

    History one{root, twa::codecs::json()};

    (void)one.noticed().await();

    std::error_code why;

    stdfs::remove(root / "stary.mkv", why);
    written(root / "zmieniany.mkv", "xxxx");
    written(root / "Nowy" / "nowy.mkv", "x");
    written(root / ".twa" / "trash" / "7" / "film.mkv", "x");

    const std::optional<Entry> got = one.noticed().await();

    ought(got.has_value());

    if (!got) return;

    same(got->cause, Cause::outside);
    ought(got->finished);

    const std::vector<twa::shelf::Step> wanted{Seen{Noticed::appeared, "Nowy"},
                                               Seen{Noticed::appeared, stdfs::path{"Nowy"} / "nowy.mkv"},
                                               Seen{Noticed::vanished, "stary.mkv"},
                                               Seen{Noticed::altered, "zmieniany.mkv"}};

    ought(got->steps == wanted);
    same(one.entries().await().size(), std::size_t{1});
    ought(!one.noticed().await().has_value());
}

// Po wykonaniu planu spis bierze to, co zrobiło twa — inaczej wróciłoby jako „zmiana spoza twa".
TRIAL("Historia: spis po wykonaniu nie zgłasza własnych zmian twa") {
    const stdfs::path root = nooked("twa-historia-spis-po");

    written(root / "a.mkv", "x");

    History one{root, twa::codecs::json()};

    (void)one.noticed().await();

    written(root / "Heat (1995)" / "Heat (1995).mkv", "x");

    one.inventoried().await();

    ought(!one.noticed().await().has_value());
}

// --- Kosz i poprzednie wersje --------------------------------------------------------------------

TRIAL("Historia: kosz i poprzednie wersje leżą pod numerem wpisu") {
    const stdfs::path root = nooked("twa-historia-kosz");

    History one{root, twa::codecs::json()};

    Entry made;
    made.number = 12;

    ought(one.trash(made, "a/b.mkv") == root / ".twa" / "trash" / "12" / "a/b.mkv");
    ought(one.kept(made, "a/b.nfo") == root / ".twa" / "kept" / "12" / "a/b.nfo");
}

TRIAL("Historia: sprzątanie kosza zdejmuje tylko to, co starsze niż próg") {
    const stdfs::path root = nooked("twa-historia-sprzatanie");

    History one{root, twa::codecs::json()};

    Entry old = one.begun(Cause::tidy).await();

    old.when -= std::chrono::days{40};
    old.finished = true;

    one.noted(old).await();

    Entry fresh = one.begun(Cause::tidy).await();

    written(one.trash(old, "film.mkv"), "x");
    written(one.trash(fresh, "film.mkv"), "x");
    written(root / ".twa" / "trash" / "99" / "sierota.mkv", "x");

    same(one.swept(std::chrono::days{30}).await(), std::size_t{1});

    ought(!stdfs::exists(root / ".twa" / "trash" / "1"));
    ought(stdfs::exists(one.trash(fresh, "film.mkv")));
    ought(stdfs::exists(root / ".twa" / "trash" / "99" / "sierota.mkv"));
    same(one.entries().await().size(), std::size_t{2});
}

// Zmiana to inny rozmiar **albo** inny czas zmiany — każde z osobna wystarcza, bo człowiek potrafi
// podmienić plik na inny tej samej długości, a narzędzia potrafią dopisać i przywrócić datę.
TRIAL("Historia: zmianą jest sam czas albo sam rozmiar, a katalog się nie zmienia") {
    const stdfs::path root = nooked("twa-historia-czas-rozmiar");

    written(root / "czas.mkv", "abcd");
    written(root / "rozmiar.mkv", "abcd");
    written(root / "Katalog" / "stary.mkv", "x");

    History one{root, twa::codecs::json()};

    (void)one.noticed().await();

    std::error_code why;

    const auto kept = stdfs::last_write_time(root / "rozmiar.mkv", why);

    stdfs::last_write_time(root / "czas.mkv", kept - std::chrono::hours{48}, why);

    written(root / "rozmiar.mkv", "abcdefgh");
    stdfs::last_write_time(root / "rozmiar.mkv", kept, why);

    written(root / "Katalog" / "nowy.mkv", "x");
    stdfs::last_write_time(root / "Katalog", kept + std::chrono::hours{1}, why);

    const std::optional<Entry> got = one.noticed().await();

    ought(got.has_value());

    if (!got) return;

    const std::vector<twa::shelf::Step> wanted{Seen{Noticed::appeared, stdfs::path{"Katalog"} / "nowy.mkv"},
                                               Seen{Noticed::altered, "czas.mkv"},
                                               Seen{Noticed::altered, "rozmiar.mkv"}};

    ought(got->steps == wanted);
}

// Czas FAT: ziarno dwóch sekund i godzina przesunięcia po zmianie czasu letniego to nie zmiana pliku.
// Trzy sekundy i godzina z trzema sekundami — już tak.
TRIAL("Historia: ziarno FAT i przesunięcie o godzinę to nie zmiana") {
    const stdfs::path root = nooked("twa-historia-fat");

    for (const char* one : {"dwie.mkv", "godzina.mkv", "wstecz.mkv", "trzy.mkv", "godzina-trzy.mkv"})
        written(root / one, "abcd");

    History one{root, twa::codecs::json()};

    (void)one.noticed().await();

    std::error_code why;

    const auto moved = [&](const char* named, std::chrono::seconds by) {
        const auto was = stdfs::last_write_time(root / named, why);

        stdfs::last_write_time(root / named, was + by, why);
    };

    moved("dwie.mkv", std::chrono::seconds{2});
    moved("godzina.mkv", std::chrono::seconds{3600 + 2});
    moved("wstecz.mkv", std::chrono::seconds{-3600 + 1});
    moved("trzy.mkv", std::chrono::seconds{3});
    moved("godzina-trzy.mkv", std::chrono::seconds{3600 + 3});

    const std::optional<Entry> got = one.noticed().await();

    ought(got.has_value());

    if (!got) return;

    const std::vector<twa::shelf::Step> wanted{Seen{Noticed::altered, "godzina-trzy.mkv"},
                                               Seen{Noticed::altered, "trzy.mkv"}};

    ought(got->steps == wanted);
}

// Plik wpisu, którego numer w treści nie zgadza się z nazwą, jest cudzy albo przeniesiony ręką —
// cofnięcie po złym numerze sięgnęłoby do złego kosza.
TRIAL("Historia: wpis z numerem niezgodnym z nazwą pliku jest pomijany") {
    const stdfs::path root = nooked("twa-historia-numer");

    History one{root, twa::codecs::json()};

    Entry made = one.begun(Cause::tidy).await();

    one.noted(made).await();

    std::error_code why;

    stdfs::copy_file(root / ".twa" / "history" / "00000001.json", root / ".twa" / "history" / "00000005.json", why);

    same(one.entries().await().size(), std::size_t{1});
}

// Katalog kosza bez czytelnego wpisu też kiedyś znika — po własnym czasie zmiany.
TRIAL("Historia: porzucony kosz bez wpisu znika po swoim czasie") {
    const stdfs::path root = nooked("twa-historia-sierota");

    History one{root, twa::codecs::json()};

    written(root / ".twa" / "trash" / "99" / "sierota.mkv", "x");

    std::error_code why;

    stdfs::last_write_time(root / ".twa" / "trash" / "99",
                           stdfs::last_write_time(root / ".twa" / "trash" / "99", why) - std::chrono::days{60}, why);

    same(one.swept(std::chrono::days{30}).await(), std::size_t{1});
    ought(!stdfs::exists(root / ".twa" / "trash" / "99"));
}

// --- Dziennik wpisu ------------------------------------------------------------------------------

// Wpis, który tylko rośnie, dopisuje nowe kroki i pominięte do dziennika obok — plik wpisu stoi, jak
// go `begun` położyło. Odczyt skleja jedno z drugim. Ucięty ostatni rekord (przerwany zapis) i rekord
// powtórzony nie psują wpisu. Zamknięcie zapisuje całość i zdejmuje dziennik.
TRIAL("Historia: wpis w trakcie dopisuje do dziennika, a odczyt skleja plik wpisu z dziennikiem") {
    const stdfs::path root = nooked("twa-historia-dziennik");

    History one{root, twa::codecs::json()};

    Entry made = one.begun(Cause::tidy).await();

    const stdfs::path file = root / ".twa" / "history" / "00000001.json";
    const stdfs::path journal = root / ".twa" / "history" / "00000001.steps";
    const std::uintmax_t begun = stdfs::file_size(file);

    made.steps = {Made{"A"}};

    one.noted(made).await();

    made.steps.push_back(Moved{"a.mkv", "A/a.mkv"});
    made.missed = {Missed{"b.mkv", Amiss::gone}};

    one.noted(made).await();

    same(stdfs::file_size(file), begun);
    ought(stdfs::exists(journal));
    ought(one.entries().await().front() == made);

    const std::string said = inside(journal);

    {
        std::ofstream more{journal, std::ios::binary | std::ios::app};

        more << '\x1e' << "{\"at\": 0, \"step\": {\"kind\": \"made\", \"at\": \"Z\"}}\n";
        more << '\x1e' << "{\"at\": 5, \"step\": {\"kind\": \"made\", \"at\": \"Y\"}}\n";
        more << '\x1e' << "{\"at\": 2, \"st";
    }

    ought(one.entries().await().front() == made);

    made.finished = true;

    one.noted(made).await();

    ought(!stdfs::exists(journal));
    ought(one.entries().await().front() == made);
    ought(said.find("A/a.mkv") != std::string::npos);

    // Dziennik, który został przy wpisie zamkniętym (przerwane zdjęcie), nie liczy się wcale.
    std::ofstream{journal, std::ios::binary} << '\x1e' << "{\"at\": 2, \"step\": {\"kind\": \"made\", \"at\": \"X\"}}\n";

    ought(one.entries().await().front() == made);
}

// Granice pozycji idą do dziennika tak jak kroki i wracają z niego. Granica powtórzona jest pomijana,
// a granica z luką w numerach, cofająca się albo za ostatnim krokiem kończy odczyt dziennika. Granica
// równa liczbie kroków jest dobra — pozycja otwarta, w której jeszcze nic się nie stało. Wpis, któremu
// granic ubyło, zapisuje się w całości.
TRIAL("Historia: granice pozycji idą przez dziennik, a krzywe kończą jego odczyt") {
    const stdfs::path root = nooked("twa-historia-granice");

    History one{root, twa::codecs::json()};

    Entry made = one.begun(Cause::tidy).await();

    const stdfs::path file = root / ".twa" / "history" / "00000001.json";
    const stdfs::path journal = root / ".twa" / "history" / "00000001.steps";
    const std::uintmax_t begun = stdfs::file_size(file);

    made.steps = {Made{"A"}, Moved{"a.mkv", "A/a.mkv"}};
    made.starts = {0};

    one.noted(made).await();

    made.steps.push_back(Moved{"b.mkv", "B/b.mkv"});
    made.starts.push_back(2);

    one.noted(made).await();

    same(stdfs::file_size(file), begun);
    ought(one.entries().await().front() == made);

    const std::string said = inside(journal);

    std::size_t records = 0;

    for (std::size_t at = said.find("\"start\""); at != std::string::npos; at = said.find("\"start\"", at + 1)) ++records;

    same(records, std::size_t{2});

    const auto read_with = [&](const std::string& record) {
        std::ofstream{journal, std::ios::binary} << said << '\x1e' << record << "\n";

        return one.entries().await().front().starts;
    };

    same(read_with("{\"at\": 1, \"start\": 2}"), (std::vector<std::size_t>{0, 2}));
    same(read_with("{\"at\": 1, \"start\": 2}\n\x1e{\"at\": 2, \"start\": 3}"), (std::vector<std::size_t>{0, 2, 3}));
    same(read_with("{\"at\": 2, \"start\": 3}"), (std::vector<std::size_t>{0, 2, 3}));
    same(read_with("{\"at\": 3, \"start\": 3}"), (std::vector<std::size_t>{0, 2}));
    same(read_with("{\"at\": 2, \"start\": 2}"), (std::vector<std::size_t>{0, 2}));
    same(read_with("{\"at\": 2, \"start\": 4}"), (std::vector<std::size_t>{0, 2}));
    same(read_with("{\"at\": 2, \"start\": -1}"), (std::vector<std::size_t>{0, 2}));

    std::ofstream{journal, std::ios::binary} << said;

    made.starts = {0, 1};

    one.noted(made).await();

    ought(!stdfs::exists(journal));
    ought(one.entries().await().front() == made);

    made.starts = {0};

    one.noted(made).await();

    ought(one.entries().await().front() == made);

    // Pierwsza granica to zawsze zero — pozycja zaczyna się od pierwszego kroku.
    Entry other = one.begun(Cause::tidy).await();

    other.steps = {Made{"B"}};
    other.starts = {1};

    one.noted(other).await();

    ought(one.entries().await().back().starts.empty());
}

// Granice w pliku wpisu: rosnące i nie dalej niż za ostatnim krokiem, inaczej wpis jest uszkodzony.
TRIAL("Historia: krzywe granice pozycji w pliku psują wpis") {
    const stdfs::path root = nooked("twa-historia-granice-plik");

    History one{root, twa::codecs::json()};

    const auto written = [&root](int number, const std::string& starts) {
        std::string name = std::to_string(number);

        name.insert(0, 8 - name.size(), '0');
        name += ".json";

        std::error_code why;

        stdfs::create_directories(root / ".twa" / "history", why);

        std::ofstream{root / ".twa" / "history" / name, std::ios::binary}
            << "{\"version\":1,\"number\":" << number
            << ",\"when\":0,\"cause\":\"tidy\",\"finished\":true,"
               "\"steps\":[{\"kind\": \"made\", \"at\": \"Z\"}],\"starts\":"
            << starts << "}";
    };

    written(1, "[0,1]");
    written(7, "[1]");
    written(2, "[0,0]");
    written(3, "[2]");
    written(4, "\"a\"");
    written(5, "[-1]");
    written(6, "[0,\"b\"]");

    const std::vector<Entry> all = one.entries().await();

    same(all.size(), std::size_t{1});
    same(all.front().starts, (std::vector<std::size_t>{0, 1}));
}

// Wpis zmieniony inaczej niż dopisaniem — krok podmieniony — zapisuje się w całości, a dziennik schodzi,
// bo mówiłby o innych krokach. Historia, która wpisu nie zaczynała, też pisze całość.
TRIAL("Historia: wpis zmieniony inaczej niż dopisaniem zapisuje się w całości") {
    const stdfs::path root = nooked("twa-historia-dziennik-calosc");

    History one{root, twa::codecs::json()};

    Entry made = one.begun(Cause::tidy).await();

    const stdfs::path journal = root / ".twa" / "history" / "00000001.steps";

    made.steps = {Made{"A"}};

    one.noted(made).await();

    ought(stdfs::exists(journal));

    made.steps = {Made{"B"}};

    one.noted(made).await();

    ought(!stdfs::exists(journal));
    ought(one.entries().await().front() == made);

    // Krótszy, z inną chwilą — też w całości.
    made.steps = {Made{"B"}, Made{"C"}};

    one.noted(made).await();

    made.steps = {Made{"B"}};

    one.noted(made).await();

    ought(one.entries().await().front() == made);

    made.when += std::chrono::seconds{5};
    made.steps.push_back(Made{"D"});

    one.noted(made).await();

    ought(one.entries().await().front() == made);

    History other{root, twa::codecs::json()};

    made.steps.push_back(Made{"C"});

    other.noted(made).await();

    ought(!stdfs::exists(journal));
    ought(other.entries().await().front() == made);
}
