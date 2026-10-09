#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "talcite/address.hpp"
#include "talcite/json.hpp"
#include "talcite/loop.hpp"
#include "talcite/router.hpp"
#include "twa/codecs.hpp"
#include "twa/daemon.hpp"

namespace twa::share {

// Adresy, pod którymi serwer jest osiągalny: z tej samej sieci i ze świata. `shared` — router dał
// adres zewnętrzny, który sam nie jest publiczny (CGNAT albo drugi router po drodze).
struct Reachable {
    std::vector<talcite::net::Address> near;
    std::vector<talcite::net::Address> far;
    bool shared = false;
};

[[nodiscard]] Reachable reachable(const std::vector<talcite::net::Address>& mine, std::uint16_t port,
                                  const std::optional<talcite::net::Opening>& door);

// Obecność demona w sieci, poza samym nasłuchem: majak z etykietami czynnych zaproszeń, port na
// routerze, póki coś jest czynne, i adresy tego komputera. Wszystko z wątku pętli demona.
class Presence {
public:
    struct Held;

    Presence(const Serving& how, std::uint16_t port, codecs::Json json, Pace pace, talcite::Loop& loop);

    [[nodiscard]] bool synced(const std::set<std::string>& labels);

    [[nodiscard]] talcite::json::Value where() const;

    [[nodiscard]] std::optional<std::uint16_t> beacon() const;

    [[nodiscard]] std::vector<std::string> troubles();

    void close();

private:
    std::shared_ptr<Held> held_;
};

}
