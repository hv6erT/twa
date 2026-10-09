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

// **twa po stronie rozmowy z demonem** (S1b). `reached` łączy się z demonem, który już działa —
// pustka, gdy nikt nie słucha. `summoned` budzi go, gdy trzeba: puszcza program wolno
// (`Child::detached`) i puka do gniazda, aż demon wstanie albo minie cierpliwość. Dwie kopie twa
// budzące demona naraz nie szkodzą — druga kopia demona trafi na blokadę i skończy od razu.
//
// Pytanie (`asked`) dostaje odpowiedź po numerze, więc może ich lecieć kilka naraz. Zdarzenia
// (`told`) czekają w kolejce na tego, kto zapyta — najwyżej tysiąc; starsze przepadają, bo ważne
// jest tylko ostatnie zdanie o stanie. Koniec rozmowy odmawia wszystkim, którzy czekają.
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

    ~Held() { talk.close(); }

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

    // Odpowiedź do tego, kto pytał; zdarzenie do tego, kto czeka, albo do kolejki.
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

// Jedno pukanie: rozmowa albo pustka, nigdy odmowa — nikt nie słucha to wynik, nie kłopot.
// `all_settled` czeka na koniec łączenia bez względu na wynik, a rozstrzygnięta obietnica oddaje
// wynik od ręki. Po drugiej stronie musi być ten sam użytkownik: na starszym Windows adres demona to
// rura nazwana, a nazwy rur są wspólne dla całej maszyny — ktoś inny mógłby udawać demona, a do
// demona idą kody zaproszeń.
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

talcite::Promise<Link> waited(stdfs::path runtime, codecs::Json json, std::chrono::steady_clock::time_point until) {
    return Link::reached(runtime, json).then([runtime, json, until](std::optional<Link> got) -> talcite::Promise<Link> {
        if (got) return talcite::Promise<Link>{[one = std::move(*got)](auto resolve, auto) { resolve(one); }};

        if (std::chrono::steady_clock::now() >= until) throw talcite::Trouble{"twad did not answer."};

        return talcite::Time::later(knocking).then([runtime, json, until] { return waited(runtime, json, until); });
    });
}

}

talcite::Promise<std::optional<Link>> Link::reached(stdfs::path runtime, codecs::Json json) {
    return knocked(runtime).then([json](std::optional<talcite::net::Stream> one) -> std::optional<Link> {
        if (!one) return std::nullopt;

        const auto held = std::make_shared<Held>(Talk{std::move(*one), json});

        Held::read(held);

        return Link{held};
    });
}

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

        // Kłopot pisania zrywa rozmowę, a jej koniec odmówi temu pytaniu — tu nie ma czego robić.
        static_cast<void>(self->talk.said(Value{std::move(message)}));
    }};
}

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

void Link::close() {
    if (!held_) return;

    held_->talk.close();
    held_.reset();
}

}
