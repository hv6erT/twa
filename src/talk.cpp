#include "twa/talk.hpp"

#include <deque>
#include <exception>
#include <mutex>
#include <vector>

#include "talcite/trouble.hpp"

#include "flights.hpp"

// The talk between twa and the daemon: JSON messages in frames over a local socket. A frame is the
// length in four bytes (most significant first) followed by the body; a frame longer than a mebibyte
// is a broken talk, not a message, or else a foreign peer could make us hold as much in memory as it
// likes.
//
// Writing goes in order. The socket writes one thing at a time, while the daemon answers questions
// and sends events from various places, so `said` puts the frame into the queue at once, on the
// caller's thread, and the order of calls is the order on the wire. The promise tells when the frame
// went out; whoever does not need it may drop it, and the frame goes anyway. The first write error
// breaks the talk: the rest of the queue is rejected, and the reader gets the end of the stream or a
// rejection.
//
// Reading is one at a time, as on the socket. Nothing from `heard` means the peer finished after a
// full frame; a frame cut short is a rejection.
namespace twa::share {

namespace {

constexpr std::size_t reading = 64 * 1024;

// The outcome of one sent frame. It waits for someone to ask for it, or for the frame to go out.
struct Sent {
    std::mutex guard;
    bool over = false;
    std::exception_ptr why;
    std::optional<talcite::Promise<void>::Resolve> resolve;
    std::optional<talcite::Reject> reject;

    // Settles the outcome once: with `failure` a rejection, without it success. A promise already
    // waiting is told outside the lock; later calls do nothing.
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

    // A promise of the outcome: it waits when the frame has not gone out yet, or settles at once.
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

// A promise rejected at once with the given reason.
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

    // The state of a talk over the given socket, with the codec for its messages.
    Held(talcite::net::Stream given, codecs::Json coder) : stream(std::move(given)), json(std::move(coder)) {}

    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;

    // A talk no one holds any more closes the socket, so the other end gets the end of the stream
    // rather than silence forever.
    ~Held() { stream.close(); }

    // Breaks the talk: closes the socket and rejects the queue.
    static void broke(const std::shared_ptr<Held>& self, const std::exception_ptr& why) {
        std::deque<Out> left;

        {
            const std::lock_guard<std::mutex> kept{self->guard};

            self->broken = true;
            self->writing = false;
            left.swap(self->queue);
        }

        // A copy does the closing: a break can come at the same time from the pump (in the pool) and
        // from `close` (on the loop thread), and `Stream::close` clears the handle of the object it is
        // called on. The copy closes the same socket, while the field read by the pump and `kindred`
        // stays untouched until the end of the talk.
        talcite::net::Stream closing = self->stream;

        closing.close();

        for (Out& each : left) each.sent->settled(why);
    }

    // Writes the next frame from the queue; an empty queue ends writing until `said` wakes it.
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

    // One frame: from what has already arrived, or after the next piece from the socket.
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

// The body with its four-byte length in front. A body longer than `widest_frame` throws.
talcite::Bytes framed(const talcite::Bytes& body) {
    if (body.size() > widest_frame) throw talcite::Trouble{"The message is too long for one frame."};

    const auto much = static_cast<std::uint32_t>(body.size());

    talcite::Bytes made{std::byte(much >> 24), std::byte((much >> 16) & 0xff), std::byte((much >> 8) & 0xff),
                        std::byte(much & 0xff)};

    made.insert(made.end(), body.begin(), body.end());

    return made;
}

// Takes a full frame off the front of what has arrived, or gives nothing while it is not complete
// yet. A length above `widest_frame` throws.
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

// A talk over a connected socket, with the codec for its messages.
Talk::Talk(talcite::net::Stream stream, codecs::Json json)
    : held_(std::make_shared<Held>(std::move(stream), std::move(json))) {}

// Sends one message. The frame joins the queue at once; the promise tells when it went out, and is
// rejected when the talk is closed or broken.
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

// Reads the next message. Nothing means the peer ended the talk after a full frame.
talcite::Promise<std::optional<talcite::json::Value>> Talk::heard() const {
    if (!held_)
        return talcite::Promise<std::optional<talcite::json::Value>>{[](auto, auto reject) { reject("The talk is closed."); }};

    const std::shared_ptr<Held> self = held_;

    return Held::framing(self).then([self](std::optional<talcite::Bytes> body) -> std::optional<talcite::json::Value> {
        if (!body) return std::nullopt;

        return self->json.decoded(*body);
    });
}

// Whether the peer runs as the same user on this computer; nothing when the socket cannot tell or
// the talk has no socket.
std::optional<bool> Talk::kindred() const { return held_ ? held_->stream.kindred() : std::nullopt; }

// Closing breaks the talk for all copies of the handle but does not clear the handle: a copy that
// another thread is using right now (a question in flight) sees a broken talk and refuses, instead
// of reaching through an empty pointer.
void Talk::close() {
    if (held_) Held::broke(held_, std::make_exception_ptr(talcite::Trouble{"The talk is closed."}));
}

}
