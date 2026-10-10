#include "twa/shelf.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "text.hpp"

// Shelves: the list of shelves read from the settings and written back, the shelf a path lies on,
// the kind of media by extension, and the weight of an item's folder. Nothing here touches the disk
// directly: the weight goes through `talcite::fs`, like everything the loop thread orders. Parsing
// and spelling of names live in `names.cpp`, the scan in `scan.cpp`, recognizing a folder before the
// library dialog in `inspection.cpp`, and the layouts in `convention.cpp`.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

struct Known {
    std::string_view ending;
    Media media;
};

constexpr std::array<Known, 34> knowns{{
    {".mkv", Media::video},  {".mp4", Media::video},   {".m4v", Media::video},
    {".avi", Media::video},  {".mov", Media::video},   {".wmv", Media::video},
    {".ts", Media::video},   {".m2ts", Media::video},  {".webm", Media::video},
    {".mpg", Media::video},  {".mpeg", Media::video},  {".flac", Media::audio},
    {".mp3", Media::audio},  {".m4a", Media::audio},   {".ogg", Media::audio},
    {".opus", Media::audio}, {".wav", Media::audio},   {".aac", Media::audio},
    {".wma", Media::audio},  {".epub", Media::book},   {".mobi", Media::book},
    {".azw3", Media::book},  {".pdf", Media::book},    {".fb2", Media::book},
    {".djvu", Media::book},  {".jpg", Media::image},   {".jpeg", Media::image},
    {".png", Media::image},  {".webp", Media::image},  {".srt", Media::subtitle},
    {".ass", Media::subtitle}, {".sub", Media::subtitle}, {".vtt", Media::subtitle},
    {".nfo", Media::nfo},
}};

}

// The list of shelves from the settings. A broken entry (an empty root, an unknown layout or realm)
// is skipped, not reported: the file is written by a person, and one bad line must not take the rest
// with it.
std::vector<Library> libraries(const std::vector<std::map<std::string, std::string>>& listed) {
    std::vector<Library> made;

    for (const auto& one : listed) {
        const auto root = one.find("root");
        const auto how = one.find("layout");
        const auto what = one.find("realm");

        if (root == one.end() || how == one.end() || what == one.end() || root->second.empty()) continue;

        const std::optional<Layout> shaped = layout(how->second);
        const std::optional<Realm> realmed = realm(what->second);

        if (!shaped || !realmed) continue;

        made.push_back(Library{.root = talcite::fs::restored(root->second), .layout = *shaped, .realm = *realmed});
    }

    return made;
}

// The shelves as settings entries (root, layout and realm), the reverse of `libraries`.
std::vector<std::map<std::string, std::string>> listed(std::span<const Library> shelves) {
    std::vector<std::map<std::string, std::string>> made;

    for (const Library& one : shelves)
        made.push_back({{"root", talcite::fs::stored(one.root)},
                        {"layout", std::string{convention(one.layout).name}},
                        {"realm", std::string{name_of(one.realm)}}});

    return made;
}

// The shelf a path lies on, which the panel asks at every entry into a folder. The comparison is
// lexical after normalizing, without the disk; with nested roots the deeper one wins.
std::optional<Library> library(const stdfs::path& path, std::span<const Library> shelves) {
    const stdfs::path wanted = path.lexically_normal();

    std::optional<Library> found;
    std::size_t deepest = 0;

    for (const Library& one : shelves) {
        const stdfs::path root = one.root.lexically_normal();
        const stdfs::path relative = wanted.lexically_relative(root);

        if (relative.empty() || *relative.begin() == "..") continue;

        const std::size_t depth = static_cast<std::size_t>(std::distance(root.begin(), root.end()));

        if (!found || depth > deepest) {
            found = one;
            deepest = depth;
        }
    }

    return found;
}

// The kind of media of a file, by its extension, ignoring case; an unknown one is `Media::other`.
Media media(const stdfs::path& file) {
    const std::string ending = lowered(talcite::fs::to_string(file.extension()));

    for (const Known& one : knowns)
        if (one.ending == ending) return one.media;

    return Media::other;
}

namespace {

constexpr std::array<std::pair<Media, std::string_view>, 7> tags{{{Media::video, "video"},
                                                                  {Media::subtitle, "subtitle"},
                                                                  {Media::image, "image"},
                                                                  {Media::nfo, "nfo"},
                                                                  {Media::audio, "audio"},
                                                                  {Media::book, "book"},
                                                                  {Media::other, "other"}}};

}

// The kind of a file as a word, for storage (mailboxes, invitations) and for talk between computers.
std::string_view media_word(Media one) {
    for (const auto& [which, said] : tags)
        if (which == one) return said;

    return "other";
}

// The kind of media named by a word from `media_word`; an unknown word gives nothing.
std::optional<Media> media_named(std::string_view said) {
    for (const auto& [which, name] : tags)
        if (name == said) return which;

    return std::nullopt;
}

// The weight of an item's folder: all regular files in it, recursively (video, posters, NFO,
// subtitles, extras). That is what size means to someone moving a film to another disk. Links are
// neither counted nor followed (`walk` does not cross them), because a link to a neighboring library
// would count someone else's content. The weight is computed apart from the scan, so the panel shows
// its items at once and the weights arrive later (`Panels::Scales`).
talcite::Promise<std::uintmax_t> weighed(const stdfs::path& folder) {
    return talcite::fs::walk(folder).then([](std::vector<talcite::fs::Entry> found) {
        std::uintmax_t whole = 0;

        for (const talcite::fs::Entry& one : found)
            if (one.kind == talcite::fs::Kind::file) whole += one.size;

        return whole;
    });
}

}
