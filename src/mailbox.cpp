#include "twa/mailbox.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <exception>
#include <set>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/random.hpp"
#include "twa/rewrite.hpp"

#include "den.hpp"

// Synchronized folders, called mailboxes. A mailbox is a directory with a far end and a kind: a
// sending box carries from itself to the far end, a receiving one from the far end to itself, a
// two-way one in both directions. Nothing here runs in the background: whoever wants to know what
// is waiting asks (`surveyed`), and a person decides what goes through (or the "by itself" mode,
// for safe changes on a single computer).
//
// What went through is known to the ledger (`Ledger`), one per mailbox, kept in the program's state
// directory rather than in the person's directories: for each path, the size and change time on
// both sides at the moment of the last synchronization. A change is a difference from the ledger,
// on each side separately, so there is no need to trust the clocks of two computers or compare
// their times with each other. A lost or damaged ledger means comparing from scratch: without a
// ledger nothing looks deleted, so nothing gets deleted.
//
// Carrying out is an ordinary plan with a history (`carried`): bringing in (`Brought`), the old
// version first, and every deletion to the entry's trash (`Trashed`), directories through `Made`.
// Every transfer is thus a history entry on the side it flows to, with undo and a trash, like
// tidying up a library. When that side lies in a library, the entry goes to its history; otherwise
// to the `.twa` of the mailbox end itself. Into a library, a one-way mailbox carries through the
// drop-in plan: recognition, names from the layout, NFO. The screen leads that path, and only the
// ledger stays here (`received`).
namespace twa::mail {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::int64_t version = 1;

using Listed = std::vector<std::map<std::string, std::string>>;

constexpr std::array<std::pair<Kind, std::string_view>, 3> kinds{
    {{Kind::sending, "sending"}, {Kind::receiving, "receiving"}, {Kind::both, "both"}}};

constexpr std::array<std::pair<Mode, std::string_view>, 3> modes{
    {{Mode::own, "own"}, {Mode::asking, "ask"}, {Mode::manual, "manual"}}};

// The enum value for a word in one of the tables above, or nothing when the word is unknown.
template <typename Enum, std::size_t Much>
std::optional<Enum> parsed(const std::array<std::pair<Enum, std::string_view>, Much>& table, std::string_view said) {
    for (const auto& [one, name] : table)
        if (name == said) return one;

    return std::nullopt;
}

// The word for an enum value in one of the tables above; the first word when the value is not
// there.
template <typename Enum, std::size_t Much>
std::string_view named(const std::array<std::pair<Enum, std::string_view>, Much>& table, Enum which) {
    for (const auto& [one, name] : table)
        if (one == which) return name;

    return table.front().second;
}

// The opposite side of a mailbox.
Side other(Side one) { return one == Side::here ? Side::there : Side::here; }

// The root directory of a mailbox on the given side.
const stdfs::path& root_of(const Mailbox& box, Side side) { return side == Side::here ? box.here : box.there; }

// A relative path for the ledger: the stored form, always with forward slashes, as in the history.
std::string spelled(const stdfs::path& relative) {
    std::string made = talcite::fs::stored(relative);

#ifdef _WIN32
    std::replace(made.begin(), made.end(), '\\', '/');
#endif

    return made;
}

// The same file on both sides, or at both moments: the size to the byte, the time within the
// tolerance of the medium. FAT records time every two seconds, and FAT32 shifts everything by an
// hour after a daylight saving change (as in the library inventory).
bool alike(const Stamp& one, const Stamp& two) {
    if (one.size != two.size) return false;

    const auto apart = std::chrono::abs(one.changed - two.changed);

    return apart <= std::chrono::seconds{2} || std::chrono::abs(apart - std::chrono::hours{1}) <= std::chrono::seconds{2};
}

// The same for stamps that may be missing: two missing stamps are alike, one missing is not.
bool alike(const std::optional<Stamp>& one, const std::optional<Stamp>& two) {
    if (!one || !two) return one.has_value() == two.has_value();

    return alike(*one, *two);
}

// The stamp of a path in a listing, or nothing when the listing does not have it.
std::optional<Stamp> stamp_of(const Listing& listing, const stdfs::path& at) {
    const auto found = listing.find(at);

    return found == listing.end() ? std::nullopt : std::optional<Stamp>{found->second.stamp};
}

// Whether the listing marks the path as runnable.
bool runnable_in(const Listing& listing, const stdfs::path& at) {
    const auto found = listing.find(at);

    return found != listing.end() && found->second.runnable;
}

// The stamp of a ledger record on the given side, for changing.
std::optional<Stamp>& side_of(Record& one, Side side) { return side == Side::here ? one.here : one.there; }

// The stamp of a ledger record on the given side.
const std::optional<Stamp>& side_of(const Record& one, Side side) { return side == Side::here ? one.here : one.there; }

// The listing of the given side of a survey.
const Listing& listing_of(const Survey& survey, Side side) { return side == Side::here ? survey.here : survey.there; }

// A temporary file of a talcite copy, .name.XXXXXX.part beside the target. It is in progress, not a
// file of the mailbox.
bool unfinished(const stdfs::path& name) {
    const std::string text = talcite::fs::to_string(name);

    return text.size() > 13 && text.front() == '.' && text.ends_with(".part") && text[text.size() - 12] == '.';
}

// The side a one-way mailbox flows from: here for a sending one, there for a receiving one; nothing
// for a two-way mailbox.
std::optional<Side> source_of(Kind kind) {
    if (kind == Kind::sending) return Side::here;

    if (kind == Kind::receiving) return Side::there;

    return std::nullopt;
}

// A stamp as JSON for the ledger: [size, change time in seconds].
Value stamp_value(const Stamp& one) {
    return Value{Array{Value{static_cast<std::int64_t>(one.size)},
                       Value{static_cast<std::int64_t>(one.changed.time_since_epoch().count())}}};
}

// A stamp read back from the ledger, or nothing when the value does not have that shape.
std::optional<Stamp> stamp_from(const Value* one) {
    if (one == nullptr || one->array() == nullptr || one->array()->size() != 2) return std::nullopt;

    const std::int64_t* size = (*one->array())[0].integer();
    const std::int64_t* changed = (*one->array())[1].integer();

    if (size == nullptr || changed == nullptr || *size < 0) return std::nullopt;

    return Stamp{static_cast<std::uintmax_t>(*size), std::chrono::sys_seconds{std::chrono::seconds{*changed}}};
}

// The ledger file of a mailbox, in the program's post folder.
stdfs::path ledger_file(const Post& post, const Mailbox& box) { return post.folder / (box.name + ".json"); }

// Runs the plans one after another, each on its own side and with its own history, and collects
// their entries.
talcite::Promise<std::vector<shelf::Entry>> one_by_one(std::shared_ptr<std::vector<shelf::Plan>> plans, std::size_t at,
                                                       Post post, std::shared_ptr<shelf::Tally> tally,
                                                       std::shared_ptr<std::vector<shelf::Entry>> made) {
    if (at >= plans->size())
        return talcite::ready(std::vector<shelf::Entry>(*made));

    shelf::Plan plan = (*plans)[at];
    shelf::History history{plan.library.root, post.json};

    return shelf::carried(std::move(history), std::move(plan), tally, {}, post.keep)
        .then([plans, at, post, tally, made](const std::optional<shelf::Entry>& entry) {
            if (entry) made->push_back(*entry);

            return one_by_one(plans, at + 1, post, tally, made);
        });
}

// After moving from a one-way mailbox, the files leave empty directories behind. They are removed,
// deepest first, but never the mailbox end itself and never a directory where something is left.
talcite::Promise<void> emptied(std::shared_ptr<std::vector<stdfs::path>> folders, std::size_t at) {
    if (at >= folders->size()) return talcite::ready();

    const stdfs::path where = (*folders)[at];

    // A directory that is missing or cannot be removed stays, and the next ones go on: `recover`
    // lets the chain continue past a failure.
    return talcite::fs::list(where)
        .then([where](const std::vector<talcite::fs::Entry>& inside) {
            return inside.empty() ? talcite::fs::erase(where) : talcite::ready();
        })
        .recover([](const std::exception&) {})
        .then([folders, at] { return emptied(folders, at + 1); });
}

// Removes the directories emptied by the moved choices, from the deepest up, under `root`.
talcite::Promise<void> pruned(const stdfs::path& root, std::span<const Choice> choices) {
    std::set<stdfs::path, std::greater<>> folders;

    for (const Choice& one : choices)
        for (stdfs::path up = one.at.parent_path(); !up.empty(); up = up.parent_path()) folders.insert(root / up);

    return emptied(std::make_shared<std::vector<stdfs::path>>(folders.begin(), folders.end()), 0);
}

}

// The settings word for a mailbox kind.
std::string_view word(Kind one) { return named(kinds, one); }

// The mailbox kind for a settings word, or nothing when the word is unknown.
std::optional<Kind> kind_named(std::string_view said) { return parsed(kinds, said); }

// The settings word for a mailbox mode.
std::string_view word(Mode one) { return named(modes, one); }

// The mailboxes from the settings: a list of maps, like the libraries. An entry without a name or
// an end, or with a word we do not know, is dropped: a mailbox with half its data would do
// something nobody wanted.
std::vector<Mailbox> mailboxes(const Settings& settings) {
    std::vector<Mailbox> made;

    for (const auto& one : settings.get<Listed>("mailboxes")) {
        const auto field = [&one](const char* key) -> std::optional<std::string> {
            const auto found = one.find(key);

            return found == one.end() ? std::nullopt : std::optional<std::string>{found->second};
        };

        const std::optional<std::string> name = field("name");
        const std::optional<std::string> here = field("here");
        const std::optional<std::string> there = field("there");
        const std::optional<Kind> kind = parsed(kinds, field("kind").value_or(""));
        const std::optional<Mode> mode = parsed(modes, field("mode").value_or(""));

        if (!name || name->empty() || !here || here->empty() || !there || there->empty() || !kind || !mode) continue;

        Mailbox box{.name = *name, .here = talcite::fs::restored(*here), .there = talcite::fs::restored(*there), .kind = *kind, .mode = *mode};

        const std::string media = field("media").value_or("");

        for (std::size_t at = 0; at < media.size();) {
            const std::size_t end = std::min(media.find(',', at), media.size());

            if (const std::optional<shelf::Media> each = shelf::media_named(std::string_view{media}.substr(at, end - at)))
                box.media.push_back(*each);

            at = end + 1;
        }

        box.moving = field("moving").value_or("") == "true" && box.kind != Kind::both;

        made.push_back(std::move(box));
    }

    return made;
}

// Writes the mailboxes to the settings. A list equal to the built-in one resets the key instead,
// and an unchanged list is not written at all.
void set_mailboxes(Settings& settings, const std::vector<Mailbox>& these) {
    Listed made;

    for (const Mailbox& one : these) {
        std::string media;

        for (const shelf::Media each : one.media) {
            if (!media.empty()) media += ',';

            media += shelf::media_word(each);
        }

        made.push_back({{"name", one.name},
                        {"here", talcite::fs::stored(one.here)},
                        {"there", talcite::fs::stored(one.there)},
                        {"kind", std::string{word(one.kind)}},
                        {"mode", std::string{word(one.mode)}},
                        {"media", media},
                        {"moving", one.moving && one.kind != Kind::both ? "true" : "false"}});
    }

    if (made == settings.plain<Listed>("mailboxes")) settings.reset("mailboxes");
    else if (made != settings.get<Listed>("mailboxes")) settings.set("mailboxes", made);
}

// A new mailbox with a random name. The name is the key of the ledger, so two mailboxes with the
// same ends share no state. The "ask" mode, all kinds of files, copying.
Mailbox fresh(stdfs::path here, stdfs::path there, Kind kind) {
    static constexpr char hex[] = "0123456789abcdef";

    std::string name;

    for (const std::byte one : talcite::random(8)) {
        name += hex[std::to_integer<unsigned>(one) >> 4];
        name += hex[std::to_integer<unsigned>(one) & 15];
    }

    return Mailbox{.name = std::move(name), .here = std::move(here), .there = std::move(there), .kind = kind, .mode = Mode::asking};
}

// The mailboxes one of whose ends is this place or lies above it.
std::vector<Mailbox> touching(std::span<const Mailbox> boxes, const stdfs::path& where) {
    std::vector<Mailbox> made;

    const stdfs::path wanted = where.lexically_normal();

    for (const Mailbox& one : boxes) {
        for (const stdfs::path& end : {one.here, one.there}) {
            const stdfs::path relative = wanted.lexically_relative(end.lexically_normal());

            if (!relative.empty() && *relative.begin() != "..") {
                made.push_back(one);

                break;
            }
        }
    }

    return made;
}

// Whether a mailbox of the given kind may carry from the given side.
bool flows(Kind kind, Side from) {
    if (kind == Kind::both) return true;

    return source_of(kind) == from;
}

// A file that runs. The extension is judged by the bytes of the name, not by what the screen shows:
// a character that reverses the writing direction does not change the real extension, only its
// picture. The list covers both systems, because a file from Linux can end up on Windows and the
// other way round. The execute bit from the disk counts too.
bool risky(const stdfs::path& file, bool executable) {
    static constexpr std::array<std::string_view, 30> endings{
        ".exe", ".com", ".bat", ".cmd", ".ps1", ".psm1", ".psd1", ".vbs", ".vbe", ".js",
        ".jse", ".wsf", ".wsh", ".msi", ".msp", ".scr", ".pif", ".lnk", ".cpl", ".hta",
        ".jar", ".reg", ".sh",  ".bash", ".zsh", ".run", ".appimage", ".deb", ".rpm", ".dll"};

    if (executable) return true;

    std::string ending = talcite::fs::to_string(file.extension());

    std::transform(ending.begin(), ending.end(), ending.begin(),
                   [](char one) { return one >= 'A' && one <= 'Z' ? static_cast<char>(one - 'A' + 'a') : one; });

    return std::find(endings.begin(), endings.end(), ending) != endings.end();
}

// A three-way comparison: each side today against the ledger. One side changed, and it may flow:
// new, altered or removed. Both changed, differently: a clash. Both changed the same way: nothing.
// Into a library (the drop-in plan) only the source side counts and nothing is removed.
Survey compared(const Mailbox& box, Ledger ledger, Listing here, Listing there) {
    Survey made;

    made.box = box;
    made.ledger = std::move(ledger);
    made.here = std::move(here);
    made.there = std::move(there);

    std::map<stdfs::path, Record> base;

    for (const Record& one : made.ledger.records) base[one.at] = one;

    std::set<stdfs::path> paths;

    for (const auto& [at, one] : made.here) paths.insert(at);
    for (const auto& [at, one] : made.there) paths.insert(at);
    for (const auto& [at, one] : base) paths.insert(at);

    for (const stdfs::path& at : paths) {
        const Record was = base.count(at) != 0 ? base.at(at) : Record{at, std::nullopt, std::nullopt};
        const std::optional<Stamp> now_here = stamp_of(made.here, at);
        const std::optional<Stamp> now_there = stamp_of(made.there, at);
        const bool risky_here = runnable_in(made.here, at);
        const bool risky_there = runnable_in(made.there, at);

        // The same on both sides: there is nothing to carry, even if the ledger remembers something
        // else (a file brought from a friend's mailbox has the change time it had at the source).
        if (now_here && now_there && alike(*now_here, *now_there)) continue;

        const bool moved_here = !alike(now_here, was.here);
        const bool moved_there = !alike(now_there, was.there);

        if (!moved_here && !moved_there) continue;

        if (moved_here && moved_there) {
            if (!now_here && !now_there) continue;

            if (now_here && now_there && alike(*now_here, *now_there)) continue;

            made.differences.push_back(
                Difference{at, Change::clash, Side::here, now_here, now_there, risky_here || risky_there});

            continue;
        }

        const Side from = moved_here ? Side::here : Side::there;

        if (!flows(box.kind, from)) continue;

        const std::optional<Stamp>& now_from = from == Side::here ? now_here : now_there;
        const std::optional<Stamp>& now_to = from == Side::here ? now_there : now_here;

        Change change = Change::fresh;

        if (!now_from) {
            if (!now_to) continue;

            change = Change::removed;
        } else if (now_to) {
            change = Change::altered;
        }

        made.differences.push_back(
            Difference{at, change, from, now_here, now_there, from == Side::here ? risky_here : risky_there});
    }

    return made;
}

// What goes through without asking (the "by itself" mode): only new and altered files, none that
// run. Removals and clashes always wait for a person.
std::vector<Choice> unasked(const Survey& survey) {
    std::vector<Choice> made;

    for (const Difference& one : survey.differences)
        if ((one.change == Change::fresh || one.change == Change::altered) && !one.risky)
            made.push_back(Choice{one.at, one.from});

    return made;
}

// What the approval window checks at the start: the same as would go through by itself. Removals,
// clashes and files that run are checked by the person.
std::vector<Choice> offered(const Survey& survey) { return unasked(survey); }

// The items for the drop-in plan: directories and files lying directly in the mailbox, in which
// something is waiting. A film with its subtitles and poster is one item, just as with F5 from
// Downloads.
std::vector<stdfs::path> items(const Survey& survey) {
    std::vector<stdfs::path> made;

    // Into a library the library side is not read, and the ledger knows only the source, so there
    // are no removals or clashes here: every difference is something waiting to be dropped in.
    for (const Difference& one : survey.differences) {
        const stdfs::path item = root_of(survey.box, one.from) / *one.at.begin();

        if (std::find(made.begin(), made.end(), item) == made.end()) made.push_back(item);
    }

    return made;
}

// The transfer plans, one for each side something flows to. The steps of an item: the directories
// on the way, the old version to the trash (when the target exists), then the bringing in; a
// removal is the trash alone. When the target side lies in a library, the plan and its history
// belong to the library, and the paths are relative to its root.
std::vector<shelf::Plan> planned(const Survey& survey, std::span<const Choice> choices,
                                 std::span<const shelf::Library> shelves) {
    std::map<stdfs::path, const Difference*> known;

    for (const Difference& one : survey.differences) known[one.at] = &one;

    // One path, one choice: in a clash the first one counts, and the side allowed to flow follows
    // from the kind of the mailbox then too, so a sending box does not overwrite itself with the
    // version from the other side.
    std::vector<Choice> taken;
    std::set<stdfs::path> seen;

    for (const Choice& one : choices)
        if (flows(survey.box.kind, one.from) && seen.insert(one.at).second) taken.push_back(one);

    std::vector<shelf::Plan> made;

    for (const Side target : {Side::there, Side::here}) {
        const stdfs::path& end = root_of(survey.box, target);
        const std::optional<shelf::Library> library = shelf::library(end, shelves);

        shelf::Plan plan;

        plan.library = library ? *library : shelf::Library{.root = end, .layout = shelf::Layout::neutral, .realm = shelf::Realm::film};
        plan.cause = shelf::Cause::sync;

        const stdfs::path root = plan.library.root;
        std::set<stdfs::path> built;

        for (const Choice& choice : taken) {
            const auto found = known.find(choice.at);

            if (found == known.end()) continue;

            const Difference& one = *found->second;

            if (other(choice.from) != target) continue;

            if (one.change != Change::clash && choice.from != one.from) continue;

            const stdfs::path at = (end / one.at).lexically_relative(root);
            const bool standing = (target == Side::here ? one.here : one.there).has_value();

            shelf::Placement placement;

            placement.from = root_of(survey.box, choice.from) / one.at;
            placement.to = at;
            placement.standing = shelf::Standing::certain;

            if (one.change != Change::removed) {
                std::vector<stdfs::path> ancestors;

                for (stdfs::path up = at.parent_path(); !up.empty(); up = up.parent_path()) ancestors.push_back(up);

                for (auto each = ancestors.rbegin(); each != ancestors.rend(); ++each)
                    if (built.insert(*each).second) placement.steps.push_back(shelf::Made{*each});
            }

            if (standing) placement.steps.push_back(shelf::Trashed{at});

            if (one.change != Change::removed)
                placement.steps.push_back(shelf::Brought{placement.from, at, survey.box.moving});

            plan.placements.push_back(std::move(placement));
        }

        if (!plan.placements.empty()) made.push_back(std::move(plan));
    }

    return made;
}

// The ledger after a transfer. A path without changes: as it is today. A change the person did not
// choose, or whose execution failed: the old record, so that it keeps waiting. A change that went
// through: today's stamps from both sides. Whether it went through is told by the disk after the
// run: a copy is on both sides with the same size, a removal is gone from the other side, and a
// move is gone from the source side.
Ledger advanced(const Survey& survey, std::span<const Choice> choices, const Listing& here, const Listing& there) {
    std::map<stdfs::path, Record> base;

    for (const Record& one : survey.ledger.records) base[one.at] = one;

    std::map<stdfs::path, const Difference*> differences;

    for (const Difference& one : survey.differences) differences[one.at] = &one;

    std::map<stdfs::path, Side> chosen;

    for (const Choice& one : choices)
        if (flows(survey.box.kind, one.from)) chosen.emplace(one.at, one.from);

    std::set<stdfs::path> paths;

    for (const auto& [at, one] : here) paths.insert(at);
    for (const auto& [at, one] : there) paths.insert(at);
    for (const auto& [at, one] : base) paths.insert(at);

    Ledger made{survey.box.here, survey.box.there, {}};

    for (const stdfs::path& at : paths) {
        const Record now{at, stamp_of(here, at), stamp_of(there, at)};
        const auto difference = differences.find(at);

        if (difference == differences.end()) {
            if (now.here || now.there) made.records.push_back(now);

            continue;
        }

        const auto choice = chosen.find(at);
        bool passed = false;

        if (choice != chosen.end()) {
            const Side from = choice->second;
            const Side to = other(from);
            const std::optional<Stamp>& now_from = side_of(now, from);
            const std::optional<Stamp>& now_to = side_of(now, to);

            if (difference->second->change == Change::removed) passed = !now_to;
            else if (survey.box.moving) passed = !now_from && now_to;
            else passed = now_from && now_to && now_from->size == now_to->size;
        }

        if (passed) {
            if (now.here || now.there) made.records.push_back(now);
        } else if (const auto was = base.find(at); was != base.end()) {
            made.records.push_back(was->second);
        }
    }

    return made;
}

// The ledger after a drop into a library (the drop-in plan): the brought files are known from the
// steps of the entry, and their source is a file of the mailbox. The library names things its own
// way, so the ledger has no other side: all that counts is what has already left the source.
Ledger received(const Survey& survey, const shelf::Entry& entry) {
    const Side from = source_of(survey.box.kind).value_or(Side::here);
    const stdfs::path& root = root_of(survey.box, from);
    const Listing& listing = listing_of(survey, from);

    std::set<stdfs::path> brought;

    for (const shelf::Step& step : entry.steps)
        if (const auto* one = std::get_if<shelf::Brought>(&step))
            brought.insert(one->origin.lexically_normal().lexically_relative(root.lexically_normal()));

    std::map<stdfs::path, Record> base;

    for (const Record& one : survey.ledger.records) base[one.at] = one;

    std::set<stdfs::path> waiting;

    for (const Difference& one : survey.differences) waiting.insert(one.at);

    Ledger made{survey.box.here, survey.box.there, {}};

    std::set<stdfs::path> paths;

    for (const auto& [at, one] : listing) paths.insert(at);
    for (const auto& [at, one] : base) paths.insert(at);

    for (const stdfs::path& at : paths) {
        Record record{at, std::nullopt, std::nullopt};

        if (waiting.count(at) != 0 && brought.count(at) == 0) {
            if (const auto was = base.find(at); was != base.end()) made.records.push_back(was->second);

            continue;
        }

        side_of(record, from) = stamp_of(listing, at);

        if (side_of(record, from)) made.records.push_back(std::move(record));
    }

    return made;
}

// The files of one end: regular files at any depth, without `.twa` and without copies in progress,
// only the kinds the mailbox carries. Links are not followed (`walk` does not follow them): a link
// to a library next door would bring someone else's content into the mailbox.
talcite::Promise<Listing> listed(stdfs::path root, std::vector<shelf::Media> media) {
    return talcite::fs::walk(root).then([root, media](std::vector<talcite::fs::Entry> found) {
        Listing made;

        for (const talcite::fs::Entry& one : found) {
            if (one.kind != talcite::fs::Kind::file) continue;

            const stdfs::path at = one.where.lexically_normal().lexically_relative(root.lexically_normal());

            if (at.empty() || *at.begin() == ".." || shelf::inside_den(at) || unfinished(at.filename())) continue;

            if (!media.empty() && std::find(media.begin(), media.end(), shelf::media(at)) == media.end()) continue;

            made[at] = Found{Stamp{one.size, one.modified}, risky(at, one.attributes.executable)};
        }

        return made;
    });
}

// The ledger from its file. A missing file (empty content), damage, another version or other ends
// (the mailbox was redirected) give an empty ledger, that is, a comparison from scratch.
talcite::Promise<Ledger> recalled(Post post, Mailbox box) {
    const stdfs::path where = ledger_file(post, box);

    return talcite::fs::exists(where)
        .then([where](bool there) {
            return there ? talcite::fs::read(where)
                         : talcite::ready(talcite::Bytes{});
        })
        .then([post = std::move(post), box = std::move(box)](const talcite::Bytes& text) {
            Ledger made{box.here, box.there, {}};

            Value all;

            try {
                all = post.json.decoded(text);
            } catch (const std::exception&) {
                return made;
            }

            const Value* number = talcite::json::member(all, "version");
            const Value* here = talcite::json::member(all, "here");
            const Value* there = talcite::json::member(all, "there");
            const Value* records = talcite::json::member(all, "records");

            if (number == nullptr || number->integer() == nullptr || *number->integer() != version ||
                here == nullptr || here->string() == nullptr || there == nullptr || there->string() == nullptr ||
                records == nullptr || records->array() == nullptr ||
                talcite::fs::restored(*here->string()) != box.here ||
                talcite::fs::restored(*there->string()) != box.there)
                return made;

            for (const Value& one : *records->array()) {
                const Value* at = talcite::json::member(one, "at");

                if (at == nullptr || at->string() == nullptr || at->string()->empty()) continue;

                Record record{talcite::fs::restored(*at->string()), stamp_from(talcite::json::member(one, "here")),
                              stamp_from(talcite::json::member(one, "there"))};

                if (record.here || record.there) made.records.push_back(std::move(record));
            }

            return made;
        });
}

// Writes the ledger to the disk through `Rewrite`, so an interrupted write leaves no half behind. A
// refused write rejects the promise; it is never an exception thrown before the promise exists.
talcite::Promise<void> kept(Post post, Mailbox box, Ledger ledger) {
    Array records;

    for (const Record& one : ledger.records) {
        Object record{{"at", Value{spelled(one.at)}}};

        if (one.here) record.push_back(Member{"here", stamp_value(*one.here)});
        if (one.there) record.push_back(Member{"there", stamp_value(*one.there)});

        records.push_back(Value{std::move(record)});
    }

    talcite::Bytes made;

    try {
        made = post.json.encoded(Value{Object{{"version", Value{version}},
                                              {"here", Value{talcite::fs::stored(box.here)}},
                                              {"there", Value{talcite::fs::stored(box.there)}},
                                              {"records", Value{std::move(records)}}}});
    } catch (...) {
        return talcite::failed<void>(std::current_exception());
    }

    made.push_back(std::byte{'\n'});

    const stdfs::path where = ledger_file(post, box);
    const Rewrite one{where, Rewrite::Way::automatic};

    return talcite::fs::make_folder(where.parent_path())
        .then([one] { return one.open(); })
        .then([one, made = std::move(made)] { return one.write(made); })
        .then([one] { return one.seal(); })
        .finally([one] { one.drop(); });
}

// A closed mailbox: its ledger goes away. If it stayed, a mailbox set up some day on the same ends
// under the same name would not start from scratch.
talcite::Promise<void> forgotten(Post post, Mailbox box) {
    const stdfs::path where = ledger_file(post, box);

    return talcite::fs::exists(where).then([where](bool there) { return there ? talcite::fs::erase(where) : talcite::ready(); });
}

// The post with the libraries the two ends of the mailbox lie in, found on disk (`shelf::found`, as
// when entering a folder): a library is a directory with `.twa`, wherever it came from, so a disk
// brought from another computer counts at once. An end without a path (a friend's end, which lives
// on another computer) has nothing to find; a library already among the post's ones is not added
// twice.
talcite::Promise<Post> shelved(Post post, Mailbox box) {
    const auto look = [json = post.json](const stdfs::path& end) -> talcite::Promise<std::optional<shelf::Library>> {
        if (end.empty()) return talcite::ready(std::optional<shelf::Library>{});

        return shelf::found(end, json);
    };

    return look(box.here).then([post = std::move(post), there = box.there, look](std::optional<shelf::Library> near) {
        return look(there).then([post, near](std::optional<shelf::Library> far) {
            Post more = post;

            for (const std::optional<shelf::Library>& one : {near, far})
                if (one && std::none_of(more.shelves.begin(), more.shelves.end(), [&one](const shelf::Library& known) {
                        return known.root.lexically_normal() == one->root.lexically_normal();
                    }))
                    more.shelves.push_back(*one);

            return more;
        });
    });
}

// What is waiting: the ledger, then both ends. Into a library a one-way mailbox carries through the
// drop-in plan, so the library side is not read; only the source counts there.
talcite::Promise<Survey> surveyed(Post post, Mailbox box) {
    std::optional<shelf::Library> library;

    // Only a film library is carried into through the drop-in plan; any other library gets an
    // ordinary transfer, with an entry in its own history.
    if (const std::optional<Side> from = source_of(box.kind))
        if (const std::optional<shelf::Library> on = shelf::library(root_of(box, other(*from)), post.shelves);
            on && on->realm == shelf::Realm::film)
            library = on;

    const auto ledger = std::make_shared<Ledger>();
    const auto here = std::make_shared<Listing>();

    return recalled(post, box)
        .then([box, ledger](Ledger made) {
            *ledger = std::move(made);

            return listed(box.here, box.media);
        })
        .then([box, library, here](Listing made) -> talcite::Promise<Listing> {
            *here = std::move(made);

            if (library && box.kind == Kind::sending)
                return talcite::ready(Listing{});

            return listed(box.there, box.media);
        })
        .then([box, library, ledger, here](Listing there) {
            Listing near = std::move(*here);

            // The library is on the "here" side (receiving into a library): that side does not
            // count.
            if (library && box.kind == Kind::receiving) near.clear();

            Survey made = compared(box, std::move(*ledger), std::move(near), std::move(there));

            made.library = library;

            return made;
        });
}

// A transfer without a library: the plans one after another, the cleanup after a move, new listings
// of both ends and the ledger from them. Trouble midway does not lose what went through: the ledger
// is written from what the disk shows, and the history entry keeps what can be undone.
talcite::Promise<Delivery> delivered(Post post, Survey survey, std::vector<Choice> choices,
                                     std::shared_ptr<shelf::Tally> tally, std::optional<Listing> remote) {
    if (survey.library)
        return talcite::failed<Delivery>(
            std::make_exception_ptr(std::logic_error{"A mailbox into a library delivers through the drop plan."}));

    if (!tally) tally = std::make_shared<shelf::Tally>();

    const auto plans = std::make_shared<std::vector<shelf::Plan>>(planned(survey, choices, post.shelves));
    const auto shared = std::make_shared<Survey>(std::move(survey));
    const auto picked = std::make_shared<std::vector<Choice>>(std::move(choices));
    const auto result = std::make_shared<Delivery>();

    // Trouble in the middle of the run does not stop the rest: what went through has entries in the
    // history (`made` grows plan by plan) and reaches the ledger from the disk, and the trouble
    // comes back at the end as a rejection, after the ledger is written, not instead of it.
    const auto made = std::make_shared<std::vector<shelf::Entry>>();
    const auto trouble = std::make_shared<std::string>();

    return one_by_one(plans, 0, post, tally, made)
        .then([](const std::vector<shelf::Entry>&) {})
        .recover([trouble](const std::exception& why) { *trouble = why.what(); })
        .then([shared, picked, result, made] {
            result->entries = *made;

            for (const shelf::Entry& one : result->entries) result->missed += one.missed.size();

            const std::optional<Side> from = source_of(shared->box.kind);

            // `pruned` does not reject: a directory that cannot be removed simply stays
            // (`emptied`).
            return (shared->box.moving && from ? pruned(root_of(shared->box, *from), *picked) : talcite::ready())
                .then([shared] { return listed(shared->box.here, shared->box.media); });
        })
        .then([shared, remote](Listing here) {
            const auto near = std::make_shared<Listing>(std::move(here));

            // A friend's mailbox: the far end is the friend's directory, not a waiting room, and
            // the ledger remembers its forest.
            if (remote)
                return talcite::ready(std::pair<Listing, Listing>{std::move(*near), *remote});

            return listed(shared->box.there, shared->box.media).then([near](Listing there) {
                return std::pair<Listing, Listing>{std::move(*near), std::move(there)};
            });
        })
        .then([post, shared, picked, result, remote](const std::pair<Listing, Listing>& now) {
            // Moved out of the waiting room counts as copied: the file is here and still at the
            // friend's.
            Survey counted = *shared;

            if (remote) counted.box.moving = false;

            result->ledger = advanced(counted, *picked, now.first, now.second);

            return kept(post, shared->box, result->ledger);
        })
        .then([result, trouble] {
            if (!trouble->empty()) throw std::runtime_error{*trouble};

            return std::move(*result);
        });
}

}
