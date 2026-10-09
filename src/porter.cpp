#include "twa/porter.hpp"

#include <mutex>
#include <optional>
#include <utility>

#include "talcite/address.hpp"

// **Port otwierany na routerze** (S1b) — szew `Porter`, żeby demon dał się sprawdzić bez routera.
// W programie: `routed`, czyli `talcite::net::Router` — PCP, NAT-PMP, UPnP IGD, po kolei. Bramę
// i nasz adres w jej stronę szukamy przy pierwszym otwarciu i trzymamy razem z routerem, bo router
// pamięta drogę, która zadziałała (odnowienie i zamknięcie idą wtedy od razu). Nieudane otwarcie
// zapomina router: komputer mógł zmienić sieć, a w nowej brama jest inna.
namespace twa::share {

namespace {

class Routed : public Porter, public std::enable_shared_from_this<Routed> {
public:
    explicit Routed(codecs::Xml xml) : xml_(std::move(xml)) {}

    [[nodiscard]] talcite::Promise<talcite::net::Opening> opened(std::uint16_t inside, std::chrono::seconds lasting) override {
        const std::weak_ptr<Routed> weak = weak_from_this();

        return found()
            .then([inside, lasting](const talcite::net::Router& router) {
                return router.open(talcite::net::Carrier::tcp, inside, lasting);
            })
            .fail([weak](const std::exception&) {
                if (const std::shared_ptr<Routed> self = weak.lock()) self->forgotten();
            });
    }

    [[nodiscard]] talcite::Promise<void> closed(talcite::net::Opening one) override {
        return found().then([one](const talcite::net::Router& router) { return router.close(one); });
    }

private:
    [[nodiscard]] talcite::Promise<talcite::net::Router> found() {
        {
            const std::scoped_lock hold{guard_};

            if (router_)
                return talcite::Promise<talcite::net::Router>{[router = *router_](auto resolve, auto) { resolve(router); }};
        }

        const std::weak_ptr<Routed> weak = weak_from_this();
        const codecs::Xml xml = xml_;

        return talcite::net::gateway()
            .then([](const talcite::net::Address& gateway) {
                return talcite::net::leaving(gateway).then([gateway](const talcite::net::Address& mine) {
                    return std::pair{gateway, mine};
                });
            })
            .then([weak, xml](const std::pair<talcite::net::Address, talcite::net::Address>& ends) {
                talcite::net::Routing routing;

                routing.gateway = ends.first;
                routing.mine = ends.second;
                routing.xml = xml;
                routing.label = "twa";

                const talcite::net::Router made{std::move(routing)};

                if (const std::shared_ptr<Routed> self = weak.lock()) {
                    const std::scoped_lock hold{self->guard_};

                    self->router_ = made;
                }

                return made;
            });
    }

    void forgotten() {
        const std::scoped_lock hold{guard_};

        router_.reset();
    }

    codecs::Xml xml_;
    std::mutex guard_;
    std::optional<talcite::net::Router> router_;
};

}

std::shared_ptr<Porter> routed(codecs::Xml xml) { return std::make_shared<Routed>(std::move(xml)); }

}
