#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/address.hpp"
#include "talcite/child.hpp"
#include "talcite/cipher.hpp"
#include "talcite/patience.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/porter.hpp"
#include "twa/scout.hpp"
#include "twa/sieve.hpp"
#include "twa/wire.hpp"

namespace twa::share {

inline constexpr std::int64_t talk_version = 3;

struct Place {
    std::filesystem::path state;
    std::filesystem::path runtime;
    std::optional<talcite::Command> again{};
    bool autostart = true;
};

struct Pace {
    std::chrono::milliseconds idle{60'000};
    std::chrono::milliseconds tick{1'000};
    std::chrono::milliseconds retry{300'000};
    std::chrono::milliseconds forsaken{7LL * 24 * 3'600'000};
};

struct Serving {
    std::shared_ptr<const Agreements> agreements;
    talcite::Seam<talcite::CipherProvider> cipher;
    talcite::net::Address where;
    std::optional<std::uint16_t> beacon{};
    std::shared_ptr<Porter> porter{};
    std::shared_ptr<Scout> scout{};
    std::uint64_t limit = 0;
};

struct Taking {
    std::shared_ptr<const Agreements> agreements;
    talcite::Seam<talcite::CipherProvider> cipher;
    std::uint16_t beacon = beacon_port;
    std::vector<talcite::net::Address> beacon_to{};
    talcite::net::Patience seeking{1500};
    Sieve sieve{};
};

enum class Ending : std::uint8_t { finished, already, failed };

[[nodiscard]] std::filesystem::path lock_in(const std::filesystem::path& runtime);

[[nodiscard]] std::filesystem::path socket_in(const std::filesystem::path& runtime);

[[nodiscard]] bool ours(const std::optional<bool>& kindred);

[[nodiscard]] talcite::Command daemon_in(const std::filesystem::path& folder);

[[nodiscard]] std::uint16_t port_of(const Settings& settings);

[[nodiscard]] std::uint64_t limit_of(const Settings& settings);

[[nodiscard]] std::vector<std::string> discovery_of(const Settings& settings);

[[nodiscard]] Ending served(Place place, codecs::Json json, Pace pace = {}, std::optional<Serving> serving = std::nullopt,
                           std::optional<Taking> taking = std::nullopt);

}
