#include "twa/plandialog.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <system_error>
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
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/image.hpp"
#include "talcite/picture.hpp"
#include "talcite/promise.hpp"
#include "talcite/root.hpp"
#include "talcite/row.hpp"
#include "talcite/span.hpp"
#include "talcite/table.hpp"
#include "talcite/tick.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/match.hpp"
#include "cells.hpp"

#include "den.hpp"
#include "drafts.hpp"
#include "dialogs.hpp"
#include "pictures.hpp"
#include "planrows.hpp"
#include "promises.hpp"
#include "serials.hpp"
#include "tallies.hpp"
#include "text.hpp"

// The plan window is a list in groups, read from the top: first what waits for a decision, then
// what is ready, then what stays where it is. Every item is one row: the name it has now, what will
// become of it in words, and how sure the plan is of what it is (`shelf::confidence`), as a word on
// a colored badge rather than a percentage. A decision is taken in the list itself: under the item
// at the cursor its choices open as rows (the candidates, "none of them", another title; for a
// copy: stay or go to the trash; for another version: beside, in its place, or skip), and Enter or
// Space takes the one at the cursor. The arrow right opens the files the item carries (its moves,
// one row each, from and to), and the arrow left folds them; on a group heading the two arrows fold
// and open the group.
//
// Below the list a pane tells about the row at the cursor: what the item is and how that is known,
// the direction and the outline of its candidate (fetched from the source only when the cursor
// stops on it), and where it goes. On a screen of at least 30 rows, when the plan can have pictures,
// the candidate's poster stands at the left of the pane, fetched the same way. Below the pane a
// line names the keys.
//
// The groups are settled when the window opens and do not change: an item decided in the window
// stays in its place, so the list does not jump under the cursor; the heading counts what is still
// waiting. A choice computes the plan anew on the pool (`chosen`, `rivaled`); meanwhile the window
// takes no other. The window chooses: `chosen()` returns a copy of the plan with only the ticked
// items, all as certain, because `carried` carries out only certain items, and `plan()` returns the
// whole plan with the user's choices, for the match cache. The caller carries it out. A window that
// stays open for it (`stays`) shows the course as well: the sources' answers coming in before the
// choosing (`matching`, `matched`), the bar of the run (`running`) and the result (`finished`).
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

// The fewest rows of the list, so that a short plan does not turn the window into a bar.
constexpr int plan_least = 8;

// The rows of the details pane under the list for the outline of a candidate.
constexpr int outline_rows = 2;

// The poster of a candidate stands in the pane only on a screen of at least this many rows, and
// then within this room, as much of it as its shape takes; the pane grows to its height, and the
// outline gets the rows beside it.
constexpr int poster_screen = 30;
constexpr talcite::ui::Size thumbnail{12, 8};

// The width of the title field of the search under the list.
constexpr int lettering = 40;

// The width of the year field of the search under the list.
constexpr int yearly = 6;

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

// The groups of the list, in their order on the screen. What waits for a decision comes first,
// because that is what the window is opened for; then what is ready; then what stays where it is.
// Items in order are only counted.
enum class Group : std::uint8_t { decide, ready, clashing, unknown, present, tidy };

constexpr std::array<Group, 6> groups{Group::decide, Group::ready, Group::clashing,
                                      Group::unknown, Group::present, Group::tidy};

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

// A candidate in the details: the title, and in parentheses the original title when it differs,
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

        made += yearly_apart ? std::to_string(*one->card.identity.years.from) : named(*one);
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

        return filled(said.get("plan", one.confirmed ? "picked" : "matched"), {named(picked.candidate), whence});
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


namespace {

// What a row of the list stands for: besides the groups and their items, a library founded just now
// stands as the first row, with its layouts as choices.
enum class Kind : std::uint8_t { group, item, choice, file, library, layout };

// The layouts a new library can take, in the order its choices stand.
constexpr std::array<shelf::Layout, 5> layouts{shelf::Layout::plex, shelf::Layout::jellyfin, shelf::Layout::emby,
                                                shelf::Layout::kodi, shelf::Layout::neutral};

// What a choice row does when taken.
enum class Pick : std::uint8_t { candidate, none, search, keep, bin, version, replace, skip };

// What the window is doing: waiting for the sources' answers, letting the person choose, carrying
// out the choice, or telling how it went.
enum class Phase : std::uint8_t { matching, choosing, running, finished };

// A row of the list: a group heading, an item, one of the choices under the opened item, or one of
// the files an unfolded item carries. `index` is the candidate of a candidate choice and the file
// row of a file.
struct Line {
    Kind kind = Kind::item;
    Group group = Group::decide;
    std::size_t item = 0;
    Pick pick = Pick::candidate;
    std::size_t index = 0;

    friend bool operator==(const Line&, const Line&) = default;
};

// A group of the list with its items in plan order, and whether it is open.
struct Grouping {
    Group group = Group::decide;
    std::vector<std::size_t> items;
    bool open = true;
};

// What to search for an item: its recognition, or without one the name on disk without extension.
shelf::Identity wanted_for(const shelf::Placement& one) {
    if (one.recognition) return one.recognition->identity;

    shelf::Identity made;

    made.title = talcite::fs::to_string(one.from.stem());

    return made;
}

// The badge of a confidence for the list: its word, and the skin role of its colors.
talcite::ui::TableCell badged(shelf::Confidence level, const Lang& said) {
    return talcite::ui::TableCell{said.get("plan", "confidence", confident(level)), std::string{"twa.confidence."} + confident(level)};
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

// The key of a candidate in the cache of details, the same shape as in the matching cache.
std::string keyed(const shelf::Candidate& one) { return one.source + ":" + one.id; }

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

}

struct PlanDialog::Held {
    PlanDialog* owner = nullptr;

    shelf::Plan plan;
    std::optional<shelf::Search> search;
    talcite::Seam<talcite::ImageProvider> images;

    std::vector<Grouping> groupings;
    std::vector<Line> lines;
    std::shared_ptr<std::vector<talcite::ui::TableRow>> rows = std::make_shared<std::vector<talcite::ui::TableRow>>();

    // By plan item: ticked to be carried out, and decided in the window (or before it, by a choice
    // the match cache remembers).
    std::vector<bool> ticked;
    std::vector<bool> settled;

    // The items whose files are shown, the item whose choices are open, and the candidates offered
    // for an item after another title was searched for or every source was asked (the plan's own
    // list changes only with a choice, through `chosen`).
    std::set<std::size_t> unfolded;
    std::optional<std::size_t> opened;

    // Whether the library was founded just now by twa, from its own guess (`founded`), and whether
    // the cursor stands on it, so that its layouts stand open under it.
    bool fresh = false;
    bool laying = false;
    std::map<std::size_t, std::vector<shelf::Ranked>> found;
    std::set<std::size_t> widened;

    std::shared_ptr<talcite::ui::Table> table;
    std::shared_ptr<talcite::ui::Span> about;
    std::shared_ptr<talcite::ui::Span> story;
    std::shared_ptr<talcite::ui::Span> outcome;
    std::shared_ptr<talcite::ui::Span> legend;
    std::shared_ptr<talcite::ui::Button> carry;
    std::shared_ptr<talcite::ui::Tick> posters;

    // What the window does now; whether it stays open to carry out the choice and tell the result
    // (`stays`), and the tally of the sources' answers or of the run it shows meanwhile.
    Phase phase = Phase::choosing;
    bool staying = false;
    std::shared_ptr<shelf::Tally> tally;

    // The rows that change with the plan and the phase: the sources' problems above the list, the
    // progress or the result above them, and the poster box under the pane.
    std::shared_ptr<talcite::ui::Column> troubles;
    std::shared_ptr<talcite::ui::Column> banner;
    std::shared_ptr<talcite::ui::Column> pictures;

    // The search for another title: a row that stands under the list only while it is in use.
    std::shared_ptr<talcite::ui::Column> slot;
    std::shared_ptr<talcite::ui::Row> seeker;
    std::shared_ptr<talcite::ui::Field> title;
    std::shared_ptr<talcite::ui::Field> year;
    std::optional<std::size_t> searching;

    // The details of candidates, fetched when the cursor stops on one and kept until the window
    // closes.
    std::map<std::string, shelf::Candidate> details;
    std::optional<std::string> fetching;
    std::optional<talcite::Promise<void>> detailing;

    // The posters of candidates for the pane, when the plan can have pictures at all (`pictorial`):
    // fetched like the details, kept until the window closes, and a candidate whose poster cannot
    // be had is not asked for again.
    bool pictorial = false;
    std::shared_ptr<talcite::ui::Image> poster;
    std::map<std::string, talcite::Figure> figures;
    std::set<std::string> figureless;
    std::optional<std::string> painting;
    std::optional<talcite::Promise<void>> picturing;

    // A search on the pool, for another title or every source at once, and the item it is for.
    std::optional<talcite::Promise<void>> seeking;
    std::optional<std::size_t> sought;

    // A choice computes the plan anew on the pool; until then the window takes no other.
    std::optional<talcite::Promise<void>> choosing;

    // The report being written on the pool; meanwhile a second press does nothing.
    std::optional<talcite::Promise<void>> reporting;

    std::optional<shelf::Plan> chosen;

    // Alive while the window is: an answer from the pool that reaches the loop after the window
    // closed finds it expired and touches nothing. Dropping a promise lets go of its links, but an
    // answer already on its way to the loop still carries its own.
    std::shared_ptr<int> life = std::make_shared<int>(0);

    // Set while the list is rebuilt from a cursor move, so the move the rebuild makes itself does
    // not start another.
    bool settling = false;

    // The rows of the list without the open choices, and the most choices an item in an open group
    // has: the window is as tall as the list with the longest choices open, so it does not grow and
    // shrink as the cursor walks from item to item.
    int steady = 0;
    int reach = 0;

    // Whether the window chooses at all: tidying and dropping recognize things, undo and redo only
    // go back.
    [[nodiscard]] bool choosing_kind() const { return plan.cause == shelf::Cause::tidy || plan.cause == shelf::Cause::drop; }

    // Whether the item has a box to tick: what waits and what is ready; when dropping also what is
    // unknown, since it lands as it is. A clash, a copy the library already holds, and an item in
    // order have nothing to carry out.
    [[nodiscard]] bool tickable(std::size_t item) const {
        const Group group = grouped(plan.placements[item]);

        return group == Group::decide || group == Group::ready || (group == Group::unknown && plan.cause == shelf::Cause::drop);
    }

    // The candidates offered for an item: those found in the window, or the plan's own.
    [[nodiscard]] const std::vector<shelf::Ranked>& offered(std::size_t item) const {
        if (const auto at = found.find(item); at != found.end()) return at->second;

        return plan.placements[item].candidates;
    }

    // Whether the window can search with sources.
    [[nodiscard]] bool searchable() const { return search.has_value() && !search->sources.empty(); }

    // Whether the item has choices: a copy when tidying (stay or go to the trash), another version
    // (beside, in its place, or skip), and any recognized or unknown thing with candidates or with
    // sources to search. A clash and a copy the library already holds have none.
    [[nodiscard]] bool choosy(std::size_t item) const {
        if (!choosing_kind() || phase != Phase::choosing) return false;

        const shelf::Placement& one = plan.placements[item];
        const Group group = grouped(one);

        if (group == Group::present || group == Group::clashing || group == Group::tidy) return false;

        if (one.twin) return plan.cause == shelf::Cause::tidy;

        if (one.rival) return true;

        return !offered(item).empty() || searchable();
    }

    // The choices of an item, in the order they stand under it.
    [[nodiscard]] std::vector<Line> choices(std::size_t item) const {
        const shelf::Placement& one = plan.placements[item];
        const Group group = grouped(one);

        const auto choice = [group, item](Pick pick, std::size_t index = 0) { return Line{Kind::choice, group, item, pick, index}; };

        if (one.twin) return {choice(Pick::keep), choice(Pick::bin)};

        if (one.rival) return {choice(Pick::version), choice(Pick::replace), choice(Pick::skip)};

        std::vector<Line> made;

        for (std::size_t at = 0; at < offered(item).size(); ++at) made.push_back(choice(Pick::candidate, at));

        if (!offered(item).empty()) made.push_back(choice(Pick::none));

        if (searchable()) made.push_back(choice(Pick::search));

        return made;
    }

    // Whether a choice is the one the item follows now.
    [[nodiscard]] bool taken(const Line& line) const {
        const shelf::Placement& one = plan.placements[line.item];
        const bool follows = one.chosen && *one.chosen < one.candidates.size();

        switch (line.pick) {
            case Pick::candidate: {
                // A list found in the window is not the plan's own, so the candidate the item follows
                // is recognized by its key there, or by a key merged into it.
                if (!follows) return false;

                const std::string followed = keyed(one.candidates[*one.chosen].candidate);
                const shelf::Candidate& offer = offered(line.item)[line.index].candidate;

                return keyed(offer) == followed || std::find(offer.also.begin(), offer.also.end(), followed) != offer.also.end();
            }
            case Pick::none: return !found.contains(line.item) && one.confirmed && !follows && !one.candidates.empty();
            case Pick::search: return false;
            case Pick::keep: return !ticked[line.item];
            case Pick::bin: return ticked[line.item];
            case Pick::version: return ticked[line.item] && one.rivalry == shelf::Rivalry::version;
            case Pick::replace: return ticked[line.item] && one.rivalry == shelf::Rivalry::replace;
            case Pick::skip: return !ticked[line.item];
        }

        return false;
    }

    // The files of an item as the list shows them when it is unfolded.
    [[nodiscard]] std::vector<talcite::ui::DiffRow> files(std::size_t item) const { return rowed(plan.placements[item], plan.cause); }

    // What becomes of an item, in words for its row: where it goes with what it carries, why it
    // waits, or why it stays.
    [[nodiscard]] std::string fate(std::size_t item) const {
        const Lang& said = Lang::instance();
        const shelf::Placement& one = plan.placements[item];
        const Group group = grouped(one);

        if (one.twin && group == Group::present) return filled(said.get("plan", "row", "there"), {spelled(*one.twin)});

        if (one.twin) return filled(said.get("plan", "row", "twin"), {spelled(one.twin->filename())});

        if (!choosing_kind()) {
            if (one.standing == shelf::Standing::unknown) return said.get("plan", "row", "gone");

            for (const talcite::ui::DiffRow& row : files(item))
                if (row.right.has_value() && !row.right->text.empty()) return row.right->text;

            return said.get("plan", "row", "gone");
        }

        if (group == Group::clashing && !shelf::episodic(one)) return filled(said.get("plan", "row", "clash"), {spelled(one.to)});

        if (one.rival) {
            if (!ticked[item]) return said.get("plan", "row", "rival");

            if (one.rivalry == shelf::Rivalry::replace) return filled(said.get("plan", "row", "instead"), {spelled(*one.rival)});

            return filled(said.get("plan", "row", "beside"), {video_of(one)});
        }

        if (group == Group::unknown && plan.cause == shelf::Cause::tidy) return said.get("plan", "row", "stays");

        // While the sources answer, what waits for them says so.
        if (phase == Phase::matching && group == Group::decide && !one.twin && !one.rival) return said.get("plan", "row", "seeking");

        if (!ticked[item])
            if (const std::optional<std::string> why = reasoned(one, said)) return *why;

        const std::string more = extras(one, said);

        // Tidying leaves an item with no move at all where it is: it only gets an NFO, say. An album
        // whose folder stays while its tracks get their names shows the folder.
        const bool moves = std::any_of(one.steps.begin(), one.steps.end(), [](const shelf::Step& step) {
            return std::holds_alternative<shelf::Moved>(step);
        });
        const bool stays = plan.cause == shelf::Cause::tidy && (one.to.empty() || one.to == one.from) && !moves;
        const std::string where = stays ? said.get("plan", "row", "stays") : landing(item);

        return more.empty() ? where : where + "  " + more;
    }

    // Where an item goes, shortly, for its row: the right side of its first file row, the way the
    // files show it (a folder ends with a separator), and a film that gets a folder of its own name
    // only that folder ("Alien (1979)/"), since the file in it bears the same name.
    [[nodiscard]] std::string landing(std::size_t item) const {
        for (const talcite::ui::DiffRow& row : files(item)) {
            if (!row.right.has_value() || row.right->text.empty()) continue;

            const std::filesystem::path to = talcite::fs::from_string(row.right->text);

            if (to.has_parent_path() && to.has_extension() && to.parent_path().filename() == to.stem())
                return spelled(to.parent_path() / "");

            return row.right->text;
        }

        return spelled(plan.placements[item].to);
    }

    // The table row of a line.
    [[nodiscard]] talcite::ui::TableRow rowed_line(const Line& line) const {
        const Lang& said = Lang::instance();

        if (line.kind == Kind::library) {
            const std::string realm = said.get("realm", std::string{shelf::name_of(plan.library.realm)});
            const std::string laid = said.get("layout", std::string{shelf::convention(plan.library.layout).name});

            return {talcite::ui::TableCell{(laying ? "▾ " : "▸ ") + filled(said.get("plan", "library", "row"), {realm}), "twa.plan.group"},
                    talcite::ui::TableCell{filled(said.get("plan", "library", "laid"), {laid}), {}}, talcite::ui::TableCell{}};
        }

        if (line.kind == Kind::layout) {
            const shelf::Layout one = layouts[line.index];
            const std::string mark = one == plan.library.layout ? "    ● " : "    ○ ";

            return {talcite::ui::TableCell{mark + said.get("layout", std::string{shelf::convention(one).name}), {}}, talcite::ui::TableCell{},
                    talcite::ui::TableCell{}};
        }

        if (line.kind == Kind::group) {
            const Grouping& mine = *std::find_if(groupings.begin(), groupings.end(),
                                                 [&line](const Grouping& each) { return each.group == line.group; });

            std::size_t waiting = 0;

            for (const std::size_t item : mine.items)
                if (!settled[item]) ++waiting;

            const std::string arrow = line.group == Group::tidy ? "  " : mine.open ? "▾ " : "▸ ";

            return {talcite::ui::TableCell{arrow + headed(plan, line.group, mine.items.size(), waiting), "twa.plan.group"},
                    talcite::ui::TableCell{}, talcite::ui::TableCell{}};
        }

        const shelf::Placement& one = plan.placements[line.item];

        if (line.kind == Kind::item) {
            const std::string box = tickable(line.item) ? (ticked[line.item] ? "[x] " : "[ ] ") : "    ";

            std::string name = spelled(one.from);

            if (one.twin) name = spelled(one.from.filename());
            else if (const std::vector<talcite::ui::DiffRow> all = files(line.item); !all.empty() && all.front().left.has_value())
                name = all.front().left->text;

            const std::optional<shelf::Confidence> level = choosing_kind() ? shelf::confidence(one) : std::nullopt;

            return {talcite::ui::TableCell{box + name, {}}, talcite::ui::TableCell{fate(line.item), {}},
                    level ? badged(*level, said) : talcite::ui::TableCell{}};
        }

        if (line.kind == Kind::file) {
            const std::vector<talcite::ui::DiffRow> all = files(line.item);
            const talcite::ui::DiffRow& row = all[line.index];

            return {talcite::ui::TableCell{"      " + (row.left ? row.left->text : said.get("plan", "file", "new")), {}},
                    talcite::ui::TableCell{row.right ? row.right->text : said.get("plan", "file", "binned"), {}},
                    talcite::ui::TableCell{}};
        }

        const std::string mark = line.pick == Pick::search ? "    · " : taken(line) ? "    ● " : "    ○ ";

        const auto chose = [&said](const char* key) { return said.get("plan", "choice", key); };

        switch (line.pick) {
            case Pick::candidate: {
                const shelf::Ranked& ranked = offered(line.item)[line.index];
                const shelf::Candidate& candidate = ranked.candidate;

                std::string label = candidate.card.identity.by.empty() ? candidate.card.identity.title
                                                                       : candidate.card.identity.by + " — " + candidate.card.identity.title;

                if (candidate.card.identity.years.from) label += " (" + std::to_string(*candidate.card.identity.years.from) + ")";

                // Beside the title what tells the candidate apart: its original title and, once
                // the details came, its direction.
                std::string note;

                if (const std::string* original = candidate.card.description.get<std::string>(shelf::Trait::original);
                    original != nullptr && *original != candidate.card.identity.title)
                    note = *original;

                if (const auto at = details.find(keyed(candidate)); at != details.end())
                    if (const auto* directors = at->second.card.description.get<std::vector<std::string>>(shelf::Trait::director);
                        directors != nullptr && !directors->empty()) {
                        std::string names;

                        for (const std::string& each : *directors) names += (names.empty() ? "" : ", ") + each;

                        note += (note.empty() ? "" : " · ") + names;
                    }

                return {talcite::ui::TableCell{mark + label, {}}, talcite::ui::TableCell{note, {}},
                        badged(shelf::confidence(ranked), said)};
            }
            case Pick::none:
                return {talcite::ui::TableCell{mark + chose("none"), {}}, talcite::ui::TableCell{chose("stays"), {}},
                        talcite::ui::TableCell{}};
            case Pick::search:
                return {talcite::ui::TableCell{mark + chose("search"), {}}, talcite::ui::TableCell{"/", {}}, talcite::ui::TableCell{}};
            case Pick::keep:
                return {talcite::ui::TableCell{mark + chose("stays"), {}}, talcite::ui::TableCell{}, talcite::ui::TableCell{}};
            case Pick::bin:
                return {talcite::ui::TableCell{mark + chose("bin"), {}},
                        talcite::ui::TableCell{one.twin ? spelled(*one.twin) : std::string{}, {}}, talcite::ui::TableCell{}};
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

    // The line under the cursor, if there is one.
    [[nodiscard]] std::optional<Line> current() const {
        const std::optional<std::size_t> at = table->which();

        if (!at || *at >= lines.size()) return std::nullopt;

        return lines[*at];
    }

    // The list anew from the state: the groups with their headings, in an open group its items,
    // under the opened item its choices, and under an unfolded item its files. The cursor goes to
    // `aim` when the list still has that line, otherwise to its item, its group, or the top.
    void built(std::optional<Line> aim) {
        lines.clear();
        rows->clear();

        if (fresh) {
            lines.push_back(Line{Kind::library});

            if (laying && phase == Phase::choosing)
                for (std::size_t at = 0; at < layouts.size(); ++at) lines.push_back(Line{Kind::layout, Group::decide, 0, Pick::candidate, at});
        }

        for (const Grouping& one : groupings) {
            if (one.items.empty()) continue;

            lines.push_back(Line{Kind::group, one.group});

            if (!one.open || one.group == Group::tidy) continue;

            for (const std::size_t item : one.items) {
                lines.push_back(Line{Kind::item, one.group, item});

                if (opened == item && choosy(item))
                    for (const Line& choice : choices(item)) lines.push_back(choice);

                if (unfolded.contains(item))
                    for (std::size_t at = 0; at < files(item).size(); ++at)
                        lines.push_back(Line{Kind::file, one.group, item, Pick::candidate, at});
            }
        }

        for (const Line& line : lines) rows->push_back(rowed_line(line));

        steady = static_cast<int>(std::count_if(lines.begin(), lines.end(),
                                                [](const Line& one) { return one.kind != Kind::choice && one.kind != Kind::layout; }));
        reach = fresh && phase == Phase::choosing ? static_cast<int>(layouts.size()) : 0;

        for (const Grouping& one : groupings)
            if (one.open && one.group != Group::tidy)
                for (const std::size_t item : one.items)
                    if (choosy(item)) reach = std::max(reach, static_cast<int>(choices(item).size()));

        const std::shared_ptr<const std::vector<talcite::ui::TableRow>> all = rows;

        const bool was = settling;

        settling = true;

        table->source(
            [all](std::size_t from, std::size_t most) {
                std::vector<talcite::ui::TableRow> made;

                for (std::size_t at = from; at < all->size() && made.size() < most; ++at) made.push_back((*all)[at]);

                return made;
            },
            all->size());

        if (!lines.empty()) table->which(placed(aim));

        settling = was;
    }

    // Where the cursor goes for `aim`: that line, else its item, else its group, else the first item.
    [[nodiscard]] std::size_t placed(const std::optional<Line>& aim) const {
        const auto find = [this](const auto& wanted) -> std::optional<std::size_t> {
            for (std::size_t at = 0; at < lines.size(); ++at)
                if (wanted(lines[at])) return at;

            return std::nullopt;
        };

        if (aim) {
            if (const auto at = find([&aim](const Line& one) { return one == *aim; })) return *at;

            if (aim->kind == Kind::library || aim->kind == Kind::layout)
                if (const auto at = find([](const Line& one) { return one.kind == Kind::library; })) return *at;

            if (aim->kind != Kind::group)
                if (const auto at = find([&aim](const Line& one) { return one.kind == Kind::item && one.item == aim->item; })) return *at;

            if (const auto at = find([&aim](const Line& one) { return one.kind == Kind::group && one.group == aim->group; })) return *at;
        }

        if (const auto at = find([](const Line& one) { return one.kind == Kind::item; })) return *at;

        return 0;
    }

    // Opens the choices of the item under the cursor when it waits for a decision, and closes those
    // of an item the cursor left; the list is rebuilt only when that changes something.
    void followed() {
        if (settling) return;

        const std::optional<Line> line = current();

        std::optional<std::size_t> now = opened;

        // On the new library its layouts open, as the choices of an item do.
        const bool library = line && (line->kind == Kind::library || line->kind == Kind::layout);
        const bool lay = library && phase == Phase::choosing;

        if (!line || line->kind == Kind::group || library) now.reset();
        else if (line->item != opened) now = line->group == Group::decide && choosy(line->item) ? std::optional{line->item} : std::nullopt;

        if (now != opened || lay != laying) {
            opened = now;
            laying = lay;
            built(line);
            shown();
        }

        widen();
        told();
    }

    // Scrolls the list so that the choices of the opened item stand in view below it, as far as
    // they fit, with the cursor where it was.
    void shown() {
        const std::optional<std::size_t> at = table->which();

        if ((!opened && !laying) || !at) return;

        std::optional<std::size_t> last;

        for (std::size_t one = 0; one < lines.size(); ++one)
            if ((opened && lines[one].kind == Kind::choice && lines[one].item == *opened) || (laying && lines[one].kind == Kind::layout))
                last = one;

        if (!last) return;

        const bool was = settling;

        settling = true;
        table->which(*last);
        table->which(*at);
        settling = was;
    }

    // Asks every source at once about the opened item when the plan's list may be partial: the
    // sources are asked in turn while planning, and the asking stops once a candidate decides. The
    // answers join the list the window offers; an item decided meanwhile keeps its own.
    void widen() {
        if (!opened || !searchable() || seeking || widened.contains(*opened)) return;

        const shelf::Placement& one = plan.placements[*opened];

        if (one.twin || one.rival || !one.chosen || one.confirmed) return;

        const std::size_t item = *opened;

        widened.insert(item);
        sought = item;

        seeking.emplace(shelf::sought(*search, wanted_for(one))
                            .here()
                            .then([this, alive = std::weak_ptr<int>{life}, item](std::vector<shelf::Ranked> got) {
                                if (alive.expired()) return;

                                found[item] = shelf::joined(offered(item), std::move(got), *search);
                                seeking.reset();
                                sought.reset();

                                built(current());
                                told();
                            })
                            .fail([this, alive = std::weak_ptr<int>{life}](const std::exception& why) {
                                if (alive.expired() || cancelled(why)) return;

                                about->text(troubled(why, Lang::instance()));
                                seeking.reset();
                                sought.reset();
                            }));

        seeking->start();
    }

    // The candidate whose details belong in the pane: the one under the cursor, or the one the item
    // under the cursor follows.
    [[nodiscard]] const shelf::Candidate* outlined_one() const {
        const std::optional<Line> line = current();

        if (!line || line->kind == Kind::group || line->kind == Kind::library || line->kind == Kind::layout) return nullptr;

        if (line->kind == Kind::choice && line->pick == Pick::candidate) return &offered(line->item)[line->index].candidate;

        const shelf::Placement& one = plan.placements[line->item];

        if (one.chosen && *one.chosen < one.candidates.size()) return &one.candidates[*one.chosen].candidate;

        return nullptr;
    }

    // Fills the pane below the list for the line under the cursor: what a group means, what an item
    // is and how that is known (for a candidate: which one and from where), the details of its
    // candidate, and what happens to it, its destination in full and its NFO. One long line would
    // lose its end at eighty columns.
    void told() {
        const Lang& said = Lang::instance();
        const std::optional<Line> line = current();

        if (!line) {
            about->text(" ");
            story->text(" ");
            outcome->text(" ");
            poster->clear();

            return;
        }

        if (line->kind == Kind::group) {
            about->text(meant(plan, line->group));
            story->text(" ");
            outcome->text(" ");
            poster->clear();

            return;
        }

        // The new library: what became of the folder, and what a layout among its choices does.
        if (line->kind == Kind::library || line->kind == Kind::layout) {
            about->text(said.get("plan", "library", "about"));
            story->text(" ");
            poster->clear();

            if (line->kind == Kind::library) {
                outcome->text(" ");

                return;
            }

            const shelf::Layout one = layouts[line->index];
            const std::string laid = said.get("layout", std::string{shelf::convention(one).name});

            outcome->text(filled(said.get("plan", "library", one == plan.library.layout ? "kept" : "again"), {laid}));

            return;
        }

        const shelf::Placement& one = plan.placements[line->item];

        if (line->kind == Kind::choice && line->pick == Pick::candidate) {
            const shelf::Candidate& candidate = offered(line->item)[line->index].candidate;

            about->text(filled(said.get("plan", "matched"), {named(candidate), whence_of(candidate, said)}));
        } else {
            about->text(described(one, plan, said));
        }

        outlined_now();
        pictured_now();
        outcome->text(fated(line->item));
    }

    // Whether the pane has room for a poster: the plan can have pictures, and the screen is tall
    // enough. The screen, not the room a question about the size brings, because the window is
    // asked with smaller rooms when it paints, and the pane must keep its height between the two.
    [[nodiscard]] bool roomy() const {
        if (!pictorial) return false;

        const talcite::ui::Root* top = owner->root();

        return top != nullptr && top->area().size.high >= poster_screen;
    }

    // The rows of the pane under the list: the item, the outline and the outcome, or the poster's
    // height when it has room.
    [[nodiscard]] int pane_rows() const { return roomy() ? thumbnail.high : 2 + outline_rows; }

    // The poster of the candidate in the pane, as the details: from the window's cache at once, and
    // without it, for a candidate among the choices, a question to its source; the pool checks and
    // decodes the bytes. The poster shows if the cursor still asks for that candidate. One that
    // cannot be had leaves the room empty: the details beside it say what the candidate is.
    void pictured_now() {
        const shelf::Candidate* one = roomy() ? outlined_one() : nullptr;

        if (one == nullptr) {
            poster->clear();

            return;
        }

        const std::string key = keyed(*one);

        if (const auto at = figures.find(key); at != figures.end()) {
            poster->hold(at->second);

            return;
        }

        poster->clear();

        const std::optional<Line> line = current();

        if (!line || line->kind != Kind::choice || painting == key || figureless.contains(key) || !shelf::picturable(*search, *one))
            return;

        painting = key;

        const talcite::Seam<talcite::ImageProvider> seam = images;

        picturing.emplace(shelf::posted(*search, *one)
                              .then([seam](talcite::Bytes got) {
                                  (void)shelf::proven(got, seam);

                                  return talcite::figured(std::move(got), seam);
                              })
                              .here()
                              .then([this, alive = std::weak_ptr<int>{life}, key](talcite::Figure figure) {
                                  if (alive.expired()) return;

                                  figures.emplace(key, std::move(figure));

                                  if (painting == key) painting.reset();

                                  const shelf::Candidate* now = roomy() ? outlined_one() : nullptr;

                                  if (now != nullptr && keyed(*now) == key) poster->hold(figures.at(key));
                              })
                              .fail([this, alive = std::weak_ptr<int>{life}, key](const std::exception& why) {
                                  if (alive.expired() || cancelled(why)) return;

                                  figureless.insert(key);

                                  if (painting == key) painting.reset();
                              }));

        picturing->start();
    }

    // The details of the candidate in the pane: from the window's cache at once, and without it,
    // for a candidate among the choices, a question to the candidate's source. The answer is shown
    // if the cursor still asks for that candidate; otherwise it waits in the cache for the cursor to
    // come back.
    void outlined_now() {
        const Lang& said = Lang::instance();
        const shelf::Candidate* one = outlined_one();

        if (one == nullptr || !search) {
            story->text(sought && opened == sought ? said.get("candidates", "widening") : std::string{" "});

            return;
        }

        const std::string key = keyed(*one);

        if (const auto at = details.find(key); at != details.end()) {
            story->text(outlined(at->second, *search, said));

            return;
        }

        // The source is asked only for a candidate the cursor stands on among the choices: walking
        // over ready items costs no questions.
        const std::optional<Line> line = current();

        if (search->sources.empty() || !line || line->kind != Kind::choice) {
            story->text(" ");

            return;
        }

        story->text(said.get("candidates", "fetching"));

        if (fetching == key) return;

        fetching = key;

        detailing.emplace(shelf::detailed(*search, *one)
                              .here()
                              .then([this, alive = std::weak_ptr<int>{life}, key](shelf::Candidate got) {
                                  if (alive.expired()) return;

                                  details[key] = std::move(got);
                                  fetching.reset();

                                  // The direction joins the candidate's row too.
                                  built(current());

                                  if (const shelf::Candidate* now = outlined_one(); now != nullptr && keyed(*now) == key)
                                      story->text(outlined(details[key], *search, Lang::instance()));
                              })
                              .fail([this, alive = std::weak_ptr<int>{life}, key](const std::exception& why) {
                                  if (alive.expired() || cancelled(why)) return;

                                  fetching.reset();

                                  if (const shelf::Candidate* now = outlined_one(); now != nullptr && keyed(*now) == key)
                                      story->text(troubled(why, Lang::instance()));
                              }));

        detailing->start();
    }

    // What happens to an item, for the last line of the pane: another version beside the old file or
    // in its place, a copy to the trash, the destination in full (the row may have cut it), and the
    // item's NFO.
    [[nodiscard]] std::string fated(std::size_t item) const {
        const Lang& said = Lang::instance();
        const shelf::Placement& one = plan.placements[item];

        // Nothing happens to an unticked item: it stays where it is, or outside when dropped.
        if (choosing_kind() && tickable(item) && !ticked[item])
            return said.get("plan", "row", plan.cause == shelf::Cause::drop ? "outside" : "stays");

        std::string made;

        if (one.rival && ticked[item])
            made = one.rivalry == shelf::Rivalry::replace ? filled(said.get("plan", "rival", "replace"), {spelled(*one.rival)})
                                                          : filled(said.get("plan", "rival", "version"), {spelled(*one.rival), video_of(one)});

        if (one.twin && plan.cause == shelf::Cause::tidy && ticked[item]) made = said.get("plan", "choice", "bin");

        // The destination is that of the item's first move, in full: for a loose film the file in
        // its new folder.
        if (choosing_kind() && one.standing != shelf::Standing::clashing && !one.rival && !one.twin)
            for (const talcite::ui::DiffRow& row : files(item))
                if (row.right.has_value() && !row.right->text.empty()) {
                    // A drop brings the thing from outside, so the same name on both sides is still
                    // a journey; when tidying it means the item stays.
                    if (plan.cause == shelf::Cause::drop || !row.left.has_value() || row.left->text != row.right->text)
                        made = filled(said.get("plan", "target"), {row.right->text});

                    break;
                }

        // An NFO from the source's description, new or filled in. A series has as many as it has
        // episodes, so it gives counts.
        if (choosing_kind()) {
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

    // The number of ticked items on the carry-out button, with the decisions still waiting, and the
    // button enabled only when something is ticked. Outside the choosing there is no such button.
    void counted() {
        if (!carry) return;

        const Lang& said = Lang::instance();

        std::size_t many = 0;
        std::size_t waiting = 0;

        for (std::size_t at = 0; at < plan.placements.size(); ++at) {
            if (ticked[at]) ++many;

            if (!ticked[at] && !settled[at] && grouped(plan.placements[at]) == Group::decide) ++waiting;
        }

        std::string text = filled(said.get(branch(plan.cause), "carry", "text"), {std::to_string(many)});

        if (waiting > 0) text += filled(said.counted(waiting, "plan", "waiting"), {std::to_string(waiting)});

        carry->text(text);
        carry->enabled(many > 0);
    }

    // The list, the button and the pane after a change of state, the cursor on `aim`.
    void refreshed(std::optional<Line> aim) {
        built(aim);
        counted();
        told();
    }

    // Ticks or unticks an item, as a decision taken.
    void toggled(std::size_t item) {
        if (!tickable(item)) return;

        ticked[item] = !ticked[item];
        settled[item] = true;

        refreshed(current());
    }

    // Takes a choice: a candidate or none of them computes the plan anew on the pool (with the
    // series' years and episode titles from the source), another version is placed anew; a copy and
    // a skip only tick or untick. The search opens the fields for another title.
    void take(const Line& line) {
        if (choosing) return;

        const std::size_t item = line.item;

        switch (line.pick) {
            case Pick::search: opened_search(item); return;
            case Pick::keep:
            case Pick::skip:
                ticked[item] = false;
                settled[item] = true;
                refreshed(line);
                return;
            case Pick::bin:
                ticked[item] = true;
                settled[item] = true;
                refreshed(line);
                return;
            case Pick::version:
            case Pick::replace: {
                const shelf::Rivalry how = line.pick == Pick::replace ? shelf::Rivalry::replace : shelf::Rivalry::version;

                recomputed(shelf::rivaled(plan, item, how), item, true, line);
                return;
            }
            case Pick::candidate:
            case Pick::none: break;
        }

        shelf::Plan given = plan;

        given.placements[item].candidates = offered(item);

        const std::optional<std::size_t> candidate = line.pick == Pick::candidate ? std::optional{line.index} : std::nullopt;
        const shelf::Search kept = search.value_or(shelf::Search{});

        recomputed(shelf::chosen(std::move(given), item, candidate).then([kept](shelf::Plan made) {
            return shelf::aired(std::move(made), kept, codecs::json());
        }),
                   item, candidate.has_value(), candidate ? Line{Kind::choice, line.group, item, Pick::candidate, *candidate} : line);
    }

    // Waits for a plan computed anew on the pool after a choice about `item`, then ticks the item or
    // not (never a clash), counts it as decided, drops the list found for it (the plan has it now) and shows the
    // list again with the cursor on `aim`.
    void recomputed(talcite::Promise<shelf::Plan> made, std::size_t item, bool tick, Line aim) {
        choosing.emplace(std::move(made)
                             .here()
                             .then([this, alive = std::weak_ptr<int>{life}, item, tick, aim](shelf::Plan got) {
                                 if (alive.expired()) return;

                                 plan = std::move(got);

                                 // A choice whose target turns out taken is a clash: nothing to tick.
                                 ticked[item] = tick && tickable(item);
                                 settled[item] = true;
                                 found.erase(item);
                                 refreshed(aim);
                                 choosing.reset();
                             })
                             .fail([this, alive = std::weak_ptr<int>{life}](const std::exception& why) {
                                 if (alive.expired() || cancelled(why)) return;

                                 about->text(why.what());
                                 choosing.reset();
                             }));

        choosing->start();
    }

    // Opens the fields for another title under the list, filled with what the item is known as, and
    // puts the cursor in the title.
    void opened_search(std::size_t item) {
        if (!searchable() || !choosing_kind()) return;

        const shelf::Identity wanted = wanted_for(plan.placements[item]);

        searching = item;
        title->text(wanted.title);
        year->text(wanted.years.from ? std::to_string(*wanted.years.from) : std::string{});

        if (!slot->children().contains(seeker.get())) slot->children().add(seeker);

        title->focus();
    }

    // Closes the fields for another title and gives the list the cursor back.
    void closed_search() {
        searching.reset();

        if (slot->children().contains(seeker.get())) (void)slot->children().remove(seeker.get());

        table->focus();
    }

    // Searches for another title from the fields, the kind from what the item is known as. A year
    // that is not a number stops the search with a sentence; an empty one means no year. The answer
    // becomes the list the item offers, and the cursor goes to its first candidate; nothing found
    // leaves the list as it was, with a sentence.
    void searched() {
        if (!searching) return;

        // A search started by hand takes the place of one still on its way (asking every source, or
        // an earlier title).
        seeking.reset();
        sought.reset();

        const Lang& said = Lang::instance();
        const std::size_t item = *searching;

        shelf::Identity asked;

        asked.kind = wanted_for(plan.placements[item]).kind;
        asked.title = title->text();

        if (const std::string& text = year->text(); !text.empty()) {
            int number = 0;

            const auto [end, why] = std::from_chars(text.data(), text.data() + text.size(), number);

            if (why != std::errc{} || end != text.data() + text.size()) {
                about->text(said.get("candidates", "badyear"));

                return;
            }

            asked.years.from = number;
        }

        about->text(said.get("candidates", "searching"));
        sought = item;

        seeking.emplace(shelf::sought(*search, asked)
                            .here()
                            .then([this, alive = std::weak_ptr<int>{life}, item](std::vector<shelf::Ranked> got) {
                                if (alive.expired()) return;

                                // Nothing found leaves the item's choices as they were.
                                const bool empty = got.empty();

                                if (!empty) found[item] = std::move(got);

                                seeking.reset();
                                sought.reset();
                                closed_search();

                                const Group group = grouped(plan.placements[item]);

                                opened = item;
                                refreshed(empty ? Line{Kind::item, group, item} : Line{Kind::choice, group, item, Pick::candidate, 0});

                                if (empty) about->text(Lang::instance().get("candidates", "empty"));
                            })
                            .fail([this, alive = std::weak_ptr<int>{life}](const std::exception& why) {
                                if (alive.expired() || cancelled(why)) return;

                                about->text(troubled(why, Lang::instance()));
                                seeking.reset();
                                sought.reset();
                            }));

        seeking->start();
    }

    // The group a line belongs to.
    Grouping& grouping_of(Group group) {
        return *std::find_if(groupings.begin(), groupings.end(), [group](const Grouping& each) { return each.group == group; });
    }

    // Opens or closes a group; the in-order group is only a count.
    void folded(Group group, bool open) {
        Grouping& mine = grouping_of(group);

        if (group == Group::tidy || mine.open == open) return;

        mine.open = open;

        refreshed(Line{Kind::group, group});
    }

    // Ticks or unticks every box of a group.
    void all_of(Group group, bool tick) {
        bool changed = false;

        for (const std::size_t item : grouping_of(group).items)
            if (tickable(item) && ticked[item] != tick) {
                ticked[item] = tick;
                changed = true;
            }

        if (changed) refreshed(current());
    }

    // The cursor to the next group heading below, or the previous one above (and from inside a
    // group, its own heading first).
    void leapt(bool down) {
        const std::optional<std::size_t> at = table->which();

        if (!at) return;

        if (down) {
            for (std::size_t one = *at + 1; one < lines.size(); ++one)
                if (lines[one].kind == Kind::group) {
                    table->which(one);

                    return;
                }

            return;
        }

        for (std::size_t one = *at; one > 0; --one)
            if (lines[one - 1].kind == Kind::group) {
                table->which(one - 1);

                return;
            }
    }

    // The keys of the list. Space ticks an item or takes a choice, Enter takes a choice or goes to an
    // item's choices, the arrows fold and unfold, `/` searches another title, `+` and `-` tick and
    // untick a whole group, Ctrl with an arrow leaps between groups.
    bool keyed_in(const talcite::ui::KeyEvent& what) {
        const std::optional<Line> line = current();

        if (!line) return false;

        // Outside the choosing the list only shows: the arrows walk and fold, nothing is ticked or
        // chosen; the letters of the buttons still reach them.
        if (phase != Phase::choosing) {
            const char32_t letter = what.key().letter();

            if (what.key().code() == talcite::ui::Code::enter || letter == U' ' || letter == U'/' || letter == U'+' || letter == U'-')
                return true;

            if (what.key().code() != talcite::ui::Code::left && what.key().code() != talcite::ui::Code::right) return false;
        }

        // On the new library and its layouts: Enter and Space take the layout at the cursor, and the
        // keys of the items do nothing.
        if ((line->kind == Kind::library || line->kind == Kind::layout) && !what.mods().ctrl && !what.mods().alt) {
            const char32_t letter = what.key().letter();

            if (what.key().code() == talcite::ui::Code::enter || letter == U' ') {
                entered(*line);

                return true;
            }

            if (what.key().code() == talcite::ui::Code::left || what.key().code() == talcite::ui::Code::right || letter == U'/' ||
                letter == U'+' || letter == U'-')
                return true;

            return false;
        }

        if (what.mods().ctrl) {
            if (what.key().code() == talcite::ui::Code::down || what.key().code() == talcite::ui::Code::up) {
                leapt(what.key().code() == talcite::ui::Code::down);

                return true;
            }

            return false;
        }

        if (what.mods().alt) return false;

        switch (what.key().code()) {
            case talcite::ui::Code::enter: entered(*line); return true;
            case talcite::ui::Code::right:
                if (line->kind == Kind::group) folded(line->group, true);
                else if (!unfolded.contains(line->item) && !files(line->item).empty()) {
                    unfolded.insert(line->item);
                    refreshed(Line{Kind::item, line->group, line->item});
                }

                return true;
            case talcite::ui::Code::left:
                if (line->kind == Kind::group) folded(line->group, false);
                else if (unfolded.contains(line->item)) {
                    unfolded.erase(line->item);
                    refreshed(Line{Kind::item, line->group, line->item});
                } else if (line->kind != Kind::item) {
                    table->which(placed(Line{Kind::item, line->group, line->item}));
                }

                return true;
            default: break;
        }

        const char32_t letter = what.key().letter();

        if (letter == U' ') {
            if (line->kind == Kind::group) folded(line->group, !grouping_of(line->group).open);
            else if (line->kind == Kind::choice) take(*line);
            else toggled(line->item);

            return true;
        }

        if (letter == U'+' || letter == U'-') {
            all_of(line->group, letter == U'+');

            return true;
        }

        if (letter == U'/') {
            if (line->kind != Kind::group && choosy(line->item) && !plan.placements[line->item].twin && !plan.placements[line->item].rival)
                opened_search(line->item);

            return true;
        }

        return false;
    }

    // Enter: a choice is taken; on an item that has choices the cursor goes to the one it follows,
    // or the first, opening them when the item is not waiting for a decision; on a heading the
    // group opens or closes.
    void entered(const Line& line) {
        if (phase != Phase::choosing && line.kind != Kind::group) return;

        // On the new library the cursor goes to its present layout; a layout other than the present
        // one is announced (`LaidEvent`) for the caller to found the library anew and plan again.
        if (line.kind == Kind::library) {
            const auto at = std::find(layouts.begin(), layouts.end(), plan.library.layout);

            refreshed(Line{Kind::layout, Group::decide, 0, Pick::candidate, static_cast<std::size_t>(at - layouts.begin())});

            return;
        }

        if (line.kind == Kind::layout) {
            if (layouts[line.index] == plan.library.layout) return;

            LaidEvent what{layouts[line.index]};

            (void)owner->trigger(what);

            return;
        }

        if (line.kind == Kind::group) {
            folded(line.group, !grouping_of(line.group).open);

            return;
        }

        if (line.kind == Kind::choice) {
            take(line);

            return;
        }

        if (!choosy(line.item)) return;

        opened = line.item;

        const std::vector<Line> all = choices(line.item);

        Line aim = all.front();

        for (const Line& one : all)
            if (taken(one)) aim = one;

        built(aim);
        shown();
        widen();
        told();
    }

    // Takes a plan to show: its items into their groups, the certain ones ticked (a drop ticks
    // everything it can land as it is, but not another version of a film the library has), the
    // choices the match cache remembers as taken, the sources' problems above the list, and the
    // poster box when some candidate has a picture. What was found, opened or unfolded for an
    // earlier plan goes.
    void planted(shelf::Plan made) {
        const Lang& said = Lang::instance();

        plan = std::move(made);

        const std::size_t many = plan.placements.size();

        ticked.assign(many, false);
        settled.assign(many, false);
        groupings.clear();
        found.clear();
        widened.clear();
        unfolded.clear();
        opened.reset();

        for (const Group group : groups) groupings.push_back(Grouping{group, {}, true});

        for (std::size_t at = 0; at < many; ++at) {
            const shelf::Placement& one = plan.placements[at];
            const Group group = grouped(one);

            grouping_of(group).items.push_back(at);

            ticked[at] = group == Group::ready || (plan.cause == shelf::Cause::drop && tickable(at) && !one.rival);

            // For another version or a copy the question is another one, still open.
            settled[at] = one.confirmed && !one.candidates.empty() && !one.rival && !one.twin;
        }

        // What waits for a decision is open; what is ready is open only when nothing waits, since
        // then it is all there is to look at. What is unknown opens only when dropping, where it
        // lands as it is; the clashes and the copies the library already holds stand open, since
        // they are few and say why something does not happen.
        const bool waiting = !grouping_of(Group::decide).items.empty();

        grouping_of(Group::ready).open = !waiting;
        grouping_of(Group::unknown).open = plan.cause == shelf::Cause::drop;

        // A problem with a source stands above the list, wrapped: the column gives the list what is
        // left.
        troubles->children().clear();

        if (!plan.hitches.empty()) {
            const auto hitch = std::make_shared<talcite::ui::Span>(hitched(plan.hitches, said));

            hitch->role("twa.hint");
            hitch->wrapped(true);

            troubles->children().add(hitch);
        }

        // Posters and album covers, on request, for the ticked items that follow a candidate with a
        // picture: when tidying or dropping with sources and some candidate in the plan has one,
        // even one not chosen, because the person may still choose it.
        const bool postered = searchable() && choosing_kind() &&
                              std::any_of(plan.placements.begin(), plan.placements.end(), [this](const shelf::Placement& one) {
                                  return std::any_of(one.candidates.begin(), one.candidates.end(), [this](const shelf::Ranked& each) {
                                      return shelf::picturable(*search, each.candidate);
                                  });
                              });

        pictures->children().clear();
        posters.reset();
        pictorial = postered && images.bound();

        if (postered) {
            const char* words = plan.library.realm == shelf::Realm::music ? "covers" : "posters";

            posters = std::make_shared<talcite::ui::Tick>(said.get("plan", words, "text"));

            if (std::size_t at = 0; !said.get("plan", words, "key").empty())
                posters->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("plan", words, "key"), at)});

            pictures->children().add(posters);
        }
    }

    // The bar of a phase above the list: the counts of the tally under the `Lang` key (`after`
    // once `over` is set), and the bar itself.
    void barred(const char* key, std::shared_ptr<const std::atomic<bool>> over, std::string after) {
        banner->children().clear();
        banner->children().add(std::make_shared<Counted>(tally, key, std::move(over), std::move(after)));
        banner->children().add(std::make_shared<Tallied>(50, tally));
    }

    // Abort as the only button while the sources answer or the plan is carried out: the tally stops
    // after what is under way, and what came stays.
    void aborting() {
        const Lang& said = Lang::instance();

        owner->buttons().clear();
        carry.reset();

        const auto halt = owner->buttons().add(said.get("dialog", "abort", "text"));

        if (std::size_t at = 0; !said.get("dialog", "abort", "key").empty())
            halt->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("dialog", "abort", "key"), at)});

        (void)halt->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            if (tally) tally->halt();

            return true;
        });

        // The focus may have stood on a button that is gone; in the window it goes to the list.
        if (owner->root() != nullptr) table->focus();
    }

    // The buttons of the choosing: carry out (counting the ticked ones and what still waits), the
    // report, and Cancel. Carry out hands over the ticked items as certain; a window that stays
    // announces the choice and waits for the run, any other closes.
    void armed() {
        const Lang& said = Lang::instance();
        PlanDialog& self = *owner;

        self.buttons().clear();

        carry = self.buttons().add(std::string{});

        const auto report = self.buttons().add(said.get("plan", "report", "text"));
        const auto cancel = self.buttons().add(said.get("dialog", "cancel", "text"));

        for (const auto& [button, part, key] :
             {std::tuple{carry, branch(plan.cause), "carry"}, std::tuple{report, "plan", "report"}, std::tuple{cancel, "dialog", "cancel"}}) {
            std::size_t at = 0;

            const std::string& letter = said.get(part, key, "key");

            if (!letter.empty()) button->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});
        }

        carry->primary(true);

        // The report goes to .twa/reports in the library root, under the date and time, next to
        // the history twa keeps there anyway, without asking for a place. It is written on the
        // pool; the first line of the pane says where it lies. The promise is released in the last
        // link, not in `finally`, because that link itself belongs to the promise being released.
        (void)report->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            if (reporting) return true;

            const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
            const std::string stamp = compacted(cells::localized(now));
            const std::filesystem::path folder = plan.library.root / ".twa" / "reports";
            const std::filesystem::path where = folder / talcite::fs::from_string("plan-" + stamp + ".txt");
            const std::string text = reported(plan);

            reporting.emplace(talcite::fs::make_folder(folder)
                                  .then([where, text] { return talcite::fs::write(where, talcite::bytes(text)); })
                                  .here()
                                  .then([this, alive = std::weak_ptr<int>{life}, where] {
                                      if (alive.expired()) return;

                                      about->text(filled(Lang::instance().get("plan", "report", "saved"), {spelled(where)}));
                                      reporting.reset();
                                  })
                                  .fail([this, alive = std::weak_ptr<int>{life}](const std::exception& why) {
                                      if (alive.expired() || cancelled(why)) return;

                                      about->text(filled(Lang::instance().get("plan", "report", "failed"), {why.what()}));
                                      reporting.reset();
                                  }));

            reporting->start();

            return true;
        });

        (void)carry->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            PlanDialog& window = *owner;
            const auto held = window.shared_from_this();

            // A choice still being computed has not reached the plan yet: carrying out now would
            // leave it out.
            if (choosing) return true;

            shelf::Plan made = plan;

            made.placements.clear();
            made.clashes.clear();

            for (std::size_t at = 0; at < plan.placements.size(); ++at) {
                if (!ticked[at]) continue;

                shelf::Placement one = plan.placements[at];

                one.standing = shelf::Standing::certain;
                one.pictured = posters && posters->ticked() && search && one.chosen && *one.chosen < one.candidates.size() &&
                               shelf::picturable(*search, one.candidates[*one.chosen].candidate);

                made.placements.push_back(std::move(one));
            }

            chosen = std::move(made);

            if (!staying) {
                window.close();

                return true;
            }

            // Until the run shows its bar the window is already past the choosing: a second press,
            // or a key in the list, would start or change a run that is on its way.
            phase = Phase::running;
            carry->enabled(false);

            ChosenEvent what;

            (void)window.trigger(what);

            return true;
        });

        (void)cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            PlanDialog& window = *owner;
            const auto held = window.shared_from_this();

            window.close();

            return true;
        });
    }
};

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

// Builds the window: the sources' problems above the list, then the progress or the result, the
// list in its groups, the fields for another title while they are in use, the pane and the line of
// keys below it, the poster box, and the buttons of the phase.
PlanDialog::PlanDialog(shelf::Plan plan, std::optional<shelf::Search> search,
                       talcite::Seam<talcite::ImageProvider> images)
    : talcite::ui::Form(filled(Lang::instance().get("plan", "title"), {spelled(plan.library.root.filename())})),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.owner = this;
    kept.search = std::move(search);
    kept.images = std::move(images);
    kept.plan.cause = plan.cause;

    kept.table = std::make_shared<talcite::ui::Table>(talcite::ui::TableShape{true, true});
    kept.table->role("twa.table");

    // The badge column is as wide as the longest word of confidence or its heading, with a cell on
    // each side, so the colored badge reads as a badge. Undo and redo recognize nothing and have no
    // such column.
    std::vector<talcite::ui::TableColumn> columns{talcite::ui::TableColumn{said.get("plan", "before"), 0, talcite::ui::Justify::left},
                                                  talcite::ui::TableColumn{said.get(branch(kept.plan.cause), "after"), 0, talcite::ui::Justify::left}};

    if (kept.choosing_kind()) {
        int badge = talcite::measured(said.get("plan", "confidence", "title")).wide;

        for (const shelf::Confidence level : {shelf::Confidence::full, shelf::Confidence::high, shelf::Confidence::medium,
                                              shelf::Confidence::low, shelf::Confidence::minimal})
            badge = std::max(badge, talcite::measured(said.get("plan", "confidence", confident(level))).wide + 2);

        columns.push_back(talcite::ui::TableColumn{said.get("plan", "confidence", "title"), badge, talcite::ui::Justify::center});
    }

    kept.table->columns(std::move(columns));

    kept.about = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.about->role("twa.hint");
    kept.story = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.story->role("twa.hint");
    kept.story->wrapped(true);
    kept.outcome = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.outcome->role("twa.hint");
    kept.legend = std::make_shared<talcite::ui::Span>(
        said.get("plan", "keys", kept.choosing_kind() && kept.searchable() ? "full" : kept.choosing_kind() ? "chosen" : "plain"));
    kept.legend->role("twa.hint");

    kept.title = std::make_shared<talcite::ui::Field>(lettering);
    kept.year = std::make_shared<talcite::ui::Field>(yearly);
    kept.seeker = std::make_shared<talcite::ui::Row>(1);
    kept.seeker->children().add(std::make_shared<talcite::ui::Span>(said.get("candidates", "wanted")));
    kept.seeker->children().add(kept.title);
    kept.seeker->children().add(std::make_shared<talcite::ui::Span>(said.get("candidates", "year")));
    kept.seeker->children().add(kept.year);
    kept.slot = std::make_shared<talcite::ui::Column>();

    kept.troubles = std::make_shared<talcite::ui::Column>();
    kept.banner = std::make_shared<talcite::ui::Column>();
    kept.pictures = std::make_shared<talcite::ui::Column>();

    // The window is as tall as the list, but not taller than the room (`spare` has taken the menu and
    // key bar rows from it): a row for the column titles and a row for each line. The wish must give
    // the same answer when asked for the size and when painting (`Footed` in talcite), so it
    // subtracts only what stands below the list in the same column; otherwise every question would
    // subtract from a smaller room, and the excess would go into empty rows by the buttons.
    const Held* mine = &kept;

    const auto box = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        const int below = 1 + mine->pane_rows() + (mine->posters ? 1 : 0) + (mine->searching ? 1 : 0);
        const int rows = 1 + mine->steady + mine->reach;
        const int most = std::max(room.high - below, 0);

        return talcite::ui::Size{room.wide, std::min(std::max(rows, plan_least), most)};
    });

    box->children().add(kept.table);

    // The progress or the result above the list takes its rows only in those phases, as many as
    // its lines need at the width of the window.
    const auto banner = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        return talcite::ui::Size{room.wide, mine->banner->wants(room).high};
    });

    banner->children().add(kept.banner);

    // The outline of a candidate takes its rows always, so the window does not jump as the cursor
    // goes from a candidate with a long outline to an item without one; beside a poster it gets the
    // rows the poster leaves.
    const auto telling = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        return talcite::ui::Size{room.wide, std::min(mine->pane_rows() - 2, room.high)};
    });

    telling->children().add(kept.story);

    // The pane: the poster, when there is one, to the left of the item, the outline and the
    // outcome, which take the rest of the width. An empty image asks for no room.
    kept.poster = std::make_shared<talcite::ui::Image>();
    kept.poster->role("twa.image");

    const auto framed = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        return mine->poster->wants({std::min(thumbnail.wide, room.wide), std::min(thumbnail.high, room.high)});
    });

    framed->children().add(kept.poster);

    const auto words = std::make_shared<talcite::ui::Column>();

    words->children().add(kept.about);
    words->children().add(telling);
    words->children().add(kept.outcome);

    const auto beside = std::make_shared<talcite::ui::Row>(1);

    beside->children().add(framed);
    beside->children().add(words);

    const auto pane = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        return talcite::ui::Size{room.wide, std::min(mine->pane_rows(), room.high)};
    });

    pane->children().add(beside);

    // The fields for another title take their row only while they are in use.
    const auto seeking = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        return mine->searching ? talcite::ui::Size{room.wide, std::min(1, room.high)} : talcite::ui::Size{};
    });

    seeking->children().add(kept.slot);

    body()->children().add(kept.troubles);
    body()->children().add(banner);
    body()->children().add(box);
    body()->children().add(seeking);
    body()->children().add(pane);
    body()->children().add(kept.legend);
    body()->children().add(kept.pictures);

    spare(*this);
    helpful(*this, "plan");

    kept.planted(std::move(plan));
    kept.armed();

    // The cursor starts on the first item, in what waits for a decision when anything does; the
    // list shows its top, the first heading in view.
    kept.built(std::nullopt);
    kept.followed();
    kept.table->first(0);
    kept.counted();

    (void)kept.table->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->followed();

        return true;
    });

    (void)kept.table->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) { return kept_->keyed_in(what); });

    // A double click takes what Enter takes.
    (void)kept.table->on<talcite::ui::DoubleClickEvent>([this](talcite::ui::DoubleClickEvent&) {
        if (const std::optional<Line> line = kept_->current()) kept_->entered(*line);

        return true;
    });

    // Enter in a field of the search searches; Esc there closes the search, not the window.
    (void)kept.seeker->on<talcite::ui::SubmitEvent>([this](talcite::ui::SubmitEvent&) {
        kept_->searched();

        return true;
    });

    for (const std::shared_ptr<talcite::ui::Field>& field : {kept.title, kept.year})
        (void)field->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
            if (what.key().code() != talcite::ui::Code::escape) return false;

            kept_->closed_search();

            return true;
        });

    // Esc closes the window while choosing and after the result; while the sources answer or the
    // plan is carried out it is Abort, as in the windows with a bar.
    (void)on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        Held& mine = *kept_;

        if (mine.phase == Phase::matching || mine.phase == Phase::running) {
            if (mine.tally) mine.tally->halt();

            return true;
        }

        const auto held = shared_from_this();

        close();

        return true;
    });
}

PlanDialog::~PlanDialog() = default;

// The plan to carry out: only the ticked items, all as certain; nothing when the window was
// cancelled.
std::optional<shelf::Plan> PlanDialog::chosen() const { return kept_->chosen; }

// The whole plan with the user's choices, for the match cache.
const shelf::Plan& PlanDialog::plan() const { return kept_->plan; }

// The window stays open after Carry out: it announces the choice (`ChosenEvent`) and waits for the
// run to show its progress (`running`) and its result (`finished`).
void PlanDialog::stays() { kept_->staying = true; }

// The plan's library was founded just now by twa from its own guess: it stands as the first row of
// the list, its layouts as its choices, and taking another one is announced (`LaidEvent`).
void PlanDialog::founded() {
    Held& mine = *kept_;

    mine.fresh = true;
    mine.built(mine.current());

    // The cursor may stand on the library itself, when there is no item to start on: its layouts
    // open at once.
    mine.followed();
    mine.table->first(0);
    mine.told();
}

// The sources are being asked: the window shows the plan as it stands, with a bar of the answers
// above it, and Abort; nothing can be chosen until the answers are in (`matched`).
void PlanDialog::matching(std::shared_ptr<shelf::Tally> tally) {
    Held& mine = *kept_;

    mine.phase = Phase::matching;
    mine.tally = std::move(tally);
    mine.barred("matching", nullptr, {});
    mine.aborting();
    mine.refreshed(mine.current());
}

// The plan with the sources' answers: the window shows it anew, and the person chooses.
void PlanDialog::matched(shelf::Plan plan) {
    Held& mine = *kept_;

    mine.phase = Phase::choosing;
    mine.tally.reset();
    mine.banner->children().clear();
    mine.planted(std::move(plan));
    mine.armed();

    // The buttons are new, so the focus, which may have stood on Abort, goes to the list.
    if (root() != nullptr) mine.table->focus();

    mine.built(std::nullopt);
    mine.followed();
    mine.table->first(0);
    mine.counted();
    mine.told();
}

// The choice is being carried out: the bar of the run above the list (descriptions and posters
// first when `over` is not yet set), and Abort.
void PlanDialog::running(std::shared_ptr<shelf::Tally> tally, std::shared_ptr<const std::atomic<bool>> over) {
    Held& mine = *kept_;
    const bool covered = mine.plan.library.realm == shelf::Realm::music;

    mine.phase = Phase::running;
    mine.tally = std::move(tally);
    mine.closed_search();
    mine.barred(covered ? "covering" : "readying", std::move(over), Lang::instance().get(branch(mine.plan.cause), "carrying"));
    mine.aborting();
    mine.refreshed(mine.current());
}

// The result of the run, in the sentences of the message it replaces, and Close; the caller adds
// what follows from it (Undo, Show the rest).
void PlanDialog::finished(std::string said) {
    Held& mine = *kept_;

    mine.phase = Phase::finished;
    mine.tally.reset();
    mine.banner->children().clear();

    const auto told = std::make_shared<talcite::ui::Span>(said);

    told->wrapped(true);
    mine.banner->children().add(told);

    buttons().clear();

    const auto closing = buttons().add(Lang::instance().get("history", "close", "text"));

    if (std::size_t at = 0; !Lang::instance().get("history", "close", "key").empty())
        closing->keys().add(talcite::ui::Key{talcite::utf8::decode(Lang::instance().get("history", "close", "key"), at)});

    closing->primary(true);

    (void)closing->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    });

    // The focus, which may have stood on Abort, goes to Close, so that Enter closes the window.
    if (root() != nullptr) closing->focus();

    mine.refreshed(mine.current());
}

}
