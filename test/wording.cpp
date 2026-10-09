#include "twa/lang.hpp"
#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <optional>
#include <iterator>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/json.hpp"
#include "talcite/loop.hpp"
#include "twa/codecs.hpp"

#include "talcite/encoding.hpp"
#include "twa/paths.hpp"
#include "twa/store.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

namespace stdfs = std::filesystem;

using twa::Lang;

stdfs::path root() { return stdfs::path{__FILE__}.parent_path().parent_path(); }

// Dołączone tłumaczenie jako magazyn — plik czyta podklasa, bo `disk()` jest chronione, jak w `Lang`.
class Shipped : public twa::Store {
public:
    using twa::Store::Store;

    using twa::Store::disk;
};

// Odczyt języka doprowadzony do końca: warstwy wchodzą na pętli, więc próba stawia pętlę na ten
// jeden odczyt. Prawda, gdy jest angielski — jak dawny `read`, który oddawał bool.
bool spoken(Lang& one, std::string code) {
    talcite::Loop loop;

    return outcome(loop, one.read(std::move(code))).empty();
}

// Ten sam podstawiony katalog ustawień, co w `settling.cpp`; język wraca do domyślnego, pliki
// znikają poza dołączonym angielskim, który wraca z projektu — i dopiero wtedy próba stawia swoje.
Lang& fresh() {
    std::error_code why;

    for (const auto& file : stdfs::directory_iterator{Lang::where(), why})
        stdfs::remove(file.path(), why);

    stdfs::create_directories(Lang::where(), why);
    stdfs::copy_file(root() / "lang" / "en-US.json", Lang::where() / "en-US.json",
                     stdfs::copy_options::overwrite_existing, why);

    Lang& one = Lang::instance();

    ought(spoken(one, "en-US"));

    return one;
}

void planted(std::string_view code, std::string_view what) {
    std::error_code why;

    stdfs::create_directories(Lang::where(), why);

    std::ofstream output{Lang::where() / (std::string{code} + ".json"), std::ios::binary};

    output << what;
}

}

TRIAL("Język: angielski od urodzenia") {
    Lang& one = fresh();

    same(one.code(), std::string{"en-US"});
    same(one.get("menu", "file", "text"), std::string{"File"});
    same(one.get("legend", "quit"), std::string{"Quit"});
}

TRIAL("Język: plik nakłada klucz po kluczu, reszta zostaje po angielsku") {
    Lang& one = fresh();

    planted("pl-PL", R"({"menu":{"file":{"text":"Plik"}}})");

    ought(spoken(one, "pl-PL"));

    same(one.code(), std::string{"pl-PL"});
    same(one.get("menu", "file", "text"), std::string{"Plik"});
    same(one.get("menu", "left", "text"), std::string{"Left"});
}

TRIAL("Język: plain jest zawsze angielski") {
    Lang& one = fresh();

    planted("pl-PL", R"({"menu":{"file":{"text":"Plik"}}})");

    ought(spoken(one, "pl-PL"));

    same(one.plain("menu", "file", "text"), std::string{"File"});
}

TRIAL("Język: klucz spoza angielskiego rzuca") {
    Lang& one = fresh();

    threw((void)one.get("menu", "nie-ma", "text"));
    threw((void)one.plain("nie-ma"));
}

TRIAL("Język: wartość, która nie jest napisem, ustępuje angielskiemu") {
    Lang& one = fresh();

    planted("pl-PL", R"({"menu":{"file":{"text":5},"left":{"text":{"x":1}}}})");

    ought(spoken(one, "pl-PL"));

    same(one.get("menu", "file", "text"), std::string{"File"});
    same(one.get("menu", "left", "text"), std::string{"Left"});
}

// `read` mówi o angielskim, nie o wybranym: fałsz znaczy „nie ma czym mówić". Język bez pliku
// zostawia angielski, a `code` to zdradza.
TRIAL("Język: kod bez pliku zostawia angielski, a read dalej oddaje prawdę") {
    Lang& one = fresh();

    ought(spoken(one, "xx-XX"));

    same(one.code(), std::string{"en-US"});
    same(one.get("menu", "file", "text"), std::string{"File"});
}

TRIAL("Język: zepsuty plik zostawia angielski") {
    Lang& one = fresh();

    planted("pl-PL", "{to nie jest json");

    ought(spoken(one, "pl-PL"));

    same(one.code(), std::string{"en-US"});

    // Poprawny JSON, który nie jest obiektem, też jest zepsuciem, nie treścią.
    planted("pl-PL", "42");

    ought(spoken(one, "pl-PL"));

    same(one.code(), std::string{"en-US"});
    same(one.get("menu", "file", "text"), std::string{"File"});
}

// Bez pliku angielskiego `read` odrzuca i **niczego nie rusza**: zostaje słownik sprzed wołania,
// razem z kodem — tak działa zmiana języka w działającym programie, gdy ktoś zdjął angielski. Tak
// samo przy angielskim zepsutym. Na starcie „słownik sprzed” jest pusty i start kończy się
// komunikatem (próba w `running.cpp`).
TRIAL("Język: bez en-US read odrzuca i niczego nie zmienia") {
    Lang& one = fresh();

    planted("pl-PL", R"({"menu":{"file":{"text":"Plik"}}})");

    ought(spoken(one, "pl-PL"));

    std::error_code why;

    stdfs::remove(Lang::where() / "en-US.json", why);

    planted("de-DE", R"({"menu":{"file":{"text":"Datei"}}})");

    {
        talcite::Loop loop;

        const std::string said = outcome(loop, one.read("de-DE"));

        ought(said.find("Cannot load the language file:") == 0);
        ought(said.find("en-US.json") != std::string::npos);
    }

    same(Lang::all().await().size(), std::size_t{2});

    same(one.code(), std::string{"pl-PL"});
    same(one.get("menu", "file", "text"), std::string{"Plik"});
    same(one.get("menu", "left", "text"), std::string{"Left"});

    planted("en-US", "{zepsuty");

    ought(!spoken(one, "de-DE"));

    same(one.code(), std::string{"pl-PL"});
    same(one.get("menu", "file", "text"), std::string{"Plik"});
    same(one.plain("menu", "file", "text"), std::string{"File"});

    // Angielski wraca, bo `Lang` jest jeden na cały program i kolejne próby go potrzebują.
    (void)fresh();
}

TRIAL("Język: wykaz to en-US na czele i pliki po alfabecie") {
    Lang& one = fresh();

    planted("pl-PL", R"({})");
    planted("de-DE", R"({})");

    const std::vector<std::string> all = Lang::all().await();

    same(all.size(), std::size_t{3});
    same(all[0], std::string{"en-US"});
    same(all[1], std::string{"de-DE"});
    same(all[2], std::string{"pl-PL"});
}

TRIAL("Język: dołączone tłumaczenia mają tylko klucze, które angielski zna") {
    Lang& one = fresh();

    std::error_code why;

    int seen = 0;

    for (const auto& file : stdfs::directory_iterator{root() / "lang", why}) {
        if (file.path().extension() != ".json") continue;

        Shipped shipped{file.path(), twa::codecs::json()};

        shipped.disk().take(shipped.disk().read().await());

        // `plain` rzuca na klucz spoza angielskiego, więc każdy klucz tłumaczenia musi przez nie
        // przejść — literówka w dołączonym pliku nie ma prawa przejść niezauważona.
        // Klucze mają dwa albo trzy człony (`menu.file`, `panel.rescan.key`) — więcej nikt nie
        // pisze, a `plain` bierze człony jako osobne argumenty.
        for (const std::string& key : shipped.keys()) {
            const std::size_t first = key.find('.');

            ought(first != std::string::npos);

            const std::size_t second = key.find('.', first + 1);

            if (second == std::string::npos)
                (void)one.plain(key.substr(0, first), key.substr(first + 1));
            else
                (void)one.plain(key.substr(0, first), key.substr(first + 1, second - first - 1),
                                key.substr(second + 1));
        }

        ++seen;
    }

    ought(seen > 0);
}

// Dołączone pliki leżą obok programu, jak `/usr/share/mc` obok `mc`; katalog użytkownika je
// przykrywa. Próba pisze obok własnego pliku wykonywalnego — to katalog budowania, wolno.
TRIAL("Język: plik obok programu liczy się, a plik użytkownika go przykrywa") {
    Lang& one = fresh();

    const stdfs::path beside = twa::paths::shipped();

    ought(!beside.empty());

    std::error_code why;

    stdfs::create_directories(beside / "lang", why);

    {
        std::ofstream output{beside / "lang" / "de-DE.json", std::ios::binary};

        output << R"({"menu":{"file":{"text":"Datei"}}})";
    }

    const std::vector<std::string> all = Lang::all().await();

    ought(std::find(all.begin(), all.end(), "de-DE") != all.end());

    ought(spoken(one, "de-DE"));
    same(one.code(), std::string{"de-DE"});
    same(one.get("menu", "file", "text"), std::string{"Datei"});

    planted("de-DE", R"({"menu":{"file":{"text":"Akte"}}})");

    ought(spoken(one, "de-DE"));
    same(one.get("menu", "file", "text"), std::string{"Akte"});
    same(Lang::all().await().size(), std::size_t{2});

    stdfs::remove_all(beside / "lang", why);
}

// **Litera aktywna jest częścią tłumaczenia**, nie kodu — po polsku to inna litera niż po
// angielsku. Dwie rzeczy muszą się przy tym zgadzać i obie łatwo zepsuć, dodając wiersz do pliku:
// litera ma **stać w swoim napisie** (inaczej talcite nie ma czego podkreślić) i ma być **różna
// w obrębie jednego menu** (inaczej dwie pozycje odpowiadają na ten sam klawisz, a odpowie
// pierwsza). Próba czyta pliki wprost, bo pyta o **wszystkie** dołączone języki, a `Lang` trzyma
// naraz jeden.
TRIAL("Język: litera aktywna stoi w swoim napisie i nie powtarza się w menu") {
    std::error_code why;

    int seen = 0;

    for (const auto& file : stdfs::directory_iterator{root() / "lang", why}) {
        if (file.path().extension() != ".json") continue;

        std::ifstream input{file.path(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        const talcite::json::Value doc = twa::codecs::json().decoded(talcite::bytes(text));

        ought(doc.object() != nullptr);

        const std::string named = talcite::fs::to_string(file.path().stem());

        // Każda sekcja, której wpisy mają `text` i `key`, jest jednym zbiorem liter — tak jak
        // w menu, w którym te wpisy stoją obok siebie.
        for (const auto& [section, inside] : *doc.object()) {
            if (inside.object() == nullptr) continue;

            std::vector<char32_t> letters;

            for (const auto& [key, one] : *inside.object()) {
                const talcite::json::Value* texted = talcite::json::member(one, "text");
                const talcite::json::Value* keyed = talcite::json::member(one, "key");

                if (texted == nullptr || keyed == nullptr) continue;

                const std::string text = *texted->string();
                const std::string said = *keyed->string();

                if (said.empty()) continue;

                std::size_t at = 0;

                const char32_t letter = talcite::utf8::decode(said, at);

                if (at != said.size())
                    ::proving::fell(__FILE__, __LINE__,
                                    named + ": " + section + "." + key + " — litera aktywna to " +
                                        said + ", a ma być jednym znakiem");

                std::size_t where = 0;
                bool found = false;

                while (where < text.size())
                    if (talcite::utf8::decode(text, where) == letter) { found = true; break; }

                if (!found)
                    ::proving::fell(__FILE__, __LINE__,
                                    named + ": " + section + "." + key + " — litery " + said +
                                        " nie ma w napisie \"" + text + "\"");

                for (const char32_t one : letters)
                    if (one == letter)
                        ::proving::fell(__FILE__, __LINE__,
                                        named + ": " + section + "." + key + " — litera " + said +
                                            " już zajęta w tej samej sekcji");

                letters.push_back(letter);
            }
        }

        ++seen;
    }

    ought(seen >= 2);
}

// Wstawianie w napis: każde `{}` bierze po kolei jedną wartość, od lewej. Klamry w samej wartości
// — ścieżka może je mieć — zostają, a następna wartość idzie w następne miejsce napisu.
TRIAL("Język: filled wstawia wartości po kolei i nie szuka miejsc we wstawionym") {
    same(twa::filled("Cannot open {}", {"a.txt"}), std::string{"Cannot open a.txt"});
    same(twa::filled("{} · {}", {"Movie", "1995"}), std::string{"Movie · 1995"});
    same(twa::filled("{} of {}", {"x{}y", "3"}), std::string{"x{}y of 3"});
    same(twa::filled("{} and {}", {"one"}), std::string{"one and {}"});
    same(twa::filled("plain", {"lost"}), std::string{"plain"});
    same(twa::filled("{}{}", {"", "b"}), std::string{"b"});
}

// Wpis skrótu to jeden klawisz albo kilka po przecinku ze spacją (C2, cyrylica obok łaciny). Część
// krzywa albo pusta unieważnia cały wpis; podpowiedź pokazuje pierwszy, a działa każdy — także
// z wielką literą cyrylicy, bo `alike` składa wielkość i poza ASCII.
TRIAL("Język: skrót z kilku klawiszy czyta się w całości albo wcale") {
    const talcite::ui::Mods alt{.alt = true};

    const std::vector<talcite::ui::Key> two = twa::keys_from("Alt+K, Alt+\xd0\x9b");

    same(two.size(), std::size_t{2});
    ought(two.size() == 2 && two[0] == talcite::ui::Key{U'k', alt} && two[1] == talcite::ui::Key{U'л', alt});

    same(twa::keys_from("Ctrl+Z").size(), std::size_t{1});

    // Separator to przecinek ze spacją, więc sam przecinek może być klawiszem.
    same(twa::keys_from("Ctrl+,").size(), std::size_t{1});
    same(twa::keys_from("Ctrl+,, Alt+K").size(), std::size_t{2});

    for (const char* bad : {"", "Alt+K,", "Alt+K, ", "Alt+K,Alt+L", "Alt+K, Foo", ", Alt+K", "Alt+K, , Alt+L"})
        ought(twa::keys_from(bad).empty());

    same(twa::key_shown("Alt+K, Alt+\xd0\x9b"), std::string{"Alt+K"});
    same(twa::key_shown("alt+u"), std::string{"Alt+U"});
    same(twa::key_shown("Alt+K, Foo"), std::string{});

    ought(twa::struck("Alt+K, Alt+\xd0\x9b", talcite::ui::Key{U'k', alt}));
    ought(twa::struck("Alt+K, Alt+\xd0\x9b", talcite::ui::Key{U'л', alt}));
    ought(twa::struck("Alt+K, Alt+\xd0\x9b", talcite::ui::Key{U'Л', talcite::ui::Mods{.alt = true, .shift = true}}));
    ought(!twa::struck("Alt+K, Alt+\xd0\x9b", talcite::ui::Key{U'к', alt}));
    ought(!twa::struck("Alt+K, Alt+\xd0\x9b", talcite::ui::Key{U'k'}));
    ought(!twa::struck("Alt+K, Foo", talcite::ui::Key{U'k', alt}));

    // Koreański (C3): przy włączonym IME terminal przysyła jamo z tego samego klawisza — ㅊ z C.
    const std::vector<talcite::ui::Key> jamo = twa::keys_from("Alt+C, Alt+\xe3\x85\x8a");

    ought(jamo.size() == 2 && jamo[1] == talcite::ui::Key{U'\u314A', alt});
    ought(twa::struck("Alt+C, Alt+\xe3\x85\x8a", talcite::ui::Key{U'\u314A', alt}));
    ought(twa::struck("Alt+C, Alt+\xe3\x85\x8a", talcite::ui::Key{U'c', alt}));
    ought(!twa::struck("Alt+C, Alt+\xe3\x85\x8a", talcite::ui::Key{U'\u3145', alt}));
}

// Skróty własne twa w plikach języków (`shortcut`): każdy się czyta, w jednym języku żaden się nie
// powtarza i żaden z Altem nie leży na literze, którą w danym języku daje AltGr (`meta.altgr`) — na
// polskim układzie prawy Alt z C to „ć", nie skrót. Sam Ctrl AltGr-a nie udaje: Ctrl+Z to nie „ż".
// Zderzenie ze stałymi klawiszami MC sprawdza się zachowaniem, w próbach ekranu: skrót, który trafi
// w klawisz MC, po prostu nie działa.
TRIAL("Język: skróty w każdym pliku języka się czytają, nie powtarzają i omijają AltGr") {
    std::size_t files = 0;

    for (const auto& file : stdfs::directory_iterator{root() / "lang"}) {
        if (file.path().extension() != ".json") continue;

        ++files;

        std::ifstream input{file.path(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        const talcite::json::Value whole = twa::codecs::json().decoded(talcite::bytes(text));

        ought(whole.object() != nullptr);

        if (whole.object() == nullptr) continue;

        std::u32string altgr;

        std::vector<talcite::ui::Key> seen;

        const std::function<void(const talcite::json::Value&)> walked = [&](const talcite::json::Value& one) {
            const talcite::json::Object* members = one.object();

            if (members == nullptr) return;

            for (const talcite::json::Member& member : *members) {
                if (member.name == "shortcut" && member.value.string() != nullptr) {
                    const std::vector<talcite::ui::Key> keys = twa::keys_from(*member.value.string());

                    ought(!keys.empty());

                    for (const talcite::ui::Key key : keys) {
                        for (const talcite::ui::Key other : seen) ought(!talcite::ui::alike(key, other));

                        ought(key.letter() == 0 || !key.mods().alt || altgr.find(key.letter()) == std::u32string::npos);

                        seen.push_back(key);
                    }
                }

                walked(member.value);
            }
        };

        for (const talcite::json::Member& member : *whole.object())
            if (member.name == "meta" && member.value.object() != nullptr)
                for (const talcite::json::Member& inner : *member.value.object())
                    if (inner.name == "altgr" && inner.value.string() != nullptr)
                        for (std::size_t at = 0; at < inner.value.string()->size();)
                            altgr.push_back(talcite::utf8::decode(*inner.value.string(), at));

        walked(whole);

        ought(!seen.empty());
    }

    ought(files >= 2);
}

// **Tłumaczenie jest pełne** (C1). Brakujący klucz nie wywraca programu — wychodzi po cichu
// angielski — i dlatego trzeba go szukać tu: każdy dołączony plik ma każdy klucz angielskiego,
// a każdy napis tyle samo miejsc na wartości (`{}`), co angielski. Inaczej wstawianie zgubiłoby
// liczbę albo nazwę pliku, a ekran tego nie pokaże, dopóki nie trafi się właściwa chwila.
TRIAL("Język: dołączone tłumaczenia są pełne i mają te same miejsca na wartości") {
    const auto read = [](const stdfs::path& where) {
        std::ifstream input{where, std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        return twa::codecs::json().decoded(talcite::bytes(text));
    };

    const talcite::json::Value english = read(root() / "lang" / "en-US.json");

    std::size_t files = 0;

    for (const auto& file : stdfs::directory_iterator{root() / "lang"}) {
        if (file.path().extension() != ".json") continue;

        ++files;

        const talcite::json::Value other = read(file.path());
        const std::string named = talcite::fs::to_string(file.path().stem());

        const std::function<void(const talcite::json::Value&, const talcite::json::Value*, const std::string&)> compared =
            [&](const talcite::json::Value& base, const talcite::json::Value* mine, const std::string& road) {
                if (mine == nullptr) {
                    ::proving::fell(__FILE__, __LINE__, named + ": brak " + road);

                    return;
                }

                if (const talcite::json::Object* members = base.object(); members != nullptr) {
                    for (const talcite::json::Member& member : *members)
                        compared(member.value, talcite::json::member(*mine, member.name),
                                 road.empty() ? member.name : road + "." + member.name);

                    return;
                }

                if (base.string() == nullptr) return;

                if (mine->string() == nullptr) {
                    ::proving::fell(__FILE__, __LINE__, named + ": " + road + " nie jest napisem");

                    return;
                }

                const auto holes = [](const std::string& said) {
                    std::size_t made = 0;

                    for (std::size_t at = said.find("{}"); at != std::string::npos; at = said.find("{}", at + 2)) ++made;

                    return made;
                };

                if (holes(*base.string()) != holes(*mine->string()))
                    ::proving::fell(__FILE__, __LINE__, named + ": " + road + " ma inną liczbę {} niż angielski");
            };

        compared(english, &other, "");
    }

    ought(files >= 14);
}

// Nazwa języka we własnym języku idzie z pliku (`meta.name`); plik bez niej daje pusty napis,
// a wykaz idzie w porządku `all`.
TRIAL("Język: wykaz z nazwami bierze meta.name każdego pliku") {
    fresh();

    planted("xx-XX", R"({"menu": {"quit": "Raus"}})");
    planted("yy-YY", R"({"meta": {"name": "Ypsilon"}})");

    const std::vector<twa::Spoken> made = Lang::named().await();

    std::error_code why;

    stdfs::remove(Lang::where() / "xx-XX.json", why);
    stdfs::remove(Lang::where() / "yy-YY.json", why);

    const auto found = [&made](std::string_view code) -> const twa::Spoken* {
        for (const twa::Spoken& one : made)
            if (one.code == code) return &one;

        return nullptr;
    };

    ought(!made.empty());
    same(made.front().code, std::string{"en-US"});
    same(made.front().name, std::string{"English"});

    ought(found("xx-XX") != nullptr);
    same(found("xx-XX")->name, std::string{});

    ought(found("yy-YY") != nullptr);
    same(found("yy-YY")->name, std::string{"Ypsilon"});
}
