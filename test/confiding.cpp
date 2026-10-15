#include "twa/plan.hpp"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "twa/history.hpp"
#include "twa/match.hpp"

#include "proving.hpp"

// How sure the plan is of what an item is, in five words instead of a percentage: the rules that
// pick the word for an item and for a candidate.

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

    ought(confidence(bare) == std::optional<Confidence>{Confidence::minimal});

    Placement copy;

    copy.twin = stdfs::path{"Heat (1995)/Heat (1995).mkv"};

    ought(!confidence(copy).has_value());

    Placement named;

    named.recognition = known("Alien", 1979, Certainty::high);

    ought(confidence(named) == std::optional<Confidence>{Confidence::high});

    named.recognition->certainty = Certainty::fair;

    ought(confidence(named) == std::optional<Confidence>{Confidence::medium});

    named.recognition->certainty = Certainty::low;

    ought(confidence(named) == std::optional<Confidence>{Confidence::low});

    // Database ids in the item's own NFO.
    Placement identified;

    identified.recognition = known("Alien", 1979, Certainty::fair, {Evidence::nfo, Evidence::ids});

    ought(confidence(identified) == std::optional<Confidence>{Confidence::full});

    // Ids the person took back leave the name to speak.
    identified.approval = Approval{Approval::Way::revoked};

    ought(confidence(identified) == std::optional<Confidence>{Confidence::medium});

    // An id a release's NFO names leads to the film, but the release group wrote it.
    Placement released;

    released.recognition = known("Dyrygent", 1979, Certainty::low, {Evidence::name, Evidence::release});

    ought(confidence(released) == std::optional<Confidence>{Confidence::high});

    // The program's choice, then the person's.
    Placement matched;

    matched.recognition = known("Solaris", std::nullopt, Certainty::low);
    matched.candidates = {scored(0.95, 1972), scored(0.5, 2002)};
    matched.chosen = 0;

    ought(confidence(matched) == std::optional<Confidence>{Confidence::high});

    matched.confirmed = true;

    ought(confidence(matched) == std::optional<Confidence>{Confidence::full});

    // Two that fit about equally raise a bare title to medium; a feeble best leaves it low; a
    // rejection of all of them leaves the name alone.
    Placement open;

    open.recognition = known("Solaris", std::nullopt, Certainty::low);
    open.candidates = {scored(0.93, 2002), scored(0.9, 1972)};

    ought(confidence(open) == std::optional<Confidence>{Confidence::medium});

    open.candidates = {scored(0.5, 2002)};

    ought(confidence(open) == std::optional<Confidence>{Confidence::low});

    open.candidates = {scored(0.1, 2002)};

    ought(confidence(open) == std::optional<Confidence>{Confidence::low});

    open.candidates = {scored(0.93, 2002), scored(0.9, 1972)};
    open.confirmed = true;

    ought(confidence(open) == std::optional<Confidence>{Confidence::low});

    // A candidate's index outside its list is no choice.
    Placement beyond;

    beyond.recognition = known("Alien", 1979, Certainty::high);
    beyond.candidates = {scored(0.95)};
    beyond.chosen = 3;
    beyond.confirmed = true;

    ought(confidence(beyond) == std::optional<Confidence>{Confidence::high});
}

// The word for a candidate follows its score: assured is high, likely medium, a faint resemblance
// low, less minimal; never full, which only a person or ids give. The contested candidates are those
// too close to the best for it to decide.
TRIAL("Confidence: a candidate's word follows its score, and the contested ones stand close to the best") {
    ought(confidence(scored(1.0)) == Confidence::high);
    ought(confidence(scored(0.85)) == Confidence::high);
    ought(confidence(scored(0.84)) == Confidence::medium);
    ought(confidence(scored(0.6)) == Confidence::medium);
    ought(confidence(scored(0.59)) == Confidence::low);
    ought(confidence(scored(0.35)) == Confidence::low);
    ought(confidence(scored(0.34)) == Confidence::minimal);

    // A high score on little evidence is not assured.
    ought(confidence(Ranked{film("Film", 2000, "1"), 0.95, 0.5}) == Confidence::medium);

    same(contested({}), std::size_t{0});
    same(contested({scored(0.95)}), std::size_t{1});
    same(contested({scored(0.95), scored(0.8)}), std::size_t{1});
    same(contested({scored(0.95), scored(0.9), scored(0.86), scored(0.5)}), std::size_t{3});
}

