#pragma once

#include <chrono>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

#include "tal/meta.hpp"

namespace twa {

[[nodiscard]] std::string clocked(std::chrono::milliseconds length);

[[nodiscard]] std::string codec_named(std::string_view codec);

[[nodiscard]] std::string codec_short(std::string_view codec);

[[nodiscard]] std::string channelled(std::uint16_t many);

[[nodiscard]] std::string tagged(const tal::meta::Description& one, std::initializer_list<std::string_view> keys);

[[nodiscard]] std::string bitrate_said(std::uint32_t bits);

[[nodiscard]] std::string rate_said(const tal::meta::Ratio& rate);

[[nodiscard]] std::string aspect_said(const tal::meta::Ratio& aspect);

[[nodiscard]] std::optional<std::string> display_named(const tal::meta::Mastering& display);

[[nodiscard]] std::string vision_said(const tal::meta::DolbyVision& vision);

[[nodiscard]] std::string hdr_said(const tal::meta::Stream& stream);

[[nodiscard]] std::string colours_said(const tal::meta::Stream& stream);

[[nodiscard]] std::string frames_said(const tal::meta::Stream& stream);

[[nodiscard]] std::string track_said(const tal::meta::Stream& stream);

[[nodiscard]] const tal::meta::Stream* picture_of(const tal::meta::Description& one);

[[nodiscard]] std::string primaries_named(std::uint8_t code);

[[nodiscard]] std::string transfer_named(std::uint8_t code);

[[nodiscard]] std::string matrix_named(std::uint8_t code);

}
