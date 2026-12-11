#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "music.hpp"

namespace twa {

inline constexpr double mixed_spread = 0.10;

struct AlbumSound {
    std::optional<double> q{};
    double spread = 0.0;
    std::vector<std::optional<double>> tracks{};
    std::vector<std::string> sources{};
    std::vector<std::size_t> source_of{};
    std::vector<std::size_t> weakest{};
    bool mixed = false;

    friend bool operator==(const AlbumSound&, const AlbumSound&) = default;
};

struct RecordingDouble {
    std::size_t track = 0;
    std::size_t album = 0;
    std::size_t other = 0;

    friend bool operator==(const RecordingDouble&, const RecordingDouble&) = default;
};

[[nodiscard]] bool lossless_codec(const Track& one);

[[nodiscard]] double bitrate_q(double kilobits);

[[nodiscard]] double lowpass_kilobits(std::uint32_t hertz);

[[nodiscard]] std::optional<double> track_q(const Track& one);

[[nodiscard]] std::string sound_source(const Track& one);

[[nodiscard]] AlbumSound album_sounded(const std::vector<Track>& tracks);

[[nodiscard]] bool compilation(const std::vector<Track>& tracks);

[[nodiscard]] std::vector<std::vector<RecordingDouble>> recordings_doubled(const std::vector<std::vector<Track>>& albums, const std::vector<AlbumSound>& sounds);

}
