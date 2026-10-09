#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace twa::ui {

struct Sizes {
    bool brief = false;
    bool thousand = false;
    bool norm = false;
};

void sizes(Sizes given);

[[nodiscard]] const Sizes& sizes();

[[nodiscard]] std::string sized(std::uintmax_t much, int room, const Sizes& how, std::string_view point);

[[nodiscard]] std::string sized(std::uintmax_t much, int room = 7);

[[nodiscard]] std::string spoken(std::uintmax_t much, const Sizes& how, std::string_view point);

[[nodiscard]] std::string spoken(std::uintmax_t much);

}
