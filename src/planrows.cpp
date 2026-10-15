#include "planrows.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/convention.hpp"
#include "twa/match.hpp"
#include "twa/plandialog.hpp"

#include "den.hpp"
#include "dialogs.hpp"
#include "recorded.hpp"
#include "serials.hpp"

// The words of the plan window: the row of every kind of line, the first and the last line of the
// pane under the list, the rows of an item's files (shared with the history window), and the plan
// report. Pure functions of the plan, the person's decisions and the shape of the list; a row is
// made only when the table fetches it.
namespace twa::ui {

// The `Lang` branch of texts for the plan's cause: "plan", "undo", "redo" or "drop". Tidying speaks
// with its own texts ("plan"), and undo and redo with theirs where they say something different
// (the ready group, the right side, the button, the result); the rest is shared.
const char* branch(shelf::Cause cause) {
    switch (cause) {
        case shelf::Cause::undo: return "undo";
        case shelf::Cause::redo: return "redo";
        case shelf::Cause::drop: return "drop";
        default: return "plan";
    }
}

namespace {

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

// The heading of a group with its count. The decisions count what still waits out of all of them;
// the ready, unknown and in-order groups speak with the cause's branch (undo says "To undo"), the
// clashes with the drop's own words when dropping.
std::string headed(const shelf::Plan& plan, Group group, std::size_t many, std::size_t waiting) {
    const Lang& said = Lang::instance();
    const char* own = branch(plan.cause);

    switch (group) {
        case Group::decide: return filled(said.get("plan", "decide"), {std::to_string(waiting), std::to_string(many)});
        case Group::ready: return filled(said.get(own, "certain"), {std::to_string(many)});
        case Group::clashing:
            return filled(said.get(plan.cause == shelf::Cause::drop ? "drop" : "plan", "clashing"), {std::to_string(many)});
        case Group::unknown: return filled(said.get(own, "unknown"), {std::to_string(many)});
        case Group::present: return filled(said.get("drop", "twin"), {std::to_string(many)});
        case Group::tidy: return filled(said.get(own, "tidy"), {std::to_string(many)});
    }

    return {};
}

// What a group means, one sentence for the pane when the cursor stands on its heading, and in the
// report under the heading. Undo and redo speak of their own ready, unknown and in-order groups;
// a drop of its own clashes and of the copies the library has.
std::string meant(const shelf::Plan& plan, Group group) {
    const Lang& said = Lang::instance();
    const char* own = branch(plan.cause);

    switch (group) {
        case Group::decide: return said.get("plan", "about", "decide");
        case Group::ready: return said.get(own, "about", "ready");
        case Group::clashing: return said.get(plan.cause == shelf::Cause::drop ? "drop" : "plan", "about", "clashing");
        case Group::unknown: return said.get(own, "about", "unknown");
        case Group::present: return said.get("drop", "about", "present");
        case Group::tidy: return said.get(own, "about", "tidy");
    }

    return {};
}

}

// The `Lang` key for a doubt.
const char* doubt_key(shelf::Doubt one) {
    switch (one) {
        case shelf::Doubt::parts_many: return "many";
        case shelf::Doubt::parts_mixed: return "mixed";
        case shelf::Doubt::tags_mixed: return "discord";
        case shelf::Doubt::tags_unlike: return "unlike";
        case shelf::Doubt::altered: return "altered";
        case shelf::Doubt::expired: return "expired";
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

// A candidate in the details: the title, and in parentheses the original title when it differs,
// and the year: "The Lives of Others (Das Leben der Anderen, 2006)"; an album has the artist before
// the title: "Pink Floyd — The Wall (1979)". An empty original adds nothing to the parentheses, so
// it needs no separate filtering.
std::string entitled(const shelf::Candidate& one) {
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

namespace {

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

namespace {

// The candidates that fit the item about equally, told apart in a few words: by their years when
// each has its own, otherwise by their names in full. Those are the ones too close to the best for
// it to decide (`contested`); a weaker one is not among them.
std::string told_apart(const std::vector<shelf::Ranked>& all) {
    std::vector<const shelf::Candidate*> rivals;

    for (std::size_t at = 0; at < shelf::contested(all); ++at) rivals.push_back(&all[at].candidate);

    std::set<int> years;

    for (const shelf::Candidate* one : rivals)
        if (one->card.identity.years.from) years.insert(*one->card.identity.years.from);

    const bool yearly_apart = years.size() == rivals.size();

    std::string made;

    for (const shelf::Candidate* one : rivals) {
        if (!made.empty()) made += ", ";

        made += yearly_apart ? std::to_string(*one->card.identity.years.from) : entitled(*one);
    }

    return made;
}

// The first line of the details for an item: what it is and how that is known, where it cannot be
// moved, or that it is not known what it is. An item following a candidate from a source says which
// one, from where, and whether the person chose it; an item with candidates none of which decides
// says so after the recognition from disk. How sure all that is the badge in the list says.
std::string described(const shelf::Placement& one, const shelf::Plan& plan, const Lang& said) {
    const shelf::Cause cause = plan.cause;

    // A film the library already holds byte for byte: where.
    if (one.twin) return filled(said.get(cause == shelf::Cause::drop ? "drop" : "plan", "twinned"), {spelled(*one.twin)});

    // A clash is always at the item's destination: the plan gathers clashes by `to`. A series has
    // episode clashes, told below as a count.
    if (one.standing == shelf::Standing::clashing && !shelf::episodic(one))
        return filled(said.get("plan", "clash"), {spelled(one.to)});

    // Undo and redo recognize nothing: they say where a thing goes back to, or that it is gone (and
    // whether the trash period took it away), and that a file changed since the entry when it did.
    if (cause != shelf::Cause::tidy && cause != shelf::Cause::drop) {
        if (one.standing == shelf::Standing::unknown) {
            const bool expired = std::find(one.doubts.begin(), one.doubts.end(), shelf::Doubt::expired) != one.doubts.end();

            return said.get("plan", expired ? "expired" : "vanished");
        }

        std::string made = filled(said.get(branch(cause), "went"), {spelled(one.to)});

        for (const shelf::Doubt doubt : one.doubts) made += said.get("plan", "doubt", doubt_key(doubt));

        return made;
    }

    if (one.chosen.has_value() && *one.chosen < one.candidates.size()) {
        const shelf::Ranked& picked = one.candidates[*one.chosen];

        // What the person entered by hand comes from no source.
        if (shelf::handmade(picked.candidate)) return filled(said.get("plan", "entered"), {entitled(picked.candidate)});

        const std::string whence = whence_of(picked.candidate, said);

        return filled(said.get("plan", one.confirmed ? "picked" : "matched"), {entitled(picked.candidate), whence});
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

    // A sentence for people: what it is and how that is known ("recognized from the file name").
    std::string made = filled(said.get("plan", "described"), {title, whence});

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

    if (!one.candidates.empty())
        made = filled(said.get("plan", "undecided"),
                      {made, sourced(one.candidates, said), std::to_string(one.candidates.size())});

    return made;
}

// Why an item waits for a decision, in a few words for its own row: nothing found, nothing fits
// well, several fit (told apart by year), one fits well yet waits for a person's word, or every
// candidate turned down by hand. A doubt about the
// files (Plex parts, album tags) speaks for an item that is known well and has nothing to choose.
// Nothing for an item that follows a candidate: its row shows where it goes.
std::optional<std::string> reasoned(const shelf::Placement& one, const Lang& said) {
    if (one.standing != shelf::Standing::doubtful || one.twin || one.rival) return std::nullopt;

    if (one.chosen.has_value() && *one.chosen < one.candidates.size()) return std::nullopt;

    const bool known = one.recognition.has_value() && one.recognition->certainty == shelf::Certainty::high;

    if (one.confirmed && !one.candidates.empty()) return said.get("plan", "reason", "rejected");

    if (one.candidates.empty() && known && !one.doubts.empty()) {
        // The doubt sentences start with their separator, made to follow another sentence.
        std::string made = said.get("plan", "doubt", doubt_key(one.doubts.front()));

        if (const std::string separator = " · "; made.starts_with(separator)) made.erase(0, separator.size());

        return made;
    }

    if (one.candidates.empty()) return said.get("plan", "reason", "none");

    if (!shelf::assured(one.candidates.front())) return said.get("plan", "reason", "feeble");

    // One candidate fits well and still waits: its title alone, or a year in the name, needs a
    // person's word.
    return filled(said.get("plan", "reason", shelf::contested(one.candidates) > 1 ? "close" : "fits"), {told_apart(one.candidates)});
}

// The language of a subtitle file from the part of its name before the extension, as players read
// it: "Alien (1979).pl.srt" is Polish. Two or three letters count; anything else gives nothing.
std::string subtitled(const std::filesystem::path& one) {
    const std::string tag = talcite::fs::to_string(one.stem().extension());

    if (tag.size() < 3 || tag.size() > 4) return {};

    const std::string made = tag.substr(1);

    return std::all_of(made.begin(), made.end(), [](char each) { return (each >= 'a' && each <= 'z') || (each >= 'A' && each <= 'Z'); })
               ? made
               : std::string{};
}

}

// What an item carries besides itself, in words for its row: "+ subtitles pl, en, NFO, 2 files".
// The subtitles name their languages, a description file is an NFO, and the rest are counted. A
// series lists its episodes in the details instead.
std::string extras(const shelf::Placement& one, const Lang& said) {
    if (shelf::episodic(one)) return {};

    std::vector<std::string> languages;
    bool subtitles = false;
    bool nfo = false;
    std::size_t others = 0;

    for (const shelf::Step& step : one.steps) {
        std::filesystem::path file;

        if (const auto* moved = std::get_if<shelf::Moved>(&step); moved != nullptr && moved->from != one.from)
            file = moved->to;
        else if (const auto* brought = std::get_if<shelf::Brought>(&step); brought != nullptr && brought->origin != one.from)
            file = brought->at;
        else if (const auto* wrote = std::get_if<shelf::Wrote>(&step))
            file = wrote->at;

        if (file.empty()) continue;

        switch (shelf::media(file)) {
            case shelf::Media::video:
            case shelf::Media::audio:
                // The item's own video or tracks are the item, not something it carries.
                break;
            case shelf::Media::subtitle:
                subtitles = true;

                if (const std::string language = subtitled(file);
                    !language.empty() && std::find(languages.begin(), languages.end(), language) == languages.end())
                    languages.push_back(language);

                break;
            case shelf::Media::nfo: nfo = true; break;
            default: ++others; break;
        }
    }

    std::vector<std::string> parts;

    if (subtitles) {
        std::string made = said.get("plan", "extra", "subtitles");

        for (std::size_t at = 0; at < languages.size(); ++at) made += (at == 0 ? " " : ", ") + languages[at];

        parts.push_back(std::move(made));
    }

    if (nfo) parts.push_back(said.get("plan", "extra", "nfo"));

    if (others > 0) parts.push_back(filled(said.counted(others, "plan", "extra", "files"), {std::to_string(others)}));

    std::string made;

    for (const std::string& part : parts) made += (made.empty() ? "+ " : ", ") + part;

    return made;
}

namespace {

// The badge of a confidence for the list: its word, and the skin role of its colors.
talcite::ui::TableCell badged(shelf::Confidence level, const Lang& said) {
    return talcite::ui::TableCell{said.get("plan", "confidence", confident(level)), std::string{"twa.confidence."} + confident(level)};
}

}

// The file name a video gets: brought in from outside, or moved within the library.
std::string video_of(const shelf::Placement& one) {
    std::string made;

    for (const shelf::Step& step : one.steps) {
        if (const auto* file = std::get_if<shelf::Brought>(&step); file != nullptr && shelf::media(file->at) == shelf::Media::video)
            made = spelled(file->at.filename());

        if (const auto* moved = std::get_if<shelf::Moved>(&step); moved != nullptr && moved->from == one.from)
            made = spelled(moved->to.filename());
    }

    return made;
}

namespace {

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

}

// Where an item goes, shortly, for its row: the right side of its first file row, the way the
// files show it (a folder ends with a separator), and a film that gets a folder of its own name
// only that folder ("Alien (1979)/"), since the file in it bears the same name.
std::string landing(const shelf::Placement& one, const std::vector<talcite::ui::DiffRow>& files) {
    for (const talcite::ui::DiffRow& row : files) {
        if (!row.right.has_value() || row.right->text.empty()) continue;

        const std::filesystem::path to = talcite::fs::from_string(row.right->text);

        if (to.has_parent_path() && to.has_extension() && to.parent_path().filename() == to.stem()) return spelled(to.parent_path() / "");

        return row.right->text;
    }

    return spelled(one.to);
}

namespace {

// What becomes of an item, in words for its row: where it goes with what it carries, why it waits,
// or why it stays. `files` are the item's rows (`rowed`), counted once for the whole row.
std::string fate(const Decisions& decisions, std::size_t item, const std::vector<talcite::ui::DiffRow>& files, bool matching) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = decisions.plan();
    const shelf::Placement& one = plan.placements[item];
    const Group group = grouped(one);

    if (one.twin && group == Group::present) return filled(said.get("plan", "row", "there"), {spelled(*one.twin)});

    if (one.twin) return filled(said.get("plan", "row", "twin"), {spelled(one.twin->filename())});

    if (!decisions.choosing()) {
        if (one.standing == shelf::Standing::unknown) return said.get("plan", "row", "gone");

        for (const talcite::ui::DiffRow& row : files)
            if (row.right.has_value() && !row.right->text.empty()) return row.right->text;

        return said.get("plan", "row", "gone");
    }

    if (group == Group::clashing && !shelf::episodic(one)) return filled(said.get("plan", "row", "clash"), {spelled(one.to)});

    if (one.rival) {
        if (!decisions.ticked(item)) return said.get("plan", "row", "rival");

        if (one.rivalry == shelf::Rivalry::replace) return filled(said.get("plan", "row", "instead"), {spelled(*one.rival)});

        return filled(said.get("plan", "row", "beside"), {video_of(one)});
    }

    if (group == Group::unknown && plan.cause == shelf::Cause::tidy) return said.get("plan", "row", "stays");

    // While the sources answer, what waits for them says so.
    if (matching && group == Group::decide) return said.get("plan", "row", "seeking");

    if (!decisions.ticked(item))
        if (const std::optional<std::string> why = reasoned(one, said)) return *why;

    const std::string more = extras(one, said);

    // Tidying leaves an item with no move at all where it is: it only gets an NFO, say. An album
    // whose folder stays while its tracks get their names shows the folder.
    const bool moves = std::any_of(one.steps.begin(), one.steps.end(), [](const shelf::Step& step) {
        return std::holds_alternative<shelf::Moved>(step);
    });
    const bool stays = plan.cause == shelf::Cause::tidy && (one.to.empty() || one.to == one.from) && !moves;
    const std::string where = stays ? said.get("plan", "row", "stays") : landing(one, files);

    return more.empty() ? where : where + "  " + more;
}

// What happens to an item, for the last line of the pane: another version beside the old file or
// in its place, a copy to the trash, the destination in full (the row may have cut it), and the
// item's NFO.
std::string fated(const Decisions& decisions, std::size_t item) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = decisions.plan();
    const shelf::Placement& one = plan.placements[item];
    const bool ticked = decisions.ticked(item);

    // Nothing happens to an unticked item: it stays where it is, or outside when dropped.
    if (decisions.choosing() && decisions.tickable(item) && !ticked)
        return said.get("plan", "row", plan.cause == shelf::Cause::drop ? "outside" : "stays");

    std::string made;

    if (one.rival && ticked)
        made = one.rivalry == shelf::Rivalry::replace ? filled(said.get("plan", "rival", "replace"), {spelled(*one.rival)})
                                                      : filled(said.get("plan", "rival", "version"), {spelled(*one.rival), video_of(one)});

    if (one.twin && plan.cause == shelf::Cause::tidy && ticked) made = said.get("plan", "choice", "bin");

    // The destination is that of the item's first move, in full: for a loose film the file in its
    // new folder.
    if (decisions.choosing() && one.standing != shelf::Standing::clashing && !one.rival && !one.twin)
        for (const talcite::ui::DiffRow& row : rowed(one, plan.cause))
            if (row.right.has_value() && !row.right->text.empty()) {
                // A drop brings the thing from outside, so the same name on both sides is still a
                // journey; when tidying it means the item stays.
                if (plan.cause == shelf::Cause::drop || !row.left.has_value() || row.left->text != row.right->text)
                    made = filled(said.get("plan", "target"), {row.right->text});

                break;
            }

    // An NFO from the source's description, new or filled in. A series has as many as it has
    // episodes, so it gives counts.
    if (decisions.choosing()) {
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

    return made.empty() ? std::string{" "} : made;
}

// The row of one of an item's files under it, in a table of `cells` columns: where it lies now and
// where it goes, "(new)" for what arrives and "(to the trash)" for what goes.
talcite::ui::TableRow filed(const talcite::ui::DiffRow& row, std::size_t cells) {
    const Lang& said = Lang::instance();

    talcite::ui::TableRow made{talcite::ui::TableCell{"      " + (row.left ? row.left->text : said.get("plan", "file", "new")), {}},
                               talcite::ui::TableCell{row.right ? row.right->text : said.get("plan", "file", "binned"), {}}};

    made.resize(cells);

    return made;
}

// The row of a choice under the opened item.
talcite::ui::TableRow chose_row(const Looks& looks, std::size_t item, Choice choice) {
    const Lang& said = Lang::instance();
    const Decisions& decisions = looks.decisions;
    const shelf::Placement& one = decisions.plan().placements[item];

    const std::string mark = choice.pick == Pick::search || choice.pick == Pick::own ? "    · "
                             : decisions.taken(item, choice)                         ? "    ● "
                                                                                     : "    ○ ";

    const auto chose = [&said](const char* key) { return said.get("plan", "choice", key); };

    switch (choice.pick) {
        case Pick::candidate: {
            const shelf::Ranked& ranked = decisions.offered(item)[choice.index];
            const shelf::Candidate& candidate = ranked.candidate;

            std::string label = candidate.card.identity.by.empty() ? candidate.card.identity.title
                                                                   : candidate.card.identity.by + " — " + candidate.card.identity.title;

            if (candidate.card.identity.years.from) label += " (" + std::to_string(*candidate.card.identity.years.from) + ")";

            // Beside the title what tells the candidate apart: its original title and, once the
            // details came, its direction.
            std::string note;

            if (const std::string* original = candidate.card.description.get<std::string>(shelf::Trait::original);
                original != nullptr && *original != candidate.card.identity.title)
                note = *original;

            if (const auto at = looks.details.find(keyed(candidate)); at != looks.details.end())
                if (const auto* directors = at->second.card.description.get<std::vector<std::string>>(shelf::Trait::director);
                    directors != nullptr && !directors->empty()) {
                    std::string names;

                    for (const std::string& each : *directors) names += (names.empty() ? "" : ", ") + each;

                    note += (note.empty() ? "" : " · ") + names;
                }

            return {talcite::ui::TableCell{mark + label, {}}, talcite::ui::TableCell{note, {}}, badged(shelf::confidence(ranked), said)};
        }
        case Pick::none:
            return {talcite::ui::TableCell{mark + chose("none"), {}}, talcite::ui::TableCell{chose("stays"), {}}, talcite::ui::TableCell{}};
        case Pick::search:
            return {talcite::ui::TableCell{mark + chose("search"), {}}, talcite::ui::TableCell{"/", {}}, talcite::ui::TableCell{}};
        case Pick::own:
            return {talcite::ui::TableCell{mark + chose("own"), {}}, talcite::ui::TableCell{"=", {}}, talcite::ui::TableCell{}};
        case Pick::keep:
            return {talcite::ui::TableCell{mark + chose("stays"), {}}, talcite::ui::TableCell{}, talcite::ui::TableCell{}};
        case Pick::bin:
            return {talcite::ui::TableCell{mark + chose("bin"), {}}, talcite::ui::TableCell{one.twin ? spelled(*one.twin) : std::string{}, {}},
                    talcite::ui::TableCell{}};
        case Pick::version:
            return {talcite::ui::TableCell{mark + chose("version"), {}}, talcite::ui::TableCell{chose("version_note"), {}},
                    talcite::ui::TableCell{}};
        case Pick::replace:
            return {talcite::ui::TableCell{mark + chose("replace"), {}}, talcite::ui::TableCell{chose("replace_note"), {}},
                    talcite::ui::TableCell{}};
        case Pick::skip:
            return {talcite::ui::TableCell{mark + chose("skip"), {}}, talcite::ui::TableCell{chose("skip_note"), {}},
                    talcite::ui::TableCell{}};
    }

    return {};
}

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

// The table row of a line, made only when the table fetches it: a frame asks for the rows in view,
// whatever the length of the plan.
talcite::ui::TableRow row_of(const Looks& looks, const Line& line) {
    const Lang& said = Lang::instance();
    const Decisions& decisions = looks.decisions;
    const shelf::Plan& plan = decisions.plan();

    if (line.kind == Kind::library) {
        const std::string realm = said.get("realm", std::string{shelf::name_of(plan.library.realm)});
        const std::string laid = said.get("layout", std::string{shelf::convention(plan.library.layout).name});

        return {talcite::ui::TableCell{(looks.lines.laying() ? "▾ " : "▸ ") + filled(said.get("plan", "library", "row"), {realm}), "twa.plan.group"},
                talcite::ui::TableCell{filled(said.get("plan", "library", "laid"), {laid}), {}}, talcite::ui::TableCell{}};
    }

    if (line.kind == Kind::layout) {
        const shelf::Layout one = layouts[line.index];
        const std::string mark = one == plan.library.layout ? "    ● " : "    ○ ";

        return {talcite::ui::TableCell{mark + said.get("layout", std::string{shelf::convention(one).name}), {}}, talcite::ui::TableCell{},
                talcite::ui::TableCell{}};
    }

    if (line.kind == Kind::group) {
        const std::size_t many = decisions.items(line.group).size();
        const std::string arrow = line.group == Group::tidy ? "  " : looks.lines.open(line.group) ? "▾ " : "▸ ";

        return {talcite::ui::TableCell{arrow + headed(plan, line.group, many, decisions.undecided()), "twa.plan.group"},
                talcite::ui::TableCell{}, talcite::ui::TableCell{}};
    }

    const shelf::Placement& one = plan.placements[line.item];

    if (line.kind == Kind::item) {
        const std::string box = decisions.tickable(line.item) ? (decisions.ticked(line.item) ? "[x] " : "[ ] ") : "    ";
        const std::vector<talcite::ui::DiffRow> files = rowed(one, plan.cause);

        std::string name = spelled(one.from);

        if (one.twin) name = spelled(one.from.filename());
        else if (!files.empty() && files.front().left.has_value()) name = files.front().left->text;

        const std::optional<shelf::Confidence> level = decisions.choosing() ? shelf::confidence(one) : std::nullopt;

        return {talcite::ui::TableCell{box + name, {}}, talcite::ui::TableCell{fate(decisions, line.item, files, looks.matching), {}},
                level ? badged(*level, said) : talcite::ui::TableCell{}};
    }

    if (line.kind == Kind::file) {
        const auto kept = looks.files.find(line.item);
        const std::vector<talcite::ui::DiffRow> all = kept != looks.files.end() ? kept->second : rowed(one, plan.cause);

        if (line.index >= all.size()) return {};

        return filed(all[line.index], 3);
    }

    if (line.index >= looks.choices.size()) return {};

    return chose_row(looks, line.item, looks.choices[line.index]);
}

// The first line of the pane for a line: what a group means; on the new library that its layout is
// the program's guess; on a candidate which one and from where; on an item what it is and how that
// is known.
std::string about_of(const Looks& looks, const Line& line) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = looks.decisions.plan();

    if (line.kind == Kind::group) return meant(plan, line.group);

    if (line.kind == Kind::library || line.kind == Kind::layout) return said.get("plan", "library", "about");

    if (line.kind == Kind::choice && line.index < looks.choices.size() && looks.choices[line.index].pick == Pick::candidate) {
        const shelf::Candidate& candidate = looks.decisions.offered(line.item)[looks.choices[line.index].index].candidate;

        if (shelf::handmade(candidate)) return filled(said.get("plan", "entered"), {entitled(candidate)});

        return filled(said.get("plan", "matched"), {entitled(candidate), whence_of(candidate, said)});
    }

    return described(plan.placements[line.item], plan, said);
}

// The last line of the pane for a line: nothing on a heading and on the library itself, what a
// layout among the library's choices does, and what happens to an item.
std::string outcome_of(const Looks& looks, const Line& line) {
    const Lang& said = Lang::instance();
    const shelf::Plan& plan = looks.decisions.plan();

    if (line.kind == Kind::group || line.kind == Kind::library) return " ";

    if (line.kind == Kind::layout) {
        const shelf::Layout one = layouts[line.index];
        const std::string laid = said.get("layout", std::string{shelf::convention(one).name});

        return filled(said.get("plan", "library", one == plan.library.layout ? "kept" : "again"), {laid});
    }

    return fated(looks.decisions, line.item);
}

// The row of a line of a history entry: an item as its name before and what became of it, in words
// as for a ready item of the plan window (where it went, what it carried along); a thing changed
// outside twa as its path and what happened to it; a file of an unfolded item as in the plan
// window. `files` are the file rows of the unfolded items.
talcite::ui::TableRow row_of(const Recorded& entry, const std::map<std::size_t, std::vector<talcite::ui::DiffRow>>& files,
                             const Line& line) {
    const Lang& said = Lang::instance();

    if (line.kind == Kind::file) {
        const auto kept = files.find(line.item);
        const std::vector<talcite::ui::DiffRow> all = kept != files.end() ? kept->second : entry.files(line.item);

        return line.index < all.size() ? filed(all[line.index], 2) : talcite::ui::TableRow{};
    }

    if (const shelf::Seen* what = entry.seen(line.item)) {
        const char* key = what->how == shelf::Noticed::appeared ? "appeared" : what->how == shelf::Noticed::vanished ? "vanished" : "altered";

        return {talcite::ui::TableCell{spelled(what->at), {}}, talcite::ui::TableCell{said.get("history", "seen", key), {}}};
    }

    const shelf::Placement one = entry.placement(line.item);
    const std::vector<talcite::ui::DiffRow> all = entry.files(line.item);
    const std::string name = !all.empty() && all.front().left ? all.front().left->text : std::string{};
    const std::string more = extras(one, said);
    const std::string where = landing(one, all);

    return {talcite::ui::TableCell{name, {}}, talcite::ui::TableCell{more.empty() ? where : where + "  " + more, {}}};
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

// The plan report as text for a file: with a thousand items the plan window is not enough to review
// calmly what will happen. The report says the same as the window, in the same order of groups and
// with the same sentences from `Lang`, but all at once: the item, from and to, how sure the plan is
// and why, and every step. Steps are signs, not words (+ folder, → move, × to the trash, ✎ NFO), so
// that the report is the same in every language and can be searched. Items in order are only
// counted, as in the window.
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

    const bool choosing = plan.cause == shelf::Cause::tidy || plan.cause == shelf::Cause::drop;

    for (const Group group : groups) {
        std::vector<const shelf::Placement*> these;

        for (const shelf::Placement& one : plan.placements)
            if (grouped(one) == group) these.push_back(&one);

        if (these.empty()) continue;

        made += "\n" + headed(plan, group, these.size(), these.size()) + "\n" + meant(plan, group) + "\n";

        if (group == Group::tidy) continue;

        for (const shelf::Placement* one : these) {
            made += "\n  " + spelled(one->from);

            if (!one->to.empty() && one->to != one->from) made += " → " + spelled(one->to);

            made += "\n    ";

            if (const std::optional<shelf::Confidence> level = choosing ? shelf::confidence(*one) : std::nullopt)
                made += said.get("plan", "confidence", confident(*level)) + " · ";

            made += described(*one, plan, said) + "\n";

            for (const shelf::Step& step : one->steps)
                if (const std::string line = stepped(step); !line.empty()) made += "      " + line + "\n";
        }
    }

    // The sources' problems, as the window says them, and each with the source's own words, which
    // the window leaves out: the report is where the reason can be looked up.
    if (!plan.hitches.empty()) {
        made += "\n" + hitched(plan.hitches, said) + "\n";

        for (const shelf::Hitch& one : plan.hitches) made += "  " + one.source + ": " + one.said + "\n";
    }

    return made;
}

}
