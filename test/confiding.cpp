#include "twa/plan.hpp"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/encoding.hpp"
#include "talcite/mark.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"
#include "twa/match.hpp"
#include "twa/skins.hpp"

#include "meter.hpp"

#include "tal/testing.hpp"

// How sure the plan is of what an item is, in five words instead of a percentage: the rules that
// pick the word for an item and for a candidate, and the meter every window draws it with
// (`metered`): its segments, their glyphs and roles, and its words.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A film recognized as the given title and year, with the given certainty and evidence.
Recognition known(std::string title, std::optional<int> year, Certainty certainty, std::vector<Evidence> evidence = {Evidence::name}) {
    Recognition made;

    made.identity.kind = Kind::movie;
    made.identity.title = std::move(title);
    made.identity.years.from = year;
    made.certainty = certainty;
    made.evidence = std::move(evidence);

    return made;
}

// A candidate film with a title and a year from the given source.
Candidate film(std::string title, int year, std::string id) {
    Candidate made;

    made.source = "tmdb";
    made.id = std::move(id);
    made.card.identity.kind = Kind::movie;
    made.card.identity.title = std::move(title);
    made.card.identity.years.from = year;

    return made;
}

// A candidate ranked with the given score over the whole evidence.
Ranked scored(double score, int year = 2000) { return Ranked{film("Film", year, std::to_string(year)), score, 1.0}; }

}

// The word for an item: an approval, a person's choice or the item's own database ids leave no
// doubt, the program's choice and an id a release's NFO names are high, the name on disk speaks
// without a choice, and the sources can raise it when several candidates fit about equally. A copy
// has none, and an item known by nothing is minimal.
TRIAL("Confidence: an item's word comes from its strongest evidence") {
    Placement bare;

    OUGHT(confidence(bare) == std::optional<Confidence>{Confidence::minimal});

    Placement copy;

    copy.twin = stdfs::path{"Heat (1995)/Heat (1995).mkv"};

    OUGHT(!confidence(copy).has_value());

    Placement named;

    named.recognition = known("Alien", 1979, Certainty::high);

    OUGHT(confidence(named) == std::optional<Confidence>{Confidence::high});

    named.recognition->certainty = Certainty::fair;

    OUGHT(confidence(named) == std::optional<Confidence>{Confidence::medium});

    named.recognition->certainty = Certainty::low;

    OUGHT(confidence(named) == std::optional<Confidence>{Confidence::low});

    // Database ids in the item's own NFO.
    Placement identified;

    identified.recognition = known("Alien", 1979, Certainty::fair, {Evidence::nfo, Evidence::ids});

    OUGHT(confidence(identified) == std::optional<Confidence>{Confidence::full});

    // Ids the person took back leave the name to speak.
    identified.approval = Approval{Approval::Way::revoked};

    OUGHT(confidence(identified) == std::optional<Confidence>{Confidence::medium});

    // An id a release's NFO names leads to the film, but the release group wrote it.
    Placement released;

    released.recognition = known("Dyrygent", 1979, Certainty::low, {Evidence::name, Evidence::release});

    OUGHT(confidence(released) == std::optional<Confidence>{Confidence::high});

    // The program's choice, then the person's.
    Placement matched;

    matched.recognition = known("Solaris", std::nullopt, Certainty::low);
    matched.candidates = {scored(0.95, 1972), scored(0.5, 2002)};
    matched.chosen = 0;

    OUGHT(confidence(matched) == std::optional<Confidence>{Confidence::high});

    matched.confirmed = true;

    OUGHT(confidence(matched) == std::optional<Confidence>{Confidence::full});

    // Two that fit about equally raise a bare title to medium; a feeble best leaves it low; a
    // rejection of all of them leaves the name alone.
    Placement open;

    open.recognition = known("Solaris", std::nullopt, Certainty::low);
    open.candidates = {scored(0.93, 2002), scored(0.9, 1972)};

    OUGHT(confidence(open) == std::optional<Confidence>{Confidence::medium});

    open.candidates = {scored(0.5, 2002)};

    OUGHT(confidence(open) == std::optional<Confidence>{Confidence::low});

    open.candidates = {scored(0.1, 2002)};

    OUGHT(confidence(open) == std::optional<Confidence>{Confidence::low});

    open.candidates = {scored(0.93, 2002), scored(0.9, 1972)};
    open.confirmed = true;

    OUGHT(confidence(open) == std::optional<Confidence>{Confidence::low});

    // A candidate's index outside its list is no choice.
    Placement beyond;

    beyond.recognition = known("Alien", 1979, Certainty::high);
    beyond.candidates = {scored(0.95)};
    beyond.chosen = 3;
    beyond.confirmed = true;

    OUGHT(confidence(beyond) == std::optional<Confidence>{Confidence::high});
}

// The word for a candidate follows its score: assured is high, likely medium, a faint resemblance
// low, less minimal; never full, which only a person or ids give. The contested candidates are those
// too close to the best for it to decide.
TRIAL("Confidence: a candidate's word follows its score, and the contested ones stand close to the best") {
    OUGHT(confidence(scored(1.0)) == Confidence::high);
    OUGHT(confidence(scored(0.85)) == Confidence::high);
    OUGHT(confidence(scored(0.84)) == Confidence::medium);
    OUGHT(confidence(scored(0.6)) == Confidence::medium);
    OUGHT(confidence(scored(0.59)) == Confidence::low);
    OUGHT(confidence(scored(0.35)) == Confidence::low);
    OUGHT(confidence(scored(0.34)) == Confidence::minimal);

    // A high score on little evidence is not assured.
    OUGHT(confidence(Ranked{film("Film", 2000, "1"), 0.95, 0.5}) == Confidence::medium);

    SAME(contested({}), std::size_t{0});
    SAME(contested({scored(0.95)}), std::size_t{1});
    SAME(contested({scored(0.95), scored(0.8)}), std::size_t{1});
    SAME(contested({scored(0.95), scored(0.9), scored(0.86), scored(0.5)}), std::size_t{3});
}


namespace {

// The marks of an inked text as "role:from-upto" in a line, so a failure shows them all.
std::string spans(const twa::ui::Inked& one) {
    std::string made;

    for (const talcite::ui::Mark& each : one.marks)
        made += (made.empty() ? "" : " ") + each.role + ":" + std::to_string(each.from) + "-" + std::to_string(each.upto);

    return made;
}

// The glyph of the skin as UTF-8, so many times over.
std::string times(const talcite::ui::Skin& skin, const char* glyph, int many) {
    std::string made;

    for (int at = 0; at < many; ++at) made += talcite::utf8::encode(skin.glyph(glyph));

    return made;
}

}

// The meter lights as many segments as the level is high, minimal one and full all five, in the
// level's role, and leaves the rest empty, one mark for each run of a role; the name alone lights
// thin segments in a role of its own; nothing known leaves all five empty. In ASCII the glyphs are
// told apart by their shapes as well.
TRIAL("Meter: segments lit by the level, thin for the name alone, empty for nothing") {
    talcite::ui::Skin skin = twa::skins::read("mono").get();

    skin.unicode(true);

    const std::size_t one = talcite::utf8::encode(skin.glyph("twa.meter.lit")).size();

    const twa::ui::Inked high = twa::ui::metered({twa::ui::Ground::source, Confidence::high}, skin, 0);

    SAME(high.text, times(skin, "twa.meter.lit", 4) + times(skin, "twa.meter.empty", 1));
    SAME(spans(high), "twa.meter.high:0-" + std::to_string(4 * one) + " twa.meter.empty:" + std::to_string(4 * one) + "-" + std::to_string(5 * one));

    SAME(spans(twa::ui::metered({twa::ui::Ground::source, Confidence::full}, skin, 0)), "twa.meter.full:0-" + std::to_string(5 * one));
    SAME(spans(twa::ui::metered({twa::ui::Ground::source, Confidence::minimal}, skin, 0)),
         "twa.meter.minimal:0-" + std::to_string(one) + " twa.meter.empty:" + std::to_string(one) + "-" + std::to_string(5 * one));

    const twa::ui::Inked named = twa::ui::metered({twa::ui::Ground::name, Confidence::low}, skin, 0);
    const std::size_t thin = talcite::utf8::encode(skin.glyph("twa.meter.guess")).size();

    SAME(named.text, times(skin, "twa.meter.guess", 2) + times(skin, "twa.meter.empty", 3));
    SAME(spans(named), "twa.meter.guess:0-" + std::to_string(2 * thin) + " twa.meter.empty:" + std::to_string(2 * thin) + "-" +
                           std::to_string(2 * thin + 3 * one));

    SAME(spans(twa::ui::metered({}, skin, 0)), "twa.meter.empty:0-" + std::to_string(5 * one));

    skin.unicode(false);

    SAME(twa::ui::metered({twa::ui::Ground::source, Confidence::medium}, skin, 0).text, std::string{"###.."});
    SAME(twa::ui::metered({twa::ui::Ground::name, Confidence::medium}, skin, 0).text, std::string{"===.."});
}

// While the sources are asked, a light runs along the empty segments, one segment a beat with a
// dimmer one behind it, and a pause of four beats after the last; the turning glyph of the mark
// goes through the skin's ten frames.
TRIAL("Meter: the light runs while the sources are asked, and the mark turns") {
    talcite::ui::Skin skin = twa::skins::read("mono").get();

    const twa::ui::Sureness asking{twa::ui::Ground::asking};

    SAME(spans(twa::ui::metered(asking, skin, 0)), std::string{"twa.meter.beam:0-1 twa.meter.empty:1-5"});
    SAME(spans(twa::ui::metered(asking, skin, 2)), std::string{"twa.meter.empty:0-1 twa.meter.trail:1-2 twa.meter.beam:2-3 twa.meter.empty:3-5"});
    SAME(spans(twa::ui::metered(asking, skin, 5)), std::string{"twa.meter.empty:0-4 twa.meter.trail:4-5"});
    SAME(spans(twa::ui::metered(asking, skin, 6)), std::string{"twa.meter.empty:0-5"});
    SAME(spans(twa::ui::metered(asking, skin, 9)), spans(twa::ui::metered(asking, skin, 0)));

    SAME(twa::ui::metered(asking, skin, 0).text, std::string{"#...."});

    OUGHT(twa::ui::pending_glyph(skin, 0) != twa::ui::pending_glyph(skin, 1));
    SAME(twa::ui::pending_glyph(skin, 3), twa::ui::pending_glyph(skin, 13));
}

// An inked text takes pieces with and without a role and other inked texts, their marks moved to
// where they land; a piece in the role of the mark right before it widens that mark.
TRIAL("Meter: an inked text joins its pieces and their marks") {
    twa::ui::Inked made;

    made.add("Pewność ");
    made.add("ab", "x");
    made.add("cd", "x");

    twa::ui::Inked more;

    more.add("e", "y");

    made.add(more);

    SAME(made.text, std::string{"Pewność abcde"});
    SAME(spans(made), std::string{"x:10-14 y:14-15"});
}

// The words beside the meter: the level, whether a source or the name alone gives it; that the
// sources are being asked; that nothing is known.
TRIAL("Meter: the words for how sure") {
    SAME(twa::ui::sure_word({twa::ui::Ground::source, Confidence::high}), std::string{"high"});
    SAME(twa::ui::sure_word({twa::ui::Ground::name, Confidence::low}), std::string{"low"});
    SAME(twa::ui::sure_word({twa::ui::Ground::asking}), twa::Lang::instance().get("plan", "confidence", "asking"));
    SAME(twa::ui::sure_word({}), twa::Lang::instance().get("plan", "confidence", "none"));
}
