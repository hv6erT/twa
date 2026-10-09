#include "names.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/shelf.hpp"
#include "text.hpp"
#include "unicode.hpp"

// **Nazwy półki w obie strony**: rozbiór nazwy pliku albo katalogu na tytuł, rok, sezon i numer
// (`titled`, `seasoned`, `episodic`, `numbered`) i pisownia tożsamości z powrotem na miejsce
// i nazwę (`placed`, `named`). Obie strony w jednym pliku, bo jedna jest odwrotnością drugiej:
// co `named` napisze, rozbiór ma przeczytać. Bez dysku — to czyste funkcje napisów.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

// Najdłuższa nazwa, jaką przyjmie każdy z trzech systemów plików: 255 bajtów, z zapasem.
constexpr std::size_t name_most = 250;

std::string text(const stdfs::path& one) { return talcite::fs::to_string(one); }

bool blank(char sign) { return sign == ' ' || sign == '\t'; }

bool digits(std::string_view given, std::size_t least, std::size_t most) {
    if (given.size() < least || given.size() > most) return false;

    return std::all_of(given.begin(), given.end(),
                       [](char sign) { return std::isdigit(static_cast<unsigned char>(sign)); });
}

int number(std::string_view given) { return std::stoi(std::string{given}); }

// Nawiasy z obcymi identyfikatorami — `{tmdb-1396}`, `[tmdbid=1396]` — schodzą z nazwy przed
// czytaniem; nie należą do tożsamości, a wpisuje je nie tylko nasz program.
std::string stripped(std::string_view given) {
    std::string made;

    for (std::size_t at = 0; at < given.size(); ++at) {
        const char open = given[at];

        if (open != '{' && open != '[') {
            made += open;

            continue;
        }

        const std::size_t shut = given.find(open == '{' ? '}' : ']', at);

        if (shut == std::string_view::npos) {
            made += open;

            continue;
        }

        while (!made.empty() && blank(made.back())) made.pop_back();

        at = shut;
    }

    return trimmed(made);
}

std::string after(std::string_view given) {
    while (!given.empty() && (blank(given.front()) || given.front() == '-' ||
                              given.front() == '.' || given.front() == '_'))
        given.remove_prefix(1);

    return trimmed(given);
}

bool lettered(char sign) { return std::isalnum(static_cast<unsigned char>(sign)) != 0; }

// --- Pisownia -------------------------------------------------------------------------------

// Nazwy urządzeń, których Windows nie da nadać plikowi — także z rozszerzeniem (`con.txt`) i ze
// spacjami przed kropką. Lista z dokumentacji „Naming Files, Paths, and Namespaces": poza
// klasycznymi także `COM0`, `LPT0` i porty z cyframi w indeksie górnym (`COM¹`), a do tego
// `CONIN$` i `CONOUT$`, pod którymi otwiera się konsola.
constexpr std::array<std::string_view, 32> reserved{
    "con",  "prn",  "aux",  "nul",  "com0", "com1", "com2", "com3", "com4", "com5", "com6",
    "com7", "com8", "com9", "com\xC2\xB9", "com\xC2\xB2", "com\xC2\xB3", "lpt0", "lpt1", "lpt2", "lpt3", "lpt4",
    "lpt5", "lpt6", "lpt7", "lpt8", "lpt9", "lpt\xC2\xB9", "lpt\xC2\xB2", "lpt\xC2\xB3", "conin$", "conout$"};

// Nazwa, którą przyjmą trzy systemy plików: bez znaków zabronionych na Windows, bez kropki
// i spacji na końcu, bez nazw urządzeń. Dwukropek z odstępem po nim to podtytuł — „Star Wars:
// A New Hope" — i staje się myślnikiem z odstępami, jak u Plexa i Jellyfina: `Star Wars - A New
// Hope`. Każdy inny znak zabroniony zastępuje podkreślenie, żeby nazwa nie skleiła się w coś innego.
std::string spelled(std::string_view given) {
    std::string made;

    for (std::size_t at = 0; at < given.size(); ++at) {
        const char sign = given[at];

        if (sign == ':' && at + 1 < given.size() && blank(given[at + 1])) {
            while (!made.empty() && blank(made.back())) made.pop_back();

            made += " -";
            continue;
        }

        const bool banned = sign == '\\' || sign == '/' || sign == ':' || sign == '*' ||
                            sign == '?' || sign == '"' || sign == '<' || sign == '>' ||
                            sign == '|' || static_cast<unsigned char>(sign) < 0x20;

        made += banned ? '_' : sign;
    }

    made = trimmed(made);

    while (!made.empty() && (made.back() == '.' || blank(made.back()))) made.pop_back();

    if (made.empty()) return "_";

    // Windows rozpoznaje urządzenie po części przed pierwszą kropką, bez spacji na jej końcu — więc
    // `con.txt` i `nul .x` też są urządzeniami. Podkreślenie staje zaraz za nazwą urządzenia, przed
    // kropką; dopisane na końcu zostawiało `con.txt_`, czyli dalej urządzenie.
    std::string low = lowered(made.substr(0, made.find('.')));

    while (!low.empty() && blank(low.back())) low.pop_back();

    if (std::find(reserved.begin(), reserved.end(), low) != reserved.end()) made.insert(low.size(), "_");

    return made;
}

// Skrócenie do granicy bajtów **na granicy znaku UTF-8**: kontynuacje (10xxxxxx) nie mogą
// zostać sierotami.
std::string shortened(std::string made, std::size_t spare) {
    if (made.size() + spare <= name_most) return made;

    std::size_t at = name_most > spare ? name_most - spare : 0;

    while (at > 0 && (static_cast<unsigned char>(made[at]) & 0xC0) == 0x80) --at;

    made.resize(at);

    return trimmed(made);
}

// Lata w nazwie: rok, a w układzie z zakresem — zakres, gdy znamy koniec. Otwartego zakresu
// (`Show (2001-)`) nie piszemy: rok z nazwy pliku nie mówi, czy serial trwa, a trwający i tak
// dostaje sam rok. Czytamy go dalej (`titled`), a katalog tak nazwany zostaje (`homed`, L9a).
std::string ranged(const Years& years, bool wide) {
    if (!years.from) return {};

    std::string made = " (" + std::to_string(*years.from);

    if (wide && years.to) made += '-' + std::to_string(*years.to);

    return made + ')';
}

std::string decorated(std::string_view title, const Years& years, bool wide,
                      std::size_t spare = 0) {
    const std::string suffix = ranged(years, wide);

    return shortened(spelled(title), suffix.size() + spare) + suffix;
}

const Identity& parent(const Identity& one) {
    if (one.parent == nullptr)
        throw std::invalid_argument("twa::shelf: the identity has no parent to be placed under");

    return *one.parent;
}

}

// `Tytuł (1995)`, `Tytuł (2001-2004)`, `Tytuł (2001-)` — rok z ostatniego nawiasu, reszta
// tytułem. Nawias, w którym nie ma roku, zostaje w tytule.
Named titled(std::string_view given) {
    const std::string bare = stripped(given);

    const std::size_t open = bare.rfind('(');
    const std::size_t shut = bare.find(')', open == std::string::npos ? 0 : open);

    if (open == std::string::npos || shut == std::string::npos ||
        trimmed(std::string_view{bare}.substr(shut + 1)) != "")
        return {bare, {}};

    const std::string_view inside{bare.data() + open + 1, shut - open - 1};
    const std::size_t dash = inside.find('-');

    Years years;

    if (dash == std::string_view::npos) {
        if (!digits(inside, 4, 4)) return {bare, {}};

        years.from = number(inside);
    } else {
        const std::string_view from = inside.substr(0, dash);
        const std::string_view to = inside.substr(dash + 1);

        if (!digits(from, 4, 4) || (!to.empty() && !digits(to, 4, 4))) return {bare, {}};

        years.from = number(from);

        if (!to.empty()) years.to = number(to);
    }

    return {trimmed(std::string_view{bare}.substr(0, open)), years};
}

namespace {

// Znaczniki wydania, od których w nazwie z bałaganu zaczyna się ogon: rozdzielczość, źródło, kodek,
// dźwięk, obraz i wydanie. Porównanie bez wielkości liter; przy znaczniku z grupą (`x264-GRP`)
// liczy się to, co przed myślnikiem.
constexpr std::array<std::string_view, 58> released{{
    "480p",   "576p",    "720p",   "1080p",  "1080i", "2160p",   "4k",      "uhd",     "bluray",   "blu-ray",
    "bdrip",  "brrip",   "bdremux", "remux", "webrip", "web-dl", "webdl",   "web",     "hdtv",     "dvdrip",
    "dvd",    "hdrip",   "hdtvrip", "x264",  "x265",  "h264",    "h265",    "hevc",    "avc",      "xvid",
    "divx",   "10bit",   "8bit",   "aac",    "ac3",   "dts",     "dd5",     "ddp5",    "eac3",     "atmos",
    "truehd", "flac",    "mp3",    "hdr",    "hdr10", "dv",      "sdr",     "extended", "unrated", "remastered",
    "proper", "repack",  "internal", "limited", "multi", "dual", "lektor",  "dubbing",
}};

bool tailing(std::string_view token) {
    const std::string low = lowered(std::string{token});
    const std::string head = low.substr(0, low.find('-'));

    for (const std::string_view one : released)
        if (low == one || head == one) return true;

    return false;
}

bool yearly(std::string_view token) {
    if (token.size() == 6 && token.front() == '(' && token.back() == ')') token = token.substr(1, 4);

    if (!digits(token, 4, 4)) return false;

    const int one = number(token);

    return one >= 1900 && one <= 2099;
}

}

// Znacznik wydania (`1080p`, `x264`, `BluRay`) — słowo, od którego w nazwie z bałaganu zaczyna się
// ogon. Na zewnątrz, bo dodatek po myślniku (`-short`) za takim znacznikiem to grupa wydająca.
bool tagged(std::string_view token) { return tailing(token); }

// **Nazwa z bałaganu**: `The.Matrix.1999.1080p.BluRay.x264-GRP`, `Heat_1995_DVDRip`,
// `Alien 1979 Directors Cut 720p`. Kropki są odstępami, gdy nazwa nie ma innych odstępów; podkreślniki
// zawsze. Rok to **ostatnie** czterocyfrowe słowo 1900–2099, za którym stoi już tylko ogon albo nic,
// i nigdy pierwsze słowo — tak „1917 2019 1080p" to film „1917" z roku 2019, a samo „1917" to tytuł
// bez roku. Bez roku tytuł kończy się na pierwszym znaczniku wydania. Pusty tytuł to nic.
std::optional<Named> scened(std::string_view given) {
    std::string bare = stripped(given);

    const bool dotted = bare.find(' ') == std::string::npos;

    for (char& sign : bare)
        if (sign == '_' || (dotted && sign == '.')) sign = ' ';

    std::vector<std::string> tokens;

    for (std::size_t at = 0; at < bare.size();) {
        while (at < bare.size() && blank(bare[at])) ++at;

        const std::size_t from = at;

        while (at < bare.size() && !blank(bare[at])) ++at;

        if (at > from) tokens.emplace_back(bare.substr(from, at - from));
    }

    std::size_t cut = tokens.size();

    for (std::size_t at = 0; at < tokens.size(); ++at)
        if (tailing(tokens[at])) {
            cut = at;

            break;
        }

    std::optional<std::size_t> year;

    for (std::size_t at = cut; at-- > 1;)
        if (yearly(tokens[at])) {
            year = at;

            break;
        }

    const std::size_t end = year ? *year : cut;

    std::string title;

    for (std::size_t at = 0; at < end; ++at) {
        if (!title.empty()) title += ' ';

        title += tokens[at];
    }

    while (!title.empty() && (blank(title.back()) || title.back() == '-')) title.pop_back();

    title = trimmed(title);

    if (title.empty()) return std::nullopt;

    Named made{std::move(title), {}};

    if (year) {
        std::string_view token = tokens[*year];

        if (token.front() == '(') token = token.substr(1, 4);

        made.years.from = number(token);
    }

    return made;
}

// `Season 02`, `Sezon 2` (gdy układ na to pozwala), `Specials` jako zero.
std::optional<int> seasoned(std::string_view given, const Convention& how) {
    const std::string low = lowered(std::string{given});

    if (low == "specials") return 0;

    for (const std::string_view word : {std::string_view{"season"}, std::string_view{"sezon"}}) {
        if (word == "sezon" && !how.localized) continue;
        if (!low.starts_with(word)) continue;

        const std::string rest = trimmed(std::string_view{low}.substr(word.size()));

        if (digits(rest, 1, 3)) return number(rest);
    }

    return std::nullopt;
}

namespace {

// Pozycja za cyframi od `on`, gdy jest ich od jednej do `most`, a za nimi nie stoi litera; inaczej nic.
std::optional<std::size_t> counted(std::string_view given, std::size_t on, std::size_t most) {
    const std::size_t from = on;

    while (on < given.size() && std::isdigit(static_cast<unsigned char>(given[on]))) ++on;

    if (on == from || on - from > most) return std::nullopt;
    if (on < given.size() && lettered(given[on])) return std::nullopt;

    return on;
}

// Tytuł odcinka z tego, co za kodem. Nazwa z bałaganu — bez odstępów, z kropkami albo
// podkreślnikami — dostaje odstępy i traci ogon wydania (`Pilot.720p.HDTV` → „Pilot"); nazwa
// porządna zostaje, jak jest, bo „Into the Web" to tytuł, a nie ogon.
std::string untailed(std::string_view given) {
    std::string made = after(given);

    if (made.find(' ') != std::string::npos) return made;

    for (char& sign : made)
        if (sign == '.' || sign == '_') sign = ' ';

    std::string kept;

    for (std::size_t at = 0; at < made.size();) {
        while (at < made.size() && made[at] == ' ') ++at;

        const std::size_t from = at;

        while (at < made.size() && made[at] != ' ') ++at;

        if (at == from) break;

        const std::string_view token{made.data() + from, at - from};

        if (tailing(token)) break;

        if (!kept.empty()) kept += ' ';

        kept += token;
    }

    while (!kept.empty() && (kept.back() == '-' || blank(kept.back()))) kept.pop_back();

    return kept;
}

}

// `S02E05` albo `2x05` w dowolnym miejscu trzonu; tytuł to, co po nich, bez łączników, a to,
// co przed nimi, zostaje w `before` — tam nazwa z bałaganu nosi serial. Plik z kilkoma odcinkami
// ma za kodem dalsze: `S01E01E02`, `S01E01-E02`, `S01E01-02`; ostatni z nich to `through`.
std::optional<Episodic> episodic(std::string_view stem) {
    for (std::size_t at = 0; at < stem.size(); ++at) {
        if (at > 0 && lettered(stem[at - 1])) continue;

        std::size_t on = at;

        const bool coded = stem[on] == 'S' || stem[on] == 's';

        if (coded) ++on;

        const std::size_t season = on;

        while (on < stem.size() && std::isdigit(static_cast<unsigned char>(stem[on]))) ++on;

        if (on == season || on - season > 2) continue;

        const char joint = on < stem.size() ? stem[on] : '\0';

        if (coded ? (joint != 'E' && joint != 'e') : (joint != 'x' && joint != 'X')) continue;

        const std::size_t start = ++on;

        while (on < stem.size() && std::isdigit(static_cast<unsigned char>(stem[on]))) ++on;

        if (on == start || on - start > 3) continue;

        Episodic made;

        made.season = number(stem.substr(season, start - 1 - season));
        made.number = number(stem.substr(start, on - start));

        for (;;) {
            std::size_t next = on;

            if (next < stem.size() && stem[next] == '-') ++next;
            if (next < stem.size() && (stem[next] == 'E' || stem[next] == 'e')) ++next;

            const std::optional<std::size_t> end = counted(stem, next, 3);

            if (!end) break;

            const int one = number(stem.substr(next, *end - next));

            if (one <= made.through.value_or(made.number)) break;

            made.through = one;
            on = *end;
        }

        if (on < stem.size() && lettered(stem[on])) continue;

        made.title = untailed(stem.substr(on));
        made.before = std::string{stem.substr(0, at)};

        return made;
    }

    return std::nullopt;
}

// **Paczka jednego sezonu**: `Show.S02.1080p.WEB`, `Show Season 2`, `S02` — to, co przed
// znacznikiem, i numer. Znacznik z odcinkiem za sobą (`S02E05`) paczką nie jest, zakres (`S01-S05`)
// też nie, bo to kilka sezonów naraz.
std::optional<Packed> packed(std::string_view name) {
    const std::string low = lowered(std::string{name});

    for (std::size_t at = 0; at < low.size(); ++at) {
        if (at > 0 && lettered(low[at - 1])) continue;

        std::size_t on = at;

        if (low.compare(at, 6, "season") == 0) {
            on += 6;

            while (on < low.size() && (blank(low[on]) || low[on] == '.' || low[on] == '_')) ++on;
        } else if (low[at] == 's') {
            ++on;
        } else {
            continue;
        }

        const std::optional<std::size_t> end = counted(low, on, 2);

        if (!end) continue;

        if (*end + 2 < low.size() && low[*end] == '-' && low[*end + 1] == 's' &&
            std::isdigit(static_cast<unsigned char>(low[*end + 2])))
            return std::nullopt;

        return Packed{std::string{name.substr(0, at)}, number(std::string_view{low}.substr(on, *end - on))};
    }

    return std::nullopt;
}

// Kod odcinka w nazwie: `S01E05`, a pliku z kilkoma — `S01E05-E06`. Odcinek ma tu sezon z numerem,
// jak każdy prawidłowy (`valid`); wiersz stanu panelu sprawdza to sam przed wołaniem.
std::string coded(const Identity& episode) {
    std::string made = "S" + padded(*episode.parent->number) + "E" + padded(*episode.number);

    if (episode.through) made += "-E" + padded(*episode.through);

    return made;
}

// `05 - Tytuł`, `05. Tytuł`, `05 Tytuł` — numer z przodu, tytuł za nim.
std::optional<Numbered> numbered(std::string_view stem) {
    std::size_t on = 0;

    while (on < stem.size() && std::isdigit(static_cast<unsigned char>(stem[on]))) ++on;

    if (on == 0 || on > 3 || on == stem.size()) return std::nullopt;
    if (!blank(stem[on]) && stem[on] != '-' && stem[on] != '.' && stem[on] != '_') return std::nullopt;

    const std::string title = after(stem.substr(on));

    if (title.empty()) return std::nullopt;

    return Numbered{number(stem.substr(0, on)), title};
}

namespace {

// Znacznik, który zostaje: identyfikator dla Plexa (`{tmdb-949}`, `{imdb-tt0113277}`, `{tvdb-81189}`)
// albo Jellyfina i Emby (`[tmdbid-949]`, `[imdbid=tt0113277]`) i wydanie Plexa
// (`{edition-Director's Cut}`). Człowiek wpisał go po to, żeby serwer nie zgadywał — nazwa z układu
// nie może go zgubić.
bool lasting(std::string_view inside) {
    std::string low;

    for (const char sign : inside) low += static_cast<char>(std::tolower(static_cast<unsigned char>(sign)));

    if (low.starts_with("edition-") && low.size() > 8) return true;

    for (const std::string_view site : {"tmdb", "tvdb", "imdb"}) {
        if (!low.starts_with(site)) continue;

        std::size_t at = site.size();

        if (low.compare(at, 2, "id") == 0) at += 2;

        return at + 1 < low.size() && (low[at] == '-' || low[at] == '=');
    }

    return false;
}

// Wywołuje `take(od, do)` dla każdego znacznika, który zostaje, w kolejności w nazwie.
template <typename Take>
void scanned_marks(std::string_view name, Take take) {
    for (std::size_t at = 0; at < name.size(); ++at) {
        const char open = name[at];

        if (open != '{' && open != '[') continue;

        const std::size_t shut = name.find(open == '{' ? '}' : ']', at + 1);

        if (shut == std::string_view::npos) return;

        if (lasting(name.substr(at + 1, shut - at - 1))) take(at, shut + 1);

        at = shut;
    }
}

}

// Znaczniki, które zostają, w kolejności z nazwy, każdy po spacji — gotowe do dopisania za nazwą
// z układu: `Heat {tmdb-949}` → ` {tmdb-949}`.
std::string marks(std::string_view name) {
    std::string made;

    scanned_marks(name, [&](std::size_t from, std::size_t to) { made += " " + std::string{name.substr(from, to - from)}; });

    return made;
}

// Nazwa bez znaczników, które zostają, i bez odstępów, które przy nich stały.
std::string unmarked(std::string_view name) {
    std::string made;
    std::size_t kept = 0;

    scanned_marks(name, [&](std::size_t from, std::size_t to) {
        made += name.substr(kept, from - kept);

        while (!made.empty() && blank(made.back())) made.pop_back();

        kept = to;
    });

    made += name.substr(kept);

    return trimmed(made);
}

// Same identyfikatory spośród znaczników, które zostają — bez wydania Plexa. Etykietę wersji pisze
// plan według układu (`{edition-…}` w Pleksie, po myślniku gdzie indziej), więc wydanie nie może
// przejechać w nazwie drugi raz.
std::string identifiers(std::string_view name) {
    std::string made;

    scanned_marks(name, [&](std::size_t from, std::size_t to) {
        const std::string_view one = name.substr(from, to - from);

        if (!lowered(std::string{one.substr(1, 8)}).starts_with("edition-")) made += " " + std::string{one};
    });

    return made;
}

namespace {

// Słowa, po których w nazwie wideo stoi numer części: zapis wspólny Jellyfina, Pleksa, Emby i Kodi.
constexpr std::array<std::string_view, 6> pieces{"part", "disc", "disk", "dvd", "cd", "pt"};

bool parted(char sign) { return blank(sign) || sign == '.' || sign == '-' || sign == '_'; }

// Znacznik części na końcu napisu: słowo z `pieces`, odstęp albo nic, liczba albo litera a–d.
// Przed słowem musi stać coś, co nie jest literą ani cyfrą, albo nic — `Concept1` częścią nie jest,
// a samo `CD1.avi` jest (podstawa pusta: plik mówi tylko numerem części). Oddaje numer i miejsce,
// od którego znacznik się zaczyna (razem z separatorami przed nim). Numer zero nie zrobi rzędu 1…n,
// więc osobnej straży nie potrzebuje.
std::optional<std::pair<int, std::size_t>> part_at(std::string_view given) {
    std::size_t end = given.size();
    std::size_t at = end;

    while (at > 0 && std::isdigit(static_cast<unsigned char>(given[at - 1])) != 0 && end - at < 3) --at;

    int number = 0;

    if (at < end) {
        number = std::stoi(std::string{given.substr(at)});
    } else if (at > 0) {
        const char letter = static_cast<char>(std::tolower(static_cast<unsigned char>(given[at - 1])));

        if (letter < 'a' || letter > 'd') return std::nullopt;

        number = letter - 'a' + 1;
        --at;
    } else {
        return std::nullopt;
    }

    while (at > 0 && parted(given[at - 1])) --at;

    const std::string low = lowered(std::string{given.substr(0, at)});

    for (const std::string_view word : pieces) {
        if (!low.ends_with(word)) continue;

        std::size_t from = at - word.size();

        if (from > 0) {
            const auto before = static_cast<unsigned char>(given[from - 1]);

            if (before >= 0x80 || std::isalnum(before) != 0) return std::nullopt;
        }

        while (from > 0 && parted(given[from - 1])) --from;

        return std::pair{number, from};
    }

    return std::nullopt;
}

// Etykieta z tego, co za podstawą: musi zaczynać się separatorem — myślnikiem, kropką,
// podkreśleniem albo nawiasem kwadratowym; sama spacja nie dzieli. Pusty ogon to brak etykiety,
// ogon bez separatora — brak podziału.
std::optional<std::string> labeled(std::string_view tail) {
    std::size_t at = 0;

    while (at < tail.size() && blank(tail[at])) ++at;

    if (at == tail.size()) return std::string{};

    if (tail[at] != '-' && tail[at] != '.' && tail[at] != '_' && tail[at] != '[') return std::nullopt;

    std::string made = after(tail.substr(at));

    if (made.size() >= 2 && made.front() == '[' && made.back() == ']') made = trimmed(made.substr(1, made.size() - 2));

    return made;
}

}

// **Rozbiór nazwy wideo na podstawę, etykietę wersji i część** (L11). Od końca: wydanie Plexa
// `{edition-…}` to etykieta; znacznik części (`cd1`, `- part2`, `.pt3`, `disc a`) to część; dalej
// podstawa i to, co za nią. Podstawa jest **wprost** (`told`), gdy to nazwa katalogu, w którym plik
// leży (tak każe Jellyfin i Emby: każda wersja zaczyna się nazwą katalogu), albo tytuł z rokiem
// w nawiasie; wtedy ogon za separatorem jest etykietą. Inaczej podstawą jest cała reszta —
// `Alien - Resurrection` bez roku etykiety nie ma. Część z samego rozbioru jest tylko kandydatką:
// prawdziwą robi z niej dopiero rodzeństwo (`grouped`), bo „…Part 2 (2011)" to tytuł.
Sliced sliced(std::string_view stem, std::string_view folder) {
    Sliced made;

    scanned_marks(stem, [&](std::size_t from, std::size_t to) {
        const std::string_view one = stem.substr(from + 1, to - from - 2);

        if (lowered(std::string{one.substr(0, 8)}) == "edition-") {
            made.label = trimmed(one.substr(8));
            made.edition = true;
        }
    });

    std::string rest = unmarked(stem);

    made.whole = rest;

    if (const auto found = part_at(rest)) {
        made.part = found->first;
        made.piece = after(std::string_view{rest}.substr(found->second));
        rest = trimmed(std::string_view{rest}.substr(0, found->second));
    }

    const auto split = [&](std::size_t at) {
        const std::optional<std::string> tail = labeled(std::string_view{rest}.substr(at));

        if (!tail) return false;

        made.base = rest.substr(0, at);
        made.told = true;

        if (made.label.empty()) made.label = *tail;

        return true;
    };

    const std::string place = unmarked(folder);

    if (!place.empty() && rest.size() >= place.size() &&
        unicode::caseless(std::string_view{rest}.substr(0, place.size())) == unicode::caseless(place) && split(place.size()))
        return made;

    for (std::size_t at = rest.rfind(')'); at != std::string::npos; at = at == 0 ? std::string::npos : rest.rfind(')', at - 1))
        if (titled(std::string_view{rest}.substr(0, at + 1)).years.from && split(at + 1)) return made;

    made.base = rest;

    return made;
}

// Katalog pozycji względem korzenia, według konwencji. Pojemnik (serial, sezon, album, cykl)
// ma tylko katalog; film też dostaje własny, jak w Jellyfinie i Kodi; odcinek, utwór i książka
// w cyklu leżą w katalogu rodzica. Autor albo wykonawca to katalog nad tytułem — o ile jest.
stdfs::path placed(const Identity& one, const Library& on) {
    const Convention& how = convention(on.layout);

    const auto named = [](std::string_view what) { return talcite::fs::from_string(std::string{what}); };
    const auto byline = [&](const Identity& of) {
        return of.by.empty() ? stdfs::path{} : named(spelled(of.by));
    };

    switch (one.kind) {
        case Kind::movie:
            return named(decorated(one.title, one.years, false));
        case Kind::series:
            return named(decorated(one.title, one.years, how.ranged));
        case Kind::season:
            // Sezon zerowy nazywa się tak, jak chce system półki (`Convention::specials`):
            // `Season 00` w Plex, Jellyfin i Emby, `Specials` w Kodi i bez systemu.
            return placed(parent(one), on) /
                   named(*one.number == 0 ? std::string{convention(on.layout).specials} : "Season " + padded(*one.number));
        case Kind::episode:
        case Kind::track:
            return placed(parent(one), on);
        case Kind::album:
            return byline(one) / named(decorated(one.title, one.years, false));
        case Kind::cycle:
            return byline(one) / named(decorated(one.title, one.years, true));
        case Kind::book:
            return one.parent != nullptr ? placed(parent(one), on) : byline(one);
    }

    return {};
}

// Nazwa pliku w katalogu z `placed`; pojemnik oddaje pustą, bo pliku nie ma. Odcinek niesie
// serial i kod, żeby dał się rozpoznać także poza swoim katalogiem; utwór i tom niosą numer.
std::string named(const Identity& one, const Library& on, std::string_view extension) {
    (void)on;

    const std::string ending{extension};

    switch (one.kind) {
        case Kind::movie:
            return decorated(one.title, one.years, false, ending.size()) + ending;
        case Kind::episode: {
            const Identity& season = parent(one);
            const std::string code = " " + coded(one);
            const std::string title = one.title.empty() ? "" : " - " + spelled(one.title);
            const std::string tail = code + title + ending;

            return shortened(spelled(parent(season).title), tail.size()) + tail;
        }
        case Kind::track: {
            // Album na kilku płytach: numer płyty przed numerem utworu, jak każe Plex („102 - Tytuł" to
            // drugi utwór pierwszej płyty); serwery, które czytają płyty ze znaczników, nazwy nie pytają.
            const std::string number = (one.disc ? std::to_string(*one.disc) : std::string{}) + padded(*one.number);

            return number + " - " + shortened(spelled(one.title), number.size() + 3 + ending.size()) + ending;
        }
        case Kind::book:
            if (one.parent != nullptr)
                return padded(*one.number) + " - " + shortened(spelled(one.title), 5 + ending.size()) +
                       ending;

            return decorated(one.title, one.years, false, ending.size()) + ending;
        default:
            return {};
    }
}

// **Numer płyty z całej nazwy katalogu** (L11d): `CD1`, `cd 2`, `Disc 1`, `Part 2`, `DVD-A` — znacznik
// części od pierwszego znaku do ostatniego. `Heat CD1` płytą nie jest (to nazwa z dopiskiem), samo
// `1` też nie, bo bez słowa to zwykły numer.
std::optional<int> disc_of(std::string_view name) {
    const auto found = part_at(name);

    if (!found || found->second != 0) return std::nullopt;

    return found->first;
}

}
