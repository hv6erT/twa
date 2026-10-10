#include "presence.hpp"

#include <algorithm>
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
#include "talcite/beacon.hpp"
#include "talcite/json.hpp"
#include "talcite/router.hpp"
#include "talcite/trouble.hpp"
#include "twa/codecs.hpp"
#include "twa/daemon.hpp"
#include "twa/link.hpp"
#include "twa/porter.hpp"
#include "twa/visit.hpp"
#include "twa/wire.hpp"

#include "giving.hpp"
#include "proving.hpp"
#include "stage.hpp"

// The daemon's presence on the network: addresses near and far, the beacon with the labels of
// active invitations, and the port on the router, through a stand-in doorman that counts requests.
// talcite tests the real router code against fake PCP, NAT-PMP and UPnP routers; here we check when
// the daemon asks, renews and takes the port down.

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
            return talcite::Promise<talcite::net::Opening>{[](auto, auto reject) {
                reject(std::make_exception_ptr(talcite::Trouble{"The router is silent."}));
            }};

        const talcite::net::Opening made{talcite::net::Opener::upnp, talcite::net::Carrier::tcp, inside, outside_, lasting_};

        return talcite::Promise<talcite::net::Opening>{[made](auto resolve, auto) { resolve(made); }};
    }

    // Records which opening was taken down.
    [[nodiscard]] talcite::Promise<void> closed(talcite::net::Opening one) override {
        const std::scoped_lock hold{guard_};

        ++closed_;
        last_ = one;

        return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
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

    const Reachable seen = reachable(mine, 4321, std::nullopt);

    std::vector<std::string> near;
    std::vector<std::string> far;

    for (const auto& one : seen.near) near.push_back(one.spelled());
    for (const auto& one : seen.far) far.push_back(one.spelled());

    same(near, (std::vector<std::string>{"192.168.1.20:4321", "10.0.0.5:4321", "172.16.3.4:4321", "100.64.0.9:4321",
                                         "[fd12::5]:4321", "172.31.255.1:4321"}));
    same(far, (std::vector<std::string>{"172.32.0.1:4321", "100.128.0.1:4321", "8.8.4.4:4321", "[2001:db8::7]:4321",
                                        "[2001:db8::8]:4321", "172.15.0.1:4321", "100.63.0.1:4321"}));
    ought(!seen.shared);

    const talcite::net::Opening open{talcite::net::Opener::pcp, talcite::net::Carrier::tcp, 4321, at("203.0.113.7", 50000),
                                     std::chrono::seconds{7200}};

    const Reachable routed = reachable({at("192.168.1.20")}, 4321, open);

    same(routed.far.size(), std::size_t{1});
    ought(!routed.far.empty() && routed.far.front().spelled() == "203.0.113.7:50000");
    ought(!routed.shared);

    const talcite::net::Opening carrier{talcite::net::Opener::pcp, talcite::net::Carrier::tcp, 4321, at("100.70.1.2", 50000),
                                        std::chrono::seconds{7200}};

    const Reachable behind = reachable({}, 4321, carrier);

    ought(behind.far.empty());
    ought(behind.shared);
}

TRIAL("Presence: the beacon answers with the server port only to the label of an active invitation") {
    const Film film = filmed("twa-obecnosc-majak");
    const Giving giving{film.root, Arranged{0, std::uint16_t{0}, nullptr}};

    ought(giving.beacon().has_value());

    if (!giving.beacon()) return;

    const std::uint16_t beacon = *giving.beacon();
    const std::vector<talcite::net::Address> to{talcite::net::Address::loopback(talcite::net::Family::four, beacon)};
    const twa::codecs::Json json = twa::codecs::json();

    const auto [id, code] = giving.invited(proposed_for(film));

    std::vector<talcite::net::Address> found;

    ought(soon([&] {
        found = nearby(code.label, beacon, json, talcite::net::Patience{300}, to).await();

        return !found.empty();
    }));

    same(found.size(), std::size_t{1});
    ought(!found.empty() && found.front() == giving.address());

    ought(nearby("zzzz", beacon, json, talcite::net::Patience{300}, to).await().empty());

    // A query sent twice to the same address: two answers, one address.
    same(nearby(code.label, beacon, json, talcite::net::Patience{300}, {to.front(), to.front()}).await().size(),
         std::size_t{1});

    // A beacon that answers with junk: the answer is dropped instead of becoming an address.
    talcite::net::Beacon liar{0};

    liar.offer(beacon_tag("abcd"), talcite::bytes("bzdura"));

    ought(nearby("abcd", liar.mine().port(), json, talcite::net::Patience{300},
                 {talcite::net::Address::loopback(talcite::net::Family::four, liar.mine().port())})
              .await()
              .empty());

    liar.close();

    same(giving.state("pause", id), std::string{"paused"});

    ought(soon([&] { return nearby(code.label, beacon, json, talcite::net::Patience{300}, to).await().empty(); }));

    same(giving.state("resume", id), std::string{"active"});

    ought(soon([&] { return !nearby(code.label, beacon, json, talcite::net::Patience{300}, to).await().empty(); }));
}

// A beacon's answer holds the version and the port; anything else is dropped.
TRIAL("Presence: a beacon answer out of shape is dropped") {
    const twa::codecs::Json json = twa::codecs::json();

    ought(unbeaconed(json, beaconed(json, 4321)) == std::optional<std::uint16_t>{4321});
    ought(unbeaconed(json, beaconed(json, 65535)) == std::optional<std::uint16_t>{65535});

    for (const std::string_view bad : {R"({"version":1,"port":0})", R"({"version":1,"port":65536})",
                                       R"({"version":2,"port":4321})", R"({"port":4321})", R"({"version":1})",
                                       R"({"version":1,"port":"4321"})", R"({"version":"1","port":4321})", "majak"})
        ought(!unbeaconed(json, talcite::bytes(std::string{bad})).has_value());

    // The tag is the SHA-256 of the context (the version and the label) and nothing else.
    same(hex_of(beacon_tag("k7mx")), std::string{"2ad19c88092d5fbbfc7999207a7bf1c1487d70749440175a1c811b4124dcfc0d"});
    ought(beacon_tag("k7mx") != beacon_tag("k7my"));
    same(beacon_tag("k7mx").size(), std::size_t{32});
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

        same(doorman->opens(), 0);
        ought(where(giving).type() != talcite::json::Type::null);
        ought(talcite::json::member(where(giving), "door")->type() == talcite::json::Type::null);

        const auto [id, code] = giving.invited(proposed_for(film));

        // A change of addresses reaches the callers as an event: first the invitations, then the
        // router port.
        bool told_door = false;

        for (int each = 0; each < 20 && !told_door; ++each) {
            const Value one = giving.link().told().timeout(patience).await();
            const Value* about = talcite::json::member(one, "where");
            const Value* door = about != nullptr ? talcite::json::member(*about, "door") : nullptr;

            told_door = text_of(talcite::json::member(one, "event")) == "where" && door != nullptr &&
                        door->type() != talcite::json::Type::null;
        }

        ought(told_door);

        ought(soon([&] { return doorman->opens() >= 1; }));
        same(doorman->inside(), giving.address().port());
        same(doorman->asked().count(), std::int64_t{7200});

        ought(soon([&] { return contains(texts(talcite::json::member(where(giving), "far")), "203.0.113.7:50000"); }));

        const Value seen = where(giving);
        const Value* door = talcite::json::member(seen, "door");

        ought(door != nullptr && text_of(talcite::json::member(*door, "by")) == "upnp");
        ought(door != nullptr && text_of(talcite::json::member(*door, "outside")) == "203.0.113.7:50000");

        const Value* port = talcite::json::member(seen, "port");

        ought(port != nullptr && port->integer() != nullptr && *port->integer() == giving.address().port());

        // A two-second lease: renewed after one second, not later.
        ought(soon([&] { return doorman->opens() >= 2; }, 1800ms));
        same(doorman->closes(), 0);

        same(giving.state("pause", id), std::string{"paused"});

        ought(soon([&] { return doorman->closes() == 1; }));
        same(doorman->last().outside.spelled(), std::string{"203.0.113.7:50000"});
        ought(talcite::json::member(where(giving), "door")->type() == talcite::json::Type::null);

        same(giving.state("resume", id), std::string{"active"});

        ought(soon([&] { return talcite::json::member(where(giving), "door")->type() != talcite::json::Type::null; }));
    }

    same(doorman->closes(), 2);
}

// A router that refuses: a trouble event, no port, and a new attempt after a pause.
TRIAL("Presence: a router refusal is a trouble and a new attempt after a pause") {
    const Film film = filmed("twa-obecnosc-odmowa");
    const auto doorman = std::make_shared<Doorman>(at("203.0.113.7", 50000), std::chrono::seconds{2});

    doorman->failing(true);

    const Giving giving{film.root, Arranged{0, std::nullopt, doorman, 200ms}};

    const auto [id, code] = giving.invited(proposed_for(film));

    // Events keep flowing by themselves (another refusal after each pause), so we wait for the first
    // one with a trouble.
    std::optional<Value> trouble;

    for (int each = 0; each < 50 && !trouble; ++each) {
        const Value one = giving.link().told().timeout(patience).await();

        if (text_of(talcite::json::member(one, "event")) == "trouble") trouble = one;
    }

    ought(trouble && text_of(talcite::json::member(*trouble, "what")).find("The router is silent.") != std::string::npos);
    ought(talcite::json::member(where(giving), "door")->type() == talcite::json::Type::null);

    ought(soon([&] { return doorman->opens() >= 2; }));

    doorman->failing(false);

    ought(soon([&] { return talcite::json::member(where(giving), "door")->type() != talcite::json::Type::null; }));

    // A renewal the router refused: the port is gone.
    doorman->failing(true);

    ought(soon([&] { return talcite::json::member(where(giving), "door")->type() == talcite::json::Type::null; }));
}

// An address behind CGNAT: the router gave an address that is itself not public, a sign for the
// invitation window.
TRIAL("Presence: a non-public address from the router is a shared address") {
    const Film film = filmed("twa-obecnosc-cgnat");
    const auto doorman = std::make_shared<Doorman>(at("100.70.1.2", 50000), std::chrono::seconds{7200});

    const Giving giving{film.root, Arranged{0, std::nullopt, doorman}};

    const auto [id, code] = giving.invited(proposed_for(film));

    ought(soon([&] {
        const Value seen = where(giving);
        const Value* shared = talcite::json::member(seen, "shared");

        return shared != nullptr && shared->boolean() != nullptr && *shared->boolean();
    }));

    ought(!contains(texts(talcite::json::member(where(giving), "far")), "100.70.1.2:50000"));

    // A two-hour lease: no new request for a while.
    std::this_thread::sleep_for(300ms);

    same(doorman->opens(), 1);
}

// A daemon without a server has nothing to show.
TRIAL("Presence: a daemon without a server knows no addresses") {
    const stdfs::path root = nooked("twa-obecnosc-bez");
    const Place place{root / "stan", root / "ulotny", std::nullopt};

    auto ended = std::async(std::launch::async, [place] { return served(place, twa::codecs::json(), Pace{60'000ms, 20ms}); });

    std::optional<Link> link;

    ought(soon([&] {
        link = Link::reached(place.runtime, twa::codecs::json()).await();

        return link.has_value();
    }));

    if (!link) return;

    const Answer got = link->asked("where").timeout(patience).await();

    ought(!got.ok);
    same(got.error, std::string{"not-serving"});

    static_cast<void>(link->asked("quit").timeout(patience).await());
    static_cast<void>(ended.wait_for(patience));
}
