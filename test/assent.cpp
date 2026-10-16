#include "assent.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include "twa/codecs.hpp"
#include "twa/match.hpp"

// Approvals as the person gives them in the plan window, for the trials that need approved items
// without the window: Space approves what the row shows, the candidate an item follows or else its
// recognition as a candidate by hand (`proposed`), and the choice approves it (`chosen`). And the
// other decision of a drop: an item brought in as it is (`brought_in`).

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

// The drop plan with the items that start at the given paths brought in as they are, as the
// decision window's "Bring it in as it is" does, and computed anew as the window has it computed
// (`drawn`); without paths, every item.
twa::shelf::Plan brought_in(const twa::shelf::Plan& plan, const std::vector<stdfs::path>& only) {
    std::vector<twa::shelf::Change> changes;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        const twa::shelf::Placement& one = plan.placements[at];

        if (!only.empty() && std::find(only.begin(), only.end(), one.from) == only.end()) continue;

        twa::shelf::Change made;
        made.item = at;
        made.candidates = one.candidates;
        made.chosen = one.chosen;
        made.approval = one.approval;
        made.brought = true;

        changes.push_back(std::move(made));
    }

    return twa::shelf::drawn(plan, std::move(changes), twa::shelf::Search{}, twa::codecs::json()).get();
}
