#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "albums.hpp"
#include "music.hpp"

namespace twa {

struct Brainz {
    enum class State : std::uint8_t { none, off, asking, found, missing, unmatched, offline };

    State state = State::none;
    std::shared_ptr<const AlbumRelease> release{};
    std::optional<std::size_t> track{};
};

inline constexpr std::array<std::string_view, 10> brainz_keys{"tags.title", "tags.artist", "tags.album", "tags.album_artist", "tags.track", "tags.disc", "tags.date", "tags.label", "tags.catalog", "tags.isrc"};

[[nodiscard]] std::optional<std::size_t> matched(const AlbumRelease& release, const Track& track);

[[nodiscard]] Brainz brainz_of(std::shared_ptr<const AlbumRelease> release, const Track& track);

[[nodiscard]] std::string brainz_value(const Brainz& one, std::string_view key);

[[nodiscard]] bool brainz_agrees(const Brainz& one, std::string_view key, std::string_view value);

[[nodiscard]] std::string brainz_address(std::string_view kind, std::string_view id);

class Releases {
public:
    struct Fetched {
        std::shared_ptr<const AlbumRelease> release;
        std::chrono::system_clock::time_point when;
    };

    explicit Releases(std::size_t most = 2000);

    Releases(const Releases&) = delete;
    Releases& operator=(const Releases&) = delete;

    [[nodiscard]] bool read(std::string_view text);

    [[nodiscard]] std::string written() const;

    void keep(tal::Port<tal::fs::Files> files, tal::Path file);

    [[nodiscard]] const Fetched* find(const std::string& id, std::chrono::system_clock::time_point now) const;

    void put(const std::string& id, std::optional<AlbumRelease> release, std::chrono::system_clock::time_point now);

    [[nodiscard]] std::size_t size() const { return kept_.size(); }

    [[nodiscard]] bool saving() const { return saving_; }

private:
    struct Kept {
        std::string id;
        Fetched fetched;
    };

    void save();

    [[nodiscard]] tal::Task<void> write_releases();

    std::size_t most_;
    std::vector<Kept> kept_;
    tal::Port<tal::fs::Files> files_;
    tal::Path file_;
    bool keeping_ = false;
    bool saving_ = false;
    bool again_ = false;
    tal::Scope scope_;
};

}
