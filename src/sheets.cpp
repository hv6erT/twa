#include "sheets.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/lang.hpp"
#include "tagged.hpp"

namespace twa::ui {

namespace {

// A running time as the players show it: m:ss, or h:mm:ss from an hour.
std::string clocked(std::chrono::milliseconds much) {
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(much).count();
    const long long hours = seconds / 3600;
    const long long minutes = seconds / 60 % 60;
    const long long rest = seconds % 60;

    char made[32];

    if (hours > 0) std::snprintf(made, sizeof made, "%lld:%02lld:%02lld", hours, minutes, rest);
    else std::snprintf(made, sizeof made, "%lld:%02lld", minutes, rest);

    return made;
}

// A number with its total, as a track or a disc is numbered: 3/12, or 3 alone.
std::string numbered(const std::optional<int>& one, const std::optional<int>& of) {
    if (!one) return {};

    return of ? std::to_string(*one) + "/" + std::to_string(*of) : std::to_string(*one);
}

// A sampling rate in kilohertz with the language's decimal separator, without a zero after it:
// 44,1 kHz in Polish, 48 kHz rather than 48.0 kHz.
std::string rated(std::uint32_t hertz) {
    std::string made = std::to_string(hertz / 1000);

    if (const std::uint32_t tenth = hertz % 1000 / 100; tenth != 0)
        made += Lang::instance().get("meta", "decimal") + std::to_string(tenth);

    return made + " kHz";
}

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

// The card as text to read; the quick view of a shelf item shows it under the poster. At the top
// come the title with years, the kind and the name on disk, and the composition; then the traits in
// the order of the rule table, under the card's labels. Plot, outline and cast go as a paragraph
// under their label, because in a "Label: value" line a wrapped plot would lose whose it is. An
// absent trait gets no line, and neither does an empty value.
std::string sheet(const shelf::Item& item) {
    const Lang& said = Lang::instance();
    const shelf::Identity& who = item.card.identity;
    const shelf::Nature& nature = shelf::nature(who.kind);

    std::string made = who.title;

    if (const std::string years = shelf::yeared(who.years, nature.ranged); !years.empty())
        made += (made.empty() ? "" : " ") + std::string{"("} + years + ")";

    if (!who.by.empty()) made += "\n" + who.by;

    made += "\n" + said.get("kind", nature.name) + " · " + talcite::fs::to_string(item.path.filename());

    if (const std::string parts = composition(item); !parts.empty()) made += "\n" + parts;

    std::string lines;
    std::string paragraphs;

    for (const shelf::Rule& rule : shelf::rules()) {
        if (!shelf::has(rule.kinds, who.kind)) continue;

        for (const auto& [trait, value] : item.card.description.all()) {
            if (trait != rule.trait) continue;

            const std::string label = said.get("card", "trait", rule.name);

            std::string text = std::holds_alternative<bool>(value) ? said.get("card", std::get<bool>(value) ? "yes" : "no")
                                                                    : shelf::texted(value);

            if (text.empty()) continue;

            if (trait == shelf::Trait::plot || trait == shelf::Trait::outline || rule.holds<std::vector<shelf::Actor>>())
                paragraphs += "\n" + label + ":\n" + text + "\n";
            else
                lines += label + ": " + text + "\n";
        }
    }

    if (!lines.empty()) made += "\n\n" + lines;
    else made += "\n";

    made += paragraphs;

    return made;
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
