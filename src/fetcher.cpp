#include "fetcher.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <map>
#include <utility>

#include "talcite/address.hpp"
#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "twa/friend.hpp"
#include "twa/sieve.hpp"
#include "twa/visit.hpp"
#include "twa/wire.hpp"

#include "keeping.hpp"

// Fetching in the background, on the taking side. The `Fetcher` takes the daemon's fetches one at a
// time, in order: there is a single link, and two fetches at once would both finish later than one
// after the other. Step by step, each on the daemon loop's thread (`on(loop)`):
//
// 1. Where: the addresses the user gave, each resolved (a name can have several addresses); with no
//    addresses, the beacon in this network (`nearby`).
// 2. Talk: the addresses in turn, until one accepts. A lasting refusal (a wrong key, a cancelled
//    invitation, ...) ends the fetch only when all of them refused: another computer at one of the
//    addresses may not have known the label, while the sharing one is at the next.
// 3. The forest from the sharing side, matched against what is already verified (`relisted`), and
//    the space on disk: too little is a trouble, not a refusal, since the user can make room.
// 4. The files in turn, in chunks of 8 MiB from the first unverified byte, into .twa/fetched. A
//    file shorter on disk than what was recorded as verified (someone touched it) starts from zero:
//    writing past the end would leave a hole of zeros in the middle of a film. A file changed at
//    the source (`changed`) means a new talk and a new forest, and that file from zero; at most
//    three times, then a trouble and a pause.
// 5. Done: the empty files from the forest go to disk, on Windows each file gets the mark of coming
//    from the internet, then each file's modification time is set to the source's (so comparing a
//    mailbox sees the same on both sides), the fetch is finished and the key's word wiped.
//
// A fetch from a friend's mailbox goes the same way, except that the talk agrees on the shared
// secret and the forest is the mailbox's.
//
// A trouble (the network, a refusal for the moment, no space) is recorded in the fetch and comes
// back after `Pace::retry`. Pausing, cancelling or forgetting a fetch interrupts the talk at once:
// every step checks its generation (`generation`) and whether the fetch is still waiting before it
// moves on.
//
// The fetcher reaches the daemon's fetches through a `Holder`, from the loop's thread; a pointer it
// returns lives until the end of the current step. `Holder::kin` gives the friend of a mailbox
// fetch by its key, and `Holder::touched` saves a fetch that changed and raises the event; its
// `lasting` says the state changed, not only the progress.
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

using Clock = std::chrono::steady_clock;

constexpr int changes_allowed = 3;

// "host:port" or "[IPv6]:port", in the form that `reaches_of` produces, so taking it apart needs no
// checks.
std::pair<std::string, std::uint16_t> split(const std::string& reach) {
    const std::size_t colon = reach.rfind(':');

    std::string host = reach.substr(0, colon);

    if (host.size() >= 2 && host.front() == '[') host = host.substr(1, host.size() - 2);

    return {host, static_cast<std::uint16_t>(std::stoi(reach.substr(colon + 1)))};
}

}

struct Fetcher::Held : std::enable_shared_from_this<Held> {
    // Keeps what one fetcher needs: its holder, the way of taking, the JSON seam, the pace and the
    // loop.
    Held(Holder& holder_given, Taking how_given, codecs::Json json_given, Pace pace_given, talcite::Loop& loop_given)
        : holder(holder_given), how(std::move(how_given)), json(std::move(json_given)), pace(pace_given), loop(loop_given) {}

    // The current fetch, if this is still the same step and the fetch is waiting; otherwise the
    // talk ends.
    [[nodiscard]] Fetch* alive(std::uint64_t which) {
        if (!current || generation != which) return nullptr;

        Fetch* one = holder.fetch(*current);

        if (one == nullptr || stage(*one) != Stage::waiting) {
            stopped();

            return nullptr;
        }

        return one;
    }

    // Follows the daemon's list of fetches. With a fetch running it only checks that it still
    // waits; otherwise it starts the first waiting fetch whose pause after a trouble has passed.
    void synced(const std::vector<Fetch>& all) {
        if (current) {
            static_cast<void>(alive(generation));

            return;
        }

        const Clock::time_point now = Clock::now();

        for (const Fetch& one : all) {
            if (stage(one) != Stage::waiting) continue;

            if (const auto later = next_try.find(one.id); later != next_try.end() && now < later->second) continue;

            changes = 0;
            started(one.id);

            return;
        }
    }

    // Starts a fetch in a new generation: by its given addresses, or, without any, by the beacon.
    void started(const std::string& id) {
        current = id;

        const std::uint64_t which = ++generation;

        Fetch* one = holder.fetch(id);

        if (one == nullptr) return stopped();

        if (one->reaches.empty()) {
            const std::weak_ptr<Held> weak = weak_from_this();
            const std::string label = one->kin.empty() ? one->key.label : friend_label(one->kin);

            step(nearby(label, how.beacon, json, how.seeking, how.beacon_to)
                     .on(loop)
                     .then([weak, which](std::vector<talcite::net::Address> found) {
                         if (const std::shared_ptr<Held> self = weak.lock()) self->connected(which, std::move(found), 0, {});
                     })
                     .recover([weak, which](const std::exception& why) {
                         if (const std::shared_ptr<Held> self = weak.lock()) self->troubled(which, why.what());
                     }));

            return;
        }

        resolved(which, 0, {});
    }

    // Resolves the given addresses one by one and gathers the results without repeats; an address
    // that does not resolve is skipped. Then the talk begins.
    void resolved(std::uint64_t which, std::size_t at, std::vector<talcite::net::Address> found) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        if (at == one->reaches.size()) return connected(which, std::move(found), 0, {});

        const auto [host, port] = split(one->reaches[at]);
        const auto gathered = std::make_shared<std::vector<talcite::net::Address>>(std::move(found));
        const std::weak_ptr<Held> weak = weak_from_this();

        step(talcite::net::resolve(host, port)
                 .on(loop)
                 .then([weak, which, at, gathered](const std::vector<talcite::net::Address>& more) {
                     for (const talcite::net::Address& each : more)
                         if (std::find(gathered->begin(), gathered->end(), each) == gathered->end()) gathered->push_back(each);

                     if (const std::shared_ptr<Held> self = weak.lock()) self->resolved(which, at + 1, *gathered);
                 })
                 .recover([weak, which, at, gathered](const std::exception&) {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->resolved(which, at + 1, *gathered);
                 }));
    }

    // Tries the addresses in turn until one accepts. With none left it is a refusal when every
    // address refused for good, and a trouble otherwise.
    void connected(std::uint64_t which, std::vector<talcite::net::Address> candidates, std::size_t at,
                   std::vector<std::string> refusals) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        if (at == candidates.size()) {
            if (candidates.empty()) return troubled(which, "nowhere");

            const bool all_lasting =
                std::all_of(refusals.begin(), refusals.end(), [](const std::string& each) { return lasting(each); });

            if (all_lasting) return refused(which, refusals.front());

            return troubled(which, refusals.empty() ? std::string{"unreachable"} : refusals.back());
        }

        const auto shared_candidates = std::make_shared<std::vector<talcite::net::Address>>(std::move(candidates));
        const auto shared_refusals = std::make_shared<std::vector<std::string>>(std::move(refusals));
        const std::weak_ptr<Held> weak = weak_from_this();

        // From a mailbox: the shared secret instead of the key; a friend who is gone cannot be
        // called.
        talcite::Promise<Visit> knocking = [&]() {
            if (one->kin.empty()) return Visit::made((*shared_candidates)[at], one->key, holder.person(), how.agreements, how.cipher, json);

            const Friend* known = holder.kin(one->kin);

            if (known == nullptr || bond(*known) != Bond::agreed)
                return talcite::failed<Visit>(std::make_exception_ptr(Refused{"unknown-friend"}));

            return Visit::called((*shared_candidates)[at], Kin{known->id, known->secret}, holder.person(), how.cipher, json);
        }();

        step(std::move(knocking)
                 .on(loop)
                 .then([weak, which](Visit made) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     if (self->alive(which) == nullptr) {
                         made.close();

                         return;
                     }

                     self->visit = std::move(made);
                     self->listed(which);
                 })
                 .recover([weak, which, at, shared_candidates, shared_refusals](const std::exception& why) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     const auto* refusal = dynamic_cast<const Refused*>(&why);

                     shared_refusals->push_back(refusal != nullptr ? refusal->reason() : std::string{why.what()});

                     self->connected(which, *shared_candidates, at + 1, *shared_refusals);
                 }));
    }

    // Asks for the forest of the shared folder (or of the mailbox) and matches it with what is
    // verified.
    void listed(std::uint64_t which) {
        if (alive(which) == nullptr) return;

        const std::weak_ptr<Held> weak = weak_from_this();

        step(visit->opened(one_box(which))
                 .on(loop)
                 .then([weak, which](const std::vector<Shared>& forest) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     Fetch* one = self->alive(which);

                     if (one == nullptr) return;

                     // The sharer has answered: the time since which it is silent starts anew. The
                     // sieve comes before everything: a file stopped by the user's rule never
                     // reaches the disk.
                     one->met = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());

                     relisted(*one, sifted(forest, self->how.sieve));
                     self->holder.touched(true);
                     self->spaced(which);
                 })
                 .recover([weak, which](const std::exception& why) {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->missed(which, why);
                 }));
    }

    // Space on disk for the rest. A system that cannot say how much space it has does not stop the
    // fetch.
    void spaced(std::uint64_t which) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        const std::uint64_t left = wanted_bytes(*one) - fetched_bytes(*one);
        const std::weak_ptr<Held> weak = weak_from_this();

        step(talcite::fs::make_folder(fetching_in(*one))
                 .then([where = fetching_in(*one)] { return talcite::fs::space(where); })
                 .on(loop)
                 .then([weak, which, left](const talcite::fs::Space& space) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     if (space.free < left) return self->troubled(which, "no-space");

                     self->next_file(which);
                 })
                 .recover([weak, which](const std::exception& why) {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->troubled(which, why.what());
                 }));
    }

    // Opens the first file that is not fully verified and goes on with its chunks; with every file
    // done, moves on to the empty ones.
    void next_file(std::uint64_t which) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        const auto pending = std::find_if(one->files.begin(), one->files.end(),
                                          [](const Wanted& each) { return each.verified < each.shared.size; });

        if (pending == one->files.end()) return emptied(which, 0);

        const std::size_t at = static_cast<std::size_t>(pending - one->files.begin());
        const stdfs::path where = fetching_in(*one) / pending->shared.shown;
        const bool fresh = pending->verified == 0;
        const std::weak_ptr<Held> weak = weak_from_this();

        step(talcite::fs::make_folder(where.parent_path())
                 .then([where, fresh] { return talcite::fs::open(where, fresh ? talcite::fs::Mode::truncate : talcite::fs::Mode::write); })
                 .then([](const talcite::fs::File& opened) {
                     return opened.size().then([opened](std::uintmax_t size) { return std::pair{opened, size}; });
                 })
                 .on(loop)
                 .then([weak, which, at](const std::pair<talcite::fs::File, std::uintmax_t>& got) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     Fetch* one = self->alive(which);

                     if (one == nullptr || at >= one->files.size()) return;

                     self->file = got.first;

                     if (got.second < one->files[at].verified) one->files[at].verified = 0;

                     self->chunk(which, at);
                 })
                 .recover([weak, which](const std::exception& why) {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->troubled(which, why.what());
                 }));
    }

    // Reads and writes the next chunk of a file, at most `widest_read` bytes, and records it as
    // verified only once it is on the disk: the record of what was verified is saved every few
    // seconds, and without the file synced first a power cut could leave a record of bytes the file
    // never got, which a resume would then take for downloaded. A `changed` refusal starts the
    // file over in a new talk.
    void chunk(std::uint64_t which, std::size_t at) {
        Fetch* one = alive(which);

        if (one == nullptr || at >= one->files.size()) return;

        const Wanted& wanted = one->files[at];

        if (wanted.verified == wanted.shared.size) {
            file->close();
            file.reset();

            return next_file(which);
        }

        const std::uint64_t from = wanted.verified;
        const std::uint64_t much = std::min<std::uint64_t>(widest_read, wanted.shared.size - from);
        const talcite::fs::File target = *file;
        const std::weak_ptr<Held> weak = weak_from_this();

        step(visit->read(wanted.shared.index, from, much)
                 .then([target, from](talcite::Bytes got) {
                     const std::uint64_t size = got.size();

                     return target.write(from, std::move(got))
                         .then([target](std::size_t) { return target.sync(); })
                         .then([size] { return size; });
                 })
                 .on(loop)
                 .then([weak, which, at, from](std::uint64_t written) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     Fetch* one = self->alive(which);

                     if (one == nullptr || at >= one->files.size()) return;

                     one->files[at].verified = from + written;
                     self->holder.touched(false);
                     self->chunk(which, at);
                 })
                 .recover([weak, which](const std::exception& why) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     const auto* refusal = dynamic_cast<const Refused*>(&why);

                     if (refusal == nullptr || refusal->reason() != "changed") return self->missed(which, why);

                     self->changed(which);
                 }));
    }

    // A file changed at the source: from zero, in a new talk. The forest is taken once per talk, so
    // only a new one shows the file as it is now.
    void changed(std::uint64_t which) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        if (++changes > changes_allowed) return troubled(which, "changed");

        // The verified bytes of this file are dropped on their own: the new forest has another size
        // or time, and `relisted` keeps only a file that is the same but for its number.
        one->listed = false;

        const std::string id = one->id;

        stopped();
        holder.touched(true);
        started(id);
    }

    // The empty files of the forest: they have no chunks, so they go to disk at the end, each on
    // its own.
    void emptied(std::uint64_t which, std::size_t at) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        while (at < one->files.size() && one->files[at].shared.size != 0) ++at;

        if (at == one->files.size()) return stamped(which, 0);

        const stdfs::path where = fetching_in(*one) / one->files[at].shared.shown;
        const std::weak_ptr<Held> weak = weak_from_this();

        // The source is asked about the empty file as about a piece without bytes: a file caught
        // empty in the forest while being written must not end up empty here, so "changed" starts
        // over in a new talk, as for any piece.
        step(visit->read(one->files[at].shared.index, 0, 1)
                 .then([where](const talcite::Bytes&) { return talcite::fs::make_folder(where.parent_path()); })
                 .then([where] { return talcite::fs::write(where, talcite::Bytes{}); })
                 .on(loop)
                 .then([weak, which, at] {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->emptied(which, at + 1);
                 })
                 .recover([weak, which](const std::exception& why) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     const auto* refusal = dynamic_cast<const Refused*>(&why);

                     if (refusal == nullptr || refusal->reason() != "changed") return self->missed(which, why);

                     self->changed(which);
                 }));
    }

    // The mailbox the fetch takes from, or nothing for a fetch by invitation.
    [[nodiscard]] std::optional<std::string> one_box(std::uint64_t which) {
        const Fetch* one = alive(which);

        return one == nullptr || one->box.empty() ? std::nullopt : std::optional<std::string>{one->box};
    }

    // The mark of coming from the internet and the modification time as at the source, file by
    // file; the same for an invitation and a friend's mailbox, since both came from another
    // computer. The mark goes first: on NTFS writing a file's alternate stream (the mark is the
    // stream Zone.Identifier) sets the file's own modification time to now, so a time set before it
    // was lost, and a mailbox compared afterwards saw every file as changed on this side.
    void stamped(std::uint64_t which, std::size_t at) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        if (at == one->files.size()) return completed(which);

        const stdfs::path where = fetching_in(*one) / one->files[at].shared.shown;
        const std::chrono::sys_seconds when = one->files[at].shared.changed;
        const std::weak_ptr<Held> weak = weak_from_this();

        step(zoned(where)
                 .then([where, when] { return talcite::fs::modified(where, when); })
                 .on(loop)
                 .then([weak, which, at] {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->stamped(which, at + 1);
                 })
                 .recover([weak, which](const std::exception& why) {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->troubled(which, why.what());
                 }));
    }

    // Marks the fetch as finished and ends the talk.
    void completed(std::uint64_t which) {
        Fetch* one = alive(which);

        if (one == nullptr) return;

        finished(*one);
        stopped();
        holder.touched(true);
    }

    // A refusal during the talk: a lasting one ends the fetch, one for the moment is a trouble.
    void missed(std::uint64_t which, const std::exception& why) {
        const auto* refusal = dynamic_cast<const Refused*>(&why);

        if (refusal != nullptr && lasting(refusal->reason())) return refused(which, refusal->reason());

        troubled(which, refusal != nullptr ? refusal->reason() : std::string{why.what()});
    }

    // Records a trouble in the current fetch and schedules the next try after `Pace::retry`. A
    // sharer that has not answered for `Pace::forsaken` (since the last forest it gave, or since
    // the order) is gone for good: the fetch ends with the lasting refusal "unreachable", and the
    // daemon may go idle again.
    void troubled(std::uint64_t which, const std::string& what) {
        if (!current || generation != which) return;

        if (Fetch* one = holder.fetch(*current)) {
            const std::chrono::sys_seconds moment = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());

            if (moment - one->met.value_or(one->made) >= pace.forsaken) {
                one->refusal = "unreachable";
                one->trouble.clear();
                next_try.erase(one->id);
            } else {
                one->trouble = what;
                next_try[one->id] = Clock::now() + pace.retry;
            }
        }

        stopped();
        holder.touched(true);
    }

    // Records a lasting refusal in the current fetch; it is not tried again.
    void refused(std::uint64_t which, const std::string& reason) {
        if (!current || generation != which) return;

        if (Fetch* one = holder.fetch(*current)) {
            one->refusal = reason;
            one->trouble.clear();
        }

        stopped();
        holder.touched(true);
    }

    // Ends the current talk: a new generation, so late answers of the old steps are ignored, and
    // the connection and the open file are closed.
    void stopped() {
        ++generation;
        current.reset();

        if (visit) {
            visit->close();
            visit.reset();
        }

        if (file) {
            file->close();
            file.reset();
        }
    }

    // Holds the step's promise until the next one replaces it; a dropped one would be cancelled.
    void step(talcite::Promise<void> next) { flight.emplace(std::move(next)); }

    Holder& holder;
    Taking how;
    codecs::Json json;
    Pace pace;
    talcite::Loop& loop;

    std::optional<std::string> current;
    std::uint64_t generation = 0;
    int changes = 0;
    std::optional<Visit> visit;
    std::optional<talcite::fs::File> file;
    std::optional<talcite::Promise<void>> flight;
    std::map<std::string, Clock::time_point> next_try;
};

// Creates a fetcher over the daemon's fetches; it does nothing until the first `synced`.
Fetcher::Fetcher(Holder& holder, Taking how, codecs::Json json, Pace pace, talcite::Loop& loop)
    : held_(std::make_shared<Held>(holder, std::move(how), std::move(json), pace, loop)) {}

// Takes in the daemon's current list of fetches and starts the next one when nothing runs.
void Fetcher::synced(const std::vector<Fetch>& all) { held_->synced(all); }

// The id of the fetch in progress, if any.
std::optional<std::string> Fetcher::running() const { return held_->current; }

// The user asks for a try now: the pause after a fetch's trouble is dropped.
void Fetcher::hurried(const std::string& id) { held_->next_try.erase(id); }

// A new sieve from twa's settings, for every following forest.
void Fetcher::sieved(Sieve sieve) { held_->how.sieve = std::move(sieve); }

// Stops the current talk, if one is running.
void Fetcher::close() { held_->stopped(); }

}
