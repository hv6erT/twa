#include "meter.hpp"

#include <string>
#include <utility>

#include "talcite/encoding.hpp"
#include "twa/lang.hpp"

#include "matchwords.hpp"

// The meter of confidence: one element for every window that says how sure twa is of what a thing
// is, the plan window's rows and pane, the candidates of the decision window and the lens line of
// the panel. Five segments, as many lit as the level is high (`shelf::Confidence`: minimal lights
// one, full all five), in the level's role; the rest empty. What it rests on changes the glyph: a
// source, an approval or the item's own ids light full segments, the name on disk alone thin ones,
// and while the sources are asked a light runs along empty segments. The glyphs come from the skin,
// with ASCII among them, and the colors from its roles, so the meter is drawn as text with marks
// (`Inked`): a table cell takes it as it is (`talcite::ui::TableCell::marks`), and so does a label.
namespace twa::ui {

namespace {

// How many beats one run of the light takes: one per segment and a pause of four, so that the eye
// sees it go and start again.
constexpr std::size_t sweep = meter_cells + 4;

// How many frames the turning glyph of a thing being asked about has in the skin.
constexpr std::size_t frames = 10;

// How many segments a level lights: one for minimal, up to five for full.
std::size_t lit_of(shelf::Confidence level) { return static_cast<std::size_t>(level) + 1; }

}

// Appends a piece of text, in the role given or in none; a piece right after one in the same role
// widens that mark instead of adding another.
void Inked::add(std::string_view piece, const std::string& role) {
    if (!role.empty() && !piece.empty()) {
        if (!marks.empty() && marks.back().role == role && marks.back().upto == text.size()) marks.back().upto += piece.size();
        else marks.push_back(talcite::ui::Mark{0, text.size(), text.size() + piece.size(), role});
    }

    text += piece;
}

// Appends another inked text, its marks moved to where it lands.
void Inked::add(const Inked& more) {
    for (talcite::ui::Mark one : more.marks) {
        one.from += text.size();
        one.upto += text.size();

        marks.push_back(std::move(one));
    }

    text += more.text;
}

// The meter of a sureness as text with marks: the segments in their glyphs and roles; for a thing
// being asked about the light stands at the segment of the beat, a dimmer one behind it.
Inked metered(const Sureness& one, const talcite::ui::Skin& skin, std::size_t beat) {
    Inked made;

    const auto put = [&made, &skin](const char* glyph, const std::string& role) { made.add(talcite::utf8::encode(skin.glyph(glyph)), role); };

    const std::size_t lit = lit_of(one.level);
    const std::size_t head = beat % sweep;

    for (std::size_t at = 0; at < meter_cells; ++at) {
        switch (one.ground) {
            case Ground::source:
                if (at < lit) put("twa.meter.lit", std::string{"twa.meter."} + confident(one.level));
                else put("twa.meter.empty", "twa.meter.empty");

                break;
            case Ground::name:
                if (at < lit) put("twa.meter.guess", "twa.meter.guess");
                else put("twa.meter.empty", "twa.meter.empty");

                break;
            case Ground::asking:
                if (at == head) put("twa.meter.lit", "twa.meter.beam");
                else if (at + 1 == head) put("twa.meter.lit", "twa.meter.trail");
                else put("twa.meter.empty", "twa.meter.empty");

                break;
            case Ground::none: put("twa.meter.empty", "twa.meter.empty"); break;
        }
    }

    return made;
}

// The sureness in words, as the pane and the decision window say it next to the meter: the level,
// whatever it rests on (the meter's glyph and the line's grounds tell a source from a name), that
// the sources are being asked, or that nothing is known.
std::string sure_word(const Sureness& one) {
    const Lang& said = Lang::instance();

    switch (one.ground) {
        case Ground::source:
        case Ground::name: return said.get("plan", "confidence", confident(one.level));
        case Ground::asking: return said.get("plan", "confidence", "asking");
        case Ground::none: break;
    }

    return said.get("plan", "confidence", "none");
}

// The skin's key of the turning glyph's frame at a beat: the frames in turn, so it turns.
std::string pending_key(std::size_t beat) { return "twa.state.pending." + std::to_string(beat % frames); }

// The glyph of a thing being asked about at a beat (`pending_key`).
std::string pending_glyph(const talcite::ui::Skin& skin, std::size_t beat) { return talcite::utf8::encode(skin.glyph(pending_key(beat))); }

}
