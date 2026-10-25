#include "friendships.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

#include "twa/fetch.hpp"
#include "twa/invitation.hpp"

// Friends in the daemon: the list with its record, the questions twa asks about friends, and the
// talks with friends from our side (`Circle`). The server reaches in here through the daemon, for a
// friend who has come to call and with a new friend from a request on an invitation. What the
// friends need from the daemon itself (saving the state, telling an event to everyone connected,
// this computer's mark and addresses) comes through `Herald`. The questions twa asks:
//
// - `friends`: the list, each friend with a bond (`asking`, `agreed`, `refused`) and a fingerprint
//   when there is a shared secret;
// - `befriend`: a friendship request with an invitation key, addresses as in a download (empty
//   means the same network) and the name the friend will have here; `Circle` delivers the request
//   as soon as it can;
// - `friend`: a new name, or the mark "this is my computer";
// - `call`: call now, to learn where the friend is and whether they still know us;
// - `unfriend`: remove at once, shared secret included; the goodbye to the other side goes in the
//   background, on a copy.
//
// Every change saves the whole daemon state and sends the event `friends` to everyone connected.
namespace twa::share {

namespace {

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::size_t longest_name = 200;

// The string in a JSON value, or an empty one when the value is missing or not a string.
std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

// The current time, in whole seconds.
std::chrono::sys_seconds now() { return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()); }

// Overwrites a secret with zeros before emptying it, so that it does not linger in memory.
void wiped(std::string& one) {
    one.assign(one.size(), '\0');
    one.clear();
}

// Overwrites secret bytes with zeros before emptying them.
void wiped(talcite::Bytes& one) {
    std::fill(one.begin(), one.end(), std::byte{0});
    one.clear();
}

}

// A friend as twa sees it: the description plus the bond and, for an agreed friend, the fingerprint.
Value shown(const Friend& one) {
    Value made = described(one);

    made.object()->push_back(Member{"bond", Value{std::string{named(bond(one))}}});

    // The fingerprint shows when there is a shared secret; the secret itself never leaves the
    // daemon.
    if (bond(one) == Bond::agreed) made.object()->push_back(Member{"print", Value{fingerprint(one.secret)}});

    return made;
}

// Friends of a daemon that speaks for `herald`; talks with friends happen only when the daemon takes
// connections (`how`).
Friendships::Friendships(Herald& herald, std::optional<Taking> how, codecs::Json json, Pace pace, talcite::Loop& loop)
    : herald_(herald) {
    if (how) circle_.emplace(*this, std::move(*how), std::move(json), pace, loop);
}

// Puts back the friends read from the saved state.
void Friendships::recalled(std::vector<Friend> all) { friends_ = std::move(all); }

// The friend with this id, in any bond, or null.
Friend* Friendships::kin(const std::string& id) {
    const auto found = std::find_if(friends_.begin(), friends_.end(), [&id](const Friend& one) { return one.id == id; });

    return found == friends_.end() ? nullptr : &*found;
}

// Something about the friends changed: save the state and tell everyone connected the new list.
void Friendships::friended() {
    herald_.stored();
    herald_.told(Value{Object{{"event", Value{"friends"}}, {"friends", listing()}}});
}

// Adds a new friend from a request on our invitation; a mark we already know is turned away earlier,
// in the talk.
void Friendships::befriended(Friend made) {
    friends_.push_back(std::move(made));
    friended();
}

// The other side ended the friendship: the friend goes here just as on removal, and whatever
// depended on the friendship goes with it (`Herald::parted`).
void Friendships::unfriended(const std::string& id) {
    Friend* one = kin(id);

    if (one == nullptr) return;

    wiped(one->secret);
    std::erase_if(friends_, [&id](const Friend& each) { return each.id == id; });
    friended();
    herald_.parted(id);
}

// Whether a friendship request is still waiting to be delivered; the daemon does not go idle then.
bool Friendships::busy() const {
    return circle_ && std::any_of(friends_.begin(), friends_.end(),
                                  [](const Friend& one) { return bond(one) == Bond::asking; });
}

// The labels under which the agreed friends look for this computer; the daemon announces them.
std::set<std::string> Friendships::labels() const {
    std::set<std::string> made;

    for (const Friend& one : friends_)
        if (bond(one) == Bond::agreed) made.insert(friend_label(one.id));

    return made;
}

// Asks an agreed friend, at twa's request, what they share in `box`; nothing when there is no such
// friend or the daemon takes no connections.
std::optional<talcite::Promise<std::vector<Shared>>> Friendships::surveyed(const std::string& kin, std::string box) {
    const Friend* one = kin_of(kin);

    if (!circle_ || one == nullptr) return std::nullopt;

    return circle_->surveyed(*one, std::move(box));
}

// Sends `head` to an agreed friend; nothing when there is no such friend or the daemon takes no
// connections.
std::optional<talcite::Promise<void>> Friendships::told(const std::string& kin, Object head) {
    const Friend* one = kin_of(kin);

    if (!circle_ || one == nullptr) return std::nullopt;

    return circle_->told(*one, std::move(head));
}

// The agreed friend with this id, or null.
const Friend* Friendships::kin_of(const std::string& id) const {
    const auto found = std::find_if(friends_.begin(), friends_.end(),
                                    [&id](const Friend& one) { return one.id == id && bond(one) == Bond::agreed; });

    return found == friends_.end() ? nullptr : &*found;
}

// Lets the talks send the friendship requests that are still waiting and due for another try.
void Friendships::synced() {
    if (circle_) circle_->synced(friends_);
}

// Ends all talks with friends.
void Friendships::close() {
    if (circle_) circle_->close();
}

// All friends as twa sees them.
Value Friendships::listing() const {
    Array made;

    for (const Friend& one : friends_) made.push_back(shown(one));

    return Value{std::move(made)};
}

// Answers one of twa's questions about friends with a result or a refusal code (`Handled`); nothing
// when the question is not about friends. Removing a friend also drops whatever depended on the
// friendship (`Herald::parted`).
std::optional<Handled> Friendships::handled(const std::string& ask, const Value& asked) {
    if (ask == "friends") return Handled{Value{Object{{"friends", listing()}}}, {}};

    if (ask == "befriend") {
        if (!circle_) return Handled{std::nullopt, "not-taking"};

        const std::optional<Key> key = heard(text_of(talcite::json::member(asked, "key")));
        const std::optional<std::vector<std::string>> reaches = reaches_of(text_of(talcite::json::member(asked, "reaches")));
        const std::string name = text_of(talcite::json::member(asked, "name"));

        if (!key || !reaches || name.empty() || name.size() > longest_name) return Handled{std::nullopt, "bad"};

        friends_.push_back(asked_for(*key, *reaches, name, now()));

        Value reply{Object{{"friend", shown(friends_.back())}}};

        friended();

        return Handled{std::move(reply), {}};
    }

    if (ask != "friend" && ask != "call" && ask != "unfriend") return std::nullopt;

    Friend* one = kin(text_of(talcite::json::member(asked, "friend")));

    if (one == nullptr) return Handled{std::nullopt, "unknown"};

    if (ask == "unfriend") {
        Friend gone = *one;
        const std::string id = one->id;

        wiped(one->secret);
        wiped(one->key.word);
        std::erase_if(friends_, [&id](const Friend& each) { return each.id == id; });
        friended();
        herald_.parted(id);

        if (circle_) circle_->farewell(std::move(gone));

        return Handled{Value{Object{}}, {}};
    }

    if (ask == "call") {
        if (!circle_) return Handled{std::nullopt, "not-taking"};

        if (bond(*one) != Bond::agreed) return Handled{std::nullopt, "unknown"};

        circle_->called(one->id);

        return Handled{Value{Object{{"friend", shown(*one)}}}, {}};
    }

    const Value* name = talcite::json::member(asked, "name");
    const Value* mine = talcite::json::member(asked, "mine");

    if ((name != nullptr && (name->string() == nullptr || name->string()->empty() || name->string()->size() > longest_name)) ||
        (mine != nullptr && mine->boolean() == nullptr))
        return Handled{std::nullopt, "bad"};

    if (name != nullptr) one->name = *name->string();

    if (mine != nullptr) one->mine = *mine->boolean();

    Value reply{Object{{"friend", shown(*one)}}};

    friended();

    return Handled{std::move(reply), {}};
}

}
