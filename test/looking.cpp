#include "twa/skins.hpp"
#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"

#include <cstdint>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/json.hpp"
#include "twa/codecs.hpp"

#include "talcite/skin.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

namespace stdfs = std::filesystem;

using talcite::Color;
using talcite::Colors;
using talcite::Style;
namespace skins = twa::skins;

// Katalog skórek stoi pod tym samym podstawionym katalogiem ustawień, co w `settling.cpp` — ten
// sam obiekt statyczny podstawia środowisko dla obu, zanim ruszy pierwsza próba. Skórki nie mają
// egzemplarza ani ustawień, więc sprzątać trzeba tylko po dysku.
void fresh() {
    std::error_code why;

    for (const auto& file : stdfs::directory_iterator{skins::where(), why})
        stdfs::remove(file.path(), why);
}

stdfs::path root() { return stdfs::path{__FILE__}.parent_path().parent_path(); }

void planted(std::string_view name, std::string_view what) {
    std::error_code why;

    stdfs::create_directories(skins::where(), why);

    std::ofstream output{skins::where() / (std::string{name} + ".json"), std::ios::binary};

    output << what;
}

Color solid(int red, int green, int blue) {
    Color made;

    made.transparent = false;
    made.red = static_cast<std::uint8_t>(red);
    made.green = static_cast<std::uint8_t>(green);
    made.blue = static_cast<std::uint8_t>(blue);

    return made;
}

}

// Wykaz liczy się przy każdym wołaniu, a nie raz do pamięci — i to jest cała różnica wobec dawnego
// singletona z `read()`. Plik wrzucony do katalogu widać **bez żadnego dodatkowego wołania**, więc
// Opcje z otwartą listą nie mogą pokazywać nieprawdy.
TRIAL("Wygląd: wykaz widzi plik od razu, wbudowana stoi na czele, reszta po alfabecie") {
    fresh();

    same(skins::all().await().size(), std::size_t{1});
    same(skins::all().await().front(), std::string{"mono"});

    planted("zmierzch", R"({"styles":{}})");
    planted("brzask", R"({"styles":{}})");

    const std::vector<std::string> all = skins::all().await();

    same(all.size(), std::size_t{3});
    same(all[0], std::string{"mono"});
    same(all[1], std::string{"brzask"});
    same(all[2], std::string{"zmierzch"});
}

// Dawne `set()` na „nie ma takiej nazwy" i na „plik jest do wyrzucenia" oddawało ten sam fałsz.
// Teraz rzuca, a komunikat nazywa plik — bo to Opcje mają powiedzieć człowiekowi, że jego plik
// jest do poprawy, i nie da się tego zrobić z boola.
TRIAL("Wygląd: read rzuca na brak pliku i na plik zepsuty") {
    fresh();

    threw((void)skins::read("nie-ma-takiej").await());

    planted("zepsuta", "{to nie jest json");

    threw((void)skins::read("zepsuta").await());

    planted("nieobiekt", "42");

    threw((void)skins::read("nieobiekt").await());
}

// Wbudowana nie ma pliku i zawieść nie może — to jedyna nazwa, dla której brak pliku nie jest
// kłopotem, tylko normą.
TRIAL("Wygląd: wbudowana czyta się bez pliku i rysuje bez barw, a z unicode też umie") {
    fresh();

    talcite::ui::Skin made = skins::read("mono").await();

    same(made.lines(talcite::ui::Border::thin).across, U'-');
    same(made.lines(talcite::ui::Border::twin).upright, U'#');
    same(made.glyph("talcite.scroll.up"), U'^');

    made.unicode(true);

    same(made.lines(talcite::ui::Border::thin).across, U'─');
    same(made.glyph("talcite.scroll.up"), U'▲');

    made.colors(Colors::rgb);

    ought(made.style("talcite.normal").background.transparent);
    ought(made.style("talcite.legend.tag").reverse);
}

// Wbudowana bez dysku: `plain` nie czyta niczego, więc plik o nazwie wbudowanej jej nie zmienia —
// ten przykrywa ją dopiero przez `read("mono")`. Skórkę z ustawień wybiera program (próba
// w `running.cpp`), Skórki ustawień nie znają.
TRIAL("Wygląd: plain to wbudowana, bez dysku, nawet gdy leży plik mono") {
    fresh();

    planted("mono", R"({"styles":{"twa.normal":{"foreground":"brightred"}}})");

    talcite::ui::Skin made = skins::plain();

    made.colors(Colors::rgb);

    ought(made.style("talcite.normal").foreground.transparent);

    talcite::ui::Skin read = skins::read("mono").await();

    read.colors(Colors::rgb);

    same(read.style("talcite.normal").foreground, solid(255, 0, 0));

    fresh();
}

TRIAL("Wygląd: rola pod twa. jest widoczna także pod nazwą, której szuka biblioteka") {
    fresh();

    planted("proba", R"({"styles":{"twa.list.focus":{"foreground":"brightred","background":"blue"}}})");

    const talcite::ui::Skin made = skins::read("proba").await();

    same(made.style("talcite.list.focus").foreground, solid(255, 0, 0));
    same(made.style("talcite.list.focus").background, solid(0, 0, 128));
    same(made.style("twa.list.focus").foreground, solid(255, 0, 0));
}

TRIAL("Wygląd: barwa w każdej pisowni z Midnight Commandera") {
    fresh();

    planted("barwy", R"({"styles":{
        "twa.a": {"foreground": "color196"},
        "twa.b": {"foreground": "rgb500"},
        "twa.c": {"foreground": "gray23"},
        "twa.d": {"foreground": "#f00"},
        "twa.e": {"foreground": "#ff0000"},
        "twa.f": {"foreground": "default", "background": "white"},
        "twa.g": {"foreground": "color7"},
        "twa.h": {"foreground": "color232"}}})");

    const talcite::ui::Skin made = skins::read("barwy").await();

    same(made.style("twa.a").foreground, solid(255, 0, 0));
    same(made.style("twa.b").foreground, solid(255, 0, 0));
    same(made.style("twa.c").foreground, solid(238, 238, 238));
    same(made.style("twa.d").foreground, solid(255, 0, 0));
    same(made.style("twa.e").foreground, solid(255, 0, 0));
    ought(made.style("twa.f").foreground.transparent);
    same(made.style("twa.f").background, solid(255, 255, 255));
    same(made.style("twa.g").foreground, solid(192, 192, 192));
    same(made.style("twa.h").foreground, solid(8, 8, 8));
}

TRIAL("Wygląd: atrybuty słowami z Style") {
    fresh();

    planted("cechy", R"({"styles":{"twa.x":{"bold":true,"under":true,"italic":true,"faint":true,
        "reverse":true,"crossed":true}}})");

    const Style got = skins::read("cechy").await().style("twa.x");

    ought(got.bold && got.under && got.italic && got.faint && got.reverse && got.crossed);
    ought(got.foreground.transparent && got.background.transparent);
}

TRIAL("Wygląd: nieznana barwa pomija rolę, nie plik") {
    fresh();

    planted("zla", R"({"styles":{"twa.list.focus":{"foreground":"purpura"},"twa.x":{"foreground":"white"}}})");

    const talcite::ui::Skin made = skins::read("zla").await();

    // Rola z nieznaną barwą zostaje wbudowana talcite — odwrócenie, bez barw.
    ought(made.style("talcite.list.focus").reverse);
    ought(made.style("talcite.list.focus").foreground.transparent);
    same(made.style("twa.x").foreground, solid(255, 255, 255));
}

TRIAL("Wygląd: warianty po poziomach — najwyższy nieprzekraczający") {
    fresh();

    planted("poziomy", R"({"styles":{"twa.x":{"16":{"foreground":"red"},"rgb":{"foreground":"#123456"}}}})");

    talcite::ui::Skin made = skins::read("poziomy").await();

    made.colors(Colors::ansi);
    same(made.style("twa.x").foreground, solid(128, 0, 0));

    made.colors(Colors::palette);
    same(made.style("twa.x").foreground, solid(128, 0, 0));

    made.colors(Colors::rgb);
    same(made.style("twa.x").foreground, solid(0x12, 0x34, 0x56));

    // Na mono nie ma wariantu i rola obca nie ma wbudowanej — pusty styl.
    made.colors(Colors::mono);
    same(made.style("twa.x"), Style{});
}

TRIAL("Wygląd: znak z wersją ASCII i unicode") {
    fresh();

    planted("znaki", R"({"glyphs":{"twa.line.thin.across":{"ascii":"-","unicode":"═"},
        "twa.scroll.up":"^"}})");

    talcite::ui::Skin made = skins::read("znaki").await();

    same(made.glyph("talcite.line.thin.across"), U'-');
    same(made.glyph("talcite.scroll.up"), U'^');

    made.unicode(true);

    same(made.glyph("talcite.line.thin.across"), U'═');
    same(made.lines(talcite::ui::Border::thin).across, U'═');
    same(made.glyph("talcite.scroll.up"), U'^');
}

TRIAL("Wygląd: znak dłuższy niż jeden nie wchodzi, a zapasem jest mono") {
    fresh();

    planted("dlugi", R"({"glyphs":{"twa.scroll.up":"^^"}})");

    talcite::ui::Skin made = skins::read("dlugi").await();

    // Odrzucony znak spada na warstwę spodnią, czyli na `mono` — **nie** na wbudowaną talcite,
    // która na tym poziomie oddałaby U+25B2, czyli znak unicode na terminalu bez unicode.
    same(made.glyph("talcite.scroll.up"), U'^');

    made.unicode(true);

    same(made.glyph("talcite.scroll.up"), U'▲');
}

// Ta sama nazwa to ta sama skórka, tyle że z pliku użytkownika zamiast z programu — więc wykaz ma
// ją raz, a czytanie bierze plik.
TRIAL("Wygląd: plik użytkownika o nazwie wbudowanej przykrywa ją, a wykaz ma ją raz") {
    fresh();

    planted("mono", R"({"styles":{"twa.normal":{"foreground":"brightred"}}})");

    same(skins::all().await().size(), std::size_t{1});

    same(skins::read("mono").await().style("talcite.normal").foreground, solid(255, 0, 0));

    std::error_code why;

    stdfs::remove(skins::where() / "mono.json", why);

    ought(skins::read("mono").await().style("talcite.normal").foreground.transparent);
}

// Domyślna `twilight-dark` jest plikiem jak każda inna — w pamięci siedzi tylko wybrana skórka,
// a bez pliku program zostaje przy wbudowanej czarno-białej.
TRIAL("Wygląd: dołączona twilight-dark ma ASCII dla każdego znaku i trzy poziomy barw dla tła") {
    fresh();

    threw((void)skins::read("twilight-dark").await());

    shipped("twilight-dark");

    talcite::ui::Skin made = skins::read("twilight-dark").await();

    same(made.lines(talcite::ui::Border::thin).across, U'-');
    same(made.lines(talcite::ui::Border::twin).upright, U'#');
    same(made.glyph("talcite.scroll.up"), U'^');

    made.unicode(true);

    same(made.lines(talcite::ui::Border::thin).across, U'─');

    made.colors(Colors::ansi);
    same(made.style("talcite.normal").background, solid(0, 0, 0));

    made.colors(Colors::palette);
    same(made.style("talcite.normal").background, solid(28, 28, 28));

    made.colors(Colors::rgb);
    same(made.style("talcite.normal").background, solid(0x1e, 0x20, 0x30));
}

// **Jedna tonacja w twilight-dark** (U2): komunikaty i lista sekcji stoją na tle okna, przyciski
// i wybory na odcień jaśniejszym polu, a nie na jasnoszarym, którego kolor jest kolorem tekstu.
// Zaznaczenie zostaje fioletowe, błąd — czerwony.
TRIAL("Wygląd: twilight-dark ma ciemne komunikaty i kontrolki, zaznaczenie fioletowe") {
    fresh();

    shipped("twilight-dark");

    talcite::ui::Skin made = skins::read("twilight-dark").await();

    made.colors(Colors::rgb);

    const Color window = made.style("twa.normal").background;
    const Color raised = solid(0x2a, 0x2d, 0x45);

    same(made.style("twa.message").background, window);
    same(made.style("twa.message.text").background, window);
    same(made.style("twa.list").background, window);
    same(made.style("twa.tick").background, window);
    same(made.style("twa.button").background, raised);
    same(made.style("twa.select").background, raised);
    same(made.style("twa.menu").background, raised);
    same(made.style("twa.button.key").foreground, solid(0xf0, 0xb4, 0x5e));
    same(made.style("twa.button.focus").background, solid(0x6d, 0x3f, 0xa0));
    same(made.style("twa.error").background, solid(0x7a, 0x2e, 0x3d));

    made.colors(Colors::palette);

    same(made.style("twa.message").background, made.style("twa.normal").background);
}

// Warstwa spodnia to `mono`, tak samo jak wartości wbudowane leżą pod plikiem ustawień. Rozstrzyga
// o tym rola, w której `mono` i wbudowana talcite mówią **coś przeciwnego**: dla paska klawiszy
// talcite odwraca napis, a `mono` odwraca numer — i rację ma `mono`, bo tak robi Midnight Commander.
// Gdyby zapasem była dalej talcite, ta próba pokazałaby odwrotność.
TRIAL("Wygląd: pod każdą skórką leży mono, a nie wbudowana talcite") {
    fresh();

    planted("niepelna", R"({"styles":{"twa.normal":{"foreground":"white"}}})");

    talcite::ui::Skin made = skins::read("niepelna").await();

    made.colors(Colors::rgb);

    ought(made.style("talcite.legend.tag").reverse);
    ought(!made.style("talcite.legend.text").reverse);

    // **Także na terminalu bez barw**, i to nie jest powtórzenie: `Shades::fitted` schodzi z
    // żądanego szczebla w dół, więc odczyt na `rgb` nie dotyka szczebla `mono` ani razu. Bez tego
    // wiersza zdjęcie uzupełniania najniższego szczebla nie wywracało żadnej próby — a to właśnie
    // ten szczebel obsługuje terminal, dla którego cała ta warstwa powstała.
    made.colors(Colors::mono);

    ought(made.style("talcite.legend.tag").reverse);
    ought(made.style("talcite.table.focus").reverse);
    ought(made.style("talcite.hint").faint);

    // Znak, o którym plik nie powiedział ani słowa, też przychodzi z `mono` — w obu wersjach.
    same(made.glyph("talcite.scroll.up"), U'^');

    made.unicode(true);

    same(made.glyph("talcite.scroll.up"), U'▲');
}

// Plik podaje sam `unicode`, czyli mówi „nie mam wersji ASCII". Warstwa spodnia ją dopowiada,
// a wersji unicode nie rusza — uzupełniamy puste szczeble, nie nadpisujemy pełnych.
TRIAL("Wygląd: znak z samym unicode dobiera wersję ASCII z mono") {
    fresh();

    planted("sam-unicode", R"({"glyphs":{"twa.scroll.up":{"unicode":"◆"}}})");

    talcite::ui::Skin made = skins::read("sam-unicode").await();

    same(made.glyph("talcite.scroll.up"), U'^');

    made.unicode(true);

    same(made.glyph("talcite.scroll.up"), U'◆');
}

// Przezwiska `twa.X` → `talcite.X` nadajemy osobnym przebiegiem i przez `insert`, więc klucz wpisany
// w pliku wprost wygrywa. Przedtem przegrywał, i to przypadkiem: wpisy szły po alfabecie, bo dawna
// biblioteka JSON trzymała obiekt w `std::map`, a `talcite.` stoi przed `twa.`. Dziś obiekt idzie
// w porządku pliku i próba pilnuje, żeby wynik nie zależał od żadnego porządku.
TRIAL("Wygląd: klucz talcite. wpisany wprost bije ten wyprowadzony z twa.") {
    fresh();

    planted("jawny", R"({"styles":{"talcite.frame":{"foreground":"red"},"twa.frame":{"foreground":"blue"}}})");

    talcite::ui::Skin made = skins::read("jawny").await();

    made.colors(Colors::rgb);

    same(made.style("talcite.frame").foreground, solid(128, 0, 0));
    same(made.style("twa.frame").foreground, solid(0, 0, 128));
}

// Obietnica dla terminala bez unicode: **żaden znak żadnej dołączonej skórki nie wychodzi poza
// ASCII**. Sprawdzana jest obietnica, nie droga do niej — znak może mieć wersję ASCII w pliku albo
// wziąć ją z warstwy spodniej. Przed uzupełnieniem plików i przed warstwą `mono` ta próba padłaby
// na 28 skórkach z 29: wszystkie definiowały znaki samym `unicode`, a zapasem była wtedy wbudowana
// tablica talcite, która **oba** swoje szczeble wypełnia tym samym znakiem unicode.
TRIAL("Wygląd: dołączone skórki nie wychodzą poza ASCII na terminalu bez unicode") {
    fresh();

    std::error_code why;

    int seen = 0;

    for (const auto& file : stdfs::directory_iterator{root() / "skins", why}) {
        if (file.path().extension() != ".json") continue;

        const std::string name = talcite::fs::to_string(file.path().stem());

        shipped(name);

        const talcite::ui::Skin made = skins::read(name).await();

        std::ifstream input{file.path(), std::ios::binary};

        const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        const talcite::json::Value doc = twa::codecs::json().decoded(talcite::bytes(text));

        const talcite::json::Value* found = talcite::json::member(doc, "glyphs");

        if (found == nullptr || found->object() == nullptr) continue;

        for (const auto& [key, one] : *found->object()) {
            const char32_t got = made.glyph(key);

            // `same` pokazałoby „nie do pokazania", a przy padzie chcemy wiedzieć **który** znak
            // i **w której** skórce wyszedł poza ASCII.
            if (got >= 128)
                ::proving::fell(__FILE__, __LINE__,
                                name + ": " + key + " daje U+" + std::to_string(got) +
                                    " na terminalu bez unicode");
        }

        ++seen;
    }

    ought(seen > 20);
}
