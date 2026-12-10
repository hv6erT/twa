#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

#include "tal/path.hpp"

namespace twa {

struct Decision {
    std::string source{};
    std::string id{};
    std::string title{};
    bool by_hand = false;
    std::string release{};

    friend bool operator==(const Decision&, const Decision&) = default;
};

using Decisions = std::map<std::string, Decision>;

inline constexpr std::string_view decisions_file = "decisions.json";

[[nodiscard]] std::string decision_key(const tal::Path& where, bool folder, std::uint64_t measure, int now);

[[nodiscard]] Decisions decisions_read(std::string_view text);

[[nodiscard]] std::string decisions_written(const Decisions& all);

}
