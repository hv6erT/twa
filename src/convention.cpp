#include "twa/convention.hpp"

#include <array>
#include <stdexcept>

// **Układy półek.** Tabela i słowa, pod którymi układy i dziedziny stoją w ustawieniach. Osobno od
// półki, bo potrzebuje ich także NFO (`Nfo::layout`, `Nfo::describe`), które półki nie zna.
namespace twa::shelf {

namespace {

// **Tabela konwencji.** Pięć układów i wszystko, czym różnią się na dysku: czy rok serialu jest
// zakresem, czy „Sezon 01" uchodzi za sezon, przyrostki plakatu i miniatury przy
// pliku, gdzie leży plakat sezonu: w katalogu sezonu, obok z numerem w nazwie (Plex), obok
// z przyrostkiem (Kodi). Muzyka i książki mają w każdym układzie ten sam kształt, więc kolumn
// na nie nie ma.
constexpr std::array<Convention, 5> conventioned{{
    {Layout::plex, "plex", false, false, "", "", Seasoned::stamped, "Season 00"},
    {Layout::jellyfin, "jellyfin", true, true, "-poster", "-thumb", Seasoned::inside, "Season 00"},
    {Layout::emby, "emby", true, true, "-poster", "-thumb", Seasoned::inside, "Season 00"},
    {Layout::kodi, "kodi", false, true, "-poster", "-thumb", Seasoned::above, "Specials"},
    {Layout::neutral, "neutral", false, false, "-poster", "-thumb", Seasoned::inside, "Specials"},
}};

}

std::span<const Convention> conventions() { return conventioned; }

// Dziedziny w porządku, w jakim okno biblioteki je proponuje: filmy, muzyka, książki.
std::span<const Realm> realms() {
    static constexpr std::array<Realm, 3> made{Realm::film, Realm::music, Realm::book};

    return made;
}

std::string_view name_of(Realm one) {
    switch (one) {
        case Realm::film:
            return "film";
        case Realm::music:
            return "music";
        case Realm::book:
            return "book";
    }

    return "";
}

std::optional<Realm> realm(std::string_view name) {
    for (const Realm one : realms())
        if (name_of(one) == name) return one;

    return std::nullopt;
}

std::optional<Layout> layout(std::string_view name) {
    for (const Convention& one : conventioned)
        if (one.name == name) return one.layout;

    return std::nullopt;
}

const Convention& convention(Layout one) {
    for (const Convention& row : conventioned)
        if (row.layout == one) return row;

    throw std::invalid_argument("twa::shelf::convention: unknown layout");
}

// Jak Alt+U porządkuje bibliotekę (L10): `plan` — zawsze okno planu, `certain` — pewne wykonują się
// same, reszta czeka w oknie planu. Słowa są te same w ustawieniach i w `library.json`.
std::string_view name_of(Tidy one) { return one == Tidy::certain ? "certain" : "plan"; }

std::optional<Tidy> tidy(std::string_view name) {
    for (const Tidy one : {Tidy::plan, Tidy::certain})
        if (name_of(one) == name) return one;

    return std::nullopt;
}

}
