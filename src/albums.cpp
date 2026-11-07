#include "albums.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/clash.hpp"
#include "drafts.hpp"
#include "names.hpp"
#include "probes.hpp"
#include "twa/convention.hpp"
#include "twa/places.hpp"
#include "unicode.hpp"
#include "text.hpp"

// Albums in the plan. A music shelf comes in two shapes that media servers read the same way:
// `Artist/Album (year)/tracks` and an album straight in the root. The plan takes both; a root folder
// with no audio, or with albums inside, is treated as an artist folder and looked at one level down.
// An album is an item: it goes to `Artist/Album (year)` from the layout, and its tracks go to
// `NN - Title`, with the disc number before the track number when the album spans several discs.
// A track's companions (an `.lrc` lyrics file, a description) move with it to its new stem. A loose
// track, in the root or next to an artist's albums, is an unknown item.
//
// Discs in subfolders (CD1, `Disc 2`) stay where they are under Jellyfin, Emby, Kodi and with no
// media server, because these read discs from tags and from subfolders. Plex wants every track in
// the album folder, with the disc number in the name, so under its layout tracks move one level up,
// and a disc folder that everything moved out of goes to the trash. A track whose new name would
// collide with another file keeps its own name, and so do its companions.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

// A path in case-folded form, for comparing names regardless of case.
std::string key(const stdfs::path& one) { return unicode::caseless(text(one)); }

// Whether the entry is an audio file.
bool sound(const Listed& one) { return one.file && media(one.path) == Media::audio; }

// Whether the entry is a disc subfolder, such as CD1 or `Disc 2`.
bool disc(const Listed& one) { return one.folder && disc_of(text(one.path.filename())).has_value(); }

// An album: audio in the folder itself or in one of its disc subfolders. The folders are read
// through the listings of the plan (`listings`), so each is read once however often it is asked.
bool sounding(const Folder& folder, Listings* listings) {
    for (const Listed& one : folder.all) {
        if (sound(one)) return true;

        if (disc(one)) {
            const Folder inner = listed(one.path, listings);

            if (std::any_of(inner.all.begin(), inner.all.end(), sound)) return true;
        }
    }

    return false;
}

// An artist folder with a loose track: it has audio, but albums stand under it, so it is not an album.
bool holding(const Folder& folder, Listings* listings) {
    return std::any_of(folder.all.begin(), folder.all.end(), [listings](const Listed& one) {
        return one.folder && !disc(one) && !unseen(one.path) && sounding(listed(one.path, listings), listings);
    });
}

// A move inside the album folder, with paths relative to the album folder.
struct Shift {
    stdfs::path from;
    stdfs::path to;
};

// A track together with its companions; they move together or not at all.
using Ride = std::vector<Shift>;

// The album's tracks as parts of the item: a scan of the album folder and of its discs, so tags are
// read once per folder; in the album folder the scan sees only tracks (a disc or other subfolder is
// not an item). A part's path is relative to the shelf root, or absolute when dropping in, like the
// item's own path.
std::vector<Part> parts_of(const stdfs::path& folder, const stdfs::path& base, const Library& seen,
                           const codecs::Readers& readers) {
    std::vector<Part> made;

    const auto scan = [&](const stdfs::path& one) {
        for (Item& item : scanned(one, seen, readers))
            made.push_back(Part{base.empty() ? item.path : item.path.lexically_relative(base), std::move(item.card.identity), {}});
    };

    scan(folder);

    for (const Listed& one : listed(folder, readers.listings.get()).all)
        if (disc(one)) scan(one.path);

    return made;
}

// A track with its companions under the name from the layout, with paths relative to the album
// folder. Under Plex a track from a disc moves up into the album folder.
Ride rode(const Part& part, const stdfs::path& from, const stdfs::path& file, const Folder& around, const Library& on) {
    const stdfs::path under = part.from.lexically_relative(from).parent_path();
    const stdfs::path into = on.layout == Layout::plex ? stdfs::path{} : under;
    const stdfs::path name = talcite::fs::from_string(named(part.identity, on, text(file.extension())));

    Ride ride{Shift{under / file.filename(), into / name}};

    for (const stdfs::path& companion : companions(file, around)) {
        const Media kind = media(companion);

        if (kind == Media::audio || kind == Media::video) continue;

        ride.push_back(Shift{under / companion.filename(), into / renamed(companion, file, text(name.stem()))});
    }

    std::erase_if(ride, [](const Shift& one) { return one.from == one.to; });

    return ride;
}

// The moves without collisions, ordered so that every target is already free when its turn comes.
// A move whose target is taken by a file that stays, or that aims where another move aims, is
// dropped; a move whose target is the source of another one waits for that one. A cycle of swaps
// (a → b, b → a) is dropped as a whole.
std::vector<Ride> settled(std::vector<Ride> rides, const std::set<std::string>& standing) {
    for (std::optional<std::size_t> dropped{0}; dropped;) {
        dropped.reset();

        std::set<std::string> sources;

        for (const Ride& ride : rides)
            for (const Shift& one : ride) sources.insert(key(one.from));

        std::set<std::string> claimed;

        for (std::size_t at = 0; at < rides.size() && !dropped; ++at)
            for (const Shift& one : rides[at]) {
                const std::string aim = key(one.to);

                if (claimed.contains(aim) || (standing.contains(aim) && !sources.contains(aim))) {
                    dropped = at;

                    break;
                }

                claimed.insert(aim);
            }

        if (dropped) rides.erase(rides.begin() + static_cast<std::ptrdiff_t>(*dropped));
    }

    std::vector<Ride> made;

    while (!rides.empty()) {
        const auto ready = std::find_if(rides.begin(), rides.end(), [&rides](const Ride& ride) {
            return std::none_of(ride.begin(), ride.end(), [&](const Shift& one) {
                return std::any_of(rides.begin(), rides.end(), [&](const Ride& other) {
                    return &other != &ride && std::any_of(other.begin(), other.end(), [&](const Shift& theirs) {
                               return key(theirs.from) == key(one.to);
                           });
                });
            });
        });

        if (ready == rides.end()) break;

        made.push_back(std::move(*ready));
        rides.erase(ready);
    }

    return made;
}

// Steps inside the album folder, with paths relative to it: the tracks from the item's parts and,
// under Plex, the disc folders left empty. The disk supplies only the listings, that is what stands
// there and what accompanies the tracks; the names come from the parts, so the item can be laid out
// again without reading tags (after a candidate is picked, after a drop in "as it is").
std::vector<Step> inside(const stdfs::path& folder, const Placement& one, const Library& on, Listings* seen) {
    std::map<stdfs::path, Folder> listings;

    const auto around = [&listings, seen](const stdfs::path& at) -> const Folder& {
        auto found = listings.find(at);

        if (found == listings.end()) found = listings.emplace(at, listed(at, seen)).first;

        return found->second;
    };

    std::set<std::string> standing;
    std::vector<std::pair<stdfs::path, std::size_t>> discs;

    for (const Listed& each : around(folder).all) {
        standing.insert(key(each.path.filename()));

        if (!disc(each)) continue;

        const stdfs::path under = each.path.filename();

        for (const Listed& inner : around(each.path).all) standing.insert(key(under / inner.path.filename()));

        discs.emplace_back(under, around(each.path).all.size());
    }

    std::vector<Ride> rides;

    for (const Part& part : one.parts) {
        const stdfs::path file = folder / part.from.lexically_relative(one.from);

        if (Ride ride = rode(part, one.from, file, around(file.parent_path()), on); !ride.empty()) rides.push_back(std::move(ride));
    }

    std::vector<Step> made;
    std::vector<stdfs::path> gone;

    for (const Ride& ride : settled(std::move(rides), standing))
        for (const Shift& each : ride) {
            made.push_back(Moved{each.from, each.to});
            gone.push_back(each.from);
        }

    if (on.layout != Layout::plex) return made;

    for (const auto& [under, many] : discs) {
        const auto left = std::count_if(gone.begin(), gone.end(), [&under](const stdfs::path& each) { return twa::within(each, under); });

        if (static_cast<std::size_t>(left) == many && many > 0) made.push_back(Trashed{under});
    }

    return made;
}

// Puts the album at `to`: the artist folder if it does not exist yet, the move of the album folder,
// and after it the steps inside, already under the new place.
void seated(const Library& on, Placement& one, const std::vector<Step>& inner) {
    one.steps.clear();

    std::error_code why;

    if (one.from != one.to) {
        if (const stdfs::path above = one.to.parent_path(); !above.empty() && !stdfs::exists(on.root / above, why))
            one.steps.push_back(Made{above});

        one.steps.push_back(Moved{one.from, one.to});
    }

    for (const Step& step : inner) {
        if (const auto* moved = std::get_if<Moved>(&step)) one.steps.push_back(Moved{one.to / moved->from, one.to / moved->to});
        else if (const auto* trashed = std::get_if<Trashed>(&step)) one.steps.push_back(Trashed{one.to / trashed->from});
    }
}

// An album dropped in from outside: the artist folder if it is missing, the album folder, and every
// file of the source folder brought in under the name from the inner steps or under its own. Files
// are brought one by one, as for a film, so that the history entry knows each of them. A subfolder
// is made only when something goes into it: under Plex a disc that all its tracks left does not
// leave an empty CD1 on the other side.
void brought(const Library& on, Placement& one, const stdfs::path& folder, const std::vector<Step>& inner) {
    one.steps.clear();

    std::map<stdfs::path, stdfs::path> names;

    for (const Step& step : inner)
        if (const auto* moved = std::get_if<Moved>(&step)) names.emplace(moved->from, moved->to);

    std::error_code why;

    if (const stdfs::path above = one.to.parent_path(); !above.empty() && !stdfs::exists(on.root / above, why))
        one.steps.push_back(Made{above});

    one.steps.push_back(Made{one.to});

    std::vector<std::pair<stdfs::path, stdfs::path>> files;

    for (const stdfs::directory_entry& each : stdfs::recursive_directory_iterator{folder, why}) {
        if (each.is_symlink(why) || !each.is_regular_file(why)) continue;

        const stdfs::path relative = each.path().lexically_relative(folder);
        const auto renamed_as = names.find(relative);

        files.emplace_back(each.path(), renamed_as != names.end() ? renamed_as->second : relative);
    }

    std::sort(files.begin(), files.end(), [](const auto& left, const auto& right) { return left.second < right.second; });

    std::set<stdfs::path> made;

    for (const auto& [origin, at] : files) {
        stdfs::path under;

        for (const stdfs::path& piece : at.parent_path()) {
            under /= piece;

            if (made.insert(under).second) one.steps.push_back(Made{one.to / under});
        }

        one.steps.push_back(Brought{origin, one.to / at, false});
    }
}

// Keeps an artist folder in the spelling that already exists: `pink floyd` in the root stays as it
// is when the layout wants `Pink Floyd`. On Windows it is the same folder anyway, and on Linux a
// second one would appear beside the first. Media servers take the artist from the tags, not from
// the case of the folder name.
stdfs::path housed(const stdfs::path& to, const Folder& top) {
    const std::string wanted = key(to.parent_path());

    for (const Listed& one : top.all)
        if (one.folder && one.low == wanted) return one.path.filename() / to.filename();

    return to;
}

// Two titles agree when one contains the other, ignoring case: `Pink Floyd - The Wall` in the folder
// name and `The Wall` in the tags are the same album.
bool agreeing(const std::string& one, const std::string& two) {
    const std::string left = unicode::caseless(one);
    const std::string right = unicode::caseless(two);

    return left.find(right) != std::string::npos || right.find(left) != std::string::npos;
}

// Doubts about an album recognized from tags: the tracks name different albums, or the tags say
// something other than the folder name. An album recognized from its name alone has neither.
std::vector<Doubt> doubted(const stdfs::path& folder, const Library& on, const Recognition& known) {
    std::vector<Doubt> made;

    if (std::find(known.evidence.begin(), known.evidence.end(), Evidence::tags) == known.evidence.end()) return made;

    if (known.certainty == Certainty::low) made.push_back(Doubt::tags_mixed);

    if (const std::optional<Identity> said = guessed(folder, on); said && !agreeing(said->title, known.identity.title))
        made.push_back(Doubt::tags_unlike);

    return made;
}

// Adds an unknown item for `path`, which the plan cannot place.
void unknown(const stdfs::path& path, const Library& on, std::vector<Placement>& into) {
    Placement one;
    one.from = path.lexically_relative(on.root);

    into.push_back(std::move(one));
}

// The place from the layout and the steps of an album item under the identity `album`, built from
// the parts the item already carries. The listing of the root comes from the caller, because the
// plan of a whole shelf reads it once rather than once per album; the album's own folders come
// through the listings of the plan (`listings`), when there are any.
Placement laid(const Library& on, Placement given, const Identity& album, const Folder& top, Listings* listings) {
    given.to = housed(placed(album, on), top);

    const bool outside = given.from.is_absolute();
    const stdfs::path folder = outside ? given.from : on.root / given.from;
    const std::vector<Step> inner = inside(folder, given, on, listings);

    if (outside) brought(on, given, folder, inner);
    else seated(on, given, inner);

    return given;
}

// An album with its recognition, parts and doubts, still without a place. `seen` is the shelf the
// folder is recognized against; when dropping in, it is the one in whose root the folder would lie.
std::optional<Placement> heard(const stdfs::path& folder, const stdfs::path& base, const Library& seen,
                               const codecs::Readers& readers) {
    const std::optional<Recognition> known = recognition(folder, seen, readers);

    if (!known) return std::nullopt;

    Placement one;
    one.from = base.empty() ? folder : folder.lexically_relative(base);
    one.recognition = known;
    one.doubts = doubted(folder, seen, *known);
    one.parts = parts_of(folder, base, seen, readers);

    return one;
}

// Adds the item for one album folder to `into`: laid out when it is recognized, unknown otherwise.
void album(const stdfs::path& folder, const Library& on, const codecs::Readers& readers, const Folder& top,
           std::vector<Placement>& into) {
    std::optional<Placement> one = heard(folder, on.root, on, readers);

    if (!one) {
        unknown(folder, on, into);

        return;
    }

    const Identity identity = one->recognition->identity;

    into.push_back(laid(on, std::move(*one), identity, top, readers.listings.get()));
}

// Where a track sits on its album: the disc (the first when nothing says which) and the number;
// nothing for a track without a number.
std::optional<std::pair<int, int>> seat_of(const Identity& track) {
    if (!track.number) return std::nullopt;

    return std::pair{track.disc.value_or(1), *track.number};
}

// The companions of a track (an `.lrc`, a description), without other tracks and videos of the same
// stem.
std::vector<stdfs::path> riders_of(const stdfs::path& track, Listings* listings) {
    std::vector<stdfs::path> made = companions(track, listed(track.parent_path(), listings));

    std::erase_if(made, [](const stdfs::path& one) { return media(one) == Media::audio || media(one) == Media::video; });

    return made;
}

// The name a file coming in keeps beside the one there: the layout's when it is free (FLAC beside
// MP3), otherwise as Explorer names it, " (2)" and up, past the names in the folder and those the
// item itself brings there.
stdfs::path beside(const stdfs::path& root, const stdfs::path& at, const std::vector<Step>& steps, Listings* listings) {
    std::error_code why;

    if (!stdfs::exists(root / at, why)) return at;

    std::vector<std::string> taken;

    for (const Listed& one : listed(root / at.parent_path(), listings).all) taken.push_back(text(one.path.filename()));

    for (const Step& step : steps)
        if (const auto* brought = std::get_if<Brought>(&step); brought != nullptr && brought->at.parent_path() == at.parent_path())
            taken.push_back(text(brought->at.filename()));

    return at.parent_path() / talcite::fs::from_string(numbered_aside(text(at.filename()), taken));
}

}

// The plan of a music shelf: an album in the root or under an artist folder is an item, a loose
// track is an unknown item. Every folder is read once for the whole plan, through the listings of
// the visit or, without a visit, of this plan alone: an album folder is asked whether it sounds,
// whether it holds albums, for its discs, its tracks and its companions, and each asks the same
// listing.
std::vector<Placement> albums(const Library& on, const codecs::Readers& given) {
    codecs::Readers readers = given;

    if (!readers.listings) readers.listings = std::make_shared<Listings>();

    Listings* const seen = readers.listings.get();

    std::vector<Placement> made;

    const Folder top = listed(on.root, seen);

    for (const Listed& one : top.all) {
        if (unseen(one.path)) continue;

        if (sound(one)) unknown(one.path, on, made);

        if (!one.folder) continue;

        const Folder inner = listed(one.path, seen);

        if (sounding(inner, seen) && !holding(inner, seen)) {
            album(one.path, on, readers, top, made);

            continue;
        }

        for (const Listed& each : inner.all) {
            if (unseen(each.path)) continue;

            if (sound(each)) unknown(each.path, on, made);

            if (each.folder && sounding(listed(each.path, seen), seen)) album(each.path, on, readers, top, made);
        }
    }

    return made;
}

// An album dropped in from outside: its recognition, tracks and doubts as if the folder lay in the
// shelf root; empty when the folder is not an album.
std::optional<Placement> dropped_album(const stdfs::path& folder, const Library& on, const codecs::Readers& readers) {
    // A file, or a folder without audio, is not an album; recognition would not take it. Neither is
    // an artist folder with a loose track, although it has audio.
    if (holding(listed(folder, readers.listings.get()), readers.listings.get())) return std::nullopt;

    Library beside = on;

    beside.root = folder.parent_path();

    return heard(folder, {}, beside, readers);
}

// The album under the identity `album`: the place from the layout and the steps for the tracks the
// item carries, moves within the shelf and brought files from outside it.
Placement arranged(const Library& on, Placement given, const Identity& album, Listings* listings) {
    return laid(on, std::move(given), album, listed(on.root, listings), listings);
}

namespace {

// An album meeting the one the library holds at its place (`met`): the library's root and readers,
// the tracks standing there by their seats (disc and number), the tracks coming in by their
// sources, the track each companion coming in belongs to, which brought files meet the same bytes
// (by the index of their step), and the clash each file in one answers to.
struct Meeting {
    stdfs::path root;
    const codecs::Readers& readers;
    std::map<std::pair<int, int>, stdfs::path> seated;
    std::map<stdfs::path, Identity> coming;
    std::map<stdfs::path, stdfs::path> ridden;
    std::vector<bool> there;
    std::map<stdfs::path, std::size_t> clashed;
};

// What the album `one` meets in the library: the tracks standing in the album by their seats (of
// two on one seat, a duplicate already, the first by name), the tracks it brings, and their
// companions.
Meeting met_with(const Library& on, const codecs::Readers& readers, const Placement& one) {
    Meeting made{on.root, readers, {}, {}, {}, std::vector<bool>(one.steps.size(), false), {}};

    std::vector<Part> standing = parts_of(on.root / one.to, {}, on, readers);

    std::sort(standing.begin(), standing.end(), [](const Part& left, const Part& right) { return left.from < right.from; });

    for (const Part& part : standing)
        if (const auto seat = seat_of(part.identity)) made.seated.emplace(*seat, part.from.lexically_relative(on.root));

    for (const Part& part : one.parts) made.coming.emplace(part.from, part.identity);

    for (const auto& [track, identity] : made.coming)
        for (const stdfs::path& rider : riders_of(track, readers.listings.get())) made.ridden.emplace(rider, track);

    return made;
}

// What every brought file of one kind (the tracks, or everything else) meets: nothing, the same
// bytes, or a clash for the person (`Placement::contests`). A track meets the track at its seat,
// whatever its name; any file meets what stands where it lands. A companion of a track in a clash
// follows that track and is not asked about.
void contested(Meeting& now, Placement& one, bool tracks) {
    std::error_code why;

    for (std::size_t at = 0; at < one.steps.size(); ++at) {
        const auto* brought = std::get_if<Brought>(&one.steps[at]);

        if (brought == nullptr || (media(brought->origin) == Media::audio) != tracks) continue;

        if (const auto rider = now.ridden.find(brought->origin); rider != now.ridden.end() && now.clashed.contains(rider->second)) continue;

        Contest made;

        made.incoming = brought->origin;
        made.at = brought->at;

        if (const auto found = now.coming.find(brought->origin); found != now.coming.end())
            if (const auto seat = seat_of(found->second))
                if (const auto taken = now.seated.find(*seat); taken != now.seated.end()) {
                    made.present = taken->second;
                    made.disc = seat->first;
                    made.number = seat->second;
                }

        if (made.present.empty() && stdfs::is_regular_file(now.root / brought->at, why)) made.present = brought->at;

        if (made.present.empty()) continue;

        if (same_bytes(brought->origin, now.root / made.present)) {
            now.there[at] = true;

            continue;
        }

        made.suggested = beside(now.root, brought->at, one.steps, now.readers.listings.get());
        now.clashed.emplace(brought->origin, one.contests.size());
        one.contests.push_back(std::move(made));
    }
}

// The clash a brought file answers to: its own, or its track's; nothing when it is in none.
std::optional<std::size_t> owner_of(const Meeting& now, const Brought& brought) {
    if (const auto own = now.clashed.find(brought.origin); own != now.clashed.end()) return own->second;

    if (const auto rider = now.ridden.find(brought.origin); rider != now.ridden.end() && now.clashed.contains(rider->second))
        return now.clashed.at(rider->second);

    return std::nullopt;
}

// Whether a file stands where a step brings one.
bool covering(const stdfs::path& root, const stdfs::path& at) {
    std::error_code why;

    return stdfs::is_regular_file(root / at, why);
}

// Replace: the old file goes to the library's trash first (once, when two tracks come in for one
// seat), and the old track's companions follow the new track's name, or go to the trash too when
// the new one brings its own under that name; a companion that lands on a file of other bytes sends
// that file to the trash. Whether the brought file still comes in (one that meets its own bytes
// does not).
bool replaced_by(const Meeting& now, const Placement& one, const Contest& contest, bool own, const Brought& brought, std::vector<Step>& made) {
    std::error_code why;

    if (!own) {
        if (!covering(now.root, brought.at)) return true;

        if (same_bytes(brought.origin, now.root / brought.at)) return false;

        made.push_back(Trashed{brought.at});

        return true;
    }

    const bool gone = std::any_of(made.begin(), made.end(), [&contest](const Step& each) {
        const auto* thrown = std::get_if<Trashed>(&each);

        return thrown != nullptr && thrown->from == contest.present;
    });

    if (!gone) made.push_back(Trashed{contest.present});

    const std::string stem = text(contest.at.stem());
    const std::vector<stdfs::path> riders =
        media(contest.present) == Media::audio ? riders_of(now.root / contest.present, now.readers.listings.get()) : std::vector<stdfs::path>{};

    for (const stdfs::path& rider : riders) {
        const stdfs::path from = rider.lexically_relative(now.root);
        const stdfs::path to = contest.at.parent_path() / renamed(rider, now.root / contest.present, stem);

        const bool brings = std::any_of(one.steps.begin(), one.steps.end(), [&to](const Step& each) {
            const auto* file = std::get_if<Brought>(&each);

            return file != nullptr && unicode::caseless(text(file->at)) == unicode::caseless(text(to));
        });

        if (unicode::caseless(text(from)) == unicode::caseless(text(to))) continue;

        if (brings) made.push_back(Trashed{from});
        else if (!stdfs::exists(now.root / to, why)) made.push_back(Moved{from, to});
    }

    return true;
}

// Keep both: the new file under the name given (the proposal when empty), its companions after it,
// and the old one renamed first when the person gave it a new name (`displacing`). Whether the
// brought file still comes in (a companion that meets its own bytes under its new name does not).
bool kept_both(const Meeting& now, const Contest& contest, const Ruling& ruling, bool own, Brought& brought, std::vector<Step>& made) {
    const stdfs::path named = ruling.named.empty() ? contest.suggested : contest.at.parent_path() / talcite::fs::from_string(ruling.named);

    if (own) {
        for (Step& moved : displacing(now.root, ruling.displaced, contest.present)) made.push_back(std::move(moved));

        brought.at = named;

        return true;
    }

    brought.at = named.parent_path() / renamed(brought.origin, contest.incoming, text(named.stem()));

    return !(covering(now.root, brought.at) && same_bytes(brought.origin, now.root / brought.at));
}

// An NFO the album gets is filled in when one stands there or arrives.
void freshened(const stdfs::path& root, std::vector<Step>& made) {
    std::error_code why;

    for (Step& step : made)
        if (auto* wrote = std::get_if<Wrote>(&step))
            wrote->fresh = !stdfs::exists(root / wrote->at, why) && std::none_of(made.begin(), made.end(), [&wrote](const Step& each) {
                const auto* file = std::get_if<Brought>(&each);

                return file != nullptr && file->at == wrote->at;
            });
}

}

// An album dropped in where the library already holds one at its place: the two merge, as folders
// do in Explorer. What is new comes in; a file that is there with the same bytes, and a folder that
// already stands, are left out, and when nothing is left the album is present (`present`). A track
// coming in meets the track standing at its seat, the same disc and number, read from the tags
// (`Plan::readers`) or the names, whatever its name and extension: FLAC against MP3 is the same
// track. Such a track, and any other file that would land on one of other bytes (a cover, a
// booklet), is a clash for the person (`Placement::contests`, `contested`), with the name it would
// keep beside the old one (`beside`). A track's companions follow its answer and are never asked
// about themselves.
//
// The answers (`Placement::rulings`) give the steps: Replace (`replaced_by`), Keep both
// (`kept_both`); Skip, and a clash still unanswered, bring nothing of the file. No music server
// knows versions of a track, so both stay as a duplicate in the album; the clash window says so.
void met(const Library& on, const codecs::Readers& readers, Placement& one) {
    std::error_code why;

    one.contests.clear();

    if (one.to.empty() || !stdfs::is_directory(on.root / one.to, why)) return;

    Meeting now = met_with(on, readers, one);

    contested(now, one, true);
    contested(now, one, false);

    std::vector<Step> made;

    for (std::size_t at = 0; at < one.steps.size(); ++at) {
        Step step = one.steps[at];

        if (const auto* folder = std::get_if<Made>(&step); folder != nullptr && stdfs::is_directory(now.root / folder->at, why)) continue;

        auto* brought = std::get_if<Brought>(&step);

        if (brought == nullptr) {
            made.push_back(std::move(step));

            continue;
        }

        const std::optional<std::size_t> owner = owner_of(now, *brought);

        if (!owner) {
            if (!now.there[at]) made.push_back(std::move(step));

            continue;
        }

        const Contest& contest = one.contests[*owner];
        const Ruling* ruling = ruling_of(one, contest);
        const bool own = contest.incoming == brought->origin;

        if (ruling == nullptr || ruling->way == Ruling::Way::skip || ruling->way == Ruling::Way::trash) continue;

        const bool coming = ruling->way == Ruling::Way::replace ? replaced_by(now, one, contest, own, *brought, made)
                                                                 : kept_both(now, contest, *ruling, own, *brought, made);

        if (coming) made.push_back(std::move(step));
    }

    freshened(now.root, made);

    const bool bringing = std::any_of(made.begin(), made.end(), [](const Step& step) { return std::holds_alternative<Brought>(step); });

    one.present = !bringing && one.contests.empty();
    one.steps = one.present ? std::vector<Step>{} : std::move(made);
}

}
