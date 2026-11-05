#include "twa/daemon.hpp"

#include <algorithm>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/claim.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/listener.hpp"
#include "talcite/login.hpp"
#include "talcite/loop.hpp"
#include "talcite/promise.hpp"
#include "talcite/share.hpp"
#include "twa/fetch.hpp"
#include "twa/invitation.hpp"
#include "twa/talk.hpp"

#include "boxes.hpp"
#include "fetcher.hpp"
#include "friendships.hpp"
#include "presence.hpp"
#include "serving.hpp"
#include "fields.hpp"

// The sharing daemon: one per user, with no installation and no administrator rights. twa starts it
// when there is something to do, and it stays after twa closes as long as some invitation is
// active. It holds the single-copy lock, the local socket in the runtime directory, the talk with
// twa, and the invitations with their saved state; the network side (handshake, serving, beacon,
// router) lives in its own parts, and the talk leaves room for it.
//
// Everything runs on one loop. Socket promises finish on the pool, but the daemon's state
// (invitations, callers, saving) is touched only by the loop's thread (`on(loop)`), so it needs no
// locks.
//
// The talk: a request `{"id": n, "ask": "...", ...}`, a reply `{"re": n, "ok": ...}` or
// `{"re": n, "error": "..."}`, and an event `{"event": "...", ...}` sent to every caller after each
// change to the invitations, including changes made by someone else. A caller the system does not
// confirm as the same user gets not a single word. On Windows the system cannot always tell (an old
// system, Wine); then the socket's folder, private to the account, is the only protection.
//
// The end: on request (`quit`) or after a silence, when nobody talks and no invitation is active
// for `Pace::idle`. A save in progress finishes before the daemon exits.
//
// Start at login (`Place::again`): while something is active, the daemon is on the list of programs
// started when the user logs in (`talcite::login`), so that sharing survives a restart of the
// computer; when nothing is active, it takes itself off. Quitting on request while an invitation is
// active leaves the entry in place: the invitation is still waiting. A problem with the entry goes
// out as an event and is not retried on every turn; the next attempt waits for the next change.
//
// Friends have their own part (`Friendships`): the daemon gives it saving, events, this computer's
// mark and addresses, and the server reaches through the daemon for a friend who has arrived. The
// beacon also answers to friends' labels, so a friend on the same network finds us without an
// address.
//
// Boxes shared with friends have their own part (`Boxes`). Requests about them whose answer depends
// on the friend are answered later (`replying_`), and the talk with twa goes on meanwhile.
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

constexpr const char* entry_name = "twad";

// How often progress alone is announced to the callers, and how often it is saved.
constexpr std::chrono::milliseconds progress_telling{500};
constexpr std::chrono::seconds progress_saving{5};

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

// The reply that goes instead of one too long for a frame.
Value too_big(const Value& id) { return Value{Object{{"re", id}, {"error", Value{"too-big"}}}}; }

// The current time, to the second, as invitations and fetches record it.
std::chrono::sys_seconds now() { return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()); }

struct Caller {
    Talk talk;
    std::optional<talcite::Promise<void>> listening;
};

class Daemon : public std::enable_shared_from_this<Daemon>, public Keeper, public Holder, public Herald {
public:
    // The daemon over its place and its parts; nothing is opened until `opened`.
    Daemon(Place place, codecs::Json json, Pace pace, std::optional<Serving> serving, std::optional<Taking> taking,
           talcite::Loop& loop)
        : place_(std::move(place)), json_(std::move(json)), pace_(pace), serving_(std::move(serving)),
          taking_(std::move(taking)), loop_(loop), friendships_(*this, taking_, json_, pace_, loop_),
          boxes_(*this, friendships_, loop_) {}

    // The box with the given id, or null; the box part keeps them.
    [[nodiscard]] Box* box(const std::string& id) override { return boxes_.box(id); }

    // How many boxes the friend `kin` has with us, whoever proposed them.
    [[nodiscard]] std::size_t boxes_of(const std::string& kin) override {
        return static_cast<std::size_t>(
            std::count_if(boxes_.all().begin(), boxes_.all().end(), [&kin](const Box& one) { return one.kin == kin; }));
    }

    // A friend proposed a new box: it is added, saved and announced.
    void suggested(Box made) override { boxes_.proposed(std::move(made)); }

    // A box changed (agreement, closing, news of new files): save and announce.
    void boxed() override { boxes_.boxed(); }

    // A box is gone: it is removed, saved and announced.
    void unboxed(const std::string& id) override { boxes_.unboxed(id); }

    // A friendship ended: the boxes shared with that friend go with it.
    void parted(const std::string& kin) override { boxes_.forgotten(kin); }

    // The friend with the given mark, or null.
    [[nodiscard]] Friend* kin(const std::string& id) override { return friendships_.kin(id); }

    // A new friend from a request made in a talk on our invitation.
    void befriended(Friend made) override { friendships_.befriended(std::move(made)); }

    // A friend changed (addresses, last talk): save and announce.
    void friended() override { friendships_.friended(); }

    // The other side ended the friendship.
    void unfriended(const std::string& id) override { friendships_.unfriended(id); }

    // The server's port and this computer's addresses, to give to a friend: first those reachable
    // from the outside world, then those on the local network.
    [[nodiscard]] Bearings bearings() override {
        Bearings made;

        if (!server_ || !presence_) return made;

        made.port = server_->mine().port();

        const Value where = presence_->where();

        for (const char* side : {"far", "near"})
            if (const Value* list = talcite::json::member(where, side); list != nullptr && list->array() != nullptr)
                for (const Value& each : *list->array())
                    if (each.string() != nullptr && made.reaches.size() < most_friend_reaches) made.reaches.push_back(*each.string());

        return made;
    }

    // A part changed something it keeps: save everything.
    void stored() override { saved(); }

    // The invitation whose key carries the given label, or null.
    [[nodiscard]] Invitation* labelled(const std::string& label) override {
        const auto found = std::find_if(invitations_.begin(), invitations_.end(),
                                        [&label](const Invitation& one) { return one.key.label == label; });

        return found == invitations_.end() ? nullptr : &*found;
    }

    // The invitation with the given id, or null.
    [[nodiscard]] Invitation* identified(const std::string& id) override {
        const auto found = std::find_if(invitations_.begin(), invitations_.end(),
                                        [&id](const Invitation& one) { return one.id == id; });

        return found == invitations_.end() ? nullptr : &*found;
    }

    // The server changed an invitation: a change of state (a file started, a refusal, a log line) is
    // saved and announced at once, as after a request from twa; the bytes counted after each piece
    // alone at most every few seconds, so that a fast network does not save every invitation, fetch,
    // friend and box many times a second. The limits are checked on the state in memory, so they
    // hold meanwhile; only a crash loses the last few seconds of counting.
    void invitation_touched(bool lasting) override {
        if (lasting) return changed();

        used_ = true;
    }

    // The fetch with the given id, or null.
    [[nodiscard]] Fetch* fetch(const std::string& id) override {
        const auto found = std::find_if(fetches_.all.begin(), fetches_.all.end(), [&id](const Fetch& one) { return one.id == id; });

        return found == fetches_.all.end() ? nullptr : &*found;
    }

    // This computer's random identity, kept with the fetches.
    [[nodiscard]] const std::string& person() const override { return fetches_.person; }

    // The fetcher changed a job. A change of state is saved and announced at once; progress alone is
    // announced at most twice a second and saved at most every few seconds, so that 8 MiB chunks on
    // a fast network do not flood the disk and the callers. The chunks are synced to disk before they
    // count, so a later save loses no data, only a few seconds of what a resume knows it has.
    void touched(bool lasting) override {
        if (lasting) return fetched();

        progressed_ = true;
    }

    // Takes the lock, recalls the saved state, opens the local socket and starts the server, the
    // presence and the fetcher. `Ending::already` when another copy holds the lock,
    // `Ending::failed` when anything else goes wrong, `Ending::finished` when the daemon may run.
    [[nodiscard]] Ending opened() {
        try {
            talcite::fs::make_folder(place_.runtime).get();

            std::optional<talcite::Claim> claim = talcite::Claim::taken(lock_in(place_.runtime)).get();

            if (!claim) return Ending::already;

            claim_ = std::move(*claim);
            invitations_ = recalled(place_.state, json_).get();
            fetches_ = recalled_fetches(place_.state, json_).get();
            friendships_.recalled(recalled_friends(place_.state, json_).get());
            boxes_.recalled(recalled_boxes(place_.state, json_).get());
            gate_ = talcite::net::Listener{talcite::net::Address::local(talcite::fs::to_string(socket_in(place_.runtime)))};

            if (serving_) {
                server_.emplace(started(*serving_));
                presence_.emplace(*serving_, server_->mine().port(), json_, pace_, loop_);
            }

            if (taking_) fetcher_.emplace(*this, *taking_, json_, pace_, loop_);
        } catch (const std::exception&) {
            return Ending::failed;
        }

        quiet_ = std::chrono::steady_clock::now();

        accepted();

        return Ending::finished;
    }

    // The server on the port given explicitly (`share.port`, for a forwarding on the router), then
    // remembered as `fixed_`. When another program holds that one, it is remembered as `taken_` and
    // the server starts as without it: on the port from the previous start while it is free, so
    // that addresses given to takers keep working; otherwise on the one the system gives,
    // remembered for next time. A port given explicitly is not remembered.
    [[nodiscard]] Server started(Serving how) {
        if (how.where.port() != 0) {
            try {
                Server made{*this, how, json_, loop_};

                fixed_ = how.where.port();

                return made;
            } catch (const std::exception&) {
                taken_ = how.where.port();
                how.where.port(0);
            }
        }

        if (const std::optional<std::uint16_t> before = recalled_port(place_.state, json_).get()) {
            Serving there = how;

            there.where.port(*before);

            try {
                return Server{*this, std::move(there), json_, loop_};
            } catch (const std::exception&) {
            }
        }

        Server made{*this, std::move(how), json_, loop_};

        kept_port(place_.state, json_, made.mine().port()).get();

        return made;
    }

    // Turns the loop until the daemon ends and the save is complete, then closes everything down.
    void run() {
        while (!ending_ || saving_ || enrolling_) {
            if (loop_.turn() == 0) (void)loop_.bell().wait(pace_.tick);

            if (!ending_ && idle()) ending_ = true;

            // Progress and use not yet saved go to disk before exit, so resumption starts from this
            // point rather than from the last save a few seconds earlier.
            if (ending_ && (progressed_ || unsaved_ || used_)) {
                progressed_ = false;
                unsaved_ = false;
                used_ = false;
                saved();
            }

            synced();
            present();
            taken();
            counted();

            if (!ending_) friendships_.synced();
        }

        gate_.close();

        if (fetcher_) fetcher_->close();

        friendships_.close();

        // Replies the callers were waiting for will no longer arrive; the talks are closed below.
        replying_.clear();

        // Forgotten fetches are erased from disk completely before the daemon exits.
        for (talcite::Promise<void>& one : erasing_) {
            try {
                std::move(one).timeout(std::chrono::milliseconds{10'000}).get();
            } catch (const std::exception&) {
            }
        }

        if (presence_) presence_->close();

        if (server_) server_->close();

        for (auto& [number, one] : callers_) one->talk.close();

        callers_.clear();
        claim_.release();
    }

private:
    // Silence: nobody talks and nothing is active, for longer than `idle`.
    [[nodiscard]] bool idle() {
        const auto at = std::chrono::steady_clock::now();

        if (!callers_.empty() || busy() || (server_ && server_->visiting() > 0)) {
            quiet_ = at;

            return false;
        }

        return at - quiet_ >= pace_.idle;
    }

    // Whether something is active: an invitation being served or stalled, a fetch waiting, or a
    // friendship in progress.
    [[nodiscard]] bool busy() const {
        const std::chrono::sys_seconds moment = now();

        const bool giving = std::any_of(invitations_.begin(), invitations_.end(), [moment](const Invitation& one) {
            const State now_in = state(one, moment);

            return now_in == State::active || now_in == State::stalled;
        });

        const bool taking = fetcher_ && std::any_of(fetches_.all.begin(), fetches_.all.end(),
                                                    [](const Fetch& one) { return stage(one) == Stage::waiting; });

        return giving || taking || friendships_.busy();
    }

    // Waits for the next caller on the local socket, and again after each one.
    void accepted() {
        const std::weak_ptr<Daemon> weak = weak_from_this();

        talcite::Promise<void> next = gate_.accept(talcite::net::Patience{0})
                                          .on(loop_)
                                          .then([weak](talcite::net::Stream one) {
                                              const std::shared_ptr<Daemon> self = weak.lock();

                                              if (!self || self->ending_) return;

                                              self->welcomed(std::move(one));
                                              self->accepted();
                                          })
                                          .recover([weak](const std::exception&) {
                                              // A gate that stopped accepting ends the daemon: without it
                                              // twa has no way to find it, and a second copy cannot start
                                              // while this one holds the lock.
                                              if (const std::shared_ptr<Daemon> self = weak.lock()) self->ending_ = true;
                                          });

        accepting_.emplace(std::move(next));
    }

    // Takes in a new caller if the system confirms it is the same user; anyone else is hung up on.
    void welcomed(talcite::net::Stream one) {
        if (!ours(one.kindred())) {
            one.close();

            return;
        }

        const int number = ++numbered_;

        callers_.emplace(number, std::make_shared<Caller>(Caller{Talk{std::move(one), json_}, std::nullopt}));

        listened(number);
    }

    // Waits for the caller's next request; end of stream or an error means the caller left.
    void listened(int number) {
        const auto found = callers_.find(number);

        if (found == callers_.end()) return;

        const std::weak_ptr<Daemon> weak = weak_from_this();

        talcite::Promise<void> next = found->second->talk.heard()
                                          .on(loop_)
                                          .then([weak, number](std::optional<Value> got) {
                                              const std::shared_ptr<Daemon> self = weak.lock();

                                              if (!self) return;

                                              if (!got) {
                                                  self->left(number);

                                                  return;
                                              }

                                              self->answered(number, *got);
                                              self->listened(number);
                                          })
                                          .recover([weak, number](const std::exception&) {
                                              if (const std::shared_ptr<Daemon> self = weak.lock()) self->left(number);
                                          });

        found->second->listening.emplace(std::move(next));
    }

    // Closes the talk with a caller who left and forgets the caller.
    void left(int number) {
        const auto found = callers_.find(number);

        if (found == callers_.end()) return;

        found->second->talk.close();
        callers_.erase(found);
    }

    // The invitation a request names in its `invitation` field, or null.
    [[nodiscard]] Invitation* invitation(const Value& asked) {
        const std::string id = text_of(talcite::json::member(asked, "invitation"));

        const auto found = std::find_if(invitations_.begin(), invitations_.end(),
                                        [&id](const Invitation& one) { return one.id == id; });

        return found == invitations_.end() ? nullptr : &*found;
    }

    // An invitation as the talk shows it: its description plus its current state.
    [[nodiscard]] Value shown(const Invitation& one) const {
        Value made = summarized(one);

        made.object()->push_back(Member{"state", Value{std::string{named(state(one, now()))}}});

        return made;
    }

    // All invitations as the talk shows them.
    [[nodiscard]] Value listing() const {
        Array made;

        for (const Invitation& one : invitations_) made.push_back(shown(one));

        return Value{std::move(made)};
    }

    // The answer to one request: a result or a refusal code.
    [[nodiscard]] std::pair<std::optional<Value>, std::string> handled(const std::string& ask, const Value& asked) {
        if (ask == "hello") {
            Object reply{{"version", Value{talk_version}}};

            if (server_) reply.push_back(Member{"port", Value{static_cast<std::int64_t>(server_->mine().port())}});

            if (presence_ && presence_->beacon())
                reply.push_back(Member{"beacon", Value{static_cast<std::int64_t>(*presence_->beacon())}});

            return {Value{std::move(reply)}, {}};
        }

        if (ask == "list") return {Value{Object{{"invitations", listing()}}}, {}};

        if (ask == "where") {
            if (!presence_) return {std::nullopt, "not-serving"};

            Value where = presence_->where();

            // The port asked for and held by another program, or the one asked for and held, for
            // the key window to say so.
            if (Object* fields = where.object(); fields != nullptr) {
                if (taken_) fields->push_back(Member{"taken", Value{static_cast<std::int64_t>(*taken_)}});

                if (fixed_) fields->push_back(Member{"fixed", Value{static_cast<std::int64_t>(*fixed_)}});
            }

            return {Value{Object{{"where", std::move(where)}}}, {}};
        }

        if (ask == "invite") {
            const Value* wanted = talcite::json::member(asked, "proposal");

            std::optional<Proposal> proposal = wanted != nullptr ? proposed(*wanted) : std::nullopt;

            if (!proposal) return {std::nullopt, "bad"};

            invitations_.push_back(fresh(std::move(*proposal), invitations_, now()));

            const Invitation& made = invitations_.back();

            Value reply{Object{{"invitation", shown(made)}, {"key", Value{spelled(made.key)}}}};

            changed();

            return {std::move(reply), {}};
        }

        if (ask == "quit") return {Value{Object{}}, {}};

        // The filter was changed in twa: the next fetched trees go through the new one.
        if (ask == "sieve") {
            if (!fetcher_) return {std::nullopt, "not-taking"};

            fetcher_->sieved(sieve_from(asked));

            return {Value{Object{}}, {}};
        }

        // The speed limit was changed in twa (`bytes` a second, zero for none): the next packet
        // keeps to it.
        if (ask == "limit") {
            const Value* bytes = talcite::json::member(asked, "bytes");

            if (bytes == nullptr || bytes->integer() == nullptr || *bytes->integer() < 0) return {std::nullopt, "bad"};

            if (!server_) return {std::nullopt, "not-serving"};

            server_->limited(static_cast<std::uint64_t>(*bytes->integer()));

            return {Value{Object{}}, {}};
        }

        // The start-at-login setting was changed in twa: the entry catches up on the next turn.
        if (ask == "autostart") {
            const Value* on = talcite::json::member(asked, "on");

            if (on == nullptr || on->boolean() == nullptr) return {std::nullopt, "bad"};

            place_.autostart = *on->boolean();

            return {Value{Object{{"autostart", Value{place_.autostart}}}}, {}};
        }

        if (ask == "fetch" || ask == "fetches" || ask.ends_with("-fetch") || ask == "pull-box") return fetch_handled(ask, asked);

        if (std::optional<Handled> mine = friendships_.handled(ask, asked)) return std::move(*mine);

        if (std::optional<Handled> mine = invitation_handled(ask, asked)) return std::move(*mine);

        return {std::nullopt, "unknown-ask"};
    }

    // The answer to a request about one invitation (`invitation`): its log a page at a time, its
    // key, forgetting, pausing, resuming, revoking and extending it; nothing for another request.
    [[nodiscard]] std::optional<Handled> invitation_handled(const std::string& ask, const Value& asked) {
        if (ask != "key" && ask != "pause" && ask != "resume" && ask != "revoke" && ask != "extend" && ask != "forget" &&
            ask != "invitation-log")
            return std::nullopt;

        Invitation* one = invitation(asked);

        if (one == nullptr) return Handled{std::nullopt, "unknown"};

        // The log a page at a time: the summaries carry only its newest line.
        if (ask == "invitation-log") {
            const Value* from = talcite::json::member(asked, "from");

            if (from != nullptr && (from->integer() == nullptr || *from->integer() < 0)) return Handled{std::nullopt, "bad"};

            return Handled{logged(*one, from != nullptr ? static_cast<std::size_t>(*from->integer()) : 0), {}};
        }

        if (ask == "key") {
            if (one->revoked || one->key.word.empty()) return Handled{std::nullopt, "revoked"};

            return Handled{Value{Object{{"invitation", shown(*one)}, {"key", Value{spelled(one->key)}}}}, {}};
        }

        if (ask == "forget") {
            const std::string id = one->id;

            std::erase_if(invitations_, [&id](const Invitation& each) { return each.id == id; });

            changed();

            return Handled{Value{Object{}}, {}};
        }

        // Revoked stays revoked: pausing, resuming and extending no longer touch it.
        if (one->revoked && ask != "revoke") return Handled{std::nullopt, "revoked"};

        if (ask == "pause") one->paused = true;

        if (ask == "resume") one->paused = false;

        // Revoking wipes the word: a revoked invitation opens nothing, even if someone flips the flag.
        if (ask == "revoke") {
            one->revoked = true;
            talcite::fs::wiped(one->key.word);
        }

        if (ask == "extend") {
            const Value* until = talcite::json::member(asked, "until");

            if (until == nullptr || (until->type() != talcite::json::Type::null && until->integer() == nullptr))
                return Handled{std::nullopt, "bad"};

            one->limits.until = until->integer() != nullptr
                                    ? std::optional{std::chrono::sys_seconds{std::chrono::seconds{*until->integer()}}}
                                    : std::nullopt;
        }

        Value reply{Object{{"invitation", shown(*one)}}};

        changed();

        return Handled{std::move(reply), {}};
    }

    // Answers one request from a caller. Box requests whose answer depends on a friend are answered
    // later (`later`); everything else is answered at once.
    void answered(int number, const Value& asked) {
        const auto found = callers_.find(number);

        if (found == callers_.end()) return;

        const Value* id = talcite::json::member(asked, "id");
        const std::string ask = text_of(talcite::json::member(asked, "ask"));

        Object reply{{"re", id != nullptr ? *id : Value{}}};

        std::optional<Reply> boxed = asked.object() != nullptr && !ask.empty() ? boxes_.handled(ask, asked) : std::nullopt;

        if (boxed && std::holds_alternative<talcite::Promise<Handled>>(*boxed))
            return later(number, id != nullptr ? *id : Value{}, std::get<talcite::Promise<Handled>>(std::move(*boxed)));

        if (asked.object() == nullptr || ask.empty()) {
            reply.push_back(Member{"error", Value{"bad"}});
        } else {
            auto [ok, error] = boxed ? std::get<Handled>(std::move(*boxed)) : handled(ask, asked);

            if (ok) reply.push_back(Member{"ok", std::move(*ok)});
            else reply.push_back(Member{"error", Value{error}});
        }

        talcite::Promise<void> sent = found->second->talk.said(Value{std::move(reply)}, too_big(id != nullptr ? *id : Value{}));

        // A request to quit: first the reply goes out on the wire, then the end; otherwise the asker
        // would not know whether the daemon heard it. The talk's queue sends every other reply by
        // itself.
        if (ask == "quit" && !quitting_) {
            const std::weak_ptr<Daemon> weak = weak_from_this();

            quitting_.emplace(std::move(sent).outcome().on(loop_).then([weak](const talcite::Outcome<void>&) {
                if (const std::shared_ptr<Daemon> self = weak.lock()) self->ending_ = true;
            }));
        }
    }

    // A reply that comes later: to the same caller, with the number of their request.
    void later(int number, Value id, talcite::Promise<Handled> coming) {
        const int which = ++replied_;
        const std::weak_ptr<Daemon> weak = weak_from_this();

        talcite::Promise<void> next =
            std::move(coming)
                .on(loop_)
                .then([weak, number, which, id](const Handled& got) {
                    const std::shared_ptr<Daemon> self = weak.lock();

                    if (!self) return;

                    self->replied(number, id, got);
                    self->replying_.erase(which);
                })
                .recover([weak, number, which, id](const std::exception& why) {
                    const std::shared_ptr<Daemon> self = weak.lock();

                    if (!self) return;

                    self->replied(number, id, Handled{std::nullopt, why.what()});
                    self->replying_.erase(which);
                });

        replying_.emplace(which, std::move(next));
    }

    // Sends a late reply, if the caller is still there.
    void replied(int number, const Value& id, const Handled& got) {
        const auto found = callers_.find(number);

        if (found == callers_.end()) return;

        Object reply{{"re", id}};

        if (got.first) reply.push_back(Member{"ok", *got.first});
        else reply.push_back(Member{"error", Value{got.second}});

        static_cast<void>(found->second->talk.said(Value{std::move(reply)}, too_big(id)));
    }

    // The invitations changed: save, and send an event to everyone.
    void changed() {
        saved();

        told(Value{Object{{"event", Value{"invitations"}}, {"invitations", listing()}}});
    }

    // Saves invitations, fetches, friends and boxes, one save at a time; a change made during a save
    // is saved right after it. A failed save goes out as a `trouble` event. An invitation ended for
    // good drops its record of begun files first (`closed_out`).
    void saved() {
        if (saving_) {
            dirty_ = true;

            return;
        }

        dirty_ = false;

        const std::weak_ptr<Daemon> weak = weak_from_this();
        const std::chrono::sys_seconds moment = now();

        for (Invitation& one : invitations_) closed_out(one, moment);

        talcite::Promise<void> next = kept(place_.state, json_, invitations_)
                                          .then([state = place_.state, json = json_, fetches = fetches_] {
                                              return kept_fetches(state, json, fetches);
                                          })
                                          .then([state = place_.state, json = json_, friends = friendships_.all()] {
                                              return kept_friends(state, json, friends);
                                          })
                                          .then([state = place_.state, json = json_, boxes = boxes_.all()] {
                                              return kept_boxes(state, json, boxes);
                                          })
                                          .on(loop_)
                                          .then([weak] {
                                              if (const std::shared_ptr<Daemon> self = weak.lock()) self->resaved();
                                          })
                                          .recover([weak](const std::exception& why) {
                                              const std::shared_ptr<Daemon> self = weak.lock();

                                              if (!self) return;

                                              self->told(Value{Object{{"event", Value{"trouble"}}, {"what", Value{why.what()}}}});

                                              self->resaved();
                                          });

        saving_.emplace(std::move(next));
    }

    // A save finished: start another one if something changed meanwhile.
    void resaved() {
        saving_.reset();

        if (dirty_) saved();
    }

    // Keeps the start-at-login entry in line with whether something is active. It is checked on
    // every turn of the loop, because an invitation also expires by itself, without any change. One
    // at a time; after a problem the state counts as reached, so the system is not asked every turn.
    void synced() {
        if (!place_.again || enrolling_) return;

        const bool wanted = place_.autostart && busy();

        if (enrolled_ == wanted) return;

        const std::weak_ptr<Daemon> weak = weak_from_this();

        talcite::Promise<void> next = (wanted ? talcite::login::enrol(entry_name, *place_.again)
                                              : talcite::login::withdraw(entry_name))
                                          .on(loop_)
                                          .then([weak, wanted] {
                                              if (const std::shared_ptr<Daemon> self = weak.lock()) self->resynced(wanted);
                                          })
                                          .recover([weak, wanted](const std::exception& why) {
                                              const std::shared_ptr<Daemon> self = weak.lock();

                                              if (!self) return;

                                              self->told(Value{Object{{"event", Value{"trouble"}}, {"what", Value{why.what()}}}});

                                              self->resynced(wanted);
                                          });

        enrolling_.emplace(std::move(next));
    }

    // A fetch as the talk shows it: its glance (without the forest), with whether it runs now.
    [[nodiscard]] Value shown(const Fetch& one) const { return described(glance(one, fetcher_ && fetcher_->running() == one.id)); }

    // All fetches as the talk shows them.
    [[nodiscard]] Value fetch_listing() const {
        Array made;

        for (const Fetch& one : fetches_.all) made.push_back(shown(one));

        return Value{std::move(made)};
    }

    // Takes away what a forgotten fetch brought. A fetch has a folder of its own, erased whole, except
    // one into a friend's mailbox: that goes to the mailbox's waiting folder, which other fetches into
    // the same mailbox share, so then only its own files go, and not those another fetch lists too.
    // Erasures already finished are let go of, so the list does not grow while the daemon runs.
    void forgotten(const Fetch& gone) {
        std::erase_if(erasing_, [](const talcite::Promise<void>& each) { return each.ready(); });

        const stdfs::path folder = fetching_in(gone);

        std::set<stdfs::path> others;
        bool shared = false;

        for (const Fetch& each : fetches_.all) {
            if (gone.box.empty() || each.box != gone.box || each.library != gone.library) continue;

            shared = true;

            for (const Wanted& file : each.files) others.insert(file.shared.shown);
        }

        if (!shared) {
            erasing_.push_back(talcite::fs::erase(folder));

            return;
        }

        for (const Wanted& file : gone.files)
            if (!others.contains(file.shared.shown)) erasing_.push_back(talcite::fs::erase(folder / file.shared.shown));
    }

    // Fetches: a new job (the key to dictate, addresses as typed in the window, empty meaning the
    // beacon, and the library), the list, pause, resume (also after a refusal, as long as the word is
    // kept), cancel (the word is wiped) and forget (what already arrived goes too, from
    // `.twa/fetched`).
    [[nodiscard]] std::pair<std::optional<Value>, std::string> fetch_handled(const std::string& ask, const Value& asked) {
        if (!fetcher_) return {std::nullopt, "not-taking"};

        if (ask == "fetches") return {Value{Object{{"fetches", fetch_listing()}}}, {}};

        // Chosen files from a friend's box that flows towards us, into the waiting area on our end.
        if (ask == "pull-box") {
            const Box* one = boxes_.box(text_of(talcite::json::member(asked, "box")));
            const Friend* known = one != nullptr ? friendships_.kin(one->kin) : nullptr;
            const Value* files = talcite::json::member(asked, "files");

            if (one == nullptr || one->course != Course::agreed || !mail::flows(one->kind, mail::Side::there))
                return {std::nullopt, "unknown"};

            if (known == nullptr || bond(*known) != Bond::agreed) return {std::nullopt, "unknown-friend"};

            if (files == nullptr || files->array() == nullptr || files->array()->empty()) return {std::nullopt, "bad"};

            std::vector<stdfs::path> only;

            for (const Value& each : *files->array())
                if (each.string() != nullptr) only.push_back(talcite::fs::restored(*each.string()));

            fetches_.all.push_back(pulled(one->kin, one->id, known->reaches, one->here, std::move(only), now()));

            Value reply{Object{{"fetch", shown(fetches_.all.back())}}};

            fetched();

            return {std::move(reply), {}};
        }

        if (ask == "fetch") {
            const std::optional<Key> key = heard(text_of(talcite::json::member(asked, "key")));
            const std::optional<std::vector<std::string>> reaches = reaches_of(text_of(talcite::json::member(asked, "reaches")));
            const stdfs::path library = talcite::fs::from_string(text_of(talcite::json::member(asked, "library")));

            if (!key || !reaches || library.empty() || !library.is_absolute()) return {std::nullopt, "bad"};

            fetches_.all.push_back(ordered(*key, *reaches, library, now()));

            Value reply{Object{{"fetch", shown(fetches_.all.back())}}};

            fetched();

            return {std::move(reply), {}};
        }

        Fetch* one = fetch(text_of(talcite::json::member(asked, "fetch")));

        if (ask != "pause-fetch" && ask != "resume-fetch" && ask != "cancel-fetch" && ask != "forget-fetch")
            return {std::nullopt, "unknown-ask"};

        if (one == nullptr) return {std::nullopt, "unknown"};

        if (ask == "forget-fetch") {
            const Fetch gone = *one;

            std::erase_if(fetches_.all, [&gone](const Fetch& each) { return each.id == gone.id; });

            forgotten(gone);

            fetched();

            return {Value{Object{}}, {}};
        }

        if (one->cancelled || one->done) return {std::nullopt, one->done ? "done" : "cancelled"};

        if (ask == "pause-fetch") one->paused = true;

        if (ask == "resume-fetch") {
            if (one->key.word.empty()) return {std::nullopt, "forgotten"};

            one->paused = false;
            one->refusal.clear();
            fetcher_->hurried(one->id);
        }

        if (ask == "cancel-fetch") {
            one->cancelled = true;
            talcite::fs::wiped(one->key.word);
        }

        Value reply{Object{{"fetch", shown(*one)}}};

        fetched();

        return {std::move(reply), {}};
    }

    // The fetches changed: save, and send an event to everyone.
    void fetched() {
        progressed_ = false;
        unsaved_ = false;
        progress_told_ = std::chrono::steady_clock::now();
        progress_saved_ = progress_told_;

        saved();

        announced();
    }

    // Sends the fetches to everyone.
    void announced() { told(Value{Object{{"event", Value{"fetches"}}, {"fetches", fetch_listing()}}}); }

    // Progress alone: bytes fetched and files whole of the fetch that runs, not the whole list.
    void progressing() {
        const std::optional<std::string> running = fetcher_ ? fetcher_->running() : std::nullopt;
        const Fetch* one = running ? fetch(*running) : nullptr;

        if (one == nullptr) return;

        const auto got = std::count_if(one->files.begin(), one->files.end(), [](const Wanted& each) { return each.verified >= each.shared.size; });

        told(Value{Object{{"event", Value{"progress"}},
                          {"fetch", Value{one->id}},
                          {"fetched", Value{static_cast<std::int64_t>(fetched_bytes(*one))}},
                          {"got", Value{static_cast<std::int64_t>(got)}}}});
    }

    // Fetching on every turn: the next job when nothing is running, progress announced when enough
    // time has passed and saved when more has.
    void taken() {
        if (!fetcher_ || ending_) return;

        fetcher_->synced(fetches_.all);

        const auto moment = std::chrono::steady_clock::now();

        if (progressed_ && moment - progress_told_ >= progress_telling) {
            progressed_ = false;
            unsaved_ = true;
            progress_told_ = moment;

            progressing();
        }

        if (unsaved_ && moment - progress_saved_ >= progress_saving) {
            unsaved_ = false;
            progress_saved_ = moment;

            saved();
        }
    }

    // The use the server counted after each piece, saved and announced every few seconds on every
    // turn.
    void counted() {
        if (!used_ || ending_) return;

        const auto moment = std::chrono::steady_clock::now();

        if (moment - use_saved_ < progress_saving) return;

        used_ = false;
        use_saved_ = moment;

        changed();
    }

    // The beacon, the router port and the addresses, following the labels of active invitations and
    // of friends. A change of addresses goes out as a `where` event, a network problem as a `trouble`
    // event, like any other. At the end it does nothing: `Presence::close` takes the router port
    // down, waiting for the router, because a removal in the background might not finish before the
    // program exits.
    void present() {
        if (!presence_ || ending_) return;

        std::set<std::string> labels;

        const std::chrono::sys_seconds moment = now();

        for (const Invitation& one : invitations_)
            if (state(one, moment) == State::active) labels.insert(one.key.label);

        labels.merge(friendships_.labels());

        if (presence_->synced(labels)) told(Value{Object{{"event", Value{"where"}}, {"where", presence_->where()}}});

        for (const std::string& why : presence_->troubles())
            told(Value{Object{{"event", Value{"trouble"}}, {"what", Value{why}}}});

        if (server_)
            for (const std::string& why : server_->troubles())
                told(Value{Object{{"event", Value{"trouble"}}, {"what", Value{why}}}});
    }

    // Sends an event to every caller. An event that tells a whole state (every kind but a trouble;
    // progress for each fetch apart) replaces the same one still waiting for a caller who does not
    // read (`Talk::said`); one too long for a frame goes out as a trouble.
    void told(const Value& event) override {
        const std::string kind = text_of(talcite::json::member(event, "event"));
        const std::string replacing = kind == "trouble"    ? std::string{}
                                      : kind == "progress" ? kind + ":" + text_of(talcite::json::member(event, "fetch"))
                                                           : kind;
        const Value instead{Object{{"event", Value{"trouble"}}, {"what", Value{"The list of " + kind + " is too long to send."}}}};

        for (const auto& [number, one] : callers_) static_cast<void>(one->talk.said(event, instead, replacing));
    }

    // The start-at-login entry is now as wanted, or counts as such after a problem.
    void resynced(bool wanted) {
        enrolled_ = wanted;
        enrolling_.reset();
    }

    Place place_;
    codecs::Json json_;
    Pace pace_;
    std::optional<Serving> serving_;
    std::optional<Taking> taking_;
    talcite::Loop& loop_;

    std::optional<Server> server_;
    std::optional<std::uint16_t> taken_;
    std::optional<std::uint16_t> fixed_;
    std::optional<Presence> presence_;
    std::optional<Fetcher> fetcher_;
    Fetches fetches_;
    bool progressed_ = false;
    bool unsaved_ = false;
    bool used_ = false;
    std::chrono::steady_clock::time_point progress_told_{};
    std::chrono::steady_clock::time_point progress_saved_{};
    std::chrono::steady_clock::time_point use_saved_{};
    std::vector<talcite::Promise<void>> erasing_;

    talcite::Claim claim_;
    talcite::net::Listener gate_;
    std::vector<Invitation> invitations_;
    std::map<int, std::shared_ptr<Caller>> callers_;
    int numbered_ = 0;

    std::optional<talcite::Promise<void>> accepting_;
    std::optional<talcite::Promise<void>> saving_;
    std::optional<talcite::Promise<void>> quitting_;
    std::optional<talcite::Promise<void>> enrolling_;
    std::optional<bool> enrolled_;
    bool dirty_ = false;
    bool ending_ = false;
    Friendships friendships_;
    Boxes boxes_;
    std::map<int, talcite::Promise<void>> replying_;
    int replied_ = 0;
    std::chrono::steady_clock::time_point quiet_{};
};

}

// The lock file that keeps a single copy of the daemon running.
stdfs::path lock_in(const stdfs::path& runtime) { return runtime / "twad.lock"; }

// The local socket twa talks to the daemon over.
stdfs::path socket_in(const stdfs::path& runtime) { return runtime / "twad.sock"; }

// Whether the other end is us: the system confirmed it is the same user, or, on Windows, the system
// says nothing. Both sides ask: the daemon about whoever calls it, twa about whoever answers at the
// daemon's address.
bool ours(const std::optional<bool>& kindred) {
#ifdef _WIN32
    return !kindred || *kindred;
#else
    return kindred && *kindred;
#endif
}

// The daemon next to the program that starts it: the same folder, the same build.
talcite::Command daemon_in(const stdfs::path& folder) {
    talcite::Command made;

#ifdef _WIN32
    made.program = folder / "twad.exe";
#else
    made.program = folder / "twad";
#endif

    return made;
}

// The port the sharing server is to listen on (`share.port`), zero for one the system gives; a
// number outside the ports is zero too.
std::uint16_t port_of(const Settings& settings) {
    const int given = settings.get<int>("share", "port");

    return given > 0 && given <= 65535 ? static_cast<std::uint16_t>(given) : std::uint16_t{0};
}

// The speed limit of all sending together (`share.limit`, in KB/s), in bytes per second; zero, and
// a number below zero, mean none.
std::uint64_t limit_of(const Settings& settings) {
    const int given = settings.get<int>("share", "limit");

    return given > 0 ? static_cast<std::uint64_t>(given) * 1024 : 0;
}

// The discovery servers (`share.discovery`) that tell the public address when the router gives
// none; settings that cannot be read give none.
std::vector<std::string> discovery_of(const Settings& settings) {
    try {
        return settings.get<std::vector<std::string>>("share", "discovery");
    } catch (const std::exception&) {
        return {};
    }
}

// Runs the daemon until it ends: `Ending::already` when another copy runs, `Ending::failed` when it
// could not start, otherwise `Ending::finished`.
Ending served(Place place, codecs::Json json, Pace pace, std::optional<Serving> serving, std::optional<Taking> taking) {
    talcite::Loop loop;

    const auto daemon =
        std::make_shared<Daemon>(std::move(place), std::move(json), pace, std::move(serving), std::move(taking), loop);

    const Ending opened = daemon->opened();

    if (opened != Ending::finished) return opened;

    daemon->run();

    return Ending::finished;
}

}
