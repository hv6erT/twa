#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "evidence.hpp"
#include "music.hpp"

namespace twa {

struct Released {
    int disc = 1;
    int number = 0;
    std::string title{};
    std::string artist{};
    std::optional<std::chrono::seconds> length{};
    std::string recording_id{};
    std::vector<std::string> isrcs{};

    friend bool operator==(const Released&, const Released&) = default;
};

struct AlbumRelease {
    std::string source{};
    std::string id{};
    std::string group_id{};
    std::string title{};
    std::string artist{};
    std::string artist_id{};
    std::optional<int> year{};
    std::optional<int> first_year{};
    std::string date{};
    std::string label{};
    std::string catalog{};
    std::string country{};
    std::string medium{};
    int discs = 1;
    std::vector<Released> tracks{};

    friend bool operator==(const AlbumRelease&, const AlbumRelease&) = default;
};

struct AlbumAsked {
    std::string artist{};
    std::string album{};

    friend bool operator==(const AlbumAsked&, const AlbumAsked&) = default;
};

enum class CountFit { same, fewer, more, none };

enum class ReleaseYearFit { same, first, other, none };

struct AlbumWeighing {
    CountFit count_fit = CountFit::none;
    ReleaseYearFit year_fit = ReleaseYearFit::none;
    std::size_t timed = 0;
    std::size_t near = 0;
    double by_count = 1.0;
    double by_lengths = 1.0;
    double by_titles = 1.0;
    double by_artist = 1.0;
    double by_year = 1.0;

    [[nodiscard]] double score() const;

    friend bool operator==(const AlbumWeighing&, const AlbumWeighing&) = default;
};

struct AlbumJudged {
    std::size_t best = 0;
    double certainty = 0.0;
    std::vector<double> certainties{};
    std::vector<AlbumWeighing> weighings{};
    Verdict verdict = Verdict::none;

    friend bool operator==(const AlbumJudged&, const AlbumJudged&) = default;
};

struct AlbumClues {
    std::string artist{};
    std::string album{};
    std::optional<int> year{};
    std::vector<Track> tracks{};
};

[[nodiscard]] AlbumWeighing album_weighed(const AlbumClues& clues, const AlbumRelease& one);

[[nodiscard]] AlbumJudged albums_judged(const AlbumClues& clues, const std::vector<AlbumRelease>& releases);

[[nodiscard]] std::vector<std::optional<std::size_t>> paired(const std::vector<Track>& tracks, const AlbumRelease& one);

[[nodiscard]] std::vector<Track> retagged(const std::vector<Track>& tracks, const AlbumRelease& one);

}
