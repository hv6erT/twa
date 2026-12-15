#include "kinds.hpp"

#include <algorithm>
#include <array>
#include <string>

#include "tal/text.hpp"

#include "folderrows.hpp"

namespace twa {

namespace {

constexpr auto film_endings = std::to_array<std::string_view>({"mkv", "mp4", "m4v", "avi", "mov", "wmv", "mpg", "mpeg", "m2v", "ts", "m2ts", "mts", "webm", "ogv",
                                                        "flv", "vob", "3gp", "3g2", "asf", "rm", "rmvb", "divx", "f4v"});
constexpr auto sound_endings = std::to_array<std::string_view>({"mp3", "flac", "m4a", "m4b", "ogg", "oga", "opus", "wav", "wma", "aac", "ape", "wv",
                                                         "alac", "aif", "aiff", "dsf", "dff", "mka", "mpc", "tta", "mid", "midi"});
constexpr auto image_endings = std::to_array<std::string_view>({"jpg", "jpeg", "jpe", "png", "gif", "webp", "bmp", "tif", "tiff", "heic", "heif", "avif",
                                                         "svg", "ico", "jxl", "psd", "raw", "cr2", "cr3", "nef", "arw", "dng", "orf", "rw2"});
constexpr auto archive_endings = std::to_array<std::string_view>({"zip", "7z", "rar", "tar", "gz", "tgz", "bz2", "tbz2", "xz", "txz", "zst", "lz",
                                                           "lzma", "cab", "iso", "img", "dmg", "cpio", "arj", "deb"});
constexpr auto text_endings = std::to_array<std::string_view>({"txt", "md", "pdf", "nfo", "srt", "ass", "ssa", "sub", "idx", "vtt", "doc", "docx", "odt", "rtf", "epub",
                                                        "log", "cue", "json", "xml", "csv", "html", "htm", "tex", "ini", "cfg", "yaml", "yml", "toml", "djvu", "mobi"});

// Whether `ending` is one of `known`.
template <std::size_t N>
bool among(const std::array<std::string_view, N>& known, std::string_view ending) {
    return std::find(known.begin(), known.end(), ending) != known.end();
}

}

// The kind of `one` for its sign in a folder: a folder (or a link to one); else what its ending,
// in any case, says: a film, music, an image, an archive, a text or a document; anything else is
// "other".
FileKind file_kind(const tal::fs::Entry& one) {
    if (keep_folder_cards(one)) return FileKind::folder;

    const std::string ending = tal::text::lowered(one.where.extension());

    if (among(film_endings, ending)) return FileKind::film;

    if (among(sound_endings, ending)) return FileKind::music;

    if (among(image_endings, ending)) return FileKind::image;

    if (among(archive_endings, ending)) return FileKind::archive;

    if (among(text_endings, ending)) return FileKind::text;

    return FileKind::other;
}

// The name of `one` in the glyphs and the parts of a skin ("kind.<name>", "kind-<name>").
std::string_view kind_name(FileKind one) {
    switch (one) {
        case FileKind::folder: return "folder";
        case FileKind::up: return "up";
        case FileKind::film: return "film";
        case FileKind::music: return "music";
        case FileKind::image: return "image";
        case FileKind::archive: return "archive";
        case FileKind::text: return "text";
        case FileKind::other: break;
    }

    return "other";
}

}
