#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <optional>

namespace twa::ui {

struct Period {
    const char* key;
    std::optional<std::chrono::seconds> lasting;
};

inline constexpr std::array<Period, 5> periods{{{"hour", std::chrono::hours{1}},
                                               {"day", std::chrono::hours{24}},
                                               {"week", std::chrono::hours{24 * 7}},
                                               {"month", std::chrono::hours{24 * 30}},
                                               {"forever", std::nullopt}}};

inline constexpr std::size_t usual_period = 2;

}
