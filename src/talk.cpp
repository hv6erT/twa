#include "twa/talk.hpp"

#include <deque>
#include <exception>
#include <mutex>
#include <vector>

#include "talcite/trouble.hpp"

#include "flights.hpp"

// **Rozmowa twa z demonem** (S1b): wiadomości JSON w ramkach nad gniazdem lokalnym. Ramka to
// długość w czterech bajtach (od najstarszego) i treść; ramka dłuższa niż mebibajt to zerwana
// rozmowa, nie wiadomość — inaczej obcy rozmówca kazałby nam trzymać w pamięci, ile zechce.
//
// **Pisanie po kolei.** Gniazdo pisze jedno naraz, a demon odpowiada na pytanie i rozsyła zdarzenia
// z różnych miejsc — więc `said` kładzie ramkę do kolejki od razu, na wątku wołającego, i to
// kolejność wołań jest kolejnością na drucie. Obietnica mówi, kiedy ramka poszła; kto jej nie
// potrzebuje, może ją puścić, a ramka i tak pójdzie. Pierwszy kłopot pisania zrywa rozmowę: reszta
// kolejki dostaje odmowę, a czytający — koniec strumienia albo odmowę.
//
// **Czytanie** — jedno naraz, jak w gnieździe. Pustka z `heard` to rozmówca, który skończył po
// pełnej ramce; urwana ramka to odmowa.
namespace twa::share {

namespace {

constexpr std::size_t reading = 64 * 1024;

// Wynik jednej wysłanej ramki — czeka na kogoś, kto o niego zapyta, albo na ramkę, która pójdzie.
struct Sent {
    std::mutex guard;
    bool over = false;
    std::exception_ptr why;
    std::optional<talcite::Promise<void>::Resolve> resolve;
    std::optional<talcite::Reject> reject;

    void settled(std::exception_ptr failure) {
        std::optional<talcite::Promise<void>::Resolve> resolving;
        std::optional<talcite::Reject> rejecting;

        {
            const std::lock_guard<std::mutex> kept{guard};

            if (over) return;

            over = true;
            why = failure;
            resolving.swap(resolve);
            rejecting.swap(reject);
        }

        if (failure && rejecting) (*rejecting)(failure);
        else if (!failure && resolving) (*resolving)();
    }

    talcite::Promise<void> promised(const std::shared_ptr<Sent>& self) {
        return talcite::Promise<void>{[self](auto resolve, auto reject) {
            std::unique_lock<std::mutex> kept{self->guard};

            if (!self->over) {
                self->resolve.emplace(std::move(resolve));
                self->reject.emplace(std::move(reject));

                return;
            }

            const std::exception_ptr failure = self->why;

            kept.unlock();

            if (failure) reject(failure);
            else resolve();
        }};
    }
};

struct Out {
    talcite::Bytes bytes;
    std::shared_ptr<Sent> sent;
};

talcite::Promise<void> refused(const char* why) {
    return talcite::Promise<void>{[why](auto, auto reject) { reject(why); }};
}

}

struct Talk::Held {
    talcite::net::Stream stream;
    codecs::Json json;

    std::mutex guard;
    std::deque<Out> queue;
    bool writing = false;
    bool broken = false;
    Flights flights;

    talcite::Bytes pending;

    Held(talcite::net::Stream given, codecs::Json coder) : stream(std::move(given)), json(std::move(coder)) {}

    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;

    // Rozmowa, której nikt już nie trzyma, zamyka gniazdo — drugi koniec dostaje koniec strumienia,
    // a nie ciszę do końca świata.
    ~Held() { stream.close(); }

    // Zerwana rozmowa: gniazdo zamknięte, kolejka z odmową.
    static void broke(const std::shared_ptr<Held>& self, const std::exception_ptr& why) {
        std::deque<Out> left;

        {
            const std::lock_guard<std::mutex> kept{self->guard};

            self->broken = true;
            self->writing = false;
            left.swap(self->queue);
        }

        // Zamyka kopia: zerwanie przychodzi naraz z pompy (w puli) i z `close` (z wątku pętli), a samo
        // `Stream::close` zeruje uchwyt obiektu, na którym je wołano. Kopia zamyka to samo gniazdo,
        // a pole, z którego czytają pompa i `kindred`, zostaje nietknięte do końca rozmowy.
        talcite::net::Stream closing = self->stream;

        closing.close();

        for (Out& each : left) each.sent->settled(why);
    }

    // Następna ramka z kolejki; pusta kolejka kończy pisanie, aż `said` je obudzi.
    static void pumped(const std::shared_ptr<Held>& self) {
        talcite::Bytes next;

        {
            const std::lock_guard<std::mutex> kept{self->guard};

            if (self->queue.empty() || self->broken) {
                self->writing = false;

                return;
            }

            next = self->queue.front().bytes;
        }

        const std::weak_ptr<Held> weak = self;
        const std::uint64_t mine = self->flights.opened();

        talcite::Promise<void> step = self->stream.write(std::move(next), talcite::net::Patience{0})
                                          .then([weak, mine] {
                                              const std::shared_ptr<Held> held = weak.lock();

                                              if (!held) return;

                                              std::shared_ptr<Sent> done;

                                              {
                                                  const std::lock_guard<std::mutex> kept{held->guard};

                                                  if (!held->queue.empty()) {
                                                      done = held->queue.front().sent;
                                                      held->queue.pop_front();
                                                  }
                                              }

                                              if (done) done->settled(nullptr);

                                              held->flights.closed(mine);
                                              pumped(held);
                                          })
                                          .fail([weak, mine](const std::exception& why) {
                                              const std::shared_ptr<Held> held = weak.lock();

                                              if (!held) return;

                                              held->flights.closed(mine);
                                              broke(held, std::make_exception_ptr(talcite::Trouble{why.what()}));
                                          });

        self->flights.held(mine, step);
        step.start();
    }

    // Jedna ramka: z tego, co już przyszło, albo po następnym kawałku z gniazda.
    static talcite::Promise<std::optional<talcite::Bytes>> framing(const std::shared_ptr<Held>& self) {
        try {
            if (std::optional<talcite::Bytes> got = unframed(self->pending))
                return talcite::Promise<std::optional<talcite::Bytes>>{
                    [got = std::move(*got)](auto resolve, auto) mutable { resolve(std::optional{std::move(got)}); }};
        } catch (...) {
            return talcite::Promise<std::optional<talcite::Bytes>>{
                [why = std::current_exception()](auto, auto reject) { reject(why); }};
        }

        return self->stream.read(reading, talcite::net::Patience{0})
            .then([self](talcite::Bytes got) -> talcite::Promise<std::optional<talcite::Bytes>> {
                if (got.empty()) {
                    if (!self->pending.empty()) throw talcite::Trouble{"The talk ended in the middle of a frame."};

                    return talcite::Promise<std::optional<talcite::Bytes>>{
                        [](auto resolve, auto) { resolve(std::optional<talcite::Bytes>{}); }};
                }

                self->pending.insert(self->pending.end(), got.begin(), got.end());

                return framing(self);
            });
    }
};

talcite::Bytes framed(const talcite::Bytes& body) {
    if (body.size() > widest_frame) throw talcite::Trouble{"The message is too long for one frame."};

    const auto much = static_cast<std::uint32_t>(body.size());

    talcite::Bytes made{std::byte(much >> 24), std::byte((much >> 16) & 0xff), std::byte((much >> 8) & 0xff),
                        std::byte(much & 0xff)};

    made.insert(made.end(), body.begin(), body.end());

    return made;
}

// Pełna ramka z początku tego, co przyszło — wyjęta — albo pustka, gdy jeszcze nie cała.
std::optional<talcite::Bytes> unframed(talcite::Bytes& pending) {
    if (pending.size() < 4) return std::nullopt;

    const std::size_t much = (std::to_integer<std::size_t>(pending[0]) << 24) | (std::to_integer<std::size_t>(pending[1]) << 16) |
                             (std::to_integer<std::size_t>(pending[2]) << 8) | std::to_integer<std::size_t>(pending[3]);

    if (much > widest_frame) throw talcite::Trouble{"The other side sent a frame too long to take."};

    if (pending.size() - 4 < much) return std::nullopt;

    talcite::Bytes made(pending.begin() + 4, pending.begin() + 4 + static_cast<std::ptrdiff_t>(much));

    pending.erase(pending.begin(), pending.begin() + 4 + static_cast<std::ptrdiff_t>(much));

    return made;
}

Talk::Talk(talcite::net::Stream stream, codecs::Json json)
    : held_(std::make_shared<Held>(std::move(stream), std::move(json))) {}

talcite::Promise<void> Talk::said(talcite::json::Value what) const {
    if (!held_) return refused("The talk is closed.");

    talcite::Bytes body;

    try {
        body = framed(held_->json.encoded(what));
    } catch (...) {
        return talcite::Promise<void>{[why = std::current_exception()](auto, auto reject) { reject(why); }};
    }

    const auto sent = std::make_shared<Sent>();

    bool start = false;

    {
        const std::lock_guard<std::mutex> kept{held_->guard};

        if (held_->broken) return refused("The talk is broken.");

        held_->queue.push_back(Out{std::move(body), sent});

        start = !held_->writing;
        held_->writing = true;
    }

    if (start) Held::pumped(held_);

    return sent->promised(sent);
}

talcite::Promise<std::optional<talcite::json::Value>> Talk::heard() const {
    if (!held_)
        return talcite::Promise<std::optional<talcite::json::Value>>{[](auto, auto reject) { reject("The talk is closed."); }};

    const std::shared_ptr<Held> self = held_;

    return Held::framing(self).then([self](std::optional<talcite::Bytes> body) -> std::optional<talcite::json::Value> {
        if (!body) return std::nullopt;

        return self->json.decoded(*body);
    });
}

std::optional<bool> Talk::kindred() const { return held_ ? held_->stream.kindred() : std::nullopt; }

// Zamknięcie zrywa rozmowę dla wszystkich kopii uchwytu, ale uchwytu nie zeruje: kopia, której
// używa w tej chwili inny wątek (pytanie w locie), widzi zerwaną rozmowę i odmawia, zamiast sięgać
// do pustego wskazania.
void Talk::close() {
    if (held_) Held::broke(held_, std::make_exception_ptr(talcite::Trouble{"The talk is closed."}));
}

}
