#include "pictures.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/convention.hpp"

#include "guarded.hpp"
#include "text.hpp"

// A poster before it enters the library: what came from the network must be a JPEG or a PNG by
// its first bytes, fit within the size limit and decode, by the same path and with the same pixel
// limit as the F3 viewer. The check trusts neither the HTTP headers nor the extension in the
// address: the file's extension comes from what the bytes are. Nothing downloaded is run or opened
// with another program.
namespace twa::shelf {

namespace {

constexpr std::array<std::string_view, 3> endings{".jpg", ".jpeg", ".png"};

constexpr std::array<unsigned char, 3> jpeg{0xFF, 0xD8, 0xFF};
constexpr std::array<unsigned char, 8> png{0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};

// Whether the bytes start with the given prefix. The comparison stops at the shorter of the two,
// so too few bytes simply means "not this one".
template <std::size_t Many>
bool starts(const talcite::Bytes& got, const std::array<unsigned char, Many>& with) {
    return std::mismatch(with.begin(), with.end(), got.begin(), got.end(), [](unsigned char one, std::byte other) {
               return one == static_cast<unsigned char>(other);
           }).first == with.end();
}

}

namespace {

// Asks the sources in turn from `at` on, moving to the next when one refuses, and resolves with
// the first poster that arrives; after the last source it rejects with "no poster".
talcite::Promise<talcite::Bytes> asked_for(std::vector<talcite::Seam<Source>> these, std::size_t at, Candidate one) {
    if (at >= these.size())
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(std::runtime_error{"No source has a poster for the candidate."}));

    const talcite::Seam<Source> each = these[at];
    const auto got = std::make_shared<std::optional<talcite::Bytes>>();

    return guarded<talcite::Bytes>([&each, &one] { return each.provider().poster(one); })
        .then([got](talcite::Bytes made) { *got = std::move(made); })
        .recover([](const std::exception&) {})
        .then([got, these = std::move(these), at, one]() -> talcite::Promise<talcite::Bytes> {
            if (*got) return talcite::ready(talcite::Bytes(std::move(**got)));

            return asked_for(these, at + 1, one);
        });
}

}

// The file extension from the first bytes: ".jpg" or ".png", empty when it is neither a JPEG nor a
// PNG.
std::string ending_of(const talcite::Bytes& got) {
    if (starts(got, jpeg)) return ".jpg";

    if (starts(got, png)) return ".png";

    return {};
}

// Checks a poster: a JPEG or a PNG no larger than `poster_most` (16 MiB), whose first frame decodes
// within talcite's pixel limit (`ceiling`). The HTTP client has its own size limit; this one
// guards the same thing no matter where the bytes came from. Returns the extension; a bad file
// throws std::runtime_error.
std::string proven(const talcite::Bytes& got, const talcite::Seam<talcite::ImageProvider>& images) {
    if (got.size() > poster_most) throw std::runtime_error{"The poster is too large."};

    const std::string ending = ending_of(got);

    if (ending.empty()) throw std::runtime_error{"The poster is neither JPEG nor PNG."};

    // Without a decoder `decoded` throws: a poster that nothing can check does not pass.
    bool held = false;

    try {
        held = images.decoded(got, 1).held();
    } catch (const std::exception&) {
        held = false;
    }

    if (!held) throw std::runtime_error{"The poster does not decode."};

    return ending;
}

// The candidate's poster, from whoever has it. Only the source that gave a poster address can
// download it: the leading source, or the one the poster came from when candidates were merged
// (`pictured`), also one the person's list leaves out when the candidate came from a link
// (`source_named`). Without an address we ask, in turn, the sources that have a picture for the
// card by its identifiers (`pictures`), and take the first one that arrives.
talcite::Promise<talcite::Bytes> posted(const Search& search, const Candidate& one) {
    const std::string owner = one.pictured.empty() ? one.source : one.pictured;

    if (!one.poster.empty())
        if (const talcite::Seam<Source>* each = source_named(search, owner, one.pointed))
            return guarded<talcite::Bytes>([each, &one] { return each->provider().poster(one); });

    std::vector<talcite::Seam<Source>> picturing;

    for (const talcite::Seam<Source>& each : search.sources)
        if (each.provider().pictures(one.card)) picturing.push_back(each);

    return asked_for(std::move(picturing), 0, one);
}

// Whether `posted` has anyone to ask: the source that gave the candidate's poster address (the
// leading one, or `pictured`, `source_named`), or one of the person's list that has a picture for
// its card. An address whose source the program does not have is nobody to ask. Cover Art Archive
// gives the cover of a MusicBrainz album even though MusicBrainz itself gives no address.
bool picturable(const Search& search, const Candidate& one) {
    const std::string& owner = one.pictured.empty() ? one.source : one.pictured;

    if (!one.poster.empty() && source_named(search, owner, one.pointed) != nullptr) return true;

    return std::any_of(search.sources.begin(), search.sources.end(),
                       [&one](const talcite::Seam<Source>& each) { return each.provider().pictures(one.card); });
}

// The stem of an item's picture file in its directory: "poster" for a film or series, "folder" for
// an album. Plex, Jellyfin, Emby and Kodi read these names.
std::string_view pictured_as(Kind kind) { return kind == Kind::album ? "folder" : "poster"; }

// Whether a file name is an item's picture in its folder, as tidying up and the servers read it:
// for an album "cover" or "folder"; for a series only "poster", since a name ending in "-poster"
// in its folder is a season's ("season01-poster"); for anything else "poster" or a name ending in
// "-poster"; each as an image.
bool poster_named(const std::filesystem::path& name, Kind kind) {
    if (media(name) != Media::image) return false;

    const std::string stem = lowered(talcite::fs::to_string(name.stem()));

    if (kind == Kind::album) return stem == "cover" || stem == "folder";

    if (kind == Kind::series) return stem == "poster";

    return stem == "poster" || stem.ends_with("-poster");
}

// The first existing picture in the directory with the given stem and a .jpg, .jpeg or .png
// extension, or an empty path; the disk is read directly, so this runs on the pool.
std::filesystem::path pictured_at(const std::filesystem::path& folder, std::string_view stem) {
    std::error_code why;

    for (const std::string_view ending : endings) {
        const std::filesystem::path one = folder / talcite::fs::from_string(std::string{stem} + std::string{ending});

        if (std::filesystem::is_regular_file(one, why)) return one;
    }

    return {};
}

// The same for a picture given as its path without the extension.
std::filesystem::path pictured_at(const std::filesystem::path& stem) {
    return pictured_at(stem.parent_path(), talcite::fs::to_string(stem.filename()));
}

// The poster a film has, or an empty path: in its folder (`item`) any picture the servers and
// tidying up read as one (`poster_named`), beside a loose video the one at its place (`stem`, from
// `poster_of`). The disk is read directly, so this runs on the pool.
std::filesystem::path poster_standing(const std::filesystem::path& item, const std::filesystem::path& stem, bool folder) {
    if (!folder) return pictured_at(stem);

    std::error_code why;

    for (const std::filesystem::directory_entry& each : std::filesystem::directory_iterator{item, why})
        if (each.is_regular_file(why) && poster_named(each.path().filename(), Kind::movie)) return each.path();

    return {};
}

// Where a film's poster lies, as a path without its extension: "poster" in the film's folder
// (`item`), and beside a loose video its stem with the layout's suffix ("Heat (1995)-poster"). The
// scan finds posters here and tidying up puts them here.
std::filesystem::path poster_of(const Library& on, const std::filesystem::path& item, const std::filesystem::path& video, bool folder) {
    if (folder) return item / "poster";

    return video.parent_path() / talcite::fs::from_string(talcite::fs::to_string(video.stem()) + std::string{convention(on.layout).poster});
}

// Where a season's poster lies, as a path without its extension, as the layout's server reads it
// (`how`): "poster" in the season's folder (`season`) when the layout keeps a season's things
// there; otherwise in the series folder (`series`) under the season's number, "Season01" for Plex
// and "season01-poster" for Kodi, and season zero, the specials, as "season-specials-poster". The
// scan finds season posters here and tidying up puts them here.
std::filesystem::path season_poster_of(Seasoned how, const std::filesystem::path& series, const std::filesystem::path& season, int number) {
    if (how == Seasoned::inside) return season / "poster";

    if (number == 0) return series / "season-specials-poster";

    if (how == Seasoned::stamped) return series / talcite::fs::from_string("Season" + padded(number));

    return series / talcite::fs::from_string("season" + padded(number) + "-poster");
}

}
