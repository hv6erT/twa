#include "decisions.hpp"

#include <algorithm>
#include <utility>

#include "pictures.hpp"

// The plan as the plan window holds it, with what the person decided about each item: ticked to be
// carried out, decided in the window (or before it, by a choice the match cache remembers), the
// candidates found for it in the window, and whether every source was already asked about it. The
// counts the window shows (ticked, undecided, held back, the most choices one item has) follow every
// decision, so the button and the headings cost nothing however long the plan is. Nothing here
// knows the screen.
namespace twa::ui {

// The group of an item. A copy the library already holds is a decision when tidying (it may go to
// the trash) and a mere notice when dropping (nothing of it comes in).
Group grouped(const shelf::Placement& one) {
    if (one.twin && one.standing == shelf::Standing::tidy) return Group::present;

    switch (one.standing) {
        case shelf::Standing::doubtful: return Group::decide;
        case shelf::Standing::certain: return Group::ready;
        case shelf::Standing::clashing: return Group::clashing;
        case shelf::Standing::unknown: return Group::unknown;
        case shelf::Standing::tidy: return Group::tidy;
    }

    return Group::unknown;
}

// The key of a candidate in the caches of details and posters, the same shape as in the matching
// cache.
std::string keyed(const shelf::Candidate& one) { return one.source + ":" + one.id; }

// Takes a plan: its items into their groups, which stay as they are for as long as the window
// holds the plan, so that an item decided in the window keeps its place. The certain items are
// ticked; a drop ticks everything it can land as it is, but not another version of a film the
// library has. An item the match cache remembers as chosen counts as decided; another version and
// a copy still wait, since their question is another one.
Decisions::Decisions(shelf::Plan plan, std::optional<shelf::Search> search)
    : plan_(std::move(plan)), search_(std::move(search)), verdicts_(plan_.placements.size()) {
    for (std::size_t at = 0; at < verdicts_.size(); ++at) {
        const shelf::Placement& one = plan_.placements[at];
        Verdict& mine = verdicts_[at];

        mine.group = grouped(one);
        mine.ticked = mine.group == Group::ready || (plan_.cause == shelf::Cause::drop && tickable(at) && !one.rival);
        mine.settled = one.confirmed && !one.candidates.empty() && !one.rival && !one.twin;

        items_[static_cast<std::size_t>(mine.group)].push_back(at);
    }

    counted();
}

// Whether the window chooses at all: tidying and dropping recognize things, undo and redo only go
// back.
bool Decisions::choosing() const { return plan_.cause == shelf::Cause::tidy || plan_.cause == shelf::Cause::drop; }

// Whether the window can search with sources.
bool Decisions::searchable() const { return search_.has_value() && !search_->sources.empty(); }

// The group the item stood in when the plan came.
Group Decisions::group(std::size_t item) const { return verdicts_[item].group; }

// The items of a group, in plan order.
const std::vector<std::size_t>& Decisions::items(Group group) const { return items_[static_cast<std::size_t>(group)]; }

// Whether the item has a box to tick: what waits and what is ready; when dropping also what is
// unknown, since it lands as it is. A clash, a copy the library already holds, and an item in order
// have nothing to carry out. The plan as it is now decides, not the group the item started in: a
// choice can turn an item into a clash.
bool Decisions::tickable(std::size_t item) const {
    const Group now = grouped(plan_.placements[item]);

    return now == Group::decide || now == Group::ready || (now == Group::unknown && plan_.cause == shelf::Cause::drop);
}

// Whether the item is ticked to be carried out.
bool Decisions::ticked(std::size_t item) const { return verdicts_[item].ticked; }

// Whether the item is decided.
bool Decisions::settled(std::size_t item) const { return verdicts_[item].settled; }

// Whether every source was already asked about the item in the window.
bool Decisions::widened(std::size_t item) const { return verdicts_[item].widened; }

// Whether the window found its own list of candidates for the item.
bool Decisions::found(std::size_t item) const { return verdicts_[item].found.has_value(); }

// The candidates offered for an item: those found in the window, or the plan's own.
const std::vector<shelf::Ranked>& Decisions::offered(std::size_t item) const {
    const Verdict& mine = verdicts_[item];

    return mine.found ? *mine.found : plan_.placements[item].candidates;
}

// Whether the item has choices: a copy when tidying (stay or go to the trash), another version
// (beside, in its place, or skip), and any recognized or unknown thing with candidates or with
// sources to search. A clash and a copy the library already holds have none. Whether the window
// lets the person choose just now is the window's to know.
bool Decisions::choosy(std::size_t item) const {
    if (!choosing()) return false;

    const shelf::Placement& one = plan_.placements[item];
    const Group now = grouped(one);

    if (now == Group::present || now == Group::clashing || now == Group::tidy) return false;

    if (one.twin) return plan_.cause == shelf::Cause::tidy;

    if (one.rival) return true;

    return !offered(item).empty() || searchable();
}

// Hands the choices of an item to `take`, in the order they stand under it: the only place that
// knows that order.
template <typename Take> void Decisions::each_choice(std::size_t item, Take take) const {
    const shelf::Placement& one = plan_.placements[item];

    if (one.twin) {
        take(Choice{Pick::keep});
        take(Choice{Pick::bin});

        return;
    }

    if (one.rival) {
        take(Choice{Pick::version});
        take(Choice{Pick::replace});
        take(Choice{Pick::skip});

        return;
    }

    const std::size_t many = offered(item).size();

    for (std::size_t at = 0; at < many; ++at) take(Choice{Pick::candidate, at});

    if (many > 0) take(Choice{Pick::none});

    if (searchable()) take(Choice{Pick::search});
}

// The choices of an item, in the order they stand under it; none for an item without choices.
std::vector<Choice> Decisions::choices(std::size_t item) const {
    std::vector<Choice> made;

    if (choosy(item)) each_choice(item, [&made](Choice one) { made.push_back(one); });

    return made;
}

// How many choices the item has, without making the list.
std::size_t Decisions::choices_many(std::size_t item) const {
    std::size_t made = 0;

    if (choosy(item)) each_choice(item, [&made](Choice) { ++made; });

    return made;
}

// Whether a choice is the one the item follows now.
bool Decisions::taken(std::size_t item, Choice choice) const {
    const shelf::Placement& one = plan_.placements[item];
    const bool follows = one.chosen && *one.chosen < one.candidates.size();
    const bool tick = verdicts_[item].ticked;

    switch (choice.pick) {
        case Pick::candidate: {
            // A list found in the window is not the plan's own, so the candidate the item follows
            // is recognized by its key there, or by a key merged into it.
            if (!follows || choice.index >= offered(item).size()) return false;

            const std::string followed = keyed(one.candidates[*one.chosen].candidate);
            const shelf::Candidate& offer = offered(item)[choice.index].candidate;

            return keyed(offer) == followed || std::find(offer.also.begin(), offer.also.end(), followed) != offer.also.end();
        }
        case Pick::none: return !verdicts_[item].found && one.confirmed && !follows && !one.candidates.empty();
        case Pick::search: return false;
        case Pick::keep: return !tick;
        case Pick::bin: return tick;
        case Pick::version: return tick && one.rivalry == shelf::Rivalry::version;
        case Pick::replace: return tick && one.rivalry == shelf::Rivalry::replace;
        case Pick::skip: return !tick;
    }

    return false;
}

// Ticks or unticks an item as a decision taken.
void Decisions::tick(std::size_t item, bool on) { judged(item, on, true); }

// Ticks or unticks every box of a group, without deciding anything; whether something changed.
bool Decisions::tick_all(Group group, bool on) {
    bool changed = false;

    for (const std::size_t item : items(group))
        if (tickable(item) && verdicts_[item].ticked != on) {
            judged(item, on, verdicts_[item].settled);
            changed = true;
        }

    return changed;
}

// Notes that every source was asked about the item.
void Decisions::widening(std::size_t item) { verdicts_[item].widened = true; }

// The candidates found for the item in the window take the place of those it offered. A search
// answer comes from the network, so counting the most choices anew costs nothing next to it.
void Decisions::found(std::size_t item, std::vector<shelf::Ranked> list) {
    verdicts_[item].found = std::move(list);

    counted();
}

// Takes the plan computed anew after a choice about `item`: the item is ticked or not (never a
// clash), counts as decided, and its list found in the window goes, since the plan has it now. The
// items stay in their order and their groups (`shelf::chosen` and `shelf::rivaled` keep them), but
// `settle` may have turned others into clashes, so the counts are taken anew.
void Decisions::replaced(shelf::Plan plan, std::size_t item, bool tick) {
    plan_ = std::move(plan);

    Verdict& mine = verdicts_[item];

    mine.ticked = tick && tickable(item);
    mine.settled = true;
    mine.found.reset();

    counted();
}

// The plan to carry out: only the ticked items, all as certain, since execution carries out only
// certain items; with posters or covers for those that follow a candidate with a picture when
// `pictured`.
shelf::Plan Decisions::carried(bool pictured) const {
    shelf::Plan made = plan_;

    made.placements.clear();
    made.clashes.clear();

    for (std::size_t at = 0; at < plan_.placements.size(); ++at) {
        if (!verdicts_[at].ticked) continue;

        shelf::Placement one = plan_.placements[at];

        one.standing = shelf::Standing::certain;
        one.pictured = pictured && search_ && one.chosen && *one.chosen < one.candidates.size() &&
                       shelf::picturable(*search_, one.candidates[*one.chosen].candidate);

        made.placements.push_back(std::move(one));
    }

    return made;
}

// Sets an item's verdict and moves the counts by the difference. Both counts go by the group the
// item stood in when the plan came. Undecided: in the group of decisions and not decided, what its
// heading counts. Waiting: undecided and not ticked either, what the button counts as held back; a
// drop ticks what waits, since it lands as it is, so there the two differ.
void Decisions::judged(std::size_t item, bool ticked, bool settled) {
    Verdict& mine = verdicts_[item];

    const bool deciding = mine.group == Group::decide;

    if (mine.ticked) --ticked_;
    if (deciding && !mine.settled) --undecided_;
    if (deciding && !mine.settled && !mine.ticked) --waiting_;

    mine.ticked = ticked;
    mine.settled = settled;

    if (mine.ticked) ++ticked_;
    if (deciding && !mine.settled) ++undecided_;
    if (deciding && !mine.settled && !mine.ticked) ++waiting_;
}

// Counts everything anew: the ticked items, the undecided and the waiting ones, and the most
// choices one item has, which sets the height of the window so that it does not grow and shrink as
// the cursor walks from item to item or a group folds.
void Decisions::counted() {
    ticked_ = 0;
    undecided_ = 0;
    waiting_ = 0;
    reach_ = 0;

    for (std::size_t at = 0; at < verdicts_.size(); ++at) {
        const Verdict& mine = verdicts_[at];
        const bool deciding = mine.group == Group::decide;

        if (mine.ticked) ++ticked_;
        if (deciding && !mine.settled) ++undecided_;
        if (deciding && !mine.settled && !mine.ticked) ++waiting_;

        reach_ = std::max(reach_, choices_many(at));
    }
}

}
