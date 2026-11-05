#include "twa/plan.hpp"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#include "drafts.hpp"

// The lens: what Tidy up would do with every item of a library, worked out as soon as the library
// is entered, without touching anything. It is a plan without the network: the same path that
// tidying up takes (`planned`, then `with_approvals`), with the approvals of the files whose prints
// are kept already, and the answers of the cache in .twa/matches.json in place of the sources
// (`matched` `offline`). The sources are never asked, and nothing on disk changes. That way the lens
// and the plan window say the same thing: one truth, not two rules that could drift apart.
//
// Turning the plan into rows (`judged`) is a separate pure function, and so is the verdict of an
// item (`verdict`): what the person should know about it at a glance. The plan window marks its
// rows by the same verdict.
namespace twa::shelf {

// Plans the library with the approvals it keeps and matches it from the cache alone
// (`Search::offline`), with no network. The running times of the film files come from the cache
// too, where a tidying run left them.
talcite::Promise<Plan> reckoned(Library on, codecs::Readers readers, Search search, codecs::Json json) {
    return reckoned(std::move(on), std::move(readers), std::move(search), std::move(json), std::shared_ptr<Reckoning>{});
}

// The same with a reckoning of the library (`kept`, none for a drawing from the disk alone): the
// entries of the root that have not changed since the last planning are not drawn again. The
// approvals and the matching always run anew, since the ledger and the cache in .twa/matches.json
// may have changed in between.
talcite::Promise<Plan> reckoned(Library on, codecs::Readers readers, Search search, codecs::Json json, std::shared_ptr<Reckoning> kept) {
    search.offline = true;

    return planned(std::move(on), std::move(readers), std::move(kept))
        .then([json](Plan made) { return with_approvals(std::move(made), json, false); })
        .then([search = std::move(search), json](Plan made) mutable { return matched(std::move(made), std::move(search), std::move(json)); });
}

// What the lens says of an item, from its standing: in order and certain only with an approval, as
// the plan settles them. An item that waits for the person says why: a candidate a source proposes
// and the program chose (`proposed`), only what the name or an NFO tells (`guessed`), candidates
// among which nothing was chosen (`choosing`), an identical copy of another film (`copy`), another
// version where it would go (`version`), or a doubt about its parts or tags (`doubted`). A copy, a
// version and a doubt come first, since approving does not settle them. An item the plan knows
// nothing about, but for which the sources gave candidates, waits for a choice too.
Verdict verdict(const Placement& one) {
    const bool chosen = candidate_of(one) != nullptr;

    switch (one.standing) {
        case Standing::tidy: return Verdict::tidy;
        case Standing::certain: return Verdict::certain;
        case Standing::clashing: return Verdict::clashing;
        case Standing::unknown: return one.candidates.empty() ? Verdict::unknown : Verdict::choosing;
        case Standing::doubtful: break;
    }

    if (one.twin) return Verdict::copy;

    if (disputed(one)) return Verdict::version;

    if (!one.doubts.empty()) return Verdict::doubted;

    if (chosen) return Verdict::proposed;

    if (!one.candidates.empty()) return Verdict::choosing;

    return Verdict::guessed;
}

// Whether something already stands at the item's place and waits for the person's answer: another
// version of a film (`Placement::rival`), or tracks and files of an album it would meet there
// (`Placement::contests`).
bool disputed(const Placement& one) { return one.rival.has_value() || !one.contests.empty(); }

// The person's answer about one clash of an album, by the file coming in; none while unanswered.
const Ruling* ruling_of(const Placement& one, const Contest& contest) {
    const auto found = std::find_if(one.rulings.begin(), one.rulings.end(),
                                    [&contest](const Ruling& each) { return each.incoming == contest.incoming; });

    return found == one.rulings.end() ? nullptr : &*found;
}

// The candidate the item follows (`Placement::chosen`), or null when it follows none: nothing is
// chosen, or the number lies outside the list.
const Candidate* candidate_of(const Placement& one) {
    return one.chosen && *one.chosen < one.candidates.size() ? &one.candidates[*one.chosen].candidate : nullptr;
}

// The same for an item that may change, so the candidate can take what the sources add to it.
Candidate* candidate_of(Placement& one) {
    return one.chosen && *one.chosen < one.candidates.size() ? &one.candidates[*one.chosen].candidate : nullptr;
}

// One row per place of each item: its verdict, the identity it follows (the chosen or the deciding
// candidate, in the language from the settings), how many candidates it has, where it would go and
// whether it moves at all, and what the verdict rests on: the proposing source and how sure the plan
// is, what a guess comes from, the first doubt, the film a copy repeats. An item spread over several
// places (a series with a season pack and loose episodes) gives a row to each of them.
std::vector<Judgment> judged(const Plan& plan) {
    std::vector<Judgment> made;

    for (const Placement& one : plan.placements) {
        Judgment each;

        each.from = one.from;
        each.verdict = verdict(one);
        each.candidates = one.candidates.size();
        each.to = one.to;
        each.moves = !one.steps.empty();

        if (const Candidate* followed = candidate_of(one)) {
            each.identity = followed->card.identity;
            each.source = followed->source;
            each.confidence = confidence(one);
        }

        if (one.recognition) each.evidence = one.recognition->evidence;

        if (!one.doubts.empty()) each.doubt = one.doubts.front();

        if (one.twin) each.twin = *one.twin;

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
