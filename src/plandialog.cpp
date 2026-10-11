#include "twa/plandialog.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <version>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/diff.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/modals.hpp"
#include "talcite/promise.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/candidatesdialog.hpp"
#include "twa/lang.hpp"
#include "cells.hpp"

#include "den.hpp"
#include "drafts.hpp"
#include "dialogs.hpp"
#include "pictures.hpp"
#include "planrows.hpp"
#include "promises.hpp"
#include "serials.hpp"
#include "text.hpp"

// The plan dialog is a diff view: on the left what is there now, on the right what will be there
// after execution, like a change review on GitHub. An item is a hunk of the view (`DiffHunk`): the
// first row is the move of the item itself (a film folder or a video file), the next ones are the
// companion files, folded behind "+N" to expand. The items stand in sections: certain, to confirm,
// clashes, unknown; those already in order get only a heading with their count. Certain items
// start ticked, items to confirm do not, and clashes and unknown items have no box, since there is
// nothing to carry out. The line below the view says where the recognition of the item under the
// cursor came from.
//
// The dialog only chooses: `chosen()` returns a copy of the plan with only the ticked items, all
// as certain, because `carried` carries out only certain items, and `plan()` returns the whole
// plan with the user's choices, for the match cache. The caller carries it out. Enter on an item
// opens its candidates (`CandidatesDialog`) when the dialog was given a search; a choice computes
// the plan anew (`chosen`) and the view is rebuilt.
namespace twa::ui {

// The `Lang` branch of texts for the plan's cause: "plan", "undo", "redo" or "drop". Tidying speaks
// with its own texts ("plan"), and undo and redo with theirs where they say something different
// (the certain section, the right side, the button, the result); the rest is shared.
const char* branch(shelf::Cause cause) {
    switch (cause) {
        case shelf::Cause::undo: return "undo";
        case shelf::Cause::redo: return "redo";
        case shelf::Cause::drop: return "drop";
        default: return "plan";
    }
}

namespace {

// Marks a section heading, which is not an item of the plan.
constexpr std::size_t heading = SIZE_MAX;

// The fewest rows of the plan view, so that a short plan does not turn the dialog into a bar.
constexpr int plan_least = 8;

// A path as the system writes it: on Windows with backslashes, also when it came written with
// forward slashes (from a history entry file or from a portable name).
std::string spelled(const std::filesystem::path& one) {
    std::filesystem::path made = one;

    made.make_preferred();

    return talcite::fs::to_string(made);
}

// A diff row with both sides, their differences marked.
talcite::ui::DiffRow paired(const std::string& left, const std::string& right) {
    auto [one, two] = talcite::ui::diffed(left, right);

    return talcite::ui::DiffRow{std::move(one), std::move(two)};
}

// A path under the folder `was` moved under `now`; a path outside it stays unchanged.
std::filesystem::path moved_under(const std::filesystem::path& one, const std::filesystem::path& was,
                                  const std::filesystem::path& now) {
    const std::filesystem::path relative = one.lexically_relative(was);

    if (relative.empty() || relative == "." || *relative.begin() == "..") return one;

    return now / relative;
}

// A path written so that a folder ends with a separator: a file (NFO, poster) is told from a
// folder by the media type of its extension, which an item's folder does not have.
std::string named_as(const std::filesystem::path& one) {
    return shelf::media(one) == shelf::Media::other ? spelled(one / "") : spelled(one);
}

// The row of something that leaves the tree: into the trash.
talcite::ui::DiffRow gone(const std::filesystem::path& one) {
    return talcite::ui::DiffRow{talcite::ui::diffed(named_as(one), "").first, std::nullopt};
}

// The row of something that arrives: from the trash, from `incoming`, a new NFO.
talcite::ui::DiffRow arrived(const std::filesystem::path& one) {
    return talcite::ui::DiffRow{std::nullopt, talcite::ui::diffed("", named_as(one)).second};
}

// Whether a path lies beneath the folder the other path names.
bool beneath(const std::filesystem::path& one, const std::filesystem::path& folder) {
    const std::filesystem::path relative = one.lexically_relative(folder);

    return !relative.empty() && relative != "." && *relative.begin() != "..";
}


struct Section {
    shelf::Standing standing;
    const char* key;
    const char* role;
    bool tickable;
    bool rivals;
    bool twins = false;
};

// Items to confirm stand in two sections: those waiting for a candidate, and the films a drop
// found in the library in another version (`Placement::rival`), which wait for another answer.
// Items in order are only counted, except the films a drop found in the library byte for byte
// elsewhere (`Placement::twin`): those show where the copy lies, since nothing of them comes in.
// Tidying shows such copies among the items to confirm: ticked, a copy goes to the trash.
constexpr std::array<Section, 7> sections{{
    {shelf::Standing::certain, "certain", "", true, false},
    {shelf::Standing::doubtful, "doubtful", "twa.plan.doubtful", true, false},
    {shelf::Standing::doubtful, "rival", "twa.plan.doubtful", true, true},
    {shelf::Standing::doubtful, "twin", "twa.plan.doubtful", true, false, true},
    {shelf::Standing::clashing, "clashing", "twa.plan.clash", false, false},
    {shelf::Standing::unknown, "unknown", "twa.plan.unknown", false, false},
    {shelf::Standing::tidy, "twin", "twa.plan.unknown", false, false, true},
}};

// Whether the item belongs to the section.
bool sectioned(const shelf::Placement& one, const Section& section) {
    return one.standing == section.standing && one.rival.has_value() == section.rivals && one.twin.has_value() == section.twins;
}

// The section heading with its count of items, the same for the dialog and the report. A drop,
// and the certain and unknown sections, speak with the cause's branch; the sections to confirm and
// the clashes with the plan's shared texts.
std::string headed(const shelf::Plan& plan, const Section& section, std::size_t many) {
    // Another version found while tidying: the plan's own heading, since the drop speaks of its own.
    if (section.rivals && plan.cause != shelf::Cause::drop)
        return filled(Lang::instance().get("plan", "rival", "heading"), {std::to_string(many)});

    const bool own = plan.cause == shelf::Cause::drop || section.standing == shelf::Standing::certain ||
                     section.standing == shelf::Standing::unknown || section.rivals;

    return filled(Lang::instance().get(own ? branch(plan.cause) : "plan", section.key), {std::to_string(many)});
}

// The `Lang` key for a certainty.
const char* certainty_key(shelf::Certainty one) {
    switch (one) {
        case shelf::Certainty::high: return "high";
        case shelf::Certainty::fair: return "fair";
        case shelf::Certainty::low: return "low";
    }

    return "low";
}

// The `Lang` key for a doubt.
const char* doubt_key(shelf::Doubt one) {
    switch (one) {
        case shelf::Doubt::parts_many: return "many";
        case shelf::Doubt::parts_mixed: return "mixed";
        case shelf::Doubt::tags_mixed: return "discord";
        case shelf::Doubt::tags_unlike: return "unlike";
        case shelf::Doubt::altered: return "altered";
    }

    return "many";
}

// The `Lang` key for a piece of evidence.
const char* evidence_key(shelf::Evidence one) {
    switch (one) {
        case shelf::Evidence::name: return "name";
        case shelf::Evidence::folder: return "folder";
        case shelf::Evidence::nfo: return "nfo";
        case shelf::Evidence::ids: return "ids";
        case shelf::Evidence::tags: return "tags";
    }

    return "name";
}

// A candidate in the origin line: the title, and in parentheses the original title when it differs,
// and the year: "The Lives of Others (Das Leben der Anderen, 2006)"; an album has the artist before
// the title: "Pink Floyd — The Wall (1979)". An empty original adds nothing to the parentheses, so
// it needs no separate filtering.
std::string named(const shelf::Candidate& one) {
    std::string inside;

    if (const std::string* original = one.card.description.get<std::string>(shelf::Trait::original);
        original != nullptr && *original != one.card.identity.title)
        inside = *original;

    if (one.card.identity.years.from.has_value()) {
        if (!inside.empty()) inside += ", ";

        inside += std::to_string(*one.card.identity.years.from);
    }

    const std::string title =
        one.card.identity.by.empty() ? one.card.identity.title : one.card.identity.by + " — " + one.card.identity.title;

    return inside.empty() ? title : title + " (" + inside + ")";
}

// The sources of an item's candidates by their names from `Lang`, each once, in order of first
// appearance.
std::string sourced(const std::vector<shelf::Ranked>& all, const Lang& said) {
    std::vector<std::string> seen;
    std::string made;

    for (const shelf::Ranked& one : all) {
        if (std::find(seen.begin(), seen.end(), one.candidate.source) != seen.end()) continue;

        seen.push_back(one.candidate.source);

        if (!made.empty()) made += ", ";

        made += said.get("sources", one.candidate.source);
    }

    return made;
}

// Where a candidate comes from: the leading source and those merged into it, by their names from
// `Lang`, each once.
std::string whence_of(const shelf::Candidate& one, const Lang& said) {
    std::vector<std::string> seen{one.source};

    for (const std::string& key : one.also)
        if (const std::string source = key.substr(0, key.find(':')); std::find(seen.begin(), seen.end(), source) == seen.end())
            seen.push_back(source);

    std::string made;

    for (const std::string& source : seen) made += (made.empty() ? "" : ", ") + said.get("sources", source);

    return made;
}

// The line below the view for the item under the cursor: what it is and how that is known, where
// it cannot be moved, or that it is not known what it is. An item following a candidate from a
// source says which one, from where, and whether the program chose it (with the match score) or
// the user did; an item with candidates none of which decides says so after the recognition from
// disk.
std::string described(const shelf::Placement& one, const shelf::Plan& plan, const Lang& said) {
    const shelf::Cause cause = plan.cause;

    // A film the library already holds byte for byte: where.
    if (one.twin) return filled(said.get(cause == shelf::Cause::drop ? "drop" : "plan", "twinned"), {spelled(*one.twin)});

    // A clash is always at the item's destination: the plan gathers clashes by `to`. A series has
    // episode clashes, told below as a count.
    if (one.standing == shelf::Standing::clashing && !shelf::episodic(one))
        return filled(said.get("plan", "clash"), {spelled(one.to)});

    // Undo and redo recognize nothing: they say where a thing goes back to, or that it is gone,
    // and that a file changed since the entry when it did.
    if (cause != shelf::Cause::tidy && cause != shelf::Cause::drop) {
        if (one.standing == shelf::Standing::unknown) return said.get("plan", "vanished");

        std::string made = filled(said.get(branch(cause), "went"), {spelled(one.to)});

        for (const shelf::Doubt doubt : one.doubts) made += said.get("plan", "doubt", doubt_key(doubt));

        return made;
    }

    if (one.chosen.has_value() && *one.chosen < one.candidates.size()) {
        const shelf::Ranked& picked = one.candidates[*one.chosen];
        const std::string whence = whence_of(picked.candidate, said);

        if (one.confirmed) return filled(said.get("plan", "picked"), {named(picked.candidate), whence});

        return filled(said.get("plan", "matched"),
                      {named(picked.candidate), whence, std::to_string(std::lround(picked.score * 100.0))});
    }

    if (!one.recognition.has_value()) return said.get("plan", "stranger");

    const shelf::Recognition& known = *one.recognition;

    // An album also gives its artist, "Pink Floyd — The Wall (1979)", because the title alone does
    // not tell albums apart.
    std::string title = known.identity.by.empty() ? known.identity.title : known.identity.by + " — " + known.identity.title;

    if (known.identity.years.from.has_value()) title += " (" + std::to_string(*known.identity.years.from) + ")";

    std::string whence;

    for (const shelf::Evidence evidence : known.evidence) {
        if (!whence.empty()) whence += ", ";

        whence += said.get("plan", "evidence", evidence_key(evidence));
    }

    // A sentence for people: first how it is known, then how certainly ("recognized from the file
    // name, certainty medium"), not the program's words.
    std::string made = filled(said.get("plan", "described"),
                              {title, whence, said.get("plan", "certainty", certainty_key(known.certainty))});

    // An album: how many tracks it carries.
    if (!one.parts.empty() && !shelf::episodic(one)) made += filled(said.counted(one.parts.size(), "plan", "tracks"), {std::to_string(one.parts.size())});

    // A series: how many episodes it carries, and how many of them stay because their place is taken.
    if (shelf::episodic(one)) {
        made += filled(said.counted(one.parts.size(), "plan", "episodes"), {std::to_string(one.parts.size())});

        const auto collided = std::count_if(plan.clashes.begin(), plan.clashes.end(), [&one](const shelf::Clash& clash) {
            return std::any_of(one.parts.begin(), one.parts.end(), [&clash](const shelf::Part& part) {
                return std::find(clash.from.begin(), clash.from.end(), part.from) != clash.from.end();
            });
        });

        if (collided > 0) made += filled(said.get("plan", "collided"), {std::to_string(collided)});
    }

    // Plex stumbling blocks: too many parts, or parts in different formats; for an album, tags that
    // disagree between tracks or differ from the folder name.
    for (const shelf::Doubt doubt : one.doubts) made += said.get("plan", "doubt", doubt_key(doubt));

    // A film known by a bare title waits for a confirmation because its name has no year.
    if (one.standing == shelf::Standing::doubtful && known.identity.kind == shelf::Kind::movie && !known.identity.years.from)
        made += said.get("plan", "doubt", "yearless");

    if (one.confirmed && !one.candidates.empty())
        return filled(said.get("plan", "rejected"), {made, sourced(one.candidates, said)});

    if (!one.candidates.empty()) {
        made = filled(said.get("plan", "undecided"),
                      {made, sourced(one.candidates, said), std::to_string(one.candidates.size())});

        // Why none decides: the best is too weak, or the first two are too close to choose between.
        const auto percent = [](const shelf::Ranked& each) { return std::to_string(std::lround(each.score * 100.0)); };
        const shelf::Ranked& best = one.candidates.front();

        if (!shelf::assured(best) || one.candidates.size() < 2) made += filled(said.get("plan", "feeble"), {percent(best)});
        else made += filled(said.get("plan", "close"), {percent(best), percent(one.candidates[1])});
    }

    return made;
}

// Why an item to confirm waits, in a few words for its own row: no candidate, the best too weak,
// the first two too close, or all of them turned down by hand. A doubt about the files (Plex parts,
// album tags) speaks for an item that is known well and has nothing to choose. Nothing for an item
// that follows a candidate: its row shows where it goes, and the line below the view tells the
// rest, and nothing for a copy or another version of a film, which their sections explain. That
// Enter opens the candidates the section heading says once for all its items (`drawn`).
std::optional<std::string> reasoned(const shelf::Placement& one, const Lang& said) {
    if (one.standing != shelf::Standing::doubtful || one.twin || one.rival) return std::nullopt;

    if (one.chosen.has_value() && *one.chosen < one.candidates.size()) return std::nullopt;

    const auto percent = [](const shelf::Ranked& each) { return std::to_string(std::lround(each.score * 100.0)); };
    const bool known = one.recognition.has_value() && one.recognition->certainty == shelf::Certainty::high;

    std::string made;

    if (one.confirmed && !one.candidates.empty()) {
        made = said.get("plan", "reason", "rejected");
    } else if (one.candidates.empty() && known && !one.doubts.empty()) {
        // The doubt sentences start with their separator, made to follow another sentence.
        made = said.get("plan", "doubt", doubt_key(one.doubts.front()));

        if (const std::string separator = " · "; made.starts_with(separator)) made.erase(0, separator.size());
    } else if (one.candidates.empty()) {
        made = said.get("plan", "reason", "none");
    } else if (!shelf::assured(one.candidates.front()) || one.candidates.size() < 2) {
        made = filled(said.get("plan", "reason", "feeble"), {percent(one.candidates.front())});
    } else {
        made = filled(said.get("plan", "reason", "close"), {percent(one.candidates.front()), percent(one.candidates[1])});
    }

    return made;
}

// The problems with the sources, one sentence each, in the order they came.
std::string hitched(const std::vector<shelf::Hitch>& all, const Lang& said) {
    std::string made;

    for (const shelf::Hitch& one : all) {
        if (!made.empty()) made += '\n';

        // A TLS handshake with a known reason: the source, a sentence about the server, and what
        // became of the plan.
        if (one.secure != talcite::net::TlsTrouble::Why::other) {
            made += filled(said.get("plan", "hitch", "secured"), {one.source, handshaken(one.secure, one.host, said)});

            continue;
        }

        // A server that answered, but not with the data: its HTTP status says why (403 a refusal,
        // 429 too many questions), so the sentence carries it.
        if (one.why == shelf::SourceTrouble::Why::broken && one.status) {
            made += filled(said.get("plan", "hitch", "answered"), {one.source, std::to_string(*one.status)});

            continue;
        }

        const char* key = one.why == shelf::SourceTrouble::Why::keyless   ? "keyless"
                          : one.why == shelf::SourceTrouble::Why::refused ? "refused"
                                                                           : "broken";

        made += filled(said.get("plan", "hitch", key), {one.source});
    }

    return made;
}

}

// The rows of a drop: an item is its brought files, each as a row "from -> to". The left side gives
// the path from the folder the thing lay in (Heat.1995/heat.mkv), and when we do not know the
// item's origin (as in history), the name alone. A folder brought as a whole stands as the first
// row "folder -> folder"; subfolders follow from the files. A poster from `incoming` and a new NFO
// arrive.
std::vector<talcite::ui::DiffRow> brought_rows(const shelf::Placement& one) {
    const std::filesystem::path base = one.from.parent_path();

    const auto side = [&base](const std::filesystem::path& origin) {
        return base.empty() ? spelled(origin.filename()) : spelled(origin.lexically_relative(base));
    };

    // A folder is recognized by the steps, not by the disk, since the dialog does not read the disk:
    // files beneath the item's origin.
    const bool folder = std::any_of(one.steps.begin(), one.steps.end(), [&one](const shelf::Step& step) {
        const auto* file = std::get_if<shelf::Brought>(&step);

        return file != nullptr && beneath(file->origin, one.from);
    });

    std::vector<talcite::ui::DiffRow> made;

    for (const shelf::Step& step : one.steps) {
        if (const auto* built = std::get_if<shelf::Made>(&step); built != nullptr && built->at == one.to) {
            // A loose film starts with its video: the layout's folder shows in its path on the right.
            // In history, where there is no origin, the folder stands as a row, because the files
            // give only their names.
            if (folder) made.push_back(paired(spelled(std::filesystem::path{talcite::fs::from_string(side(one.from))} / ""),
                                              spelled(one.to / "")));
            else if (one.from.empty()) made.push_back(arrived(one.to / ""));
        } else if (const auto* file = std::get_if<shelf::Brought>(&step)) {
            made.push_back(paired(side(file->origin), spelled(file->at)));
        } else if (const auto* thrown = std::get_if<shelf::Trashed>(&step)) {
            // A mailbox delivery: an old version or a removed file goes to the entry's trash.
            made.push_back(gone(thrown->from));
        } else if (const auto* moved = std::get_if<shelf::Moved>(&step)) {
            made.push_back(arrived(moved->to));
        } else if (const auto* wrote = std::get_if<shelf::Wrote>(&step); wrote != nullptr && wrote->fresh) {
            made.push_back(arrived(wrote->at));
        }
    }

    // What goes to the trash first (an old version a new one replaces) is carried out first, but
    // the item's own first row is what it brings: the rows of the trash stand after the rest.
    std::stable_partition(made.begin(), made.end(), [](const talcite::ui::DiffRow& row) { return row.right.has_value(); });

    return made;
}

// The diff rows of one plan item, built from its steps; used in the plan dialog and in the preview
// of the history dialog. The first row is the move of the item itself, the move that gives the
// item's "from" and "to"; then the companion files, in the order of the steps. When the item is a
// folder, the steps inside it refer to one of its two places, depending on whether they come before
// or after the folder's move: after it when tidying (plan.cpp, `boxed`), before it when undoing.
// The left side must show what is there now and the right side what will be there at the end, so
// paths are put back under the right folder name on each side. A folder that will vanish (an undone
// creation, a return to the trash) is a row with only the left side, and one taken out of the trash
// a row with only the right side. An item without a move (unknown) is a single row "stays".
std::vector<talcite::ui::DiffRow> rowed(const shelf::Placement& one, shelf::Cause cause) {
    // A film the library already holds: what was pointed at, beside the copy that stands there.
    if (one.twin)
        return {talcite::ui::DiffRow{talcite::ui::DiffSide{spelled(one.from.filename()), {}, std::nullopt},
                                     talcite::ui::DiffSide{spelled(*one.twin), {}, std::nullopt}}};

    if (cause == shelf::Cause::drop) return brought_rows(one);

    std::optional<std::size_t> main;

    for (std::size_t at = 0; at < one.steps.size() && !main; ++at)
        if (const auto* moved = std::get_if<shelf::Moved>(&one.steps[at]);
            moved != nullptr && moved->from == one.from && moved->to == one.to)
            main = at;

    // An item is a folder when tidying moves it under its folder name, or when its other steps lie
    // beneath it.
    bool folder = false;

    if (main) {
        folder = cause == shelf::Cause::tidy;

        for (const shelf::Step& step : one.steps)
            if (const auto* moved = std::get_if<shelf::Moved>(&step))
                folder = folder || beneath(moved->from, one.from) || beneath(moved->to, one.from) ||
                         beneath(moved->from, one.to) || beneath(moved->to, one.to);
    }

    std::vector<talcite::ui::DiffRow> made;

    if (main)
        made.push_back(folder ? paired(spelled(one.from / ""), spelled(one.to / ""))
                              : paired(spelled(one.from), spelled(one.to)));

    // A series whose folder already stands in its place starts with that folder; otherwise the first
    // row would be a pack or an episode travelling into it.
    if (!main && !one.parts.empty() && one.from == one.to) made.push_back(paired(spelled(one.from / ""), spelled(one.to / "")));

    for (std::size_t at = 0; at < one.steps.size(); ++at) {
        if (main && at == *main) continue;

        const auto* moved = std::get_if<shelf::Moved>(&one.steps[at]);

        if (moved != nullptr && shelf::inside_den(moved->to)) {
            made.push_back(gone(moved->from));
        } else if (moved != nullptr && shelf::inside_den(moved->from)) {
            made.push_back(arrived(moved->to));
        } else if (moved != nullptr) {
            std::filesystem::path from = moved->from;
            std::filesystem::path to = moved->to;

            if (main && folder && at > *main) from = moved_under(from, one.to, one.from);
            if (main && folder && at < *main) to = moved_under(to, one.from, one.to);

            made.push_back(paired(spelled(from), spelled(to)));
        } else if (const auto* trashed = std::get_if<shelf::Trashed>(&one.steps[at])) {
            made.push_back(gone(trashed->from));
        } else if (const auto* wrote = std::get_if<shelf::Wrote>(&one.steps[at]); wrote != nullptr && wrote->fresh) {
            // An NFO being filled in already stands in the rows (it travels with the video or lies in
            // the folder); a new one arrives.
            made.push_back(arrived(wrote->at));
        }
    }

    // An item whose only step is a new NFO gets a first row like any other: "stays".
    if (made.empty() || (!main && made.size() == 1 && !one.steps.empty() && std::holds_alternative<shelf::Wrote>(one.steps.back()) &&
                         one.steps.size() == 1))
        made.insert(made.begin(), paired(spelled(one.from), spelled(one.from)));

    return made;
}

struct PlanDialog::Held {
    shelf::Plan plan;
    std::optional<shelf::Search> search;
    talcite::Seam<talcite::ImageProvider> images;

    std::shared_ptr<std::vector<talcite::ui::DiffHunk>> hunks = std::make_shared<std::vector<talcite::ui::DiffHunk>>();

    // The plan item number of each hunk; `heading` for a section heading.
    std::vector<std::size_t> placed;

    std::shared_ptr<talcite::ui::DiffViewer> viewer;
    std::shared_ptr<talcite::ui::Span> status;
    std::shared_ptr<talcite::ui::Span> outcome;
    std::shared_ptr<talcite::ui::Button> carry;
    std::shared_ptr<talcite::ui::Tick> posters;

    std::optional<shelf::Plan> chosen;

    // A candidate choice computes the plan anew on the pool; until then the dialog takes no other.
    std::optional<talcite::Promise<void>> choosing;

    // The report being written on the pool; meanwhile a second press does nothing.
    std::optional<talcite::Promise<void>> reporting;

    // Fills the two lines below the view for the item under the cursor: the first says what the
    // item is and how that is known, the second what happens to it, its destination in full (the
    // view may have cut it) and its NFO. One long line would lose its end at eighty columns.
    void told() {
        const Lang& said = Lang::instance();

        const std::optional<std::size_t> at = viewer->which();

        // The cursor stands only on items (the view itself skips section headings), so nothing here
        // means only "there is nothing to show".
        if (!at.has_value()) {
            status->text(" ");
            outcome->text(" ");

            return;
        }

        const shelf::Placement& one = plan.placements[placed[*at]];

        status->text(described(one, plan, said));

        std::string made;

        // Another version of a film already in the library says what it does about the old file:
        // stands beside it under its own name, or takes its place.
        std::string video;

        for (const shelf::Step& step : one.steps) {
            if (const auto* file = std::get_if<shelf::Brought>(&step); file != nullptr && shelf::media(file->at) == shelf::Media::video)
                video = spelled(file->at.filename());

            if (const auto* moved = std::get_if<shelf::Moved>(&step); moved != nullptr && moved->from == one.from)
                video = spelled(moved->to.filename());
        }

        if (one.rival)
            made = one.rivalry == shelf::Rivalry::replace ? filled(said.get("plan", "rival", "replace"), {spelled(*one.rival)})
                                                          : filled(said.get("plan", "rival", "version"), {spelled(*one.rival), video});

        // A copy of another film goes nowhere: when tidying, a tick sends it to the trash; a drop
        // brings nothing of it.
        if (one.twin && plan.cause == shelf::Cause::tidy) made = said.get("plan", "binned");

        // The destination is that of the item's first move as the view shows it, in full: for a
        // loose film the file in its new folder, which is where the view cuts at eighty columns.
        if ((plan.cause == shelf::Cause::tidy || plan.cause == shelf::Cause::drop) &&
            one.standing != shelf::Standing::clashing && !one.rival && !one.twin)
            for (const talcite::ui::DiffRow& row : rowed(one, plan.cause))
                if (row.right.has_value() && !row.right->text.empty()) {
                    // A drop brings the thing from outside, so the same name on both sides is still
                    // a journey; when tidying it means the item stays.
                    if (plan.cause == shelf::Cause::drop || !row.left.has_value() || row.left->text != row.right->text)
                        made = filled(said.get("plan", "target"), {row.right->text});

                    break;
                }

        // An NFO from the source's description, new or filled in: the diff view does not say that by
        // itself. A series has as many as it has episodes, so it gives counts.
        if (plan.cause == shelf::Cause::tidy || plan.cause == shelf::Cause::drop) {
            std::size_t fresh = 0;
            std::size_t refilled = 0;

            for (const shelf::Step& step : one.steps)
                if (const auto* wrote = std::get_if<shelf::Wrote>(&step)) {
                    if (wrote->fresh) ++fresh;
                    else ++refilled;

                    if (!shelf::episodic(one))
                        made += filled(said.get("plan", "nfo", wrote->fresh ? "fresh" : "filled"), {spelled(wrote->at.filename())});
                }

            if (shelf::episodic(one) && fresh + refilled > 0)
                made += filled(said.get("plan", "nfo", "counted"), {std::to_string(fresh), std::to_string(refilled)});
        }

        // The NFO sentences start with their separator, made to follow the destination; without one
        // the line starts with them.
        if (const std::string separator = " · "; made.starts_with(separator)) made.erase(0, separator.size());

        outcome->text(made.empty() ? std::string{" "} : made);
    }

    // Shows the number of ticked items on the carry-out button and enables it only when there are any.
    void counted() {
        const std::size_t many = viewer->chosen().many();

        carry->text(filled(Lang::instance().get(branch(plan.cause), "carry", "text"), {std::to_string(many)}));
        carry->enabled(many > 0);
    }

    // The plan item under the cursor, if there is one.
    [[nodiscard]] std::optional<std::size_t> current() const {
        const std::optional<std::size_t> at = viewer->which();

        if (!at || *at >= placed.size() || placed[*at] == heading) return std::nullopt;

        return placed[*at];
    }

    // The view from the plan: sections, hunks and ticks. At opening the certain items are ticked;
    // after a candidate choice, the same items as before it (`ticked`, plan item numbers), and the
    // cursor stands on the item the choice was about.
    void drawn(const std::vector<std::size_t>& ticked, std::optional<std::size_t> cursor) {
        const Lang& said = Lang::instance();

        hunks->clear();
        placed.clear();

        std::vector<std::size_t> marks;
        std::optional<std::size_t> landing;

        for (const Section& section : sections) {
            std::vector<std::size_t> these;

            for (std::size_t at = 0; at < plan.placements.size(); ++at)
                if (sectioned(plan.placements[at], section)) these.push_back(at);

            if (these.empty()) continue;

            // A drop ticks everything except clashes and copies the library holds: unknown items and
            // items to confirm land too, as they are, because that is why the user dropped them.
            const bool dropping = plan.cause == shelf::Cause::drop;
            const bool tickable =
                section.tickable || (dropping && section.standing != shelf::Standing::clashing && !section.twins);

            // That Enter opens the candidates is said once, at the heading of the items to confirm,
            // when tidying with a search at hand; a drop says it in its own heading.
            std::string title = headed(plan, section, these.size());

            if (plan.cause == shelf::Cause::tidy && section.standing == shelf::Standing::doubtful && !section.twins && !section.rivals &&
                search.has_value())
                title += said.get("plan", "reason", "enter");

            hunks->push_back(talcite::ui::DiffHunk{std::move(title), {}, false, {}});
            placed.push_back(heading);

            for (const std::size_t at : these) {
                if (tickable && std::find(ticked.begin(), ticked.end(), at) != ticked.end())
                    marks.push_back(hunks->size());

                if (cursor == at) landing = hunks->size();

                std::vector<talcite::ui::DiffRow> rows = rowed(plan.placements[at], plan.cause);

                // When tidying, an item to confirm that follows no candidate does not show its
                // destination at first: that path comes from the name on disk and would look like a
                // decision. Its first row says why it waits; the moves stay one unfolding away,
                // because ticking it still carries them out. A drop lands such an item as it is, so
                // there the destination is the truth and stays in front.
                if (plan.cause == shelf::Cause::tidy)
                    if (const std::optional<std::string> why = reasoned(plan.placements[at], said)) {
                        const std::string origin = !rows.empty() && rows.front().left.has_value()
                                                       ? rows.front().left->text
                                                       : spelled(plan.placements[at].from);

                        rows.insert(rows.begin(), talcite::ui::DiffRow{talcite::ui::DiffSide{origin, {}, std::nullopt},
                                                                       talcite::ui::DiffSide{*why, {}, std::nullopt}});
                    }

                hunks->push_back(talcite::ui::DiffHunk{{}, std::move(rows), tickable, section.role});
                placed.push_back(at);
            }
        }

        const auto tidy = static_cast<std::size_t>(
            std::count_if(plan.placements.begin(), plan.placements.end(),
                          [](const shelf::Placement& one) { return one.standing == shelf::Standing::tidy && !one.twin; }));

        if (tidy > 0) {
            hunks->push_back(
                talcite::ui::DiffHunk{filled(said.get(branch(plan.cause), "tidy"), {std::to_string(tidy)}), {}, false, {}});
            placed.push_back(heading);
        }

        const std::shared_ptr<const std::vector<talcite::ui::DiffHunk>> all = hunks;

        viewer->source(
            [all](std::size_t from, std::size_t most) {
                std::vector<talcite::ui::DiffHunk> made;

                for (std::size_t one = from; one < all->size() && made.size() < most; ++one) made.push_back((*all)[one]);

                return std::optional{made};
            },
            all->size());

        viewer->chosen().clear();

        for (const std::size_t one : marks) viewer->chosen().add(one);

        if (landing) viewer->which(*landing);
    }

    // The question about another version of the film at `which`, and what follows the answer: the
    // plan computed anew on the pool for "beside" or "in its place", with the item ticked; "skip"
    // only unticks the item, so nothing happens to it. Esc changes nothing.
    void rivalry(std::size_t which, talcite::ui::Modals& modals) {
        const Lang& said = Lang::instance();
        const shelf::Placement& one = plan.placements[which];

        std::string brought;

        // The file that comes: brought in from outside, or, when tidying, the film's own video.
        for (const shelf::Step& step : one.steps) {
            if (const auto* file = std::get_if<shelf::Brought>(&step); file != nullptr && shelf::media(file->at) == shelf::Media::video)
                brought = spelled(file->origin.filename());

            if (const auto* moved = std::get_if<shelf::Moved>(&step); moved != nullptr && moved->from == one.from)
                brought = spelled(moved->from.filename());
        }

        const auto asked = std::make_shared<Question>(said.get("plan", "rival", "title"),
                                                      filled(said.get("plan", "rival", "asked"), {spelled(*one.rival), brought}),
                                                      false, std::vector<const char*>{"version", "replace", "skip"});
        const std::weak_ptr<Question> weak = asked;

        (void)asked->on<talcite::ui::CloseEvent>([this, weak, which](talcite::ui::CloseEvent&) {
            const auto answered = weak.lock();

            if (!answered || !answered->changed() || choosing) return false;

            std::vector<std::size_t> ticked = marked();

            std::erase(ticked, which);

            if (answered->value() == "skip") {
                drawn(ticked, which);
                counted();
                told();

                return false;
            }

            ticked.push_back(which);

            const shelf::Rivalry how = answered->value() == "replace" ? shelf::Rivalry::replace : shelf::Rivalry::version;

            choosing.emplace(shelf::rivaled(plan, which, how)
                                 .here()
                                 .then([this, ticked, which](shelf::Plan made) {
                                     plan = std::move(made);
                                     drawn(ticked, which);
                                     counted();
                                     told();
                                     choosing.reset();
                                 })
                                 .fail([this](const std::exception& why) {
                                     if (cancelled(why)) return;

                                     status->text(why.what());
                                     choosing.reset();
                                 }));

            choosing->start();

            return false;
        });

        modals.open(asked);
    }

    // The items ticked now, as plan item numbers.
    [[nodiscard]] std::vector<std::size_t> marked() const {
        std::vector<std::size_t> made;

        for (const std::size_t hunk : viewer->chosen().all())
            if (hunk < placed.size() && placed[hunk] != heading) made.push_back(placed[hunk]);

        return made;
    }
};

namespace {

// What to search for an item: its recognition, or without one the name on disk without extension.
shelf::Identity wanted_for(const shelf::Placement& one) {
    if (one.recognition) return one.recognition->identity;

    shelf::Identity made;

    made.title = talcite::fs::to_string(one.from.stem());

    return made;
}

// The moment in a report's name: 20261009-153000. `std::format` is C++20; Apple's libc++ provides
// it only from macOS 13.3 (twa targets 11) and otherwise does not define __cpp_lib_format, so there
// we build it by hand.
std::string compacted(std::chrono::sys_seconds when) {
#if defined(__cpp_lib_format)
    return std::format("{:%Y%m%d-%H%M%S}", when);
#else
    const std::chrono::sys_days day = std::chrono::floor<std::chrono::days>(when);
    const std::chrono::year_month_day date{day};
    const std::chrono::hh_mm_ss<std::chrono::seconds> time{when - day};

    return std::to_string(static_cast<int>(date.year())) + padded(static_cast<int>(static_cast<unsigned>(date.month()))) +
           padded(static_cast<int>(static_cast<unsigned>(date.day()))) + "-" + padded(static_cast<int>(time.hours().count())) +
           padded(static_cast<int>(time.minutes().count())) + padded(static_cast<int>(time.seconds().count()));
#endif
}

}

// The plan report as text for a file: with a thousand items the plan dialog is not enough to review
// calmly what will happen. The report says the same as the dialog, in the same order of sections
// and with the same sentences from `Lang`, but all at once: the item, from and to, the sentence
// about the recognition, and every step. Steps are signs, not words (+ folder, → move, × to the
// trash, ✎ NFO), so that the report is the same in every language and can be searched. Items in
// order are only counted, as in the dialog.
std::string reported(const shelf::Plan& plan) {
    const Lang& said = Lang::instance();

    std::string made = filled(said.get("plan", "title"), {spelled(plan.library.root.filename())}) + "\n" +
                       talcite::fs::to_string(plan.library.root) + "\n";

    const auto stepped = [](const shelf::Step& one) -> std::string {
        if (const auto* step = std::get_if<shelf::Made>(&one)) return "+ " + spelled(step->at);
        if (const auto* step = std::get_if<shelf::Moved>(&one)) return spelled(step->from) + " → " + spelled(step->to);
        if (const auto* step = std::get_if<shelf::Brought>(&one)) return spelled(step->origin) + " → " + spelled(step->at);
        if (const auto* step = std::get_if<shelf::Trashed>(&one)) return "× " + spelled(step->from);
        if (const auto* step = std::get_if<shelf::Wrote>(&one)) return "✎ " + spelled(step->at);

        return {};
    };

    for (const Section& section : sections) {
        std::vector<const shelf::Placement*> these;

        for (const shelf::Placement& one : plan.placements)
            if (sectioned(one, section)) these.push_back(&one);

        if (these.empty()) continue;

        made += "\n" + headed(plan, section, these.size()) + "\n";

        for (const shelf::Placement* one : these) {
            made += "\n  " + spelled(one->from);

            if (!one->to.empty() && one->to != one->from) made += " → " + spelled(one->to);

            made += "\n    " + described(*one, plan, said) + "\n";

            for (const shelf::Step& step : one->steps)
                if (const std::string line = stepped(step); !line.empty()) made += "      " + line + "\n";
        }
    }

    const auto tidy = std::count_if(plan.placements.begin(), plan.placements.end(),
                                    [](const shelf::Placement& one) { return one.standing == shelf::Standing::tidy && !one.twin; });

    if (tidy > 0) made += "\n" + filled(said.get(branch(plan.cause), "tidy"), {std::to_string(tidy)}) + "\n";

    // The sources' problems, as the dialog says them, and each with the source's own words, which
    // the dialog leaves out: the report is where the reason can be looked up.
    if (!plan.hitches.empty()) {
        made += "\n" + hitched(plan.hitches, said) + "\n";

        for (const shelf::Hitch& one : plan.hitches) made += "  " + one.source + ": " + one.said + "\n";
    }

    return made;
}

// Builds the dialog: the diff view with the certain items ticked (every item for a drop), the
// sources' problems above it, the status line and the poster box below, and the carry-out, Report
// and Cancel buttons.
PlanDialog::PlanDialog(shelf::Plan plan, std::optional<shelf::Search> search,
                       talcite::Seam<talcite::ImageProvider> images)
    : talcite::ui::Form(filled(Lang::instance().get("plan", "title"), {spelled(plan.library.root.filename())})),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.plan = std::move(plan);
    kept.search = std::move(search);
    kept.images = std::move(images);

    kept.viewer = std::make_shared<talcite::ui::DiffViewer>();
    kept.viewer->role("twa.plan");
    kept.viewer->titles(said.get("plan", "before"), said.get(branch(kept.plan.cause), "after"));

    std::vector<std::size_t> certain;

    for (std::size_t at = 0; at < kept.plan.placements.size(); ++at) {
        const shelf::Standing standing = kept.plan.placements[at].standing;

        if (standing == shelf::Standing::certain || kept.plan.cause == shelf::Cause::drop) certain.push_back(at);
    }

    kept.drawn(certain, std::nullopt);

    // Posters and album covers, on request, for the ticked items that follow a candidate with a
    // picture. The box stands when tidying or dropping with sources, when some candidate in the plan
    // has a picture, even one not chosen, because the user may still choose it with Enter.
    const bool postered =
        kept.search && !kept.search->sources.empty() &&
        (kept.plan.cause == shelf::Cause::tidy || kept.plan.cause == shelf::Cause::drop) &&
        std::any_of(kept.plan.placements.begin(), kept.plan.placements.end(), [&kept](const shelf::Placement& one) {
            return std::any_of(one.candidates.begin(), one.candidates.end(),
                               [&kept](const shelf::Ranked& each) { return shelf::picturable(*kept.search, each.candidate); });
        });

    const int below = postered ? 3 : 2;

    // The dialog is as tall as the plan, but not taller than the room (`spare` has taken the menu and
    // key bar rows from it): a row for the side titles and a row for each heading and folded hunk,
    // and as many rows as an expanded hunk has; expanding raises the dialog. The wish must give the
    // same answer when asked for the size and when painting (`Footed` in talcite), so it subtracts
    // only what stands below the view in the same column; otherwise every question would subtract
    // from a smaller room, and the excess would go into empty rows by the buttons.
    const Held* mine = &kept;

    const auto box = std::make_shared<talcite::ui::Box>([below, mine](talcite::ui::Size room) {
        int rows = 1;

        for (std::size_t at = 0; at < mine->hunks->size(); ++at) {
            const talcite::ui::DiffHunk& one = (*mine->hunks)[at];

            rows += one.rows.empty() || !mine->viewer->opened(at) ? 1 : static_cast<int>(one.rows.size());
        }

        const int most = std::max(room.high - below, 0);

        return talcite::ui::Size{room.wide, std::min(std::max(rows, plan_least), most)};
    });

    box->children().add(kept.viewer);

    kept.status = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.status->role("twa.hint");
    kept.outcome = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.outcome->role("twa.hint");

    // A problem with a source stands above the view, wrapped: the column gives the view what is left.
    if (!kept.plan.hitches.empty()) {
        const auto hitch = std::make_shared<talcite::ui::Span>(hitched(kept.plan.hitches, said));

        hitch->role("twa.hint");
        hitch->wrapped(true);

        body()->children().add(hitch);
    }

    body()->children().add(box);
    body()->children().add(kept.status);
    body()->children().add(kept.outcome);

    if (postered) {
        const char* words = kept.plan.library.realm == shelf::Realm::music ? "covers" : "posters";

        kept.posters = std::make_shared<talcite::ui::Tick>(said.get("plan", words, "text"));

        if (std::size_t at = 0; !said.get("plan", words, "key").empty())
            kept.posters->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("plan", words, "key"), at)});

        body()->children().add(kept.posters);
    }

    spare(*this);
    helpful(*this, "plan");

    kept.carry = buttons().add(std::string{});

    const auto report = buttons().add(said.get("plan", "report", "text"));
    const auto cancel = buttons().add(said.get("dialog", "cancel", "text"));

    for (const auto& [button, part, key] :
         {std::tuple{kept.carry, branch(kept.plan.cause), "carry"}, std::tuple{report, "plan", "report"},
          std::tuple{cancel, "dialog", "cancel"}}) {
        std::size_t at = 0;

        const std::string& letter = said.get(part, key, "key");

        if (!letter.empty()) button->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});
    }

    kept.carry->primary(true);

    // The report goes to .twa/reports in the library root, under the date and time, next to the
    // history twa keeps there anyway, without asking for a place. It is written on the pool; the
    // status line says where it lies. The promise is released in the last link, as with a candidate
    // choice, not in `finally`, because that link itself belongs to the promise being released.
    (void)report->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        Held& mine = *kept_;

        if (mine.reporting) return true;

        const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
        const std::string stamp = compacted(cells::localized(now));
        const std::filesystem::path folder = mine.plan.library.root / ".twa" / "reports";
        const std::filesystem::path where = folder / talcite::fs::from_string("plan-" + stamp + ".txt");
        const std::string text = reported(mine.plan);
        const std::weak_ptr<PlanDialog> weak = std::static_pointer_cast<PlanDialog>(shared_from_this());

        mine.reporting.emplace(talcite::fs::make_folder(folder)
                                   .then([where, text] { return talcite::fs::write(where, talcite::bytes(text)); })
                                   .here()
                                   .then([weak, where] {
                                       const auto one = weak.lock();

                                       if (!one) return;

                                       one->kept_->status->text(
                                           filled(Lang::instance().get("plan", "report", "saved"), {spelled(where)}));
                                       one->kept_->reporting.reset();
                                   })
                                   .fail([weak](const std::exception& why) {
                                       const auto one = weak.lock();

                                       if (!one || cancelled(why)) return;

                                       one->kept_->status->text(
                                           filled(Lang::instance().get("plan", "report", "failed"), {why.what()}));
                                       one->kept_->reporting.reset();
                                   }));

        mine.reporting->start();

        return true;
    });

    kept.counted();
    kept.told();

    (void)kept.viewer->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        kept_->counted();

        return true;
    });

    (void)kept.viewer->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->told();

        return true;
    });

    // Enter: the candidates of the item under the cursor, when tidying or dropping and when the
    // dialog was given a search; for another version of a film, the question about it. A choice computes the plan anew on the pool; then the view is
    // rebuilt with the same ticks, and the item whose candidate the user picked joins the ticked.
    (void)kept.viewer->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        Held& mine = *kept_;

        if (what.key().code() != talcite::ui::Code::enter) return false;

        if ((mine.plan.cause != shelf::Cause::tidy && mine.plan.cause != shelf::Cause::drop) || mine.choosing) return true;

        const std::optional<std::size_t> at = mine.current();
        talcite::ui::Modals* modals = layered(*this);

        if (!at || modals == nullptr) return true;

        const std::size_t which = *at;
        const shelf::Placement& one = mine.plan.placements[which];

        // A copy of another film has nothing to choose: its tick decides.
        if (one.twin) return true;

        // Another version of a film already in the library asks a question of its own instead of
        // the candidates: beside the old file, in its place, or not at all. It needs no search.
        if (one.rival) {
            mine.rivalry(which, *modals);

            return true;
        }

        if (!mine.search) return true;

        const auto dialog = std::make_shared<CandidatesDialog>(wanted_for(one), one.candidates, *mine.search, mine.images, true);
        const std::weak_ptr<CandidatesDialog> held = dialog;

        (void)dialog->on<talcite::ui::CloseEvent>([this, held, which](talcite::ui::CloseEvent&) {
            const auto answered = held.lock();

            if (!answered) return false;

            const std::optional<CandidatesDialog::Answer> answer = answered->answer();

            if (!answer) return false;

            Held& self = *kept_;

            std::vector<std::size_t> ticked = self.marked();

            if (answer->kind == CandidatesDialog::Answer::Kind::picked) ticked.push_back(which);

            shelf::Plan given = self.plan;

            given.placements[which].candidates = answer->candidates;

            const std::optional<std::size_t> candidate =
                answer->kind == CandidatesDialog::Answer::Kind::picked ? std::optional{answer->chosen} : std::nullopt;

            // A series following the chosen candidate also takes the years and episode titles from
            // the source.
            const std::optional<shelf::Search> search = self.search;

            self.choosing.emplace(shelf::chosen(std::move(given), which, candidate)
                                      .then([search](shelf::Plan made) {
                                          return shelf::aired(std::move(made), *search, codecs::json());
                                      })
                                      .here()
                                      .then([this, ticked, which](shelf::Plan made) {
                                          Held& mine = *kept_;

                                          mine.plan = std::move(made);
                                          mine.drawn(ticked, which);
                                          mine.counted();
                                          mine.told();
                                          mine.choosing.reset();
                                      })
                                      .fail([this](const std::exception& why) {
                                          if (cancelled(why)) return;

                                          kept_->status->text(why.what());
                                          kept_->choosing.reset();
                                      }));

            self.choosing->start();

            return false;
        });

        modals->open(dialog);

        return true;
    });

    (void)kept.carry->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();
        Held& mine = *kept_;

        shelf::Plan made = mine.plan;

        made.placements.clear();
        made.clashes.clear();

        for (const std::size_t hunk : mine.viewer->chosen().all()) {
            shelf::Placement one = mine.plan.placements[mine.placed[hunk]];

            one.standing = shelf::Standing::certain;
            one.pictured = mine.posters && mine.posters->ticked() && mine.search && one.chosen && *one.chosen < one.candidates.size() &&
                           shelf::picturable(*mine.search, one.candidates[*one.chosen].candidate);

            made.placements.push_back(std::move(one));
        }

        mine.chosen = std::move(made);

        close();

        return true;
    });

    (void)cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    });

    (void)on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        const auto held = shared_from_this();

        close();

        return true;
    });
}

PlanDialog::~PlanDialog() = default;

// The plan to carry out: only the ticked items, all as certain; nothing when the dialog was
// cancelled.
std::optional<shelf::Plan> PlanDialog::chosen() const { return kept_->chosen; }

// The whole plan with the user's candidate choices, for the match cache.
const shelf::Plan& PlanDialog::plan() const { return kept_->plan; }

}
