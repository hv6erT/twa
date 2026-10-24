#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace twa::ui {

[[nodiscard]] std::string codec_name(std::string_view codec);

[[nodiscard]] std::string channels_of(std::uint16_t many);

[[nodiscard]] std::string clocked(std::chrono::milliseconds much);

[[nodiscard]] std::string paced(std::uint64_t bits);

[[nodiscard]] std::string rated(std::uint32_t hertz);

[[nodiscard]] std::string pointed(std::string_view with_point);

}
