#include "presence.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <utility>

#include "talcite/beacon.hpp"
#include "talcite/patience.hpp"
#include "talcite/promise.hpp"
#include "twa/wire.hpp"

// The daemon's presence on the network. The server only listens; for the receiving side to find it,
// three more things are needed, and all three live here:
//
// - A beacon on the local network. It answers a question about the label of an active invitation
//   with the server's port (`beacon_tag`, `beaconed`), so on the same network the code alone is
//   enough. A beacon port already taken (another user of this computer runs their own daemon) is a
//   trouble to show, not the end of the daemon.
// - A port on the router (`Porter`) while some invitation is active: opened for two hours, renewed
//   halfway through, and removed when nothing is active any more and when the daemon ends. A failed
//   opening is retried after a pause (`Pace::retry`), since the router may have only just woken up.
// - The addresses of this computer, refreshed every minute: a laptop changes networks, and the
//   invitation window has to show the addresses that work now.
//
// Everything runs on the daemon loop's thread: continuations come back through on(loop), and on every
// turn the daemon passes in the labels of active invitations and takes back "something changed" and
// the troubles, with no callbacks.
namespace twa::share {

namespace {

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

using Clock = std::chrono::steady_clock;

constexpr std::chrono::seconds door_lasting{7200};

constexpr std::chrono::seconds rescanning{60};

constexpr std::chrono::milliseconds closing{3000};

// Byte `index` of the address, as a number.
unsigned at(const talcite::net::Address& one, std::size_t index) {
    return std::to_integer<unsigned>(one.bytes()[index]);
}

enum class Reach : std::uint8_t { none, near, far };

// How far an address reaches. IPv4: private networks and carrier-grade shared addresses
// (100.64.0.0/10, also used by overlay networks such as Tailscale) are near; link-local, loopback
// and zero reach nowhere; the rest is far, reachable from the world. IPv6: unique local addresses
// (fc00::/7) are near; global ones (2000::/3) are far; the rest, including link-local addresses,
// which are useless without the link's scope number on the other side, reach nowhere.
Reach reach_of(const talcite::net::Address& one) {
    if (one.family() == talcite::net::Family::four) {
        const unsigned a = at(one, 0);
        const unsigned b = at(one, 1);

        if (a == 0 || a == 127 || (a == 169 && b == 254) || a >= 224) return Reach::none;

        if (a == 10 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168) || (a == 100 && b >= 64 && b <= 127))
            return Reach::near;

        return Reach::far;
    }

    if (one.family() == talcite::net::Family::six) {
        const unsigned a = at(one, 0);

        if ((a & 0xfe) == 0xfc) return Reach::near;

        if ((a & 0xe0) == 0x20) return Reach::far;
    }

    return Reach::none;
}

// Appends the address to `into` unless it is already there.
void kept_once(std::vector<talcite::net::Address>& into, const talcite::net::Address& one) {
    if (std::find(into.begin(), into.end(), one) == into.end()) into.push_back(one);
}

// The addresses as a JSON array of their spelled-out forms.
Value listed(const std::vector<talcite::net::Address>& these) {
    Array made;

    for (const talcite::net::Address& one : these) made.push_back(Value{one.spelled()});

    return Value{std::move(made)};
}

// The name of the port-mapping protocol as it appears in `where`.
std::string_view opener_name(talcite::net::Opener one) {
    switch (one) {
        case talcite::net::Opener::pcp: return "pcp";
        case talcite::net::Opener::pmp: return "pmp";
        case talcite::net::Opener::upnp: return "upnp";
    }

    return "pcp";
}

}

// Sorts this computer's addresses, with the server's port set, into near and far, without
// duplicates; IPv6 scope numbers are cleared. The router's external address counts as far when it
// is public; otherwise `shared` is set: the router got an external address that is not public
// itself (CGNAT, or a second router on the way).
Reachable reachable(const std::vector<talcite::net::Address>& mine, std::uint16_t port,
                    const std::optional<talcite::net::Opening>& door) {
    Reachable made;

    for (talcite::net::Address one : mine) {
        if (one.family() == talcite::net::Family::six) one.scope(0);

        one.port(port);

        const Reach reach = reach_of(one);

        if (reach == Reach::near) kept_once(made.near, one);

        if (reach == Reach::far) kept_once(made.far, one);
    }

    if (door && door->outside.held()) {
        if (reach_of(door->outside) == Reach::far) kept_once(made.far, door->outside);
        else made.shared = true;
    }

    return made;
}

struct Presence::Held : std::enable_shared_from_this<Held> {
    // Starts the beacon when the setup asks for one; a beacon that cannot listen becomes a trouble.
    Held(const Serving& how, std::uint16_t port_given, codecs::Json json_given, Pace pace_given, talcite::Loop& loop_given)
        : porter(how.porter), port(port_given), json(std::move(json_given)), pace(pace_given), loop(loop_given) {
        if (!how.beacon) return;

        try {
            post.emplace(*how.beacon);
        } catch (const std::exception& why) {
            troubles.push_back(std::string{"The beacon cannot listen: "} + why.what());
        }
    }

    // Brings the beacon's offers in line with the active labels: withdraws the ones that ended and
    // offers the new ones.
    void beaconed(const std::set<std::string>& labels) {
        if (!post) return;

        for (const std::string& one : offered)
            if (!labels.contains(one)) post->withdraw(beacon_tag(one));

        for (const std::string& one : labels)
            if (!offered.contains(one)) post->offer(beacon_tag(one), twa::share::beaconed(json, port));

        offered = labels;
    }

    // Opens the router port when `wanted` and none is held or due for renewal, or closes the held
    // one when nothing is active any more. One request at a time; a held opening without a lease
    // time is permanent and needs no renewal.
    void doored(bool wanted) {
        if (!porter || door_busy) return;

        if (wanted) {
            if (door && door->lasting.count() == 0) return;

            if (Clock::now() < door_at) return;

            door_busy = true;

            const std::weak_ptr<Held> weak = weak_from_this();

            door_flight.emplace(porter->opened(port, door_lasting)
                                    .on(loop)
                                    .then([weak](const talcite::net::Opening& one) {
                                        if (const std::shared_ptr<Held> self = weak.lock()) self->opened(one);
                                    })
                                    .fail([weak](const std::exception& why) {
                                        if (const std::shared_ptr<Held> self = weak.lock()) self->refused(why);
                                    }));
            door_flight->start();

            return;
        }

        if (!door) return;

        const talcite::net::Opening one = *door;

        door.reset();
        door_at = {};
        changed = true;
        door_busy = true;

        const std::weak_ptr<Held> weak = weak_from_this();

        door_flight.emplace(porter->closed(one)
                                .on(loop)
                                .then([weak] {
                                    if (const std::shared_ptr<Held> self = weak.lock()) self->door_busy = false;
                                })
                                .fail([weak](const std::exception& why) {
                                    const std::shared_ptr<Held> self = weak.lock();

                                    if (!self) return;

                                    self->door_busy = false;
                                    self->troubles.push_back(std::string{"The router did not close the port: "} + why.what());
                                }));
        door_flight->start();
    }

    // Records a successful opening. Renewal comes halfway through the lease, but not more often than
    // once a second, so that a router that gives short leases is not flooded with requests.
    void opened(const talcite::net::Opening& one) {
        door_busy = false;

        if (!door || !(door->outside == one.outside) || door->by != one.by) changed = true;

        door = one;
        door_at = Clock::now() + std::max<Clock::duration>(one.lasting / 2, std::chrono::seconds{1});
    }

    // Records a failed opening as a trouble and tries again after `Pace::retry`.
    void refused(const std::exception& why) {
        door_busy = false;
        door_at = Clock::now() + pace.retry;

        if (door) {
            door.reset();
            changed = true;
        }

        troubles.push_back(std::string{"The router did not open the port: "} + why.what());
    }

    // Refreshes this computer's addresses at most once a minute; a failed scan keeps the old ones
    // until the next attempt.
    void scanned() {
        if (scanning || (scanned_at && Clock::now() - *scanned_at < rescanning)) return;

        scanning = true;

        const std::weak_ptr<Held> weak = weak_from_this();

        scan_flight.emplace(talcite::net::mine()
                                .on(loop)
                                .then([weak](std::vector<talcite::net::Address> got) {
                                    const std::shared_ptr<Held> self = weak.lock();

                                    if (!self) return;

                                    self->scanning = false;
                                    self->scanned_at = Clock::now();

                                    if (got != self->mine) {
                                        self->mine = std::move(got);
                                        self->changed = true;
                                    }
                                })
                                .fail([weak](const std::exception&) {
                                    const std::shared_ptr<Held> self = weak.lock();

                                    if (!self) return;

                                    self->scanning = false;
                                    self->scanned_at = Clock::now();
                                }));
        scan_flight->start();
    }

    std::shared_ptr<Porter> porter;
    std::uint16_t port;
    codecs::Json json;
    Pace pace;
    talcite::Loop& loop;

    std::optional<talcite::net::Beacon> post;
    std::set<std::string> offered;

    std::optional<talcite::net::Opening> door;
    bool door_busy = false;
    Clock::time_point door_at{};
    std::optional<talcite::Promise<void>> door_flight;

    std::vector<talcite::net::Address> mine;
    bool scanning = false;
    std::optional<Clock::time_point> scanned_at;
    std::optional<talcite::Promise<void>> scan_flight;

    bool changed = false;
    std::vector<std::string> troubles;
};

// Presence on the network beyond the listening socket itself: a beacon with the labels of active
// invitations, a router port while anything is active, and this computer's addresses. All of it
// is used from the daemon loop's thread.
Presence::Presence(const Serving& how, std::uint16_t port, codecs::Json json, Pace pace, talcite::Loop& loop)
    : held_(std::make_shared<Held>(how, port, std::move(json), pace, loop)) {}

// One turn of the daemon: brings the beacon, the router port and the addresses up to date with the
// active labels. True when what `where` reports has changed since the last call.
bool Presence::synced(const std::set<std::string>& labels) {
    held_->beaconed(labels);
    held_->doored(!labels.empty());
    held_->scanned();

    return std::exchange(held_->changed, false);
}

// Where the server can be reached, as JSON: the port, the beacon's port, the near and far addresses,
// the router opening and whether the external address is shared.
Value Presence::where() const {
    const Reachable seen = reachable(held_->mine, held_->port, held_->door);

    Value door{};

    if (held_->door)
        door = Value{Object{{"by", Value{std::string{opener_name(held_->door->by)}}},
                            {"outside", Value{held_->door->outside.spelled()}},
                            {"lasting", Value{static_cast<std::int64_t>(held_->door->lasting.count())}}}};

    return Value{Object{{"port", Value{static_cast<std::int64_t>(held_->port)}},
                        {"beacon", held_->post ? Value{static_cast<std::int64_t>(held_->post->mine().port())} : Value{}},
                        {"near", listed(seen.near)},
                        {"far", listed(seen.far)},
                        {"door", std::move(door)},
                        {"shared", Value{seen.shared}}}};
}

// The port the beacon listens on, or nothing when there is no beacon.
std::optional<std::uint16_t> Presence::beacon() const {
    if (!held_->post) return std::nullopt;

    return held_->post->mine().port();
}

// The troubles gathered since the last call; the list is emptied.
std::vector<std::string> Presence::troubles() { return std::exchange(held_->troubles, {}); }

// Ends the daemon's presence: the beacon falls silent at once, and the router port is removed with a
// short wait. A router that does not answer does not hold up the shutdown, and the lease expires on
// its own anyway (as does one whose opening was still under way).
void Presence::close() {
    if (held_->post) {
        held_->post->close();
        held_->post.reset();
    }

    held_->offered.clear();

    if (!held_->porter || !held_->door) return;

    const talcite::net::Opening one = *held_->door;

    held_->door.reset();

    try {
        held_->porter->closed(one).timeout(closing).await();
    } catch (const std::exception&) {
    }
}

}
