#include "sheets.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/snapshot.hpp"
#include "twa/lang.hpp"
#include "mediawords.hpp"
#include "tagged.hpp"
#include "text.hpp"

namespace twa::ui {

namespace {

// How wide the names and the roles of the cast may be, and the cells after each.
constexpr int cast_name = 22;
constexpr int cast_role = 26;
constexpr int cast_gap = 2;

// The text padded with spaces to the width.
[[nodiscard]] std::string padded_to(const std::string& text, int width) {
    return text + std::string(static_cast<std::size_t>(std::max(width - talcite::measured(text).wide, 0)), ' ');
}

}

// A number with its total, as a track or a disc is numbered: 3/12, or 3 alone.
std::string numbered(const std::optional<int>& one, const std::optional<int>& of) {
    if (!one) return {};

    return of ? std::to_string(*one) + "/" + std::to_string(*of) : std::to_string(*one);
}

// What a film is made of, in one read-only line: the cuts by label (the main one in a word from the
// language file), for a cut in parts how many there are, and how many extras. Numbers come after a
// colon, as labels do in a compact line. A film with one file and no extras gets no line (an empty
// string). The card (above its page of fields), the quick view and Info show this line.
std::string composition(const shelf::Item& item) {
    const Lang& said = Lang::instance();

    const bool several = item.cuts.size() > 1 ||
                         std::any_of(item.cuts.begin(), item.cuts.end(), [](const shelf::Cut& one) { return one.parts.size() > 1; });

    std::vector<std::string> pieces;

    if (several) {
        std::string cuts;

        for (const shelf::Cut& one : item.cuts) {
            std::string named = one.label.empty() ? said.get("card", "main") : one.label;

            if (one.parts.size() > 1) named = filled(said.get("card", "parted"), {named, std::to_string(one.parts.size())});

            cuts += (cuts.empty() ? "" : ", ") + named;
        }

        pieces.push_back(filled(said.get("card", "cuts"), {cuts}));
    }

    if (!item.extras.empty()) pieces.push_back(filled(said.get("card", "extras"), {std::to_string(item.extras.size())}));

    std::string made;

    for (const std::string& one : pieces) made += (made.empty() ? "" : " · ") + one;

    return made;
}

// The card of a shelf item as the quick view shows it: its head (`headline`) with its tagline,
// and beside the poster too, when there is room there (`roomy`), what it is: the genres, the
// director and the writers, the premiere, the countries and the studios, the ids and what it is
// made of; without that room these come in a section of their own under the poster. Then the plot
// and the cast, each actor with the role, in two columns where the room has them.
void card_facts(Facts& into, const shelf::Item& item, const std::optional<shelf::Judgment>& judgment, const talcite::ui::Skin& skin,
                const Room& room) {
    const Lang& said = Lang::instance();
    const shelf::Description& told = item.card.description;
    const bool wide = roomy(room);

    headline(into, item, judgment, skin, room);

    const std::string* tagline = told.get<std::string>(shelf::Trait::tagline);

    if (wide && tagline != nullptr && !tagline->empty()) {
        line(into, inked(*tagline, "twa.info.aside"));
        beside_poster(into, into.size() - 1);
    }

    const std::size_t from = into.size();

    if (wide) into.push_back(Said{});
    else ruled(into, said.get("info", "section", "item"), {}, skin);

    const std::size_t first = into.size();

    const auto listed = [&](shelf::Trait trait, std::string_view between) {
        if (const auto* all = told.get<std::vector<std::string>>(trait); all != nullptr && !all->empty()) {
            std::string made;

            for (const std::string& one : *all) made += (made.empty() ? "" : std::string{between}) + one;

            fact(into, said.get("card", "trait", shelf::rules()[static_cast<std::size_t>(trait)].name), inked(made));
        }
    };

    listed(shelf::Trait::genre, " · ");
    listed(shelf::Trait::director, ", ");
    listed(shelf::Trait::writer, ", ");

    if (const auto* day = told.get<std::chrono::year_month_day>(shelf::Trait::premiered); day != nullptr)
        fact(into, said.get("card", "trait", "premiered"), inked(shelf::texted(shelf::Value{*day})));

    listed(shelf::Trait::country, ", ");
    listed(shelf::Trait::studio, " · ");

    const std::size_t named = into.size();

    if (const auto* ids = told.get<std::map<std::string, std::string>>(shelf::Trait::ids); ids != nullptr && !ids->empty()) {
        std::string made;

        for (const auto& [key, value] : *ids) made += (made.empty() ? "" : " · ") + key + " " + value;

        fact(into, said.get("info", "ids"), inked(made));
    }

    fact(into, said.get("info", "made"), inked(composition(item)));

    if (into.size() > named && named > first) into.insert(into.begin() + static_cast<std::ptrdiff_t>(named), Said{});

    if (wide) beside_poster(into, from);

    plot_facts(into, item, skin, room);

    const auto* cast = told.get<std::vector<shelf::Actor>>(shelf::Trait::cast);

    if (cast == nullptr || cast->empty()) return;

    ruled(into, said.get("info", "section", "cast"), {}, skin);

    int names = 0;
    int roles = 0;

    for (const shelf::Actor& one : *cast) {
        names = std::max(names, talcite::measured(one.name).wide);
        roles = std::max(roles, talcite::measured(one.role).wide);
    }

    names = std::min(names, cast_name) + cast_gap;
    roles = std::min(roles, cast_role);

    const int width = room.wide > 0 ? room.wide - 2 : 0;
    const bool paired = cast->size() > 1 && width >= 2 * (names + roles) + cast_gap + 1;
    const std::size_t rows = paired ? (cast->size() + 1) / 2 : cast->size();

    const auto actor = [&](Inked& made, const shelf::Actor& one, bool padded) {
        made.add(padded_to(cut_to(one.name, names - cast_gap, U'…'), names));
        made.add(padded ? padded_to(cut_to(one.role, roles, U'…'), roles + cast_gap + 1) : cut_to(one.role, roles, U'…'), "twa.info.aside");
    };

    for (std::size_t row = 0; row < rows; ++row) {
        Inked made;

        made.add(" ");
        actor(made, (*cast)[row], paired && row + rows < cast->size());

        if (paired && row + rows < cast->size()) actor(made, (*cast)[row + rows], false);

        line(into, std::move(made));
    }
}

// A piece of music that is not on the shelf, as the quick view shows it from its tags: the title
// (the file's name when the tags have none), the artists, the kind and the name on disk, then the
// album with its year, the track and the disc, the genres, the running time, and how it sounds: the
// sampling rate, the depth, the channels and the bitrate. A line whose tags are missing is left out.
std::string sounded(const talcite::meta::Description& told, const std::filesystem::path& where) {
    const Lang& said = Lang::instance();
    const shelf::Tagged tags = shelf::tags_of(told);
    const talcite::meta::Properties& sound = told.properties;

    std::string made = tags.title.empty() ? talcite::fs::to_string(where.stem()) : tags.title;

    std::string artists;

    for (const std::string& one : tags.artists) artists += (artists.empty() ? "" : ", ") + one;

    if (!artists.empty()) made += "\n" + artists;

    made += "\n" + said.get("kind", "track") + " · " + talcite::fs::to_string(where.filename()) + "\n\n";

    std::string album = tags.album;

    if (const std::optional<int> year = tags.released ? tags.released : tags.original; year && !album.empty())
        album += " (" + std::to_string(*year) + ")";

    std::string genres;

    for (const std::string& one : tags.genres) genres += (genres.empty() ? "" : ", ") + one;

    const std::optional<std::chrono::milliseconds> length = sound.duration ? sound.duration : tags.duration;

    std::string quality;

    const auto joined = [&quality](const std::string& one) { quality += (quality.empty() ? "" : " · ") + one; };

    if (sound.rate) joined(rated(*sound.rate));

    if (sound.depth) joined(std::to_string(*sound.depth) + " bit");
    if (sound.channels) joined(filled(said.counted(*sound.channels, "sound", "channels"), {std::to_string(*sound.channels)}));
    if (sound.bitrate) joined(std::to_string((*sound.bitrate + 500) / 1000) + " kbit/s");

    for (const auto& [label, text] : {std::pair{said.get("sound", "album"), album},
                                      std::pair{said.get("sound", "track"), numbered(tags.track, tags.tracks)},
                                      std::pair{said.get("sound", "disc"), numbered(tags.disc, tags.discs)},
                                      std::pair{said.get("card", "trait", "genre"), genres},
                                      std::pair{said.get("sound", "length"), length ? clocked(*length) : std::string{}},
                                      std::pair{said.get("sound", "quality"), quality}})
        if (!text.empty()) made += label + ": " + text + "\n";

    return made;
}

}
