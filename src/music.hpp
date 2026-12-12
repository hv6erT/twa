#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/meta.hpp"
#include "tal/path.hpp"

#include "library.hpp"

namespace twa {

struct Track {
    tal::Path where{};
    std::string title{};
    std::string artist{};
    std::string album_artist{};
    std::string album{};
    std::optional<int> year{};
    std::string date{};
    std::optional<int> number{};
    std::optional<int> numbers{};
    std::optional<int> disc{};
    std::optional<int> discs{};
    std::optional<std::chrono::milliseconds> length{};
    std::string release_id{};
    std::string recording_id{};
    std::string barcode{};
    std::string catalog{};
    std::string listed{};
    std::optional<std::uint32_t> bitrate{};
    std::string codec{};
    std::string profile{};
    std::optional<std::uint32_t> rate{};
    bool lossless = false;
    std::string encoder{};
    std::optional<std::uint32_t> lowpass{};
    std::optional<std::uint32_t> cutoff{};

    [[nodiscard]] std::string credited() const { return album_artist.empty() ? artist : album_artist; }

    friend bool operator==(const Track&, const Track&) = default;
};

inline constexpr std::string_view various_artists = "Various Artists";

struct Listed {
    std::string path{};
    std::string artist{};
    std::string title{};

    friend bool operator==(const Listed&, const Listed&) = default;
};

struct TrackOrder {
    std::vector<std::pair<int, int>> missing{};
    std::vector<std::pair<int, int>> repeated{};
    std::vector<std::pair<std::size_t, std::size_t>> twins{};
    std::vector<bool> lossless{};

    friend bool operator==(const TrackOrder&, const TrackOrder&) = default;
};

[[nodiscard]] Track track_of(const tal::Path& where, const tal::meta::Description& told, int now);

[[nodiscard]] Track track_tidied(Track one);

[[nodiscard]] std::optional<int> disc_named(std::string_view name);

[[nodiscard]] TrackOrder track_order(const std::vector<Track>& tracks);

[[nodiscard]] bool lossless_sound(std::string_view extension);

[[nodiscard]] std::optional<std::uint32_t> lowpass_read(std::string_view settings);

[[nodiscard]] std::string listing_decoded(std::string_view bytes, bool eight);

[[nodiscard]] std::vector<Listed> listing_read(std::string_view text);

[[nodiscard]] std::string listing_named(std::string_view stem);

[[nodiscard]] std::string catalog_named(std::string_view name);

[[nodiscard]] std::optional<int> year_said(std::string_view date, int now);

[[nodiscard]] std::pair<std::optional<int>, std::optional<int>> numbers_said(std::string_view text);

[[nodiscard]] std::string album_folder(const std::string& artist, const std::string& album, std::optional<int> year);

[[nodiscard]] std::string track_placed(const Track& track, bool many_discs, std::string_view extension);

}
