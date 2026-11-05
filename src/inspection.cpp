#include "twa/shelf.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

#include "talcite/fs.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/nfo.hpp"
#include "den.hpp"
#include "probes.hpp"
#include "unwanted.hpp"

namespace twa::shelf {

namespace stdfs = std::filesystem;

// A cheap test before proposing a library: whether what the panel has already read holds at least
// three things that look like films, either a video or a folder with a year in its name (four digits
// 1900-2099 set apart from the rest). It does not touch the disk; only when it says yes do the panels
// look deeper (`inspected`). Without it, entering any folder on a NAS would read two hundred entries
// down the tree.
bool promising(std::span<const talcite::fs::Entry> listed) {
    const auto dated = [](const std::string& name) {
        for (std::size_t at = 0; at + 4 <= name.size(); ++at) {
            const bool alone = (at == 0 || name[at - 1] < '0' || name[at - 1] > '9') &&
                               (at + 4 == name.size() || name[at + 4] < '0' || name[at + 4] > '9');

            if (!alone) continue;

            const std::string_view four{name.data() + at, 4};

            if ((four.starts_with("19") || four.starts_with("20")) &&
                std::all_of(four.begin(), four.end(), [](char one) { return one >= '0' && one <= '9'; }))
                return true;
        }

        return false;
    };

    std::size_t made = 0;

    for (const talcite::fs::Entry& one : listed) {
        const std::string name = talcite::fs::to_string(one.where.filename());

        if (name.empty() || name.front() == '.') continue;

        const bool film = one.kind == talcite::fs::Kind::folder ? dated(name) : media(one.where) == Media::video;

        if (film && ++made >= 3) return true;
    }

    return false;
}

// Looks at a folder before the Library settings window opens. The realm comes from the kinds of
// media in the root and up to two levels below it (music lies as Artist/Album/track), the layout
// from a majority vote of `Nfo::layout()` over the NFO files found. It stops after `most` entries
// and as many NFO files, because the window opens only after it returns and must not read the whole
// disk. Without an XML provider there is no layout and `described` stays zero; the realm is still
// counted. A tie in the realm goes to films, the most common kind of library.
//
// A `.twa` folder is not walked: its trash holds real films that are not in the library any more,
// and they would sway the realm. One met below the root, with a description in it, is a library
// lying inside this folder (`below`, the first one met), which the window of a new library warns
// about; within the same bounds as the rest, so it may miss one deeper or later in the order.
//
// What the shelf does not see (`unseen`: hidden entries and the bins, snapshots and thumbnails a NAS
// keeps) is not counted either: a snapshot holds whole copies of films, and the guess would follow
// things the library's own scan never looks at.
Inspection inspected(const stdfs::path& root, codecs::Xml codec,
                std::size_t most) {
    constexpr int depth = 2;

    Inspection made;

    std::error_code why;

    std::size_t seen = 0;
    std::size_t video = 0;
    std::size_t audio = 0;
    std::size_t book = 0;
    std::map<Layout, std::size_t> votes;
    std::size_t read = 0;

    const auto counted = [&](const stdfs::path& file) {
        switch (media(file)) {
            case Media::video: ++video; break;
            case Media::audio: ++audio; break;
            case Media::book: ++book; break;
            default: break;
        }
    };

    const auto voted = [&](const stdfs::path& file) {
        if (!codec.bound() || read >= most || media(file) != Media::nfo) return false;

        ++read;

        try {
            Nfo one{codec};

            one.bytes(slurped(file));

            if (const std::optional<Layout> layout = one.layout()) ++votes[*layout];
        } catch (const std::exception&) {
            return false;
        }

        return true;
    };

    // Whether the entry is a `.twa` folder; one with a description marks a library at `folder`.
    const auto denned = [&](const stdfs::directory_entry& one, const stdfs::path& folder, int level) {
        if (one.path().filename() != den_of(folder).filename()) return false;

        if (level > 0 && !made.below && stdfs::is_regular_file(description_of(folder), why)) made.below = folder;

        return true;
    };

    // Walks a folder at depth `level` below the root: true when an NFO lay in it or below it.
    const auto walked = [&](const auto& self, const stdfs::path& folder, int level) -> bool {
        bool noted = false;

        for (const stdfs::directory_entry& one : stdfs::directory_iterator{folder, why}) {
            if (++seen > most || unwanted()) break;

            if (one.is_symlink(why)) continue;

            if (one.is_directory(why)) {
                if (denned(one, folder, level) || unseen(one.path())) continue;

                if (level < depth && self(self, one.path(), level + 1)) noted = true;

                continue;
            }

            if (unseen(one.path())) continue;

            counted(one.path());

            if (voted(one.path())) noted = true;
        }

        return noted;
    };

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{root, why}) {
        if (++seen > most) break;

        if (one.is_symlink(why)) continue;

        if (!one.is_directory(why)) {
            if (unseen(one.path())) continue;

            counted(one.path());

            if (voted(one.path())) ++made.described;

            continue;
        }

        if (denned(one, root, 0) || unseen(one.path())) continue;

        ++made.folders;

        if (walked(walked, one.path(), 1)) ++made.described;
    }

    if (video + audio + book > 0) {
        if (video >= audio && video >= book) made.realm = Realm::film;
        else if (audio >= book) made.realm = Realm::music;
        else made.realm = Realm::book;
    }

    std::size_t best = 0;

    for (const auto& [layout, count] : votes)
        if (count > best) {
            best = count;
            made.layout = layout;
        }

    return made;
}

}
