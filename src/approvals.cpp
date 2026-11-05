#include "approvals.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <exception>
#include <fstream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

#include "talcite/digest.hpp"
#include "talcite/fs.hpp"
#include "twa/listings.hpp"

#include "clocks.hpp"
#include "den.hpp"
#include "lanes.hpp"
#include "drafts.hpp"
#include "journal.hpp"
#include "probes.hpp"
#include "text.hpp"

// What the person approved, and the marks by which twa knows a file again.
//
// An item is approved when the person said what it is (or that it stays as it lies): that decision
// is an `Approved` step in the library history, so undoing an entry takes its approvals back with
// its moves, exactly. The ledger is the history folded: every approval in force, by the print of the
// item's principal file. Reading the whole history at every plan would grow with the library's age,
// so the fold of the finished entries is kept in .twa/approvals.json together with the number of the
// last entry folded in; a plan reads that and folds only the entries after it. The file is a cache:
// lost or broken, it is folded anew from the history.
//
// A print is the file's size and the SHA-256 of its first and last 64 KiB: a moved or renamed file
// keeps it, a changed one loses it, and another file under the same name never has it. Reading
// 128 KiB of every film at every plan would be slow on a network share, so the prints are kept in
// .twa/prints.json under the file's path with its size and change time; a file that changes neither
// is not read again.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

using JsonMember = talcite::json::Member;
using JsonObject = talcite::json::Object;
using JsonValue = talcite::json::Value;

constexpr std::int64_t version = 1;

// How much of each end of a file the print reads.
constexpr std::uintmax_t edge = 64 * 1024;

// How deep a folder is searched for the item's principal file: a series holds its episodes in
// season folders, a film on discs in disc folders.
constexpr int depth = 3;

// The ledger's cache and the prints' cache in .twa.
constexpr std::string_view ledger_file = "approvals.json";
constexpr std::string_view prints_file = "prints.json";

// The words for the ways of an approval in the files.
constexpr std::array<std::pair<Approval::Way, std::string_view>, 3> ways{{
    {Approval::Way::follows, "follows"},
    {Approval::Way::stays, "stays"},
    {Approval::Way::revoked, "revoked"},
}};

// A point in time as seconds since the epoch.
std::int64_t seconds(stdfs::file_time_type when) { return clocked(when).time_since_epoch().count(); }

#ifdef _WIN32
// The bytes of a file from `at`, at most `much`. The file is opened sharing reading, writing and
// deletion, as `slurped` does, so that a media server writing beside it or a safe rename over it is
// never refused because twa reads.
talcite::Bytes glimpsed(const stdfs::path& where, std::uintmax_t at, std::uintmax_t much) {
    const HANDLE one = CreateFileW(where.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (one == INVALID_HANDLE_VALUE) throw std::runtime_error{"Cannot read the file: " + talcite::fs::to_string(where) + "."};

    const std::unique_ptr<void, decltype(&CloseHandle)> closed{one, &CloseHandle};

    LARGE_INTEGER offset{};
    offset.QuadPart = static_cast<LONGLONG>(at);

    if (SetFilePointerEx(one, offset, nullptr, FILE_BEGIN) == 0)
        throw std::runtime_error{"Cannot read the file: " + talcite::fs::to_string(where) + "."};

    talcite::Bytes made(static_cast<std::size_t>(much));
    std::size_t filled = 0;

    while (filled < made.size()) {
        DWORD got = 0;

        const auto wanted = static_cast<DWORD>(std::min<std::size_t>(made.size() - filled, 1U << 20U));

        if (ReadFile(one, made.data() + filled, wanted, &got, nullptr) == 0)
            throw std::runtime_error{"Cannot read the file: " + talcite::fs::to_string(where) + "."};

        if (got == 0) break;

        filled += got;
    }

    made.resize(filled);

    return made;
}
#else
// The bytes of a file from `at`, at most `much`.
talcite::Bytes glimpsed(const stdfs::path& where, std::uintmax_t at, std::uintmax_t much) {
    std::ifstream input{where, std::ios::binary};

    if (!input) throw std::runtime_error{"Cannot read the file: " + talcite::fs::to_string(where) + "."};

    input.seekg(static_cast<std::streamoff>(at));

    talcite::Bytes made(static_cast<std::size_t>(much));

    input.read(reinterpret_cast<char*>(made.data()), static_cast<std::streamsize>(made.size()));

    made.resize(static_cast<std::size_t>(input.gcount()));

    return made;
}
#endif

// The first of the entries in byte order of their names, or nothing for none. The order the system
// lists a folder in may change; the bytes of the names do not.
std::optional<stdfs::directory_entry> first_of(std::vector<stdfs::directory_entry> all) {
    if (all.empty()) return std::nullopt;

    return *std::min_element(all.begin(), all.end(), [](const stdfs::directory_entry& left, const stdfs::directory_entry& right) {
        return talcite::fs::stored(left.path().filename()) < talcite::fs::stored(right.path().filename());
    });
}

// The principal file inside a folder, searched `left` levels deep: its first film, the film of its
// first disc, its disc image, its first track, and only then the first such file of its first
// folder that has one. Hidden files and bonus material never count. The file comes as the entry of
// its folder's listing, which on Windows already knows its size and date; the folders come through
// the listings of a visit (`listings`) when there are any.
std::optional<stdfs::directory_entry> principal_in(const stdfs::path& folder, int left, Listings* listings) {
    std::error_code why;

    std::vector<stdfs::directory_entry> films;
    std::vector<stdfs::directory_entry> images;
    std::vector<stdfs::directory_entry> tracks;
    std::vector<stdfs::path> folders;

    // The listing is held here: a range over the result of a call would end with the call.
    const std::shared_ptr<const Listing> entries = entries_of(folder, listings);

    for (const stdfs::directory_entry& one : *entries) {
        if (unseen(one.path())) continue;

        std::error_code each;

        const bool inner = one.is_directory(each);
        const std::string name = talcite::fs::to_string(one.path().filename());

        if (disc_image(name, inner)) images.push_back(one);
        else if (inner && !bonus_folder(name)) folders.push_back(one.path());
        else if (!inner && one.is_regular_file(each) && media(one.path()) == Media::video && !extra(one.path())) films.push_back(one);
        else if (!inner && one.is_regular_file(each) && media(one.path()) == Media::audio) tracks.push_back(one);
    }

    if (std::optional<stdfs::directory_entry> made = first_of(films)) return made;

    if (const std::vector<Disc> found = discs(folder); !found.empty()) return stdfs::directory_entry{found.front().video, why};

    if (std::optional<stdfs::directory_entry> made = first_of(images)) return made;

    if (std::optional<stdfs::directory_entry> made = first_of(tracks)) return made;

    if (left <= 0) return std::nullopt;

    std::sort(folders.begin(), folders.end(), [](const stdfs::path& one, const stdfs::path& two) {
        return talcite::fs::stored(one.filename()) < talcite::fs::stored(two.filename());
    });

    for (const stdfs::path& one : folders)
        if (std::optional<stdfs::directory_entry> made = principal_in(one, left - 1, listings)) return made;

    return std::nullopt;
}

// The print of a folder that stands for a film as a whole (a disc image as VIDEO_TS or BDMV): the
// SHA-256 of the names and sizes of what lies in it, in byte order of the names. The sizes are
// asked of the files, not of the listing, for the reason given at `stamped`.
std::optional<std::string> folder_print(const stdfs::path& where) {
    std::error_code why;

    std::vector<std::pair<std::string, std::uintmax_t>> listed;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{where, why}) {
        std::error_code each;

        const std::uintmax_t size = one.is_regular_file(each) ? stdfs::file_size(one.path(), each) : 0;

        listed.emplace_back(talcite::fs::stored(one.path().filename()), each ? 0 : size);
    }

    if (why) return std::nullopt;

    std::sort(listed.begin(), listed.end());

    std::string text;

    for (const auto& [name, size] : listed) text += name + '\n' + std::to_string(size) + '\n';

    return "folder-" + hexed(talcite::summed(talcite::Sum::sha256, talcite::bytes(text)));
}

// The word of an approval's way, and the way of a word.
std::string_view way_word(Approval::Way one) {
    for (const auto& [value, name] : ways)
        if (value == one) return name;

    return {};
}

// The way an approval's word names; nothing for an unknown word.
std::optional<Approval::Way> way_of(std::string_view said) {
    for (const auto& [value, name] : ways)
        if (name == said) return value;

    return std::nullopt;
}

// The ledger's cache as it lies in .twa/approvals.json, or nothing when there is none to read.
std::optional<Ledger> cached(const stdfs::path& root, const codecs::Json& codec) {
    const std::optional<JsonValue> all = document(den_of(root) / stdfs::path{ledger_file}, codec, version);

    if (!all) return std::nullopt;

    const std::optional<std::int64_t> through = number_of(*all, "through");
    const JsonValue* approvals = talcite::json::member(*all, "approvals");

    if (!through || *through < 0 || approvals == nullptr || approvals->object() == nullptr) return std::nullopt;

    Ledger made;
    made.through = static_cast<std::uint64_t>(*through);

    for (const JsonMember& one : *approvals->object())
        if (std::optional<Approval> read = approval_from(one.value)) made.approvals.emplace(one.name, std::move(*read));

    return made;
}

// The choices the person made in the plan window before approvals existed, kept in the match memory
// (.twa/matches.json) as "source:id" under the item's path, with the size and change time of its
// principal file. A choice whose file is still the same, and whose candidate the memory still holds,
// becomes an approval of that candidate. "None of them" names no identity to approve, so it waits
// for the person again.
void migrated(Ledger& into, const stdfs::path& root, const codecs::Json& codec, Prints& prints) {
    std::error_code why;

    const stdfs::path where = den_of(root) / "matches.json";

    if (!stdfs::is_regular_file(where, why)) return;

    JsonValue all;

    try {
        all = codec.decoded(slurped(where));
    } catch (const std::exception&) {
        return;
    }

    if (number_of(all, "version") != 1) return;

    const JsonValue* entries = talcite::json::member(all, "entries");

    if (entries == nullptr || entries->object() == nullptr) return;

    for (const JsonMember& one : *entries->object()) {
        const std::string* chosen = member_text(one.value, "chosen");
        const std::optional<std::int64_t> size = number_of(one.value, "size");
        const std::optional<std::int64_t> changed = number_of(one.value, "written");
        const JsonValue* listed = talcite::json::member(one.value, "candidates");

        if (chosen == nullptr || chosen->empty() || !size || !changed || listed == nullptr || listed->array() == nullptr) continue;

        const stdfs::path from = unspelled(one.name);
        const std::optional<stdfs::path> file = principal(root, from);

        if (!file) continue;

        std::error_code each;

        const std::uintmax_t now = stdfs::is_regular_file(*file, each) ? stdfs::file_size(*file, each) : 0;
        const stdfs::file_time_type touched = stdfs::last_write_time(*file, each);

        if (each || static_cast<std::int64_t>(now) != *size || seconds(touched) != *changed) continue;

        for (const JsonValue& candidate : *listed->array()) {
            const std::string* source = member_text(candidate, "source");
            const std::string* id = member_text(candidate, "id");
            const std::string* title = member_text(candidate, "title");
            const std::string* kind = member_text(candidate, "kind");

            if (source == nullptr || id == nullptr || title == nullptr || kind == nullptr || *source + ":" + *id != *chosen) continue;

            const std::optional<Kind> known = kind_named(*kind);

            if (!known) break;

            Approval made;
            made.source = *source;
            made.id = *id;
            made.card.identity.kind = *known;
            made.card.identity.title = *title;

            if (const std::optional<std::int64_t> year = number_of(candidate, "year")) made.card.identity.years.from = static_cast<int>(*year);

            if (const std::string* original = member_text(candidate, "original"); original != nullptr && !original->empty())
                made.card.description.set(Trait::original, *original);

            if (const std::optional<std::string> print = prints.of(root, from)) into.approvals.insert_or_assign(*print, std::move(made));

            break;
        }
    }
}

// The fold of the history over the cached ledger, when there is a cache, or else over what `seed`
// gives (the choices of the match memory, or nothing): the entries after the cache, in order. Only
// the finished entries at the head of what is read go into the cache again: an open one may still
// be adding approvals, and so may anything after it.
template <typename Seed> Ledgered folded_from(const stdfs::path& root, const codecs::Json& codec, Seed seed) {
    Ledgered made;

    std::optional<Ledger> base = cached(root, codec);
    const bool fresh = !base;

    if (!base) {
        base.emplace();
        seed(*base);
    }

    const std::uint64_t was = base->through;
    bool open = false;

    for (const Entry& one : entries_after(root, codec, base->through)) {
        if (!open && one.finished) {
            folded(*base, one);
            base->through = one.number;

            continue;
        }

        if (!open) made.whole = *base;

        open = true;

        folded(made.whole, one);
    }

    if (!open) made.whole = *base;

    if (fresh || base->through != was) made.settled = std::move(*base);

    return made;
}

// The size and change time of a principal file, as a print is kept under them.
struct Stamp {
    std::int64_t size = 0;
    stdfs::file_time_type touched;
};

// The size and change time of an item's principal file (a disc image folder has no size), asked of
// the file itself, whichever way the entry came. An entry from a listing holds them too, but on
// Windows those are the copy in the parent folder's index, which NTFS brings up to date lazily, so
// a file just written or moved could show one time in the listing and another to its own question,
// and a print kept the one way would not be found the other. The file is asked through an entry of
// its own: one question where the standard library keeps what it was told (MSVC and libc++), where
// the free functions would ask once each.
std::optional<Stamp> stamped(const stdfs::directory_entry& entry) {
    std::error_code why;

    const stdfs::directory_entry own{entry.path(), why};

    if (why) return std::nullopt;

    const bool file = own.is_regular_file(why);
    const std::int64_t size = file ? static_cast<std::int64_t>(own.file_size(why)) : 0;

    if (why) return std::nullopt;

    const stdfs::file_time_type touched = own.last_write_time(why);

    if (why) return std::nullopt;

    return Stamp{size, touched};
}

}

// The file that stands for an item at `from` under `root`, as its entry: the file itself, or in a
// folder its principal file (`principal_in`); nothing when the folder holds none or the path is
// gone. The folder itself never stands for the item, since its change time moves with every poster
// or NFO written into it. The kind of the path is asked once, and a folder comes through the
// listings of a visit (`listings`) when there are any.
std::optional<stdfs::directory_entry> principal_entry(const stdfs::path& root, const stdfs::path& from, Listings* listings) {
    const stdfs::path at = root / from;

    std::error_code why;

    const stdfs::directory_entry entry{at, why};

    if (why) return std::nullopt;

    if (entry.is_regular_file(why)) return entry;

    if (!entry.is_directory(why)) return std::nullopt;

    if (disc_image(talcite::fs::to_string(at.filename()), true)) return entry;

    return principal_in(at, depth, listings);
}

// The same as a path.
std::optional<stdfs::path> principal(const stdfs::path& root, const stdfs::path& from) {
    std::optional<stdfs::directory_entry> found = principal_entry(root, from, nullptr);

    if (!found) return std::nullopt;

    return found->path();
}

// The print of a file: its size and the SHA-256 of its first and last 64 KiB (of the whole file,
// when it is no longer than both); of a folder that is a disc image, the print of its listing.
// Nothing when the file cannot be read or the system has no digests.
std::optional<std::string> printed(const stdfs::path& where) {
    if (!talcite::summing()) return std::nullopt;

    std::error_code why;

    if (stdfs::is_directory(where, why)) return folder_print(where);

    const std::uintmax_t size = stdfs::file_size(where, why);

    if (why) return std::nullopt;

    try {
        talcite::Digest made{talcite::Sum::sha256};

        if (size <= 2 * edge) {
            made.feed(glimpsed(where, 0, size));
        } else {
            made.feed(glimpsed(where, 0, edge));
            made.feed(glimpsed(where, size - edge, edge));
        }

        return std::to_string(size) + "-" + hexed(made.done());
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// The prints as .twa/prints.json keeps them; none when the file is missing, broken or of another
// version, since they are only a shortcut.
Prints Prints::recalled(const stdfs::path& root, const codecs::Json& codec) {
    Prints made;

    const std::optional<JsonValue> all = document(den_of(root) / stdfs::path{prints_file}, codec, version);
    const JsonValue* marks = all ? talcite::json::member(*all, "prints") : nullptr;

    if (marks == nullptr || marks->object() == nullptr) return made;

    for (const JsonMember& one : *marks->object()) {
        const std::optional<std::int64_t> size = number_of(one.value, "size");
        const std::optional<std::int64_t> written = number_of(one.value, "written");
        const std::string* print = member_text(one.value, "print");

        if (size && written && print != nullptr && !print->empty()) made.marks_.emplace(one.name, Mark{*size, *written, *print});
    }

    return made;
}

// What the prints say of the item at `from`: the key of its principal file, its size and change
// time, and its print, the one kept in `marks` while the file has the same size and time, or else
// read now when `reading` (`fresh`). Nothing when the item has no principal file or it cannot be
// asked; a key without a print when the print is not kept and not read, or cannot be read. Reads
// the disk and nothing else, so lanes can ask it at once (`all_of`).
std::optional<Prints::Looked> Prints::looked(const stdfs::path& root, const stdfs::path& from, Listings* listings,
                                             const std::map<std::string, Mark>& marks, bool reading) {
    const std::optional<stdfs::directory_entry> entry = principal_entry(root, from, listings);

    if (!entry) return std::nullopt;

    const std::optional<Stamp> stamp = stamped(*entry);

    if (!stamp) return std::nullopt;

    const auto [size, touched] = *stamp;

    Looked made{spelled(entry->path().lexically_relative(root)), Mark{size, seconds(touched), {}}, false};

    if (const auto found = marks.find(made.key); found != marks.end() && found->second.size == size && found->second.written == made.mark.written) {
        made.mark.print = found->second.print;

        return made;
    }

    if (!reading) return made;

    if (const std::optional<std::string> print = printed(entry->path())) {
        made.mark.print = *print;
        made.fresh = true;
    }

    return made;
}

// The print of the item at `from`: the one kept for its principal file while the file has the same
// size and change time, or else read now and kept. Nothing when the item has no principal file or it
// cannot be read. Reads the disk, so it runs on the pool; its folders come through the listings of
// the plan's visit (`listings`) when there are any, as for `known`.
std::optional<std::string> Prints::of(const stdfs::path& root, const stdfs::path& from, Listings* listings) {
    const std::optional<Looked> found = looked(root, from, listings, marks_, true);

    if (!found) return std::nullopt;

    seen_.insert(found->key);

    if (found->mark.print.empty()) return std::nullopt;

    if (found->fresh) {
        marks_.insert_or_assign(found->key, found->mark);
        changed_ = true;
    }

    return found->mark.print;
}

// The print of the item at `from` as far as it is kept, without reading the file: nothing for a
// file not kept yet or changed since. For a look that must not write anything, as the lens; its
// folders come through the listings of the lens's visit (`listings`) when there are any.
std::optional<std::string> Prints::known(const stdfs::path& root, const stdfs::path& from, Listings* listings) const {
    const std::optional<Looked> found = looked(root, from, listings, marks_, false);

    if (!found || found->mark.print.empty()) return std::nullopt;

    return found->mark.print;
}

// The prints of many items at once, in lanes (`spread`), as `of` gives them when `reading` and as
// `known` does otherwise, in the order of `froms`; what is read here is kept afterwards, in one
// place. The lanes ask the disk with a copy of the kept prints, so that none of them depends on
// this object, which a cancelled caller leaves behind.
std::vector<std::optional<std::string>> Prints::all_of(const stdfs::path& root, const std::vector<stdfs::path>& froms, bool reading,
                                                       const std::shared_ptr<Listings>& listings) {
    const auto asked = std::make_shared<const std::vector<stdfs::path>>(froms);
    const auto marks = std::make_shared<const std::map<std::string, Mark>>(marks_);

    const std::vector<std::optional<Looked>> found =
        spread<std::optional<Looked>>(asked->size(), [root, asked, marks, listings, reading](std::size_t at) {
            return looked(root, (*asked)[at], listings.get(), *marks, reading);
        });

    std::vector<std::optional<std::string>> made;

    made.reserve(found.size());

    for (const std::optional<Looked>& one : found) {
        if (!one) {
            made.emplace_back();

            continue;
        }

        if (reading) seen_.insert(one->key);

        if (one->fresh) {
            marks_.insert_or_assign(one->key, one->mark);
            changed_ = true;
        }

        made.push_back(one->mark.print.empty() ? std::nullopt : std::optional<std::string>{one->mark.print});
    }

    return made;
}

// Writes the prints to .twa/prints.json: those of the files asked about since they were read
// (`of`), so that files nobody asked about any more drop out, as a tidy-up asks about every item;
// or all of them, for a look at a few items that must not forget the rest (`reprinted`).
talcite::Promise<void> Prints::kept(const stdfs::path& root, const codecs::Json& codec, Keeping which) const {
    JsonObject marks;

    for (const auto& [key, one] : marks_) {
        if (which == Keeping::asked && !seen_.contains(key)) continue;

        marks.push_back(JsonMember{key, JsonValue{JsonObject{{"size", JsonValue{one.size}}, {"written", JsonValue{one.written}}, {"print", JsonValue{one.print}}}}});
    }

    return written_document(den_of(root) / stdfs::path{prints_file}, JsonValue{JsonObject{{"version", JsonValue{version}}, {"prints", JsonValue{std::move(marks)}}}},
                            codec);
}

// Keeps the prints of the items now at `places` under `root`, read from their principal files,
// beside every print kept before. After an execution the approved items stand where the kept prints
// do not know them yet, and the lens, which reads no file (`Prints::known`), would find no approval
// for them until the next tidy-up. Reads the disk on the pool.
talcite::Promise<void> reprinted(stdfs::path root, std::vector<stdfs::path> places, codecs::Json codec) {
    const Prints prints = co_await talcite::run(talcite::io(), [root, places = std::move(places), codec] {
        Prints made = Prints::recalled(root, codec);

        for (const stdfs::path& one : places) (void)made.of(root, one);

        return made;
    });

    if (prints.changed()) co_await prints.kept(root, codec, Prints::Keeping::all);
}

// An approval as JSON: its way and, when it follows something, the source and id of what it follows
// with the kind, title, artist, years, original title and database ids. That is what the item's
// place and name are made of; the rest of a description lives in the NFO. What the person pointed
// at with a link says so ("pointed"), since its source may answer for it off the list.
JsonValue approval_value(const Approval& one) {
    JsonObject made{{"way", JsonValue{std::string{way_word(one.way)}}}};

    if (one.way != Approval::Way::follows) return JsonValue{std::move(made)};

    const Identity& identity = one.card.identity;

    made.push_back(JsonMember{"source", JsonValue{one.source}});
    made.push_back(JsonMember{"id", JsonValue{one.id}});
    made.push_back(JsonMember{"kind", JsonValue{std::string{nature(identity.kind).name}}});
    made.push_back(JsonMember{"title", JsonValue{identity.title}});

    if (!identity.by.empty()) made.push_back(JsonMember{"by", JsonValue{identity.by}});

    if (identity.years.from) made.push_back(JsonMember{"from", JsonValue{static_cast<std::int64_t>(*identity.years.from)}});

    if (identity.years.to) made.push_back(JsonMember{"to", JsonValue{static_cast<std::int64_t>(*identity.years.to)}});

    if (const std::string* original = one.card.description.get<std::string>(Trait::original); original != nullptr && !original->empty())
        made.push_back(JsonMember{"original", JsonValue{*original}});

    if (const auto* ids = one.card.description.get<std::map<std::string, std::string>>(Trait::ids); ids != nullptr && !ids->empty()) {
        JsonObject listed;

        for (const auto& [key, value] : *ids) listed.push_back(JsonMember{key, JsonValue{value}});

        made.push_back(JsonMember{"ids", JsonValue{std::move(listed)}});
    }

    if (one.pointed) made.push_back(JsonMember{"pointed", JsonValue{true}});

    return JsonValue{std::move(made)};
}

// An approval read back from its JSON form; nothing when its way is unknown, or when it follows
// something and lacks the source, id, title or a known kind.
std::optional<Approval> approval_from(const JsonValue& one) {
    const std::string* way = member_text(one, "way");

    if (way == nullptr) return std::nullopt;

    const std::optional<Approval::Way> told = way_of(*way);

    if (!told) return std::nullopt;

    Approval made;
    made.way = *told;

    if (made.way != Approval::Way::follows) return made;

    const std::string* source = member_text(one, "source");
    const std::string* id = member_text(one, "id");
    const std::string* title = member_text(one, "title");
    const std::string* kind = member_text(one, "kind");

    if (source == nullptr || id == nullptr || title == nullptr || kind == nullptr) return std::nullopt;

    const std::optional<Kind> known = kind_named(*kind);

    if (!known) return std::nullopt;

    made.source = *source;
    made.id = *id;
    made.card.identity.kind = *known;
    made.card.identity.title = *title;

    if (const std::string* by = member_text(one, "by")) made.card.identity.by = *by;

    if (const std::optional<std::int64_t> from = number_of(one, "from")) made.card.identity.years.from = static_cast<int>(*from);

    if (const std::optional<std::int64_t> to = number_of(one, "to")) made.card.identity.years.to = static_cast<int>(*to);

    if (const std::string* original = member_text(one, "original"); original != nullptr && !original->empty())
        made.card.description.set(Trait::original, *original);

    if (const JsonValue* ids = talcite::json::member(one, "ids"); ids != nullptr && ids->object() != nullptr) {
        std::map<std::string, std::string> listed;

        for (const JsonMember& each : *ids->object())
            if (const std::string* value = each.value.string()) listed.emplace(each.name, *value);

        if (!listed.empty()) made.card.description.set(Trait::ids, std::move(listed));
    }

    const JsonValue* pointed = talcite::json::member(one, "pointed");

    made.pointed = pointed != nullptr && pointed->boolean() != nullptr && *pointed->boolean();

    return made;
}

// The approval of following a candidate: its source, id, whether the person pointed at it with a
// link, and the part of its card that makes the item's place and name.
Approval approval_of(const Candidate& one) {
    Approval made;
    made.source = one.source;
    made.id = one.id;
    made.pointed = one.pointed;
    made.card.identity.kind = one.card.identity.kind;
    made.card.identity.title = one.card.identity.title;
    made.card.identity.by = one.card.identity.by;
    made.card.identity.years = one.card.identity.years;

    if (const std::string* original = one.card.description.get<std::string>(Trait::original); original != nullptr && !original->empty())
        made.card.description.set(Trait::original, *original);

    if (const auto* ids = one.card.description.get<std::map<std::string, std::string>>(Trait::ids); ids != nullptr && !ids->empty())
        made.card.description.set(Trait::ids, *ids);

    return made;
}

// The candidate an approval follows, as the plan follows a candidate: the same source and id, so
// that a source's answer naming it is recognized as the one approved, and pointed at as it was.
Candidate candidate_of(const Approval& one) {
    Candidate made;
    made.source = one.source;
    made.id = one.id;
    made.card = one.card;
    made.pointed = one.pointed;

    return made;
}

// The approval in force for a print, or null when there is none.
const Approval* Ledger::find(const std::string& print) const {
    const auto found = approvals.find(print);

    return found == approvals.end() ? nullptr : &found->second;
}

// Folds the approvals of one entry into the ledger, in the order of its steps: an approval set takes
// the place of the one before it, an approval taken back leaves the print without one.
void folded(Ledger& into, const Entry& entry) {
    for (const Step& step : entry.steps) {
        const auto* one = std::get_if<Approved>(&step);

        if (one == nullptr) continue;

        if (one->after) into.approvals.insert_or_assign(one->print, *one->after);
        else into.approvals.erase(one->print);
    }
}

// The ledger of the library at `root`: the cache with the entries after it folded in. Without a
// cache the history is folded from its start over the choices the match memory still holds
// (`migrated`), whose prints `prints` gives. `settled` holds what the cache should become when it
// moved on; writing it is the caller's affair, since a look that must not write (the lens) asks
// too. Reads the disk, so it runs on the pool.
Ledgered ledgered(const stdfs::path& root, const codecs::Json& codec, Prints& prints) {
    return folded_from(root, codec, [&root, &codec, &prints](Ledger& seed) { migrated(seed, root, codec, prints); });
}

// The ledger of the library at `root`, as the other `ledgered`, but without taking over the choices
// of the match memory when there is no cache yet: that needs the prints of their files.
Ledgered ledgered(const stdfs::path& root, const codecs::Json& codec) {
    return folded_from(root, codec, [](Ledger&) {});
}

// Writes the ledger as the cache in .twa/approvals.json.
talcite::Promise<void> ledger_kept(const stdfs::path& root, const Ledger& ledger, const codecs::Json& codec) {
    JsonObject approvals;

    for (const auto& [print, one] : ledger.approvals) approvals.push_back(JsonMember{print, approval_value(one)});

    return written_document(den_of(root) / stdfs::path{ledger_file},
                            JsonValue{JsonObject{{"version", JsonValue{version}},
                                         {"through", JsonValue{static_cast<std::int64_t>(ledger.through)}},
                                         {"approvals", JsonValue{std::move(approvals)}}}},
                            codec);
}


// The approvals in force applied to a plan, on the pool: every item (but a copy of another film,
// whose print is that film's) gets the print of its principal file, and an item the ledger knows by
// that print takes its approval. An approval to follow something has the item follow it as a
// candidate, with its place and steps anew (`redrawn`), and without an NFO step, since the NFO was
// written when the person approved; one to stay keeps the item where it lies, with nothing to do;
// one taken back leaves the item as the plan drew it, not approved. The plan then settles the items
// that changed, and a series that follows a candidate takes the episodes the cache knows (`aired`).
// A person's later decision in the plan window is `confirmed`, a kept approval is not, and that is
// how the two are told apart.
//
// Tidying (`keeping`) reads the prints of files not known yet, takes over the choices of the match
// memory when the ledger has no cache, and keeps the caches of both; a look that must not write (the
// lens) knows only the prints already kept and writes nothing. A drop brings things from outside the
// library, where the cache of prints does not reach, so their prints are read directly; a drop has
// no "stays", since it brings a thing or leaves it outside. A drop into a series folder brings
// episodes of that series (`Placement::context`), so their item is known by the print of the
// series folder and takes the series' approval.
talcite::Promise<Plan> with_approvals(Plan plan, codecs::Json codec, bool keeping) {
    struct Applied {
        Plan plan;
        Prints prints;
        std::optional<Ledger> settled;
    };

    Applied made = co_await talcite::run(talcite::io(), [plan = std::move(plan), codec, keeping]() mutable -> Applied {
        const stdfs::path root = plan.library.root;
        const bool dropping = plan.cause == Cause::drop;

        Prints prints = dropping ? Prints{} : Prints::recalled(root, codec);
        Ledgered ledger = keeping && !dropping ? ledgered(root, codec, prints) : ledgered(root, codec);

        std::set<std::size_t> changed;

        // The folders the items are read from here (an approved album redrawn reads the library's
        // root and its tracks) are read once for all of them, through the listings of the visit or
        // of this pass alone.
        const std::shared_ptr<Listings> seen = plan.readers.listings ? plan.readers.listings : std::make_shared<Listings>();

        // The prints of all the items first, in lanes: on a network share each costs a few round
        // trips, and a new one reads two pieces of the file. A drop's things lie outside the
        // library, so their prints are read directly.
        std::vector<std::optional<std::string>> found;

        if (dropping) {
            auto known = std::make_shared<std::vector<stdfs::path>>();

            for (const Placement& one : plan.placements) known->push_back(one.twin ? stdfs::path{} : one.context.empty() ? one.from : one.context);

            found = spread<std::optional<std::string>>(known->size(), [root, known](std::size_t at) -> std::optional<std::string> {
                if ((*known)[at].empty()) return std::nullopt;

                const std::optional<stdfs::path> file = principal(root, (*known)[at]);

                return file ? printed(*file) : std::nullopt;
            });
        } else {
            std::vector<stdfs::path> froms;
            std::vector<std::size_t> asked;

            for (std::size_t at = 0; at < plan.placements.size(); ++at)
                if (!plan.placements[at].twin) {
                    froms.push_back(plan.placements[at].from);
                    asked.push_back(at);
                }

            const std::vector<std::optional<std::string>> all = prints.all_of(root, froms, keeping, seen);

            found.resize(plan.placements.size());

            for (std::size_t at = 0; at < asked.size(); ++at) found[asked[at]] = all[at];
        }

        for (std::size_t at = 0; at < plan.placements.size(); ++at) {
            Placement& one = plan.placements[at];

            if (one.twin) continue;

            const std::optional<std::string>& print = found[at];

            if (!print) continue;

            one.print = print;

            const Approval* kept = ledger.whole.find(*print);

            if (kept == nullptr || (dropping && kept->way == Approval::Way::stays)) continue;

            one.approval = *kept;
            one.confirmed = false;

            if (kept->way == Approval::Way::revoked) continue;

            if (kept->way == Approval::Way::stays) {
                one.steps.clear();
                one.to = one.from;
            } else {
                const Candidate wanted = candidate_of(*kept);
                const std::string key = keyed(wanted);

                const auto there = std::find_if(one.candidates.begin(), one.candidates.end(), [&key](const Ranked& each) {
                    return keyed(each.candidate) == key ||
                           std::find(each.candidate.also.begin(), each.candidate.also.end(), key) != each.candidate.also.end();
                });

                const auto index = static_cast<std::size_t>(there - one.candidates.begin());

                if (there == one.candidates.end()) one.candidates.push_back(Ranked{wanted, 1.0, 1.0});

                one.chosen = index;
                one = redrawn(plan.library, std::move(one), seen.get());
                one.rival.reset();
                one.coming.reset();
                one.contests.clear();
                one.rulings.clear();
                one.present = false;
            }

            changed.insert(at);
        }

        if (!changed.empty()) settle(plan.library, plan, changed);

        return Applied{std::move(plan), std::move(prints), keeping ? std::move(ledger.settled) : std::optional<Ledger>{}};
    });

    if (keeping && made.plan.cause != Cause::drop) {
        const stdfs::path root = made.plan.library.root;

        if (made.prints.changed()) co_await made.prints.kept(root, codec, Prints::Keeping::asked).recover([](const std::exception&) {});

        if (made.settled) co_await ledger_kept(root, *made.settled, codec).recover([](const std::exception&) {});
    }

    // A series that follows a candidate takes its episodes from the cache, now that it follows one:
    // so every look at the library names the episodes alike, tidying up as the lens, whether or not
    // the plan asks the sources later.
    Search cached;

    cached.offline = true;

    co_return co_await aired(std::move(made.plan), std::move(cached), codec);
}

}
