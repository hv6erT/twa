#include "history.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>

#include "tal/bytes.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "library.hpp"
#include "moments.hpp"
#include "said.hpp"

namespace twa {

namespace {

// The version of the entries this twa writes; an entry of a later one is still read for what it
// holds of this one.
constexpr std::int64_t entry_version = 1;

// The folder of the history in `.twa`.
constexpr std::string_view history_name = "history";

// How many numbers past the largest one a writing tries before it gives up: as many twa as write
// the same library at once.
constexpr int most_tries = 64;

// The root of the library `place` lies in, as `finder` finds it; none outside a library.
tal::Task<std::optional<tal::Path>> root_of(ShelfFinder& finder, tal::Path place) {
    try {
        const std::optional<std::pair<tal::Path, Shelf>> found = co_await finder.of(std::move(place));

        if (found && found->second.found == Found::library) co_return found->first;
    } catch (const tal::Trouble&) {
    }

    co_return std::nullopt;
}

// The number of the entry named `name` ("00000042.json"), or none for another name.
std::optional<std::uint64_t> number_named(std::string_view name) {
    if (name.size() != 13 || name.substr(8) != ".json") return std::nullopt;

    std::uint64_t made = 0;
    const auto [end, fault] = std::from_chars(name.data(), name.data() + 8, made);

    if (fault != std::errc{} || end != name.data() + 8) return std::nullopt;

    return made;
}

// Whether `place` is on `files`.
tal::Task<bool> there(tal::Port<tal::fs::Files> files, tal::Path place) {
    try {
        const std::optional<tal::fs::Entry> found = co_await files->look(place);

        co_return found.has_value();
    } catch (const tal::Trouble&) {
        co_return false;
    }
}

// `one` with the place an EPUB is kept at in the trash relative to `root` (`kept_place`).
Alteration kept_alteration(Alteration one, const tal::Path& root) {
    if (one.package) one.package->kept = tal::Path::restored(kept_place(one.package->kept, root));

    if (one.comic)
        for (tal::Path* place : {&one.comic->kept, &one.comic->fresh}) *place = tal::Path::restored(kept_place(*place, root));

    return one;
}

// `one` with the place an EPUB is kept at in the trash under `root` again (`place_kept`).
Alteration alteration_kept(Alteration one, const tal::Path& root) {
    if (one.package) one.package->kept = place_kept(std::string{one.package->kept.stored()}, root);

    if (one.comic)
        for (tal::Path* place : {&one.comic->kept, &one.comic->fresh}) *place = place_kept(std::string{place->stored()}, root);

    return one;
}

}

// The folder of the history of the library at `root`: `.twa/history`.
tal::Path history_folder(const tal::Path& root) { return root / std::string{den} / std::string{history_name}; }

// The name of the file of the entry `number`: eight digits, ".json".
std::string entry_name(std::uint64_t number) {
    char made[32];

    (void)std::snprintf(made, sizeof made, "%08llu.json", static_cast<unsigned long long>(number));

    return made;
}

// `one` as its file keeps it: the version, its number, its time in milliseconds, what it did, the
// entry it reverts, and its steps as the journal keeps them, the places under `root` relative to
// it.
tal::json::Value entry_saved(const HistoryEntry& one, const tal::Path& root) {
    tal::json::Value made = tal::json::Value::object();
    tal::json::Value steps = tal::json::Value::array();

    for (const Operation::Trace& trace : one.steps) {
        tal::json::Value step = tal::json::Value::object();

        step.put("deed", std::string{deed_name(trace.deed)});
        step.put("from", kept_place(trace.from, root));
        step.put("to", kept_place(trace.to, root));
        step.put("kept", kept_place(trace.kept, root));

        if (trace.deed == Operation::Deed::altered || trace.deed == Operation::Deed::bound) {
            step.put("before", alteration_saved(kept_alteration(trace.before, root)));
            step.put("after", alteration_saved(kept_alteration(trace.after, root)));
        }

        steps.push(std::move(step));
    }

    made.put("version", entry_version);
    made.put("number", static_cast<std::int64_t>(one.number));
    made.put("when", static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(one.when.time_since_epoch()).count()));
    made.put("act", std::string{act_name(one.act)});

    if (one.reverts) made.put("reverts", static_cast<std::int64_t>(*one.reverts));

    made.put("steps", std::move(steps));

    return made;
}

// The entry `record` holds (`entry_saved`), its places under `root`; none for what is not one, or
// one with a step this twa does not know.
std::optional<HistoryEntry> entry_read(const tal::json::Value& record, const tal::Path& root) {
    if (record.kind() != tal::json::Kind::object) return std::nullopt;

    const tal::json::Value* number = record.find("number");
    const tal::json::Value* when = record.find("when");
    const tal::json::Value* act = record.find("act");
    const tal::json::Value* steps = record.find("steps");

    if (number == nullptr || number->kind() != tal::json::Kind::integer || number->integer() < 0 || when == nullptr || when->kind() != tal::json::Kind::integer || act == nullptr ||
        act->kind() != tal::json::Kind::string || steps == nullptr || steps->kind() != tal::json::Kind::array)
        return std::nullopt;

    const std::optional<Journal::Act> done = act_named(act->string());

    if (!done) return std::nullopt;

    HistoryEntry made;

    const std::optional<std::chrono::system_clock::time_point> moment = moment_of(std::chrono::milliseconds{when->integer()});

    if (!moment) return std::nullopt;

    made.number = static_cast<std::uint64_t>(number->integer());
    made.when = *moment;
    made.act = *done;

    if (const tal::json::Value* reverts = record.find("reverts"); reverts != nullptr && reverts->kind() == tal::json::Kind::integer && reverts->integer() >= 0)
        made.reverts = static_cast<std::uint64_t>(reverts->integer());

    for (std::size_t at = 0; at < steps->size(); ++at) {
        const tal::json::Value& step = steps->at(at);
        const tal::json::Value* deed = step.kind() == tal::json::Kind::object ? step.find("deed") : nullptr;
        const std::optional<Operation::Deed> kind = deed != nullptr && deed->kind() == tal::json::Kind::string ? deed_named(deed->string()) : std::nullopt;

        if (!kind) return std::nullopt;

        const auto text = [&step](std::string_view name) {
            const tal::json::Value* found = step.find(name);

            return found != nullptr && found->kind() == tal::json::Kind::string ? found->string() : std::string{};
        };

        made.steps.push_back(Operation::Trace{*kind, place_kept(text("from"), root), place_kept(text("to"), root), place_kept(text("kept"), root),
                                              alteration_kept(alteration_read(step.find("before")), root), alteration_kept(alteration_read(step.find("after")), root)});
    }

    return made;
}

// Writes `entry` into the history of the library at `root` of `files` under the number after the
// largest there, its file made only when it is not there yet, so that twa on other computers
// writing at once never take one number twice: a number taken meanwhile goes to the next. The
// number it got.
tal::Task<std::uint64_t> chronicled(tal::Port<tal::fs::Files> files, tal::Path root, HistoryEntry entry) {
    const tal::Path folder = history_folder(root);
    std::uint64_t largest = 0;

    co_await files->make(folder);

    std::vector<tal::fs::Entry> listed;

    try {
        listed = co_await files->list(folder);
    } catch (const tal::Trouble&) {
    }

    for (const tal::fs::Entry& one : listed)
        if (const std::optional<std::uint64_t> number = number_named(one.where.name())) largest = std::max(largest, *number);

    for (int tries = 0; tries < most_tries; ++tries) {
        entry.number = largest + 1 + static_cast<std::uint64_t>(tries);

        const tal::Path file = folder / entry_name(entry.number);
        std::optional<tal::fs::File> out;

        try {
            out = co_await files->open(file, tal::fs::Mode::exclusive);
        } catch (const tal::Trouble& why) {
            if (why.kind() != tal::Kind::exists) throw;
        }

        if (!out) continue;

        co_await out->write(0, tal::bytes(tal::json::written(entry_saved(entry, root), true)));
        co_await out->flush();
        out->close();

        co_return entry.number;
    }

    throw tal::Trouble{tal::Kind::exists, "No free number in the history of " + root.text() + "."};
}

// The entries of the history of the library at `root` of `files`, by their numbers; a file that is
// not an entry (cut short, of another kind) is passed. None without a history.
tal::Task<std::vector<HistoryEntry>> chronicle_of(tal::Port<tal::fs::Files> files, tal::Path root) {
    std::vector<HistoryEntry> made;
    std::vector<tal::fs::Entry> listed;

    try {
        const std::optional<tal::fs::Entry> there = co_await files->look(history_folder(root));

        if (!there) co_return made;

        listed = co_await files->list(history_folder(root));
    } catch (const tal::Trouble&) {
        co_return made;
    }

    for (const tal::fs::Entry& one : listed) {
        if (!number_named(one.where.name())) continue;

        std::optional<HistoryEntry> entry;

        try {
            const std::optional<tal::Bytes> bytes = co_await files->read(one.where);

            if (bytes) entry = entry_read(tal::json::parsed(tal::text::of(*bytes)), root);
        } catch (const tal::Trouble&) {
        }

        if (entry) made.push_back(std::move(*entry));
    }

    std::sort(made.begin(), made.end(), [](const HistoryEntry& one, const HistoryEntry& other) { return one.number < other.number; });

    co_return made;
}

// The numbers of the entries of `entries` that are undone: each one reverted by a later entry that
// is not undone itself (a revert reverted again is done once more), from the newest.
std::set<std::uint64_t> undone_in(const std::vector<HistoryEntry>& entries) {
    std::set<std::uint64_t> made;

    for (auto one = entries.rbegin(); one != entries.rend(); ++one)
        if (one->reverts && !made.contains(one->number)) made.insert(*one->reverts);

    return made;
}

// Why `entry` cannot be taken back on `files` as it is: the first of its steps whose files are not
// where it left them (a copy or a folder gone, a move whose place is gone or whose source is taken
// again, a file altered or given back from the trash gone, a file thrown into the library's trash
// no longer there, an empty file made gone or no longer empty, a link or a shortcut gone), or one
// erased for good. Empty when it can be.
tal::Task<std::string> unreversible(tal::Port<tal::fs::Files> files, HistoryEntry entry) {
    for (const Operation::Trace& step : entry.steps) {
        switch (step.deed) {
            case Operation::Deed::erased: co_return said::chronicle::erased(std::string{step.from.name()});
            case Operation::Deed::copied:
            case Operation::Deed::made: {
                const bool standing = co_await there(files, step.to);

                if (!standing) co_return said::chronicle::gone(step.to.text());

                break;
            }
            case Operation::Deed::moved: {
                const bool standing = co_await there(files, step.to);

                if (!standing) co_return said::chronicle::gone(step.to.text());

                const bool taken = co_await there(files, step.from);

                if (taken) co_return said::chronicle::taken(step.from.text());

                break;
            }
            case Operation::Deed::restored:
            case Operation::Deed::altered: {
                const bool standing = co_await there(files, step.deed == Operation::Deed::restored ? step.to : step.from);

                if (!standing) co_return said::chronicle::gone(step.from.text());

                // An EPUB written anew comes back from the trash.
                if (step.before.package) {
                    const bool kept = co_await there(files, step.before.package->kept);

                    if (!kept) co_return said::chronicle::trash_gone(std::string{step.from.name()});
                }

                break;
            }
            case Operation::Deed::bound: {
                const bool standing = co_await there(files, step.to);

                if (!standing) co_return said::chronicle::gone(step.to.text());

                if (step.kept.empty()) break;

                const bool kept = co_await there(files, step.kept);

                if (!kept) co_return said::chronicle::trash_gone(std::string{step.from.name()});

                break;
            }
            case Operation::Deed::linked:
            case Operation::Deed::shortcut: {
                const std::optional<tal::fs::Entry> made = co_await files->look(step.to);

                if (!made) co_return said::chronicle::gone(step.to.text());

                break;
            }
            case Operation::Deed::created: {
                const std::optional<tal::fs::Entry> made = co_await files->look(step.to);

                if (!made) co_return said::chronicle::gone(step.to.text());

                if (made->size > 0) co_return said::chronicle::filled(step.to.text());

                break;
            }
            case Operation::Deed::trashed: {
                if (step.kept.empty() || step.kept.text().find(std::string{den}) == std::string::npos) break;

                const bool kept = co_await there(files, step.kept);

                if (!kept) co_return said::chronicle::trash_gone(std::string{step.from.name()});

                break;
            }
        }
    }

    co_return std::string{};
}

// A chronicle of what twa does in libraries, on `files`, its entries stamped by `clock`.
Chronicle::Chronicle(tal::Port<tal::fs::Files> files, tal::Port<tal::Clock> clock) : files_(std::move(files)), clock_(std::move(clock)) {}

// Writes into the history of each library what `journal` notes from now on (`Noted`): its steps in
// a library, as an entry of it; an undo or a redo of the journal (`Replayed`) as an entry that
// reverts the last one written for that record in that library.
void Chronicle::follow(const std::shared_ptr<Journal>& journal) {
    heard_ = tal::Hooks{};

    if (journal == nullptr) return;

    heard_.add(journal->on<Noted>([this](Noted& what) {
        std::vector<Operation::Trace> traces;

        for (const Journal::Step& one : what.record.steps) traces.push_back(one.trace);

        if (!traces.empty()) queue(Job{what.record.id, what.record.act, std::move(traces), false});
    }));
    heard_.add(journal->on<Replayed>([this](Replayed& what) { queue(Job{what.record.id, what.record.act, what.traces, true}); }));
}

// Puts `job` after those waiting; they are written one after another (`drain`), in order.
void Chronicle::queue(Job job) {
    waiting_.push_back(std::move(job));

    if (draining_) return;

    draining_ = true;
    works_.run(drain());
}

// Writes the jobs waiting, the oldest first, until none is left; a job that fails is passed (the
// history is a record beside the journal, never what an undo needs).
tal::Task<void> Chronicle::drain() {
    while (!waiting_.empty()) {
        Job job = std::move(waiting_.front());

        waiting_.erase(waiting_.begin());

        try {
            co_await write(std::move(job));
        } catch (const tal::Trouble&) {
        }
    }

    draining_ = false;
}

// Writes `job`: its steps grouped by the library each one lies in (by where it went, else where it
// came from), one entry for each library, which for a replay reverts the entry written last for its
// record there. Steps outside every library go nowhere.
tal::Task<void> Chronicle::write(Job job) {
    std::vector<std::pair<tal::Path, std::vector<Operation::Trace>>> groups;
    ShelfFinder finder{files_};

    for (Operation::Trace& one : job.traces) {
        std::optional<tal::Path> root;

        if (!one.to.empty()) root = co_await root_of(finder, one.to.parent());

        if (!root && !one.from.empty()) root = co_await root_of(finder, one.from.parent());

        if (!root) continue;

        const auto found = std::find_if(groups.begin(), groups.end(), [&root](const auto& group) { return group.first.same(*root); });

        if (found != groups.end()) found->second.push_back(std::move(one));
        else groups.emplace_back(*root, std::vector<Operation::Trace>{std::move(one)});
    }

    for (auto& [root, traces] : groups) {
        const std::pair<std::uint64_t, std::string> key{job.id, root.text()};
        HistoryEntry entry{0, clock_->calendar(), job.act, std::move(traces), std::nullopt};

        if (job.replaying) {
            const auto latest = latest_.find(key);

            if (latest == latest_.end()) continue;

            entry.reverts = latest->second;
        }

        const std::uint64_t number = co_await chronicled(files_, root, std::move(entry));

        latest_[key] = number;
    }
}

}
