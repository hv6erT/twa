#include "planrows.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/match.hpp"

#include "den.hpp"
#include "recorded.hpp"
#include "serials.hpp"
#include "troubles.hpp"

// The words about plan items shared by the plan window (reviewrows.cpp), the history window and the
// panel's lens: the rows of an item's files, what an item carries along and where it lands, how a
// candidate and its sources are named, the keys of doubts and evidence, what a recognition rests
// on, the marks of the verdicts, and the sentences about the sources' troubles. Pure functions; a
// row is made only when the table fetches it.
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
        case shelf::Doubt::season_guessed: return "season";
        case shelf::Doubt::strays: return "strays";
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
        case shelf::Evidence::release: return "release";
        case shelf::Evidence::tags: return "tags";
    }

    return "name";
}

// What a recognition rests on, in words, each once: "the file name, the NFO file".
std::string grounds(const std::vector<shelf::Evidence>& evidence, const Lang& said) {
    std::string made;

    for (const shelf::Evidence one : evidence) {
        const std::string& word = said.get("plan", "evidence", evidence_key(one));

        if (made.find(word) != std::string::npos) continue;

        if (!made.empty()) made += ", ";

        made += word;
    }

    return made;
}

// The mark of a verdict, as the name of its role in the skin (`twa.state.` and the name), the same
// in the panel's lens and in the rows of the plan window: in order, certain, proposed by a source,
// waiting for the person (a guess, a choice, a copy, another version, a doubt), unknown, clashing.
const char* sign_of(shelf::Verdict one) {
    switch (one) {
        case shelf::Verdict::tidy: return "tidy";
        case shelf::Verdict::certain: return "certain";
        case shelf::Verdict::proposed: return "proposed";
        case shelf::Verdict::guessed:
        case shelf::Verdict::choosing:
        case shelf::Verdict::copy:
        case shelf::Verdict::version:
        case shelf::Verdict::doubted: return "doubtful";
        case shelf::Verdict::unknown: return "unknown";
        case shelf::Verdict::clashing: return "clashing";
    }

    return "unknown";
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
// row "folder -> folder"; subfolders follow from the files. A poster from `incoming` arrives, and
// so does a new NFO when its rows are wanted (`written`).
std::vector<talcite::ui::DiffRow> brought_rows(const shelf::Placement& one, bool written) {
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
        } else if (const auto* wrote = std::get_if<shelf::Wrote>(&step); wrote != nullptr && wrote->fresh && written) {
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

// The row of one of an item's files under it, in a table of `cells` columns: where it lies now and
// where it goes, "(new)" for what arrives and "(to the trash)" for what goes.
talcite::ui::TableRow filed(const talcite::ui::DiffRow& row, std::size_t cells) {
    const Lang& said = Lang::instance();

    talcite::ui::TableRow made{talcite::ui::TableCell{"      " + (row.left ? row.left->text : said.get("plan", "file", "new")), {}},
                               talcite::ui::TableCell{row.right ? row.right->text : said.get("plan", "file", "binned"), {}}};

    made.resize(cells);

    return made;
}

}

// The diff rows of one plan item, built from its steps; used in the plan window and in the preview
// of the history dialog. The first row is the move of the item itself, the move that gives the
// item's "from" and "to"; then the companion files, in the order of the steps. When the item is a
// folder, the steps inside it refer to one of its two places, depending on whether they come before
// or after the folder's move: after it when tidying (plan.cpp, `boxed`), before it when undoing.
// The left side must show what is there now and the right side what will be there at the end, so
// paths are put back under the right folder name on each side. A folder that will vanish (an undone
// creation, a return to the trash) is a row with only the left side, and one taken out of the trash
// a row with only the right side. A file going back outside after F6, or coming in again from
// there, is a row with the library on one side and its place outside on the other. An item without
// a move (unknown) is a single row "stays". A new NFO twa writes has a row only when `written`: a
// history says what was done, while the plan window leaves it out, since every item going to its
// place gets one.
std::vector<talcite::ui::DiffRow> rowed(const shelf::Placement& one, shelf::Cause cause, bool written) {
    // A film the library already holds: what was pointed at, beside the copy that stands there.
    if (one.twin)
        return {talcite::ui::DiffRow{talcite::ui::DiffSide{spelled(one.from.filename()), {}, std::nullopt},
                                     talcite::ui::DiffSide{spelled(*one.twin), {}, std::nullopt}}};

    if (cause == shelf::Cause::drop) return brought_rows(one, written);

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
        } else if (const auto* back = std::get_if<shelf::Returned>(&one.steps[at])) {
            // Undoing F6: the file goes back where it came from, outside the library.
            made.push_back(paired(spelled(back->at), spelled(back->origin)));
        } else if (const auto* in = std::get_if<shelf::Brought>(&one.steps[at])) {
            // Redoing it: the file comes in again from there.
            made.push_back(paired(spelled(in->origin), spelled(in->at)));
        } else if (const auto* wrote = std::get_if<shelf::Wrote>(&one.steps[at]); wrote != nullptr && wrote->fresh && written) {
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

// The row of a line of a history entry: an item as its name before and what became of it, in words
// as for a ready item of the plan window (where it went, what it carried along); a thing changed
// outside twa as its path and what happened to it; a file of an unfolded item as in the plan
// window. `files` are the file rows of the unfolded items.
talcite::ui::TableRow row_of(const Recorded& entry, const std::map<std::size_t, std::vector<talcite::ui::DiffRow>>& files,
                             const EntryLine& line) {
    const Lang& said = Lang::instance();

    if (line.file) {
        const auto kept = files.find(line.item);
        const std::vector<talcite::ui::DiffRow> all = kept != files.end() ? kept->second : entry.files(line.item);

        return *line.file < all.size() ? filed(all[*line.file], 2) : talcite::ui::TableRow{};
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

}
