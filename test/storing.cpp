#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/store.hpp"

#include <array>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "proving.hpp"

namespace {

namespace stdfs = std::filesystem;

// Warstwa dolna wchodzi przez chronione `lay()`, bo podaje ją **program**, a nie ktokolwiek
// z zewnątrz. Próba staje więc tam, gdzie stoją `Settings` i `Lang` — w podklasie. Gdyby `lay()`
// było publiczne, każdy kod w programie mógłby podmienić wartości domyślne w locie i `changed()`
// przestałoby cokolwiek znaczyć. Tak samo plik (`disk()`): przestawić go może tylko podklasa —
// dawniej każdy mógł podmienić plik ustawień bez `reset`.
class Kept : public twa::Store {
public:
    using twa::Store::Store;

    // Alias, a nie `using twa::Store::Reach;` — deklaracji using dla typu wyliczeniowego z części
    // chronionej MSVC nie przepuszcza (C2248), choć GCC i Clang tak.
    using Reach = twa::Store::Reach;
    using twa::Store::disk;
    using twa::Store::lay;
    using twa::Store::text;
};

// Osobny plik na każdą próbę. Licznik, a nie nazwa próby, bo nazwa jest po polsku i trafiłaby do
// ścieżki, a ścieżki w próbach mają być nudne.
stdfs::path nearby(std::string_view what) {
    static std::atomic<int> counted{0};

    return stdfs::temp_directory_path() /
           ("twa-magazyn-" + std::string{what} + '-' + std::to_string(counted.fetch_add(1)) +
            ".json");
}

std::string slurped(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    std::ostringstream held;

    held << input.rdbuf();

    return held.str();
}

constexpr const char* spare =
    R"({"panel":{"width":80,"rows":25,"sort":"name"},"log":{"level":"warned"}})";

}

// Cała reguła magazynu w jednej próbie: **warstwy się nie scalają**. Dolna daje wartość, górna
// ją przesłania, a plik dostaje samo odstępstwo. Bez tej ostatniej części zmiana wartości domyślnej
// w nowej wersji programu nie doszłaby do nikogo, kto raz zapisał ustawienia.
TRIAL("Magazyn: dolna warstwa daje wartość, górna ją przesłania, a plik trzyma samą różnicę") {
    const stdfs::path where = nearby("warstwy");

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    same(one.get<int>("panel", "width"), 80);

    one.set("panel", "width", 40);

    same(one.get<int>("panel", "width"), 40);
    same(one.plain<int>("panel", "width"), 80);

    one.disk().write().await();

    same(slurped(where), std::string{"{\n  \"panel\": {\n    \"width\": 40\n  }\n}\n"});

    stdfs::remove(where);
}

// `changed` odróżnia „człowiek to ruszył" od „program tak ma", a `reset` **zdejmuje odstępstwo**,
// zamiast wpisywać wartość domyślną — to nie to samo, bo wpisana przestałaby nadążać za programem.
TRIAL("Magazyn: changed pokazuje ruszone, a reset zdejmuje odstępstwo, nie wpisuje domyślne") {
    Kept one{nearby("ruszone"), twa::codecs::json()};

    one.lay(spare);

    ought(!one.changed("panel", "width"));
    ought(one.has("panel", "width"));

    one.set("panel", "width", 40);

    ought(one.changed("panel", "width"));
    ought(!one.changed("panel", "rows"));

    one.reset("panel", "width");

    ought(!one.changed("panel", "width"));
    same(one.get<int>("panel", "width"), 80);
}

TRIAL("Magazyn: reset bez argumentów zdejmuje wszystkie odstępstwa, a dolnej nie rusza") {
    Kept one{nearby("wszystkie"), twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);
    one.set("log", "level", "told");

    one.reset();

    ought(!one.changed("panel", "width"));
    ought(!one.changed("log", "level"));

    same(one.get<int>("panel", "width"), 80);
    same(one.get<std::string>("log", "level"), std::string{"warned"});
}

// Klucza nie ma w warstwie dolnej, czyli nie ma go w programie — to pomyłka programisty i ma boleć
// od razu. Komunikat nazywa klucz, bo inaczej trzeba by go szukać po całym drzewie.
TRIAL("Magazyn: klucz spoza dolnej warstwy rzuca, a has o nim milczy") {
    Kept one{nearby("nieznany"), twa::codecs::json()};

    one.lay(spare);

    ought(!one.has("panel", "nie-ma"));

    threw((void)one.get<int>("panel", "nie-ma"));
    threw((void)one.plain<int>("panel", "nie-ma"));

    // Zapisany klucz cudzy **jest** — to najpewniej ustawienie nowszej wersji programu i nie do
    // nas należy jego kasowanie. Wartości domyślnej jednak nie ma, więc `plain` dalej rzuca.
    one.set("panel", "nie-ma", 1);

    ought(one.has("panel", "nie-ma"));

    same(one.get<int>("panel", "nie-ma"), 1);

    threw((void)one.plain<int>("panel", "nie-ma"));
}

// **Plik pisze człowiek**, więc może w nim stać napis tam, gdzie ma być liczba. Taki wpis nie ma
// prawa wywrócić programu przy starcie — ustępuje wartości dolnej, tak jakby go nie było.
// Odczyt oddaje wartość i niczego nie zmienia; warstwę nakłada dopiero `take`, tam, gdzie magazyn
// się czyta. Nie-obiekt `take` odrzuca, zanim cokolwiek ruszy.
TRIAL("Magazyn: read oddaje warstwę, a nakłada ją dopiero take") {
    const stdfs::path where = nearby("wartosc");

    {
        std::ofstream out{where};

        out << R"({"panel":{"rows":3}})";
    }

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    const twa::Store::Disk& disk = one.disk();

    const talcite::json::Value layer = disk.read().await();

    same(one.get<int>("panel", "rows"), 25);
    ought(!one.changed("panel", "rows"));

    one.disk().take(layer);

    same(one.get<int>("panel", "rows"), 3);

    threw(one.disk().take(talcite::json::Value{42.0}));
    same(one.get<int>("panel", "rows"), 3);

    stdfs::remove(where);
}

// Liczba spoza `int` w pliku to zły kształt: ustępuje dolnej warstwie, zamiast przejść przez
// rzutowanie, które dla niej jest zachowaniem niezdefiniowanym.
TRIAL("Magazyn: liczba spoza int ustępuje dolnej, a graniczna przechodzi") {
    const stdfs::path where = nearby("zakres");

    {
        std::ofstream out{where};

        out << R"({"panel":{"width":1e10,"rows":-3e9,"sort":2147483647}})";
    }

    Kept one{where, twa::codecs::json()};

    one.lay(R"({"panel":{"width":80,"rows":25,"sort":1}})");

    one.disk().take(one.disk().read().await());

    same(one.get<int>("panel", "width"), 80);
    same(one.get<int>("panel", "rows"), 25);
    same(one.get<int>("panel", "sort"), 2147483647);

    stdfs::remove(where);
}

TRIAL("Magazyn: wartość złego typu w górnej warstwie ustępuje dolnej") {
    const stdfs::path where = nearby("typ");

    {
        std::ofstream out{where};

        out << R"({"panel":{"width":"duzo","rows":3}})";
    }

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.disk().take(one.disk().read().await());

    same(one.get<int>("panel", "width"), 80);
    same(one.get<int>("panel", "rows"), 3);

    // Klucz **jest** ruszony, choć wartości z niego nie da się wziąć — inaczej okno ustawień
    // pokazywałoby domyślną i cichcem nadpisałoby to, co człowiek wpisał ręcznie do pliku.
    ought(one.changed("panel", "width"));

    stdfs::remove(where);
}

// `text` istnieje wyłącznie po to, żeby `Lang` nie kopiował każdej etykiety programu przy każdym
// budowaniu ekranu. Wołanie o ten sam klucz musi oddać **ten sam** obiekt — ale sama ta równość
// niczego nie dowodzi: przechodzi ją także kod kopiujący napis do jednego wspólnego miejsca, i taka
// właśnie mutacja przeszła przez pierwszą wersję tej próby. Własnością, która o tym rozstrzyga,
// jest **dwa napisy trzymane naraz**: ekran trzyma odwołania do wielu etykiet jednocześnie, więc
// wspólne miejsce zamieniłoby je wszystkie w ostatnią pobraną.
TRIAL("Magazyn: worded oddaje odwołanie w dokument, a nie napis skądinąd") {
    Kept one{nearby("napis"), twa::codecs::json()};

    one.lay(spare);

    const std::array<std::string_view, 2> level{"log", "level"};
    const std::array<std::string_view, 2> sort{"panel", "sort"};

    const std::string& first = one.text(level, Kept::Reach::whole);
    const std::string& again = one.text(level, Kept::Reach::whole);
    const std::string& other = one.text(sort, Kept::Reach::whole);

    ought(&first == &again);
    ought(&first != &other);

    same(first, std::string{"warned"});
    same(other, std::string{"name"});

    one.set("log", "level", "told");

    same(one.text(level, Kept::Reach::whole), std::string{"told"});
    same(one.text(level, Kept::Reach::plain), std::string{"warned"});
}

// Wartość, która nie jest napisem, liczy się dla `text` jak brak — w górnej warstwie ustępuje
// dolnej, w dolnej rzuca. To jest ta sama reguła co przy `get`, tylko bez próby konwersji.
TRIAL("Magazyn: worded omija wartość, która napisem nie jest") {
    Kept one{nearby("nienapis"), twa::codecs::json()};

    one.lay(R"({"log":{"level":"warned","keep":1}})");

    one.set("log", "level", 5);

    const std::array<std::string_view, 2> level{"log", "level"};
    const std::array<std::string_view, 2> keep{"log", "keep"};

    same(one.text(level, Kept::Reach::whole), std::string{"warned"});

    threw((void)one.text(keep, Kept::Reach::whole));
}

// Droga bez członów nie skompiluje się wcale — pilnuje tego `static_assert`, a to mocniejsze niż
// jakakolwiek próba. Zostaje człon pusty, który da się wpisać z klawiatury i który w JSON-ie wolno
// zapisać; tu jest odrzucany tam, gdzie wchodzi, a nie tam, gdzie boli.
TRIAL("Magazyn: pusty człon nie jest drogą") {
    Kept one{nearby("pusty"), twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    ought(!one.has("panel", ""));
    ought(!one.changed(""));

    threw(one.set("panel", "", 1));
    threw((void)one.get<int>("panel", ""));

    one.reset("panel", "");

    same(one.get<int>("panel", "width"), 40);
}

// Po drodze może stać wartość, a nie gałąź — wtedy wygrywa nowy kształt, bo to on wie, czego chce.
TRIAL("Magazyn: wartość po drodze ustępuje gałęzi") {
    Kept one{nearby("galaz"), twa::codecs::json()};

    one.lay(spare);

    one.set("panel", 5);
    one.set("panel", "width", 40);

    same(one.get<int>("panel", "width"), 40);
}

TRIAL("Magazyn: wczytanie nakłada na górną warstwę, a nie zastępuje jej") {
    const stdfs::path where = nearby("naklada");

    {
        std::ofstream out{where};

        out << R"({"panel":{"width":60}})";
    }

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "rows", 3);
    one.set("panel", "width", 10);

    one.disk().take(one.disk().read().await());

    same(one.get<int>("panel", "width"), 60);
    same(one.get<int>("panel", "rows"), 3);

    stdfs::remove(where);
}

// Brak pliku to nie kłopot, tylko stan — i od pytania o niego jest `talcite::fs::kind`. Odczyt
// tego, czego nie ma, jest pomyłką wołającego i dlatego rzuca.
TRIAL("Magazyn: odczyt bez pliku rzuca i niczego nie rusza") {
    Kept one{nearby("brak"), twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    ought(!stdfs::exists(one.disk().where()));
    threw(one.disk().read().await());

    same(one.get<int>("panel", "width"), 40);
}

TRIAL("Magazyn: zepsuty plik rzuca i niczego nie rusza") {
    const stdfs::path where = nearby("zepsuty");

    {
        std::ofstream out{where};

        out << "{to nie jest json";
    }

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    ought(stdfs::exists(one.disk().where()));
    threw(one.disk().read().await());

    same(one.get<int>("panel", "width"), 40);

    stdfs::remove(where);
}

// Treść, która nie jest obiektem, jest zepsuciem: `items()` na napisie oddaje jedną parę z pustym
// kluczem, więc plik z samym `42` wstawiłby do dokumentu klucz `""` — ten sam, który `set` i `get`
// odrzucają wszędzie indziej. To samo dotyczy tekstu podanego do `lay()`.
TRIAL("Magazyn: treść, która nie jest obiektem, rzuca zamiast wstawić pusty klucz") {
    for (const char* what : {"42", "\"napis\"", "[1,2,3]", "true", ""}) {
        const stdfs::path where = nearby("nieobiekt");

        {
            std::ofstream out{where};

            out << what;
        }

        Kept one{where, twa::codecs::json()};

        one.set("panel", "width", 40);

        threw(one.disk().read().await());
        threw(one.lay(what));

        same(one.keys().size(), std::size_t{1});
        same(one.keys()[0], std::string{"panel.width"});

        stdfs::remove(where);
    }
}

// Wykaz jest do pokazania człowiekowi: same liście, obie warstwy razem, bez powtórzeń. Gałąź
// `panel` nie jest ustawieniem, a `panel.width` jest.
TRIAL("Magazyn: wykaz łączy obie warstwy, oddaje same liście i nie powtarza") {
    Kept one{nearby("wykaz"), twa::codecs::json()};

    one.lay(R"({"panel":{"width":80,"sort":"name"},"pusty":{}})");

    one.set("panel", "width", 40);
    one.set("nowe", "cos", 1);

    const std::vector<std::string> made = one.keys();

    same(made.size(), std::size_t{4});
    same(made[0], std::string{"nowe.cos"});
    same(made[1], std::string{"panel.sort"});
    same(made[2], std::string{"panel.width"});
    same(made[3], std::string{"pusty"});
}

TRIAL("Magazyn: usunięcie klucza zabiera po sobie puste gałęzie") {
    const stdfs::path where = nearby("sprzatanie");

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("log", "level", "told");
    one.set("panel", "width", 40);

    one.reset("log", "level");

    ought(!one.changed("log", "level"));

    one.disk().write().await();

    same(slurped(where), std::string{"{\n  \"panel\": {\n    \"width\": 40\n  }\n}\n"});

    stdfs::remove(where);
}

// Przestawienie na inny plik zostawia dokument nietknięty — `Lang` tak zmienia język i czyści
// warstwę osobno, przez `reset()`.
TRIAL("Magazyn: aim przestawia plik, a zawartości nie rusza") {
    const stdfs::path first = nearby("aim-pierwszy");
    const stdfs::path second = nearby("aim-drugi");

    Kept one{first, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    one.disk().where(second);

    same(one.get<int>("panel", "width"), 40);
    ought(one.disk().where() == second);
    ought(!stdfs::exists(one.disk().where()));

    one.disk().write().await();

    ought(!stdfs::exists(first));
    ought(stdfs::exists(second));

    stdfs::remove(second);
}

TRIAL("Magazyn: po zapisie nie zostaje plik obok") {
    const stdfs::path where = nearby("obok");

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    one.disk().write().await();

    stdfs::path beside = where;

    beside += ".new";

    ought(!stdfs::exists(beside));
    ought(stdfs::exists(where));

    Kept two{where, twa::codecs::json()};

    two.lay(spare);

    two.disk().take(two.disk().read().await());

    same(two.get<int>("panel", "width"), 40);

    stdfs::remove(where);
}

// Nieudanego przemianowania nie da się wywołać przerwaniem programu, ale da się katalogiem stojącym
// tam, gdzie ma stanąć plik. Zapis ma wtedy rzucić **i nie zostawić po sobie pliku obok**.
TRIAL("Magazyn: nieudany zapis nie zostawia pliku obok") {
    const stdfs::path where = nearby("nieudany");

    std::error_code why;

    stdfs::create_directories(where, why);

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    threw(one.disk().write().await());

    stdfs::path beside = where;

    beside += ".new";

    ought(!stdfs::exists(beside));

    stdfs::remove_all(where, why);
}

// Koder, który odmawia zapisu (napis, którego adapter nie przyjmie): odmowa przychodzi obietnicą, a nie
// wyjątkiem z samego wołania — okno, które zapisuje ustawienia, czeka na obietnicę i pokazuje kłopot.
// Pliku nie ma, bo zapis nie ruszył.
TRIAL("Magazyn: odmowa kodera to odmowa obietnicy, nie wyjątek z wołania") {
    class Refusing : public talcite::Codec<talcite::json::Value> {
    public:
        [[nodiscard]] std::string_view name() const override { return "refusing"; }

        [[nodiscard]] std::string decode(const talcite::Bytes& given, talcite::json::Value& into) override {
            return twa::codecs::json().provider().decode(given, into);
        }

        [[nodiscard]] std::string encode(const talcite::json::Value&, talcite::Bytes&) override { return "no"; }
    };

    const stdfs::path where = nearby("odmowa");

    Kept one{where, twa::codecs::Json{std::make_shared<Refusing>()}};

    one.lay(spare);

    one.set("panel", "width", 40);

    bool sync = false;
    std::optional<talcite::Promise<void>> written;

    try {
        written.emplace(one.disk().write());
    } catch (const std::exception&) {
        sync = true;
    }

    ought(!sync);
    ought(written.has_value());

    if (written) threw(written->await());

    std::error_code why;

    ought(!stdfs::exists(where, why));
}

// **Zapisy idą po kolei, w porządku wołań.** Czterdzieści zapisów puszczonych naraz, każdy z inną
// migawką: na dysku zostaje ostatnia, a żaden nie kończy się błędem. Bez kolejki przemianowania
// biegły w puli równolegle i wygrywał ten, który później doszedł do dysku — a na Windows drugie
// przemianowanie na ten sam plik dostawało odmowę.
TRIAL("Magazyn: zapisy idą po kolei i na dysku zostaje ostatni") {
    const stdfs::path where = nearby("kolejka");

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    std::vector<talcite::Promise<void>> writes;

    for (int width = 1; width <= 40; ++width) {
        one.set("panel", "width", width);

        writes.push_back(one.disk().write());
        writes.back().start();
    }

    for (talcite::Promise<void>& each : writes) each.await();

    Kept two{where, twa::codecs::json()};

    two.lay(spare);

    two.disk().take(two.disk().read().await());

    same(two.get<int>("panel", "width"), 40);

    stdfs::remove(where);
}

// Kolejka czeka na poprzedni zapis **jakkolwiek się skończył**: nieudany nie blokuje następnych.
TRIAL("Magazyn: nieudany zapis nie zatrzymuje następnego") {
    const stdfs::path where = nearby("po-nieudanym");

    std::error_code why;

    stdfs::create_directories(where, why);

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    threw(one.disk().write().await());

    stdfs::remove_all(where, why);

    one.disk().write().await();

    same(slurped(where).empty(), false);

    stdfs::remove(where);
}

// Odczyt katalogu **nie** zakłada — pytanie ma odpowiadać, a nie zmieniać świat.
TRIAL("Magazyn: odczyt nie zakłada katalogu") {
    const stdfs::path where =
        stdfs::temp_directory_path() / "twa-magazyn-odczyt" / "glebiej" / "settings.json";

    std::error_code why;

    stdfs::remove_all(where.parent_path().parent_path(), why);

    Kept one{where, twa::codecs::json()};

    ought(!stdfs::exists(one.disk().where()));
    threw(one.disk().read().await());
    ought(!stdfs::exists(where.parent_path()));

    stdfs::remove_all(where.parent_path().parent_path(), why);
}

TRIAL("Magazyn: katalog powstaje przy zapisie") {
    const stdfs::path where =
        stdfs::temp_directory_path() / "twa-magazyn-zapis" / "glebiej" / "settings.json";

    std::error_code why;

    stdfs::remove_all(where.parent_path().parent_path(), why);

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    one.disk().write().await();

    ought(stdfs::exists(where));

    stdfs::remove_all(where.parent_path().parent_path(), why);
}

#ifndef _WIN32

// Prawa mają sens tam, gdzie o dostępie rozstrzyga tryb pliku. Na Windows rozstrzyga lista
// kontroli dostępu katalogu i tej próby nie ma czego pytać.
TRIAL("Magazyn: zapisanego pliku nie czyta byle kto") {
    const stdfs::path where = nearby("prawa");

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    one.disk().write().await();

    struct stat told{};

    same(::stat(where.c_str(), &told), 0);
    same(told.st_mode & static_cast<::mode_t>(0077), static_cast<::mode_t>(0));

    stdfs::remove(where);
}

#endif

TRIAL("Magazyn: obiekt w pliku tam, gdzie stoi wartość, nie wywraca odczytu") {
    const stdfs::path where = nearby("ksztalt");

    {
        std::ofstream out{where};

        out << R"({"panel":{"width":{"x":1}},"log":"napis"})";
    }

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    one.disk().take(one.disk().read().await());

    same(one.get<int>("panel", "width"), 80);
    same(one.get<std::string>("log", "level"), std::string{"warned"});
}

// Bez dostawcy JSON magazyn nie ma czym czytać ani pisać: `read`, `write` i `lay` rzucają
// `Unbound`, a plik zostaje nietknięty — także katalog nad nim, bo kodowanie idzie przed
// założeniem katalogu. Dokument w pamięci działa dalej, bo do niego szew nie jest potrzebny.
TRIAL("Magazyn: bez dostawcy JSON dysk odmawia Unbound, a pamięć działa") {
    const stdfs::path where = nearby("bez-dostawcy");

    std::error_code why;

    stdfs::remove(where, why);

    Kept one{where};

    one.set("panel", "width", 40);

    same(one.get<int>("panel", "width"), 40);

    bool amiss = false;

    try {
        one.disk().write().await();
    } catch (const talcite::Unbound&) {
        amiss = true;
    }

    ought(amiss);
    ought(!stdfs::exists(one.disk().where()));

    amiss = false;

    try {
        one.lay(spare);
    } catch (const talcite::Unbound&) {
        amiss = true;
    }

    ought(amiss);

    std::ofstream{where, std::ios::binary} << "{}";

    amiss = false;

    try {
        one.disk().take(one.disk().read().await());
    } catch (const talcite::Unbound&) {
        amiss = true;
    }

    ought(amiss);

    stdfs::remove(where, why);
}
