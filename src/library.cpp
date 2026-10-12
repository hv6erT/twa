#include "twa/history.hpp"

#include <array>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"

#include "den.hpp"
#include "journal.hpp"
#include "probes.hpp"

// A library on the disk: a directory with `.twa`, whose library.json describes it, together with
// the exclusion files that keep media servers out of the trash.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Object;
using talcite::json::Value;

struct Marker {
    std::string_view name;
    std::string_view text;
};

// Plex and Emby 4.9 read patterns, where a star means everything at any depth; Jellyfin and Emby
// 4.8 exclude a directory with an empty .ignore file, Kodi with an empty .nomedia file.
constexpr std::array<Marker, 4> markers{{
    {".plexignore", "*\n"},
    {".embyignore", "*\n"},
    {".ignore", ""},
    {".nomedia", ""},
}};

constexpr int version = 1;

struct Claimed {
    Library library;
    bool forgotten = false;
};

// The library description written to library.json. The exceptions to `shelf.tidy` and to
// `shelf.trash_days` appear only when there are some; their absence means "as in the settings".
Value described(const Library& one, bool forgotten) {
    Object made{
        {"version", Value{version}},
        {"realm", Value{std::string{name_of(one.realm)}}},
        {"layout", Value{std::string{convention(one.layout).name}}},
        {"forgotten", Value{forgotten}},
        {"described", Value{one.described}},
        {"trusted", Value{one.trusted}},
    };

    if (one.tidy) made.push_back({"tidy", Value{std::string{name_of(*one.tidy)}}});

    if (one.trash_days) made.push_back({"trash_days", Value{static_cast<std::int64_t>(*one.trash_days)}});

    return Value{std::move(made)};
}

// Reads library.json, on the pool, directly. A file that cannot be read, or one with an unknown
// word, means there is no library rather than an exception: a directory with a damaged description
// behaves like an ordinary directory instead of stopping the panel.
std::optional<Claimed> claimed(const stdfs::path& root, const codecs::Json& codec) {
    std::error_code why;

    const stdfs::path where = den_of(root) / "library.json";

    if (!stdfs::is_regular_file(where, why)) return std::nullopt;

    try {
        const Value told = codec.decoded(slurped(where));

        const std::string* realmed = text_of(told, "realm");
        const std::string* shaped = text_of(told, "layout");

        if (realmed == nullptr || shaped == nullptr) return std::nullopt;

        const std::optional<Realm> which = realm(*realmed);
        const std::optional<Layout> how = layout(*shaped);

        if (!which || !how) return std::nullopt;

        // A description without `described` gets its NFO written, like every new library. Without
        // `tidy` and `trusted` the library behaves as in the settings and asks first; an unknown
        // `tidy` word counts as missing too, and so does a trash period that is not a count of days.
        const Value* described = talcite::json::member(told, "described");
        const std::string* tidied = text_of(told, "tidy");
        const std::optional<std::int64_t> days = number_of(told, "trash_days");

        Library made{root, *how, *which, described == nullptr || described->boolean() == nullptr || *described->boolean(),
                     tidied != nullptr ? tidy(*tidied) : std::nullopt, flag_of(told, "trusted")};

        if (days && *days >= 0 && *days <= max_trash_days) made.trash_days = static_cast<int>(*days);

        return Claimed{std::move(made), flag_of(told, "forgotten")};
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// Writes the library description to library.json in its twa directory.
talcite::Promise<void> declared(const Library& one, bool forgotten, const codecs::Json& codec) {
    return put(den_of(one.root) / "library.json", coded(codec, described(one, forgotten)));
}

// Writes the exclusion files of the media servers into the twa directory, one after another.
talcite::Promise<void> marked(const stdfs::path& root) {
    talcite::Promise<void> made = talcite::ready();

    for (const Marker& one : markers) {
        const stdfs::path where = den_of(root) / stdfs::path{one.name};

        talcite::Bytes what;

        for (const char letter : one.text) what.push_back(static_cast<std::byte>(letter));

        made = std::move(made).then([where, what] { return put(where, what); });
    }

    return made;
}

}

// A library is a directory with `.twa`. The search goes up from the given directory, and the
// deepest one wins. A forgotten library does not hide the one it lies in: the search goes on as if
// it were not there.
talcite::Promise<std::optional<Library>> found(stdfs::path where, codecs::Json codec) {
    return talcite::run(talcite::io(), [where = std::move(where), codec]() -> std::optional<Library> {
        stdfs::path at = where.lexically_normal();

        for (;;) {
            if (std::optional<Claimed> got = claimed(at, codec); got && !got->forgotten) {
                return std::optional<Library>{got->library};
            }

            const stdfs::path up = at.parent_path();

            if (up.empty() || up == at) break;

            at = up;
        }

        return std::optional<Library>{};
    });
}

// Creates or changes a library: `.twa`, its description and the exclusion files. Repeating it
// breaks nothing: the existing history stays, and the description gets what was given, also after
// the library was forgotten.
//
// On Windows `.twa` gets the hidden attribute, like `.git` in Git for Windows. The dot hides it
// only on POSIX; without the attribute the directory would be in plain view in the panel, in
// Explorer and in media servers.
talcite::Promise<void> founded(Library made, codecs::Json codec) {
    return declared(made, false, codec).then([root = made.root] { return marked(root); }).then([root = made.root] {
#ifdef _WIN32
        const stdfs::path den = den_of(root);

        return talcite::fs::attributes(den).then([den](talcite::fs::Attributes told) {
            told.hidden = true;

            return talcite::fs::attributes(den, told);
        });
#else
        (void)root;

        return talcite::ready();
#endif
    });
}

// Forgetting does not destroy the history: the description gets a flag, the lens goes dark, and
// founding the library again brings back everything that was there. A root without `.twa` has
// nothing to forget.
talcite::Promise<void> forgotten(stdfs::path root, codecs::Json codec) {
    return talcite::run(talcite::io(), [root, codec]() -> std::optional<Claimed> { return claimed(root, codec); })
        .then([codec](std::optional<Claimed> got) -> talcite::Promise<void> {
            if (!got) return talcite::ready();

            return declared(got->library, true, codec);
        });
}

// Moves the list from the settings. A library is a directory with `.twa`, and the list in the
// settings is a list of known roots. A root from the list that exists but has no library.json yet
// gets one now. A root that does not exist (an unplugged disk) waits for the next time; a root with
// a description, even a forgotten one, stays as it is; a root where the description cannot be
// written waits likewise. We ask about the description, not about `.twa` alone: founding puts the
// directory in place before the description, so a second visit at the same moment would see `.twa`,
// skip founding and look for a library whose description is still being written.
talcite::Promise<void> migrated(std::vector<Library> known, codecs::Json codec) {
    return talcite::run(talcite::io(), [known = std::move(known)]() -> std::vector<Library> {
               std::vector<Library> wanted;

               for (const Library& one : known) {
                   std::error_code why;

                   if (stdfs::is_directory(one.root, why) && !stdfs::exists(den_of(one.root) / "library.json", why))
                       wanted.push_back(one);
               }

               return wanted;
           })
        .then([codec](std::vector<Library> wanted) {
            talcite::Promise<void> made = talcite::ready();

            // A root where `.twa` cannot be created (a disc, a read-only share) stops neither the
            // rest nor the caller: the move runs in the background of a visit, and the visit must
            // not fail because of it.
            for (const Library& one : wanted)
                made = std::move(made).then([one, codec] { return founded(one, codec).recover([](const std::exception&) {}); });

            return made;
        });
}

}
