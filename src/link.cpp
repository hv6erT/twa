#include "twa/link.hpp"

#include <cstdint>
#include <deque>
#include <exception>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

#include "talcite/address.hpp"
#include "talcite/fs.hpp"
#include "talcite/stream.hpp"
#include "talcite/time.hpp"
#include "talcite/trouble.hpp"
#include "twa/daemon.hpp"
#include "twa/talk.hpp"

#include "flights.hpp"

// twa's side of the conversation with the daemon. `reached` connects to a daemon that is already
// running, and gives nothing when no one listens. `summoned` wakes it when needed: it lets the
// program run on its own (`Child::detached`) and knocks at the socket until the daemon is up or
// patience runs out. Two copies of twa waking the daemon at once do no harm: the second copy of
// the daemon runs into the lock and ends at once.
//
// A request (`asked`) gets its answer by number, so several can be in flight at once. Events
// (`told`) wait in a queue for whoever asks for them, a thousand at most; older ones are dropped,
// because only the latest word about the state matters. The end of the conversation rejects
// everyone who is still waiting.
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::size_t events_kept = 1000;

constexpr std::chrono::milliseconds knocking{100};

constexpr talcite::net::Patience connecting{2000};

}

struct Link::Held {
    struct Waiting {
        talcite::Promise<Answer>::Resolve resolve;
        talcite::Reject reject;
    };

    struct Listening {
        talcite::Promise<Value>::Resolve resolve;
        talcite::Reject reject;
    };

    Talk talk;

    std::mutex guard;
    std::int64_t numbered = 0;
    std::map<std::int64_t, Waiting> waiting;
    std::deque<Value> events;
    std::deque<Listening> listening;
    bool over = false;
    std::exception_ptr why;

    Flights flights;

    explicit Held(Talk given) : talk(std::move(given)) {}

    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;

    // Closes the conversation when the last copy of the link lets go of it.
    ~Held() { talk.close(); }

    // Reads the next message from the daemon and hands it on, then reads again. A closed or failed
    // conversation ends the link for everyone waiting. The pending read is held in `flights`, which
    // keeps its promise alive until it settles.
    static void read(const std::shared_ptr<Held>& self) {
        const std::weak_ptr<Held> weak = self;
        const std::uint64_t mine = self->flights.opened();

        talcite::Promise<void> next = self->talk.heard()
                                          .then([weak, mine](std::optional<Value> got) {
                                              const std::shared_ptr<Held> held = weak.lock();

                                              if (!held) return;

                                              held->flights.closed(mine);

                                              if (!got) {
                                                  ended(held, std::make_exception_ptr(talcite::Trouble{"twad ended the talk."}));

                                                  return;
                                              }

                                              heard(held, std::move(*got));
                                              read(held);
                                          })
                                          .fail([weak, mine](const std::exception& why) {
                                              const std::shared_ptr<Held> held = weak.lock();

                                              if (!held) return;

                                              held->flights.closed(mine);
                                              ended(held, std::make_exception_ptr(talcite::Trouble{why.what()}));
                                          });

        self->flights.held(mine, next);
        next.start();
    }

    // An answer goes to whoever asked; an event goes to whoever waits for one, or to the queue. An
    // answer without `ok` and without an error counts as the error "bad".
    static void heard(const std::shared_ptr<Held>& self, Value got) {
        if (const Value* re = talcite::json::member(got, "re"); re != nullptr && re->integer() != nullptr) {
            std::optional<Waiting> asker;

            {
                const std::lock_guard<std::mutex> kept{self->guard};

                const auto found = self->waiting.find(*re->integer());

                if (found == self->waiting.end()) return;

                asker.emplace(std::move(found->second));
                self->waiting.erase(found);
            }

            Answer made;

            if (const Value* ok = talcite::json::member(got, "ok"); ok != nullptr) made.ok = *ok;

            if (const Value* error = talcite::json::member(got, "error"); error != nullptr && error->string() != nullptr)
                made.error = *error->string();

            if (!made.ok && made.error.empty()) made.error = "bad";

            asker->resolve(std::move(made));

            return;
        }

        if (talcite::json::member(got, "event") == nullptr) return;

        std::optional<Listening> listener;

        {
            const std::lock_guard<std::mutex> kept{self->guard};

            if (self->listening.empty()) {
                self->events.push_back(std::move(got));

                if (self->events.size() > events_kept) self->events.pop_front();

                return;
            }

            listener.emplace(std::move(self->listening.front()));
            self->listening.pop_front();
        }

        listener->resolve(std::move(got));
    }

    // Ends the conversation once: everyone waiting for an answer or an event is rejected with the
    // reason, and later requests are rejected with it too.
    static void ended(const std::shared_ptr<Held>& self, const std::exception_ptr& why) {
        std::map<std::int64_t, Waiting> askers;
        std::deque<Listening> listeners;

        {
            const std::lock_guard<std::mutex> kept{self->guard};

            if (self->over) return;

            self->over = true;
            self->why = why;
            askers.swap(self->waiting);
            listeners.swap(self->listening);
        }

        for (auto& [number, one] : askers) one.reject(why);

        for (Listening& one : listeners) one.reject(why);
    }
};

namespace {

// One knock: a conversation or nothing, never a rejection, since nobody listening is a result, not
// a trouble. `all_settled` waits for the connection attempt to end whatever its outcome, and a
// settled promise gives its result at once. The other side must be the same user: on older
// Windows the daemon's address is a named pipe, and pipe names are shared by the whole machine,
// so someone else could pretend to be the daemon, and invitation codes go to the daemon.
talcite::Promise<std::optional<talcite::net::Stream>> knocked(const stdfs::path& runtime) {
    talcite::Promise<talcite::net::Stream> joining =
        talcite::net::Stream::connect(talcite::net::Address::local(talcite::fs::to_string(socket_in(runtime))), connecting);

    return talcite::Promise<void>::all_settled(joining).then([joining]() mutable -> std::optional<talcite::net::Stream> {
        try {
            talcite::net::Stream made = joining.await();

            if (ours(made.kindred())) return made;

            made.close();
        } catch (const std::exception&) {
        }

        return std::nullopt;
    });
}

// Knocks every `knocking` until the daemon answers, and fails once `until` has passed.
talcite::Promise<Link> waited(stdfs::path runtime, codecs::Json json, std::chrono::steady_clock::time_point until) {
    return Link::reached(runtime, json).then([runtime, json, until](std::optional<Link> got) -> talcite::Promise<Link> {
        if (got) return talcite::Promise<Link>{[one = std::move(*got)](auto resolve, auto) { resolve(one); }};

        if (std::chrono::steady_clock::now() >= until) throw talcite::Trouble{"twad did not answer."};

        return talcite::Time::later(knocking).then([runtime, json, until] { return waited(runtime, json, until); });
    });
}

}

// Connects to a daemon that is already running and starts reading from it; nothing when no one
// listens.
talcite::Promise<std::optional<Link>> Link::reached(stdfs::path runtime, codecs::Json json) {
    return knocked(runtime).then([json](std::optional<talcite::net::Stream> one) -> std::optional<Link> {
        if (!one) return std::nullopt;

        const auto held = std::make_shared<Held>(Talk{std::move(*one), json});

        Held::read(held);

        return Link{held};
    });
}

// Connects to the daemon, starting it detached first when it is not running, and waits for it at
// most `patience`.
talcite::Promise<Link> Link::summoned(stdfs::path runtime, codecs::Json json, talcite::Command daemon,
                                      std::chrono::milliseconds patience) {
    return reached(runtime, json)
        .then([runtime, json, daemon = std::move(daemon), patience](std::optional<Link> got) -> talcite::Promise<Link> {
            if (got) return talcite::Promise<Link>{[one = std::move(*got)](auto resolve, auto) { resolve(one); }};

            const auto until = std::chrono::steady_clock::now() + patience;

            return talcite::Child::detached(daemon).then(
                [runtime, json, until](std::int64_t) { return waited(runtime, json, until); });
        });
}

// Sends a request with its own number and the fields of `with`; the promise settles when the
// answer with that number comes back, or rejects when the conversation is over.
talcite::Promise<Answer> Link::asked(std::string ask, Object with) const {
    const std::shared_ptr<Held> self = held_;

    return talcite::Promise<Answer>{[self, ask = std::move(ask), with = std::move(with)](auto resolve, auto reject) mutable {
        if (!self) {
            reject("The link to twad is closed.");

            return;
        }

        std::int64_t number = 0;

        {
            const std::lock_guard<std::mutex> kept{self->guard};

            if (self->over) {
                reject(self->why);

                return;
            }

            number = ++self->numbered;
            self->waiting.emplace(number, Held::Waiting{std::move(resolve), reject});
        }

        Object message{{"id", Value{number}}, {"ask", Value{ask}}};

        for (Member& one : with) message.push_back(std::move(one));

        // A failed write breaks the conversation, and its end rejects this request; there is
        // nothing to do here.
        static_cast<void>(self->talk.said(Value{std::move(message)}));
    }};
}

// The next event from the daemon: from the queue when one waits there, otherwise the next one to
// come. Rejects when the conversation is over and the queue is empty.
talcite::Promise<Value> Link::told() const {
    const std::shared_ptr<Held> self = held_;

    return talcite::Promise<Value>{[self](auto resolve, auto reject) {
        if (!self) {
            reject("The link to twad is closed.");

            return;
        }

        std::unique_lock<std::mutex> kept{self->guard};

        if (!self->events.empty()) {
            Value one = std::move(self->events.front());

            self->events.pop_front();
            kept.unlock();

            resolve(std::move(one));

            return;
        }

        if (self->over) {
            const std::exception_ptr why = self->why;

            kept.unlock();
            reject(why);

            return;
        }

        self->listening.push_back(Held::Listening{std::move(resolve), reject});
    }};
}

// Closes the conversation and lets go of it; the link is closed afterwards.
void Link::close() {
    if (!held_) return;

    held_->talk.close();
    held_.reset();
}

}
