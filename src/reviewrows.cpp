#include "reviewrows.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "talcite/diff.hpp"
#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "talcite/skin.hpp"
#include "twa/match.hpp"
#include "twa/places.hpp"

#include "cells.hpp"
#include "dialogs.hpp"
#include "meter.hpp"
#include "names.hpp"
#include "pathtree.hpp"
#include "planrows.hpp"
#include "serials.hpp"
#include "shelfwords.hpp"

// The words of the plan window over a review (`Review`): the headings of its sections, the row of
// every item and the lines of the pane under the list. Pure functions of the review and of the
// beat the window keeps for what turns while the sources are asked; a row is made only when the
// table fetches it.
//
// A row is its tick, the meter of how sure twa is of what the item is (`metered`), the mark of its
// verdict (the same marks as the panel's lens: ✓ in order, ● certain, ◇ proposed by a source, ?
// waiting for the person, ! clashing, · unknown, a turning glyph while it is asked about or
// computed), the item as it lies now, and what it is with how that stands: "Heat (1995) · TMDB ·
// asked “Heat” 1995". The words stay in the plain color of the list; only the reason an item
// waits or is blocked ("several fit", "place taken") takes the tone of the mark, so the eye finds
// it even where the words are cut at the column. Whatever the row proposes is what Space
// approves; the pane says where the item goes. The arrow
// right unfolds an item's files under its row, the same rows the history window unfolds, with the
// sign of each step in the mark's column; on a file row the pane gives both paths in full.
namespace twa::ui {

namespace {

// The rows of an item's files in the plan window, without a new NFO: every item going to its place
// gets one, so it says nothing (the history window shows it, `Recorded::files`).
std::vector<talcite::ui::DiffRow> rows_of(const shelf::Plan& plan, const shelf::Placement& one) { return rowed(one, plan.cause, false); }

// The name of a source in words.
std::string source_named(const std::string& id, const Lang& said) { return said.get("sources", id); }

// How many items of a section are ticked.
std::size_t ticked_in(const Review& review, Section one) {
    return static_cast<std::size_t>(std::count_if(review.items(one).begin(), review.items(one).end(),
                                                  [&review](std::size_t item) { return review.ticked(item); }));
}

// The codes of the episodes a series being tidied up holds twice ("S01E03, S01E05"), each once, as
// the names write them.
std::string doubled_codes(const shelf::Placement& one) {
    const auto two = [](int number) { return (number < 10 ? "0" : "") + std::to_string(number); };

    std::string made;

    for (const shelf::Contest& each : one.contests) {
        const std::string code = "S" + two(each.disc.value_or(1)) + "E" + two(each.number.value_or(0));

        if (made.find(code) != std::string::npos) continue;

        made += (made.empty() ? "" : ", ") + code;
    }

    return made;
}

// The `Lang` key of a section's heading when the window chooses.
const char* section_key(const Review& review, Section one) {
    switch (one) {
        case Section::approve: return review.plan().cause == shelf::Cause::drop ? "bring" : "approve";
        case Section::move: return "move";
        case Section::fill: return "fill";
        case Section::tidy: return "tidy";
        default: return "approve";
    }
}

// The state of an item the window chooses about, in words: what blocks it, what is decided, what
// the sources said or what they were not asked, and for an approved item what it does; each piece
// after the one before it, behind a dot. A piece that says why the item waits or is blocked (a
// place taken, several candidates that fit, nothing found, a doubt of the plan) stands in `reason`,
// the role of the row's mark; the rest in the quiet role of an aside. The source an item follows is
// named alone: how sure it is, the meter says. `steps` tells an item in place from one that moves.
Inked state_of(const Review& review, std::size_t item, const std::string& reason) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = review.plan();
    const shelf::Placement& one = plan.placements[item];
    const Section section = review.section(item);
    const bool dropping = plan.cause == shelf::Cause::drop;
    const std::string aside = "twa.review.aside";

    const auto state = [&said](const char* key) { return said.get("review", "state", key); };

    Inked made;

    const auto joined = [&made](const std::string& more, const std::string& role) {
        if (!made.text.empty()) made.add(" · ", "twa.review.aside");

        made.add(more, role);
    };

    const auto alone = [&joined, &made](const std::string& more, const std::string& role) {
        joined(more, role);

        return made;
    };

    if (review.pending(item)) return alone(state("computing"), aside);

    if (review.unplanned(item)) return alone(state("unplanned"), reason);

    if (one.twin) return alone(filled(state("twin"), {natively(one.twin->filename())}), aside);

    if (one.standing == shelf::Standing::clashing) return alone(state("taken"), reason);

    // Another version in the library, or one that comes to the same place with the item.
    if (one.rival) {
        const bool coming = one.coming.has_value();

        if (!review.rivalry(item)) return alone(state(coming ? "coming" : "rival"), reason);

        if (*review.rivalry(item) == shelf::Rivalry::replace) return alone(state(coming ? "instead_coming" : "instead"), aside);

        return alone(state(coming ? "beside_coming" : "beside"), aside);
    }

    if (!one.contests.empty() && review.resolved(item)) return alone(state("ruled"), aside);

    // A series being tidied up names the episodes it holds twice, by their codes.
    if (!one.contests.empty() && shelf::episodic(one) && review.plan().cause == shelf::Cause::tidy)
        return alone(filled(state("doubled_series"), {doubled_codes(one)}), reason);

    if (!one.contests.empty())
        return alone(filled(state(shelf::episodic(one) ? "contested_series" : "contested"), {std::to_string(one.contests.size())}), reason);

    // A version another one takes the place of (`Review::replaced_by`).
    if (review.replaced_by(item)) return alone(state("yields"), aside);

    // An item to fill in says what it gets: its NFO files filled in, or updated from the source
    // when any of them is; its poster or the source's new one, or how many posters a series gets;
    // unticked, it stays as it is.
    if (section == Section::fill && !review.decision(item)) {
        if (!review.ticked(item) || !one.lacking) return alone(state("unfilled"), aside);

        joined(state("approved"), aside);

        const std::vector<shelf::Fill>& nfos = one.lacking->nfos;
        const std::vector<shelf::Poster>& posters = one.lacking->posters;

        const bool updating = std::any_of(nfos.begin(), nfos.end(), [](const shelf::Fill& each) { return !each.replaced.empty(); });

        if (!nfos.empty()) joined(state(updating ? "nfo_updates" : "nfo_fills"), aside);

        if (posters.size() == 1) joined(state(posters.front().superseded ? "poster_new" : "poster_gets"), aside);
        else if (posters.size() > 1) joined(filled(state("posters_get"), {std::to_string(posters.size())}), aside);

        return made;
    }

    if (section == Section::tidy)
        return review.ticked(item) && !review.decision(item) ? alone(state("approved"), aside)
               : review.ticked(item)                         ? alone(state("decided"), aside)
                                                             : alone(state("revoked"), reason);

    if (section == Section::move && !review.decision(item)) return alone(state(dropping ? "arranged" : "moves"), aside);

    if (const std::optional<Decision>& decided = review.decision(item); decided && !decided->brought) {
        if (decided->stays) return alone(state("kept"), aside);

        return alone(decided->spaced ? state("approved") : state("decided"), aside);
    }

    switch (review.asking(item)) {
        case Asking::waiting: return alone(state("asking"), aside);
        case Asking::aborted: joined(state("aborted"), reason); break;
        case Asking::answered:
        case Asking::none: break;
    }

    if (const shelf::Candidate* by = shelf::candidate_of(one); by != nullptr) {
        joined(source_named(by->source, said), "twa.review.source");
    } else if (review.asking(item) == Asking::answered) {
        const std::vector<shelf::Ranked>& heard = review.offered(item);

        joined(heard.empty() ? state("none") : !shelf::assured(heard.front()) ? state("feeble") : state("close"), reason);
    } else if (one.recognition) {
        joined(filled(state("unchecked"), {grounds(one.recognition->evidence, said)}), aside);
    } else {
        joined(state("nameless"), reason);
    }

    if (review.asking(item) == Asking::answered && review.asked_as(item)) joined(filled(state("query"), {quoted(*review.asked_as(item), said)}), aside);

    // A dropped item waiting for approval that the library already holds at its place says so,
    // since approving it brings nothing.
    if (dropping && one.present && !one.twin) joined(filled(said.get("plan", "row", "there"), {natively(one.to)}), reason);

    // What the plan doubts about the item is why it waits, however sure it is of what it is.
    for (const shelf::Doubt doubt : one.doubts) {
        std::string told = said.get("plan", "doubt", doubt_key(doubt));

        if (const std::string separator = " · "; told.starts_with(separator)) told.erase(0, separator.size());

        joined(told, reason);
    }

    // A dropped item brought in as it is says so first, since that is what happens to it; unticked,
    // it stays outside, and its row tells only what it is.
    if (dropping && one.as_is && review.ticked(item)) {
        Inked first;

        first.add(state("lands"), aside);

        if (!made.text.empty()) {
            first.add(" · ", aside);
            first.add(made);
        }

        return first;
    }

    if (!dropping && one.steps.empty() && (one.recognition || shelf::candidate_of(one) != nullptr)) joined(state("inplace"), aside);

    return made;
}

// The mark of an item's row, as the name of its role in the skin: computing while the window works
// on it or asks about it; a clash as blocked, and so an item whose plan could not be computed
// (`Review::unplanned`); what is ticked and settled (a copy for the trash, another version with its
// answer, a decision, an approval kept or brought in, a drop brought in as it is) as certain when
// it moves and in order when nothing happens to it, and the same unticked as waiting, since it then
// stays as it lies; and otherwise the item's verdict (`shelf::verdict`), as the panel's lens shows
// it. A decision makes the plan approve the item even while its tick is off, so the tick, not the
// plan, tells whether it settles anything. A dropped copy of a film the library holds is in order:
// nothing comes. An item to fill in is certain ticked, since something happens to it, and in order
// unticked. Undoing and redoing mark by the verdict alone; an undo from the panels, whose things
// are not recognized at all, by how they stand.
const char* mark_of(const Review& review, std::size_t item) {
    const shelf::Placement& one = review.plan().placements[item];
    const Section section = review.section(item);
    const bool ticked = review.ticked(item);
    const char* settled = one.steps.empty() ? "tidy" : "certain";

    if (!review.choosing() && review.plan().panel)
        return one.staying                                      ? "doubtful"
               : one.standing == shelf::Standing::certain ? "certain"
               : one.standing == shelf::Standing::unknown ? "unknown"
                                                          : "tidy";

    if (!review.choosing()) return sign_of(shelf::verdict(one));

    if (review.pending(item) || review.asking(item) == Asking::waiting) return "pending";

    if (review.unplanned(item)) return "clashing";

    if (one.twin) return review.plan().cause == shelf::Cause::drop ? "tidy" : ticked ? "certain" : "doubtful";

    if (one.standing == shelf::Standing::clashing) return "clashing";

    if (shelf::disputed(one)) return review.resolved(item) && ticked ? "certain" : "doubtful";

    if (const std::optional<Decision>& made = review.decision(item)) {
        if (!ticked) return "doubtful";

        return made->stays ? "tidy" : settled;
    }

    if (section == Section::fill) return ticked ? "certain" : "tidy";

    if (section == Section::tidy || section == Section::move) return ticked ? settled : "doubtful";

    if (review.plan().cause == shelf::Cause::drop && ticked) return settled;

    return sign_of(shelf::verdict(one));
}

// Where an item goes and the NFO it gets, as the pane says it: the first file it moves, in full
// (a drop brings the thing from outside, so the same name on both sides is still a journey; when
// tidying it means the item stays), and an NFO already there that gets filled in. A new NFO goes
// unsaid: every item going to its place gets one, and the files under the unfolded item list it. A
// series has as many NFO files as it has episodes, so it counts them. Another version and a copy
// say their own sentence instead of
// the destination; a destination outside the folder the list is narrowed to (`scope`, empty when it
// is not) says so. The sentences of the NFO start with their separator, made to follow another.
std::string destined(const shelf::Plan& plan, const shelf::Placement& one, const std::filesystem::path& scope) {
    const Lang& said = Lang::instance();

    std::string made;

    if (one.standing != shelf::Standing::clashing && !one.rival && !one.twin)
        for (const talcite::ui::DiffRow& row : rows_of(plan, one))
            if (row.right.has_value() && !row.right->text.empty()) {
                if (plan.cause == shelf::Cause::drop || !row.left.has_value() || row.left->text != row.right->text) {
                    made = filled(said.get("plan", "target"), {row.right->text});

                    if (!scope.empty() && !shelf::meets(one.to, scope)) made += filled(said.get("plan", "outside"), {natively(scope.filename())});
                }

                break;
            }

    std::size_t refilled = 0;

    for (const shelf::Step& step : one.steps)
        if (const auto* wrote = std::get_if<shelf::Wrote>(&step); wrote != nullptr && !wrote->fresh) {
            ++refilled;

            if (!shelf::episodic(one)) made += filled(said.get("plan", "nfo", "filled"), {natively(wrote->at.filename())});
        }

    if (shelf::episodic(one) && refilled > 0) made += filled(said.get("plan", "nfo", "refilled"), {std::to_string(refilled)});

    return made;
}

// What an item carries in parts, said after what it is: an album its tracks, a series its episodes
// and how many of them stay put because their place is taken, which the person should know before
// approving. Each piece starts with its separator.
std::string parts_of(const shelf::Plan& plan, const shelf::Placement& one, const Lang& said) {
    if (one.parts.empty()) return {};

    if (!shelf::episodic(one)) return filled(said.counted(one.parts.size(), "plan", "tracks"), {std::to_string(one.parts.size())});

    std::string made = filled(said.counted(one.parts.size(), "plan", "episodes"), {std::to_string(one.parts.size())});

    const auto collided = std::count_if(plan.clashes.begin(), plan.clashes.end(), [&one](const shelf::Clash& clash) {
        return std::any_of(one.parts.begin(), one.parts.end(), [&clash](const shelf::Part& part) {
            return std::find(clash.from.begin(), clash.from.end(), part.from) != clash.from.end();
        });
    });

    if (collided > 0) made += filled(said.get("plan", "collided"), {std::to_string(collided)});

    return made;
}

// Where an item of an undo or redo goes back: the right side of its first row that has one, or
// nothing for a thing that only goes to the trash.
std::optional<std::string> gone_back(const shelf::Plan& plan, const shelf::Placement& one) {
    for (const talcite::ui::DiffRow& row : rows_of(plan, one))
        if (row.right.has_value() && !row.right->text.empty()) return row.right->text;

    return std::nullopt;
}

// The state of an item of an undo or redo from the panels: a copy goes away from its folder (or
// comes again into it), a move goes back to its folder, a rename and a change from Info get their
// other name or value back; what stays as it is, or has nothing to do, says where it lies.
std::string panel_row(const shelf::Plan& plan, const shelf::Placement& one) {
    const Lang& said = Lang::instance();
    const bool again = plan.cause == shelf::Cause::redo;
    const char* own = again ? "panelredo" : "panelundo";

    if (one.standing == shelf::Standing::unknown) return said.get("plan", "vanished");

    if (!one.staying)
        for (const shelf::Step& step : one.steps) {
            if (const auto* gone = std::get_if<shelf::Erased>(&step))
                return filled(said.get("panelundo", "gone"), {natively(gone->at.parent_path())});

            if (const auto* copy = std::get_if<shelf::Copied>(&step))
                return filled(said.get("panelredo", "again"), {natively(copy->at.parent_path())});

            if (const auto* moved = std::get_if<shelf::Moved>(&step)) {
                if (moved->from.parent_path() == moved->to.parent_path())
                    return filled(said.get(own, "back"), {talcite::fs::to_string(moved->to.filename())});

                return filled(said.get(branch(plan.cause), "went"), {natively(moved->to.parent_path())});
            }

            if (const auto* change = std::get_if<shelf::Altered>(&step))
                return filled(said.get(own, "back"), {facet_said(change->facet, change->after)});
        }

    return natively(one.from.parent_path());
}

// What an item of an undo or redo from the panels means, for the pane: what stays as it is says
// why (it changed since, or its old place is taken); a copy going away that had replaced a file
// says that the file does not come back; the rest goes back to how it was.
std::string panel_about(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = review.plan();
    const shelf::Placement& one = plan.placements[item];

    if (one.staying) return said.get("panelundo", "about", *one.staying == shelf::Staying::taken ? "taken" : "changed");

    if (review.section(item) != Section::ready) return panel_row(plan, one);

    for (const shelf::Step& step : one.steps)
        if (const auto* gone = std::get_if<shelf::Erased>(&step); gone != nullptr && gone->replaced) return said.get("panelundo", "about", "replaced");

    return said.get(plan.cause == shelf::Cause::redo ? "panelredo" : "panelundo", "about", "ready");
}

// The state of an item of an undo or redo: where it goes back, or why it does not, or why it goes
// to the library's trash instead. The panels' history says it in its own words (`panel_row`).
std::string returned(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = review.plan();
    const shelf::Placement& one = plan.placements[item];

    if (plan.panel) return panel_row(plan, one);

    if (one.standing == shelf::Standing::unknown) {
        const bool expired = std::find(one.doubts.begin(), one.doubts.end(), shelf::Doubt::expired) != one.doubts.end();

        return said.get("plan", expired ? "expired" : "vanished");
    }

    if (one.standing == shelf::Standing::clashing) return filled(said.get("plan", "row", "clash"), {natively(one.to)});

    std::string made = gone_back(plan, one).value_or(said.get("plan", "row", "gone"));

    for (const shelf::Doubt doubt : one.doubts) made += said.get("plan", "doubt", doubt_key(doubt));

    // A thing taken with F6 that cannot go back where it came from goes to the library's trash, and
    // the row says why: the folder it was dropped from is out of reach, or its place is taken.
    if (!one.stranded.empty()) {
        const shelf::Stranded& stray = one.stranded.front();

        made += stray.why == shelf::Amiss::taken ? filled(said.get("plan", "stranded", "taken"), {natively(stray.origin)})
                                                 : filled(said.get("plan", "stranded", "gone"), {natively(stray.home)});
    }

    return made;
}

// The tick of an item's row: none where nothing can be done with it.
std::string box_of(const Review& review, std::size_t item) {
    const bool boxed = review.choosing() || review.section(item) == Section::ready;

    return boxed ? (review.ticked(item) ? "[x]" : "[ ]") : std::string{};
}

// What an item is with how that stands, as its row says it: the proposal of the row (a decision,
// else the candidate the item follows, else the recognition), then the state (`state_of`), its
// reasons in the role of the row's mark; when undoing, where it goes back.
Inked worded(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();
    const shelf::Placement& one = review.plan().placements[item];

    Inked made;

    if (!review.choosing()) {
        made.add(returned(review, item));

        return made;
    }

    std::string is;

    if (one.twin) {
        is = filled(said.get("review", "row", "twin"), {natively(*one.twin)});
    } else if (const std::optional<Decision>& made = review.decision(item); made && made->stays) {
        is = said.get("review", "row", "stays");
    } else if (const std::optional<shelf::Identity> shown = review.proposal(item)) {
        is = entitled(*shown);
    } else {
        is = said.get("review", "row", "unknown");
    }

    made.add(is);

    // An item made of several files says what they are together: the season, when they share one,
    // and how many episodes.
    if (assembled(review.plan(), one)) {
        const int season = *one.parts.front().identity.parent->number;

        if (std::all_of(one.parts.begin(), one.parts.end(), [season](const shelf::Part& part) { return *part.identity.parent->number == season; }))
            made.add(filled(said.get("review", "season"), {std::to_string(season)}));

        made.add(parts_of(review.plan(), one, said));
    }

    const Inked state = state_of(review, item, std::string{"twa.state."} + mark_of(review, item));

    if (!state.text.empty()) {
        made.add(" · ", "twa.review.aside");
        made.add(state);
    }

    return made;
}

// How sure twa is of what an item is, for its meter: being asked about or computed while the
// window is at it; else the plan's confidence (`shelf::confidence`), resting on a source when the
// item follows a candidate or is approved, on its name otherwise. An identical copy has nothing to
// be sure of.
Sureness sureness_of(const Review& review, std::size_t item) {
    const shelf::Placement& one = review.plan().placements[item];

    if (review.pending(item) || review.asking(item) == Asking::waiting) return {Ground::asking};

    const std::optional<shelf::Confidence> level = shelf::confidence(one);

    if (!level) return {};

    return {shelf::approved(one) || shelf::candidate_of(one) != nullptr ? Ground::source : Ground::name, *level};
}

}

// An identity in words: the title with the years, an album with its artist before the title.
std::string entitled(const shelf::Identity& one) {
    const std::string years = cells::years_of(one.years);

    return years.empty() ? cells::authored(one) : cells::authored(one) + " (" + years + ")";
}

// What the sources were asked: the title in the language's quotation marks, and the year after it.
std::string quoted(const shelf::Identity& one, const Lang& said) {
    if (!one.years.from) return filled(said.get("review", "quoted", "plain"), {one.title});

    return filled(said.get("review", "quoted", "dated"), {one.title, std::to_string(*one.years.from)});
}

// The heading of a section. Choosing: how many items it holds and how many are ticked; the tidy
// section only how many it holds, unless the list is narrowed to a folder, where it shows its
// items. Undoing and redoing speak as the history does.
std::string headed(const Review& review, Section one) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = review.plan();
    const std::string many = std::to_string(review.items(one).size());

    if (review.choosing()) {
        if (one == Section::tidy && !review.narrowed()) return filled(said.get("review", "hidden"), {many});

        return filled(said.get("review", "section", section_key(review, one)), {many, std::to_string(ticked_in(review, one))});
    }

    const char* own = branch(plan.cause);

    switch (one) {
        case Section::ready: return filled(said.get(own, "certain"), {many});
        case Section::stays: return filled(said.get("panelundo", "changed"), {many});
        case Section::clashing: return filled(said.get("plan", "clashing"), {many});
        case Section::unknown: return filled(said.get(own, "unknown"), {many});
        case Section::tidy: return filled(said.get(own, "tidy"), {many});
        default: return {};
    }
}

// What a section means, for the pane when the cursor stands on its heading.
std::string meant(const Review& review, Section one) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = review.plan();

    if (review.choosing()) {
        if (one == Section::approve && plan.cause == shelf::Cause::drop) return said.get("review", "about", "bring");

        return said.get("review", "about", section_key(review, one));
    }

    const char* own = branch(plan.cause);

    switch (one) {
        case Section::ready: return said.get(own, "about", "ready");
        case Section::stays: return said.get("panelundo", "about", "changed");
        case Section::clashing: return said.get("plan", "about", "clashing");
        case Section::unknown: return said.get(own, "about", "unknown");
        case Section::tidy: return said.get(own, "about", "tidy");
        default: return {};
    }
}

// The row of a section's heading: its words from the name column across the rest of the row, so a
// long heading is not cut at the column, in the role of a heading.
talcite::ui::TableRow heading_row(const Review& review, Section one) {
    return {talcite::ui::TableCell{}, talcite::ui::TableCell{}, talcite::ui::TableCell{},
            talcite::ui::TableCell{headed(review, one), "twa.plan.group", true}};
}

// Whether a dropped item is made of several files pointed at one by one, as a series of loose
// episodes is: some of its parts lie outside the thing it starts at. A folder dropped in holds its
// parts.
bool assembled(const shelf::Plan& plan, const shelf::Placement& one) {
    return plan.cause == shelf::Cause::drop && std::any_of(one.parts.begin(), one.parts.end(), [&one](const shelf::Part& part) {
               return !twa::within(part.from, one.from);
           });
}

// The row of an item: its tick, the meter of how sure twa is of it (`sureness_of`), the mark of how
// it stands (`mark_of`) with the glyph from the skin, turning at the beat while the item is asked
// about or computed, its name as it lies now, and its words (`worded`) with their reasons in the
// tone of the mark. Undoing and redoing have no meter: what goes back is not recognized anew. The
// words of an undo from the panels name a whole folder; too long, they lose its middle, so the
// verb and the folder's own name stay.
talcite::ui::TableRow item_row(const Review& review, std::size_t item, const talcite::ui::Skin& skin, std::size_t beat) {
    const shelf::Plan& plan = review.plan();
    const shelf::Placement& one = plan.placements[item];

    const std::vector<talcite::ui::DiffRow> files = rows_of(plan, one);

    std::string name = natively(one.from);

    // A dropped thing lies outside the library, its path in full: when its first row does not name
    // where it lies (nothing is known about it and it is not brought, or the row makes a folder) it
    // goes by its name. So does a thing of an undo from the panels: its words say where it lies.
    if (one.twin || plan.panel) name = natively(one.from.filename());
    else if (!files.empty() && files.front().left.has_value()) name = files.front().left->text;
    else if (plan.cause == shelf::Cause::drop) name = natively(one.from.filename());

    // An item made of several files pointed at one by one says how many, before the first of them,
    // so the row does not look like one file.
    if (assembled(plan, one)) name = filled(Lang::instance().counted(one.parts.size(), "review", "gathered"), {std::to_string(one.parts.size()), name});

    // In a list narrowed to a folder, an item lying in it goes by its path from there, since the
    // window's title names the folder; one that is the folder or holds it keeps its path from the
    // library's root. A folder keeps the separator its row ends with.
    if (review.narrowed() && one.from != plan.scope && twa::within(one.from, plan.scope)) {
        const bool folder = !name.empty() && (name.back() == '/' || name.back() == static_cast<char>(std::filesystem::path::preferred_separator));

        name = natively(one.from.lexically_relative(plan.scope)) + (folder ? std::string(1, name.back()) : std::string{});
    }

    const std::string mark = mark_of(review, item);
    const std::string role = "twa.state." + mark;
    const std::string sign = mark == "pending" ? pending_glyph(skin, beat) : talcite::utf8::encode(skin.glyph(role));
    const Inked meter = review.choosing() ? metered(sureness_of(review, item), skin, beat) : Inked{};
    const Inked words = worded(review, item);

    return {talcite::ui::TableCell{box_of(review, item), "twa.table.mark"},
            talcite::ui::TableCell{meter.text, {}, false, talcite::ui::Elide::none, meter.marks}, talcite::ui::TableCell{sign, role},
            talcite::ui::TableCell{name, {}},
            talcite::ui::TableCell{words.text, {}, false, plan.panel ? talcite::ui::Elide::middle : talcite::ui::Elide::none, words.marks}};
}

// How many items a folder of things holds, in words.
std::string counted_items(std::size_t many) {
    return filled(Lang::instance().counted(many, "review", "container", "items"), {std::to_string(many)});
}

// How many of the items are ticked.
std::size_t ticked_of(const Review& review, const std::vector<std::size_t>& items) {
    return static_cast<std::size_t>(std::count_if(items.begin(), items.end(), [&review](std::size_t item) { return review.ticked(item); }));
}

// The row of a folder of things a drop found its items in: a tick that is full when all its items
// in the section are ticked, empty when none is, and half otherwise; the glyph of a folded or an
// unfolded folder; its name; how many items it holds and how many are ticked.
talcite::ui::TableRow container_row(const Review& review, const std::filesystem::path& folder, const std::vector<std::size_t>& items,
                                    bool open, const talcite::ui::Skin& skin) {
    const std::size_t ticked = ticked_of(review, items);
    const std::string box = ticked == 0 ? "[ ]" : ticked == items.size() ? "[x]" : "[-]";

    std::string mark;

    talcite::utf8::encode(skin.glyph(open ? "twa.plan.unfolded" : "twa.plan.folded"), mark);

    return {talcite::ui::TableCell{box, "twa.table.mark"}, talcite::ui::TableCell{}, talcite::ui::TableCell{mark, "twa.plan.group"},
            talcite::ui::TableCell{natively(folder.filename()), "twa.plan.group"},
            talcite::ui::TableCell{filled(Lang::instance().get("review", "container", "row"), {counted_items(items.size()), std::to_string(ticked)}),
                                   "twa.hint"}};
}

// The pane on a folder of things: its name and how many items it holds, where it lies, how many of
// them are ticked, and what the keys do on it.
std::array<std::string, 5> container_pane(const Review& review, const std::filesystem::path& folder,
                                          const std::vector<std::size_t>& items) {
    const Lang& said = Lang::instance();

    return {natively(folder.filename()) + " · " + counted_items(items.size()), filled(said.get("review", "pane", "from"), {natively(folder)}),
            filled(said.get("review", "container", "ticked"), {std::to_string(ticked_of(review, items)), std::to_string(items.size())}), " ",
            said.get("review", "container", "keys")};
}

// The first line of the pane: what the item is and how that is known, with the parts it carries
// (`parts_of`). A decision, an approval, a candidate of a source and a recognition from disk each
// say so in their own words. When undoing or redoing, where the item goes back, or why it does not.
std::string about_of(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = review.plan();
    const shelf::Placement& one = plan.placements[item];

    if (!review.choosing() && plan.panel) return panel_about(review, item);

    if (!review.choosing())
        return review.section(item) == Section::ready && gone_back(plan, one) ? filled(said.get(branch(plan.cause), "went"), {returned(review, item)})
                                                                               : returned(review, item);

    if (one.twin) return filled(said.get(plan.cause == shelf::Cause::drop ? "drop" : "plan", "twinned"), {natively(*one.twin)});

    const std::string parts = parts_of(plan, one, said);

    if (const std::optional<Decision>& made = review.decision(item)) {
        if (made->stays) return said.get("review", "pane", "stays");

        if (made->follows) {
            const shelf::Candidate& by = *made->follows;

            // Space on a guess from the disk, and Keep the guess, approve it as an entry by hand,
            // but the person typed nothing: the line says where the guess came from.
            if (shelf::handmade(by) && one.recognition && by.card == shelf::handmade(one.recognition->identity).card)
                return filled(said.get("review", "pane", "guessed"), {entitled(by), grounds(one.recognition->evidence, said)}) + parts;

            if (shelf::handmade(by)) return filled(said.get("plan", "entered"), {entitled(by)}) + parts;

            return filled(said.get("review", "pane", "decided"), {filled(said.get("plan", "matched"), {entitled(by), whence_of(by, said)})}) +
                   parts;
        }
    }

    if (shelf::approved(one) && review.section(item) != Section::approve) {
        if (one.approval && one.approval->way == shelf::Approval::Way::stays) return said.get("review", "pane", "stays");

        if (const std::optional<shelf::Identity> shown = review.proposal(item))
            return filled(said.get("review", "pane", "approved"), {entitled(*shown)}) + parts;
    }

    if (const shelf::Candidate* by = shelf::candidate_of(one); by != nullptr) {
        if (shelf::handmade(*by)) return filled(said.get("plan", "entered"), {entitled(*by)}) + parts;

        return filled(said.get("plan", "matched"), {entitled(*by), whence_of(*by, said)}) + parts;
    }

    if (!one.recognition) return said.get("review", "pane", "unknown");

    std::string made = filled(said.get("plan", "described"), {entitled(one.recognition->identity), grounds(one.recognition->evidence, said)}) + parts;

    for (const shelf::Doubt doubt : one.doubts) made += said.get("plan", "doubt", doubt_key(doubt));

    return made;
}

// The second line of the pane: how sure twa is of what the item is, in words and in the meter
// (`sureness_of`), and what that rests on: the evidence of the recognition on disk. Undoing and
// redoing recognize nothing anew, so the line stays empty.
Inked sured_of(const Review& review, std::size_t item, const talcite::ui::Skin& skin, std::size_t beat) {
    const Lang& said = Lang::instance();
    const shelf::Placement& one = review.plan().placements[item];

    Inked made;

    if (!review.choosing()) {
        made.add(" ");

        return made;
    }

    const Sureness sure = sureness_of(review, item);

    made.add(said.get("plan", "confidence", "title") + " " + sure_word(sure) + " ");
    made.add(metered(sure, skin, beat));

    if (one.recognition && !one.recognition->evidence.empty())
        made.add(" · " + filled(said.get("review", "pane", "grounds"), {grounds(one.recognition->evidence, said)}));

    return made;
}

namespace {

// A fraction with two digits after the language's decimal mark, as the pane gives scores.
std::string decimal(double value) {
    const auto hundredths = static_cast<long>(value * 100.0 + 0.5);
    const long rest = hundredths % 100;

    return std::to_string(hundredths / 100) + Lang::instance().get("meta", "decimal") + (rest < 10 ? "0" : "") + std::to_string(rest);
}

// How well the candidates fit, after what was asked: the score of the best one, and of the second
// with its name when there is one, so the person sees why the answer decides or does not.
std::string scored(const std::vector<shelf::Ranked>& heard) {
    const Lang& said = Lang::instance();

    if (heard.empty()) return {};

    if (heard.size() == 1) return filled(said.get("review", "pane", "score"), {decimal(heard.front().score)});

    return filled(said.get("review", "pane", "scores"), {decimal(heard.front().score), entitled(heard[1].candidate.card.identity), decimal(heard[1].score)});
}

}

namespace {

// For a file that a drop into a series folder let go, while it is a thing of its own
// (`Placement::otherwise`): that the series' source has no such episode; nothing for anything else.
std::string unframed_said(const shelf::Placement& one) {
    if (!one.otherwise || !one.parts.empty() || one.otherwise->parts.empty()) return {};

    const shelf::Identity& episode = one.otherwise->parts.front().identity;

    return filled(Lang::instance().get("review", "pane", "unframed"), {entitled(*episode.parent->parent), shelf::coded(episode)});
}

// What the sources were asked about the item and what they gave (`asked_of`), without the line's
// beginning.
std::string heard_of(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();

    const std::optional<shelf::Identity>& as = review.asked_as(item);

    switch (review.asking(item)) {
        case Asking::waiting: return as ? filled(said.get("review", "pane", "asking"), {quoted(*as, said)}) : said.get("review", "state", "asking");
        case Asking::aborted: return said.get("review", "pane", "aborted");
        case Asking::answered: {
            const std::size_t many = review.offered(item).size();

            if (!as) return " ";

            if (many == 0) return filled(said.get("review", "pane", "nothing"), {quoted(*as, said)});

            return filled(said.counted(many, "review", "pane", "asked"), {quoted(*as, said), std::to_string(many)}) + " " + scored(review.offered(item));
        }
        case Asking::none: break;
    }

    return " ";
}

}

// The third line of the pane: what the sources were asked and what they gave, with how well the
// candidates fit (`scored`), that the asking is under way, or that it was aborted before this item;
// for a file a drop into a series folder let go, first that the series' source lacks the episode.
std::string asked_of(const Review& review, std::size_t item) {
    if (!review.choosing()) return " ";

    const std::string lacking = unframed_said(review.plan().placements[item]);
    const std::string heard = heard_of(review, item);

    if (lacking.empty()) return heard;

    return heard == " " ? lacking : lacking + " " + heard;
}

namespace {

// What an album does with the tracks and files it meets at its place, by the answers: how many take
// the place of the old ones, how many stay beside them, and how many are skipped, an unanswered one
// among them; a series the same with the episodes its seasons hold, a second file of an episode
// sent to the trash counted among those replaced.
std::string met_said(const shelf::Placement& one) {
    std::size_t replaced = 0;
    std::size_t kept = 0;
    std::size_t skipped = 0;

    for (const shelf::Contest& each : one.contests) {
        const shelf::Ruling* ruling = shelf::ruling_of(one, each);

        if (ruling == nullptr || ruling->way == shelf::Ruling::Way::skip) ++skipped;
        else if (ruling->way == shelf::Ruling::Way::replace || ruling->way == shelf::Ruling::Way::trash) ++replaced;
        else ++kept;
    }

    return filled(Lang::instance().get("plan", shelf::episodic(one) ? "contest_series" : "contest"),
                  {std::to_string(replaced), std::to_string(kept), std::to_string(skipped)});
}

}

// The fourth line of the pane: what happens to the item when carried out: where it goes (the first
// file in full), another version beside the old file or in its place, or beside or in place of a
// version that comes to the same place with it, which then goes to the library's trash or stays
// outside, as the row of that version says, what an album does with the
// tracks it meets at its place, a copy to the trash, the NFO, what an item to fill in gets (its
// NFO, with the fields the source changed, and its poster, without its extension, which comes from
// the bytes), or that it stays where it is because it is not ticked; a clash names the place that
// is taken.
std::string fate_of(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = review.plan();
    const shelf::Placement& one = plan.placements[item];
    const bool ticked = review.ticked(item);
    const bool dropping = plan.cause == shelf::Cause::drop;

    if (!review.choosing()) return " ";

    if (one.standing == shelf::Standing::clashing) return filled(said.get("plan", "row", "clash"), {natively(one.to)});

    if (review.section(item) == Section::tidy && !ticked)
        return one.print ? said.get("review", "pane", "revoking") : said.get("plan", "row", "stays");

    if (review.section(item) == Section::fill && !review.decision(item)) {
        if (!ticked || !one.lacking) return said.get("plan", "row", "stays");

        std::string made;

        const std::vector<shelf::Fill>& nfos = one.lacking->nfos;
        const std::vector<shelf::Poster>& posters = one.lacking->posters;

        // One NFO is named, with the fields the source replaces in it; several are counted: new,
        // filled in and updated.
        if (nfos.size() == 1) {
            const shelf::Fill& only = nfos.front();
            const std::string file = natively(only.nfo.at.filename());

            std::vector<shelf::Trait> traits;

            for (const auto& [scope, these] : only.replaced)
                for (const shelf::Trait trait : these)
                    if (std::find(traits.begin(), traits.end(), trait) == traits.end()) traits.push_back(trait);

            std::string fields;

            for (const shelf::Trait trait : traits)
                fields += (fields.empty() ? "" : ", ") + said.get("card", "trait", std::string{shelf::rule(trait).name});

            made += fields.empty() ? filled(said.get("plan", "nfo", only.nfo.fresh ? "fresh" : "filled"), {file})
                                   : filled(said.get("plan", "nfo", "updated"), {file, fields});
        } else if (nfos.size() > 1) {
            const auto fresh = std::count_if(nfos.begin(), nfos.end(), [](const shelf::Fill& each) { return each.nfo.fresh; });
            const auto updated = std::count_if(nfos.begin(), nfos.end(), [](const shelf::Fill& each) { return !each.replaced.empty(); });
            const auto refilled = static_cast<std::ptrdiff_t>(nfos.size()) - fresh - updated;

            made += updated == 0 ? filled(said.get("plan", "nfo", "counted"), {std::to_string(fresh), std::to_string(refilled)})
                                 : filled(said.get("plan", "nfo", "recounted"), {std::to_string(fresh), std::to_string(refilled), std::to_string(updated)});
        }

        // One poster is named; several are counted, with how many of them replace one twa put.
        if (posters.size() == 1) {
            made += filled(said.get("plan", posters.front().superseded ? "poster_new" : "poster"), {natively(posters.front().at.filename())});
        } else if (posters.size() > 1) {
            const auto replaced = std::count_if(posters.begin(), posters.end(), [](const shelf::Poster& each) { return each.superseded.has_value(); });

            made += replaced == 0 ? filled(said.get("plan", "posters"), {std::to_string(posters.size())})
                                  : filled(said.get("plan", "posters_replaced"), {std::to_string(posters.size()), std::to_string(replaced)});
        }

        if (const std::string separator = " · "; made.starts_with(separator)) made.erase(0, separator.size());

        return made;
    }

    // A version another one takes the place of: to the library's trash when tidying, outside on a
    // drop, whatever its tick.
    if (const std::optional<std::size_t> by = review.replaced_by(item))
        return filled(said.get("plan", "row", dropping ? "yields_outside" : "yields_trash"), {natively(plan.placements[*by].from.filename())});

    if (!ticked) return said.get("plan", "row", dropping ? "outside" : "stays");

    if (one.twin) return said.get("plan", "choice", "bin");

    std::string made;

    // Taking the place of a version that comes with the item leaves that one outside on a drop and
    // sends it to the library's trash when tidying.
    const char* replacing = !one.coming ? "replace" : dropping ? "replace_outside" : "replace_coming";

    if (one.rival)
        made = one.rivalry == shelf::Rivalry::replace ? filled(said.get("plan", "rival", replacing), {natively(*one.rival)})
                                                      : filled(said.get("plan", "rival", "version"), {natively(*one.rival), video_of(one)});

    if (!one.contests.empty()) made = met_said(one);

    made += destined(plan, one, review.narrowed() ? plan.scope : std::filesystem::path{});

    if (const std::string separator = " · "; made.starts_with(separator)) made.erase(0, separator.size());

    return made.empty() ? said.get("plan", "row", "stays") : made;
}

// The last line of the pane: why Space does nothing on the item, or that it brings the item in as
// it is. What Space approves the first line of the pane names already, and the keys under the pane
// say what Space does, so an item Space would approve leaves the line empty.
std::string hint_of(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();

    if (!review.choosing() || review.ticked(item)) return " ";

    if (const Refusal why = review.refusal(item); why != Refusal::none) return refusal_said(why);

    if (const std::optional<Decision>& made = review.decision(item); made && made->brought) return said.get("review", "pane", "lands");

    return " ";
}

namespace {

// Whether a side of a file row names a folder: it ends with a separator, as the rows spell folders.
bool foldered(const std::optional<talcite::ui::DiffSide>& side) {
    return side && !side->text.empty() && (side->text.back() == '/' || side->text.back() == static_cast<char>(std::filesystem::path::preferred_separator));
}

// A side of an item's file row as the unfolded list shows it under the item's row. When the item
// is a folder going to a folder (its first row), the rows after it name their files beneath one of
// the two, indented as in a tree, so that a deep name keeps what tells it apart; the first row, and
// every row of a loose item, stand as they are. A missing side says what the step does instead:
// new, or to the trash.
std::string nested(const std::vector<talcite::ui::DiffRow>& rows, std::size_t at, const std::optional<talcite::ui::DiffSide>& side,
                   const std::string& otherwise) {
    if (!side) return otherwise;

    if (at == 0 || !foldered(rows.front().left) || !foldered(rows.front().right)) return side->text;

    for (const std::string& base : {rows.front().left->text, rows.front().right->text})
        if (side->text.size() > base.size() && side->text.starts_with(base)) return "  " + side->text.substr(base.size());

    return side->text;
}

}

// The file rows of an item, as its row unfolds them: the rows of its steps (`rowed`), the same the
// history window unfolds.
std::vector<talcite::ui::DiffRow> files_of(const Review& review, std::size_t item) {
    return rows_of(review.plan(), review.plan().placements[item]);
}

// The row of one of an item's files under the item's row: no tick, the sign of its step in the
// mark's column (a move, something new, something to the trash) with the glyph from the skin, and
// where the file lies now and where it goes, beneath the item's folders (`nested`), elided from the
// start, so that a long name keeps its end: the extension and the language of a subtitle.
talcite::ui::TableRow file_row(const Review& review, std::size_t item, std::size_t file, const talcite::ui::Skin& skin) {
    const Lang& said = Lang::instance();
    const std::vector<talcite::ui::DiffRow> rows = files_of(review, item);

    if (file >= rows.size()) return {};

    const talcite::ui::DiffRow& row = rows[file];
    const char* role = !row.left ? "twa.step.new" : !row.right ? "twa.step.binned" : "twa.step.moved";

    std::string sign;

    talcite::utf8::encode(skin.glyph(role), sign);

    return {talcite::ui::TableCell{},
            talcite::ui::TableCell{},
            talcite::ui::TableCell{sign, role},
            talcite::ui::TableCell{nested(rows, file, row.left, said.get("plan", "file", "new")), "twa.plan.file", false, talcite::ui::Elide::left},
            talcite::ui::TableCell{nested(rows, file, row.right, said.get("plan", "file", "binned")), row.right ? "twa.plan.file" : "twa.step.binned",
                                   false, talcite::ui::Elide::left}};
}

// The single row that stands for an item's files while the item is being computed: its files are
// those of a plan about to change. Its glyph turns at the beat, as the item's does.
talcite::ui::TableRow computing_row(const talcite::ui::Skin& skin, std::size_t beat) {
    return {talcite::ui::TableCell{}, talcite::ui::TableCell{}, talcite::ui::TableCell{pending_glyph(skin, beat), "twa.state.pending"},
            talcite::ui::TableCell{"  " + Lang::instance().get("review", "state", "computing"), "twa.state.pending"}, talcite::ui::TableCell{}};
}

// How many files the arrow right unfolds under an item, for the pane: only when there is more than
// the one the pane names, and not while the item is being computed.
std::string unfolding_of(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();

    if (review.pending(item)) return {};

    const std::size_t many = files_of(review, item).size();

    return many > 1 ? filled(said.counted(many, "review", "pane", "files"), {std::to_string(many)}) : std::string{};
}

// The second and third lines of the pane on one of an item's file rows: where the file lies now
// and where it goes, both in full, or that it is new, or that it goes to the trash.
std::pair<std::string, std::string> paths_of(const Review& review, std::size_t item, std::size_t file) {
    const Lang& said = Lang::instance();
    const std::vector<talcite::ui::DiffRow> rows = files_of(review, item);

    if (file >= rows.size()) return {" ", " "};

    const talcite::ui::DiffRow& row = rows[file];

    return {filled(said.get("review", "pane", "from"), {row.left ? row.left->text : said.get("plan", "file", "new")}),
            filled(said.get("review", "pane", "to"), {row.right ? row.right->text : said.get("plan", "file", "binned")})};
}

// Why a tick cannot go on an item, in words; nothing without a refusal.
std::string refusal_said(Refusal why) {
    const Lang& said = Lang::instance();

    switch (why) {
        case Refusal::nothing: return said.get("review", "pane", "refused", "nothing");
        case Refusal::taken: return said.get("review", "pane", "refused", "taken");
        case Refusal::version: return said.get("review", "pane", "refused", "version");
        case Refusal::tracks: return said.get("review", "pane", "refused", "tracks");
        case Refusal::episodes: return said.get("review", "pane", "refused", "episodes");
        case Refusal::doubled: return said.get("review", "pane", "refused", "doubled");
        case Refusal::leader: return said.get("review", "pane", "refused", "leader");
        case Refusal::busy: return said.get("review", "pane", "refused", "busy");
        case Refusal::unplanned: return said.get("review", "pane", "refused", "unplanned");
        case Refusal::none: break;
    }

    return {};
}

}
