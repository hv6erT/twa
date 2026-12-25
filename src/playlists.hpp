#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/path.hpp"

#include "music.hpp"

namespace twa {

struct Listed {
    std::string path{};
    std::string artist{};
    std::string title{};
    std::optional<std::chrono::milliseconds> length{};

    friend bool operator==(const Listed&, const Listed&) = default;
};

struct Playlist {
    struct Entry {
        std::size_t line = 0;
        Listed listed{};
    };

    enum class Letters { plain, utf8, marked, windows };

    std::vector<std::string> lines{};
    std::vector<Entry> entries{};
    Letters letters = Letters::plain;
};

struct ListedTrack {
    int disc = 1;
    int number = 0;
    std::string title{};
    std::optional<std::chrono::milliseconds> length{};
    std::optional<std::size_t> local{};
    bool cut = false;

    friend bool operator==(const ListedTrack&, const ListedTrack&) = default;
};

struct AlbumListing {
    std::string name{};
    std::vector<ListedTrack> tracks{};

    [[nodiscard]] std::size_t missing() const;

    [[nodiscard]] std::size_t cut() const;

    friend bool operator==(const AlbumListing&, const AlbumListing&) = default;
};

[[nodiscard]] bool playlist_named(std::string_view name);

[[nodiscard]] Playlist playlist_read(std::string_view bytes, bool eight);

[[nodiscard]] std::optional<std::string> playlist_repointed(const Playlist& list, const std::vector<std::optional<std::string>>& paths);

[[nodiscard]] std::vector<Listed> listed_in_playlist(const Playlist& list);

[[nodiscard]] std::string listing_named(std::string_view stem);

[[nodiscard]] std::vector<std::optional<std::size_t>> listing_paired(const std::vector<Listed>& listed, const std::vector<Track>& tracks, const std::vector<std::string>& places);

[[nodiscard]] AlbumListing album_listed(std::string name, const std::vector<Listed>& listed, const std::vector<Track>& tracks, const std::vector<std::string>& places);

[[nodiscard]] std::string path_between(const tal::Path& folder, const tal::Path& file);

}
