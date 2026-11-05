#include "twa/history.hpp"

#include <algorithm>
#include <array>
#include <chrono>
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

// A library on the disk: a directory whose `.twa` holds library.json, the description of the
// library, together with the exclusion files that keep media servers out of the trash. The
// description is the only truth about what a library is: nothing in the settings repeats it.
//
// `.twa` has other tenants besides the library: mailboxes keep their staging under `boxes/`, the
// sharing daemon downloads into `fetched/`, and files on their way into the library wait in
// `incoming/`. So whether a directory is a library is decided by library.json, not by `.twa`
// alone, and erasing a library takes only its own parts (`parts`).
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

// The name of the library's description in `.twa`.
constexpr std::string_view description = "library.json";

// The parts of `.twa` that belong to the library, and who writes them: the description and the
// markers here; the history, its locks, journals, inventory, kept versions, trash, sweep stamp and
// clock (history.cpp); the match memory (inquiry.cpp) with the ledger of approvals and the file
// prints (approvals.cpp); the memory of aired episodes (aired.cpp); the reports of plans
// (reviewdialog.cpp). A new file of the library goes on this list, or erasing leaves it behind.
constexpr std::array<std::string_view, 13> parts{{
    description,
    "history",
    "locks",
    "inventory.json",
    "kept",
    "trash",
    "swept",
    "clock",
    "matches.json",
    "approvals.json",
    "prints.json",
    "episodes.json",
    "reports",
}};

constexpr int version = 1;

struct Claimed {
    Library library;
    bool forgotten = false;
    std::optional<std::chrono::sys_seconds> created{};
};

// The library description written to library.json. The tidying mode, the trash period and how often
// the sources are checked again appear only when the library has them; a description written before
// they were copied in at founding lacks them, and then the program's settings stand in. The moment
// of founding is kept across changes and forgetting.
Value described(const Library& one, bool forgotten, std::chrono::sys_seconds created) {
    Object made{
        {"version", Value{version}},
        {"realm", Value{std::string{name_of(one.realm)}}},
        {"layout", Value{std::string{convention(one.layout).name}}},
        {"forgotten", Value{forgotten}},
        {"described", Value{one.described}},
        {"trusted", Value{one.trusted}},
        {"created", Value{static_cast<std::int64_t>(created.time_since_epoch().count())}},
    };

    if (one.tidy) made.push_back({"tidy", Value{std::string{name_of(*one.tidy)}}});

    if (one.trash_days) made.push_back({"trash_days", Value{static_cast<std::int64_t>(*one.trash_days)}});

    if (one.recheck_days) made.push_back({"recheck_days", Value{static_cast<std::int64_t>(*one.recheck_days)}});

    return Value{std::move(made)};
}

// Reads library.json, on the pool, directly. A file that cannot be read, or one with an unknown
// word, means there is no library rather than an exception: a directory with a damaged description
// behaves like an ordinary directory instead of stopping the panel.
std::optional<Claimed> claimed(const stdfs::path& root, const codecs::Json& codec) {
    std::error_code why;

    const stdfs::path where = description_of(root);

    if (!stdfs::is_regular_file(where, why)) return std::nullopt;

    try {
        const Value told = codec.decoded(slurped(where));

        const std::string* realmed = member_text(told, "realm");
        const std::string* shaped = member_text(told, "layout");

        if (realmed == nullptr || shaped == nullptr) return std::nullopt;

        const std::optional<Realm> which = realm(*realmed);
        const std::optional<Layout> how = layout(*shaped);

        if (!which || !how) return std::nullopt;

        // A description without `described` gets its NFO written, like every new library. Without
        // `tidy` and `trusted` the library behaves as in the settings and asks first; an unknown
        // `tidy` word counts as missing too, and so does a trash period or a period of checking the
        // sources again that is not a count of days.
        const Value* described = talcite::json::member(told, "described");
        const std::string* tidied = member_text(told, "tidy");
        const std::optional<std::int64_t> days = number_of(told, "trash_days");
        const std::optional<std::int64_t> recheck = number_of(told, "recheck_days");
        const std::optional<std::int64_t> born = number_of(told, "created");

        Library made{root, *how, *which, described == nullptr || described->boolean() == nullptr || *described->boolean(),
                     tidied != nullptr ? tidy(*tidied) : std::nullopt, flag_of(told, "trusted")};

        if (days && *days >= 0 && *days <= max_trash_days) made.trash_days = static_cast<int>(*days);

        if (recheck && *recheck >= 0 && *recheck <= max_recheck_days) made.recheck_days = static_cast<int>(*recheck);

        Claimed got{std::move(made), flag_of(told, "forgotten")};

        if (born) got.created = std::chrono::sys_seconds{std::chrono::seconds{*born}};

        return got;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// Writes the library description to library.json in its twa directory.
talcite::Promise<void> declared(const Library& one, bool forgotten, std::chrono::sys_seconds created,
                                const codecs::Json& codec) {
    return put(description_of(one.root), coded(codec, described(one, forgotten, created)));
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

// The present moment, to the second, as history entries keep it.
std::chrono::sys_seconds now() { return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()); }

// The regular files under a folder, at any depth, and their bytes. Links are neither followed nor
// counted, as when weighing an item, and what cannot be read is passed over: the count is for a
// person to see, not for a decision.
std::pair<std::size_t, std::uintmax_t> counted(const stdfs::path& folder) {
    std::pair<std::size_t, std::uintmax_t> made{0, 0};

    std::error_code why;

    for (stdfs::recursive_directory_iterator at{folder, stdfs::directory_options::skip_permission_denied, why}, end;
         !why && at != end; at.increment(why)) {
        std::error_code asked;

        if (at->is_symlink(asked) || !at->is_regular_file(asked)) continue;

        const std::uintmax_t size = at->file_size(asked);

        ++made.first;

        if (!asked) made.second += size;
    }

    return made;
}

// Whether the name is one of the exclusion files.
bool marker(const stdfs::path& name) {
    return std::any_of(markers.begin(), markers.end(), [&name](const Marker& one) { return name == stdfs::path{one.name}; });
}

}

// The library's description in the twa directory of `root`.
std::filesystem::path description_of(const std::filesystem::path& root) { return den_of(root) / description; }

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

// What `.twa` at exactly this root says, on the pool: no library, a library in use, a forgotten
// one, or a description that cannot be read; with the description and the moment of founding
// when there are some. Unlike `found`, it does not look upward: the windows of a library ask about
// the directory they stand for.
talcite::Promise<Den> surveyed(stdfs::path root, codecs::Json codec) {
    return talcite::run(talcite::io(), [root = std::move(root), codec]() -> Den {
        std::error_code why;

        if (!stdfs::is_regular_file(description_of(root), why)) return Den{};

        const std::optional<Claimed> got = claimed(root, codec);

        if (!got) return Den{.state = Den::State::unreadable};

        return Den{.state = got->forgotten ? Den::State::forgotten : Den::State::active,
                   .library = got->library,
                   .created = got->created};
    });
}

// How much the library keeps in `.twa`, on the pool: the entries of its history (by their files,
// a damaged one counts too), the files in its trash with their bytes, and the kept versions. The
// windows show it before a person changes the trash period or erases the library.
talcite::Promise<Hoard> hoarded(stdfs::path root) {
    return talcite::run(talcite::io(), [root = std::move(root)]() -> Hoard {
        Hoard made;

        std::error_code why;

        for (stdfs::directory_iterator at{den_of(root) / "history", why}, end; !why && at != end; at.increment(why)) {
            std::error_code asked;

            if (at->is_regular_file(asked) && at->path().extension() == ".json") ++made.entries;
        }

        const auto [trashed, bytes] = counted(den_of(root) / "trash");

        made.trashed = trashed;
        made.trash_bytes = bytes;
        made.kept = counted(den_of(root) / "kept").first;

        return made;
    });
}

// Creates or changes a library: `.twa`, the exclusion files and the description. Repeating it
// breaks nothing: the existing history stays, the moment of founding stays, and the description
// gets what was given, also after the library was forgotten.
//
// The description goes last, because it is what makes the directory a library: founding cut short
// on the way (a read-only medium, a share that went away) leaves no library behind, only the
// message of the failure.
//
// On Windows `.twa` gets the hidden attribute, like `.git` in Git for Windows. The dot hides it
// only on POSIX; without the attribute the directory would be in plain view in the panel, in
// Explorer and in media servers.
talcite::Promise<void> founded(Library made, codecs::Json codec) {
    const stdfs::path root = made.root;

    return talcite::run(talcite::io(), [root, codec]() -> std::optional<std::chrono::sys_seconds> {
               const std::optional<Claimed> was = claimed(root, codec);

               return was ? was->created : std::nullopt;
           })
        .then([root](std::optional<std::chrono::sys_seconds> created) {
            return marked(root).then([created] { return created; });
        })
        .then([root](std::optional<std::chrono::sys_seconds> created) {
#ifdef _WIN32
            const stdfs::path den = den_of(root);

            return talcite::fs::attributes(den).then([den](talcite::fs::Attributes told) {
                told.hidden = true;

                return talcite::fs::attributes(den, told);
            }).then([created] { return created; });
#else
            (void)root;

            return talcite::ready(std::optional<std::chrono::sys_seconds>{created});
#endif
        })
        .then([made = std::move(made), codec](std::optional<std::chrono::sys_seconds> created) {
            return declared(made, false, created.value_or(now()), codec);
        });
}

// Forgetting does not destroy the history: the description gets a flag, the lens goes dark, and
// founding the library again brings back everything that was there. A root without `.twa` has
// nothing to forget.
talcite::Promise<void> forgotten(stdfs::path root, codecs::Json codec) {
    return talcite::run(talcite::io(), [root, codec]() -> std::optional<Claimed> { return claimed(root, codec); })
        .then([codec](std::optional<Claimed> got) -> talcite::Promise<void> {
            if (!got) return talcite::ready();

            return declared(got->library, true, got->created.value_or(now()), codec);
        });
}

// Erases the library from its directory, on the pool: every part of `.twa` that belongs to it
// (`parts`), the trash with the files in it included. The other tenants stay, and so do the
// exclusion files while any of them is there, since they keep media servers away from the files of
// mailboxes too; a `.twa` left with nothing but them goes altogether. The media files, the NFO
// files and the posters around `.twa` are not touched: they are the library's content, and media
// servers read them.
//
// A part that cannot be erased stops nothing else, but the first such part is reported once the
// rest has gone, so the person knows the library was not erased whole.
talcite::Promise<void> erased(stdfs::path root) {
    return talcite::run(talcite::io(), [root = std::move(root)] {
        const stdfs::path den = den_of(root);

        std::error_code why;

        if (!stdfs::is_directory(den, why)) return;

        std::optional<stdfs::filesystem_error> failed;

        for (const std::string_view part : parts) {
            const stdfs::path one = den / stdfs::path{part};

            std::error_code bad;

            stdfs::remove_all(one, bad);

            if (bad && !failed) failed.emplace("cannot erase", one, bad);
        }

        bool alone = true;

        for (stdfs::directory_iterator at{den, why}, end; !why && at != end; at.increment(why))
            if (!marker(at->path().filename())) alone = false;

        if (alone && !why && !failed) {
            std::error_code bad;

            stdfs::remove_all(den, bad);

            if (bad) failed.emplace("cannot erase", den, bad);
        }

        if (failed) throw *failed;
    });
}

}
