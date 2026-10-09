#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "talcite/json.hpp"
#include "twa/settings.hpp"
#include "twa/wire.hpp"

namespace twa::share {

struct Sieve {
    std::vector<std::string> blocked;
    std::uint64_t largest = 0;

    friend bool operator==(const Sieve&, const Sieve&) = default;
};

[[nodiscard]] bool passes(const Sieve& sieve, const Shared& one);

[[nodiscard]] std::vector<Shared> sifted(const std::vector<Shared>& forest, const Sieve& sieve);

[[nodiscard]] Sieve sieve_of(const Settings& settings);

[[nodiscard]] talcite::json::Value described(const Sieve& one);

[[nodiscard]] Sieve sieve_from(const talcite::json::Value& one);

}
