#include "sheets.hpp"

#include <algorithm>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

// **Z czego film się składa** (L11c), w jednym wierszu, tylko do odczytu: wersje po etykiecie
// (główna słowem z języka), przy wersji w częściach — ile ich, i ile dodatków. Liczby po
// dwukropku, jak wszędzie, bo `Lang` liczby mnogiej nie odmienia. Film z jednym plikiem i bez
// dodatków wiersza nie ma. Mówi to karta (nad stroną pól), szybki podgląd i Info.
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

// **Karta jako tekst do czytania** — szybki podgląd pozycji półki (U6) pokazuje ją pod plakatem.
// Na górze tytuł z latami, rodzaj i nazwa na dysku, skład; dalej cechy w porządku tabeli reguł,
// etykietami karty. Fabuła, zarys i obsada idą akapitem pod etykietą — w wierszu „Etykieta:
// wartość" zawinięta fabuła zgubiłaby, czyja jest. Cechy nieobecnej nie ma, wiersza pustego też.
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
