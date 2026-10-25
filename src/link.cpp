#include "twa/link.hpp"

#include <chrono>
#include <cstdint>
#include <deque>
#include <exception>
#include <map>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include "talcite/address.hpp"
#include "talcite/fs.hpp"
#include "talcite/stream.hpp"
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
// `summoned` also makes sure the daemon speaks this build's talk (`talk_version`): it greets every
// daemon it reaches, and one of another version, left running by the previous build, is asked to
// quit, and ours is woken in its place. Before, twa never looked at the version the greeting
// carried, so after an update the old daemon kept answering the new program, and a request it did
// not know came back as a refusal with no word of why. The one that quits holds its lock until it
// has saved and closed everything, and a copy woken meanwhile ends at once; so ours is woken again
// every `rewaking` until one answers.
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

constexpr std::chrono::milliseconds greeting{2000};

constexpr std::chrono::milliseconds rewaking{1000};

constexpr talcite::net::Patience connecting{2000};

}

struct Link::Held {
    struct Waiting {
        talcite::Settle<Answer> settle;
    };

    struct Listening {
        talcite::Settle<Value> settle;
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
                                          .recover([weak, mine](const std::exception& why) {
                                              const std::shared_ptr<Held> held = weak.lock();

                                              if (!held) return;

                                              held->flights.closed(mine);
                                              ended(held, std::make_exception_ptr(talcite::Trouble{why.what()}));
                                          });

        self->flights.held(mine, std::move(next));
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

            (void)asker->settle.value(std::move(made));

            return;
        }

        if (talcite::json::member(got, "event") == nullptr) return;

        // A listener that gave up its promise takes nothing: the event goes to the next one, or to
        // the queue.
        for (;;) {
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

            if (listener->settle.value(got)) return;
        }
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

        for (auto& [number, one] : askers) (void)one.settle.fail(why);

        for (Listening& one : listeners) (void)one.settle.fail(why);
    }
};

namespace {

// One knock: a conversation or nothing, never a rejection, since nobody listening is a result, not
// a trouble. `outcome` waits for the connection attempt to end whatever its result. The other side
// must be the same user: on older Windows the daemon's address is a named pipe, and pipe names are
// shared by the whole machine, so someone else could pretend to be the daemon, and invitation codes
// go to the daemon.
talcite::Promise<std::optional<talcite::net::Stream>> knocked(const stdfs::path& runtime) {
    return talcite::net::Stream::connect(talcite::net::Address::local(talcite::fs::to_string(socket_in(runtime))), connecting)
        .outcome()
        .then([](talcite::Outcome<talcite::net::Stream> got) -> std::optional<talcite::net::Stream> {
            if (!got.ok()) return std::nullopt;

            talcite::net::Stream made = std::move(got).value();

            if (ours(made.kindred())) return made;

            made.close();

            return std::nullopt;
        });
}

// The version a daemon names when greeted; zero when it names none, and when no greeting comes
// within `greeting` (the conversation broke, or the daemon is stuck). Version 1 was the first.
talcite::Promise<std::int64_t> greeted(const Link& link) {
    return link.asked("hello").timeout(greeting).outcome().then([](talcite::Outcome<Answer> got) -> std::int64_t {
        if (!got.ok() || !got.value().ok) return 0;

        const Value* version = talcite::json::member(*got.value().ok, "version");
        const std::int64_t* number = version != nullptr ? version->integer() : nullptr;

        return number != nullptr ? *number : 0;
    });
}

// What the search for a daemon of this build carries from one knock to the next: where to knock,
// the program to wake, the deadline, and when ours may be woken again.
struct Seeking {
    stdfs::path runtime;
    codecs::Json json;
    talcite::Command daemon;
    std::chrono::steady_clock::time_point until;
    std::chrono::steady_clock::time_point wake{};
};

talcite::Promise<Link> sought(Seeking how);

// The next knock after nobody (or no daemon of this build) answered: ours is woken when it is time,
// then a knock after `knocking`. Fails once the deadline has passed, and at once when the program
// cannot be started.
talcite::Promise<Link> knocked_again(Seeking how) {
    const auto now = std::chrono::steady_clock::now();

    if (now >= how.until) throw talcite::Trouble{"twad did not answer."};

    if (now < how.wake) return talcite::later(knocking).then([how] { return sought(how); });

    how.wake = now + rewaking;

    return talcite::Child::detached(how.daemon).then([how](std::int64_t) {
        return talcite::later(knocking).then([how] { return sought(how); });
    });
}

// One knock: a daemon of this build is the link; any other (another version, or one that does not
// greet) is asked to quit and let go, and the search goes on.
talcite::Promise<Link> sought(Seeking how) {
    return Link::reached(how.runtime, how.json).then([how](std::optional<Link> got) -> talcite::Promise<Link> {
        if (!got) return knocked_again(how);

        Link one = std::move(*got);

        return greeted(one).then([how, one](std::int64_t version) mutable -> talcite::Promise<Link> {
            if (version == talk_version) return talcite::ready(Link(one));

            return one.asked("quit").timeout(greeting).outcome().then([how, one](const talcite::Outcome<Answer>&) mutable {
                one.close();

                return knocked_again(how);
            });
        });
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

// Connects to a daemon of this build, starting it detached when none is running and putting it in
// the place of one of another version, and waits for it at most `patience`.
talcite::Promise<Link> Link::summoned(stdfs::path runtime, codecs::Json json, talcite::Command daemon,
                                      std::chrono::milliseconds patience) {
    return sought(Seeking{std::move(runtime), std::move(json), std::move(daemon), std::chrono::steady_clock::now() + patience});
}

// Sends a request with its own number and the fields of `with`; the promise settles when the
// answer with that number comes back, or rejects when the conversation is over.
talcite::Promise<Answer> Link::asked(std::string ask, Object with) const {
    const std::shared_ptr<Held> self = held_;

    if (!self) return talcite::failed<Answer>(std::make_exception_ptr(talcite::Rejected{"The link to twad is closed."}));

    talcite::Promise<Answer> made;
    std::int64_t number = 0;

    {
        const std::lock_guard<std::mutex> kept{self->guard};

        if (self->over) return talcite::failed<Answer>(self->why);

        auto [promise, settle] = talcite::promised<Answer>();

        made = std::move(promise);
        number = ++self->numbered;
        self->waiting.emplace(number, Held::Waiting{std::move(settle)});
    }

    Object message{{"id", Value{number}}, {"ask", Value{std::move(ask)}}};

    for (Member& one : with) message.push_back(std::move(one));

    // A failed write breaks the conversation, and its end rejects this request; there is nothing
    // to do here. The frame goes out whether or not anyone keeps this promise.
    static_cast<void>(self->talk.said(Value{std::move(message)}));

    return made;
}

// The next event from the daemon: from the queue when one waits there, otherwise the next one to
// come. Rejects when the conversation is over and the queue is empty.
talcite::Promise<Value> Link::told() const {
    const std::shared_ptr<Held> self = held_;

    if (!self) return talcite::failed<Value>(std::make_exception_ptr(talcite::Rejected{"The link to twad is closed."}));

    const std::lock_guard<std::mutex> kept{self->guard};

    if (!self->events.empty()) {
        Value one = std::move(self->events.front());

        self->events.pop_front();

        return talcite::ready(std::move(one));
    }

    if (self->over) return talcite::failed<Value>(self->why);

    auto [made, settle] = talcite::promised<Value>();

    self->listening.push_back(Held::Listening{std::move(settle)});

    return std::move(made);
}

// Closes the conversation and lets go of it; the link is closed afterwards.
void Link::close() {
    if (!held_) return;

    held_->talk.close();
    held_.reset();
}

}
