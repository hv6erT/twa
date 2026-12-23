#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "nfo.hpp"

namespace twa {

enum class Fact { title, artist, album, album_artist, genre, year, track, disc, taken, camera, season, episode, episode_title, resolution };

struct Facts {
    std::map<Fact, std::string> values{};
    std::string trouble{};

    friend bool operator==(const Facts&, const Facts&) = default;
};

struct SeriesRead {
    std::map<std::string, std::optional<Nfo>> described{};
};

[[nodiscard]] std::optional<Fact> fact_named(std::string_view word);

[[nodiscard]] std::string fact_said(Fact one);

[[nodiscard]] tal::Task<Facts> facts_of(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, bool pictures, int now, std::shared_ptr<SeriesRead> series);

}
