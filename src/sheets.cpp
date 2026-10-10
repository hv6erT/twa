#include "sheets.hpp"

#include <algorithm>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

// What a film is made of, in one read-only line: the cuts by label (the main one in a word from the
// language file), for a cut in parts how many there are, and how many extras. Numbers come after a
// colon, as everywhere, because `Lang` does not inflect plurals. A film with one file and no extras
// gets no line (an empty string). The card (above its page of fields), the quick view and Info show
// this line.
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

}
