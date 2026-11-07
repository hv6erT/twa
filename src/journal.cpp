#include "journal.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>

#include "talcite/fs.hpp"
#include "twa/places.hpp"

#include "approvals.hpp"
#include "clocks.hpp"
#include "den.hpp"
#include "facets.hpp"

// The files of the history: an entry as JSON, and the journal of an entry still open.
//
// A closed entry lies whole in NNNNNNNN.json. An open one has that file as its header (number,
// moment, cause, reverted number) and its journal beside it, NNNNNNNN.steps. The journal is written
// ahead of the disk: the first record holds every step the execution means to take (the intents),
// and only after it is on the medium does anything on the disk change. Every later record says what
// became of one intent (done, idle, missed), adds an intent found during the run (clutter to the
// trash), marks the start of a placement or only says that the execution is alive. After a crash an
// intent without its outcome is settled by the disk: each kind of step leaves something behind that
// was not there before it (`resolved`).
//
// A record is JSON text preceded by the RS character (0x1E), as in RFC 7464: the encoder writes
// with indentation, so lines cannot be used, and RS cannot appear in JSON other than escaped. A
// record carries its sequence number (`at`): a gap or a record that does not decode ends the
// reading, so a write cut off by a crash leaves a readable prefix. A journal written before the
// intents existed (records "step", "start" and "missed", each numbered within its own kind) is read
// the old way.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr int version = 1;

constexpr std::byte separator{0x1E};

// The words that stand for causes, misses, notices and endings in the history files.
constexpr std::array<std::pair<Cause, std::string_view>, 10> causes{{
    {Cause::tidy, "tidy"},
    {Cause::undo, "undo"},
    {Cause::redo, "redo"},
    {Cause::drop, "drop"},
    {Cause::outside, "outside"},
    {Cause::sync, "sync"},
    {Cause::restore, "restore"},
    {Cause::copy, "copy"},
    {Cause::move, "move"},
    {Cause::info, "info"},
}};

constexpr std::array<std::pair<Facet, std::string_view>, 3> facets{{
    {Facet::time, "time"},
    {Facet::rights, "rights"},
    {Facet::attributes, "attributes"},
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

constexpr std::array<std::pair<Ended, std::string_view>, 3> endings{{
    {Ended::done, "done"},
    {Ended::aborted, "aborted"},
    {Ended::cut, "cut"},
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

// A trace as JSON: the size and the write time in seconds.
Value trace_value(const Trace& trace) {
    return Value{Object{{"size", Value{static_cast<std::int64_t>(trace.size)}},
                        {"changed", Value{static_cast<std::int64_t>(trace.changed.time_since_epoch().count())}}}};
}

// A trace read back from its JSON form, or nothing when it is incomplete.
std::optional<Trace> trace_from(const Value& one) {
    const std::optional<std::int64_t> size = number_of(one, "size");
    const std::optional<std::int64_t> changed = number_of(one, "changed");

    if (!size || !changed || *size < 0) return std::nullopt;

    return Trace{static_cast<std::uintmax_t>(*size), std::chrono::sys_seconds{std::chrono::seconds{*changed}}};
}

// The pieces of a copy as JSON, each with its path under the copy (empty for a file copied alone),
// its size, its change time in seconds and whether it is a folder, as the inventory writes them.
Value pieces_value(const Inventory& pieces) {
    Array made;

    for (const Piece& one : pieces)
        made.push_back(Value{Object{{"at", Value{spelled(one.at)}},
                                    {"size", Value{static_cast<std::int64_t>(one.size)}},
                                    {"changed", Value{static_cast<std::int64_t>(one.changed.time_since_epoch().count())}},
                                    {"folder", Value{one.folder}}}});

    return Value{std::move(made)};
}

// The pieces of a copy read back, or nothing when any of them is incomplete: a copy whose pieces
// are not known in full must not be taken for an unchanged one.
std::optional<Inventory> pieces_from(const Value* one) {
    if (one == nullptr || one->array() == nullptr) return std::nullopt;

    Inventory made;

    for (const Value& piece : *one->array()) {
        const std::string* at = member_text(piece, "at");
        const std::optional<std::int64_t> size = number_of(piece, "size");
        const std::optional<std::int64_t> changed = number_of(piece, "changed");

        if (at == nullptr || !size || !changed || *size < 0) return std::nullopt;

        made.push_back(Piece{at->empty() ? stdfs::path{} : unspelled(*at), static_cast<std::uintmax_t>(*size),
                             std::chrono::sys_seconds{std::chrono::seconds{*changed}}, flag_of(piece, "folder")});
    }

    return made;
}

// The trace of what a step left on the disk, added to the step's record as "left" when the step
// has one: the size and the write time of the file, so that an undo can tell whether it changed.
Value traced(Object made, const std::optional<Trace>& trace) {
    if (trace) made.push_back(Member{"left", trace_value(*trace)});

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

    // Brought in from outside the library: from where (an absolute path, which means something
    // only on the computer that dropped it in, since the history travels with the disk), to where,
    // whether the source went away (F6) or stayed (F5), and, when known, the folder it was dropped
    // from, under which undoing may make again the folders F6 removed.
    Value operator()(const Brought& one) const {
        Object made{{"kind", Value{"brought"}},
                    {"origin", Value{spelled(one.origin)}},
                    {"at", Value{spelled(one.at)}},
                    {"moved", Value{one.moved}}};

        if (!one.home.empty()) made.push_back(Member{"home", Value{spelled(one.home)}});

        return traced(std::move(made), one.trace);
    }

    // Gone back outside, where a drop-in took it from: from where in the library, to where (an
    // absolute path), and the folder under which folders were made again.
    Value operator()(const Returned& one) const {
        return traced(Object{{"kind", Value{"returned"}},
                             {"at", Value{spelled(one.at)}},
                             {"origin", Value{spelled(one.origin)}},
                             {"home", Value{spelled(one.home)}}},
                      one.trace);
    }

    // An approval: the print of the item's principal file, where the item stood, and the approval in
    // force before and after the step (absent when there was none).
    Value operator()(const Approved& one) const {
        Object made{{"kind", Value{"approved"}}, {"print", Value{one.print}}, {"at", Value{spelled(one.at)}}};

        if (one.before) made.push_back(Member{"before", approval_value(*one.before)});

        if (one.after) made.push_back(Member{"after", approval_value(*one.after)});

        return Value{std::move(made)};
    }

    // A copy made from the panels (F5, or unpacking an archive): from where, to where, both
    // absolute, the pieces it left there and whether it replaced what stood at its place.
    Value operator()(const Copied& one) const {
        return Value{Object{{"kind", Value{"copied"}},
                            {"origin", Value{spelled(one.origin)}},
                            {"at", Value{spelled(one.at)}},
                            {"pieces", pieces_value(one.pieces)},
                            {"replaced", Value{one.replaced}}}};
    }

    // A copy taken away again by an undo: where it stood, where it had been copied from, the
    // pieces it had, so that a redo copies it once more, and whether it had replaced something.
    Value operator()(const Erased& one) const {
        return Value{Object{{"kind", Value{"erased"}},
                            {"at", Value{spelled(one.at)}},
                            {"origin", Value{spelled(one.origin)}},
                            {"pieces", pieces_value(one.pieces)},
                            {"replaced", Value{one.replaced}}}};
    }

    // A time, the permissions or the attributes changed from Info: where, which of them, and the
    // value before and after as numbers.
    Value operator()(const Altered& one) const {
        return Value{Object{{"kind", Value{"altered"}},
                            {"at", Value{spelled(one.at)}},
                            {"facet", Value{std::string{word(facets, one.facet)}}},
                            {"before", Value{one.before}},
                            {"after", Value{one.after}}}};
    }
};

// The trace from a step's record. A record without one (an older history, a folder) or with a
// broken one has none: the trace only warns, so it never makes a step unreadable.
std::optional<Trace> trace_of(const Value& one) {
    const Value* left = talcite::json::member(one, "left");

    if (left == nullptr) return std::nullopt;

    return trace_from(*left);
}

// A step read back from its JSON record, or nothing when the record is incomplete or of an unknown
// kind.
std::optional<Step> stepped(const Value& one) {
    const std::string* kind = member_text(one, "kind");

    if (kind == nullptr) return std::nullopt;

    const auto path_of = [&one](std::string_view name) -> std::optional<stdfs::path> {
        const std::string* got = member_text(one, name);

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

        if (origin && at) return Brought{*origin, *at, flag_of(one, "moved"), trace_of(one), path_of("home").value_or(stdfs::path{})};
    } else if (*kind == "returned") {
        const auto at = path_of("at");
        const auto origin = path_of("origin");
        const auto home = path_of("home");

        if (at && origin && home) return Returned{*at, *origin, *home, trace_of(one)};
    } else if (*kind == "approved") {
        const std::string* print = member_text(one, "print");
        const auto at = path_of("at");

        if (print == nullptr || print->empty() || !at) return std::nullopt;

        Approved made{*print, *at, std::nullopt, std::nullopt};

        // An approval that is there but cannot be read makes the step unreadable: taking it for
        // "none" would undo into a wrong state.
        if (const Value* before = talcite::json::member(one, "before")) {
            made.before = approval_from(*before);

            if (!made.before) return std::nullopt;
        }

        if (const Value* after = talcite::json::member(one, "after")) {
            made.after = approval_from(*after);

            if (!made.after) return std::nullopt;
        }

        return made;
    } else if (*kind == "copied") {
        const auto origin = path_of("origin");
        const auto at = path_of("at");
        std::optional<Inventory> pieces = pieces_from(talcite::json::member(one, "pieces"));

        if (origin && at && pieces) return Copied{*origin, *at, std::move(*pieces), flag_of(one, "replaced")};
    } else if (*kind == "erased") {
        const auto at = path_of("at");
        const auto origin = path_of("origin");
        std::optional<Inventory> pieces = pieces_from(talcite::json::member(one, "pieces"));

        if (at && origin && pieces) return Erased{*at, *origin, std::move(*pieces), flag_of(one, "replaced")};
    } else if (*kind == "altered") {
        const auto at = path_of("at");
        const std::string* facet = member_text(one, "facet");
        const std::optional<std::int64_t> before = number_of(one, "before");
        const std::optional<std::int64_t> after = number_of(one, "after");

        if (at && facet != nullptr && before && after) {
            if (const std::optional<Facet> which = unword(facets, *facet)) return Altered{*at, *which, *before, *after};
        }
    } else if (*kind == "seen") {
        const std::string* how = member_text(one, "how");
        const auto at = path_of("at");

        if (how != nullptr && at) {
            if (const std::optional<Noticed> noticed = unword(notices, *how)) return Seen{*noticed, *at};
        }
    }

    return std::nullopt;
}

// A missed item as a JSON record: where, why it was missed and, when the system gave one, its own
// words ("detail"), which an entry from before them lacks.
Value missed_value(const Missed& one) {
    Object made{{"at", Value{spelled(one.at)}}, {"why", Value{std::string{word(amisses, one.why)}}}};

    if (!one.detail.empty()) made.push_back(Member{"detail", Value{one.detail}});

    return Value{std::move(made)};
}

// A missed item read back from its JSON record, or nothing when the record is incomplete.
std::optional<Missed> missed_of(const Value& one) {
    const std::string* at = member_text(one, "at");
    const std::string* why = member_text(one, "why");
    const std::string* detail = member_text(one, "detail");

    if (at == nullptr || at->empty() || why == nullptr) return std::nullopt;

    const std::optional<Amiss> told = unword(amisses, *why);

    if (!told) return std::nullopt;

    return Missed{unspelled(*at), *told, detail != nullptr ? *detail : std::string{}};
}

// The start of an item: a step number, in ascending order. A start equal to the number of steps is
// allowed in the journal (the item has started and its first step has not arrived yet), but nothing
// beyond.
std::optional<std::size_t> started_at(const Value& one, std::size_t steps) {
    const std::int64_t* got = one.integer();

    if (got == nullptr || *got < 0 || static_cast<std::size_t>(*got) > steps) return std::nullopt;

    return static_cast<std::size_t>(*got);
}

// The boundaries of the items: the first one is zero, every next one lies past the previous one.
bool follows(const std::vector<std::size_t>& starts, std::size_t next) {
    return starts.empty() ? next == 0 : next > starts.back();
}

// An intent as JSON: its step, and when they apply, whether it was idle already when written,
// whether something stood at its target then, and the trace of the file it is about to change.
Value intent_value(const Intent& one) {
    Value made = std::visit(Encoder{}, one.step);

    Object& members = *made.object();

    if (one.idle) members.push_back(Member{"idle", Value{true}});

    if (one.stood) members.push_back(Member{"stood", Value{true}});

    if (one.before) members.push_back(Member{"before", trace_value(*one.before)});

    return made;
}

// An intent read back from its JSON form, or nothing when its step does not read.
std::optional<Intent> intent_of(const Value& one) {
    std::optional<Step> step = stepped(one);

    if (!step) return std::nullopt;

    Intent made{std::move(*step), flag_of(one, "idle"), flag_of(one, "stood"), std::nullopt};

    if (const Value* before = talcite::json::member(one, "before"); before != nullptr) made.before = trace_from(*before);

    return made;
}

// The address of a step in a record: its placement and its number within the placement.
Object addressed(Address where) {
    return Object{{"p", Value{static_cast<std::int64_t>(where.placement)}}, {"s", Value{static_cast<std::int64_t>(where.step)}}};
}

// The address from a record, or nothing when it is missing or negative.
std::optional<Address> address_of(const Value& one) {
    const std::optional<std::int64_t> placement = number_of(one, "p");
    const std::optional<std::int64_t> step = number_of(one, "s");

    if (!placement || !step || *placement < 0 || *step < 0) return std::nullopt;

    return Address{static_cast<std::size_t>(*placement), static_cast<std::size_t>(*step)};
}

// One journal record: the separator, then the sequence number with the value of the given kind.
talcite::Bytes record(const codecs::Json& codec, std::size_t at, std::string_view kind, Value what) {
    talcite::Bytes made{separator};

    const talcite::Bytes one = coded(codec, Value{Object{{"at", Value{static_cast<std::int64_t>(at)}}, {std::string{kind}, std::move(what)}}});

    made.insert(made.end(), one.begin(), one.end());

    return made;
}

// The records of a journal, decoded, up to the first one that does not decode.
std::vector<Value> records(const codecs::Json& codec, const talcite::Bytes& bytes) {
    std::vector<Value> made;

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

        try {
            made.push_back(codec.decoded(one));
        } catch (const std::exception&) {
            break;
        }
    }

    return made;
}

// The old journal: steps, item boundaries and missed items, each numbered within its own kind.
void journaled_old(Entry& entry, const std::vector<Value>& all) {
    for (const Value& told : all) {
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

            const std::optional<std::size_t> got = started_at(*start, entry.steps.size());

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

// The plan record: placements, each a list of intents. Nothing when any intent does not read.
std::optional<std::vector<std::vector<Intent>>> plan_of(const Value& one) {
    const Array* placements = one.array();

    if (placements == nullptr) return std::nullopt;

    std::vector<std::vector<Intent>> made;

    for (const Value& placement : *placements) {
        const Array* steps = placement.array();

        if (steps == nullptr) return std::nullopt;

        std::vector<Intent>& mine = made.emplace_back();

        for (const Value& step : *steps) {
            std::optional<Intent> got = intent_of(step);

            if (!got) return std::nullopt;

            mine.push_back(std::move(*got));
        }
    }

    return made;
}

// Whether the address names a planned step or one already added.
bool known(const Journal& journal, Address where) {
    if (where.placement < journal.planned.size() && where.step < journal.planned[where.placement].size()) return true;

    return journal.added.contains(where);
}

// Applies one record of the new journal; false ends the reading.
bool applied(Journal& into, const Value& told) {
    if (const Value* start = talcite::json::member(told, "start"); start != nullptr) {
        const std::int64_t* got = start->integer();

        if (got == nullptr || *got < 0 || static_cast<std::size_t>(*got) >= into.planned.size()) return false;

        into.started.push_back(static_cast<std::size_t>(*got));

        return true;
    }

    if (const Value* done = talcite::json::member(told, "done"); done != nullptr) {
        const std::optional<Address> where = address_of(*done);
        const Value* step = talcite::json::member(*done, "step");
        const std::optional<Step> made = step != nullptr ? stepped(*step) : std::nullopt;

        if (!where || !made || !known(into, *where)) return false;

        into.outcomes[*where] = Outcome{Result::done, *made, {}};

        return true;
    }

    if (const Value* idle = talcite::json::member(told, "idle"); idle != nullptr) {
        const std::optional<Address> where = address_of(*idle);

        if (!where || !known(into, *where)) return false;

        into.outcomes[*where] = Outcome{Result::idle, {}, {}};

        return true;
    }

    if (const Value* missed = talcite::json::member(told, "missed"); missed != nullptr) {
        const std::optional<Address> where = address_of(*missed);
        const std::optional<Missed> why = missed_of(*missed);

        if (!where || !why || !known(into, *where)) return false;

        into.outcomes[*where] = Outcome{Result::missed, {}, *why};

        return true;
    }

    if (const Value* added = talcite::json::member(told, "added"); added != nullptr) {
        const std::optional<Address> where = address_of(*added);
        const Value* step = talcite::json::member(*added, "step");
        std::optional<Intent> intent = step != nullptr ? intent_of(*step) : std::nullopt;

        if (!where || !intent || where->placement >= into.planned.size() || known(into, *where)) return false;

        into.added.emplace(*where, std::move(*intent));

        return true;
    }

    return talcite::json::member(told, "alive") != nullptr;
}

// Whether anything stands at the path, without following a link.
bool stands(const stdfs::path& where) {
    std::error_code why;

    return stdfs::exists(stdfs::symlink_status(where, why));
}

// Where the result of a step lies on the disk, absolute: in the library, or, for a thing gone back,
// where it came from; empty for a step that leaves nothing behind.
stdfs::path landed(const stdfs::path& root, const Step& step) {
    if (const auto* one = std::get_if<Made>(&step)) return root / one->at;
    if (const auto* one = std::get_if<Moved>(&step)) return root / one->to;
    if (const auto* one = std::get_if<Wrote>(&step)) return root / one->at;
    if (const auto* one = std::get_if<Brought>(&step)) return root / one->at;
    if (const auto* one = std::get_if<Returned>(&step)) return one->origin;
    if (const auto* one = std::get_if<Copied>(&step)) return root / one->at;
    if (const auto* one = std::get_if<Altered>(&step)) return root / one->at;

    return {};
}

}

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

// The path back from its spelling in the history; the reverse of `spelled`, so on Windows with
// the system's backslashes again: the path is shown to the person (a return stopped at a changed
// file names it) and compared as text, as every other path of the program.
stdfs::path unspelled(const std::string& said) { return talcite::fs::restored(said).make_preferred(); }

// The path relative to the root, as long as it lies under the root; otherwise empty, since the
// history records nothing outside the library.
stdfs::path relative_to(const stdfs::path& root, const stdfs::path& where) { return twa::inside(where, root).value_or(stdfs::path{}); }

// A JSON value encoded for a file, with a closing newline.
talcite::Bytes coded(const codecs::Json& codec, const talcite::json::Value& value) {
    talcite::Bytes made = codec.encoded(value);

    made.push_back(std::byte{'\n'});

    return made;
}

// The text of a member, or `nullptr` when it is missing or not a string.
const std::string* member_text(const talcite::json::Value& one, std::string_view name) {
    const talcite::json::Value* got = talcite::json::member(one, name);

    if (got == nullptr) return nullptr;

    const std::string* made = got->string();

    return made;
}

// The integer value of a member, or nothing when it is missing or not an integer.
std::optional<std::int64_t> number_of(const talcite::json::Value& one, std::string_view name) {
    const talcite::json::Value* got = talcite::json::member(one, name);

    if (got == nullptr || got->integer() == nullptr) return std::nullopt;

    return *got->integer();
}

// The value of a boolean member; missing or of another type counts as false.
bool flag_of(const talcite::json::Value& one, std::string_view name) {
    const talcite::json::Value* got = talcite::json::member(one, name);

    return got != nullptr && got->boolean() != nullptr && *got->boolean();
}

// An entry as JSON. The missed items, the number of the reverted entry and an ending other than
// done appear in the file only when there are any, so an entry without them reads the same as
// before.
talcite::json::Value written(const Entry& one) {
    Array steps;

    for (const Step& step : one.steps) steps.push_back(std::visit(Encoder{}, step));

    Object made{
        {"version", talcite::json::Value{version}},
        {"number", talcite::json::Value{static_cast<std::int64_t>(one.number)}},
        {"when", talcite::json::Value{static_cast<std::int64_t>(one.when.time_since_epoch().count())}},
        {"cause", talcite::json::Value{std::string{word(causes, one.cause)}}},
        {"finished", talcite::json::Value{one.finished}},
        {"steps", talcite::json::Value{std::move(steps)}},
    };

    if (!one.missed.empty()) {
        Array missed;

        for (const Missed& miss : one.missed) missed.push_back(missed_value(miss));

        made.push_back(Member{"missed", talcite::json::Value{std::move(missed)}});
    }

    if (one.reverts) made.push_back(Member{"reverts", talcite::json::Value{static_cast<std::int64_t>(*one.reverts)}});

    if (!one.starts.empty()) {
        Array starts;

        for (const std::size_t start : one.starts) starts.push_back(talcite::json::Value{static_cast<std::int64_t>(start)});

        made.push_back(Member{"starts", talcite::json::Value{std::move(starts)}});
    }

    if (one.finished && one.ended != Ended::done) made.push_back(Member{"ended", talcite::json::Value{std::string{word(endings, one.ended)}}});

    return talcite::json::Value{std::move(made)};
}

// Reads an entry. An entry that cannot be read in full is not an entry: a step lost on reading
// would change what an undo does to the disk. An unknown ending counts as done, because the ending
// only tells the person what happened and never changes what an undo does.
std::optional<Entry> read_entry(const talcite::json::Value& one) {
    const std::optional<std::int64_t> number = number_of(one, "number");
    const std::optional<std::int64_t> when = number_of(one, "when");
    const std::string* cause = member_text(one, "cause");
    const talcite::json::Value* steps = talcite::json::member(one, "steps");

    if (!number || *number <= 0 || !when || cause == nullptr || steps == nullptr || steps->array() == nullptr)
        return std::nullopt;

    const std::optional<Cause> why = unword(causes, *cause);

    if (!why) return std::nullopt;

    Entry made;
    made.number = static_cast<std::uint64_t>(*number);
    made.when = std::chrono::sys_seconds{std::chrono::seconds{*when}};
    made.cause = *why;
    made.finished = flag_of(one, "finished");

    for (const talcite::json::Value& step : *steps->array()) {
        const std::optional<Step> got = stepped(step);

        if (!got) return std::nullopt;

        made.steps.push_back(*got);
    }

    if (const talcite::json::Value* missed = talcite::json::member(one, "missed"); missed != nullptr) {
        if (missed->array() == nullptr) return std::nullopt;

        for (const talcite::json::Value& miss : *missed->array()) {
            const std::optional<Missed> got = missed_of(miss);

            if (!got) return std::nullopt;

            made.missed.push_back(*got);
        }
    }

    if (const talcite::json::Value* starts = talcite::json::member(one, "starts"); starts != nullptr) {
        if (starts->array() == nullptr) return std::nullopt;

        for (const talcite::json::Value& start : *starts->array()) {
            const std::optional<std::size_t> got = started_at(start, made.steps.size());

            if (!got || !follows(made.starts, *got)) return std::nullopt;

            made.starts.push_back(*got);
        }
    }

    if (talcite::json::member(one, "reverts") != nullptr) {
        const std::optional<std::int64_t> reverts = number_of(one, "reverts");

        if (!reverts || *reverts <= 0) return std::nullopt;

        made.reverts = static_cast<std::uint64_t>(*reverts);
    }

    if (const std::string* ended = member_text(one, "ended"); ended != nullptr)
        made.ended = unword(endings, *ended).value_or(Ended::done);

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

// The size and write time of the file at the path; nothing for a folder, a link, a missing file or
// a failed read.
std::optional<Trace> traced_at(const stdfs::path& where) {
    std::error_code why;

    if (!stdfs::is_regular_file(stdfs::symlink_status(where, why))) return std::nullopt;

    const std::uintmax_t size = stdfs::file_size(where, why);

    if (why) return std::nullopt;

    const stdfs::file_time_type written = stdfs::last_write_time(where, why);

    if (why) return std::nullopt;

    return Trace{size, clocked(written)};
}

// The step as the entry keeps it: a move, a bringing in and a write carry the trace of the file
// they left at `where`, so that undoing later can tell whether someone changed it since.
Step left(Step step, const stdfs::path& where) {
    std::visit(
        [&where](auto& one) {
            if constexpr (requires { one.trace; }) one.trace = traced_at(where);
        },
        step);

    return step;
}

// The first record of a journal: the intents of every placement.
talcite::Bytes planned_record(const codecs::Json& codec, std::size_t at, const std::vector<std::vector<Intent>>& planned) {
    Array placements;

    for (const std::vector<Intent>& one : planned) {
        Array steps;

        for (const Intent& intent : one) steps.push_back(intent_value(intent));

        placements.push_back(talcite::json::Value{std::move(steps)});
    }

    return record(codec, at, "plan", talcite::json::Value{std::move(placements)});
}

// A placement has started.
talcite::Bytes started_record(const codecs::Json& codec, std::size_t at, std::size_t placement) {
    return record(codec, at, "start", talcite::json::Value{static_cast<std::int64_t>(placement)});
}

// An intent done, with the step as it went into the entry.
talcite::Bytes done_record(const codecs::Json& codec, std::size_t at, Address where, const Step& made) {
    Object what = addressed(where);

    what.push_back(Member{"step", std::visit(Encoder{}, made)});

    return record(codec, at, "done", talcite::json::Value{std::move(what)});
}

// An intent that turned out to need nothing.
talcite::Bytes idle_record(const codecs::Json& codec, std::size_t at, Address where) {
    return record(codec, at, "idle", talcite::json::Value{addressed(where)});
}

// An intent missed, with the place and the reason.
talcite::Bytes missed_record(const codecs::Json& codec, std::size_t at, Address where, const Missed& why) {
    Object what = addressed(where);

    what.push_back(Member{"at", talcite::json::Value{spelled(why.at)}});
    what.push_back(Member{"why", talcite::json::Value{std::string{word(amisses, why.why)}}});

    if (!why.detail.empty()) what.push_back(Member{"detail", talcite::json::Value{why.detail}});

    return record(codec, at, "missed", talcite::json::Value{std::move(what)});
}

// An intent found during the run, at its address after the placement's planned steps.
talcite::Bytes added_record(const codecs::Json& codec, std::size_t at, Address where, const Intent& intent) {
    Object what = addressed(where);

    what.push_back(Member{"step", intent_value(intent)});

    return record(codec, at, "added", talcite::json::Value{std::move(what)});
}

// A sign that the execution is alive, written when nothing else has been for a while.
talcite::Bytes alive_record(const codecs::Json& codec, std::size_t at) { return record(codec, at, "alive", talcite::json::Value{true}); }

// Reads a journal into `into`, whose head is the entry file already read. A journal that starts
// with the plan is the new kind; any other is the old one, which only appends to the head's steps.
void journaled(Journal& into, const codecs::Json& codec, const talcite::Bytes& bytes) {
    const std::vector<talcite::json::Value> all = records(codec, bytes);

    const talcite::json::Value* plan = all.empty() ? nullptr : talcite::json::member(all.front(), "plan");

    if (plan == nullptr || number_of(all.front(), "at") != 0) {
        into.legacy = true;

        journaled_old(into.head, all);

        return;
    }

    std::optional<std::vector<std::vector<Intent>>> planned = plan_of(*plan);

    if (!planned) {
        into.legacy = true;

        return;
    }

    into.legacy = false;
    into.planned = std::move(*planned);
    into.next = 1;

    for (std::size_t at = 1; at < all.size(); ++at) {
        if (number_of(all[at], "at") != static_cast<std::int64_t>(at)) return;

        if (!applied(into, all[at])) return;

        into.next = at + 1;
    }
}

// The intent of a step, with what stands on the disk where the step will act, read when the plan
// goes into the journal. A folder that already stands makes its creation idle: the folder is not
// ours, and undoing must never throw it away. A target taken by something else (a move, a file
// brought in or sent back out, a folder in place of a file) is marked, so that settling never takes
// that thing for the step's work; a rename that only changes the case of a name meets its own
// source there and is not marked. An NFO that stands is going to be completed, so the intent
// carries its trace, and one that does not stand is written fresh. A copy from the panels whose
// place is taken (it replaces) is marked as well, and so is a change from Info whose new value the
// thing has already.
Intent intended(const stdfs::path& root, Step step) {
    std::error_code why;

    Intent made{std::move(step), false, false, std::nullopt};

    if (auto* one = std::get_if<Made>(&made.step)) {
        const stdfs::file_status told = stdfs::symlink_status(root / one->at, why);

        made.idle = stdfs::is_directory(told);
        made.stood = stdfs::exists(told) && !made.idle;
    } else if (auto* one = std::get_if<Moved>(&made.step)) {
        made.stood = stands(root / one->to) && !stdfs::equivalent(root / one->from, root / one->to, why);
    } else if (auto* one = std::get_if<Brought>(&made.step)) {
        made.stood = stands(root / one->at);
    } else if (auto* one = std::get_if<Returned>(&made.step)) {
        made.stood = stands(one->origin);
    } else if (auto* one = std::get_if<Wrote>(&made.step)) {
        made.stood = stands(root / one->at);
        made.before = traced_at(root / one->at);
        one->fresh = !made.stood;
    } else if (auto* one = std::get_if<Copied>(&made.step)) {
        made.stood = stands(root / one->at);
    } else if (auto* one = std::get_if<Altered>(&made.step)) {
        const std::optional<std::int64_t> now = facet_at(root / one->at, one->facet);

        made.stood = now && alike(one->facet, *now, one->after);
    }

    return made;
}

// Whether an intent without an outcome came about, judged by what its kind leaves behind and was
// not there before it. A folder: it stands. A move, also into the trash: the source is gone and the
// target stands. A new NFO: it stands; a completed one: the earlier version lies in `kept/` and the
// file is no longer the one from before. Something brought in: it stands, because talcite never
// leaves half a copy under the target's name; something gone back outside: it is gone from the
// library and stands where it came from. A target that was taken when the intent was written
// cannot tell the step's work from what stood there, so such an intent never counts as done; nor
// does an approval, which leaves nothing on the disk, so the person approves that item again. A
// copy from the panels: it stands, as anything brought in; a copy taken away again: it is gone; a
// change from Info: the thing has the new value.
bool resolved(const stdfs::path& root, std::uint64_t number, const Intent& intent) {
    const stdfs::path den = den_of(root);
    const stdfs::path entry = stdfs::path{std::to_string(number)};

    if (const auto* one = std::get_if<Made>(&intent.step)) {
        std::error_code why;

        return !intent.stood && stdfs::is_directory(stdfs::symlink_status(root / one->at, why));
    }

    if (const auto* one = std::get_if<Moved>(&intent.step))
        return !intent.stood && !stands(root / one->from) && stands(root / one->to);

    if (const auto* one = std::get_if<Trashed>(&intent.step))
        return !stands(root / one->from) && stands(den / "trash" / entry / one->from);

    if (const auto* one = std::get_if<Wrote>(&intent.step)) {
        if (one->fresh) return stands(root / one->at);

        if (!stands(den / "kept" / entry / one->at)) return false;

        const std::optional<Trace> now = traced_at(root / one->at);

        return now && (!intent.before || now->size != intent.before->size || !simultaneous(now->changed, intent.before->changed));
    }

    if (const auto* one = std::get_if<Brought>(&intent.step)) return !intent.stood && stands(root / one->at);

    if (const auto* one = std::get_if<Returned>(&intent.step)) return !intent.stood && !stands(root / one->at) && stands(one->origin);

    if (const auto* one = std::get_if<Copied>(&intent.step)) return !intent.stood && stands(root / one->at);

    if (const auto* one = std::get_if<Erased>(&intent.step)) return !stands(root / one->at);

    if (const auto* one = std::get_if<Altered>(&intent.step)) {
        const std::optional<std::int64_t> now = facet_at(root / one->at, one->facet);

        return !intent.stood && now && alike(one->facet, *now, one->after);
    }

    return false;
}

// The entry an open journal stands for. Placements in order; within one, the planned steps and then
// those added during the run, each as its outcome says: done goes into the entry, missed into the
// missed items, idle nowhere. An intent without an outcome is settled by `how`: `known` takes it as
// not done (an execution closing its own entry knows what it did not reach), `started` asks the
// disk for the placements that started (an execution cut off in the middle of a step), and `all`
// asks it for every placement (a crash, after which any tail of the records may be missing, even
// a start). Asking costs nothing on the disk, and an intent written for a free place never takes a
// stranger's thing for its own. A placement that gives no step is not a placement of the entry.
Entry settled(const Journal& journal, const stdfs::path& root, Settling how) {
    Entry made = journal.head;

    if (journal.legacy) return made;

    made.steps.clear();
    made.missed.clear();
    made.starts.clear();

    const std::set<std::size_t> started(journal.started.begin(), journal.started.end());

    for (std::size_t placement = 0; placement < journal.planned.size(); ++placement) {
        const bool asked = how == Settling::all || (how == Settling::started && started.contains(placement));

        std::vector<std::pair<Address, const Intent*>> steps;

        for (std::size_t step = 0; step < journal.planned[placement].size(); ++step)
            steps.emplace_back(Address{placement, step}, &journal.planned[placement][step]);

        for (auto at = journal.added.lower_bound(Address{placement, 0}); at != journal.added.end() && at->first.placement == placement; ++at)
            steps.emplace_back(at->first, &at->second);

        const std::size_t begin = made.steps.size();

        for (const auto& [where, intent] : steps) {
            if (const auto found = journal.outcomes.find(where); found != journal.outcomes.end()) {
                if (found->second.result == Result::done) made.steps.push_back(found->second.step);
                else if (found->second.result == Result::missed) made.missed.push_back(found->second.missed);

                continue;
            }

            if (intent->idle || !asked) continue;

            if (resolved(root, made.number, *intent)) made.steps.push_back(left(intent->step, landed(root, intent->step)));
        }

        if (made.steps.size() > begin) made.starts.push_back(begin);
    }

    return made;
}

// The paths in the library an entry touched, relative to the root: what it created, moved away and
// moved to, wrote, sent to the trash, brought in and sent back out. Places inside `.twa` (the
// trash, kept versions) are not part of the library and stay out, and so is where a thing went back
// to.
std::vector<stdfs::path> touched_by(const Entry& entry) {
    std::set<stdfs::path> made;

    const auto add = [&made](const stdfs::path& one) {
        const stdfs::path normal = one.lexically_normal();

        if (!normal.empty() && !inside_den(normal)) made.insert(normal);
    };

    for (const Step& step : entry.steps) {
        if (const auto* one = std::get_if<Made>(&step)) add(one->at);
        if (const auto* one = std::get_if<Moved>(&step)) {
            add(one->from);
            add(one->to);
        }
        if (const auto* one = std::get_if<Wrote>(&step)) add(one->at);
        if (const auto* one = std::get_if<Trashed>(&step)) add(one->from);
        if (const auto* one = std::get_if<Brought>(&step)) add(one->at);
        if (const auto* one = std::get_if<Returned>(&step)) add(one->at);
        if (const auto* one = std::get_if<Copied>(&step)) add(one->at);
        if (const auto* one = std::get_if<Erased>(&step)) add(one->at);
        if (const auto* one = std::get_if<Altered>(&step)) add(one->at);
    }

    return {made.begin(), made.end()};
}

}
