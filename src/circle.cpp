#include "circle.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <exception>
#include <map>
#include <optional>
#include <utility>

#include "talcite/random.hpp"
#include "twa/fetch.hpp"
#include "twa/visit.hpp"

#include "reach.hpp"

// Conversations with friends, from our side. There are three kinds, one at a time, in order:
//
// - a request for friendship: the code of the invitation that allows it, our half of the key and
//   our addresses; the other side's half and its addresses come back. A trouble (network, paused)
//   is retried after `Pace::retry` while the word is still there; a lasting refusal stays in the
//   friend with its reason, and the word is erased;
// - a call (ping) at the user's request: to the remembered addresses and the beacon on this
//   network; what comes back is where the friend is now. The refusal "unknown" means the friend no
//   longer knows us;
// - a farewell on removal: on a copy, because the friend leaves the record at once, while the
//   farewell may take a while or never arrive; then the other side learns at the next call.
//
// Every step ends on the daemon's loop and looks the friend up again by id, since it may have gone
// in the meantime. The daemon's friends are reached through `Kith`, from the loop's thread only; a
// pointer it returns lives until the end of the current step, and `Kith::friended` saves the change
// and announces it.
namespace twa::share {

namespace {

using Clock = std::chrono::steady_clock;

enum class Kind : std::uint8_t { ask, call, farewell };

struct Job {
    Kind kind = Kind::ask;
    std::string id;
    std::optional<Friend> gone;
};

// The wall-clock time now, to whole seconds: the moment a friend was last seen.
std::chrono::sys_seconds now() { return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()); }

// The reason of a failure: the other side's word for a refusal, otherwise the exception's text.
std::string reason_of(const std::exception& why) {
    if (const auto* refusal = dynamic_cast<const Refused*>(&why)) return refusal->reason();

    return why.what();
}

// A refusal to a call means something other than one to an invitation: an unknown id is a friend
// who no longer knows us, and a failed handshake means the keys have drifted apart.
std::string called_reason(const std::exception& why) {
    const std::string reason = reason_of(why);

    if (reason == "unknown") return "unknown-friend";

    if (reason == "denied") return "wrong-key";

    return reason;
}

}

struct Circle::Held : std::enable_shared_from_this<Held> {
    Held(Kith& kith_given, Taking how_given, codecs::Json json_given, Pace pace_given, talcite::Loop& loop_given)
        : kith(kith_given), how(std::move(how_given)), json(std::move(json_given)), pace(pace_given), loop(loop_given) {}

    // Queues a request for every friend still asking whose retry time has come, then starts the
    // next conversation.
    void synced(const std::vector<Friend>& all) {
        const Clock::time_point at = Clock::now();

        for (const Friend& one : all) {
            if (bond(one) != Bond::asking || queued(Kind::ask, one.id)) continue;

            if (const auto later = next_try.find(one.id); later != next_try.end() && at < later->second) continue;

            jobs.push_back(Job{Kind::ask, one.id, std::nullopt});
        }

        next();
    }

    // Whether a conversation of this kind with this friend is running or waiting.
    [[nodiscard]] bool queued(Kind kind, const std::string& id) const {
        if (current && current->kind == kind && current->id == id) return true;

        return std::any_of(jobs.begin(), jobs.end(), [kind, &id](const Job& one) { return one.kind == kind && one.id == id; });
    }

    // Starts the first waiting conversation, unless one is running or the circle is closed.
    void next() {
        if (current || jobs.empty() || closed) return;

        current = std::move(jobs.front());
        jobs.pop_front();

        if (current->kind == Kind::ask) return asked();

        if (current->kind == Kind::call) return called();

        farewelled();
    }

    // Ends the current conversation and moves on to the next.
    void finished() {
        current.reset();
        working.reset();
        next();
    }

    // Keeps the promise of the current conversation, so that `close` can cancel it, and starts it.
    void step(talcite::Promise<void> one) {
        working.emplace(one);
        one.start();
    }

    // The request for friendship: finds the friend, sends our half of the key and our addresses,
    // and on success derives the shared key and erases the invitation word. A lasting refusal is
    // kept with its reason; any other failure is retried later.
    void asked() {
        Friend* one = kith.kin(current->id);

        if (one == nullptr || bond(*one) != Bond::asking) return finished();

        const std::string id = one->id;
        const Code code = one->code;
        const std::vector<std::string> before = one->reaches;
        const std::string person = kith.person();
        const Bearings ours = kith.bearings();
        const talcite::Bytes mine = talcite::random(friend_key_size);
        const Taking kept = how;
        const codecs::Json coder = json;
        const std::weak_ptr<Held> weak = weak_from_this();

        step(whereabouts(before, code.label, false, kept, coder)
                 .then([code, person, kept, coder](std::vector<talcite::net::Address> found) {
                     return visited(std::move(found), code, person, kept, coder);
                 })
                 .then([id, mine, ours](Reached reached) {
                     return reached.visit.befriend(id, mine, ours).then([reached](Befriended got) mutable {
                         reached.visit.close();

                         return std::pair{reached.where, std::move(got)};
                     });
                 })
                 .on(loop)
                 .then([weak, id, mine](const std::pair<talcite::net::Address, Befriended>& got) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     if (Friend* one = self->kith.kin(id); one != nullptr && bond(*one) == Bond::asking) {
                         std::vector<std::string> told{got.first.spelled()};

                         told.insert(told.end(), got.second.reaches.begin(), got.second.reaches.end());

                         one->key = friend_key(id, mine, got.second.half);
                         one->code.word.assign(one->code.word.size(), '\0');
                         one->code.word.clear();
                         one->reaches = remembered(one->reaches, told);
                         one->seen = now();
                         one->trouble.clear();
                         self->next_try.erase(id);
                         self->kith.friended();
                     }

                     self->finished();
                 })
                 .fail([weak, id](const std::exception& why) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     if (Friend* one = self->kith.kin(id); one != nullptr && bond(*one) == Bond::asking) {
                         const std::string reason = reason_of(why);

                         if (dynamic_cast<const Refused*>(&why) != nullptr && lasting(reason)) {
                             one->refusal = reason;
                             one->code.word.assign(one->code.word.size(), '\0');
                             one->code.word.clear();
                         } else {
                             one->trouble = reason;
                             self->next_try[id] = Clock::now() + self->pace.retry;
                         }

                         self->kith.friended();
                     }

                     self->finished();
                 }));
    }

    // The call: reaches an agreed friend and swaps addresses, so that we remember where the friend
    // is now. A failure stays in the friend as its trouble.
    void called() {
        Friend* one = kith.kin(current->id);

        if (one == nullptr || bond(*one) != Bond::agreed) return finished();

        const std::string id = one->id;
        const Kin knock{id, one->key};
        const std::string person = kith.person();
        const Bearings ours = kith.bearings();
        const Taking kept = how;
        const codecs::Json coder = json;
        const std::weak_ptr<Held> weak = weak_from_this();

        step(whereabouts(one->reaches, friend_label(id), true, kept, coder)
                 .then([knock, person, kept, coder](std::vector<talcite::net::Address> found) {
                     return visited(std::move(found), knock, person, kept, coder);
                 })
                 .then([ours](Reached reached) {
                     return reached.visit.pinged(ours).then([reached](std::vector<std::string> theirs) mutable {
                         reached.visit.close();

                         std::vector<std::string> told{reached.where.spelled()};

                         told.insert(told.end(), theirs.begin(), theirs.end());

                         return told;
                     });
                 })
                 .on(loop)
                 .then([weak, id](const std::vector<std::string>& told) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     if (Friend* one = self->kith.kin(id); one != nullptr && bond(*one) == Bond::agreed) {
                         one->reaches = remembered(one->reaches, told);
                         one->seen = now();
                         one->trouble.clear();
                         self->kith.friended();
                     }

                     self->finished();
                 })
                 .fail([weak, id](const std::exception& why) {
                     const std::shared_ptr<Held> self = weak.lock();

                     if (!self) return;

                     if (Friend* one = self->kith.kin(id); one != nullptr && bond(*one) == Bond::agreed) {
                         one->trouble = called_reason(why);
                         self->kith.friended();
                     }

                     self->finished();
                 }));
    }

    // The farewell to a removed friend, sent from the copy kept in the job; its outcome does not
    // matter.
    void farewelled() {
        if (!current->gone || bond(*current->gone) != Bond::agreed) return finished();

        const Friend& gone = *current->gone;
        const Kin knock{gone.id, gone.key};
        const std::string person = kith.person();
        const Taking kept = how;
        const codecs::Json coder = json;
        const std::weak_ptr<Held> weak = weak_from_this();

        step(whereabouts(gone.reaches, friend_label(gone.id), true, kept, coder)
                 .then([knock, person, kept, coder](std::vector<talcite::net::Address> found) {
                     return visited(std::move(found), knock, person, kept, coder);
                 })
                 .then([](Reached reached) {
                     return reached.visit.unfriend().then([reached]() mutable { reached.visit.close(); });
                 })
                 .on(loop)
                 .then([weak] {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->finished();
                 })
                 .fail([weak](const std::exception&) {
                     if (const std::shared_ptr<Held> self = weak.lock()) self->finished();
                 }));
    }

    Kith& kith;
    Taking how;
    codecs::Json json;
    Pace pace;
    talcite::Loop& loop;

    std::deque<Job> jobs;
    std::optional<Job> current;
    std::optional<talcite::Promise<void>> working;
    std::map<std::string, Clock::time_point> next_try;
    bool closed = false;
};

// Our side of the conversations with friends: a request for friendship on an invitation code, a
// call to a friend (ping: where are you, do you still know us) and a farewell on removal. One
// conversation at a time.
Circle::Circle(Kith& kith, Taking how, codecs::Json json, Pace pace, talcite::Loop& loop)
    : held_(std::make_shared<Held>(kith, std::move(how), std::move(json), pace, loop)) {}

// Takes the current list of friends and queues the requests that are due.
void Circle::synced(const std::vector<Friend>& all) { held_->synced(all); }

// Queues a call to a friend, unless one is already queued or running.
void Circle::called(const std::string& id) {
    if (held_->queued(Kind::call, id)) return;

    held_->jobs.push_back(Job{Kind::call, id, std::nullopt});
    held_->next();
}

// Queues a farewell to a friend who has just been removed; the copy carries everything needed.
void Circle::farewell(Friend gone) {
    held_->jobs.push_back(Job{Kind::farewell, gone.id, std::move(gone)});
    held_->next();
}

// The forest of a mailbox at a friend's, asked for by twa. This and `told` run beside the queue,
// each on its own connection.
talcite::Promise<std::vector<Shared>> Circle::surveyed(Friend known, std::string box) {
    const Kin knock{known.id, known.key};
    const std::string person = held_->kith.person();
    const Taking kept = held_->how;
    const codecs::Json coder = held_->json;

    return whereabouts(known.reaches, friend_label(known.id), true, kept, coder)
        .then([knock, person, kept, coder](std::vector<talcite::net::Address> found) {
            return visited(std::move(found), knock, person, kept, coder);
        })
        .then([box = std::move(box)](Reached reached) {
            return reached.visit.opened(box).then([reached](std::vector<Shared> forest) mutable {
                reached.visit.close();

                return forest;
            });
        });
}

// Sends a friend a message about a mailbox (a proposal, consent, closing, "I have something new"),
// beside the queue and on its own connection.
talcite::Promise<void> Circle::told(Friend known, talcite::json::Object head) {
    const Kin knock{known.id, known.key};
    const std::string person = held_->kith.person();
    const Taking kept = held_->how;
    const codecs::Json coder = held_->json;

    return whereabouts(known.reaches, friend_label(known.id), true, kept, coder)
        .then([knock, person, kept, coder](std::vector<talcite::net::Address> found) {
            return visited(std::move(found), knock, person, kept, coder);
        })
        .then([head = std::move(head)](Reached reached) {
            return reached.visit.asked(head).then([reached](const talcite::json::Value&) mutable { reached.visit.close(); });
        });
}

// Whether a conversation is running or waiting.
bool Circle::working() const { return held_->current.has_value() || !held_->jobs.empty(); }

// Stops for good: drops the waiting conversations and cancels the running one.
void Circle::close() {
    held_->closed = true;
    held_->jobs.clear();

    if (held_->working) held_->working->cancel();

    held_->working.reset();
    held_->current.reset();
}

}
