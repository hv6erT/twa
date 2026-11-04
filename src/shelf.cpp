#include "twa/shelf.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"

// Shelves: the shelf a path lies on among those given, the kind of media by extension, and the
// weight of an item's folder. Nothing here touches the disk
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

// An ending of at most eight ASCII bytes as one number, the first byte lowest, so that two endings
// are the same when their numbers are.
constexpr std::uint64_t packed(std::string_view ending) {
    std::uint64_t made = 0;

    for (std::size_t at = 0; at < ending.size(); ++at)
        made |= std::uint64_t{static_cast<unsigned char>(ending[at])} << (8 * at);

    return made;
}

// The known endings as `packed` numbers, in the order of `knowns`.
constexpr std::array<std::uint64_t, knowns.size()> numbers = [] {
    std::array<std::uint64_t, knowns.size()> made{};

    for (std::size_t at = 0; at < knowns.size(); ++at) made[at] = packed(knowns[at].ending);

    return made;
}();

// The extension of the file, as `path::extension` gives it, in lowercase ASCII as one `packed`
// number; nothing when it is empty, longer than eight characters or not ASCII, since no known
// ending is.
std::optional<std::uint64_t> ending_of(const stdfs::path& file) {
    using Unit = std::make_unsigned_t<stdfs::path::value_type>;

    const stdfs::path ending = file.extension();
    const stdfs::path::string_type& text = ending.native();

    if (text.empty() || text.size() > 8) return std::nullopt;

    std::uint64_t made = 0;

    for (std::size_t at = 0; at < text.size(); ++at) {
        std::uint64_t one = static_cast<Unit>(text[at]);

        if (one > 0x7F) return std::nullopt;

        if (one >= 'A' && one <= 'Z') one += 'a' - 'A';

        made |= one << (8 * at);
    }

    return made;
}

}

// The library among `shelves` that a path lies in. The mailboxes ask it of the libraries found at
// their two ends. The comparison is lexical after normalizing, without the disk; with nested roots
// the deeper one wins.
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
    const std::optional<std::uint64_t> ending = ending_of(file);

    if (!ending) return Media::other;

    for (std::size_t at = 0; at < knowns.size(); ++at)
        if (numbers[at] == *ending) return knowns[at].media;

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
