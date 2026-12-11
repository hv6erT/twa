#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "albums.hpp"
#include "music.hpp"

namespace twa {

struct PairedTrack {
    std::size_t released = 0;
    std::optional<std::size_t> local{};
    double likeness = 0.0;
    bool cut = false;

    friend bool operator==(const PairedTrack&, const PairedTrack&) = default;
};

struct EditionFit {
    std::size_t release = 0;
    std::size_t tracks = 0;
    std::size_t matched = 0;
    double mean = 0.0;
    double score = 0.0;

    friend bool operator==(const EditionFit&, const EditionFit&) = default;
};

struct TrackAlignment {
    EditionFit fit{};
    std::vector<PairedTrack> tracks{};
    std::vector<std::size_t> extra{};

    friend bool operator==(const TrackAlignment&, const TrackAlignment&) = default;
};

struct AlbumFit {
    std::optional<TrackAlignment> best{};
    std::vector<EditionFit> editions{};
    bool recognized = false;

    friend bool operator==(const AlbumFit&, const AlbumFit&) = default;
};

[[nodiscard]] std::string track_title_normalized(std::string_view title);

[[nodiscard]] double title_likeness(std::string_view one, std::string_view other);

[[nodiscard]] double track_likeness(const Track& mine, const Released& theirs);

[[nodiscard]] TrackAlignment tracks_aligned(const std::vector<Track>& local, const AlbumRelease& release, std::size_t index);

[[nodiscard]] AlbumFit album_fitted(const std::vector<Track>& local, const std::vector<AlbumRelease>& editions);

[[nodiscard]] std::vector<std::pair<int, int>> gaps_tagged(const std::vector<Track>& local);

[[nodiscard]] std::string track_code(int disc, int number, bool discs);

}
