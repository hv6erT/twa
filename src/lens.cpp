#include "twa/plan.hpp"

#include <memory>
#include <utility>
#include <vector>

#include "drafts.hpp"

// The lens: what Tidy up would do with every item of a library, worked out as soon as the library
// is entered, without touching anything. It is a plan without the network: the same path that
// tidying up takes (`planned`, then `matched`), except that matching runs `offline`. Only the
// cache in .twa/matches.json answers, the sources are never asked, and the cache on disk does not
// change. That way the lens and the plan window say the same thing: one truth, not two rules that
// could drift apart.
//
// Turning the plan into rows (`judged`) is a separate pure function.
namespace twa::shelf {

// Plans the library and matches it from the cache alone (`Search::offline`), with no network. The
// running times of the film files come from the cache too, where a tidying run left them.
talcite::Promise<Plan> reckoned(Library on, codecs::Readers readers, Search search, codecs::Json json) {
    search.offline = true;

    return planned(std::move(on), std::move(readers))
        .then([search = std::move(search), json = std::move(json)](Plan made) mutable {
            return matched(std::move(made), std::move(search), std::move(json));
        });
}

// The same with a reckoning of the library (`kept`): the entries of the root that have not changed
// since the last planning are not drawn again. Matching always runs anew, since the cache in
// .twa/matches.json may have changed in between.
talcite::Promise<Plan> reckoned(Library on, codecs::Readers readers, Search search, codecs::Json json, std::shared_ptr<Reckoning> kept) {
    search.offline = true;

    return planned(std::move(on), std::move(readers), std::move(kept))
        .then([search = std::move(search), json = std::move(json)](Plan made) mutable {
            return matched(std::move(made), std::move(search), std::move(json));
        });
}

// One row per place of each item: its state, the identity it follows (the chosen or the deciding
// candidate, in the language from the settings), how many candidates it has and where it would go.
// An item spread over several places (a series with a season pack and loose episodes) gives a row
// to each of them.
std::vector<Judgment> judged(const Plan& plan) {
    std::vector<Judgment> made;

    for (const Placement& one : plan.placements) {
        Judgment each;

        each.from = one.from;
        each.standing = one.standing;
        each.candidates = one.candidates.size();
        each.to = one.to;

        if (one.chosen && *one.chosen < one.candidates.size()) each.identity = one.candidates[*one.chosen].candidate.card.identity;

        made.push_back(each);

        for (const std::filesystem::path& also : one.along) {
            Judgment piece = each;

            piece.from = also;

            made.push_back(std::move(piece));
        }

        for (const Part& part : one.parts) {
            if (part.from == one.from) continue;

            Judgment piece = each;

            piece.from = part.from;

            made.push_back(std::move(piece));
        }
    }

    return made;
}

}
