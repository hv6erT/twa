#include "presence.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <utility>

#include "talcite/beacon.hpp"
#include "talcite/patience.hpp"
#include "talcite/promise.hpp"
#include "twa/wire.hpp"

// **Obecność demona w sieci** (S1b). Serwer tylko słucha; żeby biorący trafił, potrzeba jeszcze
// trzech rzeczy, i wszystkie trzy żyją tu:
//
// - **Majak** w sieci lokalnej — odpowiada na pytanie o etykietę czynnego zaproszenia portem
//   serwera (`beacon_tag`, `beaconed`), więc w tej samej sieci wystarczy sam kod. Port majaka zajęty
//   (drugi użytkownik tego komputera ma swój demon) to kłopot do pokazania, nie koniec demona.
// - **Port na routerze** (`Porter`), póki jakieś zaproszenie jest czynne: otwarty na dwie godziny,
//   odnawiany w połowie, zdejmowany, gdy nic już nie jest czynne, i przy końcu demona. Nieudane
//   otwarcie wraca po przerwie (`Pace::retry`) — router mógł się dopiero obudzić.
// - **Adresy tego komputera**, odświeżane co minutę: laptop zmienia sieci, a okno zaproszenia ma
//   pokazać adresy, które działają teraz.
//
// Wszystko na wątku pętli demona: ciągi dalsze wracają przez `on(loop)`, a demon co obrót podaje
// etykiety czynnych zaproszeń i odbiera „zmieniło się" oraz kłopoty — bez wywołań zwrotnych.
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

unsigned at(const talcite::net::Address& one, std::size_t index) {
    return std::to_integer<unsigned>(one.bytes()[index]);
}

enum class Reach : std::uint8_t { none, near, far };

// Dokąd adres sięga. IPv4: sieci prywatne i adresy dzielone operatora (100.64.0.0/10 — także sieci
// nakładkowe, jak Tailscale) — z bliska; łącza lokalne, pętla i zero — nigdzie; reszta — ze świata.
// IPv6: adresy unikalne lokalnie (fc00::/7) — z bliska; globalne (2000::/3) — ze świata; reszta,
// w tym łącza lokalne bez numeru łącza po drugiej stronie — nigdzie.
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

void kept_once(std::vector<talcite::net::Address>& into, const talcite::net::Address& one) {
    if (std::find(into.begin(), into.end(), one) == into.end()) into.push_back(one);
}

Value listed(const std::vector<talcite::net::Address>& these) {
    Array made;

    for (const talcite::net::Address& one : these) made.push_back(Value{one.spelled()});

    return Value{std::move(made)};
}

std::string_view opener_name(talcite::net::Opener one) {
    switch (one) {
        case talcite::net::Opener::pcp: return "pcp";
        case talcite::net::Opener::pmp: return "pmp";
        case talcite::net::Opener::upnp: return "upnp";
    }

    return "pcp";
}

}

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
    Held(const Serving& how, std::uint16_t port_given, codecs::Json json_given, Pace pace_given, talcite::Loop& loop_given)
        : porter(how.porter), port(port_given), json(std::move(json_given)), pace(pace_given), loop(loop_given) {
        if (!how.beacon) return;

        try {
            post.emplace(*how.beacon);
        } catch (const std::exception& why) {
            troubles.push_back(std::string{"The beacon cannot listen: "} + why.what());
        }
    }

    void beaconed(const std::set<std::string>& labels) {
        if (!post) return;

        for (const std::string& one : offered)
            if (!labels.contains(one)) post->withdraw(beacon_tag(one));

        for (const std::string& one : labels)
            if (!offered.contains(one)) post->offer(beacon_tag(one), twa::share::beaconed(json, port));

        offered = labels;
    }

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

    // Odnowienie w połowie dzierżawy, ale nie częściej niż co sekundę — router, który daje krótkie
    // dzierżawy, nie zaleje się prośbami.
    void opened(const talcite::net::Opening& one) {
        door_busy = false;

        if (!door || !(door->outside == one.outside) || door->by != one.by) changed = true;

        door = one;
        door_at = Clock::now() + std::max<Clock::duration>(one.lasting / 2, std::chrono::seconds{1});
    }

    void refused(const std::exception& why) {
        door_busy = false;
        door_at = Clock::now() + pace.retry;

        if (door) {
            door.reset();
            changed = true;
        }

        troubles.push_back(std::string{"The router did not open the port: "} + why.what());
    }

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

Presence::Presence(const Serving& how, std::uint16_t port, codecs::Json json, Pace pace, talcite::Loop& loop)
    : held_(std::make_shared<Held>(how, port, std::move(json), pace, loop)) {}

bool Presence::synced(const std::set<std::string>& labels) {
    held_->beaconed(labels);
    held_->doored(!labels.empty());
    held_->scanned();

    return std::exchange(held_->changed, false);
}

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

std::optional<std::uint16_t> Presence::beacon() const {
    if (!held_->post) return std::nullopt;

    return held_->post->mine().port();
}

std::vector<std::string> Presence::troubles() { return std::exchange(held_->troubles, {}); }

// Koniec demona: majak milknie od razu, a port na routerze zdejmujemy, czekając chwilę — router,
// który nie odpowie, nie zatrzyma końca, a dzierżawa i tak wygaśnie sama (tak samo ta, której
// otwarcie było jeszcze w drodze).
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
