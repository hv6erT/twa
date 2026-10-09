#include "twa/skins.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "twa/codecs.hpp"
#include "mono.hpp"
#include "twa/paths.hpp"

namespace twa::skins {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Value;
using talcite::Color;
using talcite::Colors;
using talcite::ui::Glyphs;
using talcite::ui::Shades;
using talcite::ui::Signs;
using talcite::ui::Skin;
using talcite::Style;
using talcite::ui::Styles;

// Nazwa wbudowanej w wykazie. Bez pliku, więc bez nazwy pliku — a wykaz mówi nazwami plików.
constexpr const char* plain_name = "mono";

constexpr const char* ending = ".json";

// Szesnaście barw podstawowych pod nazwami z Midnight Commandera, w porządku palety — wartości daje
// `Color::indexed` talcite, ta sama, którą talcite mierzy odległość przy wypisywaniu, więc `blue`
// z pliku wraca na terminal jako `blue`, a nie jako najbliższy sąsiad.
constexpr std::array<std::string_view, 16> basics{
    "black", "red", "green", "brown", "blue", "magenta", "cyan", "lightgray",
    "gray", "brightred", "brightgreen", "yellow", "brightblue", "brightmagenta", "brightcyan", "white"};

Color solid(std::uint8_t red, std::uint8_t green, std::uint8_t blue) {
    Color made;

    made.transparent = false;
    made.red = red;
    made.green = green;
    made.blue = blue;

    return made;
}

std::optional<int> numbered(std::string_view said) {
    if (said.empty() || said.size() > 3) return std::nullopt;

    int made = 0;

    for (const char one : said) {
        if (one < '0' || one > '9') return std::nullopt;

        made = made * 10 + (one - '0');
    }

    return made;
}

std::optional<int> hexed(char one) {
    if (one >= '0' && one <= '9') return one - '0';
    if (one >= 'a' && one <= 'f') return one - 'a' + 10;
    if (one >= 'A' && one <= 'F') return one - 'A' + 10;

    return std::nullopt;
}

// Barwa z napisu, w każdej pisowni, jaką znają skórki Midnight Commandera: nazwa, `colorN`,
// `rgbXYZ`, `grayN`, `#rrggbb`, `#rgb` i `default` na przezroczystą. Pustka znaczy „nie umiem" —
// i wtedy rola, w której to stoi, **nie wchodzi w ogóle**, zamiast wejść z czernią, której autor
// nie chciał.
std::optional<Color> colored(std::string_view said) {
    if (said == "default") return Color{};

    for (std::size_t at = 0; at < basics.size(); ++at)
        if (said == basics[at]) return Color::indexed(static_cast<int>(at));

    if (said.starts_with("color")) {
        const std::optional<int> which = numbered(said.substr(5));

        return which ? Color::indexed(*which) : std::nullopt;
    }

    if (said.starts_with("gray")) {
        const std::optional<int> which = numbered(said.substr(4));

        return which && *which <= 23 ? Color::indexed(232 + *which) : std::nullopt;
    }

    if (said.starts_with("rgb") && said.size() == 6) {
        int which = 16;

        for (std::size_t at = 0; at < 3; ++at) {
            const char one = said[3 + at];

            if (one < '0' || one > '5') return std::nullopt;

            which += (one - '0') * (at == 0 ? 36 : at == 1 ? 6 : 1);
        }

        return Color::indexed(which);
    }

    if (said.starts_with("#") && (said.size() == 7 || said.size() == 4)) {
        std::array<int, 6> digits{};

        for (std::size_t at = 1; at < said.size(); ++at) {
            const std::optional<int> one = hexed(said[at]);

            if (!one) return std::nullopt;

            digits[at - 1] = *one;
        }

        if (said.size() == 4)
            return solid(static_cast<std::uint8_t>(digits[0] * 17),
                         static_cast<std::uint8_t>(digits[1] * 17),
                         static_cast<std::uint8_t>(digits[2] * 17));

        return solid(static_cast<std::uint8_t>(digits[0] * 16 + digits[1]),
                     static_cast<std::uint8_t>(digits[2] * 16 + digits[3]),
                     static_cast<std::uint8_t>(digits[4] * 16 + digits[5]));
    }

    return std::nullopt;
}

bool flagged(const Value& one, const char* named) {
    const Value* at = talcite::json::member(one, named);

    return at != nullptr && at->boolean() != nullptr && *at->boolean();
}

// Styl z obiektu `{"foreground", "background", "bold", …}`. Klucz nieznany nie przeszkadza — to może być
// pole nowszej wersji; barwa nieznana przeszkadza, bo bez niej styl byłby inny, niż autor chciał.
std::optional<Style> styled(const Value& one) {
    if (one.object() == nullptr) return std::nullopt;

    Style made;

    for (const char* which : {"foreground", "background"}) {
        const Value* at = talcite::json::member(one, which);

        if (at == nullptr) continue;

        if (at->string() == nullptr) return std::nullopt;

        const std::optional<Color> got = colored(*at->string());

        if (!got) return std::nullopt;

        (which[0] == 'f' ? made.foreground : made.background) = *got;
    }

    made.bold = flagged(one, "bold");
    made.faint = flagged(one, "faint");
    made.italic = flagged(one, "italic");
    made.under = flagged(one, "under");
    made.reverse = flagged(one, "reverse");
    made.crossed = flagged(one, "crossed");

    return made;
}

constexpr std::array<const char*, 4> levels{"mono", "16", "256", "rgb"};

bool leveled(const Value& one) {
    if (one.object() == nullptr) return false;

    for (const char* level : levels)
        if (talcite::json::member(one, level) != nullptr) return true;

    return false;
}

// Rola: jedna wartość na każdy poziom albo mapa po poziomach. Poziom, którego się nie da
// przeczytać, unieważnia całą rolę — pół roli byłoby gorsze niż jej brak.
std::optional<Shades> shaded(const Value& one) {
    if (!leveled(one)) {
        const std::optional<Style> same = styled(one);

        return same ? std::optional<Shades>{Shades{*same}} : std::nullopt;
    }

    Shades made;

    const std::array<std::optional<Style>*, 4> into{&made.mono, &made.ansi, &made.palette,
                                                    &made.rgb};

    for (std::size_t at = 0; at < levels.size(); ++at) {
        const Value* found = talcite::json::member(one, levels[at]);

        if (found == nullptr) continue;

        const std::optional<Style> got = styled(*found);

        if (!got) return std::nullopt;

        *into[at] = *got;
    }

    return made;
}

// Jeden znak z napisu UTF-8 — cały napis, nie jego początek: „─x" to pomyłka, nie znak.
std::optional<char32_t> lettered(const Value& one) {
    if (one.string() == nullptr) return std::nullopt;

    const std::string& said = *one.string();

    if (said.empty()) return std::nullopt;

    std::size_t at = 0;

    const char32_t made = talcite::utf8::decode(said, at);

    return at == said.size() && made != 0 ? std::optional<char32_t>{made} : std::nullopt;
}

std::optional<Signs> glyphed(const Value& one) {
    if (one.string() != nullptr) {
        const std::optional<char32_t> same = lettered(one);

        return same ? std::optional<Signs>{Signs{*same}} : std::nullopt;
    }

    if (one.object() == nullptr) return std::nullopt;

    Signs made;

    for (const char* level : {"ascii", "unicode"}) {
        const Value* found = talcite::json::member(one, level);

        if (found == nullptr) continue;

        const std::optional<char32_t> got = lettered(*found);

        if (!got) return std::nullopt;

        (level[0] == 'a' ? made.ascii : made.unicode) = *got;
    }

    return made;
}

// **Żadnego `talcite` w pliku.** Rola biblioteki stoi w pliku pod `twa.`; każdy klucz `twa.X`
// wchodzi do mapy także pod `talcite.X`, gdzie szukają go widżety. Rola własna programu trafia
// przy tym pod `talcite.panel…`, gdzie nikt jej nie szuka — i nikomu to nie szkodzi.
//
// Przezwiska nadajemy **osobnym przebiegiem, po wszystkich kluczach dosłownych**, i przez `insert`,
// które nie nadpisuje. Dzięki temu klucz wpisany w pliku wprost bije wyprowadzony — a przedtem
// przegrywał, i to **przypadkiem**: wpisy szły po alfabecie, bo dawna biblioteka JSON trzymała
// obiekt w `std::map`, a `talcite.` stoi przed `twa.`, więc `twa.frame` deptało jawne
// `talcite.frame` bez słowa. Dziś obiekt idzie w porządku pliku — i właśnie dlatego reguła nie może
// zależeć od żadnego porządku. Zbieramy do wektora, zamiast wstawiać w trakcie chodzenia po mapie:
// nowy klucz `talcite.X` wypadłby przed bieżącym i pętla by go nie zobaczyła, ale opieranie się
// na tym byłoby dokładnie tym samym błędem.
template <typename Value>
void twinned(std::map<std::string, Value, std::less<>>& into) {
    std::vector<std::pair<std::string, Value>> more;

    for (const auto& [key, one] : into)
        if (key.starts_with("twa.")) more.emplace_back("talcite." + key.substr(4), one);

    for (auto& [key, one] : more) into.insert({std::move(key), std::move(one)});
}

// Złożone mapy przed zapakowaniem w `Skin` — bo `Skin` swoich map nie wystawia, a warstwy trzeba
// połączyć, póki są dostępne.
struct Made {
    Styles styles;
    Glyphs glyphs;
};

Made gathered(const Value& doc) {
    Made made;

    if (const Value* found = talcite::json::member(doc, "styles");
        found != nullptr && found->object() != nullptr)
        for (const auto& [key, one] : *found->object())
            if (const std::optional<Shades> got = shaded(one))
                made.styles.insert_or_assign(key, *got);

    if (const Value* found = talcite::json::member(doc, "glyphs");
        found != nullptr && found->object() != nullptr)
        for (const auto& [key, one] : *found->object())
            if (const std::optional<Signs> got = glyphed(one))
                made.glyphs.insert_or_assign(key, *got);

    twinned(made.styles);
    twinned(made.glyphs);

    return made;
}

// Uzupełnienie pustych szczebli z warstwy spodniej. `fitted` schodzi z żądanego poziomu w dół, więc
// wypełniony szczebel niższy jest dokładnie tym, czego brakowało.
void under(Shades& made, const Shades& plain) {
    if (!made.mono) made.mono = plain.mono;
    if (!made.ansi) made.ansi = plain.ansi;
    if (!made.palette) made.palette = plain.palette;
    if (!made.rgb) made.rgb = plain.rgb;
}

void under(Signs& made, const Signs& plain) {
    if (!made.ascii) made.ascii = plain.ascii;
    if (!made.unicode) made.unicode = plain.unicode;
}

// Tekst do wartości przez szew programu. Bajty z napisu, nie z pliku, bo skórka wbudowana jest
// napisem — a plik czyta `read` i podaje tu to samo.
Value parsed(std::string_view text) {
    return codecs::json().decoded(talcite::bytes(text));
}

// Skórka wbudowana, złożona raz. Nie przez `built`, bo `built` kładzie ją pod spodem — i pod samą
// sobą nie ma czego kłaść. Idzie przez ten sam szew, co pliki: krzywy napis wkompilowany rzuciłby
// `Refused` przy pierwszym użyciu, a nie zostałby po cichu pustą skórką.
//
// **Nie ginie przy wyjściu.** Czyta ją `built`, a `built` biegnie w puli; zmienna statyczna, złożona
// później niż pula, ginęła przed nią, więc program zamykany w trakcie czytania skórki czytał zwolnioną
// mapę — raz padał, raz wisiał na zwolnionym drzewie przy dołączaniu wątków (ASan: próba opcji
// uruchomiona sama). Złożona na stercie zostaje do końca procesu.
const Made& plain_made() {
    static const Made* const one = new Made{gathered(parsed(mono))};

    return *one;
}

// **`mono` jest warstwą spodnią każdej skórki** — dokładnie tak, jak wartości wbudowane leżą pod
// plikiem ustawień. Plik trzyma odstępstwa, a czego nie powiedział, bierze stąd.
//
// Łączymy **po szczeblach, a nie po tekście JSON-a**, i to jest istotne: `mono` pisze style płasko
// (29 z 29 wpisów), a dołączone skórki poziomami (1690 z 2441), więc scalenie dwóch dokumentów
// dałoby wpisy o wymieszanym kształcie, w których `leveled()` widziałby poziom i po cichu gubił
// płaskie `foreground`. Po złożeniu obie strony mówią jednym językiem: `Shades` z czterema szczeblami
// i `Signs` z dwoma — a płaski styl wchodzi do wszystkich czterech (`Shades(Style)`), więc jest
// czym uzupełniać.
//
// Przedtem zapasem była wbudowana tablica talcite i to był zły zapas, nie tylko uboższy:
// dla paska klawiszy obie mówią **coś przeciwnego** — talcite odwraca napis (`legend.text`),
// `mono` odwraca numer (`legend.tag`), a rację ma `mono`, bo tak robi Midnight Commander. Podobnie
// `menu.key`: talcite podkreśla, `mono` pogrubia. `mono` jest zapasem **naszym**, dostrojonym do
// naszych ról; tamta jest ogólnym domysłem biblioteki.
Skin built(const Value& doc) {
    Made made = gathered(doc);

    for (const auto& [key, one] : plain_made().styles) under(made.styles[key], one);

    for (const auto& [key, one] : plain_made().glyphs) under(made.glyphs[key], one);

    return Skin{std::move(made.styles), std::move(made.glyphs)};
}

}

// **Skórki to przestrzeń nazw, nie klasa** (`twa::skins`, jak `paths` i `codecs`). Nie ma tu czego
// trzymać między wołaniami. Skórkę, którą program **nosi**, trzyma korzeń (`Root::skin` bierze ją
// przez wartość i zakłada jej swoje fakty o terminalu), a nazwę, którą człowiek **wybrał**, trzymają
// ustawienia — i podaje ją wołający, bo skórki ustawień nie znają. Dawny singleton pilnował trzeciej
// kopii obu i nikt go o nie nie pytał; potem była tu klasa statyczna Look, bez pola i bez
// egzemplarza — przestrzeń nazw udająca klasę.
//
// Dziedziczenie po `talcite::ui::Skin` byłoby tu pułapką, a nie skrótem. `Skin` niesie `colors_`,
// `unicode_` i wyliczone z nich `lines_` — poziom barwności **nie jest cechą skórki-źródła, tylko
// tego, kto ją nosi**, i talcite mówi to wprost, nadpisując go w `Root::skin`. Nasz egzemplarz
// zostałby na wieki przy `mono`, a publiczne `style()` odpowiadałoby na tym poziomie, podczas
// gdy ekran rysuje w rgb. Próby to wiedzą i bronią się przed tym od dawna: biorą skórkę do
// **kopii**, zakładają jej poziom i dopiero pytają.
namespace {

// Wbudowana, bez dotykania dysku i bez ponownego składania. Zawieść nie może — tekst jest nasz
// i wkompilowany, a próba sprawdza, że rysuje bez barw i bez unicode. To jest ostatnia deska
// ratunku programu, gdy skórki z ustawień nie da się wczytać, i zarazem warstwa spodnia każdej
// innej skórki.
Skin plain_skin() { return Skin{plain_made().styles, plain_made().glyphs}; }

}

stdfs::path where() { return paths::user() / "skins"; }

// Wbudowana na czele, reszta po alfabecie (`paths::listed`: katalog użytkownika i ten obok
// programu, ta sama nazwa w obu to jedna skórka); plik o nazwie wbudowanej **nie dubluje** wpisu —
// ta sama nazwa to ta sama skórka, tyle że z pliku użytkownika zamiast z programu.
//
// Liczone **przy każdym wołaniu**, na puli, jak w `Lang::all()`, a nie raz do pamięci. Dzięki temu
// nie ma czego odświeżać: człowiek, który wrzuci plik do katalogu przy otwartych Opcjach, zobaczy
// go przy następnym otwarciu bez żadnego dodatkowego wołania. Dawne Skins::read() istniało
// wyłącznie po to, żeby przeskanować katalog jeszcze raz — i było mylące, bo `read` w `Settings`
// i `Lang` wczytuje **treść**.
talcite::Promise<std::vector<std::string>> all() {
    return paths::listed("skins", ending).then([](std::vector<std::string> found) {
        std::vector<std::string> made{plain_name};

        for (std::string& one : found)
            if (one != plain_name) made.push_back(std::move(one));

        return made;
    });
}

// Jedna skórka po nazwie, **obietnicą**: plik szuka i czyta pula (`paths::fetched` — najpierw
// u użytkownika, potem obok programu), tam też skórka się składa. **Odrzuca** — i to jest cała
// różnica wobec dawnego `set()`, które na „nie ma takiej nazwy" i na „plik jest do wyrzucenia"
// oddawało ten sam fałsz. Wołający ma o tym rozstrzygać: start programu łyka i spada na wbudowaną,
// bo startu nie ma komu przerwać, a Opcje mówią człowiekowi, że jego plik jest do poprawy.
// Komunikat nazywa plik w katalogu użytkownika — tam człowiek kładzie swoje.
//
// Wykazu tu nie sprawdzamy i nie ma po co: wykaz jest zbudowany z plików, więc nazwa spoza niego
// to po prostu nazwa bez pliku i kończy się tym samym komunikatem. Jedyny wyjątek to wbudowana,
// która pliku mieć nie musi.
talcite::Promise<Skin> read(std::string_view name) {
    const std::string wanted{name};
    const std::string file = talcite::fs::to_string(where() / (wanted + ending));

    return paths::fetched(stdfs::path{"skins"} / (wanted + ending))
        .then([wanted, file](std::optional<talcite::Bytes> got) {
            if (!got) {
                if (wanted == plain_name) return plain_skin();

                throw std::runtime_error{"Cannot read the skin file: " + file + "."};
            }

            const Value doc = codecs::json().decoded(*got);

            if (doc.object() == nullptr) throw std::runtime_error{"The skin file is not a JSON object: " + file + "."};

            return built(doc);
        });
}

// Wbudowana: bez dysku i bez ustawień. Zawieść nie może, więc to ona stoi tam, gdzie skórki
// z pliku nie da się wczytać — o tym rozstrzyga wołający, który zna nazwę (`Program` na starcie,
// ekran paneli po opcjach). Dawniej current() czytało nazwę z ustawień samo.
Skin plain() { return plain_skin(); }

}
