#include "presence.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "talcite/address.hpp"
#include "talcite/bytes.hpp"
#include "talcite/beacon.hpp"
#include "talcite/json.hpp"
#include "talcite/router.hpp"
#include "talcite/trouble.hpp"
#include "talcite/udp.hpp"
#include "twa/codecs.hpp"
#include "twa/daemon.hpp"
#include "twa/link.hpp"
#include "twa/porter.hpp"
#include "twa/scout.hpp"
#include "twa/visit.hpp"
#include "twa/wire.hpp"

#include "giving.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"
#include "text.hpp"

// The daemon's presence on the network: addresses near and far, the beacon with the labels of
// active invitations, the port on the router through a stand-in doorman that counts requests, and
// the public address through a stand-in lookout. talcite tests the real router and STUN code
// against fake routers and servers; here we check when the daemon asks, renews and takes the port
// down, when it asks the discovery servers, and that the scout reads a STUN server's answer.

namespace {

namespace stdfs = std::filesystem;

using namespace twa::share;
using namespace sharing;
using namespace std::chrono_literals;

using talcite::json::Object;
using talcite::json::Value;

// An address from its text, with an optional port.
talcite::net::Address at(std::string_view text, std::uint16_t port = 0) { return talcite::net::Address{text, port}; }

// A test doorman: opens on the given outside address or refuses, and counts.
class Doorman : public Porter {
public:
    // A doorman that opens on `outside` for `lasting` at a time.
    Doorman(talcite::net::Address outside, std::chrono::seconds lasting) : outside_(std::move(outside)), lasting_(lasting) {}

    // Records the request and opens the port, or fails while `failing` is set.
    [[nodiscard]] talcite::Promise<talcite::net::Opening> opened(std::uint16_t inside, std::chrono::seconds lasting) override {
        const std::scoped_lock hold{guard_};

        ++opened_;
        inside_ = inside;
        asked_ = lasting;

        if (failing_)
            return talcite::failed<talcite::net::Opening>(std::make_exception_ptr(talcite::Trouble{"The router is silent."}));

        const talcite::net::Opening made{talcite::net::Opener::upnp, talcite::net::Carrier::tcp, inside, outside_, lasting_};

        return talcite::ready(talcite::net::Opening(made));
    }

    // Records which opening was taken down.
    [[nodiscard]] talcite::Promise<void> closed(talcite::net::Opening one) override {
        const std::scoped_lock hold{guard_};

        ++closed_;
        last_ = one;

        return talcite::ready();
    }

    // Makes the next openings fail, or succeed again.
    void failing(bool given) {
        const std::scoped_lock hold{guard_};

        failing_ = given;
    }

    // How many openings were asked for.
    [[nodiscard]] int opens() const {
        const std::scoped_lock hold{guard_};

        return opened_;
    }

    // How many openings were taken down.
    [[nodiscard]] int closes() const {
        const std::scoped_lock hold{guard_};

        return closed_;
    }

    // The inside port of the last opening asked for.
    [[nodiscard]] std::uint16_t inside() const {
        const std::scoped_lock hold{guard_};

        return inside_;
    }

    // The lease the last opening asked for.
    [[nodiscard]] std::chrono::seconds asked() const {
        const std::scoped_lock hold{guard_};

        return asked_;
    }

    // The last opening taken down.
    [[nodiscard]] talcite::net::Opening last() const {
        const std::scoped_lock hold{guard_};

        return last_;
    }

private:
    mutable std::mutex guard_;
    talcite::net::Address outside_;
    std::chrono::seconds lasting_;
    bool failing_ = false;
    int opened_ = 0;
    int closed_ = 0;
    std::uint16_t inside_ = 0;
    std::chrono::seconds asked_{0};
    talcite::net::Opening last_;
};

// A test lookout: tells an address as the public one or fails, and counts the questions.
class Lookout : public Scout {
public:
    // A lookout that tells `told`.
    explicit Lookout(talcite::net::Address told) : seen_(std::move(told)) {}

    // Records the question and tells the address, or fails while `failing` is set.
    [[nodiscard]] talcite::Promise<talcite::net::Address> seen() override {
        const std::scoped_lock hold{guard_};

        ++asked_;

        if (failing_)
            return talcite::failed<talcite::net::Address>(std::make_exception_ptr(talcite::Trouble{"The servers are silent."}));

        return talcite::ready(talcite::net::Address(seen_));
    }

    // Makes the next questions fail, or succeed again.
    void failing(bool given) {
        const std::scoped_lock hold{guard_};

        failing_ = given;
    }

    // How many questions were asked.
    [[nodiscard]] int asks() const {
        const std::scoped_lock hold{guard_};

        return asked_;
    }

private:
    mutable std::mutex guard_;
    talcite::net::Address seen_;
    bool failing_ = false;
    int asked_ = 0;
};

// A STUN Binding success response to `asked` (its transaction number) that tells `ip`:`port` in an
// XOR-MAPPED-ADDRESS attribute, as RFC 5389 has it.
talcite::Bytes stun_answer(const talcite::Bytes& asked, std::array<std::uint8_t, 4> ip, std::uint16_t port) {
    const std::array<std::uint8_t, 4> cookie{0x21, 0x12, 0xA4, 0x42};
    const auto xored = static_cast<std::uint16_t>(port ^ 0x2112);

    std::vector<std::uint8_t> made{0x01, 0x01, 0x00, 0x0C, cookie[0], cookie[1], cookie[2], cookie[3]};

    for (std::size_t at = 8; at < 20 && at < asked.size(); ++at) made.push_back(std::to_integer<std::uint8_t>(asked[at]));

    made.insert(made.end(), {0x00, 0x20, 0x00, 0x08, 0x00, 0x01, static_cast<std::uint8_t>(xored >> 8),
                             static_cast<std::uint8_t>(xored & 0xFF)});

    for (std::size_t at = 0; at < 4; ++at) made.push_back(static_cast<std::uint8_t>(ip[at] ^ cookie[at]));

    talcite::Bytes bytes;

    for (const std::uint8_t one : made) bytes.push_back(static_cast<std::byte>(one));

    return bytes;
}

// Waits for a condition the daemon's loop will meet, at most for `longest`.
template <typename Test>
bool soon(Test test, std::chrono::milliseconds longest = patience) {
    const auto until = std::chrono::steady_clock::now() + longest;

    while (std::chrono::steady_clock::now() < until) {
        if (test()) return true;

        std::this_thread::sleep_for(10ms);
    }

    return test();
}

// The daemon's answer to `where`, or null when it refuses.
Value where(const Giving& giving) {
    const Answer got = giving.asked("where");

    const Value* made = got.ok ? talcite::json::member(*got.ok, "where") : nullptr;

    return made != nullptr ? *made : Value{};
}

// The strings of a JSON list; empty when there is no list.
std::vector<std::string> texts(const Value* list) {
    std::vector<std::string> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const Value& one : *list->array()) made.push_back(text_of(&one));

    return made;
}

// Whether the list holds the string.
bool contains(const std::vector<std::string>& list, const std::string& one) {
    return std::find(list.begin(), list.end(), one) != list.end();
}

}

// Private, carrier-shared and unique local addresses are near; public and global IPv6 addresses are
// far; loopback, link-local, zero and multicast addresses are nowhere. The server's port goes
// everywhere, the zone index is dropped. An address from the router: a public one goes to the far
// ones, any other means a shared address.
TRIAL("Presence: addresses near and far") {
    const std::vector<talcite::net::Address> mine{
        at("192.168.1.20"), at("10.0.0.5"),  at("172.16.3.4"),   at("172.32.0.1"),  at("100.64.0.9"),  at("100.128.0.1"),
        at("127.0.0.1"),    at("169.254.1.1"), at("0.0.0.0"),    at("224.0.0.1"),   at("8.8.4.4"),     at("::1"),
        at("fe80::1%2"),    at("fd12::5"),   at("2001:db8::7"),  at("ff02::1"),     at("192.168.1.20"), at("2001:db8::8%3"),
        at("172.15.0.1"),   at("172.31.255.1"), at("100.63.0.1")};

    const Reachable seen = reachable(mine, 4321, std::nullopt, std::nullopt);

    std::vector<std::string> near;
    std::vector<std::string> far;

    for (const auto& one : seen.near) near.push_back(one.spelled());
    for (const auto& one : seen.far) far.push_back(one.spelled());

    SAME(near, (std::vector<std::string>{"192.168.1.20:4321", "10.0.0.5:4321", "172.16.3.4:4321", "100.64.0.9:4321",
                                         "[fd12::5]:4321", "172.31.255.1:4321"}));
    SAME(far, (std::vector<std::string>{"172.32.0.1:4321", "100.128.0.1:4321", "8.8.4.4:4321", "[2001:db8::7]:4321",
                                        "[2001:db8::8]:4321", "172.15.0.1:4321", "100.63.0.1:4321"}));
    OUGHT(!seen.shared);

    const talcite::net::Opening open{talcite::net::Opener::pcp, talcite::net::Carrier::tcp, 4321, at("203.0.113.7", 50000),
                                     std::chrono::seconds{7200}};

    const Reachable routed = reachable({at("192.168.1.20")}, 4321, open, std::nullopt);

    SAME(routed.far.size(), std::size_t{1});
    OUGHT(!routed.far.empty() && routed.far.front().spelled() == "203.0.113.7:50000");
    OUGHT(!routed.shared);

    const talcite::net::Opening carrier{talcite::net::Opener::pcp, talcite::net::Carrier::tcp, 4321, at("100.70.1.2", 50000),
                                        std::chrono::seconds{7200}};

    const Reachable behind = reachable({}, 4321, carrier, std::nullopt);

    OUGHT(behind.far.empty());
    OUGHT(behind.shared);
}

// The address the discovery servers see counts only when the router gave no external address: with
// the server's port, since the port they see belongs to the scout's own socket, and only when it is
// public. An opening without an external address leaves room for it too.
TRIAL("Presence: the address from the discovery servers counts only without one from the router") {
    const std::optional<talcite::net::Address> seen{at("203.0.113.9", 61000)};

    const auto spelled = [](const Reachable& one) {
        std::vector<std::string> made;

        for (const auto& each : one.far) made.push_back(each.spelled());

        return made;
    };

    SAME(spelled(reachable({at("192.168.1.20")}, 4321, std::nullopt, seen)), (std::vector<std::string>{"203.0.113.9:4321"}));

    // Twice, from this computer and from the servers: once.
    SAME(spelled(reachable({at("203.0.113.9")}, 4321, std::nullopt, seen)), (std::vector<std::string>{"203.0.113.9:4321"}));

    const talcite::net::Opening open{talcite::net::Opener::pcp, talcite::net::Carrier::tcp, 4321, at("198.51.100.4", 50000),
                                     std::chrono::seconds{7200}};

    SAME(spelled(reachable({}, 4321, open, seen)), (std::vector<std::string>{"198.51.100.4:50000"}));

    const talcite::net::Opening carrier{talcite::net::Opener::pcp, talcite::net::Carrier::tcp, 4321, at("100.70.1.2", 50000),
                                        std::chrono::seconds{7200}};

    const Reachable behind = reachable({}, 4321, carrier, seen);

    OUGHT(behind.far.empty());
    OUGHT(behind.shared);

    const talcite::net::Opening blind{talcite::net::Opener::upnp, talcite::net::Carrier::tcp, 4321, talcite::net::Address{},
                                      std::chrono::seconds{7200}};

    SAME(spelled(reachable({}, 4321, blind, seen)), (std::vector<std::string>{"203.0.113.9:4321"}));

    OUGHT(reachable({}, 4321, std::nullopt, at("10.1.2.3", 61000)).far.empty());
    OUGHT(reachable({}, 4321, std::nullopt, talcite::net::Address{}).far.empty());
}

TRIAL("Presence: the beacon answers with the server port only to the label of an active invitation") {
    const Film film = filmed("twa-obecnosc-majak");
    const Giving giving{film.root, Arranged{0, std::uint16_t{0}, nullptr}};

    OUGHT(giving.beacon().has_value());

    if (!giving.beacon()) return;

    const std::uint16_t beacon = *giving.beacon();
    const std::vector<talcite::net::Address> to{talcite::net::Address::loopback(talcite::net::Family::four, beacon)};
    const twa::codecs::Json json = twa::codecs::json();

    const auto [id, key] = giving.invited(proposed_for(film));

    std::vector<talcite::net::Address> found;

    OUGHT(soon([&] {
        found = nearby(key.label, beacon, json, talcite::net::Patience{300}, to).get();

        return !found.empty();
    }));

    SAME(found.size(), std::size_t{1});
    OUGHT(!found.empty() && found.front() == giving.address());

    OUGHT(nearby("zzzz", beacon, json, talcite::net::Patience{300}, to).get().empty());

    // A query sent twice to the same address: two answers, one address.
    SAME(nearby(key.label, beacon, json, talcite::net::Patience{300}, {to.front(), to.front()}).get().size(),
         std::size_t{1});

    // A beacon that answers with junk: the answer is dropped instead of becoming an address.
    talcite::net::Beacon liar{0};

    liar.offer(beacon_tag("abcd"), talcite::bytes("bzdura"));

    OUGHT(nearby("abcd", liar.mine().port(), json, talcite::net::Patience{300},
                 {talcite::net::Address::loopback(talcite::net::Family::four, liar.mine().port())})
              .get()
              .empty());

    liar.close();

    SAME(giving.state("pause", id), std::string{"paused"});

    OUGHT(soon([&] { return nearby(key.label, beacon, json, talcite::net::Patience{300}, to).get().empty(); }));

    SAME(giving.state("resume", id), std::string{"active"});

    OUGHT(soon([&] { return !nearby(key.label, beacon, json, talcite::net::Patience{300}, to).get().empty(); }));
}

// A beacon's answer holds the version and the port; anything else is dropped.
TRIAL("Presence: a beacon answer out of shape is dropped") {
    const twa::codecs::Json json = twa::codecs::json();

    OUGHT(unbeaconed(json, beaconed(json, 4321)) == std::optional<std::uint16_t>{4321});
    OUGHT(unbeaconed(json, beaconed(json, 65535)) == std::optional<std::uint16_t>{65535});

    for (const std::string_view bad : {R"({"version":1,"port":0})", R"({"version":1,"port":65536})",
                                       R"({"version":2,"port":4321})", R"({"port":4321})", R"({"version":1})",
                                       R"({"version":1,"port":"4321"})", R"({"version":"1","port":4321})", "majak"})
        OUGHT(!unbeaconed(json, talcite::bytes(std::string{bad})).has_value());

    // The tag is the SHA-256 of the context (the version and the label) and nothing else.
    SAME(twa::hexed(beacon_tag("k7mx")), std::string{"2ad19c88092d5fbbfc7999207a7bf1c1487d70749440175a1c811b4124dcfc0d"});
    OUGHT(beacon_tag("k7mx") != beacon_tag("k7my"));
    SAME(beacon_tag("k7mx").size(), std::size_t{32});
}

// The port on the router: opened while an invitation is active, onto the server's port, for two
// hours; the address from the router among the far ones; renewed halfway through the lease; taken
// down when nothing is active, and at the end.
TRIAL("Presence: the router port is opened, renewed and taken down") {
    const Film film = filmed("twa-obecnosc-router");
    const auto doorman = std::make_shared<Doorman>(at("203.0.113.7", 50000), std::chrono::seconds{2});

    {
        const Giving giving{film.root, Arranged{0, std::nullopt, doorman}};

        std::this_thread::sleep_for(100ms);

        SAME(doorman->opens(), 0);
        OUGHT(where(giving).type() != talcite::json::Type::null);
        OUGHT(talcite::json::member(where(giving), "door")->type() == talcite::json::Type::null);

        const auto [id, key] = giving.invited(proposed_for(film));

        // A change of addresses reaches the callers as an event: first the invitations, then the
        // router port.
        bool told_door = false;

        for (int each = 0; each < 20 && !told_door; ++each) {
            const Value one = giving.link().told().timeout(patience).get();
            const Value* about = talcite::json::member(one, "where");
            const Value* door = about != nullptr ? talcite::json::member(*about, "door") : nullptr;

            told_door = text_of(talcite::json::member(one, "event")) == "where" && door != nullptr &&
                        door->type() != talcite::json::Type::null;
        }

        OUGHT(told_door);

        OUGHT(soon([&] { return doorman->opens() >= 1; }));
        SAME(doorman->inside(), giving.address().port());
        SAME(doorman->asked().count(), std::int64_t{7200});

        OUGHT(soon([&] { return contains(texts(talcite::json::member(where(giving), "far")), "203.0.113.7:50000"); }));

        const Value seen = where(giving);
        const Value* door = talcite::json::member(seen, "door");

        OUGHT(door != nullptr && text_of(talcite::json::member(*door, "by")) == "upnp");
        OUGHT(door != nullptr && text_of(talcite::json::member(*door, "outside")) == "203.0.113.7:50000");

        const Value* port = talcite::json::member(seen, "port");

        OUGHT(port != nullptr && port->integer() != nullptr && *port->integer() == giving.address().port());

        // A two-second lease: renewed after one second, not later.
        OUGHT(soon([&] { return doorman->opens() >= 2; }, 1800ms));
        SAME(doorman->closes(), 0);

        SAME(giving.state("pause", id), std::string{"paused"});

        OUGHT(soon([&] { return doorman->closes() == 1; }));
        SAME(doorman->last().outside.spelled(), std::string{"203.0.113.7:50000"});
        OUGHT(talcite::json::member(where(giving), "door")->type() == talcite::json::Type::null);

        SAME(giving.state("resume", id), std::string{"active"});

        OUGHT(soon([&] { return talcite::json::member(where(giving), "door")->type() != talcite::json::Type::null; }));
    }

    SAME(doorman->closes(), 2);
}

// A router that refuses: a trouble event, no port, and a new attempt after a pause.
TRIAL("Presence: a router refusal is a trouble and a new attempt after a pause") {
    const Film film = filmed("twa-obecnosc-odmowa");
    const auto doorman = std::make_shared<Doorman>(at("203.0.113.7", 50000), std::chrono::seconds{2});

    doorman->failing(true);

    const Giving giving{film.root, Arranged{0, std::nullopt, doorman, 200ms}};

    const auto [id, key] = giving.invited(proposed_for(film));

    // Events keep flowing by themselves (another refusal after each pause), so we wait for the first
    // one with a trouble.
    std::optional<Value> trouble;

    for (int each = 0; each < 50 && !trouble; ++each) {
        const Value one = giving.link().told().timeout(patience).get();

        if (text_of(talcite::json::member(one, "event")) == "trouble") trouble = one;
    }

    OUGHT(trouble && text_of(talcite::json::member(*trouble, "what")).find("The router is silent.") != std::string::npos);
    OUGHT(talcite::json::member(where(giving), "door")->type() == talcite::json::Type::null);

    OUGHT(soon([&] { return doorman->opens() >= 2; }));

    doorman->failing(false);

    OUGHT(soon([&] { return talcite::json::member(where(giving), "door")->type() != talcite::json::Type::null; }));

    // A renewal the router refused: the port is gone.
    doorman->failing(true);

    OUGHT(soon([&] { return talcite::json::member(where(giving), "door")->type() == talcite::json::Type::null; }));
}

// An address behind CGNAT: the router gave an address that is itself not public, a sign for the
// invitation window.
TRIAL("Presence: a non-public address from the router is a shared address") {
    const Film film = filmed("twa-obecnosc-cgnat");
    const auto doorman = std::make_shared<Doorman>(at("100.70.1.2", 50000), std::chrono::seconds{7200});

    const Giving giving{film.root, Arranged{0, std::nullopt, doorman}};

    const auto [id, key] = giving.invited(proposed_for(film));

    OUGHT(soon([&] {
        const Value seen = where(giving);
        const Value* shared = talcite::json::member(seen, "shared");

        return shared != nullptr && shared->boolean() != nullptr && *shared->boolean();
    }));

    OUGHT(!contains(texts(talcite::json::member(where(giving), "far")), "100.70.1.2:50000"));

    // A two-hour lease: no new request for a while.
    std::this_thread::sleep_for(300ms);

    SAME(doorman->opens(), 1);
}

// A daemon without a server has nothing to show.
TRIAL("Presence: a daemon without a server knows no addresses") {
    const stdfs::path root = nooked("twa-obecnosc-bez");
    const Place place{root / "stan", root / "ulotny", std::nullopt};

    auto ended = std::async(std::launch::async, [place] { return served(place, twa::codecs::json(), Pace{60'000ms, 20ms}); });

    std::optional<Link> link;

    OUGHT(soon([&] {
        link = Link::reached(place.runtime, twa::codecs::json()).get();

        return link.has_value();
    }));

    if (!link) return;

    const Answer got = link->asked("where").timeout(patience).get();

    OUGHT(!got.ok);
    SAME(got.error, std::string{"not-serving"});

    static_cast<void>(link->asked("quit").timeout(patience).get());
    static_cast<void>(ended.wait_for(patience));
}

// Without a router that maps ports, the discovery servers tell the public address: not before
// anything is active, then once, and not again on every turn of the daemon.
TRIAL("Presence: without an address from the router, the discovery servers tell the public one") {
    const Film film = filmed("twa-obecnosc-stun");
    const auto lookout = std::make_shared<Lookout>(at("203.0.113.9", 61000));
    const Giving giving{film.root, Arranged{.scout = lookout}};

    std::this_thread::sleep_for(100ms);

    SAME(lookout->asks(), 0);

    const auto [id, key] = giving.invited(proposed_for(film));
    const std::string seen = "203.0.113.9:" + std::to_string(giving.address().port());

    OUGHT(soon([&] { return contains(texts(talcite::json::member(where(giving), "far")), seen); }));
    SAME(lookout->asks(), 1);

    std::this_thread::sleep_for(200ms);

    SAME(lookout->asks(), 1);
}

// A router that maps ports comes first: while it is being asked and once it gave its external
// address, the discovery servers are not asked; after a refusal they are, and the router's address
// takes the place of theirs when it comes.
TRIAL("Presence: the discovery servers are asked only when the router gives no address") {
    const Film film = filmed("twa-obecnosc-stun-router");
    const auto doorman = std::make_shared<Doorman>(at("198.51.100.4", 50000), std::chrono::seconds{7200});
    const auto lookout = std::make_shared<Lookout>(at("203.0.113.9", 61000));

    {
        const Giving giving{film.root, Arranged{.porter = doorman, .scout = lookout}};

        const auto [id, key] = giving.invited(proposed_for(film));

        OUGHT(soon([&] { return contains(texts(talcite::json::member(where(giving), "far")), "198.51.100.4:50000"); }));

        std::this_thread::sleep_for(200ms);

        SAME(lookout->asks(), 0);
    }

    doorman->failing(true);

    const Giving giving{film.root, Arranged{.porter = doorman, .retry = 300ms, .scout = lookout}};

    const auto [id, key] = giving.invited(proposed_for(film));
    const std::string seen = "203.0.113.9:" + std::to_string(giving.address().port());

    OUGHT(soon([&] { return contains(texts(talcite::json::member(where(giving), "far")), seen); }));
    OUGHT(lookout->asks() >= 1);

    doorman->failing(false);

    OUGHT(soon([&] {
        const std::vector<std::string> far = texts(talcite::json::member(where(giving), "far"));

        return contains(far, "198.51.100.4:50000") && !contains(far, seen);
    }));
}

// Discovery servers that do not tell: a trouble event, no address from them, and a new question
// after a pause.
TRIAL("Presence: a discovery failure is a trouble and a new question after a pause") {
    const Film film = filmed("twa-obecnosc-stun-cisza");
    const auto lookout = std::make_shared<Lookout>(at("203.0.113.9", 61000));

    lookout->failing(true);

    const Giving giving{film.root, Arranged{.retry = 200ms, .scout = lookout}};

    const auto [id, key] = giving.invited(proposed_for(film));

    std::optional<Value> trouble;

    for (int each = 0; each < 50 && !trouble; ++each) {
        const Value one = giving.link().told().timeout(patience).get();

        if (text_of(talcite::json::member(one, "event")) == "trouble") trouble = one;
    }

    OUGHT(trouble && text_of(talcite::json::member(*trouble, "what")).find("The servers are silent.") != std::string::npos);
    OUGHT(trouble && text_of(talcite::json::member(*trouble, "what")).find("discovery") != std::string::npos);

    OUGHT(soon([&] { return lookout->asks() >= 2; }));

    lookout->failing(false);

    const std::string seen = "203.0.113.9:" + std::to_string(giving.address().port());

    OUGHT(soon([&] { return contains(texts(talcite::json::member(where(giving), "far")), seen); }));
}

// The program's scout against a STUN server on this computer: the names are "name:port" (a bare
// name gets the STUN port), the ones that cannot be a server are skipped, and the address comes
// from the server's answer. No servers, no scout; no server that can be found, or none that
// answers, is a trouble.
TRIAL("Presence: the scout asks a STUN server and reads the address it sees") {
    OUGHT(scouted({}, talcite::net::Patience{500}) == nullptr);

    const talcite::net::Udp server{talcite::net::Address::loopback(talcite::net::Family::four, 0)};
    const std::string named = "127.0.0.1:" + std::to_string(server.mine().port());

    auto answered = std::async(std::launch::async, [server] {
        const talcite::net::Datagram asked = server.receive(1500, talcite::net::Patience{5000}).get();

        server.send(asked.from, stun_answer(asked.bytes, {203, 0, 113, 9}, 61000), talcite::net::Patience{1000}).get();
    });

    const std::shared_ptr<Scout> scout = scouted({"", "[::1", "nowhere:0", "nowhere:x", named}, talcite::net::Patience{3000});

    OUGHT(scout != nullptr);

    if (!scout) return;

    SAME(scout->seen().timeout(patience).get().spelled(), std::string{"203.0.113.9:61000"});

    answered.get();

    THREW(static_cast<void>(scouted({"", "a:0", "[::1"}, talcite::net::Patience{500})->seen().timeout(patience).get()));

    const talcite::net::Udp silent{talcite::net::Address::loopback(talcite::net::Family::four, 0)};
    std::string why;

    try {
        static_cast<void>(scouted({"127.0.0.1:" + std::to_string(silent.mine().port())}, talcite::net::Patience{300})
                              ->seen()
                              .timeout(patience)
                              .get());
    } catch (const std::exception& one) {
        why = one.what();
    }

    SAME(why, std::string{"No discovery server answered."});
}
