#include "twa/paths.hpp"
#include "twa/settings.hpp"
#include "talcite/fs.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "talcite/bytes.hpp"
#include "talcite/json.hpp"
#include "talcite/loop.hpp"
#include "twa/codecs.hpp"
#include "twa/lang.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

namespace stdfs = std::filesystem;

using twa::Settings;

// Ustawienia mieszkają w katalogu użytkownika, a próby nie mają prawa go tknąć — ani czytać tego,
// co on tam trzyma, ani mu tam pisać. Podstawiamy więc katalog tymczasowy, i to **zanim ruszy
// pierwsza próba**: `Settings` pyta o środowisko przy narodzinach, a te padają wewnątrz próby,
// czyli długo po tym, jak ten obiekt statyczny się zbudował.
struct Nesting {
    Nesting() {
        const stdfs::path where = stdfs::temp_directory_path() / "twa-proby";

        std::error_code why;

        stdfs::remove_all(where, why);
        stdfs::create_directories(where, why);

#ifdef _WIN32
        ::_wputenv_s(L"APPDATA", where.wstring().c_str());
#else
        ::setenv("XDG_CONFIG_HOME", talcite::fs::to_string(where).c_str(), 1);
#endif

        // Angielski jest plikiem jak każdy język, a bez niego ekran nie ma czym mówić — więc
        // dołączony `lang/en-US.json` idzie do podstawionego katalogu, tak jak trafiłby tam przy
        // instalacji. Próby języka, które chcą katalogu bez niego, sprzątają go same.
        const stdfs::path root = stdfs::path{__FILE__}.parent_path().parent_path();

        stdfs::create_directories(where / "twa" / "lang", why);
        stdfs::copy_file(root / "lang" / "en-US.json", where / "twa" / "lang" / "en-US.json",
                         stdfs::copy_options::overwrite_existing, why);

        // `Lang` rodzi się bez słów, a w programie angielski czyta start — tu robimy to raz, przed
        // pierwszą próbą, na pętli postawionej tylko na ten odczyt (warstwy wchodzą na pętli).
        talcite::Loop loop;

        (void)outcome(loop, twa::Lang::instance().read("en-US"));
    }
};

const Nesting nesting;

// Plik, w którym `Settings` bez argumentu trzyma ustawienia — w podstawionym katalogu.
stdfs::path spot() { return twa::paths::user() / "settings.json"; }

// Odczyt doprowadzony do końca na pętli próby: prawda, gdy plik był i dał się przeczytać — jak
// dawny `read`, który oddawał bool. Brak pliku i plik uszkodzony to fałsz; który z dwóch, mówi
// `damaged()`.
bool reread(talcite::Loop& loop, Settings& one) {
    if (!outcome(loop, one.read()).empty()) return false;

    std::error_code why;

    return !one.damaged() && stdfs::is_regular_file(one.where(), why);
}

// Każda próba ma własny egzemplarz, ale plik jest ten sam, więc zaczyna od zdjęcia pliku po
// poprzedniej — także uszkodzonego: `read` bez pliku zdejmuje znacznik.
void fresh(talcite::Loop& loop, Settings& one) {
    std::error_code why;

    stdfs::remove(spot(), why);

    (void)reread(loop, one);
}

std::string text(const stdfs::path& where = spot()) {
    std::ifstream input{where, std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

stdfs::path broken() {
    stdfs::path made = spot();

    made += ".broken";

    return made;
}

// Czy kopia `.broken` jest tylko dla właściciela — w oryginale leżą klucze do usług. Na Windows
// `std::filesystem` praw nie widzi (to lista dostępu), więc sprawdza to próba `fs::rights` w talcite.
bool narrowed() {
#ifdef _WIN32
    return true;
#else
    const stdfs::perms rights = stdfs::status(broken()).permissions() & stdfs::perms::all;

    return rights == (stdfs::perms::owner_read | stdfs::perms::owner_write);
#endif
}

// Plik ustawień jako wartość — przez ten sam szew, którym pisze program. Porównanie `==` naszej
// wartości patrzy także na porządek kluczy, więc próba mówi więcej niż dawniej z nlohmannem.
talcite::json::Value parsed(std::string_view text) {
    return twa::codecs::json().decoded(talcite::bytes(text));
}

talcite::json::Value inside() {
    std::ifstream input{spot(), std::ios::binary};

    return parsed(std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}});
}

void planted(std::string_view what) {
    std::error_code why;

    stdfs::create_directories(spot().parent_path(), why);

    std::ofstream output{spot(), std::ios::binary | std::ios::trunc};

    output << what;
}

}

TRIAL("Ustawienia: wartość wbudowana jest, zanim ktokolwiek cokolwiek zapisał") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    same(one.get<int>("share", "port"), 9418);
    same(one.get<std::string>("appearance", "skin"), std::string{"twilight-dark"});
    same(one.get<bool>("panel", "hidden"), false);
    same(one.get<std::vector<std::string>>("panel", "columns").size(), std::size_t{3});
}

// Odczyt zaczyna od nowa: to, co stało w magazynie, a czego w pliku nie ma, znika — plik jest
// prawdą o odstępstwach, a nie dokładką do pamięci.
TRIAL("Ustawienia: read zaczyna od nowa i zdejmuje to, czego plik nie ma") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    planted(R"({"share": {"port": 7000}})");

    one.set("panel", "hidden", true);

    ought(reread(loop, one));
    same(one.get<int>("share", "port"), 7000);
    same(one.get<bool>("panel", "hidden"), false);
    ought(!one.changed("panel", "hidden"));

    fresh(loop, one);
}

TRIAL("Ustawienia: klucza spoza wbudowanych nie ma i pytanie o niego boli") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    ought(!one.has("share", "brak"));

    threw((void)one.get<int>("share", "brak"));
}

TRIAL("Ustawienia: set przesłania, plain dalej oddaje wbudowaną") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("share", "port", 5000);

    same(one.get<int>("share", "port"), 5000);
    same(one.plain<int>("share", "port"), 9418);
}

TRIAL("Ustawienia: changed odróżnia ruszone od nieruszonego") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    ought(!one.changed("share", "port"));

    one.set("share", "port", 5000);

    ought(one.changed("share", "port"));
    ought(!one.changed("share", "limit"));

    one.reset("share", "port");

    ought(!one.changed("share", "port"));
    same(one.get<int>("share", "port"), 9418);
}

TRIAL("Ustawienia: reset bez argumentów zdejmuje wszystkie zmiany") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("share", "port", 5000);
    one.set("appearance", "skin", "wieczor");

    one.reset();

    ought(!one.changed("share", "port"));
    ought(!one.changed("appearance", "skin"));
    same(one.get<std::string>("appearance", "skin"), std::string{"twilight-dark"});
}

TRIAL("Ustawienia: plik trzyma samą różnicę") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("appearance", "skin", "wieczor");

    one.write().await();

    ought(inside() == parsed(R"({"appearance":{"skin":"wieczor"}})"));
}

TRIAL("Ustawienia: wartość złego typu w pliku ustępuje wbudowanej") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    planted(R"({"share":{"port":"duzo"},"panel":{"hidden":true}})");

    ought(reread(loop, one));

    same(one.get<int>("share", "port"), 9418);
    same(one.get<bool>("panel", "hidden"), true);
}

TRIAL("Ustawienia: cudzy klucz przeżywa zapis") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    planted(R"({"nowe":{"cos":1}})");

    ought(reread(loop, one));
    one.write().await();

    ought(inside() == parsed(R"({"nowe":{"cos":1}})"));

    const std::vector<std::string> made = one.keys();

    ought(std::find(made.begin(), made.end(), std::string{"nowe.cos"}) != made.end());
}

TRIAL("Ustawienia: read cofa to, czego nie zapisano") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("appearance", "skin", "wieczor");

    one.write().await();

    one.set("appearance", "skin", "poranek");

    ought(reread(loop, one));

    same(one.get<std::string>("appearance", "skin"), std::string{"wieczor"});
}

TRIAL("Ustawienia: napis, liczba, prawda i wykaz wracają tym, czym są") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    const std::string named = "poranek";

    one.set("appearance", "skin", named);
    one.set("share", "port", 5000);
    one.set("panel", "hidden", true);
    one.set("panel", "columns", std::vector<std::string>{"name", "size"});

    one.write().await();
    ought(reread(loop, one));

    same(one.get<std::string>("appearance", "skin"), std::string{"poranek"});
    same(one.get<int>("share", "port"), 5000);
    same(one.get<bool>("panel", "hidden"), true);
    same(one.get<std::vector<std::string>>("panel", "columns").size(), std::size_t{2});
}

// Lista półek to tablica płaskich obiektów — jedyny taki typ w ustawieniach. Pusta lista jest
// wartością wbudowaną, więc nie idzie do pliku; niepusta wraca z pliku w całości.
TRIAL("Ustawienia: lista półek jest wbudowana pusta i wraca z pliku w całości") {
    talcite::Loop loop;

    using Listed = std::vector<std::map<std::string, std::string>>;

    Settings one;

    fresh(loop, one);

    ought(one.get<Listed>("libraries").empty());
    ought(!one.changed("libraries"));

    one.set("libraries", Listed{{{"root", "/media/films"}, {"layout", "jellyfin"}, {"realm", "film"}}});

    ought(one.changed("libraries"));
    one.write().await();

    one.reset();

    ought(one.get<Listed>("libraries").empty());
    ought(reread(loop, one));

    const Listed back = one.get<Listed>("libraries");

    same(back.size(), std::size_t{1});
    same(back.front().at("layout"), std::string{"jellyfin"});
    same(back.front().at("root"), std::string{"/media/films"});
    ought(!one.has("shelf", "layout"));
    ought(one.has("shelf", "confirm_erase"));
}

TRIAL("Ustawienia: wykaz kluczy idzie kropkami i zna wszystkie wbudowane") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    const std::vector<std::string> made = one.keys();

    ought(std::find(made.begin(), made.end(), std::string{"share.port"}) != made.end());
    ought(std::find(made.begin(), made.end(), std::string{"keys.tmdb"}) != made.end());
    ought(std::find(made.begin(), made.end(), std::string{"metadata.key"}) == made.end());
    ought(std::find(made.begin(), made.end(), std::string{"appearance.skin"}) != made.end());
    ought(std::find(made.begin(), made.end(), std::string{"share"}) == made.end());

    // Każda wartość leży w sekcji: żaden klucz najwyższego poziomu nie jest liściem poza
    // sekcjami-wykazami `libraries` i `mailboxes`, które są listami i dlatego liczą się za liście.
    for (const std::string& key : made)
        if (key.find('.') == std::string::npos) ought(key == "libraries" || key == "mailboxes");
}

#ifndef _WIN32

TRIAL("Ustawienia: zapisanego pliku nie czyta byle kto") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("appearance", "skin", "wieczor");

    one.write().await();

    struct stat told{};

    same(::stat(spot().c_str(), &told), 0);
    same(told.st_mode & static_cast<::mode_t>(0077), static_cast<::mode_t>(0));
}

#endif

// Plik, którego nie da się przeczytać, zostaje nietknięty, dopóki człowiek nie rozstrzygnie.
// Dawniej pierwsza zmiana sortowania nadpisywała go całego — z kluczami do usług.
TRIAL("Ustawienia: zepsuty plik jest uszkodzony, a zapis go nie rusza") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    ought(!one.damaged());

    const std::string broken = R"({"appearance": {"skin": "wieczor",}, "keys": {"tmdb": "tajne"})";

    planted(broken);

    ought(!reread(loop, one));
    ought(one.damaged());

    // Program chodzi na wbudowanych.
    same(one.get<std::string>("appearance", "skin"), std::string{"twilight-dark"});

    one.set("panel", "hidden", true);

    threw(one.write().await());

    same(text(), broken);

    // Brak pliku to zwykły pierwszy raz, nie uszkodzenie.
    fresh(loop, one);

    ought(!one.damaged());

    one.write().await();

    ought(!one.damaged());
}

// Naprawa: to, co człowiek zwykle psuje ręką — komentarze, przecinek na końcu, BOM — znika, a treść
// zostaje. Oryginał leży obok jako `.broken`, plik jest znów czytelny, a znacznik schodzi.
TRIAL("Ustawienia: repair zdejmuje komentarze, przecinki i BOM, oryginał zostaje obok") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    const std::string broken_text = "\xEF\xBB\xBF{\n"
                                    "  // skórka na wieczór\n"
                                    "  \"appearance\": {\"skin\": \"wieczor\", /* było: sand */},\n"
                                    "  \"keys\": {\"tmdb\": \"tajne // nie komentarz\",},\n"
                                    "  \"panel\": {\"columns\": [\"name\", \"size\",],},\n"
                                    "}\n";

    planted(broken_text);

    ought(!reread(loop, one));
    ought(one.damaged());

    same(outcome(loop, one.repair()), std::string{});

    ought(!one.damaged());
    same(one.get<std::string>("appearance", "skin"), std::string{"wieczor"});
    same(one.get<std::string>("keys", "tmdb"), std::string{"tajne // nie komentarz"});
    same(one.get<std::vector<std::string>>("panel", "columns"), (std::vector<std::string>{"name", "size"}));
    same(text(broken()), broken_text);
    ought(narrowed());

    ought(reread(loop, one));
    ought(!one.damaged());
    same(one.get<std::string>("appearance", "skin"), std::string{"wieczor"});

    std::error_code why;

    stdfs::remove(broken(), why);
}

// Urwany koniec — plik zapisany w połowie — domyka się: napis, potem nawiasy. Para urwana przed
// wartością albo w środku słowa wypada cała.
TRIAL("Ustawienia: repair domyka urwany plik, a urwaną parę zdejmuje") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    const std::vector<std::pair<std::string, std::string>> cases{
        {R"({"appearance": {"skin": "wiec)", "wiec"},
        {R"({"appearance": {"skin": "wieczor"}, "panel": {"hidden": tru)", "wieczor"},
        {R"({"appearance": {"skin": "wieczor", "language":)", "wieczor"},
        {R"({"appearance": {"skin": "wieczor", "lang)", "wieczor"},
        {R"({"appearance": {"skin": "wieczor"}, "panel": {"columns": ["name", "si)", "wieczor"},
        {R"({"appearance": {"skin": "a\)", "a"},
    };

    for (const auto& [given, skin] : cases) {
        fresh(loop, one);

        planted(given);

        ought(!reread(loop, one));

        same(outcome(loop, one.repair()), std::string{});

        ought(!one.damaged());
        same(one.get<std::string>("appearance", "skin"), skin);
        same(one.get<bool>("panel", "hidden"), false);
        same(one.get<std::string>("appearance", "language"), std::string{"auto"});
    }

    // Tablica urwana w środku słowa: słowo wypada, to, co było całe, zostaje.
    fresh(loop, one);

    planted(R"({"panel": {"columns": ["name", "size", nul)");

    ought(!reread(loop, one));

    same(outcome(loop, one.repair()), std::string{});
    same(one.get<std::vector<std::string>>("panel", "columns"), (std::vector<std::string>{"name", "size"}));

    // Tablica urwana w środku napisu: napis się domyka i zostaje, jak każdy urwany napis.
    fresh(loop, one);

    planted(R"({"panel": {"columns": ["name", "si)");

    ought(!reread(loop, one));

    same(outcome(loop, one.repair()), std::string{});
    same(one.get<std::vector<std::string>>("panel", "columns"), (std::vector<std::string>{"name", "si"}));

    std::error_code why;

    stdfs::remove(broken(), why);
}

// Czego nie da się naprawić bez zgadywania, tego naprawa nie rusza: odrzucenie, plik nietknięty,
// znacznik zostaje, kopii obok nie ma.
TRIAL("Ustawienia: repair odmawia, gdy tekstu nie da się naprawić") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    std::error_code why;

    stdfs::remove(broken(), why);

    for (const std::string given : {"to nie jest JSON", "[1, 2, 3]", "{\"a\" 1}"}) {
        planted(given);

        ought(!reread(loop, one));

        const std::string said = outcome(loop, one.repair());

        ought(said.find("cannot be repaired") != std::string::npos);
        ought(one.damaged());
        same(text(), given);
        ought(!stdfs::exists(broken()));
    }
}

// Przywrócenie wbudowanych: oryginał obok, plik pusty, znacznik schodzi — klucze do usług też znikają,
// dlatego kopia.
TRIAL("Ustawienia: restore zostawia oryginał obok i zaczyna od wbudowanych") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    const std::string given = R"({"appearance": {"skin": "wieczor"}, "keys": {"tmdb": "tajne")";

    planted(given);

    ought(!reread(loop, one));

    // Zmiana z pamięci też schodzi: „wbudowane" znaczy wbudowane, a nie „wbudowane i to, co już
    // przestawiono".
    one.set("panel", "hidden", true);

    same(outcome(loop, one.restore()), std::string{});

    ought(!one.damaged());
    same(one.get<std::string>("appearance", "skin"), std::string{"twilight-dark"});
    same(one.get<bool>("panel", "hidden"), false);
    same(text(broken()), given);
    ought(narrowed());
    ought(inside() == parsed("{}"));

    std::error_code why;

    stdfs::remove(broken(), why);
}

// Znak BOM na początku nie jest uszkodzeniem: dekoder go przeskakuje, więc naprawa nie ma tu nic
// do roboty.
TRIAL("Ustawienia: BOM na początku pliku czyta się bez naprawy") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    planted("\xEF\xBB\xBF{\"appearance\": {\"skin\": \"wieczor\"}}");

    ought(reread(loop, one));
    ought(!one.damaged());
    same(one.get<std::string>("appearance", "skin"), std::string{"wieczor"});

    fresh(loop, one);
}
