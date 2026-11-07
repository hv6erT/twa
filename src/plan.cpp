#include "twa/plan.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "albums.hpp"
#include "den.hpp"
#include "drafts.hpp"
#include "names.hpp"
#include "pathtree.hpp"
#include "pictures.hpp"
#include "probes.hpp"
#include "sequence.hpp"
#include "serials.hpp"
#include "twa/clash.hpp"
#include "twa/match.hpp"
#include "twa/places.hpp"
#include "text.hpp"
#include "titles.hpp"
#include "unicode.hpp"
#include "lanes.hpp"
#include "unwanted.hpp"

// The plan for tidying up films: what has to be done so that the library stands as its layout
// wants, and nothing more. The plan writes nothing. Execution comes separately, and the plan's steps
// are the same steps that later stand in the history entry.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

}

// What the plan of a film library remembers between two plannings of it, for the lens
// (`reckoned`): the drawing of every entry of the root (`Drawing`) with the print of the disk it was
// drawn from (`Print`), and the drawing of the loose files of the root with theirs. An entry whose
// print is the same is not drawn again; the rest of the plan (the places of loose films, series,
// copies, standings) is put together anew every time, from the drawings. Another library, or
// another layout, starts empty.
struct Reckoning {
    struct Stamp {
        stdfs::path at;
        stdfs::file_time_type changed{};
        std::optional<std::uintmax_t> size;

        friend bool operator==(const Stamp&, const Stamp&) = default;
    };

    struct Print {
        std::vector<Stamp> stamps;
        bool settled = false;

        friend bool operator==(const Print&, const Print&) = default;
    };

    struct Pending {
        std::vector<Member> members;
        Recognition known;
    };

    struct Sized {
        stdfs::path at;
        std::uintmax_t size = 0;
    };

    struct Drawing {
        std::vector<Placement> placements;
        std::vector<Pending> pending;
        std::optional<Folder> around;
        std::vector<Serial> serials;
        std::map<stdfs::path, std::vector<Sized>> filmed;
    };

    struct Kept {
        Print print;
        Drawing drawing;
    };

    // What the drawings were made for: another root, layout or realm makes every one of them stale.
    struct Ground {
        stdfs::path root;
        Layout layout = Layout::neutral;
        Realm realm = Realm::film;

        friend bool operator==(const Ground&, const Ground&) = default;
    };

    std::mutex guard;
    std::optional<Ground> library;
    std::map<stdfs::path, Kept> folders;
    std::optional<Kept> loose;

    std::mutex asked;
    std::vector<stdfs::path> forgotten;
};

// A film is a video that is not an extra: a trailer and a sample travel with the film but are not
// films. Nor is a hidden or system file: "._Heat.mkv", which macOS leaves next to every file on an
// SMB share, would make a folder with one film look like a folder of two.
bool film(const stdfs::path& one) { return !unseen(one) && media(one) == Media::video && !extra(one); }

// The listing of a folder, read once. The folder is read a single time, with each entry's type
// taken from the read itself, and companion files are found by binary search in the caseless keys
// of the names (`unicode::caseless`), so that a root with a thousand loose films costs one read, not
// a thousand reads of a thousand entries. Symbolic links are skipped.
Folder listed(const stdfs::path& folder) { return listed(folder, nullptr); }

// The same through the listings of a visit (`listings`), when there are any: the scan, the drawing
// and the recognition of one visit read each folder once.
Folder listed(const stdfs::path& folder, Listings* listings) {
    Folder made;

    std::error_code why;

    // Each name is spelled once, beside its entry, not at every comparison of the sort.
    std::vector<std::pair<std::string, Listed>> found;

    // The listing is held here: a range over the result of a call would end with the call.
    const std::shared_ptr<const Listing> entries = entries_of(folder, listings);

    for (const stdfs::directory_entry& one : *entries) {
        if (one.is_symlink(why)) continue;

        Listed each;
        each.path = one.path();

        std::string name = text(each.path.filename());

        each.low = unicode::caseless(name);
        each.folder = one.is_directory(why);
        each.file = one.is_regular_file(why);

        found.emplace_back(std::move(name), std::move(each));
    }

    std::sort(found.begin(), found.end(), [](const auto& left, const auto& right) { return left.first < right.first; });

    made.all.reserve(found.size());

    for (auto& [name, each] : found) made.all.push_back(std::move(each));

    made.lows.resize(made.all.size());

    for (std::size_t at = 0; at < made.lows.size(); ++at) made.lows[at] = at;

    std::sort(made.lows.begin(), made.lows.end(), [&made](std::size_t left, std::size_t right) {
        return std::tie(made.all[left].low, left) < std::tie(made.all[right].low, right);
    });

    return made;
}

// The films in a folder listing, in its order.
std::vector<stdfs::path> films_in(const Folder& folder) {
    std::vector<stdfs::path> made;

    for (const Listed& one : folder.all)
        if (one.file && film(one.path)) made.push_back(one.path);

    return made;
}

// Companion files: next to the film, with the same stem and any continuation after a dot or a
// hyphen: film.srt, film.pl.forced.srt, film.nfo, film-poster.jpg, film-trailer.mkv. The stem is
// compared without case and without regard to the Unicode normalization form, because Film.srt next
// to film.mkv is the same set, and so are Żywot.pl.srt next to żywot.mkv and "Amélie" decomposed by
// macOS next to the composed one. The key of a name starts with the key of the stem, because a dot
// and a hyphen are base characters at which nothing composes or decomposes. Another film with a
// longer stem (film-2.mkv) is not a companion, and neither are its own companions: film-2.srt starts
// with "film" too, but belongs to the film with the longest stem it continues. Names starting with
// the stem lie next to each other in the caseless listing, so their range is enough; they are
// returned in the order of names.
std::vector<stdfs::path> companions(const stdfs::path& video, const Folder& around) {
    const std::string stem = unicode::caseless(text(video.stem()));

    const auto first = std::lower_bound(around.lows.begin(), around.lows.end(), stem,
                                        [&around](std::size_t at, const std::string& wanted) { return around.all[at].low < wanted; });

    // Whether `low` continues `head` after a dot or a hyphen.
    const auto continues = [](const std::string& low, const std::string& head) {
        return low.size() > head.size() && low.starts_with(head) && (low[head.size()] == '.' || low[head.size()] == '-');
    };

    std::vector<std::size_t> found;
    std::vector<std::string> longer;

    for (auto at = first; at != around.lows.end() && around.all[*at].low.starts_with(stem); ++at) {
        const Listed& one = around.all[*at];

        if (one.path == video || !one.file) continue;

        if (film(one.path)) {
            if (const std::string theirs = unicode::caseless(text(one.path.stem())); theirs.size() > stem.size()) longer.push_back(theirs);

            continue;
        }

        if (continues(one.low, stem)) found.push_back(*at);
    }

    std::erase_if(found, [&](std::size_t at) {
        return std::any_of(longer.begin(), longer.end(), [&](const std::string& theirs) { return continues(around.all[at].low, theirs); });
    });

    std::sort(found.begin(), found.end());

    std::vector<stdfs::path> made;

    for (const std::size_t at : found) made.push_back(around.all[at].path);

    return made;
}

// The new name of a companion: the new stem and the same continuation, film.pl.srt ->
// Heat (1995).pl.srt. The continuation starts at the first dot or hyphen preceded by the video's
// stem up to the key, not after as many bytes as the video's stem has, because a composed and a
// decomposed "é" have different numbers of them.
stdfs::path renamed(const stdfs::path& companion, const stdfs::path& video, const std::string& stem) {
    const std::string name = text(companion.filename());
    const std::string wanted = unicode::caseless(text(video.stem()));

    for (std::size_t at = name.find_first_of(".-"); at != std::string::npos; at = name.find_first_of(".-", at + 1))
        if (unicode::caseless(std::string_view{name}.substr(0, at)) == wanted) return talcite::fs::from_string(stem + name.substr(at));

    return talcite::fs::from_string(stem + name.substr(std::min(name.size(), text(video.stem()).size())));
}

// Whether the target is taken by something other than the source itself. "The same" is decided by
// the file system (equivalent), not by the text: on Windows "heat (1995)" and "Heat (1995)" are one
// folder, and a change of case alone is not a clash. Equivalent is not enough, though: a hard link
// (as Radarr makes them) under the target's exact name is the same file but an entry of its own,
// which the move would meet, so it is a clash, as the move itself decides. The exact name is looked
// for in the folder's listing, through the listings of the visit (`listings`) when there are any: a
// film renamed only in case in the root would otherwise read the whole root.
bool occupied(const stdfs::path& root, const stdfs::path& from, const stdfs::path& to, Listings* listings) {
    std::error_code why;

    const stdfs::path there = root / to;

    if (!stdfs::exists(there, why)) return false;

    if (!stdfs::equivalent(root / from, there, why)) return true;

    if ((root / from).lexically_normal() == there.lexically_normal()) return false;

    const std::shared_ptr<const Listing> entries = entries_of(there.parent_path(), listings);

    return std::any_of(entries->begin(), entries->end(),
                       [&there](const stdfs::directory_entry& one) { return one.path().filename() == there.filename(); });
}

namespace {

// The marks in the source's name stay (`marks`): the folder "Heat {tmdb-949}" goes to
// "Heat (1995) {tmdb-949}", not to the bare name from the layout. Otherwise tidying would erase an
// identifier the user wrote for Plex or Jellyfin, and a folder that already has a good name and a
// mark would wait forever for a rename.
stdfs::path marked(const stdfs::path& to, const stdfs::path& from) {
    const std::string kept = marks(text(from.filename()));

    return kept.empty() ? to : to.parent_path() / talcite::fs::from_string(text(to.filename()) + kept);
}

// The same for a video file name: the marks from the source's stem go before the extension.
std::string marked_file(const std::string& wanted, const stdfs::path& video) {
    const std::string kept = marks(text(video.stem()));

    if (kept.empty()) return wanted;

    const stdfs::path name = talcite::fs::from_string(wanted);

    return text(name.stem()) + kept + text(name.extension());
}

// The name of an item's video according to the layout. A film without a label or part gets the
// layout's name with the source's marks. A version carries its label the way the layout's server
// reads it: an edition as {edition-...} in Plex, and every other label (a resolution, a release tag,
// a number; `edition`) and every label in the other layouts (Jellyfin, Emby, Kodi, no system) after
// a hyphen, with the identifiers before it, as in Jellyfin's examples. A part is " - partN" in every
// layout, because all four servers read that form. A version with parts keeps its name (nothing):
// neither Plex nor Jellyfin says how to write the two together; so does a version whose label has
// no room left in the name, since without it the name would be the film's own.
std::optional<std::string> member_name(const Member& one, const Identity& identity, const Library& on) {
    const std::string ending = text(one.video.extension());

    if (one.label.empty() && !one.part) return marked_file(named(identity, on, ending), one.video);

    if (!one.label.empty() && one.part) return std::nullopt;

    const std::string full = named(identity, on, ending);
    const std::string stem = full.substr(0, full.size() - ending.size()) + identifiers(text(one.video.stem()));

    if (one.part) return stem + " - part" + std::to_string(*one.part) + ending;

    // The label comes from the old name, as it was written there: spelled for every system and cut
    // to what the name has room for.
    const bool plex = on.layout == Layout::plex && edition(one.label);
    const std::string before = plex ? " {edition-" : " - ";
    const std::string after = plex ? "}" : "";
    const std::string label = fitted(one.label, stem.size() + before.size() + after.size() + ending.size());

    if (label.empty()) return std::nullopt;

    return stem + before + label + after + ending;
}

// --- Extras by layout ----------------------------------------------------------------------------

// The extras folder the layout's server knows for the kind; nothing means the kind is not moved. No
// server shows samples, so they stay where they are; with no system nothing is moved. Kodi sees only
// Extras. Plex has no separate place for clips and the rest, so they go to Other; in Emby to Extras.
std::string_view home_of(Layout layout, Bonus kind) {
    if (kind == Bonus::sample || layout == Layout::neutral) return {};

    if (layout == Layout::kodi) return "Extras";

    if (kind == Bonus::clip) return layout == Layout::jellyfin ? "Clips" : layout == Layout::plex ? "Other" : "Extras";

    if (kind == Bonus::other) return layout == Layout::emby ? "Extras" : "Other";

    switch (kind) {
        case Bonus::trailer: return "Trailers";
        case Bonus::behind: return "Behind The Scenes";
        case Bonus::deleted: return "Deleted Scenes";
        case Bonus::featurette: return "Featurettes";
        case Bonus::interview: return "Interviews";
        case Bonus::scene: return "Scenes";
        case Bonus::shorts: return "Shorts";
        default: return {};
    }
}

// Whether the layout's server sees an extras folder of this name, per its documentation, without
// case.
bool seen_folder(Layout layout, std::string_view name) {
    const std::string low = lowered(std::string{name});

    const auto among = [&low](std::initializer_list<std::string_view> these) {
        return std::find(these.begin(), these.end(), low) != these.end();
    };

    switch (layout) {
        case Layout::plex:
            return among({"behind the scenes", "deleted scenes", "featurettes", "interviews", "scenes", "shorts", "trailers", "other"});
        case Layout::jellyfin:
            return among({"behind the scenes", "deleted scenes", "interviews", "scenes", "samples", "shorts", "featurettes", "clips",
                          "other", "extras", "trailers", "theme-music", "backdrops"});
        case Layout::emby:
            return among({"extras", "specials", "shorts", "scenes", "featurettes", "behind the scenes", "deleted scenes", "interviews",
                          "trailers"});
        case Layout::kodi: return low == "extras";
        case Layout::neutral: return true;
    }

    return true;
}

// Whether the layout's server knows a suffix in a file name: Jellyfin knows all, Plex eight after a
// hyphen. Emby and Kodi know only the trailer after a hyphen, and `inline_for` writes that one just
// as it stands, so it need not be listed here. A sample always stays.
bool seen_inline(Layout layout, const Suffix& one) {
    if (one.kind == Bonus::sample || layout == Layout::neutral || layout == Layout::jellyfin) return true;

    if (layout != Layout::plex || one.separator != '-') return false;

    const std::string_view known[]{"behindthescenes", "deleted", "featurette", "interview", "scene", "short", "trailer", "other"};

    return std::find(std::begin(known), std::end(known), one.mark) != std::end(known);
}

// The suffix for the layout when the server knows the kind in a name and only the spelling is
// foreign: Plex knows neither -deletedscene, -extra, -clip, nor a trailer after a dot; Emby and Kodi
// know only -trailer.
std::optional<std::string> inline_for(Layout layout, const Suffix& one) {
    if (one.head.empty()) return std::nullopt;

    if (layout == Layout::plex) {
        switch (one.kind) {
            case Bonus::trailer: return "trailer";
            case Bonus::behind: return "behindthescenes";
            case Bonus::deleted: return "deleted";
            case Bonus::featurette: return "featurette";
            case Bonus::interview: return "interview";
            case Bonus::scene: return "scene";
            case Bonus::shorts: return "short";
            case Bonus::clip:
            case Bonus::other: return "other";
            default: return std::nullopt;
        }
    }

    if ((layout == Layout::emby || layout == Layout::kodi) && one.kind == Bonus::trailer) return "trailer";

    return std::nullopt;
}

// An extra in a file name that the layout's server will not see; only that is corrected. First the
// spelling the server knows (-deletedscene -> -deleted in Plex), and when it does not know the kind
// in a name at all, into the extras folder, now without the suffix, as in Plex's examples
// (Trailers/Teaser.mkv). The path is relative to the item's folder; nothing means it stays as it is.
std::optional<stdfs::path> rehomed(const stdfs::path& name, Layout layout) {
    const std::optional<Suffix> found = suffixed(name);

    if (!found || seen_inline(layout, *found)) return std::nullopt;

    const std::string ending = text(name.extension());

    if (const std::optional<std::string> mark = inline_for(layout, *found))
        return talcite::fs::from_string(found->head + "-" + *mark + ending);

    const std::string_view home = home_of(layout, found->kind);

    if (home.empty()) return std::nullopt;

    return talcite::fs::from_string(std::string{home}) /
           (found->head.empty() ? name.filename() : talcite::fs::from_string(found->head + ending));
}

// The companions of each video of an item. A file that fits several (Heat (1995)-DC.pl.srt starts
// with both "Heat (1995)" and "Heat (1995)-DC") belongs to the video with the longest stem, and among
// equal ones (Heat (1995).mkv and Heat (1995).avi) to the first, so that it does not travel twice.
std::vector<std::vector<stdfs::path>> owned(const std::vector<Member>& members, const Folder& around) {
    std::vector<std::vector<stdfs::path>> made;

    for (const Member& one : members) made.push_back(companions(one.video, around));

    for (std::size_t at = 0; at < members.size(); ++at) {
        const std::size_t mine = text(members[at].video.stem()).size();

        std::erase_if(made[at], [&](const stdfs::path& file) {
            for (std::size_t other = 0; other < members.size(); ++other)
                if (const std::size_t theirs = text(members[other].video.stem()).size();
                    other != at && (theirs > mine || (theirs == mine && other < at)) &&
                    std::find(made[other].begin(), made[other].end(), file) != made[other].end())
                    return true;

            return false;
        });
    }

    return made;
}

// The new names of an item's files, in order: each video followed by its companions. A video that
// keeps its name lets its companions keep theirs too.
std::vector<std::pair<stdfs::path, stdfs::path>> renames(const std::vector<Member>& members, const Folder& around,
                                                        const Identity& identity, const Library& on) {
    std::vector<std::pair<stdfs::path, stdfs::path>> made;

    const std::vector<std::vector<stdfs::path>> riding = owned(members, around);

    for (std::size_t at = 0; at < members.size(); ++at) {
        const Member& one = members[at];
        const std::optional<std::string> wanted = member_name(one, identity, on);
        const stdfs::path name = wanted ? talcite::fs::from_string(*wanted) : one.video.filename();
        const std::string stem = text(name.stem());

        made.emplace_back(one.video, name);

        for (const stdfs::path& companion : riding[at]) {
            const stdfs::path to = wanted ? renamed(companion, one.video, stem) : companion.filename();

            const Media kind = media(companion);

            made.emplace_back(companion, kind == Media::video || kind == Media::subtitle ? rehomed(to, on.layout).value_or(to) : to);
        }
    }

    return made;
}

// Extras with a suffix that accompany no video (Making of-featurette.mkv, with subtitles) also go
// where the server will see them, in the item's folder and in a dropped folder.
void unowned(std::vector<std::pair<stdfs::path, stdfs::path>>& names, const Folder& around, Layout layout) {
    for (const Listed& one : around.all) {
        if (!one.file || (media(one.path) != Media::video && media(one.path) != Media::subtitle) || !extra(one.path)) continue;

        if (std::any_of(names.begin(), names.end(), [&one](const auto& name) { return name.first == one.path; })) continue;

        if (const std::optional<stdfs::path> moved = rehomed(one.path.filename(), layout)) names.emplace_back(one.path, *moved);
    }
}

// The folders to create in the item's folder before files travel into them, in order, once each. A
// folder that already stands under a different case (extras versus Extras) is taken as it is: on
// Linux these would be two folders, and the server reads them without case anyway.
void homes(std::vector<std::pair<stdfs::path, stdfs::path>>& names, const stdfs::path& to, const Folder& around,
           std::vector<Step>& into) {
    std::vector<std::string> made;

    for (auto& [from, name] : names) {
        if (!name.has_parent_path()) continue;

        const std::string low = unicode::caseless(text(name.parent_path()));

        const auto there = std::find_if(around.all.begin(), around.all.end(),
                                        [&low](const Listed& one) { return one.folder && one.low == low; });

        if (there != around.all.end()) {
            name = there->path.filename() / name.filename();

            continue;
        }

        if (std::find(made.begin(), made.end(), low) != made.end()) continue;

        made.push_back(low);
        into.push_back(Made{to / name.parent_path()});
    }
}
// Stumbling blocks from Plex's documentation: at most eight parts, all in one format. An item with
// such a block is at best doubtful; the plan cannot fix anything here, but the user must know.
std::vector<Doubt> doubted(const std::vector<Member>& members, const Library& on) {
    std::vector<Doubt> made;

    if (on.layout != Layout::plex) return made;

    const Group whole{{}, true, members};

    for (const Cut& one : cut(whole)) {
        if (one.parts.size() > 8 && std::find(made.begin(), made.end(), Doubt::parts_many) == made.end())
            made.push_back(Doubt::parts_many);

        const bool mixed = std::any_of(one.parts.begin(), one.parts.end(), [&one](const stdfs::path& part) {
            return unicode::caseless(text(part.extension())) != unicode::caseless(text(one.parts.front().extension()));
        });

        if (one.parts.size() > 1 && mixed && std::find(made.begin(), made.end(), Doubt::parts_mixed) == made.end())
            made.push_back(Doubt::parts_mixed);
    }

    return made;
}

// A film in a folder where it is the only film, in one version or several, in parts or not: the
// whole folder goes under the layout's name, and inside it the videos and companions get the
// layout's names. The steps inside already refer to the folder's new place. The item gets its place
// and steps; the caller adds the recognition and the standing.
Placement boxed(const stdfs::path& root, const stdfs::path& folder, const std::vector<Member>& members,
                const Folder& around, const Identity& identity, const Library& on) {
    Placement placement;
    placement.from = folder.lexically_relative(root);
    placement.to = marked(placed(identity, on), folder);

    if (placement.from != placement.to) placement.steps.push_back(Moved{placement.from, placement.to});

    std::vector<std::pair<stdfs::path, stdfs::path>> names = renames(members, around, identity, on);

    unowned(names, around, on.layout);

    std::erase_if(names, [](const auto& one) { return one.second == one.first.filename(); });

    homes(names, placement.to, around, placement.steps);

    for (const auto& [from, name] : names) placement.steps.push_back(Moved{placement.to / from.filename(), placement.to / name});

    placement.doubts = doubted(members, on);

    // Extras folders the layout's server does not know: in Kodi under Extras with their own name,
    // elsewhere into the folder the server knows for that kind. A target folder that already stands,
    // and a second folder aimed at the same target, stay: merging folders is not renaming.
    std::vector<std::string> aimed;
    bool extras = false;

    for (const Listed& one : around.all) {
        if (!one.folder) continue;

        const std::string name = text(one.path.filename());
        const std::optional<Bonus> kind = bonus_folder(name);

        if (!kind || seen_folder(on.layout, name)) continue;

        const std::string low = lowered(name);

        if (low == "theme-music" || low == "backdrops" || low == "backdrop") continue;

        const std::string_view home = home_of(on.layout, *kind);

        if (home.empty()) continue;

        const auto standing = std::find_if(around.all.begin(), around.all.end(), [](const Listed& other) {
            return other.folder && other.low == "extras";
        });
        const stdfs::path extras_name = standing != around.all.end() ? standing->path.filename() : stdfs::path{"Extras"};
        const stdfs::path target = on.layout == Layout::kodi ? extras_name / one.path.filename()
                                                             : talcite::fs::from_string(std::string{home});
        const std::string key = unicode::caseless(text(target));

        const bool taken = std::find(aimed.begin(), aimed.end(), key) != aimed.end() ||
                           std::any_of(around.all.begin(), around.all.end(), [&key](const Listed& other) { return other.low == key; });

        if (taken) continue;

        aimed.push_back(key);

        if (on.layout == Layout::kodi && !extras) {
            extras = true;

            const bool there = std::any_of(around.all.begin(), around.all.end(),
                                           [](const Listed& other) { return other.folder && other.low == "extras"; });

            if (!there && std::none_of(placement.steps.begin(), placement.steps.end(), [&placement](const Step& step) {
                    const auto* made = std::get_if<Made>(&step);

                    return made != nullptr && made->at == placement.to / "Extras";
                }))
                placement.steps.push_back(Made{placement.to / "Extras"});
        }

        placement.steps.push_back(Moved{placement.to / one.path.filename(), placement.to / target});
    }

    return placement;
}

// A film on discs in subfolders: the folder goes under the layout's name like any film folder, and
// each disc gives its video to the film folder as " - partN", with the companions from its own
// subfolder (heat-a.srt -> Heat (1995) - part1.srt). A subfolder left empty by this goes to the trash
// (`Trashed`, undoable like any history step); one where something remains (a sample, a disc cover,
// a text file) stays. Plex's stumbling blocks count as for parts side by side.
Placement disced(const stdfs::path& root, const stdfs::path& folder, const std::vector<Disc>& found,
                 const Identity& identity, const Library& on) {
    Placement placement;
    placement.from = folder.lexically_relative(root);
    placement.to = marked(placed(identity, on), folder);

    if (placement.from != placement.to) placement.steps.push_back(Moved{placement.from, placement.to});

    std::vector<Member> members;
    std::vector<stdfs::path> emptied;

    for (const Disc& disc : found) {
        const Member member{disc.video, {}, disc.number};
        const Folder inner = listed(disc.folder);
        const stdfs::path inside = placement.to / disc.folder.filename();
        const stdfs::path name = talcite::fs::from_string(member_name(member, identity, on).value_or(text(disc.video.filename())));
        const std::vector<stdfs::path> riding = companions(disc.video, inner);

        placement.steps.push_back(Moved{inside / disc.video.filename(), placement.to / name});

        for (const stdfs::path& companion : riding)
            placement.steps.push_back(Moved{inside / companion.filename(), placement.to / renamed(companion, disc.video, text(name.stem()))});

        if (inner.all.size() == riding.size() + 1) emptied.push_back(inside);

        members.push_back(member);
    }

    for (const stdfs::path& one : emptied) placement.steps.push_back(Trashed{one});

    placement.doubts = doubted(members, on);

    return placement;
}

// A loose film, in the root or in a folder with several films: it gets its own folder from the
// layout, and the companions go with it. Versions and parts of one film go together as one item:
// the source is the first video, and the rest stands in `along`.
Placement loose(const stdfs::path& root, const std::vector<Member>& members, const Folder& around,
                const Identity& identity, const Library& on) {
    Placement placement;
    placement.from = members.front().video.lexically_relative(root);
    placement.to = placed(identity, on);

    for (std::size_t at = 1; at < members.size(); ++at) placement.along.push_back(members[at].video.lexically_relative(root));

    placement.doubts = doubted(members, on);

    std::vector<std::pair<stdfs::path, stdfs::path>> names = renames(members, around, identity, on);

    if (std::all_of(names.begin(), names.end(), [&](const auto& one) {
            return one.first.lexically_relative(root) == placement.to / one.second;
        }))
        return placement;

    std::error_code why;

    if (!stdfs::exists(root / placement.to, why)) placement.steps.push_back(Made{placement.to});

    homes(names, placement.to, stdfs::exists(root / placement.to, why) ? listed(root / placement.to) : Folder{}, placement.steps);

    for (const auto& [from, name] : names) placement.steps.push_back(Moved{from.lexically_relative(root), placement.to / name});

    return placement;
}

// The film's NFO after execution: the item's last step, after the moves, because an old NFO travels
// with the video as a companion and can be filled in only at its new place. A movie.nfo that already
// lies in the film folder stays itself; otherwise the NFO is under the video's new name, either the
// one that came along or a new one (`fresh`). A loose film has no folder, so a foreign movie.nfo
// next to it does not concern it.
Wrote noted(const Placement& placement, const stdfs::path& video, const Folder& around, bool folder,
            const Identity& identity, const Library& on) {
    if (folder)
        for (const Listed& one : around.all)
            if (one.file && one.low == "movie.nfo") return Wrote{placement.to / one.path.filename(), false};

    const std::string wanted = named(identity, on, ".nfo");
    const std::string low = unicode::caseless(text(video.stem())) + ".nfo";

    bool there = false;

    for (const stdfs::path& one : companions(video, around)) there = there || unicode::caseless(text(one.filename())) == low;

    return Wrote{placement.to / talcite::fs::from_string(wanted), !there};
}

}

// The identity the item follows now: that of the chosen candidate, or of the recognition.
std::optional<Identity> identity_of(const Placement& one) {
    if (const Candidate* followed = candidate_of(one)) return adopted(*followed);

    if (one.recognition) return one.recognition->identity;

    return std::nullopt;
}

namespace {

// Whether the item follows a series.
bool serialized(const Placement& one) {
    const std::optional<Identity> show = identity_of(one);

    return show && show->kind == Kind::series;
}

// The standing a recognition earns by itself: certain only with high certainty, doubtful otherwise.
Standing standing_of(const Recognition& known) {
    switch (known.certainty) {
        case Certainty::high: return Standing::certain;
        case Certainty::fair:
        case Certainty::low: return Standing::doubtful;
    }

    return Standing::doubtful;
}

// Whether the item clashes on disk. A folder moved as a whole checks its target, and the renames
// inside it where they stand now, in the old folder: they run after the move, and an old, unrelated
// "Heat (1995).srt" in the folder would stop the item halfway, with the video renamed and the rest
// not. A folder that stays checks the renames inside it. A loose film that creates a folder has
// nothing to collide with; one that does not create it lands in a folder that already exists, and
// that is a clash, unless it is its own folder, in which case only the file names count.
bool taken(const stdfs::path& root, const Placement& placement, bool boxed, Listings* listings) {
    if (boxed && placement.from != placement.to) {
        if (occupied(root, placement.from, placement.to, listings)) return true;

        for (const Step& step : placement.steps) {
            const Moved* moved = std::get_if<Moved>(&step);

            if (moved == nullptr || moved->from == placement.from) continue;

            const stdfs::path from = moved->from.lexically_relative(placement.to);
            const stdfs::path to = moved->to.lexically_relative(placement.to);

            if (from.empty() || to.empty() || *from.begin() == ".." || *to.begin() == "..") continue;

            if (occupied(root, placement.from / from, placement.from / to, listings)) return true;
        }

        return false;
    }

    if (!boxed) {
        for (const Step& step : placement.steps)
            if (std::holds_alternative<Made>(step)) return false;

        if (placement.from.parent_path() != placement.to) return true;
    }

    for (const Step& step : placement.steps)
        if (const Moved* moved = std::get_if<Moved>(&step); moved != nullptr && occupied(root, moved->from, moved->to, listings))
            return true;

    return false;
}

// --- Dropping in from outside --------------------------------------------------------------------
//
// Something from outside the library comes in file by file (`Brought`): a folder is its creation
// (`Made`) and each file in it separately, subfolders before their files. So the history entry knows
// every brought file, and undo puts exactly those into the trash, and the folder only when nothing
// else arrived in it, as with `Made` from tidying. The video and its companions get the layout's
// names (`names`); the rest goes under its own. The `moved` flag is set by `settle_dropped` from the
// plan.
void itemized(const stdfs::path& origin, const stdfs::path& to, const std::map<stdfs::path, stdfs::path>& names,
              std::vector<Step>& into) {
    std::error_code why;

    if (!stdfs::is_directory(origin, why)) {
        into.push_back(Brought{origin, to, false});

        return;
    }

    into.push_back(Made{to});

    for (const Listed& one : listed(origin).all) {
        const auto renamed_as = names.find(one.path);
        const stdfs::path at = to / (renamed_as != names.end() ? renamed_as->second : one.path.filename());

        if (one.folder) itemized(one.path, at, {}, into);
        else if (one.file) into.push_back(Brought{one.path, at, false});
    }
}

// The videos of a dropped item: a folder whose films make up one film, or a file together with the
// versions and parts pointed at next to it (`along`). Nothing when they are not one film.
std::vector<Member> members_of(const stdfs::path& origin, const std::vector<stdfs::path>& along) {
    std::error_code why;

    if (stdfs::is_directory(origin, why)) {
        const std::vector<Group> groups = grouped(films_in(listed(origin)), text(origin.filename()));

        return groups.size() == 1 ? groups.front().members : std::vector<Member>{};
    }

    if (!film(origin)) return {};

    std::vector<stdfs::path> films{origin};

    films.insert(films.end(), along.begin(), along.end());

    for (const Group& group : grouped(films, text(origin.parent_path().filename())))
        if (std::any_of(group.members.begin(), group.members.end(), [&origin](const Member& one) { return one.video == origin; }))
            return group.members;

    return {};
}

// The video of a dropped item: the item itself when it is a film, or the only film in its folder.
std::optional<stdfs::path> video_of(const stdfs::path& origin) {
    const std::vector<Member> found = members_of(origin, {});

    return found.empty() ? std::nullopt : std::optional{found.front().video};
}

// The place and steps from the layout for a dropped thing: a folder with one film goes under the
// layout's folder together with the rest of its content, a loose film into its own folder with the
// companions from the same source folder. The layout's folder is always created: one that already
// stands is a clash, as for a loose film when tidying.
Placement laid(const stdfs::path& origin, const std::vector<Member>& members, const Folder& around,
               const Identity& identity, const Library& on) {
    std::error_code why;

    const bool folder = stdfs::is_directory(origin, why);

    Placement made;
    made.from = origin;
    made.to = folder ? marked(placed(identity, on), origin) : placed(identity, on);

    std::vector<std::pair<stdfs::path, stdfs::path>> listed_names = renames(members, around, identity, on);

    if (folder) unowned(listed_names, around, on.layout);

    // Extras folders that do not exist yet are created right after the item's folder.
    std::vector<Step> homed;

    homes(listed_names, made.to, folder ? around : Folder{}, homed);

    const std::map<stdfs::path, stdfs::path> names(listed_names.begin(), listed_names.end());

    if (folder) {
        itemized(origin, made.to, names, made.steps);

        made.steps.insert(made.steps.begin() + 1, homed.begin(), homed.end());

        return made;
    }

    made.steps.push_back(Made{made.to});

    for (Step& one : homed) made.steps.push_back(std::move(one));

    for (const auto& [from, name] : names) made.steps.push_back(Brought{from, made.to / name, false});

    made.doubts = doubted(members, on);

    return made;
}

// The rest of a disc folder when dropping: what the discs did not take, in the same arrangement of
// subfolders. A folder is created only when something comes into it, so a disc that gave away
// everything leaves no empty CD1 on the other side.
void remainder_of(const stdfs::path& origin, const stdfs::path& to, const std::vector<stdfs::path>& taken,
                  std::vector<Step>& into) {
    std::vector<Step> mine;

    for (const Listed& one : listed(origin).all) {
        if (std::find(taken.begin(), taken.end(), one.path) != taken.end()) continue;

        if (one.folder) remainder_of(one.path, to / one.path.filename(), taken, mine);
        else if (one.file) mine.push_back(Brought{one.path, to / one.path.filename(), false});
    }

    if (mine.empty()) return;

    into.push_back(Made{to});

    for (Step& one : mine) into.push_back(std::move(one));
}

// A film on discs dropped in from outside: the same work as `disced` when tidying, only with
// bringing steps. The film's folder from the layout, and in it each disc's video as " - partN" with
// the companions from its subfolder; the rest of the content (a cover, an NFO, a sample in a disc's
// subfolder) travels under its own name to its own place.
Placement brought_discs(const stdfs::path& origin, const std::vector<Disc>& found, const Identity& identity,
                        const Library& on) {
    Placement made;
    made.from = origin;
    made.to = marked(placed(identity, on), origin);

    made.steps.push_back(Made{made.to});

    std::vector<stdfs::path> taken;
    std::vector<Member> members;

    for (const Disc& disc : found) {
        const Member member{disc.video, {}, disc.number};
        const stdfs::path name = talcite::fs::from_string(member_name(member, identity, on).value_or(text(disc.video.filename())));

        made.steps.push_back(Brought{disc.video, made.to / name, false});
        taken.push_back(disc.video);

        for (const stdfs::path& companion : companions(disc.video, listed(disc.folder))) {
            made.steps.push_back(Brought{companion, made.to / renamed(companion, disc.video, text(name.stem())), false});
            taken.push_back(companion);
        }

        members.push_back(member);
    }

    for (const Listed& one : listed(origin).all) {
        if (one.folder) remainder_of(one.path, made.to / one.path.filename(), taken, made.steps);
        else if (one.file) made.steps.push_back(Brought{one.path, made.to / one.path.filename(), false});
    }

    made.doubts = doubted(members, on);

    return made;
}

// As it is: under its own name in the folder the user pointed at. A loose film takes the companions
// from its folder along, under their own names, next to it, because a companion pointed at as a
// separate item travels with the film (`dropped`). The item says so (`Placement::as_is`), so that
// its steps are not taken for an arrangement by a candidate when the plan settles again.
void as_is(Placement& one, const stdfs::path& into) {
    one.as_is = true;
    one.to = into / one.from.filename();
    one.steps.clear();

    itemized(one.from, one.to, {}, one.steps);

    std::error_code why;

    if (!film(one.from) || stdfs::is_directory(one.from, why)) return;

    // Versions and parts pointed at together travel alongside, each with its own companions
    // (`owned`).
    std::vector<Member> members{Member{one.from, {}, std::nullopt}};

    for (const stdfs::path& also : one.along) members.push_back(Member{also, {}, std::nullopt});

    const std::vector<std::vector<stdfs::path>> riding = owned(members, listed(one.from.parent_path()));

    for (std::size_t at = 0; at < members.size(); ++at) {
        if (at > 0) one.steps.push_back(Brought{members[at].video, into / members[at].video.filename(), false});

        for (const stdfs::path& companion : riding[at]) one.steps.push_back(Brought{companion, into / companion.filename(), false});
    }
}

// Everywhere a dropped item puts anything: folders and files.
std::vector<stdfs::path> targets(const Placement& one) {
    std::vector<stdfs::path> made;

    for (const Step& step : one.steps) {
        if (const auto* folder = std::get_if<Made>(&step)) made.push_back(folder->at);
        else if (const auto* file = std::get_if<Brought>(&step)) made.push_back(file->at);
    }

    return made;
}

// Whether a folder a dropped film makes stands already as part of the film's own place, waiting
// for it: the folder its layout gives the film (`Placement::to`), or one inside it (the film's
// subtitles folder), while the film's folder holds no film video of its own (`film`, so a trailer
// does not count). Such a folder is left when its video was deleted or lost, or when a replacement
// failed before items came whole or not at all (c386). The NFO and the poster in it are the
// film's, so the film fills the folder instead of clashing with it: the NFO is completed and the
// poster stays. A file the film brings onto a file standing there is a target of its own and still
// clashes, unless it is the same (`faced`). Only films: a series or an album has its own ways of
// coming into a folder that stands. Reads the disk.
bool awaiting(const Library& on, const Placement& one, const stdfs::path& target) {
    const std::optional<Identity> follows = identity_of(one);

    if (!follows || follows->kind != Kind::movie || one.to.empty() || !twa::within(target, one.to)) return false;

    std::error_code why;

    const stdfs::path where = on.root / one.to;

    if (!stdfs::is_directory(stdfs::symlink_status(where, why))) return false;

    for (auto at = stdfs::directory_iterator{where, why}; !why && at != stdfs::directory_iterator{}; at.increment(why))
        if (at->is_regular_file(why) && film(at->path())) return false;

    return !why;
}

// A target of the plan and the items aiming at it, under a caseless key; `where` is the spelling of
// the first of them, and `filed` whether any of them brings a file there, not only makes a folder.
struct Aimed {
    stdfs::path where;
    std::vector<std::size_t> which;
    std::size_t index = 0;
    bool filed = false;
};

// The smallest video taken for a film when looking for copies. A smaller one is a stub (a file that
// stands for a disc kept offline, a placeholder), and stubs are alike by design, not copies.
constexpr std::uintmax_t smallest_film = 1ULL << 20;

// The files of the library whose size is one of `sizes`, by size, with paths relative to the root;
// `.twa` is left out. A file coming in is compared only with these, since a copy has its size to the
// byte, and a library rarely holds two files of one size that are not copies.
std::multimap<std::uintmax_t, stdfs::path> sized_in(const stdfs::path& root, const std::set<std::uintmax_t>& sizes) {
    std::multimap<std::uintmax_t, stdfs::path> made;

    for (const talcite::fs::Entry& one : talcite::fs::walk(root).get()) {
        if (one.kind != talcite::fs::Kind::file || !sizes.contains(one.size)) continue;

        const std::optional<stdfs::path> relative = twa::inside(one.where, root);

        if (!relative || inside_den(*relative)) continue;

        made.emplace(one.size, *relative);
    }

    return made;
}

// The films of a drop that the library already holds, byte for byte (`same_bytes`), wherever and
// under whatever name: in another folder, in a genre folder, or not tidied yet. Such an item gets
// the copy standing in the library as its `twin`, and `settle_dropped` brings nothing of it, so the
// library does not get a second copy under a new name. An item is a twin only when every one of its
// videos (versions, parts) is, and none is a stub (`smallest_film`); a series is not looked at,
// since it adds episode by episode. A file of that size standing where the item goes is left to
// `faced`, which brings what is new beside it. The item's own file, when it is dropped from inside
// the library, is no copy of itself; a hard link elsewhere in the library is, because the library
// already shows it.
void twinned(const Library& on, Plan& plan) {
    std::map<std::size_t, std::vector<std::pair<stdfs::path, std::uintmax_t>>> videos;
    std::set<std::uintmax_t> sizes;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        const Placement& one = plan.placements[at];

        if (serialized(one)) continue;

        std::vector<std::pair<stdfs::path, std::uintmax_t>> these;

        for (const Member& member : members_of(one.from, one.along)) {
            std::error_code why;

            const std::uintmax_t size = stdfs::file_size(member.video, why);

            if (why || size < smallest_film) {
                these.clear();

                break;
            }

            these.emplace_back(member.video, size);
        }

        if (these.empty()) continue;

        for (const auto& [video, size] : these) sizes.insert(size);

        videos.emplace(at, std::move(these));
    }

    if (sizes.empty()) return;

    const std::multimap<std::uintmax_t, stdfs::path> library = sized_in(on.root, sizes);

    for (const auto& [at, these] : videos) {
        std::set<stdfs::path> aims;

        for (const stdfs::path& one : targets(plan.placements[at])) aims.insert(one.lexically_normal());

        std::optional<stdfs::path> first;

        for (const auto& [video, size] : these) {
            if (unwanted()) return;

            std::optional<stdfs::path> found;
            bool aimed = false;

            for (auto [one, end] = library.equal_range(size); one != end && !found && !aimed; ++one) {
                const stdfs::path there = on.root / one->second;

                aimed = aims.contains(one->second.lexically_normal());

                if (!aimed && there.lexically_normal() != video.lexically_normal() && same_bytes(video, there)) found = one->second;
            }

            if (!found) {
                first.reset();

                break;
            }

            if (!first) first = found;
        }

        plan.placements[at].twin = first;
    }
}

// The films of the library that are copies of another film in it, byte for byte (`same_bytes`):
// every video of the item has its copy among the videos of one other item, and stubs
// (`smallest_film`) do not count. Videos are compared only within one size, so a library is read
// only where two files have exactly the same length. Of the items that copy one another, one stays:
// the one already in order (nothing to do), else the one a recognition knows, else the first by
// path. The others get it as their `twin` and, as their only steps, their videos into the library's
// trash; `settle` makes them items to confirm, so nothing goes without the person's tick, and the
// trash can be undone. Companions (subtitles, posters) stay where they are: one of them may be the
// only copy. `videos` gives each item's videos by its source, with the sizes the drawing found
// (a drawing kept from an earlier plan keeps them, so an unchanged library is not asked again); a
// series is not among them. A size gone stale can only hide a copy: equal bytes are always read.
// Two items from one folder of the library are files of one film that `grouped` set apart; they
// face each other in the window of the clash (`hosted`), not as copies.
void duplicated(const Library& on, Plan& plan, const std::map<stdfs::path, std::vector<Reckoning::Sized>>& videos) {
    struct Video {
        std::size_t item = 0;
        stdfs::path at;
    };

    std::map<std::uintmax_t, std::vector<Video>> sized;
    std::map<std::size_t, std::size_t> counts;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        const auto found = videos.find(plan.placements[at].from);

        if (found == videos.end() || found->second.empty()) continue;

        for (const Reckoning::Sized& one : found->second) {
            if (one.size < smallest_film) continue;

            sized[one.size].push_back(Video{at, one.at});
            ++counts[at];
        }
    }

    // For each pair of items, which videos of the first have their copy in the second: a set, so
    // two copies of one video in the second item count once, and a version the second lacks is
    // missed.
    std::map<std::pair<std::size_t, std::size_t>, std::set<stdfs::path>> copied;
    std::map<std::pair<std::size_t, std::size_t>, stdfs::path> first;

    for (const auto& [size, all] : sized) {
        if (all.size() < 2) continue;

        for (std::size_t one = 0; one < all.size(); ++one)
            for (std::size_t two = one + 1; two < all.size(); ++two) {
                if (unwanted()) return;

                const stdfs::path& folder = plan.placements[all[one].item].from.parent_path();

                if (all[one].item == all[two].item || (!folder.empty() && folder == plan.placements[all[two].item].from.parent_path()) ||
                    !same_bytes(all[one].at, all[two].at))
                    continue;

                for (const auto& [mine, theirs] : {std::pair{one, two}, std::pair{two, one}}) {
                    const std::pair key{all[mine].item, all[theirs].item};

                    copied[key].insert(all[mine].at);

                    if (!first.contains(key)) first[key] = all[theirs].at.lexically_relative(on.root);
                }
            }
    }

    // Which of two copies stays: in order before not, known before unknown, then by path.
    const auto kept_before = [&plan](std::size_t one, std::size_t two) {
        const Placement& left = plan.placements[one];
        const Placement& right = plan.placements[two];

        if (left.steps.empty() != right.steps.empty()) return left.steps.empty();

        if (left.recognition.has_value() != right.recognition.has_value()) return left.recognition.has_value();

        return left.from < right.from;
    };

    std::vector<bool> going(plan.placements.size(), false);

    for (const auto& [key, matched] : copied) {
        const auto [item, other] = key;

        if (matched.size() < counts[item] || going[item] || going[other] || !kept_before(other, item)) continue;

        going[item] = true;

        Placement& one = plan.placements[item];

        one.twin = first[key];
        one.to = one.from;
        one.steps.clear();

        for (const Reckoning::Sized& video : videos.at(one.from)) one.steps.push_back(Trashed{video.at.lexically_relative(on.root)});
    }
}

// The file name with its start `stem` replaced by `fresh`, when it starts with it: a video's
// companions are named after it ("Heat (1995).pl.srt"), so they follow its new name.
stdfs::path restemmed(const stdfs::path& at, const std::string& stem, const std::string& fresh) {
    const std::string name = text(at.filename());

    if (!name.starts_with(stem)) return at;

    return at.parent_path() / talcite::fs::from_string(fresh + name.substr(stem.size()));
}

// Where a new version of a film goes beside the one standing in `folder`: the folder and the stem
// of its name.
struct Versioned {
    stdfs::path folder;
    std::string stem;
};

// The new version's name: the one the person gave it (`wanted`), otherwise the film's
// stem with the label of the incoming file (`version_label`: the edition its name says, otherwise
// its resolution or release tag, otherwise "2"), " - 2160p", and a number after the label while the
// name is taken. Jellyfin, Emby, Kodi and Plex all take "Heat (1995).mkv" and "Heat (1995) -
// 2160p.mkv" in one folder as two versions of one film. In Plex an edition is a cut of its own,
// "Heat (1995) {edition-Director's Cut}", in a folder of that name beside the film's, as Plex asks;
// a name the person gives with "{edition-…}" goes there too.
Versioned versioned_as(const Library& on, const std::string& wanted, const stdfs::path& folder, const std::string& stem,
                       const stdfs::path& incoming, const stdfs::path& extension) {
    std::error_code why;

    Versioned made{folder, {}};

    // Whether a name is an edition of Plex, which has a folder of its own, and where it goes.
    const auto apart = [&on](const std::string& name) { return on.layout == Layout::plex && name.find("{edition-") != std::string::npos; };
    const auto placed = [&](const std::string& name) { return apart(name) ? folder.parent_path() / talcite::fs::from_string(name) : folder; };

    if (!wanted.empty()) {
        made.stem = text(talcite::fs::from_string(wanted).stem());
    } else {
        Look look;

        look.name = incoming.filename();

        const bool edition = on.layout == Layout::plex && edition_of(look.name).has_value();
        const std::string label = version_label(look);

        // The name with the label, and with a number from the second on.
        const auto named = [&](int count) {
            const std::string tail = count > 1 ? " " + std::to_string(count) : std::string{};

            return edition ? stem + " {edition-" + label + tail + "}" : stem + " - " + label + tail;
        };

        int count = 1;

        made.stem = named(count);

        while (stdfs::exists(on.root / placed(made.stem) / talcite::fs::from_string(made.stem + text(extension)), why)) made.stem = named(++count);
    }

    made.folder = placed(made.stem);

    return made;
}

// A path of the item under the version's name: a file in the film's folder that starts with the
// film's stem takes the version's stem, and with an edition of Plex everything the item puts in
// that folder goes to the edition's own.
stdfs::path versioned_path(const stdfs::path& at, const stdfs::path& folder, const std::string& stem, const Versioned& version) {
    if (at.parent_path() != folder) return at;

    return version.folder / restemmed(at, stem, version.stem).filename();
}

}

// The old file under the name the person gave it (`displaced`), together with the files named after
// it (`companions`): renamed in place before the new one comes, so that the new one may take the
// old name. Nothing when the name stays. A film's old version, and a track an album meets.
std::vector<Step> displacing(const stdfs::path& root, const std::string& displaced, const stdfs::path& rival) {
    if (displaced.empty() || displaced == text(rival.filename())) return {};

    const stdfs::path folder = rival.parent_path();
    const std::string fresh = text(talcite::fs::from_string(displaced).stem());

    std::vector<Step> made{Moved{rival, folder / talcite::fs::from_string(displaced)}};

    for (const stdfs::path& each : companions(root / rival, listed(root / folder)))
        made.push_back(Moved{each.lexically_relative(root), folder / renamed(each, root / rival, fresh)});

    return made;
}

namespace {

// Whether a step takes something away from the place of this key before the item fills it: the
// trash, or the old version renamed.
bool clearing(const Step& step, const std::string& key) {
    if (const auto* thrown = std::get_if<Trashed>(&step)) return unicode::caseless(text(thrown->from)) == key;

    if (const auto* moved = std::get_if<Moved>(&step)) return unicode::caseless(text(moved->from)) == key;

    return false;
}

// What already stands in the library where a dropped film goes, and what the plan does about it.
// Every file the item brings onto a taken place is compared with the one there (`same_bytes`):
//
// - Everything taken holds the same bytes: the film is already in the library. The copies are left
// out together with the folders that already stand; what is new (a subtitle the library lacks)
// still comes, and when nothing is, the item is present (`present`) and nothing happens to it: the
// source stays where it was, also when moving, since the program deletes nothing on its own. - The
// film's one video differs from the video standing there: it is another version of the same film,
// because its place in the layout comes from the same title and year. The video standing there is
// the rival (`rival`), and `rivalry` says what happens: the new file joins as a version beside it,
// under the name with a label (`versioned_as`), its companions following, or it takes the place of
// the old one, which goes to the library's trash with the companions it would cover. - Anything
// else (two videos, a companion that differs while the video is the same) stays a clash, for the
// person to sort out.
//
// A folder that already stands is not made again. Called once for a fresh item, its steps as the
// layout gave them; an item already present or with a rival is left as it is.
void faced(const Library& on, Placement& one) {
    const stdfs::path& root = on.root;

    std::error_code why;

    std::vector<std::size_t> same;
    std::vector<std::size_t> other;

    for (std::size_t at = 0; at < one.steps.size(); ++at) {
        const auto* brought = std::get_if<Brought>(&one.steps[at]);

        if (brought == nullptr || !stdfs::is_regular_file(root / brought->at, why)) continue;

        (same_bytes(brought->origin, root / brought->at) ? same : other).push_back(at);
    }

    if (same.empty() && other.empty()) return;

    const auto standing = [&root](const Step& step) {
        std::error_code why;

        const auto* made = std::get_if<Made>(&step);

        return made != nullptr && stdfs::is_directory(root / made->at, why);
    };

    const auto video = [&one](std::size_t at) { return media(std::get<Brought>(one.steps[at]).at) == Media::video; };

    const std::size_t videos = static_cast<std::size_t>(std::count_if(one.steps.begin(), one.steps.end(), [](const Step& step) {
        const auto* brought = std::get_if<Brought>(&step);

        return brought != nullptr && media(brought->at) == Media::video;
    }));

    if (other.empty()) {
        std::vector<Step> kept;

        for (std::size_t at = 0; at < one.steps.size(); ++at)
            if (std::find(same.begin(), same.end(), at) == same.end() && !standing(one.steps[at])) kept.push_back(one.steps[at]);

        const bool bringing = std::any_of(kept.begin(), kept.end(), [](const Step& step) { return std::holds_alternative<Brought>(step); });

        one.steps = bringing ? std::move(kept) : std::vector<Step>{};
        one.present = !bringing;

        return;
    }

    const std::size_t differing_videos = static_cast<std::size_t>(std::count_if(other.begin(), other.end(), video));

    if (videos != 1 || differing_videos != 1) return;

    const std::size_t main = *std::find_if(other.begin(), other.end(), video);
    const Brought film = std::get<Brought>(one.steps[main]);
    const std::string stem = text(film.at.stem());

    // A differing companion that is not named after the video cannot follow it under a new name,
    // nor be covered without asking: that stays a clash.
    for (const std::size_t at : other)
        if (at != main && !text(std::get<Brought>(one.steps[at]).at.filename()).starts_with(stem)) return;

    one.rival = film.at;

    // The name a new version gets by the proposal, whatever the answer: the window of the clash
    // offers it.
    const Versioned offer = versioned_as(on, {}, film.at.parent_path(), stem, film.origin, film.at.extension());

    one.suggested = offer.folder / talcite::fs::from_string(offer.stem + text(film.at.extension()));

    std::vector<Step> made;

    if (one.rivalry == Rivalry::replace) {
        for (std::size_t at = 0; at < one.steps.size(); ++at) {
            if (standing(one.steps[at])) continue;

            if (std::find(same.begin(), same.end(), at) != same.end()) continue;

            if (std::find(other.begin(), other.end(), at) != other.end()) made.push_back(Trashed{std::get<Brought>(one.steps[at]).at});

            made.push_back(one.steps[at]);
        }

        one.steps = std::move(made);

        return;
    }

    // A version beside the old one, or apart in Plex (`versioned_as`), the old one renamed first
    // when the person gave it a new name (`displacing`).
    const stdfs::path folder = film.at.parent_path();
    const Versioned version = versioned_as(on, one.versioned, folder, stem, film.origin, film.at.extension());

    made = displacing(root, one.displaced, film.at);

    // The files the renamed old version takes away, under their old names.
    std::vector<std::string> away;

    for (const Step& step : made) away.push_back(unicode::caseless(text(std::get<Moved>(step).from)));

    if (version.folder != folder && !stdfs::is_directory(root / version.folder, why)) made.push_back(Made{version.folder});

    for (std::size_t at = 0; at < one.steps.size(); ++at) {
        Step step = one.steps[at];

        if (standing(step)) continue;

        if (auto* brought = std::get_if<Brought>(&step)) {
            const stdfs::path renamed = versioned_path(brought->at, folder, stem, version);
            const bool leaving = std::find(away.begin(), away.end(), unicode::caseless(text(renamed))) != away.end();

            // An identical companion that keeps its name is already there, unless the old version
            // takes it away with its new name.
            if (renamed == brought->at && !leaving && std::find(same.begin(), same.end(), at) != same.end()) continue;

            brought->at = renamed;
        } else if (auto* wrote = std::get_if<Wrote>(&step)) {
            wrote->at = versioned_path(wrote->at, folder, stem, version);
            wrote->fresh = !stdfs::exists(root / wrote->at, why);
        }

        made.push_back(std::move(step));
    }

    one.steps = std::move(made);
}

std::set<std::size_t> arrived_together(const Library& on, Plan& plan, const std::vector<bool>& taking, bool dropping,
                                       std::vector<std::optional<stdfs::path>>& videos);

bool beside(const Placement& one, const Placement& other);

// The steps both settlings share, tidying up (`settle`) and a drop (`settle_dropped`), each once;
// where the two differ, the difference is told at both.

// Whether a dropped item settles by its approval and becomes certain: approved (`approved`),
// following a recognition or a chosen candidate, with steps from the layout (a series may have
// none, when the places of all its episodes are taken; its clashes then say so), and not laid down
// as it is. Tidying up asks less on purpose: an item in the library may be approved by the ledger
// alone, and approved in its place without steps it is in order (`settle`).
bool settles(const Placement& one) {
    return approved(one) && (one.chosen || one.recognition) && (!one.steps.empty() || serialized(one)) && !one.as_is;
}

// Whether the item's target stands on disk under another spelling ("heat (1995)" for "Heat
// (1995)"), which takes it, when tidying up and on a drop alike: a case-sensitive disk keeps both
// side by side, but a share seen from Windows or macOS, and the media server, take them for one
// name. So does a target whose folder stands under another spelling ("the beatles" for "The
// Beatles/Abbey Road"), since the move would make a second folder beside it. Each level of the
// target is checked against one listing of the folder it lies in, read once for all the items aimed
// there and kept in `listings`; the item itself, renamed only in case, is no clash. A folder is
// listed only when an item that is asked about needs it.
bool spelled_otherwise(const stdfs::path& root, const Placement& one, std::map<stdfs::path, Folder>& listings) {
    stdfs::path parent;

    for (const stdfs::path& part : one.to) {
        auto found = listings.find(parent);

        if (found == listings.end()) found = listings.emplace(parent, listed(root / parent)).first;

        const Folder& around = found->second;
        const std::string key = unicode::caseless(text(part));

        auto at = std::lower_bound(around.lows.begin(), around.lows.end(), key,
                                   [&around](std::size_t which, const std::string& wanted) { return around.all[which].low < wanted; });

        bool exact = false;

        for (; at != around.lows.end() && around.all[*at].low == key; ++at) {
            const Listed& there = around.all[*at];

            std::error_code why;

            if (there.path.filename() == part) exact = true;
            else if (!stdfs::equivalent(there.path, root / one.from, why)) return true;
        }

        // Nothing deeper stands where this level does not.
        if (!exact) return false;

        parent /= part;
    }

    return false;
}

// A settling in progress, of a drop (`settle_dropped`) or of tidying up (`settle`): the plan, which
// items ask the disk anew (`fresh`, or all), what each item wants to stand as, its own clashes (a
// series' episodes), which items are series, the video each film follows when versions meet, the
// items whose versions came together and were drawn anew, the targets grouped by their key,
// whether each item's targets stand on disk, and which items clash or find their target taken.
struct Standings {
    // A settling of `given` with nothing known yet, asking anew what `asked` says.
    Standings(Plan& given, const std::optional<std::set<std::size_t>>& asked)
        : plan(given), fresh(asked), wanted(given.placements.size(), Standing::unknown), own(given.placements.size()),
          serials(given.placements.size(), false), videos(given.placements.size()), stands(given.placements.size()),
          clashing(given.placements.size(), false), blocked(given.placements.size(), false) {}

    // Whether the item asks the disk now: every item without choices made (`fresh`), the items the
    // choices were about, and any item without findings yet. The others take what the disk said
    // from their findings, which hold what the last settling learned.
    [[nodiscard]] bool asks(std::size_t at) const { return !fresh || fresh->contains(at) || !plan.placements[at].findings; }

    // Whether the item looks at its targets anew: one that asks, or one drawn anew because its
    // versions came together.
    [[nodiscard]] bool looked_anew(std::size_t at) const { return asks(at) || anew.contains(at); }

    Plan& plan;
    const std::optional<std::set<std::size_t>>& fresh;
    std::vector<Standing> wanted;
    std::vector<std::vector<Clash>> own;
    std::vector<bool> serials;
    std::vector<std::optional<stdfs::path>> videos;
    std::set<std::size_t> anew;
    std::map<std::string, Aimed> aimed;
    std::vector<std::vector<bool>> stands;
    std::vector<bool> clashing;
    std::vector<bool> blocked;
};

// What each item wants to stand as, and the steps that go with it. An approved item (`approved`)
// goes to its place from the layout and is certain. One waiting for approval keeps the place the
// layout gives what it is proposed to be, as doubtful, so that its rows show what approving it
// does; only when the person brings it in as it is (`Placement::brought`) does it go, under its
// own name, into the folder pointed at, which is also the only way in for a thing nothing is known
// about. A film the library already holds byte for byte (`twinned`) brings nothing.
void wished(Standings& now) {
    Plan& plan = now.plan;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        Placement& one = plan.placements[at];
        const bool asked = now.asks(at);
        Standing& wanted = now.wanted[at];

        if (one.twin) {
            one.present = true;
            one.steps.clear();
        }

        // Approved and arranged: steps from the layout, not those of an item laid down as it is; a
        // series may have none, when the places of all its episodes are taken, and its clashes say
        // so below. Anything else with a recognition waits as doubtful; without one, a thing that
        // cannot be arranged stays unknown, whatever candidate it follows.
        if (settles(one)) wanted = Standing::certain;
        else if (one.recognition) wanted = Standing::doubtful;

        // What goes to its place from the layout: the certain, and what waits for approval unless it
        // is brought in as it is.
        const bool arranged = wanted == Standing::certain || (wanted == Standing::doubtful && !one.brought);

        // A series knows the clashes of its episodes; it already has its steps from `redrawn`. The
        // episodes a season holds in another version are the person's to settle (`contests`), as
        // an album's tracks are.
        if (arranged && serialized(one) && asked) {
            const Laid& laid = remembered(plan.library, one, *identity_of(one));

            now.own[at] = laid.clashes;
            one.contests = laid.contests;
        } else if (arranged && serialized(one)) {
            now.own[at] = one.findings->own;
        }

        // A film goes to its place from the layout, where the library may already hold it (`faced`):
        // then it is there already, or it is another version, which the person settles. An album
        // merges with the one standing at its place (`met`), and the tracks and files it meets
        // there are the person's to settle too.
        if (asked && arranged && !serialized(one) && !one.present && !disputed(one)) {
            if (const std::optional<Identity> follows = identity_of(one); follows && follows->kind == Kind::album)
                met(plan.library, plan.readers, one);
            else faced(plan.library, one);
        }

        // A thing the library already holds is in order once approved, and a copy at once; one
        // waiting for approval stays doubtful, approving it brings nothing.
        if (one.present) wanted = one.twin || wanted == Standing::certain ? Standing::tidy : Standing::doubtful;
        else if (disputed(one)) wanted = Standing::doubtful;

        if (asked && one.brought && wanted != Standing::certain && wanted != Standing::tidy && !disputed(one)) as_is(one, plan.into);

        // A thing nothing is known about has no place from the layout, whatever candidate it
        // follows: it comes in only as it is.
        if (asked && wanted == Standing::unknown && !one.brought) {
            one.to.clear();
            one.steps.clear();
        }

        for (Step& step : one.steps)
            if (auto* file = std::get_if<Brought>(&step)) file->moved = plan.moving;
    }
}

// Versions of one film that come to one place: the better one goes there, and each other one faces
// it as another version at its place (`arrived_together`). What it changed is asked about anew
// (`Standings::anew`), and stands as an item drawn so would: waiting for an answer about the
// version it faces.
void rejoined(Standings& now) {
    Plan& plan = now.plan;

    std::vector<bool> taking(plan.placements.size(), false);

    for (std::size_t at = 0; at < plan.placements.size(); ++at)
        taking[at] = now.wanted[at] == Standing::certain || (now.wanted[at] == Standing::doubtful && !plan.placements[at].brought);

    std::vector<std::optional<stdfs::path>> videos(plan.placements.size());

    now.anew = arrived_together(plan.library, plan, taking, true, videos);

    for (const std::size_t at : now.anew) {
        const Placement& one = plan.placements[at];

        if (settles(one)) now.wanted[at] = Standing::certain;
        else if (one.recognition) now.wanted[at] = Standing::doubtful;

        if (disputed(one)) now.wanted[at] = Standing::doubtful;
    }
}

// Where the items aim, grouped by a key without case and Unicode form: "Heat (1995)" and "heat
// (1995)" are one folder on Windows and macOS, and a library is often shared with them over the
// network, so two such targets are a clash on Linux too. Whether each target stands on disk is
// asked, or taken from the item's findings; a film's own folder waiting for it does not stand in
// its way (`awaiting`).
void aimed_at(Standings& now) {
    Plan& plan = now.plan;
    const stdfs::path& root = plan.library.root;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        const std::vector<stdfs::path> all = targets(plan.placements[at]);

        // Which of the targets are files the item brings, in the order of `targets`.
        std::vector<bool> files;

        for (const Step& step : plan.placements[at].steps) {
            if (std::holds_alternative<Made>(step)) files.push_back(false);
            else if (std::holds_alternative<Brought>(step)) files.push_back(true);
        }

        if (now.looked_anew(at)) {
            for (std::size_t index = 0; index < all.size(); ++index) {
                std::error_code why;

                const bool folder = index < files.size() && !files[index];
                const bool there = stdfs::exists(stdfs::symlink_status(root / all[index], why));

                now.stands[at].push_back(there && !(folder && awaiting(plan.library, plan.placements[at], all[index])));
            }
        } else {
            now.stands[at] = plan.placements[at].findings->stands;
        }

        for (std::size_t index = 0; index < all.size(); ++index) {
            Aimed& slot = now.aimed[unicode::caseless(text(all[index]))];

            if (slot.which.empty()) {
                slot.where = all[index];
                slot.index = index;
            }

            slot.which.push_back(at);
            slot.filed = slot.filed || (index < files.size() && files[index]);
        }
    }
}

// The clashes of a drop, anew: the items' own (a series' episodes), another version that cannot
// stand beside the one it faces, and a target that stands on disk or that two things a carry-out
// would bring aim at. One waiting for approval finds a place taken by those, but takes it from
// nobody; a place the item itself clears first (a version that replaces the old file, or the old
// one renamed) is not taken.
void crowded_out(Standings& now) {
    Plan& plan = now.plan;

    plan.clashes.clear();

    for (std::vector<Clash>& some : now.own)
        for (const Clash& one : some) plan.clashes.push_back(one);

    const auto clears = [&plan](std::size_t at, const stdfs::path& where) {
        const std::string key = unicode::caseless(text(where));

        return std::any_of(plan.placements[at].steps.begin(), plan.placements[at].steps.end(),
                           [&key](const Step& step) { return clearing(step, key); });
    };

    for (std::size_t at = 0; at < plan.placements.size(); ++at)
        if (const Placement& one = plan.placements[at]; one.coming && !one.rival) {
            now.clashing[at] = true;
            plan.clashes.push_back(Clash{one.to, {one.from}});
        }

    for (const auto& [key, slot] : now.aimed) {
        const std::vector<std::size_t>& which = slot.which;

        // The target as its first item spells it, which is the spelling the disk is asked about.
        const std::vector<bool>& first = now.stands[which.front()];
        const bool there = slot.index < first.size() && first[slot.index];

        const bool stood = there && !std::all_of(which.begin(), which.end(), [&](std::size_t at) { return clears(at, slot.where); });

        // A folder that several arranged items make and none of them fills with a file of the same
        // name is made once, by the first: two episodes of a new series, two albums of a new artist.
        // A folder brought in as it is stays a folder of its own, so it still clashes with another.
        if (!stood && !slot.filed && std::none_of(which.begin(), which.end(), [&plan](std::size_t at) { return plan.placements[at].brought; }))
            continue;

        // Of the items aiming here, those a carry-out would bring: the certain and those brought in
        // as they are. One waiting for approval takes the place from nobody, it only finds it taken,
        // on disk or by one of those; so two of them never block each other's approval. Versions of
        // one film that come together share the place (`beside`).
        const auto carried = [&](std::size_t at) { return now.wanted[at] == Standing::certain || plan.placements[at].brought; };

        for (const std::size_t at : which) {
            const bool crowded = std::any_of(which.begin(), which.end(), [&](std::size_t other) { return other != at && carried(other) && !beside(plan.placements[at], plan.placements[other]); });

            if (now.clashing[at] || !(stood || crowded)) continue;

            now.clashing[at] = true;
            plan.clashes.push_back(Clash{plan.placements[at].to, {plan.placements[at].from}});
        }
    }
}

// A target under another spelling on disk is taken (`spelled_otherwise`), as when tidying up; a
// series adds to its folder, and its episodes know their own clashes, and a film the library
// already holds goes nowhere.
void misspelled(Standings& now) {
    Plan& plan = now.plan;

    std::map<stdfs::path, Folder> listings;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        const Placement& one = plan.placements[at];

        if (one.steps.empty() || one.to.empty() || one.present || serialized(one)) continue;

        now.blocked[at] = now.looked_anew(at) ? spelled_otherwise(plan.library.root, one, listings) : one.findings->blocked;

        if (now.blocked[at] && !now.clashing[at]) {
            now.clashing[at] = true;
            plan.clashes.push_back(Clash{one.to, {one.from}});
        }
    }
}

// The standings themselves, and the findings of the items that looked anew. A series from which
// nothing will come, because every episode's place is taken, is a clash. Doubts are told, not
// weighed, unlike when tidying up: a dropped thing's doubts speak of its source (tags that name the
// album otherwise than its folder, videos a series leaves behind outside), which the drop leaves as
// it is, while what comes in is what the person approved.
void stood_down(Standings& now) {
    Plan& plan = now.plan;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        Placement& one = plan.placements[at];

        one.standing = now.clashing[at] || (one.steps.empty() && !now.own[at].empty()) ? Standing::clashing : now.wanted[at];

        if (now.looked_anew(at))
            one.findings = std::make_shared<const Findings>(Findings{std::move(now.own[at]), now.blocked[at], std::move(now.stands[at])});
    }
}

// The standings of a drop: what each item wants (`wished`), its versions that came together
// (`rejoined`), where everything aims (`aimed_at`), the clashes (`crowded_out`, `misspelled`), and
// the standing it gets (`stood_down`). What only the disk tells (a series' episode clashes, what
// stands where a film goes, the files an item brings as it is, whether each target stands) is
// asked anew for every item, or, after choices about some items (`fresh`), for those; the others
// take it from their findings, which hold what the last settling learned.
void settle_dropped(Plan& plan, const std::optional<std::set<std::size_t>>& fresh) {
    Standings now{plan, fresh};

    wished(now);
    rejoined(now);
    aimed_at(now);
    crowded_out(now);
    misspelled(now);
    stood_down(now);
}

// A loose film whose folder from the layout already stands with another version of the same film in
// it: a video named after the film, of other bytes (an identical one makes the item a copy,
// `duplicated`). The video standing there is the rival (`rival`), and `rivalry` says what happens,
// as on a drop (`faced`): the film joins as a version beside it, under its name with a label
// (`versioned_as`), its companions and NFO following, or it takes the place of the old video, which
// goes to the library's trash together with the files the item would cover. Only a film that is
// certain (by recognition or by the person's candidate) is looked at, since the folder's name is
// the film's; and only one that would move into the folder, not a folder moved as a whole, which
// would have to be merged, nor a folder that holds several films. A video that lies in the folder
// already faces another video there only when the folder holds nothing but files of this one film
// that `grouped` set apart (a film and its copy, two downloads), and only one under the film's
// name, then even one of the same bytes: the window of the clash says so. Called once for a fresh
// item; one with a rival is left as it is.
void hosted(const Library& on, Placement& one) {
    const stdfs::path& root = on.root;

    std::error_code why;

    if (one.rival || one.twin || one.steps.empty()) return;

    const bool inside = one.from.parent_path() == one.to;

    if (!one.chosen && (!one.recognition || standing_of(*one.recognition) != Standing::certain)) return;

    if (!stdfs::is_regular_file(root / one.from, why) || !stdfs::is_directory(root / one.to, why)) return;

    if (std::any_of(one.steps.begin(), one.steps.end(), [](const Step& step) { return std::holds_alternative<Made>(step); }))
        return;

    const auto main = std::find_if(one.steps.begin(), one.steps.end(), [&one](const Step& step) {
        const auto* moved = std::get_if<Moved>(&step);

        return moved != nullptr && moved->from == one.from;
    });

    if (main == one.steps.end()) return;

    const Moved film = std::get<Moved>(*main);
    const std::vector<stdfs::path> there = films_in(listed(root / one.to));
    const std::vector<Group> groups = grouped(there, text(one.to.filename()));

    if (there.empty()) return;

    if (!inside && groups.size() != 1) return;

    if (inside && (groups.size() < 2 || std::any_of(groups.begin(), groups.end(), [&groups](const Group& each) {
                       return unicode::caseless(each.base) != unicode::caseless(groups.front().base);
                   })))
        return;

    // The rival is a video named after the film as the layout names it, the one under exactly the
    // film's name first; a video named otherwise may be another film put there, so that stays a
    // clash, and so does a video of the same bytes coming from elsewhere. In the folder only the
    // video under exactly the film's name stands in the way: the others go elsewhere themselves,
    // and when they meet at one place, they face each other as versions arriving together.
    const std::string stem = text(film.to.stem());
    const stdfs::path own = (root / one.from).lexically_normal();

    std::optional<stdfs::path> rival;

    for (const stdfs::path& each : there)
        if (each.lexically_normal() != own &&
            (each.filename() == film.to.filename() || (!inside && !rival && text(each.stem()).starts_with(stem))))
            rival = each;

    if (!rival || (!inside && same_bytes(root / one.from, *rival))) return;

    one.rival = rival->lexically_relative(root);

    // The name a new version gets by the proposal, whatever the answer: the window of the clash
    // offers it.
    const Versioned offer = versioned_as(on, {}, one.to, stem, one.from, film.to.extension());

    one.suggested = offer.folder / talcite::fs::from_string(offer.stem + text(film.to.extension()));

    std::vector<Step> made;

    if (one.rivalry == Rivalry::replace) {
        made.push_back(Trashed{*one.rival});

        for (const Step& step : one.steps) {
            if (const auto* moved = std::get_if<Moved>(&step);
                moved != nullptr && moved->to != *one.rival && stdfs::exists(root / moved->to, why))
                made.push_back(Trashed{moved->to});

            made.push_back(step);
        }

        one.steps = std::move(made);

        return;
    }

    // A version beside the old one, or apart in Plex (`versioned_as`), the old one renamed first
    // when the person gave it a new name (`displacing`).
    const Versioned version = versioned_as(on, one.versioned, one.to, stem, one.from, film.to.extension());

    made = displacing(root, one.displaced, *one.rival);

    if (version.folder != one.to && !stdfs::is_directory(root / version.folder, why)) made.push_back(Made{version.folder});

    for (Step step : one.steps) {
        if (auto* moved = std::get_if<Moved>(&step)) {
            moved->to = versioned_path(moved->to, one.to, stem, version);
        } else if (auto* wrote = std::get_if<Wrote>(&step)) {
            wrote->at = versioned_path(wrote->at, one.to, stem, version);
            wrote->fresh = !stdfs::exists(root / wrote->at, why);
        }

        made.push_back(std::move(step));
    }

    one.steps = std::move(made);
}

// Whether an item with a rival (`hosted`) lands on something: any of its targets stands, unless the
// item sends it to the trash or moves it away (the old version renamed) first.
bool crowding(const stdfs::path& root, const Placement& one, Listings* listings) {
    std::vector<stdfs::path> cleared;

    for (const Step& step : one.steps) {
        if (const auto* thrown = std::get_if<Trashed>(&step)) cleared.push_back(thrown->from);

        const auto* moved = std::get_if<Moved>(&step);

        if (moved == nullptr) continue;

        if (std::find(cleared.begin(), cleared.end(), moved->to) == cleared.end() && occupied(root, moved->from, moved->to, listings)) return true;

        // What moved away leaves its place free for the steps after it: the old version renamed.
        cleared.push_back(moved->from);
    }

    return false;
}

// A film that comes to its place in this plan with one video: where that video is before the
// carry-out (`video`, a full path) and where the plan puts it (`at`, in the library).
struct Arrival {
    stdfs::path video;
    stdfs::path at;
};

// The place a path of the item reaches through the item's moves, in their order: what a move takes
// along lies under its target afterwards.
stdfs::path carried_along(const stdfs::path& start, const std::vector<Step>& steps) {
    stdfs::path at = start;

    for (const Step& step : steps) {
        const auto* moved = std::get_if<Moved>(&step);

        if (moved == nullptr) continue;

        if (const std::optional<stdfs::path> carried = twa::moved_along(at, moved->from, moved->to)) at = *carried;
    }

    return at;
}

// The one video the disk holds of an item, as an absolute path: the item itself, a loose film, or
// the one film in its folder; an empty path when it is no video or its folder holds more or none.
stdfs::path sole_video(const Library& on, const Placement& one) {
    const stdfs::path at = on.root / one.from;

    std::error_code why;

    if (stdfs::is_regular_file(at, why)) return media(one.from) == Media::video ? at : stdfs::path{};

    const std::vector<stdfs::path> videos = films_in(listed(at));

    return videos.size() == 1 ? videos.front() : stdfs::path{};
}

// The one video of a film that comes to its place in this plan, or nothing: a film of a single
// video (`identity_of`), with steps, neither a copy (`twin`) nor present already, without another
// version standing at its place (`rival` from the disk) and not brought in as it is. On a drop the
// video is the one file brought that is a video; when tidying it is the one the disk holds of the
// item (`sole_video`), followed through the item's moves to its place. What the disk said is kept
// in `video`, and a video already there is not asked of the disk again.
std::optional<Arrival> arriving(const Library& on, const Placement& one, bool dropping, std::optional<stdfs::path>& video) {
    if (one.steps.empty() || one.twin || one.present || one.brought || one.as_is) return std::nullopt;

    if (one.rival && !one.coming) return std::nullopt;

    const std::optional<Identity> follows = identity_of(one);

    if (!follows || follows->kind != Kind::movie) return std::nullopt;

    // An item already facing its leader goes, as far as the place is concerned, where the leader's
    // video does: its own steps have the name with a label by now.
    const auto placed = [&one](stdfs::path at) { return one.coming && one.rival ? *one.rival : at; };

    if (dropping) {
        std::optional<Arrival> made;

        for (const Step& step : one.steps)
            if (const auto* brought = std::get_if<Brought>(&step); brought != nullptr && media(brought->at) == Media::video) {
                if (made) return std::nullopt;

                made = Arrival{brought->origin, placed(brought->at)};
            }

        return made;
    }

    if (!video) video = sole_video(on, one);

    if (video->empty()) return std::nullopt;

    return Arrival{*video, placed(carried_along(video->lexically_relative(on.root), one.steps))};
}

// The place a film's video comes to, as a key without case and Unicode form: its folder and its
// name without the extension, since two copies of one film in other containers are as much one
// film at one place as two of the same.
std::string place_of(const Arrival& one) { return unicode::caseless(text(one.at.parent_path() / one.at.stem())); }

// The places an item fills: the folders it makes and what it brings, moves or writes.
std::vector<stdfs::path> filled_by(const Placement& one) {
    std::vector<stdfs::path> made;

    for (const Step& step : one.steps) {
        if (const auto* folder = std::get_if<Made>(&step)) made.push_back(folder->at);
        else if (const auto* brought = std::get_if<Brought>(&step)) made.push_back(brought->at);
        else if (const auto* moved = std::get_if<Moved>(&step)) made.push_back(moved->to);
        else if (const auto* wrote = std::get_if<Wrote>(&step)) made.push_back(wrote->at);
    }

    return made;
}

// Whether a place is among the places filled, without case and Unicode form.
bool among(const std::vector<stdfs::path>& places, const stdfs::path& one) {
    const std::string key = unicode::caseless(text(one));

    return std::any_of(places.begin(), places.end(), [&key](const stdfs::path& each) { return unicode::caseless(text(each)) == key; });
}

// The old version under the name the person gave it (`displaced`) when it is not there yet but
// comes with another item: the video the leader brings (`rival`) and the files the leader puts
// beside it named after it, renamed once they stand, as `displacing` does with what stands.
std::vector<Step> displacing_coming(const std::string& displaced, const stdfs::path& rival, const std::vector<stdfs::path>& leading) {
    if (displaced.empty() || displaced == text(rival.filename())) return {};

    const stdfs::path folder = rival.parent_path();
    const std::string fresh = text(talcite::fs::from_string(displaced).stem());
    const std::string stem = unicode::caseless(text(rival.stem()));

    std::vector<Step> made{Moved{rival, folder / talcite::fs::from_string(displaced)}};

    for (const stdfs::path& each : leading) {
        if (each.parent_path() != folder || unicode::caseless(text(each)) == unicode::caseless(text(rival))) continue;

        const std::string low = unicode::caseless(text(each.filename()));

        if (low.size() > stem.size() && low.starts_with(stem) && (low[stem.size()] == '.' || low[stem.size()] == '-'))
            made.push_back(Moved{each, folder / renamed(each, rival, fresh)});
    }

    return made;
}

// What an item being tidied up leaves where it lies when it does not go: the item itself and every
// other file it would take along, as its moves say; a move of what an earlier move took along
// already is no other file.
std::vector<stdfs::path> left_behind(const Placement& one) {
    std::vector<stdfs::path> made{one.from};
    std::vector<stdfs::path> taken{one.from};

    for (const Step& step : one.steps) {
        const auto* moved = std::get_if<Moved>(&step);

        if (moved == nullptr) continue;

        const bool along = std::any_of(taken.begin(), taken.end(), [&moved](const stdfs::path& each) { return twa::within(moved->from, each); });

        if (!along) made.push_back(moved->from);

        taken.push_back(moved->to);
    }

    return made;
}

// A target of an item under the spelling of the leader's place (`confronted`): the leader's folder
// itself, or a file in it, its folder as the leader spells it, and its name, when it starts with
// the leader's stem but for case, starting with that stem. Two downloads of one film often differ
// only in the case of their names, and a disk that tells case apart would otherwise get two
// folders.
stdfs::path respelled(const stdfs::path& at, const stdfs::path& folder, const std::string& stem) {
    const std::string home = unicode::caseless(text(folder));

    if (unicode::caseless(text(at)) == home) return folder;

    if (unicode::caseless(text(at.parent_path())) != home) return at;

    std::string name = text(at.filename());

    if (name.size() >= stem.size() && unicode::caseless(name.substr(0, stem.size())) == unicode::caseless(stem)) name.replace(0, stem.size(), stem);

    return folder / talcite::fs::from_string(name);
}

// Another version of a film that comes to the same place as the better one in this plan, the
// leader: the item faces the leader's video as it would face one standing there (`faced`,
// `hosted`), only that the leader's files are not there yet but come first. The item's rival is the
// leader's video at its place, and `coming` names the leader and where its video is now. The answer
// (`rivalry`) shapes the steps: beside the leader under the name with a label (`versioned_as`), the
// leader's video renamed first when the person gave it a new name, or in its place, as if alone,
// the leader left out: on a drop it stays outside, when tidying it goes to the library's trash
// first. Beside the leader, a folder the leader makes is not made again. The item's targets take
// the spelling of the leader's place first (`respelled`). Only a film whose every other file is
// named after its video can stand beside another; any other stays as it is, its place taken by the
// leader. Whether it was shaped.
bool confronted(const Library& on, Placement& one, const Placement& leader, const Arrival& mine, const Arrival& theirs, bool dropping) {
    const stdfs::path& rival = theirs.at;
    const stdfs::path folder = rival.parent_path();
    const std::string stem = text(rival.stem());

    std::error_code why;

    std::vector<Step> spelled = one.steps;

    for (Step& step : spelled) {
        if (auto* brought = std::get_if<Brought>(&step)) brought->at = respelled(brought->at, folder, stem);
        else if (auto* moved = std::get_if<Moved>(&step)) moved->to = respelled(moved->to, folder, stem);
        else if (auto* wrote = std::get_if<Wrote>(&step)) wrote->at = respelled(wrote->at, folder, stem);
        else if (auto* made = std::get_if<Made>(&step)) made->at = respelled(made->at, folder, stem);
    }

    for (const Step& step : spelled) {
        stdfs::path at;

        if (const auto* brought = std::get_if<Brought>(&step)) at = brought->at;
        else if (const auto* moved = std::get_if<Moved>(&step); moved != nullptr && moved->from != one.from) at = moved->to;

        if (!at.empty() && at.parent_path() == folder && !text(at.filename()).starts_with(stem)) return false;
    }

    if (!dropping && !stdfs::is_regular_file(on.root / one.from, why)) return false;

    one.steps = std::move(spelled);
    one.to = respelled(one.to, folder, stem);

    const std::vector<stdfs::path> leading = filled_by(leader);
    const stdfs::path extension = mine.at.extension();

    one.rival = rival;

    const Versioned offer = versioned_as(on, {}, folder, stem, mine.video, extension);

    one.suggested = offer.folder / talcite::fs::from_string(offer.stem + text(extension));

    // A folder the leader makes stands by then.
    const auto made_by_leader = [&leading](const Step& step) {
        const auto* made = std::get_if<Made>(&step);

        return made != nullptr && among(leading, made->at);
    };

    std::vector<Step> made;

    // In the leader's place the item goes as if alone, and the carry-out leaves the leader out: on
    // a drop it stays outside, as an old version would stay where it was; when tidying it goes to
    // the library's trash where it lies (`left_behind`), as an old version would, before the item
    // comes.
    if (one.rivalry == Rivalry::replace) {
        if (dropping) return true;

        for (const stdfs::path& each : left_behind(leader)) made.push_back(Trashed{each});

        for (const Step& step : one.steps) made.push_back(step);

        one.steps = std::move(made);

        return true;
    }

    const Versioned version = versioned_as(on, one.versioned, folder, stem, mine.video, extension);

    made = displacing_coming(one.displaced, rival, leading);

    if (version.folder != folder && !stdfs::is_directory(on.root / version.folder, why) && !among(leading, version.folder))
        made.push_back(Made{version.folder});

    for (Step step : one.steps) {
        if (made_by_leader(step)) continue;

        if (auto* brought = std::get_if<Brought>(&step)) {
            brought->at = versioned_path(brought->at, folder, stem, version);
        } else if (auto* moved = std::get_if<Moved>(&step)) {
            moved->to = versioned_path(moved->to, folder, stem, version);
        } else if (auto* wrote = std::get_if<Wrote>(&step)) {
            wrote->at = versioned_path(wrote->at, folder, stem, version);
            wrote->fresh = !stdfs::exists(on.root / wrote->at, why);
        }

        made.push_back(std::move(step));
    }

    one.steps = std::move(made);

    return true;
}

// Whether one version is better than another, as the window of a clash weighs them (`judged`):
// better by its picture, sound and the rest, not only equal or each ahead in something else.
bool outweighs(const Look& one, const Look& other) {
    const std::optional<bool> same = one.size == other.size ? std::optional{same_bytes(one.name, other.name)} : std::optional{false};
    const Weighing weighing = judged(one, other, same);

    return weighing.way == Weighing::Way::better && weighing.side == Side::incoming;
}

// The versions of one film that come to one place in this plan (`place_of`). Two downloads of the
// same film would otherwise both find their place taken, each by the other. The better one, as the
// window of a clash weighs them (`outweighs`), goes to its place, the leader; when none is better
// than all the others, the first of them by name. Each other one is another version at that place
// (`confronted`), asked about as a version standing there would be, so that only it shows the place
// taken. The files are read here, on the pool, only for films that meet so (`looked_here`).
//
// The steps of an item are shaped once: an item that already faces its leader, at the place as the
// leader spells it now, keeps them, and any other one that faced a leader before is drawn anew
// first (`redrawn`); one whose leader changed, or that leads now, or that comes alone again, loses
// its answer about the old leader. Which items changed, so that the plan asks the
// disk about them anew. The videos the disk holds of the items (`arriving`) come in from the
// findings where they are known and go out with what was asked now.
std::set<std::size_t> arrived_together(const Library& on, Plan& plan, const std::vector<bool>& taking, bool dropping,
                                       std::vector<std::optional<stdfs::path>>& videos) {
    std::set<std::size_t> changed;

    std::map<std::string, std::vector<std::size_t>> places;
    std::vector<std::optional<Arrival>> arrivals(plan.placements.size());

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        if (!taking[at]) continue;

        arrivals[at] = arriving(on, plan.placements[at], dropping, videos[at]);

        if (arrivals[at]) places[place_of(*arrivals[at])].push_back(at);
    }

    // The item drawn anew without what the plan said about the other version it faced.
    const auto plain = [&](std::size_t at) {
        Placement& one = plan.placements[at];

        if (one.rival) {
            one = redrawn(on, std::move(one));

            if (dropping)
                for (Step& step : one.steps)
                    if (auto* file = std::get_if<Brought>(&step)) file->moved = plan.moving;
        }

        one.rival.reset();
        one.coming.reset();
        one.suggested.clear();

        changed.insert(at);
    };

    // An item that faced a leader and comes alone now, or that cannot come any more.
    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        const Placement& one = plan.placements[at];

        if (!one.coming) continue;

        const auto found = arrivals[at] ? places.find(place_of(*arrivals[at])) : places.end();

        if (found == places.end() || found->second.size() < 2) {
            plain(at);

            plan.placements[at].rivalry = Rivalry::version;
            plan.placements[at].versioned.clear();
            plan.placements[at].displaced.clear();
        }
    }

    for (auto& [key, which] : places) {
        if (which.size() < 2) continue;

        std::sort(which.begin(), which.end(), [&plan](std::size_t one, std::size_t other) {
            return text(plan.placements[one].from) < text(plan.placements[other].from);
        });

        std::vector<Look> looks;

        for (const std::size_t at : which) looks.push_back(looked_here(arrivals[at]->video, plan.readers.meta));

        std::size_t leading = 0;

        for (std::size_t one = 0; one < which.size(); ++one) {
            bool best = true;

            for (std::size_t other = 0; other < which.size() && best; ++other)
                if (other != one && !outweighs(looks[one], looks[other])) best = false;

            if (best) {
                leading = one;

                break;
            }
        }

        const std::size_t leader = which[leading];

        if (plan.placements[leader].coming) {
            plain(leader);

            plan.placements[leader].rivalry = Rivalry::version;
            plan.placements[leader].versioned.clear();
            plan.placements[leader].displaced.clear();
        }

        const Coming wanted{plan.placements[leader].from, arrivals[leader]->video};

        for (const std::size_t at : which) {
            if (at == leader) continue;

            Placement& one = plan.placements[at];

            // Facing the leader as it comes now: kept. Otherwise drawn anew first, since the place
            // may be spelled otherwise now; the answer goes only with another leader.
            if (one.coming == wanted && one.rival && *one.rival == arrivals[leader]->at) continue;

            if (one.coming) {
                const bool other = one.coming != wanted;

                plain(at);

                if (other) {
                    one.rivalry = Rivalry::version;
                    one.versioned.clear();
                    one.displaced.clear();
                }
            }

            one.coming = wanted;

            const std::optional<Arrival> mine = arriving(on, one, dropping, videos[at]);

            if (mine) (void)confronted(on, one, plan.placements[leader], *mine, *arrivals[leader], dropping);

            changed.insert(at);
        }
    }

    return changed;
}

// Whether two items aiming at one place may share it as versions of one film that come together
// (`arrived_together`): one faces the other as its leader, or both face the same leader, and no
// place either of them fills is filled by the other too, unless one of them sends it to the trash
// first. A version that takes the leader's place shares it with the leader, which goes to the trash
// or stays outside (`confronted`). Another version that could not be shaped finds its place taken
// on its own and takes it from nobody.
bool beside(const Placement& one, const Placement& other) {
    const auto leads = [](const Placement& follower, const Placement& leader) {
        return follower.coming && follower.coming->item == leader.from;
    };

    const auto shares = [&leads](const Placement& follower, const Placement& leader) {
        return leads(follower, leader) && (!follower.rival || follower.rivalry == Rivalry::replace);
    };

    const bool siblings = one.coming && other.coming && one.coming->item == other.coming->item;

    if (!leads(one, other) && !leads(other, one) && !siblings) return false;

    if (shares(one, other) || shares(other, one)) return true;

    std::vector<stdfs::path> thrown;

    for (const Placement* each : {&one, &other})
        for (const Step& step : each->steps)
            if (const auto* trashed = std::get_if<Trashed>(&step)) thrown.push_back(trashed->from);

    const std::vector<stdfs::path> theirs = filled_by(other);

    for (const stdfs::path& at : filled_by(one))
        if (among(theirs, at) && !among(thrown, at)) return false;

    return true;
}

}

namespace {

// The series of a tidy-up know the clashes of their episodes and already have their steps from
// `redrawn`; a taken series folder is not a clash, because the series adds to it. Every other item
// that asks the disk learns whether another version of its film stands where it goes (`hosted`).
void own_found(const Library& on, Standings& now) {
    for (std::size_t at = 0; at < now.plan.placements.size(); ++at) {
        Placement& one = now.plan.placements[at];

        // Only a series has second files of an episode in a tidy-up; what follows something else
        // now has none left from before.
        if (!serialized(one)) {
            if (now.asks(at)) {
                hosted(on, one);
                one.contests.clear();
            }

            continue;
        }

        // The second files of an episode are the person's to settle (`contests`), as when dropping
        // in.
        if (now.asks(at)) {
            const Laid& laid = remembered(on, one, *identity_of(one));

            now.own[at] = laid.clashes;
            one.contests = laid.contests;
        } else {
            now.own[at] = one.findings->own;
        }

        now.serials[at] = true;
    }
}

// Versions of one film that come to one place: the better one goes there, and each other one faces
// it as another version at its place (`arrived_together`). An item this changed is asked about anew
// (`Standings::anew`), and one that comes alone again may meet a version standing at its place.
void versions_met(const Library& on, Standings& now) {
    Plan& plan = now.plan;

    std::vector<bool> taking(plan.placements.size(), false);

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        taking[at] = !plan.placements[at].steps.empty();

        if (!now.asks(at)) now.videos[at] = plan.placements[at].findings->video;
    }

    now.anew = arrived_together(on, plan, taking, false, now.videos);

    for (const std::size_t at : now.anew) hosted(on, plan.placements[at]);
}

// Where the items of a tidy-up aim, grouped by a key without case and Unicode form, as in a drop. A
// copy on its way to the trash (`duplicated`) aims nowhere.
void targets_grouped(Standings& now) {
    Plan& plan = now.plan;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        if (plan.placements[at].steps.empty() || plan.placements[at].twin) continue;

        Aimed& slot = now.aimed[unicode::caseless(text(plan.placements[at].to))];

        if (slot.which.empty()) slot.where = plan.placements[at].to;

        slot.which.push_back(at);
    }
}

// The clashes of a tidy-up, anew. Another version that cannot stand beside the one it faces finds
// its place taken by it. Every item aiming at a place clashes when what it moves onto stands
// already (asked, or as its findings remember it; a target that stands on disk under another
// spelling is taken too, `spelled_otherwise`), and with any other aiming there, save versions of
// one film that come together (`beside`). The series' own clashes come last.
void clashes_found(const Library& on, Standings& now) {
    Plan& plan = now.plan;
    const stdfs::path& root = on.root;

    plan.clashes.clear();

    std::map<stdfs::path, Folder> listings;

    for (std::size_t at = 0; at < plan.placements.size(); ++at)
        if (plan.placements[at].coming && !plan.placements[at].rival) now.clashing[at] = true;

    for (const auto& [key, slot] : now.aimed) {
        const std::vector<std::size_t>& which = slot.which;

        bool stood = false;

        for (const std::size_t at : which) {
            std::error_code why;

            const Placement& one = plan.placements[at];

            if (now.serials[at]) continue;

            if (!now.looked_anew(at)) now.blocked[at] = one.findings->blocked;
            else if (one.rival) now.blocked[at] = crowding(root, one, plan.readers.listings.get());
            else now.blocked[at] = taken(root, one, stdfs::is_directory(root / one.from, why), plan.readers.listings.get()) || spelled_otherwise(root, one, listings);

            if (now.blocked[at]) stood = true;
        }

        Clash clash;
        clash.at = slot.where;

        for (const std::size_t at : which) {
            const bool crowded = std::any_of(which.begin(), which.end(), [&](std::size_t other) {
                return other != at && !beside(plan.placements[at], plan.placements[other]);
            });

            now.clashing[at] = now.clashing[at] || stood || crowded;

            if (now.clashing[at]) clash.from.push_back(plan.placements[at].from);
        }

        if (!clash.from.empty()) plan.clashes.push_back(std::move(clash));
    }

    for (const std::vector<Clash>& some : now.own)
        for (const Clash& one : some) plan.clashes.push_back(one);
}

// The standings of a tidy-up, and the findings of the items that looked anew. A copy of another
// film waits for the person's tick before it goes to the trash. Only what is approved settles: in
// its place it is in order, with something to do it is certain. A drop asks more (`settles`),
// since what comes from outside needs an identity to have a place at all. An item with doubts is at
// best to confirm; a drop only tells them (`settle_dropped`). A series with a second file of an
// episode still without an answer (`Placement::contests`) waits for it, as a doubtful one.
void standings_given(Standings& now) {
    for (std::size_t at = 0; at < now.plan.placements.size(); ++at) {
        Placement& one = now.plan.placements[at];

        if (now.looked_anew(at)) one.findings = std::make_shared<const Findings>(Findings{now.own[at], now.blocked[at], {}, now.videos[at]});

        if (one.twin) {
            one.standing = Standing::doubtful;

            continue;
        }

        const bool assented = approved(one);
        const bool waiting = std::any_of(one.contests.begin(), one.contests.end(), [&one](const Contest& each) { return ruling_of(one, each) == nullptr; });

        if (!one.recognition && !one.chosen && !assented) one.standing = Standing::unknown;
        else if (one.steps.empty())
            one.standing = !now.own[at].empty() ? Standing::clashing : assented && !waiting ? Standing::tidy : Standing::doubtful;
        else if (now.clashing[at]) one.standing = Standing::clashing;
        else if (one.rival || waiting) one.standing = Standing::doubtful;
        else one.standing = assented ? Standing::certain : Standing::doubtful;

        if (!one.doubts.empty() && (one.standing == Standing::tidy || one.standing == Standing::certain)) one.standing = Standing::doubtful;
    }
}

}

// The clashes and standings of the whole plan, anew (a drop's by `settle_dropped`): the series' own
// clashes and other versions standing where films go (`own_found`), versions that came together
// (`versions_met`), the targets (`targets_grouped`), the clashes (`clashes_found`) and the
// standings (`standings_given`). An item with steps collides with another when both aim at the
// same place, or when its target is taken by something else. The disk tells a whole folder from a
// loose film: an item from a folder has the folder as its source.
//
// Standing: nothing becomes certain or in order without approval (`approved`: by the person, kept
// by the ledger, or an NFO with a database id). Without a recognition, a chosen candidate or an
// approval, unknown; in a clash, clashing; approved, in order without steps and certain with them;
// anything else is to confirm, also an item that already lies where its name would put it: the
// name only proposes, and a name the parser misread would otherwise pass as tidy without a single
// question. An item with doubts is at best to confirm. A copy of another film (`twin`) is to
// confirm and takes no part in clashes. Another version of a film whose folder stands (`hosted`) is
// to confirm too: it waits for the person's answer.
//
// What only the disk tells (another version standing where a film goes, a series' episode clashes,
// whether what an item moves onto is taken) is learned anew for every item, or, after choices about
// some items (`fresh`), for those alone: the disk has not changed in between, and the other items
// take it from their findings (`Placement::findings`), which every settling leaves. So a choice in
// the plan window costs its items, not the whole library; the grouping by target stays whole, since
// it is only memory.
void settle(const Library& on, Plan& plan, const std::optional<std::set<std::size_t>>& fresh) {
    if (plan.cause == Cause::drop) {
        settle_dropped(plan, fresh);

        return;
    }

    Standings now{plan, fresh};

    own_found(on, now);
    versions_met(on, now);
    targets_grouped(now);
    clashes_found(on, now);
    standings_given(now);
}

namespace {

// An album goes to its new place with the same track names, and following a candidate (`noting`)
// it adds album.nfo in the album folder; one that already stands is filled in, like a film's NFO.
Placement redrawn_album(const Library& on, Placement given, const Identity& identity, bool noting, Listings* listings) {
    Placement made = arranged(on, std::move(given), identity, listings);

    if (noting) {
        const Folder around = listed(on.root / made.from);
        const bool there = std::any_of(around.all.begin(), around.all.end(), [](const Listed& one) { return one.low == "album.nfo"; });

        made.steps.push_back(Wrote{made.to / "album.nfo", !there});
    }

    return made;
}

// A series has the steps of its episodes, in the library and from outside it, and following a
// candidate (`noting`), at the end, the NFO steps of the series, seasons and episodes, like a film.
// Episodes numbered across the series take their seasons from the candidate's counts first
// (`renumbered`). A series from outside that leaves videos behind has that doubt (`Doubt::strays`).
Placement redrawn_series(const Library& on, Placement given, const Identity& identity, bool noting) {
    const Candidate* candidate = candidate_of(given);

    renumbered(given, candidate != nullptr ? candidate->seasons : std::map<int, int>{});

    Laid laid = remembered(on, given, identity);

    std::erase(given.doubts, Doubt::strays);

    if (!laid.strays.empty()) given.doubts.push_back(Doubt::strays);

    if (noting)
        for (Wrote& one : described(on, given, identity, laid)) laid.steps.push_back(std::move(one));

    given.to = std::move(laid.to);
    given.steps = std::move(laid.steps);

    return given;
}

// A dropped item has its source outside the library, so an absolute path. Without a video to
// arrange it by, it stays without steps, and only `settle` lays it down as it is, when the person
// brings it in so. A folder with discs in subfolders, with no film on top, is a film on discs, as
// when tidying. Following a candidate (`noting`) a film writes its NFO.
Placement redrawn_outside(const Library& on, Placement given, const Identity& identity, bool noting) {
    const std::vector<Member> members = members_of(given.from, given.along);

    given.to.clear();
    given.steps.clear();

    if (std::error_code why; members.empty() && stdfs::is_directory(given.from, why)) {
        const Folder around = listed(given.from);
        const std::vector<Disc> found = films_in(around).empty() ? discs(given.from) : std::vector<Disc>{};

        if (!found.empty() && identity.kind == Kind::movie) {
            Placement fresh = brought_discs(given.from, found, identity, on);

            given.to = std::move(fresh.to);
            given.steps = std::move(fresh.steps);
            given.doubts = std::move(fresh.doubts);

            if (noting) given.steps.push_back(noted(given, found.front().video, around, true, identity, on));

            return given;
        }
    }

    if (members.empty()) return given;

    std::error_code why;

    const bool folder = stdfs::is_directory(given.from, why);
    const Folder around = folder ? listed(given.from) : listed(given.from.parent_path());

    Placement fresh = laid(given.from, members, around, identity, on);

    given.to = std::move(fresh.to);
    given.steps = std::move(fresh.steps);
    given.doubts = std::move(fresh.doubts);

    if (noting && identity.kind == Kind::movie) given.steps.push_back(noted(given, members.front().video, around, folder, identity, on));

    return given;
}

// A film in the library: the disk tells whether its source is a whole folder or a loose film (with
// the versions and parts that go along), and gives the listing for the companions; discs in
// subfolders count only in a folder with no film on top, as when drawing the plan. The description
// from a source goes into the NFO only following a candidate (`noting`): a recognition from disk
// has nothing to add. A film on discs writes its NFO under the layout's name in the film folder,
// like any other.
Placement redrawn_inside(const Library& on, Placement given, const Identity& identity, bool noting) {
    const stdfs::path root = on.root;
    const stdfs::path at = root / given.from;

    std::error_code why;

    const bool folder = stdfs::is_directory(at, why);
    const Folder around = folder ? listed(at) : listed(at.parent_path());

    std::vector<Member> members;

    if (folder) {
        if (const std::vector<Group> groups = grouped(films_in(around), text(at.filename())); groups.size() == 1) members = groups.front().members;
    } else {
        std::vector<stdfs::path> films{at};

        for (const stdfs::path& one : given.along) films.push_back(root / one);

        for (const Group& group : grouped(films, text(at.parent_path().filename())))
            if (std::any_of(group.members.begin(), group.members.end(), [&at](const Member& one) { return one.video == at; }))
                members = group.members;
    }

    const std::vector<Disc> found = folder && members.empty() && films_in(around).empty() ? discs(at) : std::vector<Disc>{};

    Placement fresh = !found.empty() ? disced(root, at, found, identity, on)
                      : folder       ? boxed(root, at, members, around, identity, on)
                                     : loose(root, members, around, identity, on);

    given.to = std::move(fresh.to);
    given.steps = std::move(fresh.steps);

    const std::optional<stdfs::path> video = !members.empty() ? std::optional{members.front().video}
                                             : !found.empty() ? std::optional{found.front().video}
                                                              : std::nullopt;

    if (noting && video && identity.kind == Kind::movie) given.steps.push_back(noted(given, *video, around, folder, identity, on));

    return given;
}

}

// The item's place and steps anew, for the identity the plan follows now: the chosen candidate's or
// the recognition's, by its kind (`redrawn_album`, `redrawn_series`) or by where its source lies
// (`redrawn_outside` the library, `redrawn_inside` it). An album reads its folders through
// `listings`, when the caller has them. An item without any identity has nowhere to go. Following
// a candidate writes its description into the NFO, but not when the item only keeps an approval
// from the ledger: its NFO was written when the person approved it. A decision taken anew is
// `confirmed`, and writes. A dropped item (its source outside the library) brings files the
// library does not have yet, so it writes even under a kept approval: the episodes a drop adds to
// an approved series have no NFO, nor has a season they open.
Placement redrawn(const Library& on, Placement given, Listings* listings) {
    const bool candidate = candidate_of(given) != nullptr;
    const std::optional<Identity> identity = identity_of(given);

    const bool kept = given.approval && given.approval->way == Approval::Way::follows && !given.confirmed && !given.from.is_absolute();
    const bool noting = candidate && on.described && !kept;

    given.as_is = false;

    if (!identity) {
        given.to.clear();
        given.steps.clear();

        return given;
    }

    if (identity->kind == Kind::album) return redrawn_album(on, std::move(given), *identity, noting, listings);

    if (identity->kind == Kind::series) return redrawn_series(on, std::move(given), *identity, noting);

    if (given.from.is_absolute()) return redrawn_outside(on, std::move(given), *identity, noting);

    return redrawn_inside(on, std::move(given), *identity, noting);
}

// The NFO steps of an item that stands in its place, as the plan sets them up after the moves, each
// as something to fill in, with the season it belongs to: the NFO files it has, or those it would
// get. A film of one video has its NFO (`noted`); a series tvshow.nfo, season.nfo where the layout
// keeps one and the NFO of each episode (`captions`); an album its album.nfo. A file that does not
// stand yet is new (`Wrote::fresh`). Nothing for a film of several videos or for anything without
// an identity to follow; the disk is read directly, so this runs on the pool.
std::vector<Fill> nfos_of(const Library& on, const Placement& one) {
    const std::optional<Identity> identity = identity_of(one);

    if (!identity) return {};

    std::error_code why;

    const auto standing = [&on, &why](const stdfs::path& at) { return stdfs::exists(stdfs::symlink_status(on.root / at, why)); };

    switch (identity->kind) {
        case Kind::movie: {
            if (one.content.empty()) return {};

            const stdfs::path at = on.root / one.from;
            const bool folder = stdfs::is_directory(at, why);

            return {Fill{noted(one, one.content, folder ? listed(at) : listed(at.parent_path()), folder, *identity, on)}};
        }
        case Kind::series: {
            std::vector<Fill> made;

            for (const Caption& each : captions(on, one, *identity, Card{})) {
                const Identity& told = each.cards.front().identity;
                const std::optional<int> season = told.kind == Kind::season    ? told.number
                                                  : told.kind == Kind::episode ? told.parent->number
                                                                               : std::nullopt;

                made.push_back(Fill{Wrote{each.at, !standing(each.at)}, {}, season});
            }

            return made;
        }
        case Kind::album: {
            const stdfs::path at = one.from / "album.nfo";

            return {Fill{Wrote{at, !standing(at)}}};
        }
        default: return {};
    }
}

// Where the posters of the seasons of a series item lie, at the place it goes to
// (`season_posters_of`); nothing for anything but a series.
std::map<int, stdfs::path> season_posters_of(const Library& on, const Placement& one) {
    const std::optional<Identity> show = identity_of(one);

    if (!show || show->kind != Kind::series) return {};

    return season_posters_of(on, one, *show);
}

// Where the posters of an item that stands in its place lie, each with the picture standing there
// now (empty when there is none), all under the root: a film's poster in its folder (any picture
// the servers read as one) or beside its loose video (`poster_of`); a series' poster in its folder
// and the poster of each of its seasons (`season_posters_of`); an album's cover ("cover" or
// "folder", a new one as "folder"). Nothing for a film of several videos or for anything without an
// identity to follow; the disk is read directly, so this runs on the pool.
std::vector<PosterPlace> posters_of(const Library& on, const Placement& one) {
    const std::optional<Identity> identity = identity_of(one);

    if (!identity) return {};

    std::error_code why;

    const auto relative = [&on](const stdfs::path& at) { return at.empty() ? at : at.lexically_relative(on.root); };

    switch (identity->kind) {
        case Kind::movie: {
            if (one.content.empty()) return {};

            const stdfs::path item = on.root / one.from;
            const bool folder = stdfs::is_directory(item, why);
            const stdfs::path stem = poster_of(on, item, one.content, folder);

            return {PosterPlace{Poster{relative(stem)}, relative(poster_standing(item, stem, folder))}};
        }
        case Kind::series: {
            const stdfs::path stem = one.from / talcite::fs::from_string(std::string{pictured_as(Kind::series)});

            std::vector<PosterPlace> made{PosterPlace{Poster{stem}, relative(pictured_at(on.root / stem))}};

            for (const auto& [season, at] : season_posters_of(on, one, *identity))
                made.push_back(PosterPlace{Poster{at, season}, relative(pictured_at(on.root / at))});

            return made;
        }
        case Kind::album: {
            stdfs::path standing = pictured_at(on.root / one.from, "cover");

            if (standing.empty()) standing = pictured_at(on.root / one.from, "folder");

            return {PosterPlace{Poster{one.from / talcite::fs::from_string(std::string{pictured_as(Kind::album)})}, relative(standing)}};
        }
        default: return {};
    }
}

namespace {

// What one entry of the root of a film library gives the plan, drawn on its own (`Reckoning::Drawing`):
// its items, the series things it holds, which `gathered` assembles with those of the other entries,
// and the videos of each item by its source, for `duplicated`. A film placed as loose films are, one
// of a bag or loose in the root, is only recognized here (`Reckoning::Pending`), with the listing it
// lies in for a bag (`around`): its place depends on what stands at its target, another entry of
// the root, so `loose` places it at every planning (`assembled`). The rest of what an entry gives
// depends on that entry alone, so it can be drawn apart and remembered apart. The loose files of the
// root are drawn together, as one entry, since versions and parts of a loose film lie side by side.
using Drawing = Reckoning::Drawing;

// The videos of a film with their sizes, as the members give them; a loose file without members is
// its own video. The sizes stay with the drawing, for the copies of the library (`duplicated`).
std::vector<Reckoning::Sized> videos_of(const stdfs::path& video, const std::vector<Member>& members) {
    std::vector<Reckoning::Sized> made;

    // The size of a video as the disk tells it now; nothing known is no size.
    const auto sized = [](const stdfs::path& one) {
        std::error_code why;

        const std::uintmax_t size = stdfs::file_size(one, why);

        return Reckoning::Sized{one, why ? 0 : size};
    };

    for (const Member& member : members) made.push_back(sized(member.video));

    std::error_code why;

    if (made.empty() && stdfs::is_regular_file(video, why)) made.push_back(sized(video));

    return made;
}

// One film into the drawing: recognized, and placed when it is a film folder, or an unknown item
// when nothing recognizes it. A film placed as a loose one waits in `pending`. The plan knows a bag
// (a folder with several films) for what it is, so the recognition does not work it out anew for
// each film inside.
void considered(const Library& on, const codecs::Readers& readers, const stdfs::path& video, bool folder,
                const std::vector<Member>& members, const Folder& around, bool bagged, Drawing& into) {
    const stdfs::path root = on.root;
    const std::optional<Recognition> known = recognition(video, on, readers, bagged);

    if (!known) {
        Placement one;
        one.from = video.lexically_relative(root);

        into.filmed[one.from] = videos_of(video, members);
        into.placements.push_back(std::move(one));

        return;
    }

    if (known->identity.kind != Kind::movie) return;

    if (!folder) {
        into.filmed[members.front().video.lexically_relative(root)] = videos_of(video, members);
        into.pending.push_back(Reckoning::Pending{members, *known});

        return;
    }

    Placement one = boxed(root, video, members, around, known->identity, on);

    one.recognition = known;

    // The one video file of a film is where matching reads its running time; a film of several
    // versions or parts has no single running time to compare.
    if (members.size() == 1) one.content = members.front().video;

    into.filmed[one.from] = videos_of(video, members);
    into.placements.push_back(std::move(one));
}

// A folder in the root, with its listing `inner`: a series thing, a bag of films, a film on discs in
// subfolders, or a film. A folder the person said holds separate films (`apart`) is never a series
// thing: its numbered videos are films, not episodes.
Drawing drawn_folder(const Library& on, const codecs::Readers& readers, const Listed& one, const Folder& inner, bool apart) {
    const stdfs::path root = on.root;

    Drawing made;

    if (!apart && serialish(one.path, inner))
        if (std::optional<Serial> found = serial(one.path, on, readers.xml, readers.recall.get(), readers.listings.get())) {
            made.serials.push_back(std::move(*found));

            return made;
        }

    // Versions and parts of one film are one film; a bag is several films.
    const std::vector<Group> groups = grouped(films_in(inner), text(one.path.filename()));

    if (groups.size() >= 2) {
        for (const Group& group : groups) considered(on, readers, group.members.front().video, false, group.members, inner, true, made);

        made.around = inner;

        return made;
    }

    // No film in the folder itself: perhaps discs in subfolders.
    if (groups.empty())
        if (const std::vector<Disc> found = discs(one.path); !found.empty()) {
            const std::optional<Recognition> known = recognition(one.path, on, readers, false);

            if (!known) {
                Placement unknown;
                unknown.from = one.path.lexically_relative(root);

                made.placements.push_back(std::move(unknown));
            } else if (known->identity.kind == Kind::movie) {
                Placement placement = disced(root, one.path, found, known->identity, on);

                placement.recognition = known;

                made.placements.push_back(std::move(placement));
            }

            return made;
        }

    considered(on, readers, one.path, true, groups.empty() ? std::vector<Member>{} : groups.front().members, inner, false, made);

    return made;
}

// The loose files of the root, all together: each series thing among them (an episode) on its own,
// the films with their versions and parts, since the root is a bag without a name.
Drawing drawn_loose(const Library& on, const codecs::Readers& readers, const Folder& top) {
    Drawing made;

    std::vector<stdfs::path> loose_films;

    for (const Listed& one : top.all) {
        if (unseen(one.path) || one.folder || !one.file || !film(one.path)) continue;

        if (std::optional<Serial> found = serial(one.path, on, readers.xml, readers.recall.get(), readers.listings.get())) {
            made.serials.push_back(std::move(*found));

            continue;
        }

        loose_films.push_back(one.path);
    }

    for (const Group& group : grouped(loose_films, {})) considered(on, readers, group.members.front().video, false, group.members, top, false, made);

    return made;
}

// The plan of a film library from the drawings of its entries, with `top` the listing of its root:
// the films that wait for their place placed (`loose`, in the listing they lie in), the series things
// of all entries gathered into series, the items in the order of their sources, copies found, and
// every item settled with the readers given, which the settling reads the versions of one film
// with. The series things go to `gathered` in the order of the root listing, as one walk over it
// would find them.
Plan assembled(const Library& on, const codecs::Readers& readers, std::vector<Drawing> drawings, const Folder& top) {
    Plan made;
    made.library = on;
    made.readers = readers;

    std::map<stdfs::path, std::vector<Reckoning::Sized>> filmed;
    std::vector<Serial> serials;

    for (Drawing& one : drawings) {
        for (Placement& each : one.placements) made.placements.push_back(std::move(each));

        for (const Reckoning::Pending& each : one.pending) {
            Placement placement = loose(on.root, each.members, one.around ? *one.around : top, each.known.identity, on);

            placement.recognition = each.known;

            // As in `considered`: one video file, one running time to compare.
            if (each.members.size() == 1) placement.content = each.members.front().video;

            made.placements.push_back(std::move(placement));
        }

        for (Serial& each : one.serials) serials.push_back(std::move(each));

        filmed.merge(one.filmed);
    }

    std::stable_sort(serials.begin(), serials.end(),
                     [](const Serial& one, const Serial& two) { return text(one.path.filename()) < text(two.path.filename()); });

    for (Placement& one : gathered(std::move(serials), on, false)) made.placements.push_back(redrawn(on, std::move(one)));

    // The order before the standings: a clash lists its sources in the plan's order, and the loose
    // films from the root join at the end, after they are gathered into versions.
    std::sort(made.placements.begin(), made.placements.end(),
              [](const Placement& one, const Placement& two) { return one.from < two.from; });

    duplicated(on, made, filmed);

    settle(on, made);

    return made;
}

// How long after a change the time of a folder or file is not trusted yet: a change in the same
// tick of the file system's clock (two seconds on FAT) would leave the time as it is, so a print
// taken that soon after a change is not remembered as settled, and the entry is drawn again.
constexpr std::chrono::seconds unsettled{3};

// The stamp of one folder or file (with its size for a file, `sized`), with whether its time is old
// enough to be trusted; nothing when it cannot be read.
std::optional<Reckoning::Stamp> stamp_of(const stdfs::path& at, bool sized, bool& settled) {
    std::error_code why;

    Reckoning::Stamp made;

    made.at = at;
    made.changed = stdfs::last_write_time(at, why);

    if (why) return std::nullopt;

    if (sized) {
        made.size = stdfs::file_size(at, why);

        if (why) return std::nullopt;
    }

    if (stdfs::file_time_type::clock::now() - made.changed < unsettled) settled = false;

    return made;
}

// The print of a folder in the root: its own time, the times of its subfolders as its listing
// `inner` names them (seasons, discs, extras), and the time and size of its NFO files. A change of
// the folder's entries changes its time, a change inside a subfolder that subfolder's time, and an
// NFO rewritten in place its own stamp; a change two levels down, or of another file's content in
// place, does not show, which is why Ctrl+R plans from scratch. The folder's time is taken before its
// listing, and the rest before the folder is drawn, so a change made while it is read shows next
// time.
Reckoning::Print folder_print(const stdfs::path& folder, const Folder& inner, const stdfs::file_time_type& before,
                              bool settled) {
    Reckoning::Print made;

    made.settled = settled;
    made.stamps.push_back(Reckoning::Stamp{folder, before, std::nullopt});

    for (const Listed& one : inner.all) {
        const bool nfo = one.file && media(one.path) == Media::nfo;

        if (!one.folder && !nfo) continue;

        const std::optional<Reckoning::Stamp> each = stamp_of(one.path, nfo, made.settled);

        if (!each) {
            made.settled = false;

            continue;
        }

        made.stamps.push_back(*each);
    }

    return made;
}

// Whether a remembered print still holds: settled when it was taken, and every folder and file in it
// with the same time (and a file with the same size) now. The subfolders and files of a folder whose
// own time is the same are the same ones, since adding, removing or renaming one changes the
// folder's time.
bool holds(const Reckoning::Print& print) {
    if (!print.settled) return false;

    for (const Reckoning::Stamp& one : print.stamps) {
        std::error_code why;

        if (stdfs::last_write_time(one.at, why) != one.changed || why) return false;

        if (one.size && (stdfs::file_size(one.at, why) != *one.size || why)) return false;
    }

    return true;
}

// The print of the loose files of the root: the time and size of every file in it, in the order of
// the listing. A file added, removed or renamed changes the list, and a file rewritten its stamp.
Reckoning::Print loose_print(const Folder& top) {
    Reckoning::Print made;

    made.settled = true;

    for (const Listed& one : top.all) {
        if (one.folder) continue;

        const std::optional<Reckoning::Stamp> each = stamp_of(one.path, one.file, made.settled);

        if (!each) {
            made.settled = false;

            continue;
        }

        made.stamps.push_back(*each);
    }

    return made;
}

// A folder of the root to draw: its entry, whether the person said it holds separate films (such a
// folder is drawn anew and not remembered, since its drawing is not the one the reckoning would
// keep for the same print), and what the reckoning keeps for it.
struct Lane {
    Listed one;
    bool parted = false;
    std::optional<Reckoning::Kept> had;
};

// One folder of the root in a lane of the drawing: the drawing the reckoning keeps while its print
// still holds, else the folder drawn from the disk with its print taken first, so that whatever
// changes while the folder is drawn shows next time.
Reckoning::Kept drawn_lane(const Library& on, const codecs::Readers& readers, const Lane& task, bool keeping) {
    if (task.had && holds(task.had->print)) return *task.had;

    bool settled = true;

    std::error_code why;

    const stdfs::file_time_type before = stdfs::last_write_time(task.one.path, why);

    if (why || stdfs::file_time_type::clock::now() - before < unsettled) settled = false;

    const Folder inner = listed(task.one.path, readers.listings.get());

    Reckoning::Print print = keeping ? folder_print(task.one.path, inner, before, settled) : Reckoning::Print{};

    return Reckoning::Kept{std::move(print), drawn_folder(on, readers, task.one, inner, task.parted)};
}

// Draws the tidying plan of the library from the disk: every film or album found, recognized,
// placed and settled. With a reckoning (`kept`) the entries of a film library whose print still
// holds come from it instead of from the disk, and what was drawn anew goes into it; the entries
// gone from the root leave it. The reckoning is held for the whole drawing, so the two panels on
// one library do not draw it twice at once. The folders of the root are drawn in several lanes at
// once (`spread`, `drawn_lane`) and put together in the order of the listing. A cancelled drawing
// stops its lanes at their next folder and leaves the reckoning as it was, except for the entries
// forgotten (`forget`), which stay forgotten. A folder the person said holds separate films
// (`apart`) is drawn as a folder of films.
Plan drawn(const Library& on, const codecs::Readers& readers, Reckoning* kept, const std::set<stdfs::path>& apart) {
    // Music has its own items, albums, and shares nothing with films except the standings. They come
    // in the order of the folder listings, level by level, so they need no sorting. An album's place
    // depends on the artist folders standing in the root, so music is not drawn entry by entry.
    if (on.realm == Realm::music) {
        Plan made;
        made.library = on;
        made.readers = readers;
        made.placements = albums(on, readers);

        settle(on, made);

        return made;
    }

    std::unique_lock<std::mutex> held;

    if (kept != nullptr) {
        held = std::unique_lock<std::mutex>{kept->guard};

        if (const Reckoning::Ground library{on.root.lexically_normal(), on.layout, on.realm}; kept->library != library) {
            kept->library = library;
            kept->folders.clear();
            kept->loose.reset();
        }

        std::vector<stdfs::path> forgotten;

        {
            const std::lock_guard<std::mutex> told{kept->asked};

            forgotten.swap(kept->forgotten);
        }

        for (const stdfs::path& item : forgotten) {
            const std::optional<stdfs::path> relative = twa::inside(item, on.root);

            if (!relative) continue;

            if (kept->folders.erase(on.root / *relative->begin()) == 0) kept->loose.reset();
        }
    }

    const Folder top = listed(on.root, readers.listings.get());

    // The folders of the root go to the lanes with the drawing the reckoning keeps for each, which
    // the lanes check against the disk; the reckoning itself stays here, under its lock.
    auto tasks = std::make_shared<std::vector<Lane>>();

    for (const Listed& one : top.all) {
        if (unseen(one.path) || !one.folder) continue;

        Lane task{one, apart.contains(one.path), std::nullopt};

        if (kept != nullptr && !task.parted)
            if (const auto found = kept->folders.find(one.path); found != kept->folders.end()) task.had = found->second;

        tasks->push_back(std::move(task));
    }

    // What the lanes drew so far goes nowhere when the drawing is cancelled.
    std::vector<Reckoning::Kept> done;

    try {
        done = spread<Reckoning::Kept>(tasks->size(), [on, readers, tasks, keeping = kept != nullptr](std::size_t at) {
            return drawn_lane(on, readers, (*tasks)[at], keeping);
        });
    } catch (const talcite::Cancelled&) {
        Plan cancelled;
        cancelled.library = on;

        return cancelled;
    }

    std::vector<Drawing> drawings;
    std::map<stdfs::path, Reckoning::Kept> remembered;

    for (std::size_t at = 0; at < tasks->size(); ++at) {
        drawings.push_back(done[at].drawing);

        if (kept != nullptr && !(*tasks)[at].parted) remembered.emplace((*tasks)[at].one.path, std::move(done[at]));
    }

    if (kept != nullptr) {
        Reckoning::Print print = loose_print(top);

        if (kept->loose && kept->loose->print == print && print.settled) {
            drawings.push_back(kept->loose->drawing);
        } else {
            drawings.push_back(drawn_loose(on, readers, top));
            kept->loose = Reckoning::Kept{std::move(print), drawings.back()};
        }

        kept->folders = std::move(remembered);
    } else {
        drawings.push_back(drawn_loose(on, readers, top));
    }

    Plan made = assembled(on, readers, std::move(drawings), top);

    made.apart = apart;

    return made;
}

// How deep a folder dropped in is searched for what it holds: far deeper than any collection is
// sorted, and an end to a loop the file system might hold despite the links being skipped.
constexpr int searched_depth = 32;

// Whether a folder in a folder of things that holds one film is that film's own folder: its name
// has a year, as a film's folder does ("Heat.1995.1080p", "Heat (1995) [1080p]"), or names the
// film's title. Otherwise it is one of the folders on the way ("Old", "Action"), and the film in it
// is a thing of its own, by its own name.
bool owned(const stdfs::path& folder, const stdfs::path& video) {
    const Named told = reading(text(folder.filename()));

    if (told.years.from) return true;

    return plained(told.title) == plained(reading(text(video.stem())).title);
}

// Whether a folder holds a film on discs: a disc image (VIDEO_TS, BDMV, an .iso), or no film of its
// own but disc folders (CD1, CD2) with the film's parts. Such a folder is one film, never looked
// into.
bool disced(const stdfs::path& folder, const Folder& inner) {
    for (const Listed& one : inner.all)
        if (disc_image(text(one.path.filename()), one.folder)) return true;

    return films_in(inner).empty() && !discs(folder).empty();
}

// Whether a folder is one series by itself: a season pack by its name, tvshow.nfo, a season folder,
// loose episodes all of one show with no other video beside them, or videos whose names make a
// sequence, unless the person said they are separate films (`Plan::apart`); and the series
// recognition takes it, as if it lay in the root beside it. A folder of episodes of several shows,
// or of episodes and films, is not one series but a folder of things.
bool one_show(const stdfs::path& folder, const Folder& inner, const Library& on, const std::set<stdfs::path>& apart) {
    if (apart.contains(folder)) return false;

    bool marked = packed(text(folder.filename())).has_value();
    bool other = false;

    std::set<std::string> shows;

    for (const Listed& one : inner.all) {
        if (one.file && one.low == "tvshow.nfo") marked = true;

        if (one.folder && season_of(one.path)) marked = true;

        if (!one.file || !film(one.path)) continue;

        if (const std::optional<Episodic> episode = episodic(text(one.path.stem()))) shows.insert(plained(episode->before));
        else other = true;
    }

    // Episodes without a code are one series when their names make a sequence (`sequenced`).
    if (!marked && other && !sequenced(films_in(inner), text(folder.filename())).empty()) marked = true;

    if (!marked && (other || shows.size() != 1)) return false;

    Library above = on;

    above.root = folder.parent_path();

    // Only whether it is a series thing: no NFO is read for that.
    return serial(folder, above, codecs::Xml{}).has_value();
}

// Sorts a folder dropped in into `into`: the folder itself when it is one thing (a film on discs, a
// series, a film's own folder), else the things it holds at any depth, in order: each loose film,
// and each folder that is one thing. A folder holding one film and nothing more in its folders is
// that film's folder when pointed at (`pointed`: the person said so), and further down only when
// it is the film's own (`owned`). Extras folders, the library itself and the folders on the way are
// left behind, and so is whatever lies in them.
void sorted_in(const stdfs::path& folder, const Library& on, bool pointed, int depth, const std::set<stdfs::path>& apart,
               std::vector<stdfs::path>& into) {
    if (depth > searched_depth || twa::within(folder, on.root)) return;

    const Folder inner = listed(folder);

    if (disced(folder, inner) || one_show(folder, inner, on, apart)) {
        into.push_back(folder);

        return;
    }

    std::vector<stdfs::path> deeper;

    for (const Listed& one : inner.all) {
        if (unwanted()) throw talcite::Cancelled{};

        if (!one.folder || unseen(one.path) || bonus_folder(text(one.path.filename()))) continue;

        sorted_in(one.path, on, false, depth + 1, apart, deeper);
    }

    if (deeper.empty())
        if (const std::optional<stdfs::path> video = video_of(folder); video && (pointed || owned(folder, *video))) {
            into.push_back(folder);

            return;
        }

    for (const stdfs::path& one : films_in(inner)) into.push_back(one);

    into.insert(into.end(), deeper.begin(), deeper.end());
}

// The albums a folder of albums holds (an artist's folder, a collection sorted into folders), at
// any depth, in order, each recognized as a dropped album, and the loose tracks between them, each
// an item that can only be brought in as it is, as a loose track pointed at. The library itself is
// left out.
void albums_inside(const stdfs::path& folder, const Library& on, const codecs::Readers& readers, int depth,
                   std::vector<Placement>& into) {
    if (depth > searched_depth) return;

    for (const Listed& one : listed(folder).all) {
        if (unwanted()) throw talcite::Cancelled{};

        if (unseen(one.path) || twa::within(one.path, on.root)) continue;

        if (one.file && media(one.path) == Media::audio) {
            Placement track;
            track.from = one.path;

            into.push_back(std::move(track));

            continue;
        }

        if (!one.folder) continue;

        if (std::optional<Placement> album = dropped_album(one.path, on, readers)) into.push_back(std::move(*album));
        else albums_inside(one.path, on, readers, depth + 1, into);
    }
}

// Marks every item that lies in one of the folders of things (`containers`) with that folder, so
// that the plan window can gather them under it.
void contained(Plan& plan, const std::vector<stdfs::path>& containers) {
    for (Placement& one : plan.placements)
        for (const stdfs::path& folder : containers)
            if (twa::within(one.from, folder)) {
                one.container = folder;

                break;
            }
}

// A series item of a drop into the folder of that same series (`Frame`): it is known by the folder
// in the root (`Placement::context`), by which the approvals of the series find it, and when a
// framed episode is in it, it is recognized from the folder's name, with what the folder's
// tvshow.nfo says, its ids included, as a series folder dropped in itself would be.
void framed_in(Placement& one, const Frame& frame) {
    one.context = frame.folder;

    if (std::none_of(one.parts.begin(), one.parts.end(), [](const Part& part) { return part.framed; })) return;

    Recognition& known = *one.recognition;

    if (!known.evidence.empty()) known.evidence.front() = Evidence::folder;

    if (!frame.noted || !known.ids.empty()) return;

    known.ids = frame.noted->ids;

    for (const Evidence each : frame.noted->evidence)
        if ((each == Evidence::nfo || each == Evidence::ids) && std::find(known.evidence.begin(), known.evidence.end(), each) == known.evidence.end())
            known.evidence.push_back(each);
}

}

// A thing dropped in that is no series, by itself, with the files pointed at that go along with it
// (`along`): recognized as if it already lay in the library root, since its name and NFO say the
// same about it and the depth relative to the real root, outside it, would mean nothing; a folder
// with discs by its name, as when tidying. It gets its place and steps from the layout.
Placement alone(const Library& on, const stdfs::path& one, std::vector<stdfs::path> along, const codecs::Readers& readers) {
    Placement made;
    made.from = one;
    made.along = std::move(along);

    std::error_code why;

    const bool disced_folder = !video_of(one) && stdfs::is_directory(one, why) && films_in(listed(one)).empty() && !discs(one).empty();

    if (video_of(one) || disced_folder) {
        Library beside = on;

        beside.root = one.parent_path();

        const std::optional<Recognition> known = recognition(one, beside, readers, false);

        if (known && known->identity.kind == Kind::movie) made.recognition = known;

        if (const std::vector<Member> found = members_of(one, {}); found.size() == 1 && made.along.empty())
            made.content = found.front().video;
    }

    return redrawn(on, std::move(made));
}

namespace {

// A music drop: every folder pointed at that is an album goes to its place from the layout with its
// tracks; a folder of albums (an artist folder) gives its albums and loose tracks as items of their
// own; the rest (a loose track, a folder with nothing to recognize) can only be brought in as it
// is, into the folder pointed at.
void dropped_music(Plan& made, const Library& on, const std::vector<stdfs::path>& these, const codecs::Readers& readers) {
    std::vector<stdfs::path> containers;

    for (const stdfs::path& one : these) {
        std::optional<Placement> album = dropped_album(one, on, readers);

        std::error_code why;

        if (!album && stdfs::is_directory(one, why)) {
            std::vector<Placement> inside;

            albums_inside(one, on, readers, 0, inside);

            // Loose tracks alone do not make a folder of things: such a folder comes in as it is.
            if (std::any_of(inside.begin(), inside.end(), [](const Placement& each) { return each.recognition.has_value(); })) {
                containers.push_back(one);

                for (Placement& each : inside) made.placements.push_back(redrawn(on, std::move(each)));

                continue;
            }
        }

        if (!album) {
            Placement placement;
            placement.from = one;

            album = std::move(placement);
        }

        made.placements.push_back(redrawn(on, std::move(*album)));
    }

    std::sort(made.placements.begin(), made.placements.end(), [](const Placement& left, const Placement& right) { return left.from < right.from; });

    contained(made, containers);

    settle(on, made);
}

// The listing of a folder of a drop, read once: `folders` keeps the ones read.
const Folder& listed_once(std::map<stdfs::path, Folder>& folders, const stdfs::path& folder) {
    auto found = folders.find(folder);

    if (found == folders.end()) found = folders.emplace(folder, listed(folder)).first;

    return found->second;
}

// What a film drop points at, sorted: a folder of things gives what it holds in its place, and goes
// to `containers`; a folder that is a season of the series the drop goes into (`frame`,
// `framed_folder`) stays one thing and is found in `seasons`; anything else is itself.
std::vector<stdfs::path> sorted_drop(const std::vector<stdfs::path>& these, const Library& on, const std::optional<Frame>& frame,
                                     const std::set<stdfs::path>& apart, std::map<stdfs::path, Serial>& seasons,
                                     std::vector<stdfs::path>& containers) {
    std::vector<stdfs::path> sorted;

    for (const stdfs::path& one : these) {
        std::vector<stdfs::path> inside;

        std::error_code why;

        if (frame && stdfs::is_directory(one, why))
            if (std::optional<Serial> season = framed_folder(one, *frame)) {
                seasons.emplace(one, std::move(*season));
                sorted.push_back(one);

                continue;
            }

        if (stdfs::is_directory(one, why)) sorted_in(one, on, true, 0, apart, inside);

        if (inside.empty() || (inside.size() == 1 && inside.front() == one)) {
            sorted.push_back(one);

            continue;
        }

        containers.push_back(one);
        sorted.insert(sorted.end(), inside.begin(), inside.end());
    }

    std::sort(sorted.begin(), sorted.end());

    return sorted;
}

// What travels with another film of a drop and is no item of its own: the companions of every film
// (`riding`), and the versions and parts of one film pointed at together, which the first carries
// (`along`), with their companions too.
struct Riding {
    std::set<stdfs::path> riding;
    std::map<stdfs::path, std::vector<stdfs::path>> along;
};

// The riders of the films among `sorted` (see `Riding`), the folders' listings read once into
// `folders`.
Riding ridden(const std::vector<stdfs::path>& sorted, std::map<stdfs::path, Folder>& folders) {
    Riding made;

    for (const stdfs::path& one : sorted)
        if (film(one))
            for (const stdfs::path& companion : companions(one, listed_once(folders, one.parent_path()))) made.riding.insert(companion);

    std::map<stdfs::path, std::vector<stdfs::path>> beside;

    for (const stdfs::path& one : sorted)
        if (film(one) && !made.riding.contains(one)) beside[one.parent_path()].push_back(one);

    for (const auto& [folder, films] : beside)
        for (const Group& group : grouped(films, text(folder.filename()))) {
            for (std::size_t at = 1; at < group.members.size(); ++at) {
                made.along[group.members.front().video].push_back(group.members[at].video);
                made.riding.insert(group.members[at].video);

                for (const stdfs::path& companion : companions(group.members[at].video, listed_once(folders, folder))) made.riding.insert(companion);
            }
        }

    return made;
}

// The items of a film drop, in `made`: every thing of `sorted` that rides with no other. A series
// (a series folder, a season pack or an episode) is recognized just as if it lay in the root, and
// is assembled into items only together with the rest; in a series the drop goes into (`frame`) a
// video named by an episode code, or by a number in a known season, is an episode of it
// (`framed`), and loose videos that gave no episode one by one may still make a sequence in its
// season (`sequence_framed`). What is left goes by itself (`alone`), with what rides along.
void recognized_in(Plan& made, const Library& on, const std::vector<stdfs::path>& sorted, const Riding& rides,
                   std::map<stdfs::path, Serial>& seasons, const std::optional<Frame>& frame, const codecs::Readers& readers) {
    std::vector<Serial> serials;
    std::vector<stdfs::path> unnamed;

    const auto with = [&rides](const stdfs::path& one) {
        const auto found = rides.along.find(one);

        return found != rides.along.end() ? found->second : std::vector<stdfs::path>{};
    };

    for (const stdfs::path& one : sorted) {
        if (unwanted()) throw talcite::Cancelled{};

        if (rides.riding.contains(one)) continue;

        if (const auto season = seasons.find(one); season != seasons.end()) {
            serials.push_back(std::move(season->second));

            continue;
        }

        Library above = on;

        above.root = one.parent_path();

        if (std::optional<Serial> found = serial(one, above, readers.xml, readers.recall.get(), readers.listings.get())) {
            serials.push_back(std::move(*found));

            continue;
        }

        if (std::error_code why; frame && film(one) && stdfs::is_regular_file(one, why)) {
            if (std::optional<Serial> found = framed(one, *frame)) {
                serials.push_back(std::move(*found));

                continue;
            }

            unnamed.push_back(one);

            continue;
        }

        made.placements.push_back(alone(on, one, with(one), readers));
    }

    if (frame)
        if (std::optional<Serial> found = sequence_framed(unnamed, *frame)) {
            std::erase_if(unnamed, [&found](const stdfs::path& one) {
                return std::any_of(found->parts.begin(), found->parts.end(), [&one](const Part& part) { return part.from == one; });
            });

            serials.push_back(std::move(*found));
        }

    for (const stdfs::path& one : unnamed) made.placements.push_back(alone(on, one, with(one), readers));

    for (Placement& one : gathered(std::move(serials), on, true)) {
        if (frame && one.recognition && framing(one.recognition->identity, *frame)) framed_in(one, *frame);

        // What follows the code in a dropped file's name is no title twa can trust ("-copy", what
        // is left of a release name): an episode brought in takes its title only from the source
        // (`aired`), and without one its name is the code alone.
        for (Part& part : one.parts) part.identity.title.clear();

        made.placements.push_back(redrawn(on, std::move(one)));
    }
}

}

// The drop plan, on the pool: every thing pointed at, with its recognition (a loose film or a
// folder with one film) and its place from the layout; as it is only what the person brings so
// (`settle_dropped`). A file that is a companion of another film pointed at in the same folder
// travels with it and is not a separate item (`ridden`). A folder pointed at that is not one thing
// but holds films or series in its folders, at any depth (a folder of things, `sorted_in`), gives
// each of them as an item, as if it had been pointed at itself, marked with that folder
// (`Placement::container`); the folders on the way and whatever else lies in them stay behind. With
// nothing found inside, the folder stays one item, which can only be brought in as it is. A folder
// the person said holds separate films (`apart`) is never one series. Music the same way, with
// albums and loose tracks (`dropped_music`). Writes nothing.
talcite::Promise<Plan> dropped(Library on, std::vector<stdfs::path> these, stdfs::path into, bool moving,
                               codecs::Readers readers, std::set<stdfs::path> apart) {
    return talcite::run(talcite::io(), [on = std::move(on), these = std::move(these), into = std::move(into), moving,
                                   readers = std::move(readers), apart = std::move(apart)]() -> Plan {
        Plan made;
        made.library = on;
        made.cause = Cause::drop;
        made.moving = moving;
        made.readers = readers;
        made.apart = apart;

        const std::optional<stdfs::path> relative = twa::inside(into, on.root);

        made.into = !relative || *relative == "." ? stdfs::path{} : *relative;

        if (on.realm == Realm::music) {
            dropped_music(made, on, these, readers);

            return made;
        }

        // The series the drop goes into, when the folder pointed at lies in a series folder.
        const std::optional<Frame> frame = frame_of(on, made.into, readers.xml);

        std::map<stdfs::path, Serial> seasons;
        std::vector<stdfs::path> containers;
        std::map<stdfs::path, Folder> folders;

        const std::vector<stdfs::path> sorted = sorted_drop(these, on, frame, apart, seasons, containers);

        recognized_in(made, on, sorted, ridden(sorted, folders), seasons, frame, readers);

        contained(made, containers);

        twinned(on, made);

        settle(on, made);

        return made;
    });
}

// The plan of the whole library, on the pool. It writes nothing; this is checked directly, with a
// listing before and after.
talcite::Promise<Plan> planned(Library on, codecs::Readers readers) {
    return planned(std::move(on), std::move(readers), std::shared_ptr<Reckoning>{});
}

// The plan of the whole library, on the pool, with the folders the person said hold separate films
// (`apart`, absolute paths) drawn as folders of films, never as series.
talcite::Promise<Plan> planned(Library on, codecs::Readers readers, std::set<stdfs::path> apart) {
    return talcite::run(talcite::io(), [on = std::move(on), readers = std::move(readers), apart = std::move(apart)]() -> Plan {
        return drawn(on, readers, nullptr, apart);
    });
}

// The plan of the whole library, on the pool, with the entries whose print holds taken from the
// reckoning, which keeps what is drawn anew (`drawn`); without one everything is drawn from the
// disk.
talcite::Promise<Plan> planned(Library on, codecs::Readers readers, std::shared_ptr<Reckoning> kept) {
    return talcite::run(talcite::io(), [on = std::move(on), readers = std::move(readers), kept = std::move(kept)]() -> Plan {
        return drawn(on, readers, kept.get(), {});
    });
}

// An empty reckoning, for the plannings of one library during a session.
std::shared_ptr<Reckoning> reckoning() { return std::make_shared<Reckoning>(); }

// Forgets the drawing of the entry of the root that holds `item` (a folder in the root, or the loose
// files of the root for a file there), so the next planning draws it from the disk: for a change the
// prints may not show, such as an NFO rewritten in place. The next drawing does the forgetting, so
// this never waits for a drawing under way.
void forget(Reckoning& kept, const stdfs::path& item) {
    const std::lock_guard<std::mutex> told{kept.asked};

    kept.forgotten.push_back(item);
}

// Whether two paths of a library meet: one is the other or lies under it. An item meets the folder
// tidying up was asked for (`Plan::scope`) when it lies in it or holds it, a series whose season
// folder it is; an empty path is the whole library, which every path meets.
bool meets(const stdfs::path& one, const stdfs::path& other) { return twa::within(one, other) || twa::within(other, one); }

// The plan of the folder tidying up was asked for (`Plan::scope`): only the items that meet it, and
// the clashes at places in it. The plan was computed for the whole library, so what the items do
// already counts with everything else in it; this is what goes when the certain items go by
// themselves.
Plan narrowed(Plan plan) {
    const stdfs::path& scope = plan.scope;

    std::erase_if(plan.placements, [&scope](const Placement& one) { return !meets(one.from, scope); });
    std::erase_if(plan.clashes, [&scope](const Clash& one) { return !meets(one.at, scope); });

    return plan;
}

// Certain by themselves: how many items of the folder tidying up was asked for (`Plan::scope`)
// would be carried out without the plan window. Items in order count nowhere: there is nothing to
// do with them.
std::size_t certain(const Plan& plan) {
    return static_cast<std::size_t>(std::count_if(plan.placements.begin(), plan.placements.end(), [&plan](const Placement& one) {
        return one.standing == Standing::certain && meets(one.from, plan.scope);
    }));
}

// How many items of the folder tidying up was asked for (`Plan::scope`) wait for the user: to
// confirm, clashes and unknown, since all three then go to the plan window. Items in order do not
// count.
std::size_t undecided(const Plan& plan) {
    return static_cast<std::size_t>(std::count_if(plan.placements.begin(), plan.placements.end(), [&plan](const Placement& one) {
        return one.standing != Standing::certain && one.standing != Standing::tidy && meets(one.from, plan.scope);
    }));
}

// How sure the plan is of what an item is, in five steps, from the strongest evidence it has. An
// approval (`approved`: the person's, or database ids in the item's own NFO) or a candidate the person
// chose leaves no doubt; a candidate the program chose decides by itself, so it stands high, and so
// does an id that a release's NFO names. Without a choice the name on disk speaks (high with a title
// and a year, medium for a scene name with a year, low for a bare title), and the sources can raise
// that: two candidates that both fit make it medium, since the item is one of them. A rejection of
// every candidate leaves the name alone. An identical copy has nothing to be sure of, and an item
// with neither a name nor a candidate is minimal.
std::optional<Confidence> confidence(const Placement& one) {
    if (one.twin) return std::nullopt;

    if (approved(one)) return Confidence::full;

    const bool chosen = candidate_of(one) != nullptr;

    if (chosen && one.confirmed) return Confidence::full;

    if (chosen) return Confidence::high;

    if (!one.recognition) return Confidence::minimal;

    const std::vector<Evidence>& evidence = one.recognition->evidence;
    const bool named = std::find(evidence.begin(), evidence.end(), Evidence::release) != evidence.end();

    Confidence made = one.recognition->certainty == Certainty::high || named ? Confidence::high
                      : one.recognition->certainty == Certainty::fair        ? Confidence::medium
                                                                             : Confidence::low;

    if (!one.confirmed && !one.candidates.empty()) {
        const Ranked& best = one.candidates.front();
        const Confidence sourced = assured(best) ? Confidence::medium : std::min(shelf::confidence(best), Confidence::low);

        made = std::max(made, sourced);
    }

    return made;
}

// Whether what an item is has been approved: by the person, in the plan window or kept by the
// ledger, or by an NFO that carries a database id, unless the person took that back.
bool approved(const Placement& one) {
    if (one.approval) return one.approval->way != Approval::Way::revoked;

    return one.recognition &&
           std::find(one.recognition->evidence.begin(), one.recognition->evidence.end(), Evidence::ids) != one.recognition->evidence.end();
}

// A problem with a source: the source's refusal with the HTTP status of its answer, when there was
// one, and for a TLS handshake for which the adapter gave a reason, that reason too, together with
// the server's name, because the dialog mentions them.
Hitch hitch_of(std::string source, const std::exception& why) {
    const auto* trouble = dynamic_cast<const SourceTrouble*>(&why);

    Hitch made{.source = std::move(source), .why = trouble != nullptr ? trouble->why() : SourceTrouble::Why::broken, .said = why.what()};

    if (trouble != nullptr) made.status = trouble->status();

    if (const talcite::net::TlsTrouble* tls = insecure(why)) {
        made.secure = tls->why();
        made.host = tls->host();
    }

    return made;
}

// Records a problem with a source in the plan (`hitch_of`), once per source and reason.
void hindered(Plan& plan, std::string source, const std::exception& why) {
    Hitch made = hitch_of(std::move(source), why);

    for (const Hitch& one : plan.hitches)
        if (one.source == made.source && one.why == made.why && one.secure == made.secure) return;

    plan.hitches.push_back(std::move(made));
}

}
