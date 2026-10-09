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

// **Obecność demona w sieci** (S1b): adresy z bliska i ze świata, majak z etykietami czynnych
// zaproszeń i port na routerze — przez podstawionego odźwiernego, który liczy prośby. Router
// prawdziwy sprawdza talcite na podrobionych routerach PCP, NAT-PMP i UPnP; tu sprawdza się, kiedy
// demon prosi, odnawia i zdejmuje.

namespace {

namespace stdfs = std::filesystem;

using namespace twa::share;
using namespace sharing;
using namespace std::chrono_literals;

using talcite::json::Object;
using talcite::json::Value;

talcite::net::Address at(std::string_view text, std::uint16_t port = 0) { return talcite::net::Address{text, port}; }

// Odźwierny z próby: otwiera na podanym adresie zewnętrznym albo odmawia, i liczy.
class Doorman : public Porter {
public:
    Doorman(talcite::net::Address outside, std::chrono::seconds lasting) : outside_(std::move(outside)), lasting_(lasting) {}

    [[nodiscard]] talcite::Promise<talcite::net::Opening> opened(std::uint16_t inside, std::chrono::seconds lasting) override {
        const std::scoped_lock hold{guard_};

        ++opened_;
        inside_ = inside;
        asked_ = lasting;

        if (failing_)
            return talcite::Promise<talcite::net::Opening>{[](auto, auto reject) {
                reject(std::make_exception_ptr(talcite::Trouble{"Router milczy."}));
            }};

        const talcite::net::Opening made{talcite::net::Opener::upnp, talcite::net::Carrier::tcp, inside, outside_, lasting_};

        return talcite::Promise<talcite::net::Opening>{[made](auto resolve, auto) { resolve(made); }};
    }

    [[nodiscard]] talcite::Promise<void> closed(talcite::net::Opening one) override {
        const std::scoped_lock hold{guard_};

        ++closed_;
        last_ = one;

        return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
    }

    void failing(bool given) {
        const std::scoped_lock hold{guard_};

        failing_ = given;
    }

    [[nodiscard]] int opens() const {
        const std::scoped_lock hold{guard_};

        return opened_;
    }

    [[nodiscard]] int closes() const {
        const std::scoped_lock hold{guard_};

        return closed_;
    }

    [[nodiscard]] std::uint16_t inside() const {
        const std::scoped_lock hold{guard_};

        return inside_;
    }

    [[nodiscard]] std::chrono::seconds asked() const {
        const std::scoped_lock hold{guard_};

        return asked_;
    }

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

// Czekanie na warunek, który spełni pętla demona — najdłużej przez `patience`.
template <typename Test>
bool soon(Test test, std::chrono::milliseconds longest = patience) {
    const auto until = std::chrono::steady_clock::now() + longest;

    while (std::chrono::steady_clock::now() < until) {
        if (test()) return true;

        std::this_thread::sleep_for(10ms);
    }

    return test();
}

Value where(const Giving& giving) {
    const Answer got = giving.asked("where");

    const Value* made = got.ok ? talcite::json::member(*got.ok, "where") : nullptr;

    return made != nullptr ? *made : Value{};
}

std::vector<std::string> texts(const Value* list) {
    std::vector<std::string> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const Value& one : *list->array()) made.push_back(text_of(&one));

    return made;
}

bool contains(const std::vector<std::string>& list, const std::string& one) {
    return std::find(list.begin(), list.end(), one) != list.end();
}

}

// Adresy prywatne, dzielone operatora i unikalne lokalnie — z bliska; publiczne i globalne IPv6 —
// ze świata; pętla, łącza lokalne, zero i grupowe — nigdzie. Port serwera wszędzie, numer łącza
// zdjęty. Adres z routera: publiczny idzie do dalekich, inny znaczy dzielony adres.
TRIAL("Obecność: adresy z bliska i ze świata") {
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

TRIAL("Obecność: majak odpowiada portem serwera tylko na etykietę czynnego zaproszenia") {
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

    // Pytanie wysłane dwa razy pod ten sam adres: dwie odpowiedzi, jeden adres.
    same(nearby(code.label, beacon, json, talcite::net::Patience{300}, {to.front(), to.front()}).await().size(),
         std::size_t{1});

    // Majak, który odpowiada byle czym: odpowiedź wypada, a nie staje się adresem.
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

// Odpowiedź majaka: wersja i port; wszystko inne wypada.
TRIAL("Obecność: odpowiedź majaka spoza kształtu wypada") {
    const twa::codecs::Json json = twa::codecs::json();

    ought(unbeaconed(json, beaconed(json, 4321)) == std::optional<std::uint16_t>{4321});
    ought(unbeaconed(json, beaconed(json, 65535)) == std::optional<std::uint16_t>{65535});

    for (const std::string_view bad : {R"({"version":1,"port":0})", R"({"version":1,"port":65536})",
                                       R"({"version":2,"port":4321})", R"({"port":4321})", R"({"version":1})",
                                       R"({"version":1,"port":"4321"})", R"({"version":"1","port":4321})", "majak"})
        ought(!unbeaconed(json, talcite::bytes(std::string{bad})).has_value());

    // Znacznik to SHA-256 kontekstu — wersji i etykiety — i nic innego.
    same(hex_of(beacon_tag("k7mx")), std::string{"2ad19c88092d5fbbfc7999207a7bf1c1487d70749440175a1c811b4124dcfc0d"});
    ought(beacon_tag("k7mx") != beacon_tag("k7my"));
    same(beacon_tag("k7mx").size(), std::size_t{32});
}

// Port na routerze: otwarty, gdy zaproszenie jest czynne, na port serwera, na dwie godziny; adres
// z routera w dalekich; odnowiony w połowie dzierżawy; zdjęty, gdy nic nie jest czynne, i przy końcu.
TRIAL("Obecność: port na routerze otwierany, odnawiany i zdejmowany") {
    const Film film = filmed("twa-obecnosc-router");
    const auto doorman = std::make_shared<Doorman>(at("203.0.113.7", 50000), std::chrono::seconds{2});

    {
        const Giving giving{film.root, Arranged{0, std::nullopt, doorman}};

        std::this_thread::sleep_for(100ms);

        same(doorman->opens(), 0);
        ought(where(giving).type() != talcite::json::Type::null);
        ought(talcite::json::member(where(giving), "door")->type() == talcite::json::Type::null);

        const auto [id, code] = giving.invited(proposed_for(film));

        // Zmiana adresów idzie zdarzeniem do rozmówców: najpierw zaproszenia, potem port na routerze.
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

        // Dzierżawa na dwie sekundy: odnowienie po sekundzie, nie później.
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

// Router, który odmawia: kłopot zdarzeniem, bez portu, i nowa próba po przerwie.
TRIAL("Obecność: odmowa routera to kłopot i nowa próba po przerwie") {
    const Film film = filmed("twa-obecnosc-odmowa");
    const auto doorman = std::make_shared<Doorman>(at("203.0.113.7", 50000), std::chrono::seconds{2});

    doorman->failing(true);

    const Giving giving{film.root, Arranged{0, std::nullopt, doorman, 200ms}};

    const auto [id, code] = giving.invited(proposed_for(film));

    // Zdarzenia płyną same — kolejne odmowy co przerwę — więc czekamy na pierwsze z kłopotem.
    std::optional<Value> trouble;

    for (int each = 0; each < 50 && !trouble; ++each) {
        const Value one = giving.link().told().timeout(patience).await();

        if (text_of(talcite::json::member(one, "event")) == "trouble") trouble = one;
    }

    ought(trouble && text_of(talcite::json::member(*trouble, "what")).find("Router milczy.") != std::string::npos);
    ought(talcite::json::member(where(giving), "door")->type() == talcite::json::Type::null);

    ought(soon([&] { return doorman->opens() >= 2; }));

    doorman->failing(false);

    ought(soon([&] { return talcite::json::member(where(giving), "door")->type() != talcite::json::Type::null; }));

    // Odnowienie, którego router odmówił: portu już nie ma.
    doorman->failing(true);

    ought(soon([&] { return talcite::json::member(where(giving), "door")->type() == talcite::json::Type::null; }));
}

// Adres za CGNAT: router dał adres, który sam nie jest publiczny — znak dla okna zaproszenia.
TRIAL("Obecność: adres z routera spoza świata to adres dzielony") {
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

    // Dzierżawa na dwie godziny: przez chwilę żadnej nowej prośby.
    std::this_thread::sleep_for(300ms);

    same(doorman->opens(), 1);
}

// Demon bez serwera nie ma czego pokazać.
TRIAL("Obecność: demon bez serwera nie zna adresów") {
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
