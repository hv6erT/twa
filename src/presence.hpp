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

struct Reachable {
    std::vector<talcite::net::Address> near;
    std::vector<talcite::net::Address> far;
    bool shared = false;
};

[[nodiscard]] Reachable reachable(const std::vector<talcite::net::Address>& mine, std::uint16_t port,
                                  const std::optional<talcite::net::Opening>& door,
                                  const std::optional<talcite::net::Address>& seen);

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
