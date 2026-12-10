#pragma once

#include <chrono>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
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
    std::optional<std::chrono::milliseconds> length{};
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
    std::string group_title{};
    std::string disambiguation{};
    std::string status{};
    std::string barcode{};

    friend bool operator==(const AlbumRelease&, const AlbumRelease&) = default;
};

struct AlbumAsked {
    std::string artist{};
    std::string album{};
    std::vector<std::string> titles{};
    std::string disc{};
    std::vector<std::string> releases{};
    std::vector<std::string> groups{};
    std::vector<std::string> addresses{};
    std::string barcode{};
    std::string catalog{};

    friend bool operator==(const AlbumAsked&, const AlbumAsked&) = default;
};

enum class CountFit { same, fewer, more, none };

enum class ReleaseYearFit { same, first, near, other, none };

struct AlbumWeighing {
    CountFit count_fit = CountFit::none;
    ReleaseYearFit year_fit = ReleaseYearFit::none;
    std::size_t paired = 0;
    std::size_t timed = 0;
    std::size_t near = 0;
    std::size_t titled = 0;
    std::size_t alike = 0;
    std::size_t missing = 0;
    std::size_t extra = 0;
    std::size_t heard = 0;
    bool tagged = false;
    bool read = false;
    double by_ids = 1.0;
    double by_disc = 1.0;
    double by_heard = 1.0;
    double by_lengths = 1.0;
    double by_count = 1.0;
    double by_title = 1.0;
    double by_tracks = 1.0;
    double by_artist = 1.0;
    double by_year = 1.0;
    double by_discs = 1.0;
    double by_edition = 1.0;
    double by_status = 1.0;
    bool described = false;
    bool barcoded = false;
    bool catalogued = false;
    double by_described = 1.0;
    double by_barcode = 1.0;
    double by_catalog = 1.0;

    [[nodiscard]] double score() const;

    friend bool operator==(const AlbumWeighing&, const AlbumWeighing&) = default;
};

struct AlbumGroup {
    std::string id{};
    std::string title{};
    std::string artist{};
    std::optional<int> year{};
    std::vector<std::size_t> editions{};
    double share = 0.0;

    friend bool operator==(const AlbumGroup&, const AlbumGroup&) = default;
};

struct AlbumJudged {
    std::size_t best = 0;
    double certainty = 0.0;
    double edition = 0.0;
    std::vector<double> certainties{};
    std::vector<AlbumWeighing> weighings{};
    std::vector<AlbumGroup> groups{};
    Verdict verdict = Verdict::none;

    friend bool operator==(const AlbumJudged&, const AlbumJudged&) = default;
};

struct AlbumClues {
    std::string artist{};
    std::string album{};
    std::optional<int> year{};
    std::vector<Track> tracks{};
    std::vector<std::string> marks{};
    int discs = 0;
    std::set<std::string> read{};
    std::map<std::string, std::size_t> heard{};
    std::size_t printed = 0;
    std::set<std::string> described{};
    std::string barcode{};
    std::string catalog{};
};

[[nodiscard]] std::vector<std::string> edition_marks(std::string_view name);

[[nodiscard]] std::string album_title_normalized(std::string_view title);

[[nodiscard]] std::string barcode_normalized(std::string_view code);

[[nodiscard]] std::string catalog_normalized(std::string_view code);

[[nodiscard]] AlbumWeighing album_weighed(const AlbumClues& clues, const AlbumRelease& one);

[[nodiscard]] AlbumJudged albums_judged(const AlbumClues& clues, const std::vector<AlbumRelease>& releases);

[[nodiscard]] std::vector<std::optional<std::size_t>> paired(const std::vector<Track>& tracks, const AlbumRelease& one);

[[nodiscard]] std::vector<Track> retagged(const std::vector<Track>& tracks, const AlbumRelease& one);

[[nodiscard]] tal::meta::Edit tags_edit(const Track& now, const Track& after);

[[nodiscard]] tal::meta::Edit tags_before(const Track& now, const tal::meta::Edit& after);

}
