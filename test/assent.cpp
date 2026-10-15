#include "assent.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>

#include "twa/match.hpp"

// Approvals as the person gives them in the plan window, for the trials that need approved items
// without the window: Space approves what the row shows, the candidate an item follows or else its
// recognition as a candidate by hand (`proposed`), and the choice approves it (`chosen`).

namespace stdfs = std::filesystem;

namespace {

// The plan with one item approved as its row shows it. A copy of another film and an item with
// nothing to show stay as they are.
twa::shelf::Plan approved_one(twa::shelf::Plan made, std::size_t at) {
    twa::shelf::Placement& one = made.placements[at];

    if (one.twin) return made;

    if (one.chosen && *one.chosen < one.candidates.size()) {
        const std::size_t followed = *one.chosen;

        return twa::shelf::chosen(std::move(made), at, followed).get();
    }

    if (!one.recognition) return made;

    one.candidates.push_back(twa::shelf::Ranked{twa::shelf::handmade(one.recognition->identity), 1.0, 1.0});

    const std::size_t last = one.candidates.size() - 1;

    return twa::shelf::chosen(std::move(made), at, last).get();
}

}

// The plan with every item approved as its row shows it: what is approved goes to its place from
// the layout, also when dropped in.
twa::shelf::Plan approving(twa::shelf::Plan made) {
    for (std::size_t at = 0; at < made.placements.size(); ++at) made = approved_one(std::move(made), at);

    return made;
}

// The plan with the items that start at the given paths, relative to the library, approved as
// their rows show them; the rest waits as it was.
twa::shelf::Plan approving(twa::shelf::Plan made, const std::vector<stdfs::path>& only) {
    for (std::size_t at = 0; at < made.placements.size(); ++at)
        if (std::find(only.begin(), only.end(), made.placements[at].from) != only.end()) made = approved_one(std::move(made), at);

    return made;
}
