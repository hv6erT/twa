#include "twa/card.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace twa::shelf {

namespace {

// The table of kinds. Eight rows and not a single branch outside them: what can be inside what,
// whose creator is part of the key, whose year is a range, what root element its NFO has. The
// parent in a row says "which one, if any"; whether it must be there is decided by `valid()`,
// because that is a statement about one row (the book), not a column.
//
// The name of a kind is its key in `Lang` (kind.<name>). The enum does not know its letters, so
// the row knows them, rather than a `switch` in every window that shows a kind.
//
// Tracks and cycles have no NFO: Kodi keeps tracks in its database, not in files, and there is no
// NFO for books at all (Calibre writes metadata.opf). An empty root means "do not write", not
// "make one up".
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

// The table and the mask must grow together. Every kind has its row in the table under its own
// number, and its bit in `Kinds`; a ninth kind would silently get zero from `bit()`, so the build
// must stop then instead of the program going wrong. This checks that the rows follow the kinds in
// order.
constexpr bool rowed_in_order() {
    for (std::size_t at = 0; at < natures.size(); ++at)
        if (static_cast<std::size_t>(natures[at].kind) != at) return false;

    return true;
}

static_assert(rowed_in_order(), "twa::shelf: the kinds table must list every kind in order");
static_assert(natures.size() <= 8 * sizeof(Kinds), "twa::shelf: more kinds than bits in Kinds");

// All kinds, taken from the table rather than from a count: a new kind enters the mask together
// with its row.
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

// The table of traits, following the Kodi wiki (among them `outline`, `writer`, `language`, `tag`
// and `premiered` for screen kinds; `style`, `mood`, `theme`, `label` and `compilation` for music;
// `premiered` also for an album, as releasedate). Each row holds the name (the key in `Lang`,
// card.trait.<name>), the type as an index of the `Value` alternative, the mask of kinds, and the
// name of the NFO tag. The mask says what the form shows and what the NFO writes;
// `Description::set` does not enforce it, because a description with a trait nobody will display
// is not an error, only a surplus.
//
// There is one tag per trait, while Kodi sometimes has one per kind (`plot`/`review`,
// `aired`/`premiered`/`releasedate`, `studio`/`label`); writing the NFO settles that.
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

// The row of the kinds table for a kind; an unknown kind throws std::invalid_argument.
const Nature& nature(Kind one) {
    for (const Nature& row : natures)
        if (row.kind == one) return row;

    throw std::invalid_argument("twa::shelf::nature: unknown kind");
}

// The kind named as in `nature`, as the files of a library spell it; nothing for an unknown name.
std::optional<Kind> kind_named(std::string_view named) {
    for (const Nature& row : natures)
        if (row.name == named) return row.kind;

    return std::nullopt;
}

// Deep equality: two episodes from separately loaded series must be equal, so the parent is
// compared through the pointer, not by address.
bool operator==(const Identity& left, const Identity& right) {
    if (left.kind != right.kind || left.title != right.title || left.by != right.by ||
        !(left.years == right.years) || left.number != right.number || left.through != right.through ||
        left.disc != right.disc)
        return false;

    if ((left.parent == nullptr) != (right.parent == nullptr)) return false;

    return left.parent == nullptr || *left.parent == *right.parent;
}

// Everything the table promises, checked in one place that every entry calls: from the form,
// from a file, from the wire. A parent is required where the table names one, with one exception:
// a book may stand alone or in a cycle. A title is required where there is no number: the season
// "Season 02" and the episode S02E05 with no name in the file are identified by their number in
// the parent, and the disk more often does not know their title than it does. A number is present
// exactly when there is a parent. Missing means missing and zero means zero: season zero (the
// specials in Kodi, Plex, Jellyfin and Emby) is a season numbered zero, not a separate kind; the
// rest are numbered from one. The last episode of a file holding several (`through`, S01E01-E02)
// exists only for an episode, and only after its first one. A disc number (`disc`) exists only for
// a track of an album on several discs, counted from one; an album on a single disc does not
// number its discs.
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

// Whether `higher` is one of the ancestors of `lower`, at any depth.
bool under(const Identity& higher, const Identity& lower) {
    for (const Identity* up = lower.parent.get(); up != nullptr; up = up->parent.get())
        if (*up == higher) return true;

    return false;
}

// The whole table of traits, in the order of `Trait`.
std::span<const Rule> rules() { return ruled; }

// The row of the traits table for a trait; an unknown trait throws std::invalid_argument.
const Rule& rule(Trait one) {
    for (const Rule& row : ruled)
        if (row.trait == one) return row;

    throw std::invalid_argument("twa::shelf::rule: unknown trait");
}

// The value of a trait in the description, or `nullptr` when it has none.
const Value* Description::find(Trait trait) const {
    const auto found = std::find_if(held_.begin(), held_.end(),
                                    [trait](const auto& pair) { return pair.first == trait; });

    return found == held_.end() ? nullptr : &found->second;
}

// Sets a trait, replacing its old value. This is the only place the type is checked (a wrong one
// throws std::invalid_argument): the form, the NFO and the wire all come through here, and none
// has its own copy of this guard. Entries are kept in trait order, not in insertion order, so two
// descriptions with the same content are equal whether the form or an NFO reading built them.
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

// Removes a trait from the description, if it has one.
void Description::drop(Trait trait) {
    std::erase_if(held_, [trait](const auto& pair) { return pair.first == trait; });
}

// "Fill in the blanks": a trait we have stays, a trait we lack comes from `from`.
Description& Description::operator+=(const Description& from) {
    for (const auto& [trait, value] : from.held_)
        if (!has(trait)) set(trait, value);

    return *this;
}

}
