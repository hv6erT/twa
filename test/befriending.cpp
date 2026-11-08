#include "twa/friend.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "talcite/base64.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/listener.hpp"
#include "talcite/loop.hpp"
#include "talcite/random.hpp"
#include "twa/codecs.hpp"
#include "twa/invitation.hpp"
#include "twa/visit.hpp"
#include "twa/wire.hpp"

#include "circle.hpp"
#include "giving.hpp"
#include "keeping.hpp"
#include "tal/testing.hpp"
#include "reach.hpp"
#include "stage.hpp"
#include "text.hpp"

// Friends: the core without a network (key, fingerprint, addresses, saving), and two daemons on the
// loopback, each of which both shares and fetches: a request on an invitation, a call, a wrong key,
// removal.

namespace {

namespace stdfs = std::filesystem;

using namespace sharing;
using namespace twa::share;
using namespace std::chrono_literals;

using talcite::json::Object;
using talcite::json::Value;

const std::chrono::sys_seconds noon{std::chrono::sys_days{std::chrono::year{2026} / 10 / 8} + 12h};

// A daemon that both shares and fetches, the way twad runs in the program.
Giving both(const stdfs::path& root) { return Giving{root, Arranged{0, std::nullopt, nullptr, 300ms, true}}; }

// The daemon's list of friends; empty when the request fails.
std::vector<Value> friends_of(const Giving& one) {
    const Answer listed = one.asked("friends");
    const Value* list = listed.ok ? talcite::json::member(*listed.ok, "friends") : nullptr;

    if (list == nullptr || list->array() == nullptr) return {};

    return *list->array();
}

// The daemon's only friend, or nothing unless there is exactly one.
std::optional<Value> only_friend(const Giving& one) {
    const std::vector<Value> all = friends_of(one);

    return all.size() == 1 ? std::optional{all.front()} : std::nullopt;
}

// A string field of a friend; empty when there is no friend.
std::string field(const std::optional<Value>& one, const char* name) { return one ? text_of(talcite::json::member(*one, name)) : std::string{}; }

// Polls the condition every 20 ms until it holds or `times` patiences pass; false on timeout.
bool eventually(const std::function<bool()>& holds, int times = 3) {
    const auto until = std::chrono::steady_clock::now() + patience * times;

    while (!holds()) {
        if (std::chrono::steady_clock::now() >= until) return false;

        std::this_thread::sleep_for(20ms);
    }

    return true;
}

// An invitation to the film that also lets the taker become a friend.
Proposal friendly(const Film& film) {
    Proposal made = proposed_for(film);

    made.friendship = true;

    return made;
}

// An invitation to friendship alone, with nothing to share.
Proposal friends_only() {
    Proposal made;

    made.name = "Znajomość";
    made.friendship = true;

    return made;
}

// The friends on disk once the saved state has caught up with the agreement: the key is there, the
// request's word no longer. The save follows the event, so right after the agreement the disk may
// still hold the request.
std::vector<Friend> stored_agreed(const stdfs::path& state) {
    std::vector<Friend> made;

    static_cast<void>(eventually([&made, &state] {
        made = recalled_friends(state, twa::codecs::json()).get();

        return made.size() == 1 && made.front().secret.size() == friend_secret_size && made.front().key.word.empty();
    }));

    return made;
}

// The failure a promise ends with, or a note that it did not fail.
template <typename T>
std::string failure(talcite::Promise<T> one) {
    try {
        static_cast<void>(std::move(one).timeout(patience).get());
    } catch (const std::exception& why) {
        return why.what();
    }

    return "no failure";
}

// Friends for the talks without a daemon: the test itself sets whom the talks know, and counts the
// changes.
class Kindred final : public Kith {
public:
    std::vector<Friend> all;
    int changes = 0;

    // The friend with the given mark, or null.
    Friend* kin(const std::string& id) override {
        const auto found = std::find_if(all.begin(), all.end(), [&id](const Friend& one) { return one.id == id; });

        return found == all.end() ? nullptr : &*found;
    }

    // The test computer's identity.
    [[nodiscard]] const std::string& person() const override { return person_; }

    // No port and no addresses to give.
    [[nodiscard]] Bearings bearings() override { return {}; }

    // Counts a change to the friends.
    void friended() override { ++changes; }

private:
    std::string person_ = "komputer-proby";
};

// Asks the daemon to befriend the owner of the key; the new friend's id, or the refusal code.
std::string befriended(const Giving& asker, const Key& key, const std::string& reaches, const std::string& name) {
    const Answer made = asker.asked("befriend", Object{{"key", Value{spelled(key)}}, {"reaches", Value{reaches}}, {"name", Value{name}}});
    const Value* one = made.ok ? talcite::json::member(*made.ok, "friend") : nullptr;

    return one != nullptr ? text_of(talcite::json::member(*one, "id")) : "refused: " + made.error;
}

}

TRIAL("Friends: the key from both halves is the same on both sides, a fingerprint to compare aloud") {
    const talcite::Bytes calling = talcite::random(32);
    const talcite::Bytes answering = talcite::random(32);
    const std::string id = friend_id();

    OUGHT(decent_friend_id(id));
    OUGHT(!decent_friend_id("ABCDEF0123456789abcdef0123456789"));
    OUGHT(!decent_friend_id(id.substr(1)));

    const talcite::Bytes key = friend_secret(id, calling, answering);

    SAME(key.size(), friend_secret_size);
    OUGHT(key == friend_secret(id, calling, answering));
    OUGHT(key != friend_secret(id, answering, calling));
    OUGHT(key != friend_secret(friend_id(), calling, answering));

    const std::string print = fingerprint(key);

    SAME(print.size(), std::size_t{19});
    SAME(print, fingerprint(key));
    OUGHT(print != fingerprint(friend_secret(id, calling, talcite::random(32))));

    for (std::size_t at = 0; at < print.size(); ++at) {
        if (at % 5 == 4) {
            SAME(print[at], '-');

            continue;
        }

        OUGHT(std::string_view{"ABCDEFGHJKLMNPQRSTUVWXYZ23456789"}.find(print[at]) != std::string_view::npos);
    }

    // Pinned vectors, computed independently (Python, hashlib): the same friendship in another version
    // of the program must give the same key and the same fingerprint.
    const talcite::Bytes pinned =
        friend_secret("0123456789abcdef0123456789abcdef", talcite::Bytes(32, std::byte{0}), talcite::Bytes(32, std::byte{1}));

    SAME(twa::hexed(pinned), std::string{"db2ec55697245fe18a2c88b3f18bce1642aa225b0aad14ca483397cae5a917b4"});
    SAME(fingerprint(pinned), std::string{"FQ89-232M-8NYL-F4CT"});

    // A friendship mark is exactly 32 lowercase hex digits; a key shorter than full is not yet an
    // agreement.
    OUGHT(!decent_friend_id(id + "0"));
    OUGHT(!decent_friend_id("0123456789abcdefg123456789abcdef"));

    Friend half;

    half.secret = talcite::random(16);

    OUGHT(bond(half) == Bond::asking);
}

TRIAL("Friends: addresses, fresh ones first, no repeats or malformed ones, at most eight") {
    SAME(remembered({"10.0.0.2:5000"}, {"203.0.113.7:50000", "10.0.0.2:5000"}),
         (std::vector<std::string>{"203.0.113.7:50000", "10.0.0.2:5000"}));
    SAME(remembered({}, {"bez-portu", "203.0.113.7:0", "203.0.113.7:50000"}), (std::vector<std::string>{"203.0.113.7:50000"}));

    std::vector<std::string> many;

    for (int at = 1; at <= 12; ++at) many.push_back("10.0.0." + std::to_string(at) + ":5000");

    const std::vector<std::string> kept = remembered({"192.168.1.9:5000"}, many);

    SAME(kept.size(), most_friend_reaches);
    SAME(kept.front(), std::string{"10.0.0.1:5000"});
}

TRIAL("Friends: what the other side says of its addresses, without ones inside our own computer") {
    using talcite::net::Address;

    SAME(span_of(Address{"127.0.0.1", 1}), Span::none);
    SAME(span_of(Address{"169.254.3.4", 1}), Span::none);
    SAME(span_of(Address{"::1", 1}), Span::none);
    SAME(span_of(Address{"fe80::1", 1}), Span::none);
    SAME(span_of(Address{"::ffff:127.0.0.1", 1}), Span::none);
    SAME(span_of(Address{"192.168.1.9", 1}), Span::near);
    SAME(span_of(Address{"fd00::5", 1}), Span::near);
    SAME(span_of(Address{"203.0.113.7", 1}), Span::far);
    SAME(span_of(Address{"::ffff:203.0.113.7", 1}), Span::far);

    const std::vector<std::string> said{"127.0.0.1:22", "[::1]:22", "169.254.1.1:80", "LocalHost:22", "a.localhost:22",
                                        "192.168.1.9:5000", "Dom.Example.org:5000", "nic"};

    // Met from afar: only the addresses that reach somewhere, in their single form.
    SAME(heeded(Address{"203.0.113.7", 40000}, said), (std::vector<std::string>{"192.168.1.9:5000", "dom.example.org:5000"}));

    // Met on this very computer: its own loopback addresses are true, malformed ones still go.
    SAME(heeded(Address{"127.0.0.1", 40000}, said).size(), said.size() - 1);

    // Nobody met: nothing inside the computer.
    SAME(heeded(Address{}, said).size(), std::size_t{2});
}

TRIAL("Friends: saving keeps the key and the word apart, and without secrets a request comes back forgotten") {
    const stdfs::path folder = nooked("twa-znajomi-zapis");
    const twa::codecs::Json json = twa::codecs::json();

    Friend agreed;

    agreed.id = friend_id();
    agreed.name = "Laptop Ani";
    agreed.mine = true;
    agreed.reaches = {"203.0.113.7:50000"};
    agreed.person = "0123456789abcdef";
    agreed.made = noon;
    agreed.seen = noon + 1h;
    agreed.secret = talcite::random(32);

    Friend asking = asked_for(Key{"ab12", "slowo1234"}, {"10.0.0.2:5000"}, "NAS", noon);

    asking.trouble = "unreachable";

    // An entry with a malformed mark and a repeated mark do not come back.
    Friend crooked = agreed;

    crooked.id = "krzywy";

    kept_friends(folder, json, {agreed, crooked, asking, agreed}).get();

    SAME(recalled_friends(folder, json).get(), (std::vector<Friend>{agreed, asking}));

    // The file is closed before the next save; on Windows an open file cannot be replaced.
    const std::string plain = [&folder] {
        std::ifstream open{folder / "friends.json", std::ios::binary};

        return std::string{std::istreambuf_iterator<char>{open}, std::istreambuf_iterator<char>{}};
    }();

    OUGHT(plain.find("slowo1234") == std::string::npos);
    OUGHT(plain.find(talcite::base64(agreed.secret)) == std::string::npos);
    OUGHT(plain.find(fingerprint(agreed.secret)) == std::string::npos);

#ifndef _WIN32
    const stdfs::perms rights = stdfs::status(folder / "friend-secrets.json").permissions();

    OUGHT((rights & (stdfs::perms::group_all | stdfs::perms::others_all)) == stdfs::perms::none);
#endif

    stdfs::remove(folder / "friend-secrets.json");

    const std::vector<Friend> lost = recalled_friends(folder, json).get();

    SAME(lost.size(), std::size_t{2});

    if (lost.size() == 2) {
        OUGHT(bond(lost[0]) == Bond::refused);
        SAME(lost[0].refusal, std::string{"forgotten"});
        OUGHT(bond(lost[1]) == Bond::refused);
    }

    // A key of the wrong length in the secrets file counts as no key; a name that is too long is cut.
    Friend named = agreed;

    named.name = std::string(300, 'a');
    kept_friends(folder, json, {named}).get();

    {
        std::ofstream{folder / "friend-secrets.json", std::ios::binary}
            << text(hidden(json, 1, {{agreed.id + "/key", talcite::base64(talcite::random(16))}}));
    }

    const std::vector<Friend> shortened = recalled_friends(folder, json).get();

    SAME(shortened.size(), std::size_t{1});

    if (shortened.size() == 1) {
        SAME(shortened.front().name.size(), std::size_t{200});
        OUGHT(shortened.front().secret.empty());
    }

    // A list in another version of the format is not our list, even if its entry is fine.
    std::ofstream{folder / "friends.json", std::ios::binary}
        << text(encoded(json, Value{Object{{"version", Value{std::int64_t{2}}}, {"friends", Value{talcite::json::Array{described(named)}}}}}));

    OUGHT(recalled_friends(folder, json).get().empty());

    std::ofstream{folder / "friends.json", std::ios::binary} << "{zepsute";

    OUGHT(recalled_friends(folder, json).get().empty());
}

// How to reach the other side: the given addresses, and on request also the beacon on the local
// network. A temporary refusal at the only address is a trouble, not a lasting refusal; with no
// addresses and no answer the result is `nowhere`.
TRIAL("Friends: addresses and beacon, a temporary refusal is a trouble, nobody gives nowhere") {
    const Film film = filmed("twa-znajomi-trafianie");
    const Giving giver{film.root, Arranged{0, std::uint16_t{0}, nullptr}};

    OUGHT(giver.beacon().has_value());

    if (!giver.beacon()) return;

    const auto [invitation, key] = giver.invited(proposed_for(film));

    Taking how{agreed(), ciphers()};

    how.beacon = *giver.beacon();
    how.beacon_to = {talcite::net::Address::loopback(talcite::net::Family::four, *giver.beacon())};
    how.seeking = talcite::net::Patience{1500};

    const std::string dead = talcite::net::Address::loopback(talcite::net::Family::four, 9).spelled();

    const std::vector<talcite::net::Address> only = whereabouts({dead}, key.label, false, how, twa::codecs::json()).get();
    const std::vector<talcite::net::Address> also = whereabouts({dead, dead}, key.label, true, how, twa::codecs::json()).get();

    SAME(only.size(), std::size_t{1});
    SAME(also.size(), std::size_t{2});
    OUGHT(std::find(also.begin(), also.end(), giver.address()) != also.end());

    // A paused invitation: the refusal `paused` arrives as a trouble, not as a lasting refusal.
    OUGHT(giver.asked("pause", Object{{"invitation", Value{invitation}}}).ok.has_value());

    try {
        static_cast<void>(visited({giver.address()}, key, "komputer-ani", how, twa::codecs::json()).get());
        OUGHT(false);
    } catch (const Refused&) {
        OUGHT(false);
    } catch (const std::exception& why) {
        SAME(std::string{why.what()}, std::string{"paused"});
    }

    try {
        static_cast<void>(visited({}, key, "komputer-ani", how, twa::codecs::json()).get());
        OUGHT(false);
    } catch (const Refused&) {
        OUGHT(false);
    } catch (const std::exception& why) {
        SAME(std::string{why.what()}, std::string{"nowhere"});
    }

    // Revoked: a lasting refusal.
    OUGHT(giver.asked("revoke", Object{{"invitation", Value{invitation}}}).ok.has_value());
    SAME(refusal(visited({giver.address()}, key, "komputer-ani", how, twa::codecs::json())), std::string{"revoked"});

    // Several lasting refusals: the first one counts; at the first address was someone who does not
    // know the invitation.
    const Giving stranger{nooked("twa-znajomi-trafianie-obcy")};

    SAME(refusal(visited({stranger.address(), giver.address()}, key, "komputer-ani", how, twa::codecs::json())), std::string{"unknown"});
}

TRIAL("Friends: a request on an invitation that allows it gives both sides the same fingerprint") {
    const Film film = filmed("twa-znajomi-prosba");
    const stdfs::path asking = nooked("twa-znajomi-prosba-prosi");
    const Giving giver = both(nooked("twa-znajomi-prosba-daje"));
    const Giving asker = both(asking);
    const auto [invitation, key] = giver.invited(friendly(film));

    const std::string id = befriended(asker, key, giver.address().spelled(), "Kitchen computer");

    OUGHT(decent_friend_id(id));
    OUGHT(eventually([&asker] { return field(only_friend(asker), "bond") == "agreed"; }));
    OUGHT(eventually([&giver] { return field(only_friend(giver), "bond") == "agreed"; }));

    const std::optional<Value> mine = only_friend(asker);
    const std::optional<Value> theirs = only_friend(giver);

    SAME(field(mine, "id"), id);
    SAME(field(theirs, "id"), id);
    SAME(field(mine, "name"), std::string{"Kitchen computer"});
    SAME(field(theirs, "name"), std::string{"Dla Ani"});
    OUGHT(!field(mine, "print").empty());
    SAME(field(mine, "print"), field(theirs, "print"));

    // The asker remembers the address that accepted it; the answerer remembers the address the request
    // came from, with the server's port.
    const Value* reaches = mine ? talcite::json::member(*mine, "reaches") : nullptr;

    OUGHT(reaches != nullptr && reaches->array() != nullptr && !reaches->array()->empty() &&
          text_of(&reaches->array()->front()) == giver.address().spelled());

    const Value* back = theirs ? talcite::json::member(*theirs, "reaches") : nullptr;

    OUGHT(back != nullptr && back->array() != nullptr && !back->array()->empty() &&
          text_of(&back->array()->front()) == asker.address().spelled());

    // The invitation's log tells who became a friend; the asker no longer holds the word.
    const std::optional<Invitation> given = giver.invitation(invitation);

    OUGHT(given && std::any_of(given->log.begin(), given->log.end(), [](const Note& one) { return one.what == "befriended"; }));
    OUGHT(!field(mine, "label").empty());
    OUGHT(mine && talcite::json::member(*mine, "seen") != nullptr);

    const std::vector<Friend> stored = stored_agreed(asking / "stan");

    OUGHT(stored.size() == 1 && stored.front().key.word.empty() && stored.front().secret.size() == friend_secret_size);
}

TRIAL("Friends: an invitation without friendship refuses, and the request stays with the reason") {
    const Film film = filmed("twa-znajomi-bez");
    const Giving giver = both(nooked("twa-znajomi-bez-daje"));
    const Giving asker = both(nooked("twa-znajomi-bez-prosi"));
    const auto [invitation, key] = giver.invited(proposed_for(film));

    static_cast<void>(befriended(asker, key, giver.address().spelled(), "Ktoś"));

    OUGHT(eventually([&asker] { return field(only_friend(asker), "bond") == "refused"; }));
    SAME(field(only_friend(asker), "refusal"), std::string{"no-friendship"});
    OUGHT(friends_of(giver).empty());

    // A wrong key is a lasting refusal too, and there is still no friend on the other side.
    const Giving other = both(nooked("twa-znajomi-bez-inny"));
    const auto [second, right] = giver.invited(friendly(film));

    std::string wrong = right.word;

    std::rotate(wrong.begin(), wrong.begin() + 1, wrong.end());

    static_cast<void>(befriended(other, Key{right.label, wrong}, giver.address().spelled(), "Zgadujący"));

    OUGHT(eventually([&other] { return field(only_friend(other), "bond") == "refused"; }));
    SAME(field(only_friend(other), "refusal"), std::string{"denied"});
    OUGHT(friends_of(giver).empty());
}

TRIAL("Friends: one person befriends once on an invitation, a second request is refused") {
    const Film film = filmed("twa-znajomi-raz");
    const stdfs::path giving = nooked("twa-znajomi-raz-daje");
    const Giving giver = both(giving);
    const Giving asker = both(nooked("twa-znajomi-raz-prosi"));
    const auto [invitation, key] = giver.invited(friendly(film));

    static_cast<void>(befriended(asker, key, giver.address().spelled(), "Pierwszy"));

    OUGHT(eventually([&giver] { return field(only_friend(giver), "bond") == "agreed"; }));

    // The record keeps who became a friend, so that a restart does not open the door again.
    OUGHT(eventually([&giving] {
        const std::vector<Invitation> kept = recalled(giving / "stan", twa::codecs::json()).get();

        return kept.size() == 1 && kept.front().use.befriended.size() == 1;
    }));

    static_cast<void>(befriended(asker, key, giver.address().spelled(), "Drugi"));

    const auto refused = [&asker] {
        const std::vector<Value> all = friends_of(asker);

        return std::any_of(all.begin(), all.end(), [](const Value& one) {
            return text_of(talcite::json::member(one, "refusal")) == "no-friendship";
        });
    };

    OUGHT(eventually(refused));
    SAME(friends_of(giver).size(), std::size_t{1});
}

TRIAL("Friends: a call either way refreshes the addresses and the last talk") {
    const Giving giver = both(nooked("twa-znajomi-wolanie-daje"));
    const Giving asker = both(nooked("twa-znajomi-wolanie-prosi"));
    const auto [invitation, key] = giver.invited(friends_only());
    const std::string id = befriended(asker, key, giver.address().spelled(), "Druga strona");

    OUGHT(eventually([&giver] { return field(only_friend(giver), "bond") == "agreed"; }));
    OUGHT(eventually([&asker] { return field(only_friend(asker), "bond") == "agreed"; }));

    const auto seen = [](const std::optional<Value>& one) {
        const Value* when = one ? talcite::json::member(*one, "seen") : nullptr;

        return when != nullptr && when->integer() != nullptr ? *when->integer() : std::int64_t{0};
    };

    const std::int64_t before = seen(only_friend(giver));

    std::this_thread::sleep_for(1100ms);

    OUGHT(asker.asked("call", Object{{"friend", Value{id}}}).ok.has_value());
    OUGHT(eventually([&giver, &seen, before] { return seen(only_friend(giver)) > before; }));
    OUGHT(eventually([&asker, &seen, before] { return seen(only_friend(asker)) > before; }));
    SAME(field(only_friend(asker), "trouble"), std::string{});

    // The answerer can call too, at the address the request came from.
    OUGHT(giver.asked("call", Object{{"friend", Value{id}}}).ok.has_value());

    const std::int64_t asked_at = seen(only_friend(asker));

    std::this_thread::sleep_for(1100ms);

    OUGHT(giver.asked("call", Object{{"friend", Value{id}}}).ok.has_value());
    OUGHT(eventually([&asker, &seen, asked_at] { return seen(only_friend(asker)) > asked_at; }));
    SAME(field(only_friend(giver), "trouble"), std::string{});

    // A new name and "this is my computer" change only our own side.
    OUGHT(asker.asked("friend", Object{{"friend", Value{id}}, {"name", Value{"Mój NAS"}}, {"mine", Value{true}}}).ok.has_value());
    SAME(field(only_friend(asker), "name"), std::string{"Mój NAS"});

    const std::optional<Value> marked = only_friend(asker);
    const Value* mine = marked ? talcite::json::member(*marked, "mine") : nullptr;

    OUGHT(mine != nullptr && mine->boolean() != nullptr && *mine->boolean());
    SAME(field(only_friend(giver), "name"), std::string{"Znajomość"});
    SAME(asker.asked("friend", Object{{"friend", Value{id}}, {"name", Value{""}}}).error, std::string{"bad"});
    SAME(asker.asked("friend", Object{{"friend", Value{id}}, {"mine", Value{"tak"}}}).error, std::string{"bad"});
    SAME(asker.asked("call", Object{{"friend", Value{"0123"}}}).error, std::string{"unknown"});
}

TRIAL("Friends: a wrong key is refused, and a strange friendship mark is unknown") {
    const Giving giver = both(nooked("twa-znajomi-klucz-daje"));
    const Giving asker = both(nooked("twa-znajomi-klucz-prosi"));
    const auto [invitation, key] = giver.invited(friends_only());
    const std::string id = befriended(asker, key, giver.address().spelled(), "Druga strona");

    OUGHT(eventually([&asker] { return field(only_friend(asker), "bond") == "agreed"; }));

    SAME(refusal(Visit::called(giver.address(), Kin{id, talcite::random(32)}, "obcy-komputer", ciphers(), twa::codecs::json())),
         std::string{"denied"});
    SAME(refusal(Visit::called(giver.address(), Kin{friend_id(), talcite::random(32)}, "obcy-komputer", ciphers(), twa::codecs::json())),
         std::string{"unknown"});

    OUGHT(field(only_friend(giver), "bond") == "agreed");
}

TRIAL("Friends: removal erases our side at once, and the other side learns of it from a farewell") {
    const stdfs::path leaving = nooked("twa-znajomi-koniec-prosi");
    const Giving giver = both(nooked("twa-znajomi-koniec-daje"));
    const Giving asker = both(leaving);
    const auto [invitation, key] = giver.invited(friends_only());
    const std::string id = befriended(asker, key, giver.address().spelled(), "Druga strona");

    OUGHT(eventually([&giver] { return field(only_friend(giver), "bond") == "agreed"; }));
    OUGHT(eventually([&asker] { return field(only_friend(asker), "bond") == "agreed"; }));

    OUGHT(asker.asked("unfriend", Object{{"friend", Value{id}}}).ok.has_value());
    OUGHT(friends_of(asker).empty());
    OUGHT(eventually([&giver] { return friends_of(giver).empty(); }));

    // The key is gone from disk along with the friend.
    const std::optional<std::string> kept = [&leaving]() -> std::optional<std::string> {
        std::ifstream secrets{leaving / "stan" / "friend-secrets.json", std::ios::binary};

        if (!secrets.is_open()) return std::nullopt;

        return std::string{std::istreambuf_iterator<char>{secrets}, std::istreambuf_iterator<char>{}};
    }();

    OUGHT(kept.has_value());

    OUGHT(kept && kept->find(id) == std::string::npos);
    SAME(asker.asked("unfriend", Object{{"friend", Value{id}}}).error, std::string{"unknown"});
}

TRIAL("Friends: a request nobody answers for `Pace::forsaken` ends refused as unreachable") {
    Arranged arranged{0, std::nullopt, nullptr, 300ms, true};

    arranged.forsaken = 0ms;

    const Giving asker{nooked("twa-znajomi-porzucone"), arranged};
    const auto spare = talcite::net::Address::loopback(talcite::net::Family::four, 9);

    static_cast<void>(befriended(asker, coined(Alphabet::mixed, {}), spare.spelled(), "Dawno"));

    OUGHT(eventually([&asker] { return field(only_friend(asker), "bond") == "refused"; }));
    SAME(field(only_friend(asker), "refusal"), std::string{"unreachable"});
}

TRIAL("Friends: a request without the other side waits and keeps the daemon up while the word is kept") {
    const Giving asker = both(nooked("twa-znajomi-czeka"));
    const auto spare = talcite::net::Address::loopback(talcite::net::Family::four, 9);

    const std::string nobody = befriended(asker, coined(Alphabet::mixed, {}), spare.spelled(), "Nikt");

    OUGHT(eventually([&asker] { return !field(only_friend(asker), "trouble").empty(); }));
    SAME(field(only_friend(asker), "bond"), std::string{"asking"});
    SAME(field(only_friend(asker), "trouble"), std::string{"unreachable"});

    // Only a friend with an agreement can be called.
    SAME(asker.asked("call", Object{{"friend", Value{nobody}}}).error, std::string{"unknown"});

    // After a trouble the retry waits, it does not spin: a side that accepts and hangs up at once
    // sees a few attempts in a second and a half with a 300 ms pause, not dozens. A daemon of its
    // own counts them: the daemon talks to friends one at a time, and the request above to a closed
    // port takes about two seconds an attempt on Windows (a refused connection to this computer is
    // retried by the system before it gives up), so the asker would have no time left for this one.
    {
        const Giving knocker = both(nooked("twa-znajomi-czeka-drzwi"));
        talcite::net::Listener gate{talcite::net::Address::loopback(talcite::net::Family::four, 0)};
        std::atomic<int> knocks{0};
        std::atomic<bool> going{true};

        std::thread door{[&gate, &knocks, &going] {
            while (going.load()) {
                try {
                    talcite::net::Stream one = gate.accept(talcite::net::Patience{100}).get();

                    ++knocks;
                    one.close();
                } catch (const std::exception&) {
                }
            }
        }};

        static_cast<void>(befriended(knocker, coined(Alphabet::mixed, {}), gate.mine().spelled(), "Zamknięte drzwi"));

        std::this_thread::sleep_for(1500ms);

        going = false;
        door.join();
        gate.close();

        OUGHT(knocks.load() >= 2);
        OUGHT(knocks.load() <= 10);
    }

    // Nobody at the first address, someone who does not know the invitation at the second: not
    // everyone refused, so it is a temporary trouble and the request keeps waiting.
    const Giving stranger = both(nooked("twa-znajomi-czeka-obcy"));
    const std::string mixed = befriended(asker, coined(Alphabet::mixed, {}), spare.spelled() + ", " + stranger.address().spelled(), "Obcy");

    OUGHT(eventually([&asker, &mixed] {
        const std::vector<Value> all = friends_of(asker);

        return std::any_of(all.begin(), all.end(), [&mixed](const Value& one) {
            return text_of(talcite::json::member(one, "id")) == mixed && text_of(talcite::json::member(one, "trouble")) == "unknown" &&
                   text_of(talcite::json::member(one, "bond")) == "asking";
        });
    }));

    SAME(asker.asked("befriend", Object{{"key", Value{"nie-kod"}}, {"reaches", Value{""}}, {"name", Value{"x"}}}).error, std::string{"bad"});
    SAME(asker.asked("befriend", Object{{"key", Value{spelled(coined(Alphabet::mixed, {}))}}, {"reaches", Value{""}}, {"name", Value{""}}}).error,
         std::string{"bad"});

    const Giving giver_only{nooked("twa-znajomi-czeka-sam")};

    SAME(giver_only.asked("befriend", Object{{"key", Value{spelled(coined(Alphabet::mixed, {}))}}, {"reaches", Value{""}}, {"name", Value{"x"}}}).error,
         std::string{"not-taking"});
}

TRIAL("Friends: a call also seeks with the beacon, one at a time, and a refusal says who does not know whom") {
    const stdfs::path asking = nooked("twa-znajomi-krag-prosi");
    const Giving giver{nooked("twa-znajomi-krag-daje"), Arranged{0, std::uint16_t{0}, nullptr, 300ms, true}};
    const Giving asker = both(asking);

    OUGHT(giver.beacon().has_value());

    if (!giver.beacon()) return;

    const auto [invitation, key] = giver.invited(friends_only());
    const std::string id = befriended(asker, key, giver.address().spelled(), "Druga strona");

    OUGHT(eventually([&giver] { return field(only_friend(giver), "bond") == "agreed"; }));
    OUGHT(eventually([&asker] { return field(only_friend(asker), "bond") == "agreed"; }));

    const std::vector<Friend> stored = stored_agreed(asking / "stan");

    SAME(stored.size(), std::size_t{1});

    if (stored.size() != 1) return;

    Taking how{agreed(), ciphers()};

    how.beacon = *giver.beacon();
    how.beacon_to = {talcite::net::Address::loopback(talcite::net::Family::four, *giver.beacon())};
    how.seeking = talcite::net::Patience{1500};

    // The beacon answers only for friends with an agreement, not for a request that is waiting.
    const std::string waiting =
        befriended(giver, coined(Alphabet::mixed, {}), talcite::net::Address::loopback(talcite::net::Family::four, 9).spelled(), "Nikt");

    OUGHT(decent_friend_id(waiting));
    OUGHT(whereabouts({}, friend_label(waiting), false, how, twa::codecs::json()).get().empty());

    // The mark of a waiting request does not open a friend's talk; there is no key yet.
    SAME(refusal(Visit::called(giver.address(), Kin{waiting, talcite::random(friend_secret_size)}, "obcy-komputer", ciphers(),
                               twa::codecs::json())),
         std::string{"unknown"});

    talcite::Loop loop;
    Kindred kith;
    Circle circle{kith, how, twa::codecs::json(), Pace{}, loop};

    // The remembered address is no longer valid, so the beacon finds the friend on the local network.
    // A second call during the first one is the same call.
    Friend moved = stored.front();

    moved.reaches = {talcite::net::Address::loopback(talcite::net::Family::four, 9).spelled()};
    moved.seen.reset();
    kith.all = {moved};

    circle.called(id);
    circle.called(id);

    OUGHT(awaited(loop, [&circle] { return !circle.working(); }));
    SAME(kith.changes, 1);
    SAME(kith.all.front().trouble, std::string{});
    OUGHT(kith.all.front().seen.has_value());
    OUGHT(std::find(kith.all.front().reaches.begin(), kith.all.front().reaches.end(), giver.address().spelled()) !=
          kith.all.front().reaches.end());

    // A mark the other side does not know means we are gone there; the same mark with another key
    // means the keys have diverged.
    Friend forgotten = stored.front();

    forgotten.id = friend_id();
    forgotten.reaches = {giver.address().spelled()};

    Friend forged = stored.front();

    forged.secret = talcite::random(friend_secret_size);
    forged.reaches = {giver.address().spelled()};
    kith.all = {forgotten, forged};

    circle.called(forgotten.id);

    OUGHT(awaited(loop, [&circle] { return !circle.working(); }));

    circle.called(forged.id);

    OUGHT(awaited(loop, [&circle] { return !circle.working(); }));
    SAME(kith.all.front().trouble, std::string{"unknown-friend"});
    SAME(kith.all.back().trouble, std::string{"wrong-key"});

    circle.close();
}

TRIAL("Friends: a malformed request, a short key half, a mark already taken and a greeting with two marks") {
    const Giving giver = both(nooked("twa-znajomi-krzywe-daje"));
    const auto [invitation, key] = giver.invited(friends_only());
    const std::string id = friend_id();
    const std::string misunderstood = "The other side did not understand: bad.";

    Visit visit = giver.visit(key).timeout(patience).get();

    SAME(failure(visit.befriend(id, talcite::random(friend_secret_size / 2), Bearings{})), misunderstood);
    OUGHT(friends_of(giver).empty());

    const Befriended got = visit.befriend(id, talcite::random(friend_secret_size), Bearings{}).timeout(patience).get();

    SAME(got.half.size(), friend_secret_size);
    SAME(failure(visit.befriend(id, talcite::random(friend_secret_size), Bearings{})), misunderstood);
    SAME(friends_of(giver).size(), std::size_t{1});

    visit.close();

    // A greeting with both an invitation label and a friendship mark is refused; neither is chosen.
    const twa::codecs::Json json = twa::codecs::json();

    talcite::net::Stream stream = talcite::net::Stream::connect(giver.address(), patience).get();

    greet(stream, json,
          Value{Object{{"versions", Value{talcite::json::Array{Value{wire_version}, Value{wire_version}}}},
                       {"label", Value{key.label}},
                       {"friend", Value{id}},
                       {"person", Value{"komputer-ani"}}}},
          patience)
        .get();

    SAME(text_of(talcite::json::member(greeted(stream, json, patience).get(), "refused")), std::string{"bad"});
}
