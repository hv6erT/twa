#include "reviewrows.hpp"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "talcite/diff.hpp"
#include "talcite/fs.hpp"
#include "twa/match.hpp"

#include "dialogs.hpp"
#include "planrows.hpp"
#include "serials.hpp"

// The words of the plan window over a review (`Review`): the headings of its sections, the row of
// every item, the lines of the pane under the list, and the report. Pure functions of the review;
// a row is made only when the table fetches it.
//
// A row is the item as it lies now, and what it is with how that stands: "Heat (1995) · TMDB:
// high · asked “Heat” 1995". The second column takes the tone of the state (`twa.state.*`), so the
// eye finds what waits for a decision, what is being computed, what is decided and what is blocked.
// Whatever the row proposes is what Space approves; the pane says where the item goes.
namespace twa::ui {

namespace {

// The tones of the state column.
constexpr const char* doubtful_tone = "twa.state.doubtful";
constexpr const char* clashing_tone = "twa.state.clashing";
constexpr const char* pending_tone = "twa.state.pending";
constexpr const char* certain_tone = "twa.state.certain";

// A path as the system writes it.
std::string spelled(const std::filesystem::path& one) {
    std::filesystem::path made = one;

    made.make_preferred();

    return talcite::fs::to_string(made);
}

// The candidate the plan follows for an item, or null.
const shelf::Candidate* followed_by(const shelf::Placement& one) {
    if (!one.chosen || *one.chosen >= one.candidates.size()) return nullptr;

    return &one.candidates[*one.chosen].candidate;
}

// The sources a recognition rests on, in words, each once.
std::string grounds(const shelf::Recognition& known, const Lang& said) {
    std::string made;

    for (const shelf::Evidence evidence : known.evidence) {
        const std::string& word = said.get("plan", "evidence", evidence_key(evidence));

        if (made.find(word) != std::string::npos) continue;

        if (!made.empty()) made += ", ";

        made += word;
    }

    return made;
}

// The name of a source in words.
std::string source_named(const std::string& id, const Lang& said) { return said.get("sources", id); }

// How many items of a section are ticked.
std::size_t ticked_in(const Review& review, Section one) {
    return static_cast<std::size_t>(std::count_if(review.items(one).begin(), review.items(one).end(),
                                                  [&review](std::size_t item) { return review.ticked(item); }));
}

// The `Lang` key of a section's heading when the window chooses.
const char* section_key(const Review& review, Section one) {
    switch (one) {
        case Section::approve: return review.plan().cause == shelf::Cause::drop ? "bring" : "approve";
        case Section::move: return "move";
        case Section::tidy: return "tidy";
        default: return "approve";
    }
}

// The state of an item the window chooses about, in words with its tone: what blocks it, what is
// decided, what the sources said or what they were not asked, and for an approved item what it
// does. `steps` tells an item in place from one that moves.
std::pair<std::string, const char*> state_of(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = review.plan();
    const shelf::Placement& one = plan.placements[item];
    const Section section = review.section(item);
    const bool dropping = plan.cause == shelf::Cause::drop;

    const auto state = [&said](const char* key) { return said.get("review", "state", key); };

    if (review.pending(item)) return {state("computing"), pending_tone};

    if (one.twin) return {filled(state("twin"), {spelled(one.twin->filename())}), doubtful_tone};

    if (one.standing == shelf::Standing::clashing) return {state("taken"), clashing_tone};

    if (one.rival) {
        if (!review.rivalry(item)) return {state("rival"), doubtful_tone};

        return {state(*review.rivalry(item) == shelf::Rivalry::replace ? "instead" : "beside"), certain_tone};
    }

    if (section == Section::tidy) return review.ticked(item) && !review.decision(item) ? std::pair{state("approved"), certain_tone}
                                         : review.ticked(item)                         ? std::pair{state("decided"), certain_tone}
                                                                                       : std::pair{state("revoked"), doubtful_tone};

    if (section == Section::move && !review.decision(item)) return {state(dropping ? "arranged" : "moves"), certain_tone};

    if (const std::optional<Decision>& made = review.decision(item)) {
        if (made->stays) return {state("kept"), certain_tone};

        return {made->spaced ? state(dropping ? "arranged" : "approved") : state("decided"), certain_tone};
    }

    std::string made;

    const auto joined = [&made](const std::string& more) { made += (made.empty() ? "" : " · ") + more; };

    switch (review.asking(item)) {
        case Asking::waiting: return {state("asking"), pending_tone};
        case Asking::aborted: joined(state("aborted")); break;
        case Asking::answered:
        case Asking::none: break;
    }

    if (const shelf::Candidate* by = followed_by(one); by != nullptr) {
        const std::optional<shelf::Confidence> level = shelf::confidence(one);

        joined(filled(state("found"), {source_named(by->source, said), said.get("plan", "confidence", confident(level.value_or(shelf::Confidence::high)))}));
    } else if (review.asking(item) == Asking::answered) {
        const std::vector<shelf::Ranked>& heard = review.offered(item);

        joined(heard.empty() ? state("none") : !shelf::assured(heard.front()) ? state("feeble") : state("close"));
    } else if (one.recognition) {
        joined(filled(state("unchecked"), {grounds(*one.recognition, said)}));
    } else {
        joined(state("nameless"));
    }

    if (review.asking(item) == Asking::answered && review.asked_as(item)) joined(filled(state("query"), {quoted(*review.asked_as(item), said)}));

    // How a dropped item lands comes first, since that is what Space brings in.
    if (dropping && one.as_is) made = made.empty() ? state("lands") : state("lands") + " · " + made;
    else if (!dropping && one.steps.empty() && (one.recognition || followed_by(one) != nullptr)) joined(state("inplace"));

    return {made, doubtful_tone};
}

// Where an item goes and the NFO it gets, as the pane says it: the first file it moves, in full
// (a drop brings the thing from outside, so the same name on both sides is still a journey; when
// tidying it means the item stays), and its NFO new or filled in. A series has as many NFO files as
// it has episodes, so it counts them. Another version and a copy say their own sentence instead of
// the destination. The sentences of the NFO start with their separator, made to follow another.
std::string destined(const shelf::Plan& plan, const shelf::Placement& one) {
    const Lang& said = Lang::instance();

    std::string made;

    if (one.standing != shelf::Standing::clashing && !one.rival && !one.twin)
        for (const talcite::ui::DiffRow& row : rowed(one, plan.cause))
            if (row.right.has_value() && !row.right->text.empty()) {
                if (plan.cause == shelf::Cause::drop || !row.left.has_value() || row.left->text != row.right->text)
                    made = filled(said.get("plan", "target"), {row.right->text});

                break;
            }

    std::size_t fresh = 0;
    std::size_t refilled = 0;

    for (const shelf::Step& step : one.steps)
        if (const auto* wrote = std::get_if<shelf::Wrote>(&step)) {
            if (wrote->fresh) ++fresh;
            else ++refilled;

            if (!shelf::episodic(one)) made += filled(said.get("plan", "nfo", wrote->fresh ? "fresh" : "filled"), {spelled(wrote->at.filename())});
        }

    if (shelf::episodic(one) && fresh + refilled > 0)
        made += filled(said.get("plan", "nfo", "counted"), {std::to_string(fresh), std::to_string(refilled)});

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
    for (const talcite::ui::DiffRow& row : rowed(one, plan.cause))
        if (row.right.has_value() && !row.right->text.empty()) return row.right->text;

    return std::nullopt;
}

// The state of an item of an undo or redo: where it goes back, or why it does not.
std::string returned(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = review.plan();
    const shelf::Placement& one = plan.placements[item];

    if (one.standing == shelf::Standing::unknown) {
        const bool expired = std::find(one.doubts.begin(), one.doubts.end(), shelf::Doubt::expired) != one.doubts.end();

        return said.get("plan", expired ? "expired" : "vanished");
    }

    if (one.standing == shelf::Standing::clashing) return filled(said.get("plan", "row", "clash"), {spelled(one.to)});

    std::string made = gone_back(plan, one).value_or(said.get("plan", "row", "gone"));

    for (const shelf::Doubt doubt : one.doubts) made += said.get("plan", "doubt", doubt_key(doubt));

    return made;
}

}

// An identity in words: the title with the years, an album with its artist before the title.
std::string entitled(const shelf::Identity& one) {
    std::string made = one.by.empty() ? one.title : one.by + " — " + one.title;

    if (one.years.from) {
        made += " (" + std::to_string(*one.years.from);

        if (one.years.to && *one.years.to != *one.years.from) made += "–" + std::to_string(*one.years.to);

        made += ")";
    }

    return made;
}

// What the sources were asked: the title in the language's quotation marks, and the year after it.
std::string quoted(const shelf::Identity& one, const Lang& said) {
    if (!one.years.from) return filled(said.get("review", "quoted", "plain"), {one.title});

    return filled(said.get("review", "quoted", "dated"), {one.title, std::to_string(*one.years.from)});
}

// The heading of a section. Choosing: how many items it holds and how many are ticked; the tidy
// section, hidden, only how many it holds. Undoing and redoing speak as the history does.
std::string headed(const Review& review, Section one, bool shown) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = review.plan();
    const std::string many = std::to_string(review.items(one).size());

    if (review.choosing()) {
        if (one == Section::tidy && !shown) return filled(said.get("review", "hidden"), {many});

        return filled(said.get("review", "section", section_key(review, one)), {many, std::to_string(ticked_in(review, one))});
    }

    const char* own = branch(plan.cause);

    switch (one) {
        case Section::ready: return filled(said.get(own, "certain"), {many});
        case Section::clashing: return filled(said.get("plan", "clashing"), {many});
        case Section::unknown: return filled(said.get(own, "unknown"), {many});
        case Section::tidy: return filled(said.get(own, "tidy"), {many});
        default: return {};
    }
}

// What a section means, for the pane when the cursor stands in it without an item, and for the
// report under the heading.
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
        case Section::clashing: return said.get("plan", "about", "clashing");
        case Section::unknown: return said.get(own, "about", "unknown");
        case Section::tidy: return said.get(own, "about", "tidy");
        default: return {};
    }
}

// The row of a section's heading: its words from the name column across the rest of the row, so a
// long heading is not cut at the column, in the role of a heading.
talcite::ui::TableRow heading_row(const Review& review, Section one, bool shown) {
    return {talcite::ui::TableCell{}, talcite::ui::TableCell{headed(review, one, shown), "twa.plan.group", true}, talcite::ui::TableCell{}};
}

// The row of an item: its tick (none where nothing can be done with it), its name as it lies now,
// and what it is with how that stands in the tone of the state; when undoing, where it goes back.
talcite::ui::TableRow item_row(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = review.plan();
    const shelf::Placement& one = plan.placements[item];

    const bool boxed = review.choosing() || review.section(item) == Section::ready;
    const std::string box = boxed ? (review.ticked(item) ? "[x]" : "[ ]") : std::string{};

    const std::vector<talcite::ui::DiffRow> files = rowed(one, plan.cause);

    std::string name = spelled(one.from);

    if (one.twin) name = spelled(one.from.filename());
    else if (!files.empty() && files.front().left.has_value()) name = files.front().left->text;

    if (!review.choosing())
        return {talcite::ui::TableCell{box, "twa.table.mark"}, talcite::ui::TableCell{name, {}}, talcite::ui::TableCell{returned(review, item), {}}};

    std::string is;

    if (one.twin) {
        is = filled(said.get("review", "row", "twin"), {spelled(*one.twin)});
    } else if (const std::optional<Decision>& made = review.decision(item); made && made->stays) {
        is = said.get("review", "row", "stays");
    } else if (const std::optional<shelf::Identity> shown = review.proposal(item)) {
        is = entitled(*shown);
    } else {
        is = said.get("review", "row", "unknown");
    }

    const auto [state, tone] = state_of(review, item);

    return {talcite::ui::TableCell{box, "twa.table.mark"}, talcite::ui::TableCell{name, {}},
            talcite::ui::TableCell{state.empty() ? is : is + " · " + state, tone}};
}

// The first line of the pane: what the item is and how that is known, with the parts it carries
// (`parts_of`). A decision, an approval, a candidate of a source and a recognition from disk each
// say so in their own words. When undoing or redoing, where the item goes back, or why it does not.
std::string about_of(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = review.plan();
    const shelf::Placement& one = plan.placements[item];

    if (!review.choosing())
        return review.section(item) == Section::ready && gone_back(plan, one) ? filled(said.get(branch(plan.cause), "went"), {returned(review, item)})
                                                                               : returned(review, item);

    if (one.twin) return filled(said.get(plan.cause == shelf::Cause::drop ? "drop" : "plan", "twinned"), {spelled(*one.twin)});

    const std::string parts = parts_of(plan, one, said);

    if (const std::optional<Decision>& made = review.decision(item)) {
        if (made->stays) return said.get("review", "pane", "stays");

        if (made->follows) {
            const shelf::Candidate& by = *made->follows;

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

    if (const shelf::Candidate* by = followed_by(one); by != nullptr) {
        if (shelf::handmade(*by)) return filled(said.get("plan", "entered"), {entitled(*by)}) + parts;

        return filled(said.get("plan", "matched"), {entitled(*by), whence_of(*by, said)}) + parts;
    }

    if (!one.recognition) return said.get("review", "pane", "unknown");

    std::string made = filled(said.get("plan", "described"), {entitled(one.recognition->identity), grounds(*one.recognition, said)}) + parts;

    for (const shelf::Doubt doubt : one.doubts) made += said.get("plan", "doubt", doubt_key(doubt));

    return made;
}

// The second line of the pane: what the sources were asked and what they gave, that the asking is
// under way, or that it was aborted before this item.
std::string asked_of(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();

    if (!review.choosing()) return " ";

    const std::optional<shelf::Identity>& as = review.asked_as(item);

    switch (review.asking(item)) {
        case Asking::waiting: return as ? filled(said.get("review", "pane", "asking"), {quoted(*as, said)}) : said.get("review", "state", "asking");
        case Asking::aborted: return said.get("review", "pane", "aborted");
        case Asking::answered: {
            const std::size_t many = review.offered(item).size();

            if (!as) return " ";

            if (many == 0) return filled(said.get("review", "pane", "nothing"), {quoted(*as, said)});

            return filled(said.counted(many, "review", "pane", "asked"), {quoted(*as, said), std::to_string(many)});
        }
        case Asking::none: break;
    }

    return " ";
}

// The third line of the pane: what happens to the item when carried out: where it goes (the first
// file in full), another version beside the old file or in its place, a copy to the trash, the NFO,
// or that it stays where it is because it is not ticked; a clash names the place that is taken.
std::string fate_of(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = review.plan();
    const shelf::Placement& one = plan.placements[item];
    const bool ticked = review.ticked(item);
    const bool dropping = plan.cause == shelf::Cause::drop;

    if (!review.choosing()) return " ";

    if (one.standing == shelf::Standing::clashing) return filled(said.get("plan", "row", "clash"), {spelled(one.to)});

    if (review.section(item) == Section::tidy && !ticked)
        return one.print ? said.get("review", "pane", "revoking") : said.get("plan", "row", "stays");

    if (!ticked) return said.get("plan", "row", dropping ? "outside" : "stays");

    if (one.twin) return said.get("plan", "choice", "bin");

    std::string made;

    if (one.rival)
        made = one.rivalry == shelf::Rivalry::replace ? filled(said.get("plan", "rival", "replace"), {spelled(*one.rival)})
                                                      : filled(said.get("plan", "rival", "version"), {spelled(*one.rival), video_of(one)});

    made += destined(plan, one);

    if (const std::string separator = " · "; made.starts_with(separator)) made.erase(0, separator.size());

    return made.empty() ? said.get("plan", "row", "stays") : made;
}

// The last line of the pane: what Space would do with the item, or why it does nothing there.
std::string hint_of(const Review& review, std::size_t item) {
    const Lang& said = Lang::instance();

    if (!review.choosing() || review.ticked(item)) return " ";

    switch (review.refusal(item)) {
        case Refusal::nothing: return said.get("review", "pane", "refused", "nothing");
        case Refusal::taken: return said.get("review", "pane", "refused", "taken");
        case Refusal::version: return said.get("review", "pane", "refused", "version");
        case Refusal::busy: return said.get("review", "pane", "refused", "busy");
        case Refusal::none: break;
    }

    if (review.section(item) != Section::approve || review.plan().cause != shelf::Cause::tidy || review.plan().placements[item].twin)
        return " ";

    if (const std::optional<shelf::Identity> shown = review.proposal(item)) return filled(said.get("review", "pane", "space"), {entitled(*shown)});

    return " ";
}

// The report as text for a file: the sections in the order of the window, each with its meaning,
// and every item but the tidy ones with its row's words, where it goes and every step. Steps are
// signs, not words (+ folder, → move, × to the trash, ✎ NFO, ✓ approval), so that the report is the
// same in every language and can be searched.
std::string reported(const Review& review) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = review.plan();

    std::string made = filled(said.get("plan", "title"), {spelled(plan.library.root.filename())}) + "\n" +
                       talcite::fs::to_string(plan.library.root) + "\n";

    const auto stepped = [](const shelf::Step& one) -> std::string {
        if (const auto* step = std::get_if<shelf::Made>(&one)) return "+ " + spelled(step->at);
        if (const auto* step = std::get_if<shelf::Moved>(&one)) return spelled(step->from) + " → " + spelled(step->to);
        if (const auto* step = std::get_if<shelf::Brought>(&one)) return spelled(step->origin) + " → " + spelled(step->at);
        if (const auto* step = std::get_if<shelf::Trashed>(&one)) return "× " + spelled(step->from);
        if (const auto* step = std::get_if<shelf::Wrote>(&one)) return "✎ " + spelled(step->at);
        if (const auto* step = std::get_if<shelf::Approved>(&one)) return "✓ " + spelled(step->at);

        return {};
    };

    for (const Section section : sections) {
        const std::vector<std::size_t>& these = review.items(section);

        if (these.empty()) continue;

        made += "\n" + headed(review, section, true) + "\n" + meant(review, section) + "\n";

        if (section == Section::tidy) continue;

        for (const std::size_t item : these) {
            const shelf::Placement& one = plan.placements[item];
            const talcite::ui::TableRow row = item_row(review, item);

            made += "\n  " + row[0].text + (row[0].text.empty() ? "" : " ") + spelled(one.from);

            if (!one.to.empty() && one.to != one.from) made += " → " + spelled(one.to);

            made += "\n    " + row[2].text + "\n";

            for (const shelf::Step& step : one.steps)
                if (const std::string line = stepped(step); !line.empty()) made += "      " + line + "\n";
        }
    }

    if (!review.hitches().empty()) {
        made += "\n" + hitched(review.hitches(), said) + "\n";

        for (const shelf::Hitch& one : review.hitches()) made += "  " + one.source + ": " + one.said + "\n";
    }

    return made;
}

}
