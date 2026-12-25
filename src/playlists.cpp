#include "playlists.hpp"

#include <algorithm>
#include <charconv>
#include <map>
#include <regex>
#include <set>
#include <tuple>
#include <utility>

#include "tal/text.hpp"

#include "albumgaps.hpp"
#include "codepages.hpp"

// The playlists that lie in the folder of an album (.m3u, .m3u8): what they list, which files of
// the album their entries mean, also once those were renamed, which of them the album misses, and
// the playlist written anew when its files get other names. All of it pure.
namespace twa {

namespace {

// How alike an entry and a track must be (`track_likeness`) to be the same without the same path.
constexpr double paired_alike = 0.75;

// The most pairs of an entry and a track weighed by their likeness: a list of thousands of tracks
// from elsewhere is not of this album.
constexpr std::size_t most_weighed = 40'000;

// The share of the entries of a playlist that must have their files for it to be of the album.
constexpr double of_album_from = 0.6;

// The share of its length in the playlist below which a file is cut short.
constexpr double cut_short_below = 0.9;

// Whether `path` (its slashes "/") begins at the root of a disk or of a server.
bool rooted(std::string_view path) { return path.starts_with('/') || (path.size() > 1 && path[1] == ':'); }

// The parts of `path` between its slashes, the empty ones and "." passed.
std::vector<std::string> path_parts(std::string_view path) {
    std::vector<std::string> made;

    for (std::size_t from = 0; from < path.size();) {
        const std::size_t end = std::min(path.find('/', from), path.size());
        std::string part{path.substr(from, end - from)};

        if (!part.empty() && part != ".") made.push_back(std::move(part));

        from = end + 1;
    }

    return made;
}

// `parts` from the one at `from`, joined by slashes.
std::string joined(const std::vector<std::string>& parts, std::size_t from) {
    std::string made;

    for (std::size_t at = from; at < parts.size(); ++at) made += (made.empty() ? "" : "/") + parts[at];

    return made;
}

// The entries of `entries` that begin at the root of a disk made relative to the folder all of them
// share; where they share none they are passed, as is a single one, taken by the name of its file.
void settle_rooted(std::vector<Playlist::Entry>& entries) {
    std::optional<std::vector<std::string>> shared;

    for (const Playlist::Entry& one : entries) {
        if (!rooted(one.listed.path)) continue;

        std::vector<std::string> folders = path_parts(one.listed.path);

        folders.pop_back();

        if (!shared) {
            shared = std::move(folders);

            continue;
        }

        std::size_t same = 0;

        while (same < shared->size() && same < folders.size() && tal::text::lowered((*shared)[same]) == tal::text::lowered(folders[same])) ++same;

        shared->resize(same);
    }

    if (!shared) return;

    if (shared->empty()) {
        std::erase_if(entries, [](const Playlist::Entry& one) { return rooted(one.listed.path); });

        return;
    }

    for (Playlist::Entry& one : entries)
        if (rooted(one.listed.path)) one.listed.path = joined(path_parts(one.listed.path), shared->size());
}

// The artist, the title and the length "#EXTINF:seconds,Artist - Title" gives in `line`: the title
// alone without " - ", no length for one of nothing or less (a stream).
Listed extinf_read(const std::string& line) {
    Listed made;
    const std::size_t comma = line.find(',');
    const std::string said = comma == std::string::npos ? std::string{} : line.substr(comma + 1);
    const std::size_t dash = said.find(" - ");
    long long seconds = 0;
    const auto [end, fault] = std::from_chars(line.data() + 8, line.data() + line.size(), seconds);

    if (fault == std::errc{} && end != line.data() + 8 && seconds > 0 && seconds < 86'400) made.length = std::chrono::seconds{seconds};

    if (dash != std::string::npos && dash > 0) {
        made.artist = said.substr(0, dash);
        made.title = said.substr(dash + 3);
    } else {
        made.title = said;
    }

    return made;
}

// `line` without its end and the spaces around it.
std::string trimmed_line(std::string line) {
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();

    line.erase(0, std::min(line.find_first_not_of(" \t"), line.size()));

    return line;
}

// The path of the entry on `line`: its backslashes as slashes and without "./" before it.
std::string path_on(const std::string& line) {
    std::string made = trimmed_line(line);

    std::replace(made.begin(), made.end(), '\\', '/');

    while (made.starts_with("./")) made.erase(0, 2);

    return made;
}

// The track the entry `one` tells of, as its "#EXTINF", else the name of its file, says it.
Track track_listed(const Listed& one) {
    Track made;

    made.where = tal::Path{one.path};
    made = track_tidied(std::move(made));

    if (!one.title.empty()) made.title = one.title;

    made.length = one.length;

    return made;
}

}

// How many of its tracks the album misses.
std::size_t AlbumListing::missing() const {
    return static_cast<std::size_t>(std::count_if(tracks.begin(), tracks.end(), [](const ListedTrack& one) { return !one.local; }));
}

// How many of its tracks the album has cut short.
std::size_t AlbumListing::cut() const {
    return static_cast<std::size_t>(std::count_if(tracks.begin(), tracks.end(), [](const ListedTrack& one) { return one.cut; }));
}

// Whether `name` is of a playlist by its ending (.m3u, .m3u8, in any case).
bool playlist_named(std::string_view name) {
    const std::string lowered = tal::text::lowered(name);

    return lowered.ends_with(".m3u") || lowered.ends_with(".m3u8");
}

// The playlist `bytes` hold: of an .m3u8 (`eight`) UTF-8; of an .m3u UTF-8 where it is that, else
// Windows-1250; a mark of UTF-8 before it noted. Its lines with their ends, and its entries in
// their order (W10b): the path of each relative to the playlist, its backslashes as slashes and
// without "./" before it, with the artist, the title and the length of "#EXTINF" before it
// (`extinf_read`). Paths from the root of a disk ("/…", "C:\…", "\\server\…") are taken from the
// folder they share (`settle_rooted`); the other lines beginning with "#" and addresses
// ("http://…") are passed, as no folder of an album holds them.
Playlist playlist_read(std::string_view bytes, bool eight) {
    Playlist made;
    std::string text;

    if (bytes.starts_with("\xEF\xBB\xBF")) {
        made.letters = Playlist::Letters::marked;
        text = bytes.substr(3);
    } else if (std::all_of(bytes.begin(), bytes.end(), [](char one) { return static_cast<unsigned char>(one) < 0x80; })) {
        text = bytes;
    } else if (eight || tal::text::valid(bytes)) {
        made.letters = Playlist::Letters::utf8;
        text = bytes;
    } else {
        made.letters = Playlist::Letters::windows;
        text = decoded_1250(bytes);
    }

    Listed next;

    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find('\n', at), text.size() - 1);

        made.lines.push_back(text.substr(at, end + 1 - at));
        at = end + 1;

        const std::string line = trimmed_line(made.lines.back());
        const std::string path = path_on(line);

        if (path.empty()) continue;

        if (line.starts_with('#')) {
            if (line.size() > 8 && tal::text::lowered(line.substr(0, 8)) == "#extinf:") next = extinf_read(line);

            continue;
        }

        if (path.find("://") == std::string::npos) {
            next.path = path;
            made.entries.push_back(Playlist::Entry{made.lines.size() - 1, std::move(next)});
        }

        next = Listed{};
    }

    settle_rooted(made.entries);

    return made;
}

// What `list` lists, in its order.
std::vector<Listed> listed_in_playlist(const Playlist& list) {
    std::vector<Listed> made;

    for (const Playlist::Entry& one : list.entries) made.push_back(one.listed);

    return made;
}

// The bytes of `list` with the path of each entry that has one in `paths` written in its place, in
// the slashes the playlist writes; every other line, its end and the letters of the playlist stay.
// Letters Windows-1250 has none of, or any past ASCII in a playlist that had none, make it UTF-8
// with its mark. None when no path changes.
std::optional<std::string> playlist_repointed(const Playlist& list, const std::vector<std::optional<std::string>>& paths) {
    std::vector<std::string> lines = list.lines;
    bool changed = false;
    const bool backward = std::any_of(list.entries.begin(), list.entries.end(), [&list](const Playlist::Entry& one) { return list.lines[one.line].find('\\') != std::string::npos; });

    for (std::size_t at = 0; at < list.entries.size() && at < paths.size(); ++at) {
        std::string& line = lines[list.entries[at].line];

        if (!paths[at] || *paths[at] == path_on(line)) continue;

        const std::size_t body = line.find_last_not_of("\r\n");
        std::string path = *paths[at];

        if (backward) std::replace(path.begin(), path.end(), '/', '\\');

        line = path + (body == std::string::npos ? line : line.substr(body + 1));
        changed = true;
    }

    if (!changed) return std::nullopt;

    std::string made;

    for (const std::string& one : lines) made += one;

    const bool plain = std::all_of(made.begin(), made.end(), [](char one) { return static_cast<unsigned char>(one) < 0x80; });

    if (plain) return made;

    if (list.letters == Playlist::Letters::utf8) return made;

    if (list.letters == Playlist::Letters::windows)
        if (std::optional<std::string> bytes = encoded_1250(made)) return bytes;

    return "\xEF\xBB\xBF" + made;
}

// The artist and the album the name of a playlist (its stem) says, as the name of a folder of an
// album says them ("Band - Album (1997)"), without a number before it ("00 - Band - Album",
// "00-band-album") — empty for a name of a disc ("CD1") or of nothing but a number.
std::string listing_named(std::string_view stem) {
    static const std::regex numbered{R"(^\s*\d{1,3}\s*[-._ ]\s*(.+)$)"};
    std::string made{stem};
    std::smatch found;

    if (std::regex_match(made, found, numbered)) made = found.str(1);

    if (disc_named(made) || made.find_first_not_of("0123456789 -_.") == std::string::npos) return {};

    return made;
}

// Which of `tracks`, at `places` relative to the folder of the playlist, each entry of `listed`
// means: the one at its path, case aside; else, since files get other names, the one alike enough
// by its title and length (`track_likeness`; of the same title whatever the length, since a file
// may be cut short; the number telling apart two alike), the most alike first, each track once.
// None for an entry of a file that is not there.
std::vector<std::optional<std::size_t>> listing_paired(const std::vector<Listed>& listed, const std::vector<Track>& tracks, const std::vector<std::string>& places) {
    std::vector<std::optional<std::size_t>> made(listed.size());
    std::map<std::string, std::size_t> by_place;
    std::set<std::size_t> taken;

    for (std::size_t at = 0; at < tracks.size() && at < places.size(); ++at) by_place.emplace(tal::text::lowered(places[at]), at);

    for (std::size_t at = 0; at < listed.size(); ++at)
        if (const auto found = by_place.find(tal::text::lowered(listed[at].path)); found != by_place.end() && taken.insert(found->second).second) made[at] = found->second;

    std::vector<std::size_t> lone;
    std::vector<std::size_t> free;

    for (std::size_t at = 0; at < listed.size(); ++at)
        if (!made[at]) lone.push_back(at);

    for (std::size_t at = 0; at < tracks.size(); ++at)
        if (!taken.contains(at)) free.push_back(at);

    if (lone.empty() || free.empty() || lone.size() * free.size() > most_weighed) return made;

    std::vector<std::tuple<double, std::size_t, std::size_t>> alike;

    for (const std::size_t entry : lone) {
        const Track told = track_listed(listed[entry]);
        Released wanted;

        wanted.title = told.title;
        wanted.length = told.length;

        for (const std::size_t track : free) {
            const bool same_title = title_likeness(tracks[track].title, wanted.title) == 1.0;
            const double likeness = std::max(track_likeness(tracks[track], wanted), same_title ? paired_alike : 0.0);

            if (likeness < paired_alike) continue;

            const bool numbered = told.number && tracks[track].number == told.number;

            alike.emplace_back(likeness + (numbered ? 0.01 : 0.0), entry, track);
        }
    }

    std::stable_sort(alike.begin(), alike.end(), [](const auto& one, const auto& other) { return std::get<0>(one) > std::get<0>(other); });

    for (const auto& [likeness, entry, track] : alike)
        if (!made[entry] && taken.insert(track).second) made[entry] = track;

    return made;
}

// The album of `tracks` (at `places` relative to the folder of the playlist `name`) as the playlist
// lists it (`listed`): each entry with its track (`listing_paired`), or missing; a track much
// shorter than the playlist says cut short. A track there keeps its disc and its number; one
// missing has the number its file's name gives, else the one after the entry before it, and the
// disc of those listed beside it in the same folder. Without tracks when fewer than three in five
// of the entries have theirs: the playlist is of something else.
AlbumListing album_listed(std::string name, const std::vector<Listed>& listed, const std::vector<Track>& tracks, const std::vector<std::string>& places) {
    AlbumListing made;
    const std::vector<std::optional<std::size_t>> pairs = listing_paired(listed, tracks, places);
    const auto found = static_cast<std::size_t>(std::count_if(pairs.begin(), pairs.end(), [](const std::optional<std::size_t>& one) { return one.has_value(); }));

    made.name = std::move(name);

    if (listed.empty() || static_cast<double>(found) < of_album_from * static_cast<double>(listed.size())) return made;

    const auto folder_of = [&listed](std::size_t at) {
        const std::size_t slash = listed[at].path.rfind('/');

        return slash == std::string::npos ? std::string{} : tal::text::lowered(listed[at].path.substr(0, slash));
    };
    std::map<std::string, int> discs;

    for (std::size_t at = 0; at < listed.size(); ++at)
        if (pairs[at]) discs.emplace(folder_of(at), tracks[*pairs[at]].disc.value_or(1));

    std::map<std::string, std::pair<int, int>> before;

    for (std::size_t at = 0; at < listed.size(); ++at) {
        const std::string folder = folder_of(at);
        const Track told = track_listed(listed[at]);
        const auto last = before.find(folder);
        ListedTrack one;

        one.title = told.title;
        one.length = listed[at].length;
        one.local = pairs[at];

        if (pairs[at]) {
            const Track& mine = tracks[*pairs[at]];

            one.disc = mine.disc.value_or(1);
            one.number = mine.number.value_or(last != before.end() ? last->second.second + 1 : 1);
            one.cut = mine.length && one.length && static_cast<double>(mine.length->count()) < cut_short_below * static_cast<double>(one.length->count());

            if (listed[at].title.empty() && !mine.title.empty()) one.title = mine.title;
        } else {
            const auto disc = discs.find(folder);

            one.disc = last != before.end() ? last->second.first : disc != discs.end() ? disc->second : disc_named(folder).value_or(1);
            one.number = told.number.value_or(last != before.end() ? last->second.second + 1 : 1);
        }

        before[folder] = {one.disc, one.number};
        made.tracks.push_back(std::move(one));
    }

    return made;
}

// The path of `file` as a playlist in `folder` writes it: relative to it, with slashes, and "../"
// for each folder up to the one that holds both.
std::string path_between(const tal::Path& folder, const tal::Path& file) {
    const std::vector<std::string> from = path_parts(folder.stored());
    const std::vector<std::string> to = path_parts(file.stored());
    std::size_t same = 0;

    while (same < from.size() && same + 1 < to.size() && from[same] == to[same]) ++same;

    std::string made;

    for (std::size_t up = same; up < from.size(); ++up) made += "../";

    return made + joined(to, same);
}

}
