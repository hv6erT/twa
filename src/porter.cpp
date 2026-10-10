#include "twa/porter.hpp"

#include <mutex>
#include <optional>
#include <utility>

#include "talcite/address.hpp"

// A port opened on the router, behind the `Porter` seam so that the daemon can be tested without a
// router. In the program it is `routed`, that is `talcite::net::Router`, which tries PCP, NAT-PMP
// and UPnP IGD in turn. The gateway and our address towards it are looked up at the first opening
// and kept together with the router, because the router remembers the protocol that worked (renewal
// and closing then go straight to it). A failed opening forgets the router: the computer may have
// moved to another network, where the gateway is different.
namespace twa::share {

namespace {

class Routed : public Porter, public std::enable_shared_from_this<Routed> {
public:
    explicit Routed(codecs::Xml xml) : xml_(std::move(xml)) {}

    // Opens the TCP port `inside` on the router for `lasting`. On failure the remembered router is
    // forgotten, so the next attempt looks for the gateway again.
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

    // Closes an opening made earlier, through the same router.
    [[nodiscard]] talcite::Promise<void> closed(talcite::net::Opening one) override {
        return found().then([one](const talcite::net::Router& router) { return router.close(one); });
    }

private:
    // The router: the remembered one at once, or a new one built from the gateway and our address
    // towards it, which is then remembered. The lock guards only the remembered router, because the
    // lookup itself runs on the pool.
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

    // Forgets the remembered router, so the next opening looks for the gateway again.
    void forgotten() {
        const std::scoped_lock hold{guard_};

        router_.reset();
    }

    codecs::Xml xml_;
    std::mutex guard_;
    std::optional<talcite::net::Router> router_;
};

}

// The program's porter, on the real router; `xml` reads the UPnP device descriptions.
std::shared_ptr<Porter> routed(codecs::Xml xml) { return std::make_shared<Routed>(std::move(xml)); }

}
