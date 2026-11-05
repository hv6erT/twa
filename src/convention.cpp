#include "twa/convention.hpp"

#include <array>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "worded.hpp"

// Shelf layouts: the table, and the words under which layouts and realms appear in the settings.
// Kept apart from the shelf because NFO needs them too (`Nfo::layout`, `Nfo::describe`), and NFO
// does not know the shelf.
namespace twa::shelf {

namespace {

// The table of conventions: five layouts and everything in which they differ on disk. Whether a
// series year is a range, the poster and thumbnail suffixes next to a file, and where a season
// poster lies: in the season folder, next to it with the number in the name (Plex), or next to it
// with a suffix (Kodi). Music and books have the same shape in every layout, so there are no
// columns for them. Which names of seasons are understood is no matter of the layout (`seasoned`).
constexpr std::array<Convention, 5> conventioned{{
    {Layout::plex, "plex", false, "", "", Seasoned::stamped, "Season 00"},
    {Layout::jellyfin, "jellyfin", true, "-poster", "-thumb", Seasoned::inside, "Season 00"},
    {Layout::emby, "emby", true, "-poster", "-thumb", Seasoned::inside, "Season 00"},
    {Layout::kodi, "kodi", false, "-poster", "-thumb", Seasoned::above, "Specials"},
    {Layout::neutral, "neutral", false, "-poster", "-thumb", Seasoned::inside, "Specials"},
}};

// The words under which realms are stored in the settings.
constexpr std::array<std::pair<Realm, std::string_view>, 3> realm_words{
    {{Realm::film, "film"}, {Realm::music, "music"}, {Realm::book, "book"}}};

// The words for how Alt+U tidies up a library: "plan" always opens the plan window, "certain" runs
// the certain moves by itself and leaves the rest waiting in the plan window. The words are the
// same in the settings and in library.json.
constexpr std::array<std::pair<Tidy, std::string_view>, 2> tidy_words{{{Tidy::plan, "plan"}, {Tidy::certain, "certain"}}};

}

// All five conventions, in the order of the table.
std::span<const Convention> conventions() { return conventioned; }

// The realms in the order the library dialog offers them: films, music, books.
std::span<const Realm> realms() {
    static constexpr std::array<Realm, 3> made{Realm::film, Realm::music, Realm::book};

    return made;
}

// The word under which a realm is stored in the settings.
std::string_view name_of(Realm one) { return tabled_word(realm_words, one).value_or(""); }

// The realm stored under the word, or nothing for an unknown word.
std::optional<Realm> realm(std::string_view name) { return tabled_value(realm_words, name); }

// The layout stored under the word, or nothing for an unknown word.
std::optional<Layout> layout(std::string_view name) {
    for (const Convention& one : conventioned)
        if (one.name == name) return one.layout;

    return std::nullopt;
}

// The table row of a layout; throws `std::invalid_argument` for a layout not in the table.
const Convention& convention(Layout one) {
    for (const Convention& row : conventioned)
        if (row.layout == one) return row;

    throw std::invalid_argument("twa::shelf::convention: unknown layout");
}

// The word for how Alt+U tidies up a library (`tidy_words`); a value outside the table is "plan".
std::string_view name_of(Tidy one) { return tabled_word(tidy_words, one).value_or("plan"); }

// The tidying mode stored under the word, or nothing for an unknown word.
std::optional<Tidy> tidy(std::string_view name) { return tabled_value(tidy_words, name); }

}
