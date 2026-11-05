#include "serving.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include "talcite/base64.hpp"
#include "talcite/channel.hpp"
#include "talcite/digest.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/listener.hpp"
#include "talcite/random.hpp"
#include "talcite/time.hpp"
#include "talcite/trouble.hpp"
#include "twa/mailbox.hpp"

#include "text.hpp"
#include "witnessed.hpp"
#include "fields.hpp"

// The sharing server in the daemon. It listens on a TCP port and serves takers: a plain-text
// greeting (version, label, computer id), a check of the invitation and of the person, a key
// agreement on the key's word, and then requests over the encrypted channel: the forest (`open`)
// and pieces of files (`read`).
//
// Every step runs on the daemon's loop. The socket and the disk finish on the pool, while only the
// loop thread changes the state of invitations, so the continuation of every step comes back
// through `on(loop)`, and a session holds its current chain (`working`), which the same loop thread
// sets aside before the loop goes on.
//
// The state is checked before every packet. Revoking, pausing, expiry and exhaustion take effect at
// once, also on a download in progress: the next packet does not go. A failed key agreement is a
// failed attempt on the invitation (`failed`), so five attempts in ten minutes pause the label.
//
// Files come only from the forest. The forest is built once per session, from the invitation's
// scope: regular files, no links (the walk does not descend through them), nothing from .twa, no
// copies in progress, only the media kinds of the invitation. The taker asks for a file by number;
// before a piece we check that the file has the same size and time as in the forest. A changed
// file is refused, because pieces of the old and the new content would not add up to anything.
//
// The invitation's speed limit (bytes per second) is a pause after each packet, within one session;
// the limit of all sending together (`Serving::limit`, `share.limit`) is one more, across sessions.
//
// Friends. In a conversation on an invitation that allows it, the taker can ask for friendship
// (`befriend`): each side contributes half of the shared secret, and the sharer saves the friend
// under the invitation's name. The friend then comes with only the friendship id in the greeting
// and agrees the session key from the secret (`keyed`); over the channel it says where to find it
// (`ping`) or ends the friendship (`unfriend`). A failed key agreement with a friend only ends the
// conversation: a long secret cannot be guessed, so there is nothing to count.
//
// Mailboxes with a friend go over the same conversation: a proposal (`box`), agreement
// (box-agreed), closing (box-closed), the "I have something new" message (`news`), and, for the
// side the mailbox flows to, the mailbox's forest (`open` with the mailbox id) and pieces (`read`)
// without the invitation's limits. The forest comes only from a mailbox agreed with this friend and
// only in the direction it flows: a receiving mailbox gives nothing.

namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr talcite::net::Patience greeting_patience{10'000};
constexpr talcite::net::Patience shaking_patience{20'000};
constexpr talcite::net::Patience idle_patience{300'000};
constexpr talcite::net::Patience sending_patience{60'000};

constexpr std::size_t most_visitors = 16;

// Mailboxes one friend may hold with us; past it a proposal is refused as "crowded".
constexpr std::size_t boxes_most = 16;

// Connections still before their key agreement: at most this many in all and from one address, so
// that strangers who connect and say nothing cannot take the places of guests.
constexpr std::size_t most_strangers = 16;
constexpr std::size_t most_strangers_from_one = 4;

// The whole greeting must arrive within this, however slowly its bytes come.
constexpr std::chrono::milliseconds greeting_deadline{20'000};

// The current time, to whole seconds.
std::chrono::sys_seconds now() { return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()); }

// Whether the taker's computer id is acceptable: letters, digits and hyphens, not too long, because
// it goes into the log.
bool decent_person(const std::string& one) {
    return !one.empty() && one.size() <= longest_person && std::all_of(one.begin(), one.end(), [](char each) {
        return (each >= 'a' && each <= 'z') || (each >= 'A' && each <= 'Z') || (each >= '0' && each <= '9') || each == '-';
    });
}

// The protocol word for a verdict on an invitation, sent to the taker as the reason for a refusal.
std::string_view word_of(Verdict one) {
    switch (one) {
        case Verdict::granted: return "granted";
        case Verdict::paused: return "paused";
        case Verdict::revoked: return "revoked";
        case Verdict::expired: return "expired";
        case Verdict::exhausted: return "exhausted";
        case Verdict::stalled: return "stalled";
        case Verdict::crowded: return "crowded";
    }

    return "revoked";
}

// An already resolved promise, for steps that have nothing left to do.
talcite::Promise<void> done() {
    return talcite::ready();
}

// A promise already resolved with false: stop sending packets.
talcite::Promise<bool> stop() {
    return talcite::ready(false);
}

// The name shown for one root of the scope: its own name, or, when that is already taken (also in
// another case, which a Windows taker would not tell apart), the name with a number, for a file
// before its extension, so that its kind stays.
stdfs::path named_root(const stdfs::path& root, bool file, std::set<std::string>& taken) {
    const stdfs::path base = root.filename().empty() ? root.parent_path().filename() : root.filename();
    const std::string stem = talcite::fs::stored(file ? base.stem() : base);
    const std::string ending = file ? talcite::fs::stored(base.extension()) : std::string{};

    stdfs::path made = base;

    for (int number = 2; !taken.insert(lowered(talcite::fs::stored(made))).second; ++number)
        made = talcite::fs::restored(stem + " (" + std::to_string(number) + ")" + ending);

    return made;
}

// The files as they go out (`sendable`), each still paired with where it lies.
std::vector<Placed> sent(std::vector<Placed> placed, Naming naming) {
    std::vector<Shared> forest;

    forest.reserve(placed.size());

    for (const Placed& each : placed) forest.push_back(each.shared);

    const std::vector<std::size_t> kept = sendable(forest, naming);

    std::vector<Placed> made;

    made.reserve(kept.size());

    for (std::size_t at = 0; at < kept.size(); ++at) made.push_back(Placed{std::move(forest[at]), placed[kept[at]].where});

    return made;
}

// Adds the files of the scope's roots from `at` onwards to `made`, one root after another, and
// resolves with the whole list.
talcite::Promise<std::vector<Placed>> gathered(std::vector<stdfs::path> scope, std::vector<shelf::Media> media,
                                               std::size_t at, std::vector<Placed> made, std::set<std::string> taken) {
    if (at == scope.size())
        return talcite::ready(std::vector<Placed>(std::move(made)));

    const stdfs::path root = scope[at];

    return talcite::fs::entry(root).then(
        [scope = std::move(scope), media, at, made = std::move(made), taken = std::move(taken), root](
            talcite::fs::Entry one) mutable -> talcite::Promise<std::vector<Placed>> {
            const stdfs::path shown_root = named_root(root, one.kind == talcite::fs::Kind::file, taken);

            // A file named directly in the scope.
            if (one.kind == talcite::fs::Kind::file) {
                if (std::find(media.begin(), media.end(), shelf::media(root)) != media.end())
                    made.push_back(Placed{Shared{made.size(), shown_root, one.size, one.modified, shelf::media(root)}, root});

                return gathered(std::move(scope), std::move(media), at + 1, std::move(made), std::move(taken));
            }

            if (one.reach != talcite::fs::Kind::folder)
                return gathered(std::move(scope), std::move(media), at + 1, std::move(made), std::move(taken));

            return mail::listed(root, media).then(
                [scope = std::move(scope), media, at, made = std::move(made), taken = std::move(taken), root,
                 shown_root](const mail::Listing& found) mutable {
                    for (const auto& [relative, file] : found) {
                        if (made.size() >= widest_forest) break;

                        made.push_back(Placed{Shared{made.size(), shown_root / relative, file.stamp.size, file.stamp.changed,
                                                     shelf::media(relative)},
                                              root / relative});
                    }

                    return gathered(std::move(scope), std::move(media), at + 1, std::move(made), std::move(taken));
                });
        });
}

// Where to find a friend: the address it really came from, with the port of its server (the port
// it calls from is ephemeral), followed by what it says about its own addresses (`heeded`).
std::vector<std::string> told_by(const talcite::net::Address& peer, const Value& head) {
    std::vector<std::string> made;

    const Value* port = talcite::json::member(head, "port");

    if (port != nullptr && port->integer() != nullptr && *port->integer() > 0 && *port->integer() <= 65535 && peer.held()) {
        talcite::net::Address there = peer.unmapped();

        there.port(static_cast<std::uint16_t>(*port->integer()));
        made.push_back(there.spelled());
    }

    for (std::string& one : heeded(peer, texts_of(talcite::json::member(head, "reaches")))) made.push_back(std::move(one));

    return made;
}

// A mailbox's forest: its files under paths relative to its root, with their media kind and the
// executable flag.
talcite::Promise<std::vector<Placed>> boxed_forest(stdfs::path here, std::vector<shelf::Media> media) {
    return mail::listed(here, media).then([here](const mail::Listing& found) {
        std::vector<Placed> made;

        for (const auto& [relative, file] : found) {
            if (made.size() >= widest_forest) break;

            Shared one{made.size(), relative, file.stamp.size, file.stamp.changed, shelf::media(relative)};

            one.runnable = file.runnable;
            made.push_back(Placed{std::move(one), here / relative});
        }

        return sent(std::move(made), Naming::exact);
    });
}

struct Visitor {
    talcite::net::Stream stream;
    talcite::net::Channel channel;
    std::string id;
    std::string kin;
    std::string box;
    std::string person;
    std::optional<std::vector<Placed>> forest;
    std::optional<talcite::Promise<void>> working;
};

}

// An invitation's forest: the roots of the scope in order, each under its own name, at most
// `widest_forest` files. A root that is missing, or is neither a file nor a folder, adds nothing.
// Each `Placed` file pairs what the taker sees (`Shared`) with where the file really lies on the
// sharer's side.
talcite::Promise<std::vector<Placed>> forested(std::vector<stdfs::path> scope, std::vector<shelf::Media> media) {
    return gathered(std::move(scope), std::move(media), 0, {}, {}).then([](std::vector<Placed> made) {
        return sent(std::move(made), Naming::spelled);
    });
}

// The server's state. It reaches the daemon's invitations, friends and mailboxes through the
// `Keeper`, always from the loop thread and never ahead of time: a pointer the keeper returns lives
// only until the end of the current step, because the lists change between steps. Every change of
// a friend (a new one, new addresses or last conversation, one that ended the friendship itself) or
// of a mailbox (a proposal, agreement, closing, news of new files) is reported to the keeper, which
// saves it and raises an event. The keeper's bearings are the server's port and the addresses of
// this computer to give to a friend.
struct Server::Held : std::enable_shared_from_this<Server::Held> {
    Keeper& keeper;
    Serving how;
    codecs::Json json;
    talcite::Loop& loop;

    talcite::net::Listener gate;
    talcite::net::Address mine;
    std::map<int, std::shared_ptr<Visitor>> visitors;
    int numbered = 0;
    std::optional<talcite::Promise<void>> accepting;
    std::vector<std::string> troubles;
    bool failing = false;
    bool closed = false;
    std::chrono::steady_clock::time_point free_at{};

    // Keeps the keeper, the serving settings, the JSON codec and the loop everything runs on.
    Held(Keeper& given, Serving serving, codecs::Json coder, talcite::Loop& on)
        : keeper(given), how(std::move(serving)), json(std::move(coder)), loop(on) {}

    // The pause after a packet of `much` bytes that keeps all sending together to the speed limit
    // (`Serving::limit`): each packet takes its turn after those before it, whoever they went to.
    [[nodiscard]] std::chrono::milliseconds reserved(std::size_t much) {
        if (how.limit == 0) return std::chrono::milliseconds{0};

        const auto now = std::chrono::steady_clock::now();
        const auto lasting = std::chrono::duration<double>{static_cast<double>(much) / static_cast<double>(how.limit)};

        free_at = std::max(now, free_at) + std::chrono::duration_cast<std::chrono::steady_clock::duration>(lasting);

        return std::chrono::ceil<std::chrono::milliseconds>(free_at - now);
    }

    // The session with this number, or null when it has ended.
    std::shared_ptr<Visitor> visitor(int number) {
        const auto found = visitors.find(number);

        return found == visitors.end() ? nullptr : found->second;
    }

    // Waits for the next connection; each accepted one is welcomed and the wait starts again. A
    // failed wait (too many open files, a network gone for a moment) is told as a trouble and tried
    // again a second later, rather than leaving a server that answers the beacon and takes nobody.
    void accepted() {
        const std::weak_ptr<Held> weak = weak_from_this();

        talcite::Promise<void> next = gate.accept(talcite::net::Patience{0})
                                          .on(loop)
                                          .then([weak](talcite::net::Stream one) {
                                              const std::shared_ptr<Held> self = weak.lock();

                                              if (!self || self->closed) return;

                                              self->failing = false;
                                              self->welcomed(std::move(one));
                                              self->accepted();
                                          })
                                          .recover([weak](const std::exception& why) {
                                              const std::shared_ptr<Held> self = weak.lock();

                                              if (!self || self->closed) return;

                                              // A run of failures is told once, not every second.
                                              if (!std::exchange(self->failing, true))
                                                  self->troubles.push_back(std::string{"The server stopped taking connections: "} +
                                                                           why.what());

                                              self->accepted_later();
                                          });

        accepting.emplace(std::move(next));
    }

    // Waits a second after a failed wait for connections, then waits again.
    void accepted_later() {
        const std::weak_ptr<Held> weak = weak_from_this();

        accepting.emplace(talcite::later(std::chrono::seconds{1}).on(loop).then([weak] {
            const std::shared_ptr<Held> self = weak.lock();

            if (self && !self->closed) self->accepted();
        }));
    }

    // Ends a session: closes its channel and stream and forgets it.
    void dropped(int number) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return;

        one->channel.close();
        one->stream.close();
        visitors.erase(number);
    }

    // Runs a step of a session: a chain that ends on the loop; its failure ends the session.
    void stepped(int number, talcite::Promise<void> step) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return;

        const std::weak_ptr<Held> weak = weak_from_this();

        one->working.emplace(std::move(step).on(loop).recover([weak, number](const std::exception&) {
            if (const std::shared_ptr<Held> self = weak.lock()) self->dropped(number);
        }));
    }

    // Takes in a new connection and waits for its greeting, unless too many connections are still
    // before their key agreement, in all or from this address (`most_strangers`); the guests that
    // have agreed on a key are counted when they do (`shaken`). The greeting has one deadline for the
    // whole of it, so a stranger sending a byte now and then cannot hold the place for hours.
    void welcomed(talcite::net::Stream stream) {
        std::size_t strangers = 0;
        std::size_t alike = 0;

        for (const auto& [number, one] : visitors) {
            if (one->channel.held()) continue;

            ++strangers;

            if (one->stream.peer().bytes() == stream.peer().bytes()) ++alike;
        }

        if (strangers >= most_strangers || alike >= most_strangers_from_one) {
            stream.close();

            return;
        }

        const int number = ++numbered;

        visitors.emplace(number, std::make_shared<Visitor>(Visitor{stream, {}, {}, {}, {}, {}, std::nullopt, std::nullopt}));

        const std::weak_ptr<Held> weak = weak_from_this();

        stepped(number, greeted(stream, json, greeting_patience)
                            .timeout(greeting_deadline)
                            .on(loop)
                            .then([weak, number](Value hello) {
                                if (const std::shared_ptr<Held> self = weak.lock()) self->introduced(number, hello);
                            }));
    }

    // How many guests have agreed on a key, leaving out the one with this number.
    [[nodiscard]] std::size_t guests(int besides) const {
        std::size_t made = 0;

        for (const auto& [number, one] : visitors)
            if (number != besides && one->channel.held()) ++made;

        return made;
    }

    // A refusal before the key agreement: a plain-text frame with the reason, then the end.
    void refused(int number, std::string_view why) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return;

        const std::weak_ptr<Held> weak = weak_from_this();

        stepped(number, greet(one->stream, json, Value{Object{{"refused", Value{std::string{why}}}}}, greeting_patience)
                            .outcome()
                            .on(loop)
                            .then([weak, number](const talcite::Outcome<void>&) {
                                if (const std::shared_ptr<Held> self = weak.lock()) self->dropped(number);
                            }));
    }

    // Checks the greeting: the protocol version range, either a label or a friend id (exactly one),
    // a decent computer id, and the state of the invitation. Then the key agreement on the
    // invitation key's word starts; a friend goes to `kindred`.
    void introduced(int number, const Value& hello) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return;

        const Value* versions = talcite::json::member(hello, "versions");
        const std::string label = text_of(talcite::json::member(hello, "label"));
        const std::string person = text_of(talcite::json::member(hello, "person"));

        const talcite::json::Array* range = versions != nullptr ? versions->array() : nullptr;

        if (range == nullptr || range->size() != 2 || (*range)[0].integer() == nullptr || (*range)[1].integer() == nullptr ||
            *(*range)[0].integer() > wire_version || *(*range)[1].integer() < wire_version) {
            refused(number, "version");

            return;
        }

        const std::string kin = text_of(talcite::json::member(hello, "friend"));

        if ((label.empty() == kin.empty()) || !decent_person(person)) {
            refused(number, "bad");

            return;
        }

        if (!kin.empty()) return kindred(number, kin, person);

        Invitation* invitation = keeper.labelled(label);

        if (invitation == nullptr) {
            refused(number, "unknown");

            return;
        }

        const Verdict verdict = continued(*invitation, person, now(), nullptr);

        if (verdict != Verdict::granted) {
            refused(number, word_of(verdict));

            return;
        }

        if (invitation->key.word.empty() || !how.agreements) {
            refused(number, "revoked");

            return;
        }

        one->id = invitation->id;
        one->person = person;

        shaken(number, how.agreements->made(talcite::net::Side::answering, invitation->key.word, context_of(label)));
    }

    // A friend with a shared secret. An unknown friend, or one without an agreed secret, is refused
    // like an unknown invitation.
    void kindred(int number, const std::string& id, const std::string& person) {
        const std::shared_ptr<Visitor> one = visitor(number);
        Friend* known = keeper.kin(id);

        if (!one) return;

        if (known == nullptr || bond(*known) != Bond::agreed) {
            refused(number, "unknown");

            return;
        }

        one->kin = id;
        one->person = person;

        shaken(number, talcite::net::keyed(talcite::net::Side::answering, known->secret, context_of(friend_label(id)), how.cipher));
    }

    // The version in plain text, then the key agreement and the channel. A failed agreement counts
    // as an attempt only when this side answered the other's first message, which is when a guess of
    // the word was spent; a guest that hung up or went quiet before that has guessed nothing.
    void shaken(int number, std::shared_ptr<talcite::net::Handshake> given) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return;

        const std::weak_ptr<Held> weak = weak_from_this();
        const talcite::net::Stream stream = one->stream;
        const talcite::Seam<talcite::CipherProvider> cipher = how.cipher;
        const auto shaking = std::make_shared<Witnessed>(std::move(given));

        talcite::Promise<void> next =
            greet(stream, json, Value{Object{{"version", Value{wire_version}}}}, greeting_patience)
                .then([stream, shaking, cipher] { return talcite::net::Channel::opened(stream, shaking, cipher, shaking_patience); })
                .on(loop)
                .then([weak, number](talcite::net::Channel channel) {
                    const std::shared_ptr<Held> self = weak.lock();

                    if (!self) return;

                    // A full house: the guest agreed on a key, but there is no place for one more.
                    if (self->guests(number) >= most_visitors) {
                        channel.close();

                        return self->dropped(number);
                    }

                    if (const std::shared_ptr<Visitor> visitor = self->visitor(number)) {
                        visitor->channel = std::move(channel);

                        if (!visitor->kin.empty()) self->met(*visitor);
                    }

                    self->listened(number);
                })
                .recover([weak, number, shaking](const std::exception&) {
                    const std::shared_ptr<Held> self = weak.lock();

                    if (!self) return;

                    const std::shared_ptr<Visitor> visitor = self->visitor(number);

                    if (visitor && !visitor->channel.held() && shaking->answered()) self->mistrusted(*visitor);

                    self->dropped(number);
                });

        one->working.emplace(std::move(next));
    }

    // A friend we have just agreed a key with: its last conversation is now, and it has no trouble.
    void met(const Visitor& one) {
        Friend* known = keeper.kin(one.kin);

        if (known == nullptr) return;

        known->seen = now();
        known->trouble.clear();
        keeper.friended();
    }

    // A failed key agreement: a wrong word (or someone guessing). It counts as an attempt on the
    // invitation; a friend has no invitation, so for a friend nothing is counted.
    void mistrusted(const Visitor& one) {
        Invitation* invitation = keeper.identified(one.id);

        if (invitation == nullptr) return;

        failed(*invitation, now());
        noted(*invitation, now(), one.person, "failed handshake");
        keeper.invitation_touched(true);
    }

    // Waits for the next request on the session's channel, answers it and waits again; a session
    // idle for longer than `idle_patience` ends.
    void listened(int number) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return;

        const std::weak_ptr<Held> weak = weak_from_this();

        stepped(number, one->channel.receive(idle_patience)
                            .on(loop)
                            .then([weak, number](const talcite::Bytes& message) -> talcite::Promise<void> {
                                const std::shared_ptr<Held> self = weak.lock();

                                return self ? self->asked(number, message) : done();
                            })
                            .on(loop)
                            .then([weak, number] {
                                if (const std::shared_ptr<Held> self = weak.lock()) self->listened(number);
                            }));
    }

    // Sends an answer over the channel: a JSON head and an optional binary body.
    talcite::Promise<void> replied(const Visitor& one, Object head, const talcite::Bytes& body = {}) {
        return one.channel.send(enveloped(json, Value{std::move(head)}, body), sending_patience);
    }

    // Handles one request of a taker on an invitation. The invitation is checked again first, so a
    // revoked or paused invitation is refused at once; "bye" ends the session, and a friend's
    // requests go to `kin_asked`.
    talcite::Promise<void> asked(int number, const talcite::Bytes& message) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return done();

        const Envelope letter = unenveloped(json, message);

        const Value* request = talcite::json::member(letter.head, "n");
        const std::string ask = text_of(talcite::json::member(letter.head, "ask"));

        const Value echo = request != nullptr ? *request : Value{};

        if (ask == "bye") throw talcite::Trouble{"The visitor said goodbye."};

        if (!one->kin.empty()) return kin_asked(number, echo, ask, letter.head);

        Invitation* invitation = keeper.identified(one->id);

        const Verdict verdict = invitation != nullptr ? continued(*invitation, one->person, now(), nullptr) : Verdict::revoked;

        if (verdict != Verdict::granted) return replied(*one, Object{{"n", echo}, {"refused", Value{std::string{word_of(verdict)}}}});

        if (ask == "open") return opened(number, echo);

        if (ask == "read") return read(number, echo, letter.head);

        if (ask == "befriend") return befriend(*one, *invitation, echo, letter.head);

        return replied(*one, Object{{"n", echo}, {"error", Value{"unknown-ask"}}});
    }

    // A request for friendship: only on an invitation that allows it, once for each person who took
    // it (a holder of the key does not make friend after friend under new ids), with a new
    // friendship id and a full half of the secret. The friend gets the invitation's name; the user
    // can rename it later.
    talcite::Promise<void> befriend(const Visitor& one, Invitation& invitation, Value echo, const Value& head) {
        if (!invitation.friendship) return replied(one, Object{{"n", echo}, {"refused", Value{"no-friendship"}}});

        const std::string id = text_of(talcite::json::member(head, "id"));
        const std::optional<talcite::Bytes> half = talcite::unbase64(text_of(talcite::json::member(head, "half")));

        if (!decent_friend_id(id) || !half || half->size() != friend_secret_size || keeper.kin(id) != nullptr)
            return replied(one, Object{{"n", echo}, {"error", Value{"bad"}}});

        if (invitation.use.befriended.contains(one.person))
            return replied(one, Object{{"n", echo}, {"refused", Value{"no-friendship"}}});

        const talcite::Bytes mine = talcite::random(friend_secret_size);

        Friend made;

        made.id = id;
        made.name = invitation.name;
        made.person = one.person;
        made.made = now();
        made.seen = made.made;
        made.secret = friend_secret(id, *half, mine);
        made.reaches = remembered({}, told_by(one.stream.peer(), head));

        invitation.use.befriended.insert(one.person);
        noted(invitation, now(), one.person, "befriended");
        keeper.invitation_touched(true);
        keeper.befriended(std::move(made));

        return replied(one, Object{{"n", echo}, {"half", Value{talcite::base64(mine)}}, {"reaches", listed(keeper.bearings().reaches)}});
    }

    // A friend's requests. A friendship ended meanwhile (the friend removed on our side) ends the
    // conversation too.
    talcite::Promise<void> kin_asked(int number, Value echo, const std::string& ask, const Value& head) {
        const std::shared_ptr<Visitor> held = visitor(number);

        if (!held) return done();

        const Visitor& one = *held;

        Friend* known = keeper.kin(one.kin);

        if (known == nullptr) throw talcite::Trouble{"The friendship has ended."};

        if (ask == "ping") {
            std::vector<std::string> reaches = remembered(known->reaches, told_by(one.stream.peer(), head));

            // Only addresses that changed are saved and announced: a friend pings again and again.
            if (reaches != known->reaches) {
                known->reaches = std::move(reaches);
                keeper.friended();
            }

            return replied(one, Object{{"n", echo}, {"reaches", listed(keeper.bearings().reaches)}});
        }

        if (ask == "unfriend") {
            const std::string id = one.kin;

            return replied(one, Object{{"n", echo}, {"done", Value{true}}}).on(loop).then([weak = weak_from_this(), id] {
                if (const std::shared_ptr<Held> self = weak.lock()) self->keeper.unfriended(id);
            });
        }

        if (ask == "box" || ask == "box-agreed" || ask == "box-closed" || ask == "news") return box_asked(one, echo, ask, head);

        if (ask == "open") return box_opened(number, echo, text_of(talcite::json::member(head, "box")));

        if (ask == "read") return read(number, echo, head);

        return replied(one, Object{{"n", echo}, {"error", Value{"unknown-ask"}}});
    }

    // The mailbox this friend may take from: agreed with it and flowing from us to it, or null.
    [[nodiscard]] Box* giving_box(const Visitor& one, const std::string& id) {
        Box* found = keeper.box(id);

        if (found == nullptr || found->kin != one.kin || found->course != Course::agreed || !mail::flows(found->kind, mail::Side::here))
            return nullptr;

        return found;
    }

    // A friend's mailbox requests: a proposal of a new mailbox (stored mirrored, as seen from our
    // side), agreement to one we offered, closing, and news of new files. A friend has at most
    // `boxes_most` boxes with us: each proposal is saved and announced, and they would not end.
    talcite::Promise<void> box_asked(const Visitor& one, Value echo, const std::string& ask, const Value& head) {
        const std::string id = text_of(talcite::json::member(head, "id"));

        if (ask == "box" && keeper.boxes_of(one.kin) >= boxes_most) return replied(one, Object{{"n", echo}, {"refused", Value{"crowded"}}});

        if (ask == "box") {
            const std::optional<mail::Kind> kind = mail::kind_named(text_of(talcite::json::member(head, "kind")));

            if (!decent_friend_id(id) || !kind || keeper.box(id) != nullptr)
                return replied(one, Object{{"n", echo}, {"error", Value{"bad"}}});

            Box made;

            made.id = id;
            made.kin = one.kin;
            made.name = clipped(text_of(talcite::json::member(head, "name")), longest_box_name);
            made.kind = mirrored(*kind);
            made.media = media_from(text_of(talcite::json::member(head, "media")));
            made.course = Course::proposed;

            keeper.suggested(std::move(made));

            return replied(one, Object{{"n", echo}, {"done", Value{true}}});
        }

        Box* found = keeper.box(id);

        if (found == nullptr || found->kin != one.kin) return replied(one, Object{{"n", echo}, {"refused", Value{"unknown"}}});

        if (ask == "box-closed") {
            keeper.unboxed(id);

            return replied(one, Object{{"n", echo}, {"done", Value{true}}});
        }

        if (ask == "box-agreed") {
            if (found->course != Course::offered) return replied(one, Object{{"n", echo}, {"refused", Value{"unknown"}}});

            found->course = Course::agreed;
        }

        if (ask == "news") found->news = true;

        found->trouble.clear();
        keeper.boxed();

        return replied(one, Object{{"n", echo}, {"done", Value{true}}});
    }

    // Sends a friend the forest of a mailbox it may take from and remembers it for later reads.
    talcite::Promise<void> box_opened(int number, Value echo, const std::string& id) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return done();

        const Box* found = giving_box(*one, id);

        if (found == nullptr) return replied(*one, Object{{"n", echo}, {"refused", Value{"unknown"}}});

        one->box = id;

        return boxed_forest(found->here, found->media)
            .on(loop)
            .then([weak = weak_from_this(), number, echo](std::vector<Placed> made) -> talcite::Promise<void> {
                const std::shared_ptr<Held> self = weak.lock();
                const std::shared_ptr<Visitor> visitor = self ? self->visitor(number) : nullptr;

                if (!visitor) return done();

                std::vector<Shared> shown;

                for (const Placed& each : made) shown.push_back(each.shared);

                visitor->forest = std::move(made);

                return self->replied(*visitor, Object{{"n", echo}, {"forest", described(shown)}});
            });
    }

    // Sends the invitation's forest, building it on the first request of the session.
    talcite::Promise<void> opened(int number, Value echo) {
        const std::shared_ptr<Visitor> one = visitor(number);
        Invitation* invitation = one ? keeper.identified(one->id) : nullptr;

        if (!one || invitation == nullptr) return done();

        // The person counts towards the invitation's limit of persons from the first forest on.
        charged(*invitation, one->person, 0, 0);
        keeper.invitation_touched(true);

        const auto answer = [weak = weak_from_this(), number, echo]() -> talcite::Promise<void> {
            const std::shared_ptr<Held> self = weak.lock();
            const std::shared_ptr<Visitor> visitor = self ? self->visitor(number) : nullptr;

            if (!visitor || !visitor->forest) return done();

            std::vector<Shared> shown;

            for (const Placed& each : *visitor->forest) shown.push_back(each.shared);

            return self->replied(*visitor, Object{{"n", echo}, {"forest", described(shown)}});
        };

        if (one->forest) return answer();

        return forested(invitation->scope, invitation->media)
            .on(loop)
            .then([weak = weak_from_this(), number, answer](std::vector<Placed> made) {
                const std::shared_ptr<Held> self = weak.lock();
                const std::shared_ptr<Visitor> visitor = self ? self->visitor(number) : nullptr;

                if (visitor) visitor->forest = std::move(made);

                return answer();
            });
    }

    // Sends a piece of a file from the forest: file number "i", from byte "from", at most "much"
    // bytes (capped at `widest_read`). A file whose size or time differs from the forest is refused.
    talcite::Promise<void> read(int number, Value echo, const Value& head) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return done();

        const std::optional<std::uint64_t> index = whole(talcite::json::member(head, "i"));
        const std::optional<std::uint64_t> from = whole(talcite::json::member(head, "from"));
        const std::optional<std::uint64_t> much = whole(talcite::json::member(head, "much"));

        if (!one->forest || !index || !from || !much || *index >= one->forest->size() || *much == 0 ||
            *from > (*one->forest)[*index].shared.size)
            return replied(*one, Object{{"n", echo}, {"error", Value{"bad"}}});

        const Placed placed = (*one->forest)[*index];
        const std::uint64_t end = std::min(placed.shared.size, *from + std::min<std::uint64_t>(*much, widest_read));

        // From a friend's mailbox without the invitation's limits; from an invitation with them.
        bool fresh = false;

        if (one->kin.empty()) {
            Invitation* invitation = keeper.identified(one->id);

            if (invitation == nullptr) return done();

            // The first piece of a file for this person counts the file towards the limits, and only
            // then is it checked whether it fits. A file already started (also in an earlier session)
            // can be finished. An empty file costs nothing: the taker asks about it only to learn
            // that it is still empty.
            fresh = placed.shared.size > 0 && !resumed(*invitation, one->person, placed.shared.shown);

            if (fresh && !fits(*invitation, placed.shared.shown, placed.shared.size))
                return replied(*one, Object{{"n", echo}, {"refused", Value{"exhausted"}}});
        }

        const std::weak_ptr<Held> weak = weak_from_this();

        return talcite::fs::entry(placed.where)
            .on(loop)
            .then([weak, number, echo, placed, from = *from, end, fresh](talcite::fs::Entry now_is)
                      -> talcite::Promise<void> {
                const std::shared_ptr<Held> self = weak.lock();
                const std::shared_ptr<Visitor> visitor = self ? self->visitor(number) : nullptr;

                if (!visitor) return done();

                if (now_is.kind != talcite::fs::Kind::file || now_is.size != placed.shared.size ||
                    now_is.modified != placed.shared.changed)
                    return self->replied(*visitor, Object{{"n", echo}, {"refused", Value{"changed"}}});

                if (fresh) {
                    Invitation* invitation = self->keeper.identified(visitor->id);

                    if (invitation == nullptr) return done();

                    started(*invitation, visitor->person, placed.shared.shown);
                    noted(*invitation, share::now(), visitor->person, talcite::fs::to_string(placed.shared.shown));
                    self->keeper.invitation_touched(true);
                }

                return talcite::fs::open(placed.where)
                    .on(self->loop)
                    .then([weak, number, echo, placed, from, end](talcite::fs::File file) {
                        const std::shared_ptr<Held> self = weak.lock();

                        return self ? self->packets(number, echo, placed.shared, file, from, end) : done();
                    });
            });
    }

    // A piece in packets: the state is checked before each one, the SHA-256 goes in the head, the
    // data counts towards the limits, and a pause follows according to the speed limit. The end of
    // the piece is signalled with "done", and the invitation is saved once, after the piece; a
    // friend's piece counts towards no invitation, so it saves nothing.
    talcite::Promise<void> packets(int number, Value echo, Shared shared, talcite::fs::File file, std::uint64_t at,
                                   std::uint64_t end) {
        const std::shared_ptr<Visitor> one = visitor(number);
        Invitation* invitation = one ? keeper.identified(one->id) : nullptr;

        if (!one) return done();

        // The end of the piece: a file changed meanwhile may have given packets partly of the old and
        // partly of the new content, so then "changed" goes instead of "done", and the taker does not
        // count this piece.
        if (at >= end) {
            if (one->kin.empty()) keeper.invitation_touched(false);

            const std::weak_ptr<Held> weak = weak_from_this();

            return talcite::fs::entry(file.where())
                .on(loop)
                .then([weak, number, echo, shared](const talcite::fs::Entry& now_is) -> talcite::Promise<void> {
                    const std::shared_ptr<Held> self = weak.lock();
                    const std::shared_ptr<Visitor> visitor = self ? self->visitor(number) : nullptr;

                    if (!visitor) return done();

                    const bool same = now_is.kind == talcite::fs::Kind::file && now_is.size == shared.size &&
                                      now_is.modified == shared.changed;

                    return self->replied(*visitor, same ? Object{{"n", echo}, {"done", Value{true}}}
                                                        : Object{{"n", echo}, {"refused", Value{"changed"}}});
                });
        }

        // A mailbox closed or reversed meanwhile: the next packet does not go.
        if (!one->kin.empty()) {
            if (giving_box(*one, one->box) == nullptr) return replied(*one, Object{{"n", echo}, {"refused", Value{"unknown"}}});
        } else {
            const Verdict verdict =
                invitation != nullptr ? continued(*invitation, one->person, share::now(), &shared.shown) : Verdict::revoked;

            if (verdict != Verdict::granted) {
                keeper.invitation_touched(true);

                return replied(*one, Object{{"n", echo}, {"refused", Value{std::string{word_of(verdict)}}}});
            }
        }

        const std::uint64_t speed = invitation != nullptr ? invitation->limits.speed.value_or(0) : 0;
        const auto much = static_cast<std::size_t>(std::min<std::uint64_t>(packet_size, end - at));
        const std::weak_ptr<Held> weak = weak_from_this();

        return file.read(at, much)
            .then([](talcite::Bytes got) { return std::pair{talcite::summed(talcite::Sum::sha256, got), std::move(got)}; })
            .on(loop)
            .then([weak, number, echo, index = shared.index, at, much, speed](std::pair<talcite::Bytes, talcite::Bytes> got)
                      -> talcite::Promise<bool> {
                const std::shared_ptr<Held> self = weak.lock();
                const std::shared_ptr<Visitor> visitor = self ? self->visitor(number) : nullptr;

                if (!visitor) return stop();

                // The file is shorter than in the forest: it changed under us.
                if (got.second.size() != much)
                    return self->replied(*visitor, Object{{"n", echo}, {"refused", Value{"changed"}}}).then([] { return false; });

                if (Invitation* invitation = self->keeper.identified(visitor->id))
                    charged(*invitation, visitor->person, 0, much);

                talcite::Promise<void> sent = self->replied(*visitor,
                                                            Object{{"n", echo},
                                                                   {"i", Value{static_cast<std::int64_t>(index)}},
                                                                   {"at", Value{static_cast<std::int64_t>(at)}},
                                                                   {"sha256", Value{hexed(got.first)}}},
                                                            got.second);

                // The invitation's own limit and the one of all sending together: the longer pause.
                const std::chrono::milliseconds own{speed == 0 ? 0 : static_cast<std::int64_t>(much * 1000 / speed)};
                const std::chrono::milliseconds pause = std::max(own, self->reserved(much));

                if (pause <= std::chrono::milliseconds{0}) return std::move(sent).then([] { return true; });

                return std::move(sent).then([pause] { return talcite::later(pause); }).then([] { return true; });
            })
            .on(loop)
            .then([weak, number, echo, shared, file, at, much, end](bool going) {
                const std::shared_ptr<Held> self = weak.lock();

                return self && going ? self->packets(number, echo, shared, file, at + much, end) : done();
            });
    }
};

// Starts listening at the address in `how` and accepting takers on `loop`.
Server::Server(Keeper& keeper, Serving how, codecs::Json json, talcite::Loop& loop)
    : held_(std::make_shared<Held>(keeper, std::move(how), std::move(json), loop)) {
    held_->gate = talcite::net::Listener{held_->how.where};
    held_->mine = held_->gate.mine();
    held_->accepted();
}

// The address the server actually listens on (with the port the system chose, if any).
const talcite::net::Address& Server::mine() const { return held_->mine; }

// The number of open sessions.
std::size_t Server::visiting() const { return held_->visitors.size(); }

// The troubles gathered since the last call; the list is emptied.
std::vector<std::string> Server::troubles() { return std::exchange(held_->troubles, {}); }

// A new limit of all sending together, in bytes per second (zero: none), from the next packet on.
void Server::limited(std::uint64_t bytes) { held_->how.limit = bytes; }

// Stops listening and ends every session; calling it again does nothing.
void Server::close() {
    if (!held_ || held_->closed) return;

    held_->closed = true;
    held_->gate.close();

    for (auto& [number, one] : held_->visitors) {
        one->channel.close();
        one->stream.close();
    }

    held_->visitors.clear();
}

}
