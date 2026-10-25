#include "twa/visit.hpp"

#include <algorithm>
#include <exception>
#include <optional>
#include <utility>

#include "talcite/base64.hpp"
#include "talcite/beacon.hpp"
#include "talcite/channel.hpp"
#include "talcite/digest.hpp"
#include "talcite/json.hpp"
#include "talcite/stream.hpp"
#include "talcite/trouble.hpp"
#include "twa/friend.hpp"

#include "witnessed.hpp"

// The taking side: a conversation with the sharing side, as seen by the one who takes. The greeting
// is in the clear (versions, label, the mark of this computer) and is answered either way or
// refused with a reason (`Refused`); then a key is agreed on from the word, and a wrong word is the
// refusal `denied`. On the channel there is one question at a time: the forest (`opened`, strictly
// verified by `checked`) and pieces (`read`): packets in order, each with a position, a file number
// and a SHA-256 that match what was asked, and the whole exactly as long as the forest says.
//
// A friend comes the same way, except that the greeting carries the friendship mark instead of a
// label, and the key is agreed on from the long key (`called`). In a conversation on an invitation
// the taker may ask for friendship (`befriend`); the other half of the key and the sharer's
// addresses come back.
//
// `Refused` is the only exception of twa's own, and it carries what it exists for: the reason for
// the refusal, to be shown (unknown, expired, exhausted, paused, revoked, too many attempts, too
// many people, wrong word, changed file). A broken conversation and a malformed answer are plain
// `talcite::Trouble`.

namespace twa::share {

namespace {

using talcite::json::Array;
using talcite::json::Object;
using talcite::json::Value;

constexpr talcite::net::Patience joining_patience{10'000};
constexpr talcite::net::Patience greeting_patience{10'000};
constexpr talcite::net::Patience shaking_patience{20'000};
constexpr talcite::net::Patience answer_patience{60'000};

// The string a JSON value holds, or an empty string when it is missing or not a string.
std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

// A JSON array of the given strings.
Value listed(const std::vector<std::string>& these) {
    Array made;

    for (const std::string& one : these) made.push_back(Value{one});

    return Value{std::move(made)};
}

// Adds our server port (when there is one) and our addresses to a request head; the other side adds
// the address we came from.
void told(Object& head, const Bearings& ours) {
    if (ours.port) head.push_back(talcite::json::Member{"port", Value{static_cast<std::int64_t>(*ours.port)}});

    head.push_back(talcite::json::Member{"reaches", listed(ours.reaches)});
}

// The strings in a JSON array; anything that is not a string is skipped.
std::vector<std::string> texts_of(const Value* list) {
    std::vector<std::string> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const Value& one : *list->array())
        if (one.string() != nullptr) made.push_back(*one.string());

    return made;
}

// The greeting, its answer and the key agreement, shared by invitations and friends. An agreement
// that refused the other side's message means a wrong word or a wrong key: `denied`, a lasting
// refusal. One cut off before that (a broken stream, a timeout) is a trouble like any other, to be
// tried again, so that a moment of a bad network does not end a download for good.
talcite::Promise<talcite::net::Channel> joined(talcite::net::Address where, Value hello,
                                               std::shared_ptr<talcite::net::Handshake> given,
                                               talcite::Seam<talcite::CipherProvider> cipher, codecs::Json json) {
    const auto shaking = std::make_shared<Witnessed>(std::move(given));

    return talcite::net::Stream::connect(std::move(where), joining_patience)
        .then([json, hello = std::move(hello), shaking, cipher](talcite::net::Stream stream) {
            return greet(stream, json, hello, greeting_patience)
                .then([stream, json] { return greeted(stream, json, greeting_patience); })
                .then([stream, shaking, cipher](const Value& answer) {
                    if (const Value* why = talcite::json::member(answer, "refused"); why != nullptr) throw Refused{text_of(why)};

                    const Value* version = talcite::json::member(answer, "version");

                    if (version == nullptr || version->integer() == nullptr || *version->integer() != wire_version)
                        throw Refused{"version"};

                    return talcite::net::Channel::opened(stream, shaking, cipher, shaking_patience)
                        .recover([shaking](const std::exception& why) -> talcite::net::Channel {
                            if (shaking->refused()) throw Refused{"denied"};

                            throw talcite::Trouble{why.what()};
                        });
                });
        });
}

}

// A refusal with the reason code the other side gave.
Refused::Refused(std::string reason) : std::runtime_error("Refused: " + reason), reason_(std::move(reason)) {}

// An invitation without an address: asks the beacon in this network about the label. The answer
// gives the server port, and the sender of the answer gives the address. A malformed answer is
// dropped; each address appears once.
talcite::Promise<std::vector<talcite::net::Address>> nearby(std::string label, std::uint16_t beacon, codecs::Json json,
                                                            talcite::net::Patience patience,
                                                            std::vector<talcite::net::Address> to) {
    return talcite::net::Beacon::sought(beacon, beacon_tag(label), patience, std::move(to))
        .then([json](const std::vector<talcite::net::Sighting>& seen) {
            std::vector<talcite::net::Address> made;

            for (const talcite::net::Sighting& one : seen) {
                const std::optional<std::uint16_t> port = unbeaconed(json, one.payload);

                if (!port) continue;

                talcite::net::Address where = one.from;

                where.port(*port);

                if (std::find(made.begin(), made.end(), where) == made.end()) made.push_back(where);
            }

            return made;
        });
}

struct Visit::Held {
    talcite::net::Channel channel;
    codecs::Json json;
    std::int64_t numbered = 0;
    std::optional<std::vector<Shared>> forest;

    // The state of an open visit over the given channel.
    Held(talcite::net::Channel given, codecs::Json coder) : channel(std::move(given)), json(std::move(coder)) {}

    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;

    // Closes the channel when the last copy of the visit goes away.
    ~Held() { channel.close(); }

    // The answer to question `number`: the envelope with that number; a refusal or an error is
    // thrown at once.
    Envelope answered(const talcite::Bytes& message, std::int64_t number) const {
        Envelope made = unenveloped(json, message);

        const Value* echo = talcite::json::member(made.head, "n");

        if (echo == nullptr || echo->integer() == nullptr || *echo->integer() != number)
            throw talcite::Trouble{"The answer belongs to another question."};

        if (const Value* why = talcite::json::member(made.head, "refused"); why != nullptr) throw Refused{text_of(why)};

        if (const Value* why = talcite::json::member(made.head, "error"); why != nullptr)
            throw talcite::Trouble{"The other side did not understand: " + text_of(why) + "."};

        return made;
    }

    static talcite::Promise<Value> asked(std::shared_ptr<Held> self, Object head);

    // Receives the packets of one piece in order, from `at` up to `end`, checking each one's file
    // number, position, size and SHA-256, and resolves with the whole piece once "done" arrives.
    static talcite::Promise<talcite::Bytes> packets(std::shared_ptr<Held> self, std::int64_t number, std::uint64_t index,
                                                    std::uint64_t at, std::uint64_t end, talcite::Bytes made) {
        return self->channel.receive(answer_patience)
            .then([self, number, index, at, end, made = std::move(made)](const talcite::Bytes& message) mutable
                      -> talcite::Promise<talcite::Bytes> {
                Envelope letter = self->answered(message, number);

                if (const Value* finished = talcite::json::member(letter.head, "done"); finished != nullptr) {
                    if (at != end) throw talcite::Trouble{"The piece ended too early."};

                    return talcite::ready(std::move(made));
                }

                const Value* told_index = talcite::json::member(letter.head, "i");
                const Value* told_at = talcite::json::member(letter.head, "at");

                if (told_index == nullptr || told_index->integer() == nullptr ||
                    static_cast<std::uint64_t>(*told_index->integer()) != index || told_at == nullptr ||
                    told_at->integer() == nullptr || *told_at->integer() < 0 || static_cast<std::uint64_t>(*told_at->integer()) != at)
                    throw talcite::Trouble{"A packet came out of place."};

                if (letter.body.empty() || letter.body.size() > packet_size || letter.body.size() > end - at)
                    throw talcite::Trouble{"A packet has the wrong size."};

                if (text_of(talcite::json::member(letter.head, "sha256")) != hex_of(talcite::summed(talcite::Sum::sha256, letter.body)))
                    throw talcite::Trouble{"A packet does not match its sum."};

                const std::uint64_t next = at + letter.body.size();

                made.insert(made.end(), letter.body.begin(), letter.body.end());

                return packets(self, number, index, next, end, std::move(made));
            });
    }
};

// Opens a visit on an invitation: greets with the key's label and agrees on a session key from its
// word.
talcite::Promise<Visit> Visit::made(talcite::net::Address where, Key key, std::string person,
                                    std::shared_ptr<const Agreements> agreements,
                                    talcite::Seam<talcite::CipherProvider> cipher, codecs::Json json) {
    if (!agreements) return talcite::failed<Visit>(std::make_exception_ptr(talcite::Rejected{"A visit needs a way to agree on a key."}));

    Value hello{Object{{"versions", Value{Array{Value{wire_version}, Value{wire_version}}}},
                       {"label", Value{key.label}},
                       {"person", Value{std::move(person)}}}};

    return joined(std::move(where), std::move(hello),
                  agreements->made(talcite::net::Side::calling, key.word, context_of(key.label)), cipher, json)
        .then([json](talcite::net::Channel channel) { return Visit{std::make_shared<Held>(std::move(channel), json)}; });
}

// Opens a visit to a friend: greets with the friendship mark and agrees on a key from the long key.
talcite::Promise<Visit> Visit::called(talcite::net::Address where, Kin kin, std::string person,
                                      talcite::Seam<talcite::CipherProvider> cipher, codecs::Json json) {
    Value hello{Object{{"versions", Value{Array{Value{wire_version}, Value{wire_version}}}},
                       {"friend", Value{kin.id}},
                       {"person", Value{std::move(person)}}}};

    std::shared_ptr<talcite::net::Handshake> shaking =
        talcite::net::keyed(talcite::net::Side::calling, std::move(kin.secret), context_of(friend_label(kin.id)), cipher);

    return joined(std::move(where), std::move(hello), std::move(shaking), cipher, json)
        .then([json](talcite::net::Channel channel) { return Visit{std::make_shared<Held>(std::move(channel), json)}; });
}

// The forest of the invitation or, at a friend's, the forest of the given mailbox. It is kept for
// `read`.
talcite::Promise<std::vector<Shared>> Visit::opened(std::optional<std::string> box) const {
    const std::shared_ptr<Held> self = held_;

    if (!self) return talcite::failed<std::vector<Shared>>(std::make_exception_ptr(talcite::Rejected{"The visit is closed."}));

    Object head{{"ask", Value{"open"}}};

    if (box) head.push_back(talcite::json::Member{"box", Value{*box}});

    return Held::asked(self, std::move(head)).then([self](const Value& head) {
            const Value* forest = talcite::json::member(head, "forest");

            if (forest == nullptr) throw talcite::Trouble{"The answer has no forest."};

            std::vector<Shared> made = checked(*forest);

            self->forest = made;

            return made;
        });
}

// A piece of a file: from `from`, at most `much` bytes (and at most eight mebibytes at once). The
// length follows from the forest, so `opened` comes first.
talcite::Promise<talcite::Bytes> Visit::read(std::uint64_t index, std::uint64_t from, std::uint64_t much) const {
    const std::shared_ptr<Held> self = held_;

    if (!self) return talcite::failed<talcite::Bytes>(std::make_exception_ptr(talcite::Rejected{"The visit is closed."}));

    if (!self->forest || index >= self->forest->size() || from > (*self->forest)[index].size || much == 0)
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(talcite::Rejected{"Nothing like that to read."}));

    const std::uint64_t end = std::min((*self->forest)[index].size, from + std::min<std::uint64_t>(much, widest_read));
    const std::int64_t number = ++self->numbered;

    const Value ask{Object{{"n", Value{number}},
                           {"ask", Value{"read"}},
                           {"i", Value{static_cast<std::int64_t>(index)}},
                           {"from", Value{static_cast<std::int64_t>(from)}},
                           {"much", Value{static_cast<std::int64_t>(much)}}}};

    return self->channel.send(enveloped(self->json, ask), answer_patience).then([self, number, index, from, end] {
        return Held::packets(self, number, index, from, end, {});
    });
}

// A question with a single answer: an envelope with a number, and the answer with that number or
// an exception.
talcite::Promise<Value> Visit::Held::asked(std::shared_ptr<Held> self, Object head) {
    const std::int64_t number = ++self->numbered;

    head.push_back(talcite::json::Member{"n", Value{number}});

    return self->channel.send(enveloped(self->json, Value{std::move(head)}), answer_patience)
        .then([self] { return self->channel.receive(answer_patience); })
        .then([self, number](const talcite::Bytes& message) { return self->answered(message, number).head; });
}

// A request for friendship: the friendship mark, our half of the key and our addresses; the other
// side's half comes back.
talcite::Promise<Befriended> Visit::befriend(std::string id, talcite::Bytes half, Bearings ours) const {
    const std::shared_ptr<Held> self = held_;

    if (!self) return talcite::failed<Befriended>(std::make_exception_ptr(talcite::Rejected{"The visit is closed."}));

    Object head{{"ask", Value{"befriend"}}, {"id", Value{std::move(id)}}, {"half", Value{talcite::base64(half)}}};

    told(head, ours);

    return Held::asked(self, std::move(head))
        .then([](const Value& head) {
            std::optional<talcite::Bytes> half = talcite::unbase64(text_of(talcite::json::member(head, "half")));

            if (!half || half->size() != friend_secret_size) throw talcite::Trouble{"The other half of the key is missing."};

            return Befriended{std::move(*half), texts_of(talcite::json::member(head, "reaches"))};
        });
}

// Tells the other side our addresses and returns its current ones.
talcite::Promise<std::vector<std::string>> Visit::pinged(Bearings ours) const {
    const std::shared_ptr<Held> self = held_;

    if (!self) return talcite::failed<std::vector<std::string>>(std::make_exception_ptr(talcite::Rejected{"The visit is closed."}));

    Object head{{"ask", Value{"ping"}}};

    told(head, ours);

    return Held::asked(self, std::move(head)).then([](const Value& head) {
        return texts_of(talcite::json::member(head, "reaches"));
    });
}

// Tells the other side the friendship is over.
talcite::Promise<void> Visit::unfriend() const {
    const std::shared_ptr<Held> self = held_;

    if (!self) return talcite::failed<void>(std::make_exception_ptr(talcite::Rejected{"The visit is closed."}));

    return Held::asked(self, Object{{"ask", Value{"unfriend"}}}).then([](const Value&) {});
}

// A question outside the usual ones (a friend's mailboxes): the answer, or a refusal as an
// exception.
talcite::Promise<Value> Visit::asked(Object head) const {
    const std::shared_ptr<Held> self = held_;

    if (!self) return talcite::failed<Value>(std::make_exception_ptr(talcite::Rejected{"The visit is closed."}));

    return Held::asked(self, std::move(head));
}

// Ends the visit; later questions are rejected.
void Visit::close() {
    if (!held_) return;

    // The sharing side notices a closed channel at once and ends the session, so no goodbye is
    // needed.
    held_->channel.close();
    held_.reset();
}

}
