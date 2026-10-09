#include "twa/card.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <type_traits>

namespace twa::shelf {

namespace {

// **Tabela rodzajów.** Osiem wierszy i ani jednego rozgałęzienia poza nią: kto może być w kim,
// czyj twórca jest kluczem, czyj rok jest zakresem, jaki korzeń ma NFO. Rodzic w wierszu mówi
// „jaki, jeśli jest" — czy musi być, rozstrzyga `valid()`, bo to zdanie o jednym wierszu
// (książka), a nie kolumna.
//
// Nazwa rodzaju to jego klucz w `Lang` (`kind.<nazwa>`) — enum nie zna swoich liter, więc zna je
// wiersz, a nie `switch` w każdym oknie, które rodzaj pokazuje.
//
// Utwór i cykl nie mają NFO: Kodi trzyma utwory w bazie, nie w plikach, a dla książek żadnego
// NFO nie ma — Calibre pisze `metadata.opf`. Pusty korzeń znaczy „nie pisz", nie „wymyśl".
constexpr std::array<Nature, 8> natures{{
    {Kind::movie, "movie", std::nullopt, false, false, "movie"},
    {Kind::series, "series", std::nullopt, false, true, "tvshow"},
    {Kind::season, "season", Kind::series, false, false, "season"},
    {Kind::episode, "episode", Kind::season, false, false, "episodedetails"},
    {Kind::album, "album", std::nullopt, true, false, "album"},
    {Kind::track, "track", Kind::album, false, false, ""},
    {Kind::book, "book", Kind::cycle, true, false, ""},
    {Kind::cycle, "cycle", std::nullopt, true, true, ""},
}};

// **Tabela i maska muszą rosnąć razem.** Każdy rodzaj ma w tabeli swój wiersz pod swoim numerem,
// a w `Kinds` swój bit — dziewiąty rodzaj dostałby z `bit()` zero bez słowa, więc kompilacja ma
// się wtedy zatrzymać, a nie program pomylić.
constexpr bool rowed_in_order() {
    for (std::size_t at = 0; at < natures.size(); ++at)
        if (static_cast<std::size_t>(natures[at].kind) != at) return false;

    return true;
}

static_assert(rowed_in_order(), "twa::shelf: the kinds table must list every kind in order");
static_assert(natures.size() <= 8 * sizeof(Kinds), "twa::shelf: more kinds than bits in Kinds");

// Wszystkie rodzaje — z tabeli, a nie z liczby: nowy rodzaj wchodzi do maski razem z wierszem.
constexpr Kinds all = [] {
    Kinds made = 0;

    for (const Nature& one : natures) made = static_cast<Kinds>(made | bit(one.kind));

    return made;
}();
constexpr Kinds screened = bit(Kind::movie) | bit(Kind::series) | bit(Kind::episode);
constexpr Kinds shown = bit(Kind::movie) | bit(Kind::series);
constexpr Kinds titled = shown | bit(Kind::book);
constexpr Kinds directed = bit(Kind::movie) | bit(Kind::episode);
constexpr Kinds played = bit(Kind::album);

// **Tabela cech.** Czternaście wierszy z forka i dziesięć dopisanych po lekturze wiki Kodi
// (`outline`, `writer`, `language`, `tag`, `premiered` dla obrazu; `style`, `mood`, `theme`,
// `label`, `compilation` dla muzyki; `premiered` także dla albumu, jako releasedate). Nazwa (klucz w `Lang`, `card.trait.<nazwa>`), typ jako
// indeks alternatywy `Value`, maska rodzajów, nazwa znacznika NFO. Maska mówi, co formularz pokazuje i co NFO pisze — `Description::set` jej nie
// egzekwuje, bo opis z cechą, której nikt nie wyświetli, nie jest błędem, tylko nadmiarem.
//
// Znacznik jest jeden na cechę, a Kodi ma go czasem po jednym na rodzaj (`plot`/`review`,
// `aired`/`premiered`/`releasedate`, `studio`/`label`); to rozstrzygnie zapis NFO, gdy dojdzie.
constexpr std::array<Rule, 24> ruled{{
    {Trait::original, "original", typed<std::string>(), titled, "originaltitle"},
    {Trait::tagline, "tagline", typed<std::string>(), shown, "tagline"},
    {Trait::outline, "outline", typed<std::string>(), shown, "outline"},
    {Trait::plot, "plot", typed<std::string>(), all, "plot"},
    {Trait::status, "status", typed<std::string>(), bit(Kind::series) | bit(Kind::cycle), "status"},
    {Trait::rated, "rated", typed<std::string>(), screened, "mpaa"},
    {Trait::collection, "collection", typed<std::string>(), bit(Kind::movie), "set"},
    {Trait::language, "language", typed<std::string>(), shown, "originallanguage"},
    {Trait::runtime, "runtime", typed<std::chrono::minutes>(), directed | bit(Kind::track), "runtime"},
    {Trait::aired, "aired", typed<std::chrono::year_month_day>(), bit(Kind::episode), "aired"},
    {Trait::premiered, "premiered", typed<std::chrono::year_month_day>(), shown | played, "premiered"},
    {Trait::genre, "genre", typed<std::vector<std::string>>(), all, "genre"},
    {Trait::tag, "tag", typed<std::vector<std::string>>(), shown, "tag"},
    {Trait::country, "country", typed<std::vector<std::string>>(), shown, "country"},
    {Trait::studio, "studio", typed<std::vector<std::string>>(), screened, "studio"},
    {Trait::label, "label", typed<std::vector<std::string>>(), played, "label"},
    {Trait::director, "director", typed<std::vector<std::string>>(), directed, "director"},
    {Trait::writer, "writer", typed<std::vector<std::string>>(), directed, "credits"},
    {Trait::cast, "cast", typed<std::vector<Actor>>(), screened, "actor"},
    {Trait::ids, "ids", typed<std::map<std::string, std::string>>(), all, "uniqueid"},
    {Trait::style, "style", typed<std::vector<std::string>>(), played, "style"},
    {Trait::mood, "mood", typed<std::vector<std::string>>(), played, "mood"},
    {Trait::theme, "theme", typed<std::vector<std::string>>(), played, "theme"},
    {Trait::compilation, "compilation", typed<bool>(), played, "compilation"},
}};

}

const Nature& nature(Kind one) {
    for (const Nature& row : natures)
        if (row.kind == one) return row;

    throw std::invalid_argument("twa::shelf::nature: unknown kind");
}

// Równość **w głąb**: dwa odcinki z osobno wczytanych serii mają być równe, więc rodzica
// porównujemy przez wskaźnik, nie po adresie.
bool operator==(const Identity& left, const Identity& right) {
    if (left.kind != right.kind || left.title != right.title || left.by != right.by ||
        !(left.years == right.years) || left.number != right.number || left.through != right.through ||
        left.disc != right.disc)
        return false;

    if ((left.parent == nullptr) != (right.parent == nullptr)) return false;

    return left.parent == nullptr || *left.parent == *right.parent;
}

// Wszystko, co tabela obiecuje, sprawdzone w jednym miejscu — wołanym przy każdym wejściu:
// z formularza, z pliku, z drutu. Rodzic jest obowiązkowy tam, gdzie tabela go nazywa,
// z jednym wyjątkiem: książka może stać sama albo w cyklu. Tytuł jest obowiązkowy tam, gdzie
// nie ma numeru — sezon `Season 02` i odcinek `S02E05` bez nazwy w pliku są tożsame przez
// numer w rodzicu, i dysk częściej nie zna ich tytułu, niż zna. Numer jest dokładnie wtedy,
// gdy jest rodzic; **brak to brak, zero to zero** — sezon zerowy (specjalne w Kodi, Plex, Jellyfin
// i Emby) jest sezonem o numerze zero, nie osobnym rodzajem; reszta numeruje się od jedynki.
// Dawniej zero było wartownikiem braku i sezon zerowy nie miał jak istnieć. Ostatni odcinek pliku
// z kilkoma (`through`, `S01E01-E02`) ma tylko odcinek, i to za swoim pierwszym. Numer płyty (`disc`)
// ma tylko utwór albumu na kilku płytach, od jedynki — album na jednej płycie płyt nie numeruje (L12).
bool valid(const Identity& one) {
    if (one.title.empty() && !one.number.has_value()) return false;

    const Nature& own = nature(one.kind);

    if (!own.by && !one.by.empty()) return false;
    if (!own.ranged && one.years.to) return false;
    if (one.years.from && *one.years.from <= 0) return false;
    if (one.years.to && (!one.years.from || *one.years.to < *one.years.from)) return false;

    const bool parented = one.parent != nullptr;

    if (parented != one.number.has_value()) return false;
    if (one.number.has_value() && *one.number < (one.kind == Kind::season ? 0 : 1)) return false;
    if (one.through && (one.kind != Kind::episode || !one.number || *one.through <= *one.number)) return false;
    if (one.disc && (one.kind != Kind::track || *one.disc < 1)) return false;

    if (!parented) return !own.parent || one.kind == Kind::book;

    return own.parent && one.parent->kind == *own.parent && valid(*one.parent);
}

bool under(const Identity& higher, const Identity& lower) {
    for (const Identity* up = lower.parent.get(); up != nullptr; up = up->parent.get())
        if (*up == higher) return true;

    return false;
}

std::span<const Rule> rules() { return ruled; }

const Rule& rule(Trait one) {
    for (const Rule& row : ruled)
        if (row.trait == one) return row;

    throw std::invalid_argument("twa::shelf::rule: unknown trait");
}

const Value* Description::find(Trait trait) const {
    const auto found = std::find_if(held_.begin(), held_.end(),
                                    [trait](const auto& pair) { return pair.first == trait; });

    return found == held_.end() ? nullptr : &found->second;
}

// Jedyne miejsce sprawdzania typu: formularz, NFO i drut wchodzą tędy i żadne nie ma własnej
// kopii tej straży. Wpisy leżą **w porządku cech**, nie w porządku wstawiania — dwa opisy o tej
// samej treści mają być równe niezależnie od tego, czy złożył je formularz, czy odczyt NFO.
void Description::set(Trait trait, Value given) {
    if (given.index() != rule(trait).type)
        throw std::invalid_argument("twa::shelf::Description::set: the value has the wrong type");

    const auto at = std::lower_bound(held_.begin(), held_.end(), trait,
                                     [](const auto& pair, Trait wanted) { return pair.first < wanted; });

    if (at != held_.end() && at->first == trait) {
        at->second = std::move(given);

        return;
    }

    held_.emplace(at, trait, std::move(given));
}

void Description::drop(Trait trait) {
    std::erase_if(held_, [trait](const auto& pair) { return pair.first == trait; });
}

// „Uzupełnij puste": cecha, którą mamy, zostaje; cecha, której nie mamy, przychodzi.
Description& Description::operator+=(const Description& from) {
    for (const auto& [trait, value] : from.held_)
        if (!has(trait)) set(trait, value);

    return *this;
}

}
