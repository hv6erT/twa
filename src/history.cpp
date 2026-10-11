#include "twa/history.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "twa/rewrite.hpp"

#include "clocks.hpp"
#include "den.hpp"
#include "probes.hpp"

namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

// The twa directory in the library root. The dot hides it from people and from Jellyfin, which
// skips dot directories by itself; Plex, Emby and Kodi promise no such thing, so their exclusion
// files lie inside it. This is not caution for its own sake: the trash holds real films, and a
// scanner that looked in there would add the deleted items back to the library.
constexpr std::string_view den = ".twa";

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

// The twa directory of a library with the given root.
stdfs::path den_of(const stdfs::path& root) { return root / stdfs::path{den}; }

// A path in the history is relative to the root and always uses forward slashes, so a disk mounted
// on another computer or under another drive letter has the same history. On Windows a backslash
// cannot appear in a name, so the replacement is safe; on POSIX it can, so nothing is replaced
// there.
//
// The text comes from `fs::stored`, not from `to_string`: a name that is not UTF-8 (Latin-1 from an
// old archive) would break the writing of the whole entry and inventory, while the stored form is
// always valid and comes back as exactly the same path, so an undo hits the very file that was
// recorded.
std::string spelled(const stdfs::path& relative) {
    std::string made = talcite::fs::stored(relative);

#ifdef _WIN32
    std::replace(made.begin(), made.end(), '\\', '/');
#endif

    return made;
}

// The path back from its spelling in the history; the reverse of `spelled`.
stdfs::path unspelled(const std::string& said) { return talcite::fs::restored(said); }

// The path relative to the root, as long as it lies under the root; otherwise empty, since the
// history records nothing outside the library.
stdfs::path relative_to(const stdfs::path& root, const stdfs::path& where) {
    const stdfs::path made = where.lexically_normal().lexically_relative(root.lexically_normal());

    if (made.empty() || *made.begin() == "..") return {};

    return made;
}

// A promise that is already resolved, to start a chain with.
talcite::Promise<void> done() {
    return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
}

// Writes a file of twa: always to a file beside it and then a rename. These are our own files, so
// there are no links and no foreign owner that `auto` would have to spare.
talcite::Promise<void> put(stdfs::path where, talcite::Bytes what) {
    const Rewrite one{where, Rewrite::Way::safe};

    return talcite::fs::make_folder(where.parent_path())
        .then([one] { return one.open(); })
        .then([one, what = std::move(what)] { return one.write(what); })
        .then([one] { return one.seal(); })
        .fail([one](const std::exception&) { one.drop(); });
}

// A JSON value encoded for a file, with a closing newline.
talcite::Bytes coded(const codecs::Json& codec, const Value& value) {
    talcite::Bytes made = codec.encoded(value);

    made.push_back(std::byte{'\n'});

    return made;
}

// The text of a member, or `nullptr` when it is missing or not a string.
const std::string* text_of(const Value& one, std::string_view name) {
    const Value* got = talcite::json::member(one, name);

    if (got == nullptr) return nullptr;

    const std::string* made = got->string();

    return made;
}

// The integer value of a member, or nothing when it is missing or not an integer.
std::optional<std::int64_t> number_of(const Value& one, std::string_view name) {
    const Value* got = talcite::json::member(one, name);

    if (got == nullptr || got->integer() == nullptr) return std::nullopt;

    return *got->integer();
}

// The value of a boolean member; missing or of another type counts as false.
bool flag_of(const Value& one, std::string_view name) {
    const Value* got = talcite::json::member(one, name);

    return got != nullptr && got->boolean() != nullptr && *got->boolean();
}

// --- Library -------------------------------------------------------------------------------------

struct Claim {
    Library library;
    bool forgotten = false;
};

// The library description written to library.json. The exception to `shelf.tidy` appears only when
// there is one; its absence means "as in the settings".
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

    return Value{std::move(made)};
}

// Reads library.json, on the pool, directly. A file that cannot be read, or one with an unknown
// word, means there is no library rather than an exception: a directory with a damaged description
// behaves like an ordinary directory instead of stopping the panel.
std::optional<Claim> claimed(const stdfs::path& root, const codecs::Json& codec) {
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
        // `tidy` word counts as missing too.
        const Value* described = talcite::json::member(told, "described");
        const std::string* tidied = text_of(told, "tidy");

        return Claim{Library{root, *how, *which, described == nullptr || described->boolean() == nullptr || *described->boolean(),
                             tidied != nullptr ? tidy(*tidied) : std::nullopt, flag_of(told, "trusted")},
                     flag_of(told, "forgotten")};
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
    talcite::Promise<void> made = done();

    for (const Marker& one : markers) {
        const stdfs::path where = den_of(root) / stdfs::path{one.name};

        talcite::Bytes what;

        for (const char letter : one.text) what.push_back(static_cast<std::byte>(letter));

        made = made.then([where, what] { return put(where, what); });
    }

    return made;
}

// --- Entries -------------------------------------------------------------------------------------

// The words that stand for causes, misses and notices in the history files.
constexpr std::array<std::pair<Cause, std::string_view>, 6> causes{{
    {Cause::tidy, "tidy"},
    {Cause::undo, "undo"},
    {Cause::redo, "redo"},
    {Cause::drop, "drop"},
    {Cause::outside, "outside"},
    {Cause::sync, "sync"},
}};

constexpr std::array<std::pair<Amiss, std::string_view>, 3> amisses{{
    {Amiss::taken, "taken"},
    {Amiss::gone, "gone"},
    {Amiss::refused, "refused"},
}};

constexpr std::array<std::pair<Noticed, std::string_view>, 3> notices{{
    {Noticed::appeared, "appeared"},
    {Noticed::vanished, "vanished"},
    {Noticed::altered, "altered"},
}};

// The word for an enum value in one of the tables above, or empty when it is not there.
template <typename Enum, std::size_t Many>
std::string_view word(const std::array<std::pair<Enum, std::string_view>, Many>& table, Enum one) {
    for (const auto& [value, name] : table)
        if (value == one) return name;

    return {};
}

// The enum value for a word in one of the tables above, or nothing when the word is unknown.
template <typename Enum, std::size_t Many>
std::optional<Enum> unword(const std::array<std::pair<Enum, std::string_view>, Many>& table, std::string_view said) {
    for (const auto& [value, name] : table)
        if (name == said) return value;

    return std::nullopt;
}

// The trace of what a step left on the disk, added to the step's record as "left" when the step
// has one: the size and the write time of the file, so that an undo can tell whether it changed.
Value traced(Object made, const std::optional<Trace>& trace) {
    if (trace)
        made.push_back(Member{"left", Value{Object{{"size", Value{static_cast<std::int64_t>(trace->size)}},
                                                   {"changed", Value{static_cast<std::int64_t>(trace->changed.time_since_epoch().count())}}}}});

    return Value{std::move(made)};
}

// Turns each kind of step into its JSON record for the history file.
struct Encoder {
    // A created file or directory: where.
    Value operator()(const Made& one) const {
        return Value{Object{{"kind", Value{"made"}}, {"at", Value{spelled(one.at)}}}};
    }

    // A move or rename: from where and to where.
    Value operator()(const Moved& one) const {
        return traced(Object{{"kind", Value{"moved"}}, {"from", Value{spelled(one.from)}}, {"to", Value{spelled(one.to)}}},
                       one.trace);
    }

    // A written file: where, and whether it was new rather than overwritten.
    Value operator()(const Wrote& one) const {
        return traced(Object{{"kind", Value{"wrote"}}, {"at", Value{spelled(one.at)}}, {"fresh", Value{one.fresh}}}, one.trace);
    }

    // A file sent to the trash: where it came from.
    Value operator()(const Trashed& one) const {
        return Value{Object{{"kind", Value{"trashed"}}, {"from", Value{spelled(one.from)}}}};
    }

    // A change noticed on the disk outside twa: what happened and where.
    Value operator()(const Seen& one) const {
        return Value{Object{{"kind", Value{"seen"}},
                            {"how", Value{std::string{word(notices, one.how)}}},
                            {"at", Value{spelled(one.at)}}}};
    }

    // Brought in from outside the library: from where (an absolute path, kept only as a record,
    // since the history travels with the disk to other computers), to where, and whether the source
    // went away (F6) or stayed (F5).
    Value operator()(const Brought& one) const {
        return traced(Object{{"kind", Value{"brought"}},
                              {"origin", Value{spelled(one.origin)}},
                              {"at", Value{spelled(one.at)}},
                              {"moved", Value{one.moved}}},
                       one.trace);
    }
};

// The trace from a step's record. A record without one (an older history, a folder) or with a
// broken one has none: the trace only warns, so it never makes a step unreadable.
std::optional<Trace> trace_of(const Value& one) {
    const Value* left = talcite::json::member(one, "left");

    if (left == nullptr) return std::nullopt;

    const std::optional<std::int64_t> size = number_of(*left, "size");
    const std::optional<std::int64_t> changed = number_of(*left, "changed");

    if (!size || !changed || *size < 0) return std::nullopt;

    return Trace{static_cast<std::uintmax_t>(*size), std::chrono::sys_seconds{std::chrono::seconds{*changed}}};
}

// A step read back from its JSON record, or nothing when the record is incomplete or of an unknown
// kind.
std::optional<Step> stepped(const Value& one) {
    const std::string* kind = text_of(one, "kind");

    if (kind == nullptr) return std::nullopt;

    const auto path_of = [&one](std::string_view name) -> std::optional<stdfs::path> {
        const std::string* got = text_of(one, name);

        if (got == nullptr || got->empty()) return std::nullopt;

        return unspelled(*got);
    };

    if (*kind == "made") {
        if (const auto at = path_of("at")) return Made{*at};
    } else if (*kind == "moved") {
        const auto from = path_of("from");
        const auto to = path_of("to");

        if (from && to) return Moved{*from, *to, trace_of(one)};
    } else if (*kind == "wrote") {
        if (const auto at = path_of("at")) return Wrote{*at, flag_of(one, "fresh"), trace_of(one)};
    } else if (*kind == "trashed") {
        if (const auto from = path_of("from")) return Trashed{*from};
    } else if (*kind == "brought") {
        const auto origin = path_of("origin");
        const auto at = path_of("at");

        if (origin && at) return Brought{*origin, *at, flag_of(one, "moved"), trace_of(one)};
    } else if (*kind == "seen") {
        const std::string* how = text_of(one, "how");
        const auto at = path_of("at");

        if (how != nullptr && at) {
            if (const std::optional<Noticed> noticed = unword(notices, *how)) return Seen{*noticed, *at};
        }
    }

    return std::nullopt;
}

// A missed item as a JSON record: where, and why it was missed.
Value written(const Missed& one) {
    return Value{Object{{"at", Value{spelled(one.at)}}, {"why", Value{std::string{word(amisses, one.why)}}}}};
}

// An entry as JSON. The missed items and the number of the reverted entry appear in the file only
// when there are any, so an entry without them reads the same as before.
Value written(const Entry& one) {
    Array steps;

    for (const Step& step : one.steps) steps.push_back(std::visit(Encoder{}, step));

    Object made{
        {"version", Value{version}},
        {"number", Value{static_cast<std::int64_t>(one.number)}},
        {"when", Value{static_cast<std::int64_t>(one.when.time_since_epoch().count())}},
        {"cause", Value{std::string{word(causes, one.cause)}}},
        {"finished", Value{one.finished}},
        {"steps", Value{std::move(steps)}},
    };

    if (!one.missed.empty()) {
        Array missed;

        for (const Missed& miss : one.missed) missed.push_back(written(miss));

        made.push_back(Member{"missed", Value{std::move(missed)}});
    }

    if (one.reverts) made.push_back(Member{"reverts", Value{static_cast<std::int64_t>(*one.reverts)}});

    if (!one.starts.empty()) {
        Array starts;

        for (const std::size_t start : one.starts) starts.push_back(Value{static_cast<std::int64_t>(start)});

        made.push_back(Member{"starts", Value{std::move(starts)}});
    }

    return Value{std::move(made)};
}

// A missed item read back from its JSON record, or nothing when the record is incomplete.
std::optional<Missed> missed_of(const Value& one) {
    const std::string* at = text_of(one, "at");
    const std::string* why = text_of(one, "why");

    if (at == nullptr || at->empty() || why == nullptr) return std::nullopt;

    const std::optional<Amiss> told = unword(amisses, *why);

    if (!told) return std::nullopt;

    return Missed{unspelled(*at), *told};
}

// The start of an item: a step number, in ascending order. A start equal to the number of steps is
// allowed in the journal (the item has started and its first step has not arrived yet), but nothing
// beyond.
std::optional<std::size_t> started(const Value& one, std::size_t steps) {
    const std::int64_t* got = one.integer();

    if (got == nullptr || *got < 0 || static_cast<std::size_t>(*got) > steps) return std::nullopt;

    return static_cast<std::size_t>(*got);
}

// The boundaries of the items: the first one is zero, every next one lies past the previous one.
bool follows(const std::vector<std::size_t>& starts, std::size_t next) {
    return starts.empty() ? next == 0 : next > starts.back();
}

// The journal of an entry (00000001.steps beside 00000001.json): steps, missed items and item
// boundaries appended during the run, instead of rewriting the whole entry after each item, which
// for a thousand films would cost a square of bytes on the disk. A record is JSON text preceded by
// the RS character (0x1E), as in RFC 7464: the encoder writes with indentation, so lines cannot be
// used, and RS cannot appear in JSON other than escaped. A record carries its sequence number
// (`at`), so a repeated or redundant one (one the entry already has) is dropped, and a gap ends the
// reading. A cut-off last record, after an interrupted write, does not decode and also ends the
// reading.
constexpr std::byte separator{0x1E};

// Appends one journal record to `into`: the separator, then the sequence number with the value of
// the given kind ("step", "start" or "missed").
void recorded(talcite::Bytes& into, const codecs::Json& codec, std::size_t at, std::string_view kind, Value what) {
    into.push_back(separator);

    const talcite::Bytes one = coded(codec, Value{Object{{"at", Value{static_cast<std::int64_t>(at)}}, {std::string{kind}, std::move(what)}}});

    into.insert(into.end(), one.begin(), one.end());
}

// Applies the journal to an unfinished entry, stopping at the first gap or unreadable record.
void journaled(Entry& entry, const codecs::Json& codec, const talcite::Bytes& bytes) {
    std::size_t from = 0;

    while (from < bytes.size()) {
        if (bytes[from] != separator) {
            ++from;

            continue;
        }

        std::size_t upto = from + 1;

        while (upto < bytes.size() && bytes[upto] != separator) ++upto;

        const talcite::Bytes one(bytes.begin() + static_cast<std::ptrdiff_t>(from + 1),
                                 bytes.begin() + static_cast<std::ptrdiff_t>(upto));

        from = upto;

        Value told;

        try {
            told = codec.decoded(one);
        } catch (const std::exception&) {
            return;
        }

        const std::optional<std::int64_t> at = number_of(told, "at");

        if (!at || *at < 0) return;

        const auto index = static_cast<std::size_t>(*at);

        if (const Value* step = talcite::json::member(told, "step"); step != nullptr) {
            if (index < entry.steps.size()) continue;
            if (index > entry.steps.size()) return;

            const std::optional<Step> got = stepped(*step);

            if (!got) return;

            entry.steps.push_back(*got);
        } else if (const Value* start = talcite::json::member(told, "start"); start != nullptr) {
            if (index < entry.starts.size()) continue;
            if (index > entry.starts.size()) return;

            const std::optional<std::size_t> got = started(*start, entry.steps.size());

            if (!got || !follows(entry.starts, *got)) return;

            entry.starts.push_back(*got);
        } else if (const Value* miss = talcite::json::member(told, "missed"); miss != nullptr) {
            if (index < entry.missed.size()) continue;
            if (index > entry.missed.size()) return;

            const std::optional<Missed> got = missed_of(*miss);

            if (!got) return;

            entry.missed.push_back(*got);
        } else {
            return;
        }
    }
}

// Reads an entry. An entry that cannot be read in full is not an entry: a step lost on reading
// would change what an undo does to the disk.
std::optional<Entry> read_entry(const Value& one) {
    const std::optional<std::int64_t> number = number_of(one, "number");
    const std::optional<std::int64_t> when = number_of(one, "when");
    const std::string* cause = text_of(one, "cause");
    const Value* steps = talcite::json::member(one, "steps");

    if (!number || *number <= 0 || !when || cause == nullptr || steps == nullptr || steps->array() == nullptr)
        return std::nullopt;

    const std::optional<Cause> why = unword(causes, *cause);

    if (!why) return std::nullopt;

    Entry made;
    made.number = static_cast<std::uint64_t>(*number);
    made.when = std::chrono::sys_seconds{std::chrono::seconds{*when}};
    made.cause = *why;
    made.finished = flag_of(one, "finished");

    for (const Value& step : *steps->array()) {
        const std::optional<Step> got = stepped(step);

        if (!got) return std::nullopt;

        made.steps.push_back(*got);
    }

    if (const Value* missed = talcite::json::member(one, "missed"); missed != nullptr) {
        if (missed->array() == nullptr) return std::nullopt;

        for (const Value& miss : *missed->array()) {
            const std::optional<Missed> got = missed_of(miss);

            if (!got) return std::nullopt;

            made.missed.push_back(*got);
        }
    }

    if (const Value* starts = talcite::json::member(one, "starts"); starts != nullptr) {
        if (starts->array() == nullptr) return std::nullopt;

        for (const Value& start : *starts->array()) {
            const std::optional<std::size_t> got = started(start, made.steps.size());

            if (!got || !follows(made.starts, *got)) return std::nullopt;

            made.starts.push_back(*got);
        }
    }

    if (talcite::json::member(one, "reverts") != nullptr) {
        const std::optional<std::int64_t> reverts = number_of(one, "reverts");

        if (!reverts || *reverts <= 0) return std::nullopt;

        made.reverts = static_cast<std::uint64_t>(*reverts);
    }

    return made;
}

// The file name of an entry is its number padded with zeros, so the order of the files is the order
// of the entries.
std::string file_of(std::uint64_t number) {
    std::string made = std::to_string(number);

    if (made.size() < 8) made.insert(0, 8 - made.size(), '0');

    return made + ".json";
}

// The number of an entry from its file name, or nothing for a file that is not an entry.
std::optional<std::uint64_t> number_in(const stdfs::path& file) {
    if (file.extension() != ".json") return std::nullopt;

    const std::string stem = talcite::fs::to_string(file.stem());

    if (stem.empty() || !std::all_of(stem.begin(), stem.end(), [](char one) { return one >= '0' && one <= '9'; }))
        return std::nullopt;

    try {
        return static_cast<std::uint64_t>(std::stoull(stem));
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// The highest number by file names, not by content: a damaged entry still holds its number, so a
// new one does not overwrite it.
std::uint64_t highest(const stdfs::path& root) {
    std::uint64_t most = 0;

    std::error_code why;

    for (const auto& one : stdfs::directory_iterator{den_of(root) / "history", why})
        if (const std::optional<std::uint64_t> number = number_in(one.path())) most = std::max(most, *number);

    return most;
}

// --- Inventory -----------------------------------------------------------------------------------

// The inventory as JSON: every piece with its path, size, change time and whether it is a
// directory.
Value written(const Inventory& one) {
    Array pieces;

    for (const Piece& piece : one)
        pieces.push_back(Value{Object{
            {"at", Value{spelled(piece.at)}},
            {"size", Value{static_cast<std::int64_t>(piece.size)}},
            {"changed", Value{static_cast<std::int64_t>(piece.changed.time_since_epoch().count())}},
            {"folder", Value{piece.folder}},
        }});

    return Value{Object{{"version", Value{version}}, {"pieces", Value{std::move(pieces)}}}};
}

// Reads an inventory back; any incomplete piece makes the whole inventory unreadable.
std::optional<Inventory> read_inventory(const Value& one) {
    const Value* pieces = talcite::json::member(one, "pieces");

    if (pieces == nullptr || pieces->array() == nullptr) return std::nullopt;

    Inventory made;

    for (const Value& piece : *pieces->array()) {
        const std::string* at = text_of(piece, "at");
        const std::optional<std::int64_t> size = number_of(piece, "size");
        const std::optional<std::int64_t> changed = number_of(piece, "changed");

        if (at == nullptr || !size || !changed || *size < 0) return std::nullopt;

        made.push_back(Piece{unspelled(*at), static_cast<std::uintmax_t>(*size),
                             std::chrono::sys_seconds{std::chrono::seconds{*changed}}, flag_of(piece, "folder")});
    }

    return made;
}

// The inventory from a reading of the whole library: files and directories, without `.twa`, sorted
// by path. Size and change time are enough: hashing ten gigabytes of video would take minutes and
// detect the same things a person can do to a file outside twa.
Inventory counted(const stdfs::path& root, const std::vector<talcite::fs::Entry>& found) {
    Inventory made;

    for (const talcite::fs::Entry& one : found) {
        if (one.kind != talcite::fs::Kind::file && one.kind != talcite::fs::Kind::folder) continue;

        const stdfs::path at = relative_to(root, one.where);

        if (at.empty() || inside_den(at)) continue;

        const bool folder = one.kind == talcite::fs::Kind::folder;

        made.push_back(Piece{at, folder ? 0 : one.size, one.modified, folder});
    }

    std::sort(made.begin(), made.end(), [](const Piece& one, const Piece& two) { return one.at < two.at; });

    return made;
}

// The difference between two inventories, both sorted by path. A directory only appears or
// vanishes: its change time moves with every file inside, so a "changed directory" would only echo
// changes already visible on the files.
std::vector<Step> compared(const Inventory& was, const Inventory& now) {
    std::vector<Step> made;

    std::size_t one = 0;
    std::size_t two = 0;

    while (one < was.size() || two < now.size()) {
        if (two == now.size() || (one < was.size() && was[one].at < now[two].at)) {
            made.push_back(Seen{Noticed::vanished, was[one].at});
            ++one;
        } else if (one == was.size() || now[two].at < was[one].at) {
            made.push_back(Seen{Noticed::appeared, now[two].at});
            ++two;
        } else {
            const Piece& before = was[one];
            const Piece& after = now[two];

            if (before.folder != after.folder) {
                made.push_back(Seen{Noticed::vanished, before.at});
                made.push_back(Seen{Noticed::appeared, after.at});
            } else if (!after.folder && (before.size != after.size || !simultaneous(before.changed, after.changed))) {
                made.push_back(Seen{Noticed::altered, after.at});
            }

            ++one;
            ++two;
        }
    }

    return made;
}

}

// Whether a path relative to the library root lies in the twa directory, in the trash or in the
// history.
bool inside_den(const std::filesystem::path& relative) {
    return !relative.empty() && *relative.begin() == std::filesystem::path{den};
}

// The `incoming` directory of a library, relative to its root.
std::filesystem::path incoming() { return std::filesystem::path{den} / "incoming"; }

// Whether a relative path lies in .twa/incoming, where posters wait to be checked before they enter
// the library.
bool inside_incoming(const std::filesystem::path& relative) {
    const std::filesystem::path inner = relative.lexically_normal().lexically_relative(incoming());

    return !inner.empty() && inner != "." && *inner.begin() != "..";
}

// --- History -------------------------------------------------------------------------------------

// The state shared by copies of a history: entry numbers are handed out under the lock, so that two
// `begun` calls at once do not get the same one. The disk tells which number was last, and memory
// keeps track of those being written right now.
//
// `Grown` says how much of each part an entry already has on the disk: the journal is appended from
// that point on.
struct Grown {
    std::size_t steps = 0;
    std::size_t missed = 0;
    std::size_t starts = 0;
};

struct History::Held {
    stdfs::path root;
    codecs::Json codec;

    std::mutex guard;
    std::uint64_t last = 0;

    // Hands out the next entry number: one past the highest on the disk or in memory.
    std::uint64_t next() {
        const std::lock_guard<std::mutex> held{guard};

        last = std::max(last, highest(root)) + 1;

        return last;
    }

    // The file of the entry with the given number.
    [[nodiscard]] stdfs::path entry_file(std::uint64_t number) const {
        return den_of(root) / "history" / stdfs::path{file_of(number)};
    }

    // The file of the library's inventory.
    [[nodiscard]] stdfs::path inventory_file() const { return den_of(root) / "inventory.json"; }

    // The journal file of the entry with the given number, beside the entry file.
    [[nodiscard]] stdfs::path journal_file(std::uint64_t number) const {
        return stdfs::path{entry_file(number)}.replace_extension(".steps");
    }

    // Writes the whole entry to its file.
    [[nodiscard]] talcite::Promise<void> stored(const Entry& one) const {
        return put(entry_file(one.number), coded(codec, written(one)));
    }

    // An entry number is claimed on the disk, not in memory. The lock above guards only one
    // program; two twa windows, or two computers on the same library in a network share, would
    // count the same "highest + 1", and the second entry would silently replace the first, and with
    // it the chance to undo those moves. So the entry file is created only as a new file
    // (`Mode::exclusive`, atomic over SMB too), and a number taken in the meantime passes on to the
    // next one, at most `left` times.
    static talcite::Promise<Entry> claimed(const std::shared_ptr<Held>& held, Entry made, int left) {
        const stdfs::path file = held->entry_file(made.number);
        const talcite::Bytes bytes = coded(held->codec, written(made));

        const auto taken = std::make_shared<bool>(false);
        const auto why = std::make_shared<std::string>();

        talcite::Promise<void> tried =
            talcite::fs::make_folder(file.parent_path())
                .then([file] { return talcite::fs::open(file, talcite::fs::Mode::exclusive); })
                .then([bytes](talcite::fs::File one) {
                    // Closed right after it is flushed: the write beside it from `stored` replaces
                    // it at once, and Windows does not replace a file someone holds open.
                    return one.write(0, bytes).then([one](std::size_t) { return one.sync(); }).then([one]() mutable {
                        one.close();
                    });
                })
                .then([taken] { *taken = true; })
                .fail([why](const std::exception& trouble) { *why = trouble.what(); });

        return talcite::Promise<void>::all_settled(std::move(tried))
            .then([held, made, left, taken, why, file]() mutable -> talcite::Promise<Entry> {
                if (*taken) return talcite::Promise<Entry>{[made](auto resolve, auto) { resolve(made); }};

                if (left == 0 || why->find("already exists") == std::string::npos)
                    throw talcite::fs::Trouble{*why, file};

                made.number = held->next();

                return claimed(held, std::move(made), left - 1);
            });
    }

    // Unfinished entries as they lie on the disk (the entry file and the journal together).
    std::map<std::uint64_t, Entry> open;

    // An entry can be appended to when it is the same entry as on the disk, only longer: the same
    // moment, cause and reverted number, with the recorded steps, missed items and item starts
    // unchanged at its beginning. Returns where the new parts begin.
    [[nodiscard]] std::optional<Grown> appendable(const Entry& one) {
        const std::lock_guard<std::mutex> held{guard};

        const auto found = open.find(one.number);

        if (found == open.end() || one.finished) return std::nullopt;

        const Entry& was = found->second;

        if (was.when != one.when || was.cause != one.cause || was.reverts != one.reverts) return std::nullopt;

        if (one.steps.size() < was.steps.size() || one.missed.size() < was.missed.size() ||
            one.starts.size() < was.starts.size())
            return std::nullopt;

        if (!std::equal(was.steps.begin(), was.steps.end(), one.steps.begin()) ||
            !std::equal(was.missed.begin(), was.missed.end(), one.missed.begin()) ||
            !std::equal(was.starts.begin(), was.starts.end(), one.starts.begin()))
            return std::nullopt;

        return Grown{was.steps.size(), was.missed.size(), was.starts.size()};
    }

    // Records what is now on the disk for an entry: a finished entry is forgotten, an unfinished
    // one grows by its new parts, or is taken whole when it does not continue the known one.
    void remembered(const Entry& one) {
        const std::lock_guard<std::mutex> held{guard};

        if (one.finished) {
            open.erase(one.number);

            return;
        }

        Entry& was = open[one.number];

        if (was.number == one.number && was.steps.size() <= one.steps.size() && was.missed.size() <= one.missed.size() &&
            was.starts.size() <= one.starts.size()) {
            was.steps.insert(was.steps.end(), one.steps.begin() + static_cast<std::ptrdiff_t>(was.steps.size()),
                             one.steps.end());
            was.missed.insert(was.missed.end(), one.missed.begin() + static_cast<std::ptrdiff_t>(was.missed.size()),
                              one.missed.end());
            was.starts.insert(was.starts.end(), one.starts.begin() + static_cast<std::ptrdiff_t>(was.starts.size()),
                              one.starts.end());
            was.when = one.when;
            was.cause = one.cause;
            was.reverts = one.reverts;
        } else {
            was = one;
        }
    }
};

// A history of the library with the given root, reading and writing JSON with the given codec.
History::History(stdfs::path root, codecs::Json codec) : kept_(std::make_shared<Held>()) {
    kept_->root = std::move(root);
    kept_->codec = std::move(codec);
}

// The root of the library this history belongs to.
const stdfs::path& History::root() const { return kept_->root; }

// All entries, oldest first. A damaged entry is skipped and its file left untouched: one broken
// file does not take the whole history with it, and the number still belongs to it. The history
// window reports it; here there is nobody to tell.
talcite::Promise<std::vector<Entry>> History::entries() const {
    const std::shared_ptr<Held> held = kept_;

    return talcite::Promise<std::vector<Entry>>{[held](auto resolve, auto) {
        std::vector<std::pair<std::uint64_t, stdfs::path>> files;

        std::error_code why;

        for (const auto& one : stdfs::directory_iterator{den_of(held->root) / "history", why})
            if (const std::optional<std::uint64_t> number = number_in(one.path()))
                files.emplace_back(*number, one.path());

        std::sort(files.begin(), files.end());

        std::vector<Entry> made;

        for (const auto& [number, file] : files) {
            try {
                if (std::optional<Entry> got = read_entry(held->codec.decoded(slurped(file)));
                    got && got->number == number) {
                    const stdfs::path journal = held->journal_file(number);

                    if (!got->finished && stdfs::is_regular_file(journal, why))
                        journaled(*got, held->codec, slurped(journal));

                    made.push_back(std::move(*got));
                }
            } catch (const std::exception&) {
            }
        }

        resolve(std::move(made));
    }};
}

// The entry is created before anything happens: unfinished, with no steps. The executor appends the
// steps with `noted` after each one, so an interrupted program leaves a history that tells what
// managed to happen.
talcite::Promise<Entry> History::begun(Cause cause) {
    const std::shared_ptr<Held> held = kept_;

    return talcite::Promise<Entry>{[held, cause](auto resolve, auto) {
               Entry made;
               made.number = held->next();
               made.when = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
               made.cause = cause;

               resolve(std::move(made));
           }}
        .then([held](Entry made) { return Held::claimed(held, std::move(made), 1000); })
        .then([held](Entry made) {
            held->remembered(made);

            return made;
        });
}

// Writes an entry. An entry that has only grown appends just its new steps and missed items to the
// journal; appending leaves what is already there untouched. Any other entry is written whole:
// either finished (and its journal is removed, because the entry file now has everything; a journal
// left behind would not count for a finished entry anyway), or changed in some way other than by
// appending (the journal is removed before the write, because its records would describe other
// steps).
talcite::Promise<void> History::noted(Entry entry) {
    const std::shared_ptr<Held> held = kept_;
    const stdfs::path journal = held->journal_file(entry.number);

    if (const auto from = held->appendable(entry)) {
        talcite::Bytes bytes;

        for (std::size_t at = from->steps; at < entry.steps.size(); ++at)
            recorded(bytes, held->codec, at, "step", std::visit(Encoder{}, entry.steps[at]));

        for (std::size_t at = from->missed; at < entry.missed.size(); ++at)
            recorded(bytes, held->codec, at, "missed", written(entry.missed[at]));

        for (std::size_t at = from->starts; at < entry.starts.size(); ++at)
            recorded(bytes, held->codec, at, "start", talcite::json::Value{static_cast<std::int64_t>(entry.starts[at])});

        if (bytes.empty()) return done();

        return talcite::fs::open(journal, talcite::fs::Mode::write)
            .then([bytes = std::move(bytes)](talcite::fs::File file) {
                return file.size()
                    .then([file, bytes](std::uintmax_t at) { return file.write(at, bytes); })
                    .then([file](std::size_t) mutable { file.close(); });
            })
            .then([held, entry] { held->remembered(entry); });
    }

    if (entry.finished)
        return held->stored(entry).then([journal] { return talcite::fs::erase(journal); }).then([held, entry] {
            held->remembered(entry);
        });

    return talcite::fs::erase(journal).then([held, entry] { return held->stored(entry); }).then([held, entry] {
        held->remembered(entry);
    });
}

// Changes made outside twa. The current inventory is compared with the saved one; the difference
// becomes an entry of its own, and the inventory becomes the new saved one. The first inventory
// reports nothing, since there is nothing to compare with: it is the starting point. Without
// changes there is no entry and nothing is written.
talcite::Promise<std::optional<Entry>> History::noticed() {
    const std::shared_ptr<Held> held = kept_;

    return talcite::fs::walk(held->root).then([held](std::vector<talcite::fs::Entry> found)
                                                  -> talcite::Promise<std::optional<Entry>> {
        const Inventory now = counted(held->root, found);

        std::optional<Inventory> was;

        std::error_code why;

        if (stdfs::is_regular_file(held->inventory_file(), why)) {
            try {
                was = read_inventory(held->codec.decoded(slurped(held->inventory_file())));
            } catch (const std::exception&) {
            }
        }

        using Out = talcite::Promise<std::optional<Entry>>;

        const auto stored_inventory = [held, now] { return put(held->inventory_file(), coded(held->codec, written(now))); };

        if (!was) return stored_inventory().then([] { return std::optional<Entry>{}; });

        std::vector<Step> steps = compared(*was, now);

        if (steps.empty()) return Out{[](auto resolve, auto) { resolve(std::optional<Entry>{}); }};

        Entry made;
        made.number = held->next();
        made.when = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
        made.cause = Cause::outside;
        made.steps = std::move(steps);
        made.finished = true;

        return held->stored(made).then(stored_inventory).then([made] { return std::optional<Entry>{made}; });
    });
}

// The inventory after a plan has run: what twa did itself must not come back as "a change from
// outside twa".
talcite::Promise<void> History::inventoried() {
    const std::shared_ptr<Held> held = kept_;

    return talcite::fs::walk(held->root).then([held](std::vector<talcite::fs::Entry> found) {
        return put(held->inventory_file(), coded(held->codec, written(counted(held->root, found))));
    });
}

// Where a file kept aside by the entry lies: .twa/kept/<number>/ followed by its relative path.
stdfs::path History::kept(const Entry& entry, const stdfs::path& at) const {
    return den_of(kept_->root) / "kept" / std::to_string(entry.number) / at;
}

// Where a file the entry sent to the trash lies: .twa/trash/<number>/ followed by its relative
// path.
stdfs::path History::trash(const Entry& entry, const stdfs::path& at) const {
    return den_of(kept_->root) / "trash" / std::to_string(entry.number) / at;
}

// The trash of an entry older than `keep` goes for good; the entry itself stays, and its `Trashed`
// steps can no longer be undone. The age counts from the moment of the entry; a trash directory
// without a readable entry counts from its own change time, so that an abandoned trash also goes
// away in time. Returns how many directories were removed.
talcite::Promise<std::size_t> History::swept(std::chrono::days keep) {
    const std::shared_ptr<Held> held = kept_;

    return talcite::Promise<std::size_t>{[held, keep](auto resolve, auto) {
        const auto now = std::chrono::system_clock::now();

        std::size_t gone = 0;

        std::error_code why;

        std::vector<stdfs::path> old;

        for (const auto& one : stdfs::directory_iterator{den_of(held->root) / "trash", why}) {
            const std::string name = talcite::fs::to_string(one.path().filename());

            std::optional<std::chrono::sys_seconds> when;

            try {
                const std::uint64_t number = std::stoull(name);

                if (std::optional<Entry> got =
                        read_entry(held->codec.decoded(slurped(held->entry_file(number)))))
                    when = got->when;
            } catch (const std::exception&) {
            }

            if (!when) {
                std::error_code bad;

                const auto touched = stdfs::last_write_time(one.path(), bad);

                if (bad) continue;

                when = clocked(touched);
            }

            if (now - *when > keep) old.push_back(one.path());
        }

        for (const stdfs::path& one : old) {
            std::error_code bad;

            stdfs::remove_all(one, bad);

            if (!bad) ++gone;
        }

        resolve(gone);
    }};
}

// --- Library on the disk -------------------------------------------------------------------------

// A library is a directory with `.twa`. The search goes up from the given directory, and the
// deepest one wins. A forgotten library does not hide the one it lies in: the search goes on as if
// it were not there.
talcite::Promise<std::optional<Library>> found(stdfs::path where, codecs::Json codec) {
    return talcite::Promise<std::optional<Library>>{[where = std::move(where), codec](auto resolve, auto) {
        stdfs::path at = where.lexically_normal();

        for (;;) {
            if (std::optional<Claim> got = claimed(at, codec); got && !got->forgotten) {
                resolve(std::optional<Library>{got->library});

                return;
            }

            const stdfs::path up = at.parent_path();

            if (up.empty() || up == at) break;

            at = up;
        }

        resolve(std::optional<Library>{});
    }};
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

        return done();
#endif
    });
}

// Forgetting does not destroy the history: the description gets a flag, the lens goes dark, and
// founding the library again brings back everything that was there. A root without `.twa` has
// nothing to forget.
talcite::Promise<void> forgotten(stdfs::path root, codecs::Json codec) {
    return talcite::Promise<std::optional<Claim>>{[root, codec](auto resolve, auto) { resolve(claimed(root, codec)); }}
        .then([codec](std::optional<Claim> got) -> talcite::Promise<void> {
            if (!got) return done();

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
    return talcite::Promise<std::vector<Library>>{[known = std::move(known)](auto resolve, auto) {
               std::vector<Library> wanted;

               for (const Library& one : known) {
                   std::error_code why;

                   if (stdfs::is_directory(one.root, why) && !stdfs::exists(den_of(one.root) / "library.json", why))
                       wanted.push_back(one);
               }

               resolve(std::move(wanted));
           }}
        .then([codec](std::vector<Library> wanted) {
            talcite::Promise<void> made = done();

            // A root where `.twa` cannot be created (a disc, a read-only share) stops neither the
            // rest nor the caller: the move runs in the background of a visit, and the visit must
            // not fail because of it.
            for (const Library& one : wanted)
                made = made.then([one, codec] { return talcite::Promise<void>::all_settled(founded(one, codec)); });

            return made;
        });
}

}
