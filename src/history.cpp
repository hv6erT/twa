#include "twa/history.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "talcite/claim.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "twa/rewrite.hpp"
#include "twa/places.hpp"

#include "clocks.hpp"
#include "den.hpp"
#include "inventory.hpp"
#include "journal.hpp"
#include "pathtree.hpp"
#include "probes.hpp"

// The history of a library: its entries, how they are opened, written and closed, how an entry
// left behind by a crash gets closed by someone else, and what the history keeps beside them (the
// inventory, the trash and the kept versions).
//
// An entry being written has an owner: the execution that opened it holds a lock on
// .twa/locks/NNNNNNNN for as long as the entry is open. A process that dies gives its lock back by
// itself. A lock taken over a share does not always reach other computers, so the owner also keeps
// its journal growing (a sign of life every minute when nothing else was written), and an entry
// counts as abandoned only when its lock is free and its journal has stood still for ten minutes,
// measured by the clock of the file server: the moment comes from the change time of
// .twa/clock, written just before, so the clocks of the computers do not matter.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

constexpr std::string_view den = ".twa";

// How long a journal of an open entry may stand still before the entry counts as abandoned.
constexpr std::chrono::minutes silence{10};

// How often the owner of an open entry shows it is alive, when nothing else was written.
constexpr std::chrono::seconds beat{60};

// Outcomes go to the medium at the end of a placement, but not more often than this.
constexpr std::chrono::seconds spacing{1};

// How long the trash may wait between two sweeps when sweeping daily.
constexpr std::chrono::hours day{24};

// The folder of the entries.
stdfs::path history_of(const stdfs::path& root) { return den_of(root) / "history"; }

// The file of the entry with the given number.
stdfs::path entry_file(const stdfs::path& root, std::uint64_t number) { return history_of(root) / stdfs::path{file_of(number)}; }

// The journal of the entry with the given number, beside the entry file.
stdfs::path journal_file(const stdfs::path& root, std::uint64_t number) {
    return entry_file(root, number).replace_extension(".steps");
}

// The lock of the entry with the given number.
stdfs::path lock_file(const stdfs::path& root, std::uint64_t number) {
    return den_of(root) / "locks" / stdfs::path{file_of(number)}.replace_extension();
}

// The file of the library's inventory.
stdfs::path inventory_file(const stdfs::path& root) { return den_of(root) / "inventory.json"; }

// The numbers of the entries by file names, not by content: a damaged entry still holds its number,
// so a new one does not overwrite it. The names alone, without asking the disk about each file.
std::set<std::uint64_t> numbers(const stdfs::path& root) {
    std::set<std::uint64_t> made;

    std::error_code why;

    for (const auto& one : stdfs::directory_iterator{history_of(root), why})
        if (const std::optional<std::uint64_t> number = number_in(one.path())) made.insert(*number);

    return made;
}

// The same with the files' change times, each asked of the disk.
std::map<std::uint64_t, std::chrono::sys_seconds> numbered(const stdfs::path& root) {
    std::map<std::uint64_t, std::chrono::sys_seconds> made;

    std::error_code why;

    for (const auto& one : stdfs::directory_iterator{history_of(root), why}) {
        const std::optional<std::uint64_t> number = number_in(one.path());

        if (!number) continue;

        std::error_code bad;

        const auto touched = stdfs::last_write_time(one.path(), bad);

        made.emplace(*number, bad ? std::chrono::sys_seconds{} : clocked(touched));
    }

    return made;
}

// An entry file read as it lies, or nothing when it cannot be read or its number disagrees with its
// name, since undoing by the wrong number would reach into the wrong trash.
std::optional<Entry> header_at(const stdfs::path& root, const codecs::Json& codec, std::uint64_t number) {
    try {
        std::optional<Entry> got = read_entry(codec.decoded(slurped(entry_file(root, number))));

        if (got && got->number == number) return got;
    } catch (const std::exception&) {
    }

    return std::nullopt;
}

// An open entry as the journal beside its file tells it, so far.
Journal journal_at(const stdfs::path& root, const codecs::Json& codec, Entry head) {
    Journal made;
    made.head = std::move(head);

    std::error_code why;

    const stdfs::path journal = journal_file(root, made.head.number);

    if (stdfs::is_regular_file(journal, why)) {
        try {
            journaled(made, codec, slurped(journal));
        } catch (const std::exception&) {
        }
    }

    return made;
}

// The change time of a file on its own medium; nothing when it cannot be read.
std::optional<std::chrono::sys_seconds> changed_at(const stdfs::path& where) {
    std::error_code why;

    const auto touched = stdfs::last_write_time(where, why);

    if (why) return std::nullopt;

    return clocked(touched);
}

// The present moment by the clock of the medium the library lies on: .twa/clock is written and its
// change time read back. Without it (a medium that cannot be written) the clock of this computer
// stands in.
talcite::Promise<std::chrono::sys_seconds> server_now(stdfs::path root) {
    const stdfs::path clock = den_of(root) / "clock";

    try {
        co_await talcite::fs::write(clock, talcite::Bytes{std::byte{'\n'}});

        co_return co_await talcite::fs::modified(clock);
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }

    co_return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
}

// Whether the open entry has stood still long enough to count as abandoned: neither its journal
// nor, without a journal, its file has changed for `silence`.
bool quiet(const stdfs::path& root, std::uint64_t number, std::chrono::sys_seconds now) {
    std::optional<std::chrono::sys_seconds> last = changed_at(journal_file(root, number));

    if (!last) last = changed_at(entry_file(root, number));

    return !last || now - *last >= silence;
}

// Removes a file and lets go of any failure: what stays is only clutter, and the next recovery
// tries again.
talcite::Promise<void> shed(stdfs::path where) {
    return talcite::fs::erase(std::move(where)).recover([](const std::exception&) {});
}

// Removes the lock file of an entry, but only while holding the lock: a file someone holds would
// lose its meaning for them on POSIX, where a removed file stays locked for its holder alone.
talcite::Promise<void> unlocked(stdfs::path root, std::uint64_t number) {
    const stdfs::path where = lock_file(root, number);

    std::optional<talcite::Claim> held;

    try {
        held = co_await talcite::Claim::taken(where);
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
        co_return;
    }

    if (!held) co_return;

    co_await shed(where);
}

}

// The library's twa directory. The dot hides it from people and from Jellyfin, which skips dot
// directories by itself; Plex, Emby and Kodi promise no such thing, so their exclusion files lie
// inside it. This is not caution for its own sake: the trash holds real films, and a scanner that
// looked in there would add the deleted items back to the library.
std::filesystem::path den_of(const std::filesystem::path& root) { return root / std::filesystem::path{den}; }

// Writes a file of twa: always to a file beside it and then a rename. These are our own files, so
// there are no links and no foreign owner that `auto` would have to spare.
talcite::Promise<void> put(std::filesystem::path where, talcite::Bytes what) {
    const Rewrite one{where, Rewrite::Way::safe};

    return talcite::fs::make_folder(where.parent_path())
        .then([one] { return one.open(); })
        .then([one, what = std::move(what)] { return one.write(what); })
        .then([one] { return one.seal(); })
        .finally([one] { one.drop(); });
}

// A JSON document from a file of `.twa`, read directly (on the pool), or nothing when the file is
// missing, broken or of another `version` than the reader knows.
std::optional<talcite::json::Value> document(const std::filesystem::path& where, const codecs::Json& codec, std::int64_t version) {
    std::error_code why;

    if (!std::filesystem::is_regular_file(where, why)) return std::nullopt;

    try {
        talcite::json::Value made = codec.decoded(slurped(where));

        if (number_of(made, "version") != version) return std::nullopt;

        return made;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// Writes a JSON document into a file of `.twa` (`put`). A refusal to encode rejects the promise
// rather than throwing before it exists.
talcite::Promise<void> written_document(const std::filesystem::path& where, talcite::json::Value made, const codecs::Json& codec) {
    talcite::Bytes bytes;

    try {
        bytes = codec.encoded(made);
    } catch (...) {
        return talcite::failed<void>(std::current_exception());
    }

    bytes.push_back(std::byte{'\n'});

    return put(where, std::move(bytes));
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
bool inside_incoming(const std::filesystem::path& relative) { return twa::beneath(relative, incoming()); }

// A walk of the whole library as an inventory, without `.twa`.
talcite::Promise<Inventory> surveyed(std::filesystem::path root) {
    return talcite::fs::walk(root).then([root](const std::vector<talcite::fs::Entry>& found) { return counted(root, found); });
}

// The entries numbered above `after`, oldest first, read on the calling thread, which must be one of
// the pool. An open entry comes back settled by the disk, as it would be if its execution stopped
// now; a damaged one is skipped and its file left untouched. Nothing is written.
std::vector<Entry> entries_after(const std::filesystem::path& root, const codecs::Json& codec, std::uint64_t after) {
    std::vector<Entry> made;

    for (const std::uint64_t number : numbers(root)) {
        if (number <= after) continue;

        std::optional<Entry> got = header_at(root, codec, number);

        if (!got) continue;

        if (got->finished) made.push_back(std::move(*got));
        else made.push_back(settled(journal_at(root, codec, std::move(*got)), root, Settling::all));
    }

    return made;
}

// --- History -------------------------------------------------------------------------------------

// The state shared by copies of a history: entry numbers are handed out under the lock, so that two
// openings at once in one program do not try the same one. The disk tells which number was last,
// and memory keeps track of those being opened right now.
struct History::Held {
    stdfs::path root;
    codecs::Json codec;

    std::mutex guard;
    std::uint64_t last = 0;

    // Hands out the next entry number to try: one past the highest on the disk or in memory.
    std::uint64_t next() {
        const std::set<std::uint64_t> taken = numbers(root);

        const std::uint64_t most = taken.empty() ? 0 : *taken.rbegin();

        const std::lock_guard<std::mutex> held{guard};

        last = std::max(last, most) + 1;

        return last;
    }
};

// The state of an entry being written: the journal as it stands in memory, the open journal file
// and where the next record goes in it, the entry's lock, and the beat that shows the owner is
// alive. Records are appended under the lock in the order of their numbers; the writes themselves
// may finish in any order, since each goes to its own place in the file.
struct History::Writing::Held {
    stdfs::path root;
    codecs::Json codec;
    Journal journal;
    talcite::fs::File file;
    talcite::Claim lock;

    std::mutex guard;
    std::uintmax_t offset = 0;
    std::size_t next = 0;
    std::chrono::steady_clock::time_point written{};
    std::chrono::steady_clock::time_point synced{};
    bool closing = false;
    talcite::Promise<void> beating;
};

namespace {

using Writer = std::shared_ptr<History::Writing::Held>;

// Appends one record, made by `record` from its sequence number together with the change it makes
// to the journal in memory, under the lock, so that the numbers follow the order of the places in
// the file. With `sync` the record goes to the medium before the promise ends. A closed entry takes
// no more records.
template <typename Record>
talcite::Promise<void> appended(const Writer& held, Record record, bool sync) {
    talcite::Bytes bytes;
    std::uintmax_t at = 0;

    {
        const std::lock_guard<std::mutex> locked{held->guard};

        if (held->closing) return talcite::failed<void>(std::make_exception_ptr(talcite::Rejected{"The entry is closed."}));

        bytes = record(held->next, held->journal);
        at = held->offset;

        ++held->next;
        held->offset += bytes.size();
        held->written = std::chrono::steady_clock::now();

        if (sync) held->synced = held->written;
    }

    const talcite::fs::File file = held->file;

    talcite::Promise<void> made = file.write(at, std::move(bytes)).then([](std::size_t) {});

    if (!sync) return made;

    return std::move(made).then([file] { return file.sync(); });
}

// Whether the outcomes written so far are due to go to the medium.
bool due(const Writer& held) {
    const std::lock_guard<std::mutex> locked{held->guard};

    if (std::chrono::steady_clock::now() - held->synced < spacing) return false;

    held->synced = std::chrono::steady_clock::now();

    return true;
}

// The sign of life of an open entry: every `beat`, when nothing else was written in the meantime, an
// `alive` record goes to the journal and to the medium, so that its change time moves also on a
// share where the lock does not reach other computers. The beat holds the entry only weakly and ends
// with it.
talcite::Promise<void> beaten(std::weak_ptr<History::Writing::Held> weak) {
    for (;;) {
        co_await talcite::later(beat);

        talcite::Promise<void> alive;

        {
            const Writer held = weak.lock();

            if (!held) co_return;

            {
                const std::lock_guard<std::mutex> locked{held->guard};

                if (held->closing) co_return;

                if (std::chrono::steady_clock::now() - held->written < beat) continue;
            }

            const codecs::Json codec = held->codec;

            alive = appended(held, [codec](std::size_t at, Journal&) { return alive_record(codec, at); }, true);
        }

        try {
            co_await std::move(alive);
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
        }
    }
}

// A closed entry as JSON for its file.
talcite::Bytes closed_bytes(const codecs::Json& codec, const Entry& one) { return coded(codec, written(one)); }

}

// A history of the library with the given root, reading and writing JSON with the given codec.
History::History(stdfs::path root, codecs::Json codec) : kept_(std::make_shared<Held>()) {
    kept_->root = std::move(root);
    kept_->codec = std::move(codec);
}

// The root of the library this history belongs to.
const stdfs::path& History::root() const { return kept_->root; }

// The codec the history reads and writes its files with.
const codecs::Json& History::codec() const { return kept_->codec; }

// All entries, oldest first. An open entry comes back settled by the disk, as it would be if its
// execution stopped now. A damaged entry is skipped and its file left untouched: one broken file
// does not take the whole history with it, and the number still belongs to it. The history window
// reports it; here there is nobody to tell. Nothing is written.
talcite::Promise<std::vector<Entry>> History::entries() const {
    const std::shared_ptr<Held> held = kept_;

    return talcite::run(talcite::io(), [held] { return entries_after(held->root, held->codec, 0); });
}

// One entry by its number, as `entries` gives it, settled by the disk while it is open; nothing
// when there is no such entry or it is damaged. Only that entry's files are read: an undo of a
// few entries does not read the whole history once for each, which on a network share is a file
// per entry ever made.
talcite::Promise<std::optional<Entry>> History::entry(std::uint64_t number) const {
    const std::shared_ptr<Held> held = kept_;

    return talcite::run(talcite::io(), [held, number]() -> std::optional<Entry> {
        std::optional<Entry> got = header_at(held->root, held->codec, number);

        if (!got) return std::nullopt;

        if (got->finished) return got;

        return settled(journal_at(held->root, held->codec, std::move(*got)), held->root, Settling::all);
    });
}

// Opens an entry for an execution. The number is claimed on the disk, not in memory: two twa
// windows, or two computers on one library over a share, would count the same "highest + 1". So
// the lock of the number is taken first, and then the entry file is created only as a new file
// (`Mode::exclusive`, atomic over SMB too); a number taken in the meantime passes on to the next
// one. The lock comes before the file, so whoever sees the file open also finds its lock held.
// Then the intents of every planned step go to the journal, in one record, and to the medium,
// before anything on the disk changes. The handle returned is the only writer of the entry.
talcite::Promise<History::Writing> History::opened(Cause cause, std::optional<std::uint64_t> reverts,
                                                    std::vector<std::vector<Step>> planned) {
    const std::shared_ptr<Held> held = kept_;
    const stdfs::path root = held->root;
    const codecs::Json codec = held->codec;

    co_await talcite::fs::make_folder(history_of(root));
    co_await talcite::fs::make_folder(den_of(root) / "locks");

    Entry head;
    head.when = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    head.cause = cause;
    head.reverts = reverts;

    std::optional<talcite::Claim> lock;

    for (int left = 1000;; --left) {
        head.number = held->next();

        lock = co_await talcite::Claim::taken(lock_file(root, head.number));

        if (!lock) {
            if (left == 0) throw talcite::fs::Trouble{"The entry is locked.", lock_file(root, head.number)};

            continue;
        }

        talcite::fs::File file;

        try {
            file = co_await talcite::fs::open(entry_file(root, head.number), talcite::fs::Mode::exclusive);
        } catch (const talcite::fs::Trouble& why) {
            if (left == 0 || std::string_view{why.what()}.find("already exists") == std::string_view::npos) throw;

            lock.reset();

            continue;
        }

        // Closed right after it is flushed: closing writes the whole entry beside it and replaces
        // it, and Windows does not replace a file someone holds open.
        co_await file.write(0, closed_bytes(codec, head));
        co_await file.sync();

        file.close();

        break;
    }

    Journal journal;
    journal.head = head;
    journal.legacy = false;

    journal.planned = co_await talcite::run(talcite::io(), [root, planned = std::move(planned)]() {
        std::vector<std::vector<Intent>> made;

        for (const std::vector<Step>& one : planned) {
            std::vector<Intent>& mine = made.emplace_back();

            for (const Step& step : one) mine.push_back(intended(root, step));
        }

        return made;
    });

    const talcite::fs::File file = co_await talcite::fs::open(journal_file(root, head.number), talcite::fs::Mode::truncate);

    talcite::Bytes first = planned_record(codec, 0, journal.planned);

    const std::uintmax_t size = first.size();

    co_await file.write(0, std::move(first));
    co_await file.sync();

    auto made = std::make_shared<Writing::Held>();

    made->root = root;
    made->codec = codec;
    made->journal = std::move(journal);
    made->journal.next = 1;
    made->file = file;
    made->lock = std::move(*lock);
    made->offset = size;
    made->next = 1;
    made->written = std::chrono::steady_clock::now();
    made->synced = made->written;
    made->beating = beaten(made);

    co_return Writing{made};
}

// Closes every abandoned entry and returns them. An open entry whose lock someone holds has an
// owner and stays. So does one whose lock is free but whose journal moved in the last ten minutes
// by the server's clock: its owner may sit on a computer the lock does not reach. The rest are
// settled by the disk and closed as cut; one in which nothing happened at all goes away whole, as
// an execution that did nothing leaves no entry. On the way the journals beside closed entries go,
// once those entries have stood for ten minutes, and so do their locks, and the journals and locks
// left without an entry once they are as old.
//
// Every entry opened by an execution has its lock file until it is closed, so only the entries with
// a lock file or a journal can be open, and recovery reads just those. A history written before the
// locks existed may hold open entries without either: until .twa/locks/all marks that recovery has
// gone through the whole history once, every entry is read.
talcite::Promise<std::vector<Entry>> History::recovered() {
    const std::shared_ptr<Held> held = kept_;
    const stdfs::path root = held->root;
    const codecs::Json codec = held->codec;

    struct Listing {
        std::map<std::uint64_t, std::chrono::sys_seconds> entries;
        std::map<std::uint64_t, std::chrono::sys_seconds> journals;
        std::map<std::uint64_t, std::chrono::sys_seconds> locks;
        bool locked = false;
    };

    const Listing listing = co_await talcite::run(talcite::io(), [root] {
        Listing made;

        made.entries = numbered(root);

        std::error_code why;

        for (const auto& one : stdfs::directory_iterator{history_of(root), why})
            if (one.path().extension() == ".steps")
                if (const std::optional<std::uint64_t> number = number_in(stdfs::path{one.path()}.replace_extension(".json")))
                    made.journals.emplace(*number, changed_at(one.path()).value_or(std::chrono::sys_seconds{}));

        made.locked = stdfs::exists(den_of(root) / "locks" / "all", why);

        for (const auto& one : stdfs::directory_iterator{den_of(root) / "locks", why})
            if (const std::optional<std::uint64_t> number = number_in(stdfs::path{one.path()}.replace_extension(".json")))
                made.locks.emplace(*number, changed_at(one.path()).value_or(std::chrono::sys_seconds{}));

        return made;
    });

    std::set<std::uint64_t> candidates;

    for (const auto& [number, when] : listing.journals) candidates.insert(number);
    for (const auto& [number, when] : listing.locks) candidates.insert(number);

    if (!listing.locked)
        for (const auto& [number, when] : listing.entries) candidates.insert(number);

    std::vector<Entry> made;

    if (candidates.empty() && listing.locked) co_return made;

    const std::chrono::sys_seconds now = co_await server_now(root);

    co_await talcite::fs::make_folder(den_of(root) / "locks");

    for (const std::uint64_t number : candidates) {
        const auto entry = listing.entries.find(number);

        if (entry == listing.entries.end()) {
            if (const auto journal = listing.journals.find(number); journal != listing.journals.end() && now - journal->second >= silence)
                co_await shed(journal_file(root, number));

            if (const auto lock = listing.locks.find(number); lock != listing.locks.end() && now - lock->second >= silence)
                co_await unlocked(root, number);

            continue;
        }

        const std::optional<Entry> head =
            co_await talcite::run(talcite::io(), [root, codec, number] { return header_at(root, codec, number); });

        if (!head) continue;

        if (head->finished) {
            if (listing.journals.contains(number) && now - entry->second >= silence) co_await shed(journal_file(root, number));

            if (listing.locks.contains(number)) co_await unlocked(root, number);

            continue;
        }

        std::optional<talcite::Claim> lock;

        try {
            lock = co_await talcite::Claim::taken(lock_file(root, number));
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
            continue;
        }

        if (!lock) continue;

        std::optional<Entry> closing = co_await talcite::run(talcite::io(), [root, codec, number, now]() -> std::optional<Entry> {
            std::optional<Entry> again = header_at(root, codec, number);

            if (!again || again->finished || !quiet(root, number, now)) return std::nullopt;

            Entry one = settled(journal_at(root, codec, std::move(*again)), root, Settling::all);

            one.finished = true;
            one.ended = Ended::cut;

            return one;
        });

        if (!closing) {
            if (!listing.locks.contains(number)) co_await shed(lock_file(root, number));

            continue;
        }

        if (closing->steps.empty() && closing->missed.empty()) {
            co_await talcite::fs::erase(entry_file(root, number));
            co_await shed(journal_file(root, number));
        } else {
            co_await put(entry_file(root, number), closed_bytes(codec, *closing));

            made.push_back(std::move(*closing));
        }

        co_await shed(lock_file(root, number));
    }

    if (!listing.locked) co_await talcite::fs::write(den_of(root) / "locks" / "all", talcite::Bytes{std::byte{'\n'}});

    co_return made;
}

// Whether the entry is being written by a living owner, by the same rule as recovery: open, and
// either its lock is held or its journal moved in the last ten minutes. Undoing such an entry would
// compute against a disk that its execution is still changing.
talcite::Promise<bool> History::running(std::uint64_t number) const {
    const std::shared_ptr<Held> held = kept_;
    const stdfs::path root = held->root;
    const codecs::Json codec = held->codec;

    const std::optional<Entry> head = co_await talcite::run(talcite::io(), [root, codec, number] { return header_at(root, codec, number); });

    if (!head || head->finished) co_return false;

    // Without the lock folder no lock can be held, and only the journal can tell.
    std::optional<talcite::Claim> lock;

    try {
        if (co_await talcite::fs::kind(den_of(root) / "locks") == talcite::fs::Kind::folder) {
            lock = co_await talcite::Claim::taken(lock_file(root, number));

            if (!lock) co_return true;
        }
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }

    const std::chrono::sys_seconds now = co_await server_now(root);

    co_return !quiet(root, number, now);
}

// Changes made outside twa. The walk of the library taken by the caller is compared with the saved
// inventory; the difference becomes an entry of its own, and the walk becomes the new saved
// inventory. Entries whose work the saved inventory does not hold yet (an execution that crashed
// before saving it, one closed on another computer, one still running) are twa's own: the places
// they touched stay out of the comparison. An inventory written before it kept a list of its
// entries held every entry closed before it was saved. The first inventory reports nothing, since
// there is nothing to compare with. Without changes there is no entry. The entry claims its number
// exclusively, like an execution's.
talcite::Promise<std::optional<Entry>> History::noticed(Inventory now) {
    const std::shared_ptr<Held> held = kept_;
    const stdfs::path root = held->root;
    const codecs::Json codec = held->codec;

    struct Reading {
        std::optional<Image> image;
        Applied applied;
        std::vector<stdfs::path> touched;
        std::optional<std::uint64_t> open;
        std::uint64_t highest = 0;
        std::vector<std::uint64_t> closed;
    };

    Reading read = co_await talcite::run(talcite::io(), [root, codec]() {
        Reading made;

        const std::optional<std::chrono::sys_seconds> saved = changed_at(inventory_file(root));

        if (saved) {
            try {
                made.image = read_image(codec.decoded(slurped(inventory_file(root))));
            } catch (const std::exception&) {
            }
        }

        const bool legacy = made.image && !made.image->applied;

        if (made.image && made.image->applied) made.applied = *made.image->applied;

        for (const auto& [number, when] : numbered(root)) {
            made.highest = std::max(made.highest, number);

            if (made.applied.contains(number) && !legacy) continue;

            std::optional<Entry> got = header_at(root, codec, number);

            if (!got) {
                made.closed.push_back(number);

                continue;
            }

            if (got->finished) made.closed.push_back(number);
            else if (!made.open) made.open = number;

            if (legacy && got->finished && saved && when <= *saved) {
                made.applied.add(number);

                continue;
            }

            const Entry entry = got->finished ? *got : settled(journal_at(root, codec, *got), root, Settling::all);

            for (stdfs::path& one : touched_by(entry)) made.touched.push_back(std::move(one));
        }

        return made;
    });

    std::optional<Entry> made;

    if (read.image) {
        std::vector<Step> steps = compared(read.image->pieces, now, Spared{read.touched});

        if (!steps.empty()) {
            Entry outside;
            outside.when = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
            outside.cause = Cause::outside;
            outside.steps = std::move(steps);
            outside.finished = true;

            co_await talcite::fs::make_folder(history_of(root));

            for (int left = 1000;; --left) {
                outside.number = held->next();

                talcite::fs::File file;

                try {
                    file = co_await talcite::fs::open(entry_file(root, outside.number), talcite::fs::Mode::exclusive);
                } catch (const talcite::fs::Trouble& why) {
                    if (left == 0 || std::string_view{why.what()}.find("already exists") == std::string_view::npos) throw;

                    continue;
                }

                co_await file.write(0, closed_bytes(codec, outside));
                co_await file.sync();

                file.close();

                break;
            }

            read.highest = std::max(read.highest, outside.number);
            read.closed.push_back(outside.number);

            made = std::move(outside);
        }
    }

    Applied applied = read.applied;

    const std::uint64_t floor = read.open ? *read.open - 1 : read.highest;

    if (floor > applied.upto) {
        std::set<std::uint64_t> also;

        for (const std::uint64_t one : applied.also)
            if (one > floor) also.insert(one);

        applied.upto = floor;
        applied.also = std::move(also);
    }

    for (const std::uint64_t one : read.closed) applied.add(one);

    co_await put(inventory_file(root), coded(codec, written(Image{std::move(now), std::move(applied)})));

    co_return made;
}

// The inventory after an execution: the places its entry touched are read again from the disk, and
// the entry joins those the picture holds, so that what twa did itself never comes back as a change
// from outside twa. Without a saved inventory there is nothing to bring up to date.
talcite::Promise<void> History::inventoried(Entry own) {
    const std::shared_ptr<Held> held = kept_;
    const stdfs::path root = held->root;
    const codecs::Json codec = held->codec;

    std::optional<Image> image = co_await talcite::run(talcite::io(), [root, codec]() -> std::optional<Image> {
        std::error_code why;

        if (!stdfs::is_regular_file(inventory_file(root), why)) return std::nullopt;

        try {
            return read_image(codec.decoded(slurped(inventory_file(root))));
        } catch (const std::exception&) {
            return std::nullopt;
        }
    });

    if (!image) co_return;

    Applied applied = image->applied.value_or(Applied{});

    applied.add(own.number);

    Inventory pieces = co_await refreshed(root, std::move(image->pieces), touched_by(own));

    co_await put(inventory_file(root), coded(codec, written(Image{std::move(pieces), std::move(applied)})));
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

// What lies in the library's trash, one folder per entry, newest first: the entry's number, its
// moment and its cause. A folder without a readable entry is dated by its own change time and has
// no cause, as the sweep counts it (`swept`). The trash of an open entry is left out, since its
// execution or its recovery may still need it; so are folders whose name is no number.
talcite::Promise<std::vector<Binned>> History::binned() const {
    return talcite::run(talcite::io(), [root = kept_->root, codec = kept_->codec] {
        std::vector<Binned> made;

        std::error_code why;

        for (const auto& one : stdfs::directory_iterator{den_of(root) / "trash", why}) {
            const std::string name = talcite::fs::to_string(one.path().filename());

            if (name.empty() || !std::all_of(name.begin(), name.end(), [](char each) { return each >= '0' && each <= '9'; }))
                continue;

            std::error_code bad;

            if (!one.is_directory(bad)) continue;

            Binned found;

            try {
                found.number = std::stoull(name);
            } catch (const std::exception&) {
                continue;
            }

            if (const std::optional<Entry> got = header_at(root, codec, found.number)) {
                if (!got->finished) continue;

                found.when = got->when;
                found.cause = got->cause;
            } else {
                found.when = changed_at(one.path()).value_or(std::chrono::sys_seconds{});
            }

            made.push_back(found);
        }

        std::sort(made.begin(), made.end(), [](const Binned& one, const Binned& other) { return one.number > other.number; });

        return made;
    });
}

// The trash and the kept versions of an entry older than `keep` go for good; the entry itself
// stays, and its steps that need them can no longer be undone. The age counts from the moment of
// the entry; a directory without a readable entry counts from its own change time, so that an
// abandoned trash also goes away in time. The trash of an open entry stays, since its execution or
// its recovery may still need it. Daily, the sweep runs only when the last one is a day old by the
// server's clock, marked by .twa/swept, so that several windows and computers do not sweep one
// library at once without need. A directory that cannot be removed stops none of the others.
// Returns how many directories were removed.
talcite::Promise<std::size_t> History::swept(std::chrono::days keep, Often how) {
    const std::shared_ptr<Held> held = kept_;
    const stdfs::path root = held->root;
    const codecs::Json codec = held->codec;

    if (how == Often::daily) {
        const stdfs::path marker = den_of(root) / "swept";

        const std::optional<std::chrono::sys_seconds> last = co_await talcite::run(talcite::io(), [marker] { return changed_at(marker); });
        const std::chrono::sys_seconds now = co_await server_now(root);

        if (last && now - *last < day) co_return 0;

        co_await talcite::fs::write(marker, talcite::Bytes{std::byte{'\n'}});
    }

    co_return co_await talcite::run(talcite::io(), [root, codec, keep]() -> std::size_t {
        const auto now = std::chrono::system_clock::now();

        std::vector<stdfs::path> old;

        for (const std::string_view kind : {std::string_view{"trash"}, std::string_view{"kept"}}) {
            std::error_code why;

            for (const auto& one : stdfs::directory_iterator{den_of(root) / stdfs::path{kind}, why}) {
                const std::string name = talcite::fs::to_string(one.path().filename());

                std::optional<std::chrono::sys_seconds> when;

                if (!name.empty() && std::all_of(name.begin(), name.end(), [](char each) { return each >= '0' && each <= '9'; })) {
                    try {
                        if (const std::optional<Entry> got = header_at(root, codec, std::stoull(name))) {
                            if (!got->finished) continue;

                            when = got->when;
                        }
                    } catch (const std::exception&) {
                    }
                }

                if (!when) when = changed_at(one.path());

                if (when && now - *when > keep) old.push_back(one.path());
            }
        }

        std::size_t gone = 0;

        for (const stdfs::path& one : old) {
            std::error_code bad;

            stdfs::remove_all(one, bad);

            if (!bad) ++gone;
        }

        return gone;
    });
}

// Entries older than `keep` go for good, with their journals and locks, so that a history without
// a library of its own (the panels') does not grow without end; zero keeps them all. An open entry
// stays whatever its age, and so does one that cannot be read. A closed entry's journal and lock,
// which recovery would remove later, go with it. Returns how many entries went.
talcite::Promise<std::size_t> History::pruned(std::chrono::days keep) {
    const std::shared_ptr<Held> held = kept_;
    const stdfs::path root = held->root;
    const codecs::Json codec = held->codec;

    if (keep.count() <= 0) return talcite::ready(std::size_t{0});

    return talcite::run(talcite::io(), [root, codec, keep]() -> std::size_t {
        const auto now = std::chrono::system_clock::now();

        std::size_t gone = 0;

        for (const std::uint64_t number : numbers(root)) {
            const std::optional<Entry> got = header_at(root, codec, number);

            if (!got || !got->finished || now - got->when <= keep) continue;

            std::error_code bad;

            stdfs::remove(journal_file(root, number), bad);
            stdfs::remove(lock_file(root, number), bad);

            if (stdfs::remove(entry_file(root, number), bad)) ++gone;
        }

        return gone;
    });
}

// --- Writing -------------------------------------------------------------------------------------

// The entry as it was opened: its number, moment, cause and the number of the entry it reverts.
const Entry& History::Writing::entry() const { return held_->journal.head; }

// A placement has started. The outcomes of the placements before it go to the medium, at most once
// a second.
talcite::Promise<void> History::Writing::started(std::size_t placement) {
    const Writer held = held_;
    const codecs::Json codec = held->codec;

    return appended(
        held,
        [codec, placement](std::size_t at, Journal& journal) {
            journal.started.push_back(placement);

            return started_record(codec, at, placement);
        },
        due(held));
}

// A step came about, in the form it takes in the entry.
talcite::Promise<void> History::Writing::done(Address step, Step made) {
    const Writer held = held_;
    const codecs::Json codec = held->codec;

    return appended(
        held,
        [codec, step, made = std::move(made)](std::size_t at, Journal& journal) {
            journal.outcomes[step] = Outcome{Result::done, made, {}};

            return done_record(codec, at, step, made);
        },
        false);
}

// A step turned out to need nothing.
talcite::Promise<void> History::Writing::idle(Address step) {
    const Writer held = held_;
    const codecs::Json codec = held->codec;

    return appended(
        held,
        [codec, step](std::size_t at, Journal& journal) {
            journal.outcomes[step] = Outcome{Result::idle, {}, {}};

            return idle_record(codec, at, step);
        },
        false);
}

// A step was missed, with its place and reason.
talcite::Promise<void> History::Writing::missed(Address step, Missed why) {
    const Writer held = held_;
    const codecs::Json codec = held->codec;

    return appended(
        held,
        [codec, step, why = std::move(why)](std::size_t at, Journal& journal) {
            journal.outcomes[step] = Outcome{Result::missed, {}, why};

            return missed_record(codec, at, step, why);
        },
        false);
}

// A step found during the run, after the planned ones and those added before it in its placement.
// Its intent goes to the medium before the promise ends, so the step may change the disk at once.
talcite::Promise<Address> History::Writing::added(std::size_t placement, Step intent) {
    const Writer held = held_;
    const codecs::Json codec = held->codec;

    const Intent made = co_await talcite::run(talcite::io(), [root = held->root, intent = std::move(intent)] { return intended(root, intent); });

    const auto where = std::make_shared<std::optional<Address>>();

    co_await appended(
        held,
        [codec, placement, made, where](std::size_t at, Journal& journal) {
            if (placement >= journal.planned.size()) throw talcite::Rejected{"There is no such placement."};

            std::size_t many = 0;

            for (auto one = journal.added.lower_bound(Address{placement, 0}); one != journal.added.end() && one->first.placement == placement; ++one)
                ++many;

            const Address mine{placement, journal.planned[placement].size() + many};

            talcite::Bytes bytes = added_record(codec, at, mine, made);

            journal.added.emplace(mine, made);

            *where = mine;

            return bytes;
        },
        true);

    co_return where->value();
}

// Closes the entry: the journal goes to the medium, the whole entry is written beside its file and
// replaces it, and the lock goes. The journal stays: a crash just after the replacement, before the
// directory reaches the medium, leaves either the closed entry or the old file with a complete
// journal, and recovery removes the journal later. Intents without an outcome are settled by how
// the execution ended: one that ran to its end or was aborted knows what it did not reach, while one
// cut off in the middle of a step asks the disk about the placements that started. An entry in which
// no placement started goes away whole, with its journal and lock: an execution that did nothing
// leaves no entry, and then there is nothing to return. The lock file goes while the lock is still
// held, and only then is the lock given back, so nobody takes a lock whose file is about to vanish.
talcite::Promise<std::optional<Entry>> History::Writing::closed(Ended how) {
    const Writer held = held_;

    {
        const std::lock_guard<std::mutex> locked{held->guard};

        if (held->closing) throw talcite::Rejected{"The entry is closed."};

        held->closing = true;
    }

    held->beating = {};

    co_await held->file.sync();

    const Journal journal = held->journal;
    const stdfs::path root = held->root;
    const std::uint64_t number = journal.head.number;

    held->file.close();

    if (journal.started.empty()) {
        co_await talcite::fs::erase(entry_file(root, number));
        co_await shed(journal_file(root, number));

        co_await shed(lock_file(root, number));

        held->lock.release();

        co_return std::nullopt;
    }

    Entry made = co_await talcite::run(talcite::io(), [journal, root, how] {
        return settled(journal, root, how == Ended::cut ? Settling::started : Settling::known);
    });

    made.finished = true;
    made.ended = how;

    co_await put(entry_file(root, number), closed_bytes(held->codec, made));

    co_await shed(lock_file(root, number));

    held->lock.release();

    co_return made;
}

// Where a folder of the library stands after the steps of an entry, on the pool: under the new name
// of a folder the entry moved it with (its `Moved` steps, in their order), and when it is gone, the
// nearest folder above it that still stands, at worst the root. The panels standing in the library
// read themselves again there once a plan or a return has changed it.
talcite::Promise<stdfs::path> standing_after(stdfs::path where, stdfs::path root, std::vector<Step> steps) {
    return talcite::run(talcite::io(), [where = std::move(where), root = std::move(root), steps = std::move(steps)]() mutable {
        for (const Step& step : steps)
            if (const auto* moved = std::get_if<Moved>(&step); moved != nullptr)
                if (const std::optional<stdfs::path> carried = twa::moved_along(where, root / moved->from, root / moved->to))
                    where = *carried;

        std::error_code why;

        while (where != root && !stdfs::is_directory(where, why)) where = where.parent_path();

        return where;
    });
}

}
