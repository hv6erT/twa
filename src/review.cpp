#include "review.hpp"

#include <algorithm>
#include <utility>
#include <variant>

#include "twa/match.hpp"

#include "approvals.hpp"
#include "pictures.hpp"
#include "serials.hpp"

// What the plan window shows and what the person decides in it, without the screen and without the
// disk: the review of a plan. It holds the plan as last computed, the section of every item (fixed
// when the plan comes, so that no row moves under the cursor), the ticks, the person's decisions,
// what the sources answered about each item, and what of all that the plan does not show yet.
//
// A tick means "do what the row shows". When tidying, an item not approved shows what it is
// proposed to be (the candidate that decides, or the guess from its name), so ticking it is the
// approval of that proposal, and unticking takes such an approval back; a decision in the window
// (`decide`) ticks it too. An approved item in its place stands in the hidden section, ticked; its
// untick takes the approval back when carried out. One that lacks an NFO, the story in one or a
// poster, or whose source has changed (`Placement::lacking`), stands apart, to fill in, ticked: its
// tick fills in what it lacks, and its untick leaves it as it is, still approved. Dropping works
// the same way: an item waits unticked, outside the library, until a tick approves what its row
// shows and it goes to its place; only the decision window brings it in as it is, unapproved, as a
// decision of its own (`brought`). What the sources recognize with high confidence the window ticks
// itself, as Space would (`assured`), unless the person has said something about the item.
// When undoing, a tick undoes.
//
// The plan is computed again on the pool after every change of what an item follows: the window asks
// `redraw` for what changed, has the pool compute it, and gives the result back to `Review::drawn`.
// One computation is on its way at a time, and only its own result is taken; what changed meanwhile
// goes in the next one. An item changed since the plan in hand is `pending` and cannot be ticked
// until its row says what a tick would do.
//
// The sources' answers come by the item's path, with the turn they were asked in (`answered`): an
// answer of a turn given up (`aborted`) or meant for an item asked again since is refused.
namespace twa::ui {

namespace {

// The section of an item when the plan comes. Tidying and dropping: what is approved and in place
// is tidy, or to fill in when it lacks something, what is approved and has something to do moves,
// everything else waits for approval. An
// approval decided just before the window (Recognize as..., `confirmed`) is the window's decision,
// so its item waits for approval like any other, decided already. Undoing and redoing approve
// nothing: the plan's standing sorts them, and what an undo from the panels leaves as it is stays
// in a section of its own.
Section sectioned(const shelf::Plan& plan, const shelf::Placement& one) {
    if (plan.cause == shelf::Cause::tidy || plan.cause == shelf::Cause::drop) {
        if (!shelf::approved(one) || (one.confirmed && one.approval)) return Section::approve;

        if (!one.steps.empty() || one.standing == shelf::Standing::clashing) return Section::move;

        return one.lacking ? Section::fill : Section::tidy;
    }

    if (one.staying) return Section::stays;

    switch (one.standing) {
        case shelf::Standing::certain:
        case shelf::Standing::doubtful: return Section::ready;
        case shelf::Standing::clashing: return Section::clashing;
        case shelf::Standing::unknown: return Section::unknown;
        case shelf::Standing::tidy: return Section::tidy;
    }

    return Section::unknown;
}

// Whether a listed candidate is the given one, by its key or by a key merged into it.
bool same_work(const shelf::Candidate& listed, const shelf::Candidate& wanted) {
    const std::string key = keyed(wanted);

    return keyed(listed) == key || std::find(listed.also.begin(), listed.also.end(), key) != listed.also.end();
}

}

// Takes a plan: the sections of its items, which stay as they are, and the ticks they start with.
// What is approved and moves is ticked, unless its place is taken or another version at its place
// waits for the person's answer, and so is what is tidy (unticking it takes the approval back) and
// what is to fill in;
// what waits for approval is not, when tidying and when dropping alike (a drop ticks what the
// sources recognize with high confidence later, `assured`, once nothing is asked about it); when
// undoing, what is certain. A plan for a folder (`Plan::scope`) starts narrowed to it (`narrow`).
Review::Review(shelf::Plan plan) : plan_(std::make_shared<const shelf::Plan>(std::move(plan))), items_(plan_->placements.size()) {
    for (std::size_t at = 0; at < items_.size(); ++at) {
        const shelf::Placement& one = plan_->placements[at];
        Item& mine = items_[at];

        mine.section = sectioned(*plan_, one);
        mine.had = one.candidates;
        mine.followed = one.chosen;
        mine.before = one.approval;

        switch (mine.section) {
            case Section::move: mine.ticked = one.standing != shelf::Standing::clashing && !shelf::disputed(one); break;
            case Section::fill:
            case Section::tidy: mine.ticked = true; break;
            case Section::ready: mine.ticked = one.standing == shelf::Standing::certain; break;
            case Section::approve:
            case Section::stays:
            case Section::clashing:
            case Section::unknown: break;
        }

        // A decision made before the window (Recognize as...) stands as one made in it, ticked unless
        // its place is taken or another version at its place waits for the person's answer.
        if (one.confirmed && one.approval && mine.section == Section::approve) {
            Decision made;

            if (one.approval->way == shelf::Approval::Way::stays) made.stays = true;
            else if (const shelf::Candidate* followed = shelf::candidate_of(one)) made.follows = *followed;

            mine.decision = std::move(made);
            mine.ticked = one.standing != shelf::Standing::clashing && !shelf::disputed(one);
        }

        // So does a dropped item the window was told to bring in as it is (a window over a plan
        // drawn anew, `resume`).
        if (one.brought && plan_->cause == shelf::Cause::drop && mine.section == Section::approve && !mine.decision) {
            Decision made;
            made.brought = true;

            mine.decision = std::move(made);
            mine.ticked = true;
        }

        all_[static_cast<std::size_t>(mine.section)].push_back(at);
        places_.emplace(one.from, at);
    }

    rallied();
    narrow(true);

    hitches_ = plan_->hitches;
}

// Whether the window chooses at all: tidying and dropping recognize things, undo and redo only go
// back.
bool Review::choosing() const { return plan_->cause == shelf::Cause::tidy || plan_->cause == shelf::Cause::drop; }

// Whether the list shows only the items of the folder tidying up was asked for (`Plan::scope`):
// from the start, until the person widens it to the whole library. Without a folder there is
// nothing to narrow.
bool Review::narrowed() const { return narrowed_ && !plan_->scope.empty(); }

// Narrows the list to the folder tidying up was asked for, or widens it to the whole library. The
// sections keep their order and their items, as they were when the window opened; only which of
// them are in view changes (`within`), and only here, so no row moves when the plan is computed
// anew.
void Review::narrow(bool on) {
    narrowed_ = on;

    for (std::size_t at = 0; at < sections.size(); ++at) {
        sections_[at].clear();

        for (const std::size_t item : all_[at])
            if (within(item)) sections_[at].push_back(item);
    }
}

// Whether an item is in view: every item when the list is not narrowed; otherwise one that meets
// the folder (`scoped`), or comes to the same place with another version that does, as its leader
// or beside it, since the two go only together. What is out of view is not carried out, nor
// counted.
bool Review::within(std::size_t item) const {
    if (!narrowed() || scoped(item)) return true;

    if (const std::optional<std::size_t> led = leader(item); led && scoped(*led)) return true;

    return std::any_of(followers_[item].begin(), followers_[item].end(), [this](std::size_t at) { return scoped(at); });
}

// Whether an item meets the folder tidying up was asked for (`shelf::meets`): it lies in it, or
// holds it, as a series holds its season's folder.
bool Review::scoped(std::size_t item) const { return shelf::meets(plan_->placements[item].from, plan_->scope); }

// The item at a path of the plan, if there is one.
std::optional<std::size_t> Review::item_of(const std::filesystem::path& from) const {
    const auto found = places_.find(from);

    return found == places_.end() ? std::nullopt : std::optional{found->second};
}

// The item another version comes to the same place with, when the item is one
// (`Placement::coming`): the leader, which goes there first. Beside it the item goes only with it,
// in its place without it (`replaced_by`).
std::optional<std::size_t> Review::leader(std::size_t item) const {
    const std::optional<shelf::Coming>& coming = plan_->placements[item].coming;

    return coming && plan_->placements[item].rival ? item_of(coming->item) : std::nullopt;
}

// Whether the item comes beside a leader (`leader`), so that it goes only with it.
bool Review::follows(std::size_t item) const {
    return leader(item) && plan_->placements[item].rivalry == shelf::Rivalry::version;
}

// The ticked item that takes the place of a leader, as its answer says (`Rivalry::replace`), if
// there is one: the leader is then not carried out; it goes to the library's trash where it lies
// when tidying, as a step of that item, and stays outside on a drop.
std::optional<std::size_t> Review::replaced_by(std::size_t item) const {
    for (const std::size_t at : followers_[item])
        if (items_[at].ticked && !unplanned(at) && plan_->placements[at].rivalry == shelf::Rivalry::replace) return at;

    return std::nullopt;
}

// Gathers the versions that come with each item as their leader (`leader`), anew for every plan.
void Review::rallied() {
    followers_.assign(items_.size(), {});

    for (std::size_t at = 0; at < items_.size(); ++at)
        if (const std::optional<std::size_t> led = leader(at)) followers_[*led].push_back(at);
}

// How many things the carry-out button carries out: the ticked items, the tidy ones unticked, whose
// approvals go, and the tidy ones decided anew; none whose plan could not be computed, nor one
// another version takes the place of (`replaced_by`), since that version carries it out, nor one
// out of view (`within`).
std::size_t Review::ticked_many() const {
    std::size_t made = 0;

    for (std::size_t at = 0; at < items_.size(); ++at) {
        const Item& one = items_[at];

        if (!within(at) || unplanned(at)) continue;

        if (one.section == Section::tidy ? !one.ticked || one.decision : one.ticked && !replaced_by(at)) ++made;
    }

    return made;
}

// How many items in view still wait for approval: those of the approval section without a tick.
std::size_t Review::waiting() const {
    std::size_t made = 0;

    for (std::size_t at = 0; at < items_.size(); ++at)
        if (within(at) && items_[at].section == Section::approve && !items_[at].ticked) ++made;

    return made;
}

// Why a tick cannot go on the item just now, or `Refusal::none`. An item whose row is being
// computed anew is busy, and one whose computation failed has no plan for what the row shows
// (`unplanned`). Undoing ticks only what is ready. A tidy item can always be ticked again, and so
// can one to fill in. A copy of a film the library holds can be ticked only when tidying, for the
// trash. Otherwise an item needs a proposal to approve (bringing a dropped item in as it is needs
// none), a free place (not a clash), with another version of the film at its place the person's
// answer about that version, and when dropping something to bring, unless the library already holds
// it at its place, which approving says. Another version that comes to the same place with a better
// one (`leader`) beside it goes only with it (`follows`): the leader's tick first.
Refusal Review::refusal(std::size_t item) const {
    const shelf::Placement& one = plan_->placements[item];
    const Item& mine = items_[item];

    if (pending(item)) return Refusal::busy;

    if (unplanned(item)) return Refusal::unplanned;

    if (!choosing()) return mine.section == Section::ready ? Refusal::none : Refusal::nothing;

    if (mine.section == Section::tidy || mine.section == Section::fill) return Refusal::none;

    if (one.twin) return plan_->cause == shelf::Cause::tidy ? Refusal::none : Refusal::nothing;

    if (!proposal(item) && !(mine.decision && mine.decision->brought)) return Refusal::nothing;

    if (one.standing == shelf::Standing::clashing) return Refusal::taken;

    // Of a series the episodes a season holds when dropping in, or the second files of one episode
    // when tidying up.
    if (shelf::disputed(one) && !resolved(item)) {
        if (one.rival) return Refusal::version;

        if (!shelf::episodic(one)) return Refusal::tracks;

        return plan_->cause == shelf::Cause::tidy ? Refusal::doubled : Refusal::episodes;
    }

    if (follows(item) && !items_[*leader(item)].ticked) return Refusal::leader;

    if (plan_->cause == shelf::Cause::drop && one.steps.empty() && !one.present) return Refusal::nothing;

    return Refusal::none;
}

// Space on an item: ticks or unticks it (`toggled`). From then on the item's tick is the person's,
// and the window does not put one on it by itself (`assured`); a tick refused changes nothing, so
// it says nothing either.
Refusal Review::tick(std::size_t item) {
    const Refusal why = toggled(item);

    if (why == Refusal::none) items_[item].spoken = true;

    return why;
}

// Ticks or unticks an item. Taking a tick off always works; putting one on works only without a
// refusal, which it returns. When tidying or dropping, a tick on an item waiting for approval
// approves what its row shows, so it becomes the item's decision, and taking the tick off takes
// such a decision back; one made in the window stays until another takes its place. Taking the tick
// off a leader takes it off the versions that come beside it (`follows`), which cannot go alone.
Refusal Review::toggled(std::size_t item) {
    Item& mine = items_[item];

    if (!mine.ticked) {
        if (const Refusal why = refusal(item); why != Refusal::none) return why;
    } else {
        for (const std::size_t at : followers_[item])
            if (items_[at].ticked && follows(at)) (void)toggled(at);
    }

    const bool approving = choosing() && mine.section == Section::approve && !plan_->placements[item].twin;

    if (!approving) {
        mine.ticked = !mine.ticked;

        return Refusal::none;
    }

    if (mine.ticked) {
        mine.ticked = false;

        if (mine.decision && mine.decision->spaced) {
            mine.decision.reset();
            touched(item);
        }

        return Refusal::none;
    }

    if (!mine.decision) {
        mine.decision = proposed(item);
        mine.decision->spaced = true;

        touched(item);
    }

    mine.ticked = true;

    return Refusal::none;
}

// When dropping, what the sources recognize with high confidence needs no word from the person: an
// item the plan proposes as a source's candidate (`Verdict::proposed`: a candidate that decides,
// sure of its match, which the row shows with high confidence, and no copy, other version or doubt
// in the way) is ticked as Space would tick it, so it goes to its place, approved. Only an item
// waiting for approval, without a decision, with nothing to wait for (no answer of the sources on
// its way, its row computed), that the person has not ticked, unticked or decided about, and that a
// tick could go on (no clash). An item ticked so and then unticked by the person stays unticked.
// Tidying ticks nothing by itself. How many items were ticked.
std::size_t Review::assured() {
    if (plan_->cause != shelf::Cause::drop) return 0;

    std::size_t made = 0;

    for (std::size_t at = 0; at < items_.size(); ++at) {
        const Item& mine = items_[at];

        if (mine.section != Section::approve || mine.spoken || mine.ticked || mine.decision || mine.asking == Asking::waiting)
            continue;

        if (shelf::verdict(plan_->placements[at]) != shelf::Verdict::proposed || refusal(at) != Refusal::none) continue;

        (void)toggled(at);

        ++made;
    }

    return made;
}

// `+` and `-`: ticks or unticks every item of a section that can be; how many changed.
// Leaders go first, so that the versions that come with them can follow (`leaders_first`).
std::size_t Review::tick_all(Section one, bool on) {
    std::size_t made = 0;

    for (const std::size_t item : leaders_first(items(one)))
        if (items_[item].ticked != on && tick(item) == Refusal::none && items_[item].ticked == on) ++made;

    return made;
}

// What the row of an item shows it as: the person's decision, else what the plan follows (the
// candidate that decides, or the recognition), also for an item brought in as it is; nothing for an
// item nothing is known about, and for one that stays as it lies.
std::optional<shelf::Identity> Review::proposal(std::size_t item) const {
    const shelf::Placement& one = plan_->placements[item];
    const Item& mine = items_[item];

    if (mine.decision && !mine.decision->brought) {
        if (mine.decision->stays || !mine.decision->follows) return std::nullopt;

        return mine.decision->follows->card.identity;
    }

    if (const shelf::Candidate* followed = shelf::candidate_of(one)) return followed->card.identity;

    if (one.recognition) return one.recognition->identity;

    return std::nullopt;
}

// Takes the person's decision about an item, made in the decision window: it ticks the item and
// computes its row anew. Another album has another place, so the answers about the tracks met at
// the old one go.
void Review::decide(std::size_t item, Decision made) {
    Item& mine = items_[item];

    const std::optional<shelf::Identity> before = proposal(item);

    mine.spoken = true;

    made.spaced = false;

    mine.decision = std::move(made);
    mine.ticked = true;

    if (proposal(item) != before) mine.rulings.clear();

    touched(item);
}

// Takes the person's answer about another version of the film at an item's place: beside it or in
// its place, beside it under the name the person gave the new one (`fresh`; the plan's proposal
// when empty) and with a new name for the old one (`old`; it stays when empty). The item is ticked
// and computed anew; for an item waiting for approval, the answer approves what its row shows, as
// a decision of the window.
//
// Another version that comes beside a leader (`leader`) goes only with it, so that answer ticks the
// leader too, as Space would, and the item only when the leader is ticked. One version alone does
// something to the leader's file: taking its place or giving it a new name; an answer that does
// takes back such an answer of the other versions that come with the same leader, which are asked
// again.
void Review::versioned(std::size_t item, shelf::Rivalry how, std::string fresh, std::string old) {
    Item& mine = items_[item];

    mine.spoken = true;

    if (choosing() && mine.section == Section::approve && !mine.decision)
        mine.decision = proposed(item);

    mine.rivalry = how;
    mine.versioned = how == shelf::Rivalry::version ? std::move(fresh) : std::string{};
    mine.displaced = how == shelf::Rivalry::version ? std::move(old) : std::string{};

    const std::optional<std::size_t> led = leader(item);

    if (led && (how == shelf::Rivalry::replace || !mine.displaced.empty()))
        for (const std::size_t at : followers_[*led]) {
            Item& other = items_[at];

            if (at == item || !other.rivalry || (*other.rivalry != shelf::Rivalry::replace && other.displaced.empty())) continue;

            other.rivalry.reset();
            other.versioned.clear();
            other.displaced.clear();
            other.ticked = false;

            touched(at);
        }

    const bool beside = led && how == shelf::Rivalry::version;

    if (beside && !items_[*led].ticked) (void)tick(*led);

    mine.ticked = !beside || items_[*led].ticked;

    touched(item);
}

// Takes the person's answers about the tracks and files an album meets at its place
// (`Placement::contests`), each in place of an answer given before about the same file. Like an
// answer about a version, it approves what the row shows for an item waiting for approval; the
// item is ticked once every clash has its answer, and computed anew.
void Review::ruled(std::size_t item, std::vector<shelf::Ruling> given) {
    Item& mine = items_[item];

    mine.spoken = true;

    if (choosing() && mine.section == Section::approve && !mine.decision)
        mine.decision = proposed(item);

    for (shelf::Ruling& each : given) {
        std::erase_if(mine.rulings, [&each](const shelf::Ruling& had) { return had.incoming == each.incoming; });
        mine.rulings.push_back(std::move(each));
    }

    mine.ticked = resolved(item);

    touched(item);
}

// Whether the person answered about what stands at the item's place: about another version of a
// film, or about every clash of an album. An item with nothing there needs no answer.
bool Review::resolved(std::size_t item) const {
    const Item& mine = items_[item];
    const shelf::Placement& one = plan_->placements[item];

    if (one.rival) return mine.rivalry.has_value();

    return std::all_of(one.contests.begin(), one.contests.end(), [&mine](const shelf::Contest& contest) {
        return std::any_of(mine.rulings.begin(), mine.rulings.end(), [&contest](const shelf::Ruling& each) { return each.incoming == contest.incoming; });
    });
}

// Takes the person's wish, when dropping, to bring an item waiting for approval in as it is: under
// its own name, unapproved, so that tidying up asks about it later. It is the item's decision, as
// one from the decision window, so it stays when the tick goes and Space ticks it again; it takes
// the place of any other decision and of an answer about another version at the place the item
// would have gone to. The row is computed anew, ticked, and the computed plan takes the tick off
// again when the item cannot land (`drawn`).
Refusal Review::brought(std::size_t item) {
    Item& mine = items_[item];

    if (plan_->cause != shelf::Cause::drop || mine.section != Section::approve || plan_->placements[item].twin) return Refusal::nothing;

    if (pending(item)) return Refusal::busy;

    mine.spoken = true;

    Decision made;
    made.brought = true;

    mine.decision = std::move(made);
    mine.rivalry.reset();
    mine.versioned.clear();
    mine.displaced.clear();
    mine.rulings.clear();
    mine.ticked = true;

    touched(item);

    return Refusal::none;
}

// The person's answer about another version at an item's place: skip it. The item loses its tick
// as Space would take it off (`tick`), and the answer given before about that version goes, so that
// the next tick asks again; the row is then computed anew with no answer.
void Review::skipped(std::size_t item) {
    Item& mine = items_[item];

    mine.spoken = true;

    if (mine.ticked) (void)tick(item);

    if (!mine.rivalry) return;

    mine.rivalry.reset();
    mine.versioned.clear();
    mine.displaced.clear();

    touched(item);
}

// The person's answer about a copy of another film (`Placement::twin`) from the window of the
// clash: both copies stay, or this one stays and the other goes to the trash in its place. This one
// loses its tick, since nothing of it goes now; the other one gets it once the plan comes back with
// it as the copy (`drawn`), since the person asked for that. The plan is computed anew with the
// answer.
void Review::twinned(std::size_t item, shelf::Twinned how) {
    Item& mine = items_[item];
    const shelf::Placement& one = plan_->placements[item];

    if (!one.twin) return;

    mine.spoken = true;
    mine.ticked = false;
    mine.twinned = how;
    mine.replacing = how == shelf::Twinned::replacing ? one.twin : std::nullopt;

    touched(item);
}

// The candidates the decision window offers for an item: the list a decision was chosen from, else
// what the sources answered in the window, else what the plan came with.
const std::vector<shelf::Ranked>& Review::offered(std::size_t item) const {
    const Item& mine = items_[item];

    if (mine.decision && !mine.decision->offered.empty()) return mine.decision->offered;

    if (mine.heard) return *mine.heard;

    return mine.had;
}

// The collections of films the sources found for an item, a series made of numbered names: those an
// answer in the window brought, else those the plan came with.
const std::vector<shelf::Collection>& Review::collections(std::size_t item) const {
    const Item& mine = items_[item];

    return mine.told ? *mine.told : plan_->placements[item].collections;
}

// The item is being asked about, in a turn, as what.
void Review::asked(std::size_t item, std::uint64_t turn, shelf::Identity as) {
    Item& mine = items_[item];

    mine.asking = Asking::waiting;
    mine.turn = turn;
    mine.asked = std::move(as);
}

// Takes an answer of the sources: only for an item of the plan, asked in that very turn and still
// waiting for it. The answer's troubles join those of the review, once per source and reason; its
// candidates become what the item offers, and so do the collections of films it found, and an item
// the person has not decided about follows the one that decides, so its row is computed anew.
// Whether the answer was taken.
bool Review::answered(const shelf::Answer& one, std::uint64_t turn) {
    const std::optional<std::size_t> item = item_of(one.from);

    if (!item) return false;

    Item& mine = items_[*item];

    if (mine.asking != Asking::waiting || mine.turn != turn) return false;

    mine.asking = Asking::answered;
    mine.asked = one.known.identity;
    mine.heard = one.candidates;

    if (one.collections) mine.told = *one.collections;

    for (const shelf::Hitch& each : one.hitches)
        if (std::none_of(hitches_.begin(), hitches_.end(), [&each](const shelf::Hitch& had) {
                return had.source == each.source && had.why == each.why && had.secure == each.secure;
            }))
            hitches_.push_back(each);

    if (!mine.decision) touched(*item);

    return true;
}

// One question given up: the item, if it still waits for an answer of that turn, is left unasked,
// as after Abort; with nothing to wait for, an item of a drop recognized with high confidence is
// ticked (`assured`). Whether it was.
bool Review::abandoned(std::size_t item, std::uint64_t turn) {
    Item& mine = items_[item];

    if (mine.asking != Asking::waiting || mine.turn != turn) return false;

    mine.asking = Asking::aborted;

    (void)assured();

    return true;
}

// Abort: every item still waiting for an answer of the turn is left unasked, and an item of a drop
// recognized with high confidence that waited is ticked now (`assured`); which ones were left.
std::vector<std::size_t> Review::aborted(std::uint64_t turn) {
    std::vector<std::size_t> made;

    for (std::size_t at = 0; at < items_.size(); ++at)
        if (items_[at].asking == Asking::waiting && items_[at].turn == turn) {
            items_[at].asking = Asking::aborted;
            made.push_back(at);
        }

    (void)assured();

    return made;
}

// What the pool should compute: the plan in hand, shared and not copied (it changes only by being
// replaced, `drawn`), and every item changed since, as what it follows
// now. Nothing while a computation is on its way, or when nothing changed.
std::optional<Redraw> Review::redraw() {
    if (flying_) return std::nullopt;

    Redraw made;

    for (std::size_t at = 0; at < items_.size(); ++at)
        if (pending(at)) {
            made.changes.push_back(change_of(at));
            items_[at].flying = items_[at].wanted;
        }

    if (made.changes.empty()) return std::nullopt;

    made.token = ++token_;
    made.plan = plan_;
    flying_ = made.token;

    return made;
}

// Takes the plan computed for a `redraw`: only the one on its way, by its token. The items it was
// computed for now show it; those changed meanwhile stay pending. A clash, which the new plan may
// bring to any item, is never ticked, and neither is another version found at an item's new place
// until the person answers about it, nor one beside a leader that is not ticked (`follows`). An
// answer about another version is about that version: when the item faces another one now, or none,
// the answer goes, and the item is computed anew without it. What the new plan of a drop proposes
// with high confidence is ticked (`assured`). Whether it was taken.
bool Review::drawn(std::uint64_t token, shelf::Plan made) {
    if (flying_ != token) return false;

    // What each item faced before: an answer is about that version and no other.
    std::vector<std::pair<std::optional<std::filesystem::path>, std::optional<std::filesystem::path>>> faced;

    for (const shelf::Placement& one : plan_->placements)
        faced.emplace_back(one.rival, one.coming ? std::optional{one.coming->item} : std::nullopt);

    made.hitches = hitches_;
    plan_ = std::make_shared<const shelf::Plan>(std::move(made));

    rallied();

    for (std::size_t at = 0; at < items_.size() && at < faced.size(); ++at) {
        Item& one = items_[at];
        const shelf::Placement& now = plan_->placements[at];

        const auto coming = now.coming ? std::optional{now.coming->item} : std::nullopt;

        if (!one.rivalry || !faced[at].first || (faced[at].first == now.rival && faced[at].second == coming)) continue;

        one.rivalry.reset();
        one.versioned.clear();
        one.displaced.clear();
        one.ticked = false;

        touched(at);
    }

    for (std::size_t at = 0; at < items_.size(); ++at) {
        Item& one = items_[at];

        if (one.flying != 0) {
            one.drawn = one.flying;
            one.flying = 0;
        }

        // A clash cannot be carried out: an item whose place another one now takes loses its tick. Nor
        // can another version without an answer, which would otherwise go beside the old one unasked.
        const shelf::Placement& now = plan_->placements[at];

        if (one.section != Section::tidy && (now.standing == shelf::Standing::clashing || (shelf::disputed(now) && !resolved(at)))) one.ticked = false;
    }

    // Nor can another version go beside a leader that stays, which the new plan may name anew.
    for (std::size_t at = 0; at < items_.size(); ++at)
        if (follows(at) && !items_[*leader(at)].ticked) items_[at].ticked = false;

    // An answer about a copy is spent once the plan computed with it is here; the other copy that
    // goes to the trash in this one's place goes ticked.
    for (Item& mine : items_) {
        if (!mine.twinned || mine.drawn != mine.wanted) continue;

        if (mine.replacing)
            for (std::size_t at = 0; at < items_.size(); ++at) {
                const shelf::Placement& other = plan_->placements[at];

                if (other.twin && std::any_of(other.steps.begin(), other.steps.end(), [&mine](const shelf::Step& step) {
                        const auto* gone = std::get_if<shelf::Trashed>(&step);

                        return gone != nullptr && gone->from == *mine.replacing;
                    }))
                    items_[at].ticked = true;
            }

        mine.twinned.reset();
        mine.replacing.reset();
    }

    flying_.reset();

    (void)assured();

    return true;
}

// The computation for a `redraw` failed: its items stop waiting for it, with the plan as it was, so
// that the window does not ask the pool the same thing over and over; the next change asks again.
// Until then the plan does not show what their rows decide (`unplanned`): nothing of them is carried
// out, and a tick does not go on them.
void Review::undrawn(std::uint64_t token) {
    if (flying_ != token) return;

    for (Item& one : items_)
        if (one.flying != 0) {
            one.drawn = one.flying;
            one.failed = one.flying;
            one.flying = 0;
        }

    flying_.reset();
}

// Whether the last computation of an item failed, and nothing changed since: the plan in hand is
// older than what its row decides.
bool Review::unplanned(std::size_t item) const {
    const Item& mine = items_[item];

    return mine.failed != 0 && mine.failed == mine.drawn && !pending(item);
}

// Whether the plan in hand shows everything decided: nothing pending.
bool Review::settled() const {
    return std::none_of(items_.begin(), items_.end(), [](const Item& one) { return one.wanted != one.drawn; });
}

// The plan to carry out: the ticked items, all as certain, since execution carries out only certain
// items, with posters or covers for those that follow a candidate with a picture when `pictured`
// (only an approved item, or one decided about: what a drop brings in as it is gets no picture);
// a series follows one even without its own picture address, since the posters of its seasons come
// with its episodes from the source (`shelf::episodic`), as the season a drop opens needs. An
// item to fill in, ticked and not decided anew, gets what it lacks: the NFO step, and the poster
// when `pictured` and there is anyone to ask; the sources it is known by are asked before the
// execution (`readied`). An
// item the person decided about in the window ends with its approval (`Approved`), at the place it
// goes to, unless it is brought in as it is, unapproved; a tidy item unticked carries out only the
// approval taken back, and one decided anew is carried out as decided. An item without a print
// cannot have its approval kept, so it is carried out without one. An item whose plan could not be
// computed (`unplanned`) is not carried out at all. What an item follows by hand has no source to
// fetch details from: its card is all there is, and it is the description of its NFO
// (`Placement::described`).
//
// Another version that comes to the same place with a leader is carried out after it, since its
// steps meet the leader's files there (`leaders_first`). A leader another version takes the place
// of (`replaced_by`) is not carried out: that version sends it to the library's trash when tidying,
// and on a drop it stays outside, as an old version would stay where it was. What is out of view
// (`within`) is not carried out at all: the list was narrowed to a folder, and the rest of the
// library is not what the person chose about.
shelf::Plan Review::chosen(bool pictured, const std::optional<shelf::Search>& search) const {
    shelf::Plan made = *plan_;

    made.placements.clear();
    made.clashes.clear();

    std::vector<std::size_t> all(items_.size());

    for (std::size_t at = 0; at < all.size(); ++at) all[at] = at;

    for (const std::size_t at : leaders_first(all)) {
        const Item& mine = items_[at];
        const shelf::Placement& one = plan_->placements[at];

        if (!within(at) || unplanned(at)) continue;

        if (mine.section == Section::fill && !mine.decision) {
            if (!mine.ticked || !one.lacking) continue;

            shelf::Placement filled = one;

            filled.standing = shelf::Standing::certain;

            for (const shelf::Fill& each : one.lacking->nfos) filled.steps.push_back(each.nfo);

            filled.pictured = pictured && search && !one.lacking->posters.empty() && !search->sources.empty();

            if (!filled.steps.empty() || filled.pictured) made.placements.push_back(std::move(filled));

            continue;
        }

        if (mine.section == Section::tidy && (!mine.ticked || !mine.decision)) {
            if (mine.ticked || !one.print) continue;

            shelf::Placement taken = one;

            taken.steps = {shelf::Approved{*one.print, one.from, std::nullopt, shelf::Approval{shelf::Approval::Way::revoked}}};
            taken.standing = shelf::Standing::certain;

            made.placements.push_back(std::move(taken));

            continue;
        }

        if (!mine.ticked || replaced_by(at)) continue;

        shelf::Placement carried = one;

        const shelf::Candidate* follows = shelf::candidate_of(carried);

        carried.standing = shelf::Standing::certain;
        carried.pictured = pictured && search && follows != nullptr && ((mine.decision && !mine.decision->brought) || shelf::approved(one)) &&
                           (shelf::picturable(*search, *follows) || shelf::episodic(one));

        if (follows != nullptr && shelf::handmade(*follows)) carried.described = follows->card;

        if (mine.decision && !mine.decision->brought && carried.print && carried.approval)
            carried.steps.push_back(
                shelf::Approved{*carried.print, carried.to.empty() ? carried.from : carried.to, std::nullopt, *carried.approval});

        made.placements.push_back(std::move(carried));
    }

    return made;
}

// What the window holds about its items, by their paths, for a window over the plan drawn anew (a
// folder held apart, `ApartEvent`): what each item the person decided about or answered about, or
// the sources answered about, follows (`change_of`), every tick, the items whose answer came, and
// whether the person widened the list from the folder to the whole library.
Resumed Review::resumed() const {
    Resumed made;

    made.widened = !plan_->scope.empty() && !narrowed();

    for (std::size_t at = 0; at < items_.size(); ++at) {
        const Item& mine = items_[at];
        const std::filesystem::path& from = plan_->placements[at].from;

        if (mine.decision || mine.heard || mine.rivalry || !mine.rulings.empty()) made.changes.emplace_back(from, change_of(at));

        made.ticks.emplace(from, mine.ticked);

        if (mine.asking == Asking::answered) made.answered.insert(from);
    }

    return made;
}

// Takes over what the window before held (`resumed`), in a window over the plan drawn anew, which
// already follows what was decided there (the changes went into it): an item answered there is not
// asked again, the candidates the plan holds now being its answer, and each item takes the tick it
// had, as far as a tick can go on it, leaders first (`leaders_first`). An item the window before
// did not know (a film of a folder held apart) starts as any item does. A list the person widened
// to the whole library stays wide.
void Review::resume(const Resumed& had) {
    if (had.widened) narrow(false);

    for (std::size_t at = 0; at < items_.size(); ++at) {
        Item& mine = items_[at];
        const std::filesystem::path& from = plan_->placements[at].from;

        if (had.answered.contains(from)) {
            mine.asking = Asking::answered;
            mine.heard = mine.had;
        }
    }

    std::vector<std::size_t> all(items_.size());

    for (std::size_t at = 0; at < all.size(); ++at) all[at] = at;

    for (const std::size_t at : leaders_first(all))
        if (const auto found = had.ticks.find(plan_->placements[at].from); found != had.ticks.end() && found->second != items_[at].ticked)
            (void)tick(at);
}

// What an item follows now, for the pool to compute it: the person's decision (a candidate, kept
// in its list or joined to it, or staying as it lies, approved either way), else what the sources
// answered with the candidate that decides as the proposal, else what the plan came with, with the
// approval it came with, and brought in as it is when that is the decision; and the person's answer
// about another version.
shelf::Change Review::change_of(std::size_t item) const {
    const Item& mine = items_[item];
    const shelf::Placement& one = plan_->placements[item];

    shelf::Change made;
    made.item = item;
    made.rivalry = mine.rivalry;
    made.versioned = mine.versioned;
    made.displaced = mine.displaced;
    made.rulings = mine.rulings;
    made.twinned = mine.twinned;

    if (mine.decision && !mine.decision->brought) {
        made.candidates = !mine.decision->offered.empty() ? mine.decision->offered : mine.heard ? *mine.heard : mine.had;
        made.confirmed = true;

        if (mine.decision->stays) {
            made.chosen = one.chosen;
            made.approval = shelf::Approval{shelf::Approval::Way::stays};

            return made;
        }

        const shelf::Candidate& wanted = *mine.decision->follows;

        const auto at = static_cast<std::size_t>(
            std::find_if(made.candidates.begin(), made.candidates.end(),
                         [&wanted](const shelf::Ranked& each) { return same_work(each.candidate, wanted); }) -
            made.candidates.begin());

        // What was entered by hand is known by its kind, title, year and artist: an entry described
        // in full has the key of the same entry without a description, and the description is new.
        if (at == made.candidates.size()) made.candidates.push_back(shelf::Ranked{wanted, 1.0, 1.0});
        else if (shelf::handmade(wanted)) made.candidates[at].candidate = wanted;

        made.chosen = at;
        made.approval = shelf::approval_of(made.candidates[at].candidate);

        return made;
    }

    made.approval = mine.before;
    made.brought = mine.decision && mine.decision->brought;

    if (mine.heard) {
        made.candidates = *mine.heard;
        made.chosen = shelf::decisive(made.candidates) ? std::optional<std::size_t>{0} : std::nullopt;

        return made;
    }

    made.candidates = mine.had;
    made.chosen = mine.followed;

    return made;
}

// The decision to follow what an item's row proposes: the candidate the plan follows because it
// decides, or, without one, the guess from the name, as a candidate made by hand. The item must have
// a proposal (`refusal` says so).
Decision Review::proposed(std::size_t item) const {
    const shelf::Placement& one = plan_->placements[item];

    Decision made;

    if (const shelf::Candidate* followed = shelf::candidate_of(one)) made.follows = *followed;
    else made.follows = shelf::handmade(one.recognition->identity);

    return made;
}

// Marks an item changed: its row waits for the next computation of the plan.
void Review::touched(std::size_t item) { ++items_[item].wanted; }

// Some items in their order, those that come with a leader (`leader`) after all the others.
std::vector<std::size_t> Review::leaders_first(const std::vector<std::size_t>& some) const {
    std::vector<std::size_t> made = some;

    std::stable_partition(made.begin(), made.end(), [this](std::size_t at) { return !leader(at); });

    return made;
}

}
