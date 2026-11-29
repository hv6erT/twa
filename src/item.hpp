#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clock.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "library.hpp"
#include "nfo.hpp"
#include "operations.hpp"

namespace twa {

enum class Belonging { video, subtitles, nfo, poster, fanart, extra, other };

struct Companion {
    tal::Path where{};
    Belonging belonging = Belonging::other;

    friend bool operator==(const Companion&, const Companion&) = default;
};

struct DiskEpisode {
    int season = 0;
    int number = 0;
    std::string title{};
    tal::Path where{};

    friend bool operator==(const DiskEpisode&, const DiskEpisode&) = default;
};

struct Item {
    tal::Path root{};
    Library library{};
    tal::Path where{};
    NfoKind kind = NfoKind::movie;
    bool foldered = false;
    tal::Path video{};
    tal::Path nfo{};
    bool nfo_there = false;
    std::optional<Nfo> described{};
    std::vector<Companion> files{};
    std::vector<Identity> known{};
    tal::Path poster{};
    bool poster_there = false;
    std::vector<DiskEpisode> episodes{};
};

[[nodiscard]] tal::Path library_trash(const tal::Path& root);

[[nodiscard]] tal::Path put_aside(const tal::Path& root, std::string_view name, const tal::Port<tal::Clock>& clock = {});

[[nodiscard]] tal::Task<std::vector<DiskEpisode>> episodes_of(tal::Port<tal::fs::Files> files, tal::Path folder, int now);

[[nodiscard]] tal::Task<std::vector<Operation::Trace>> replaced(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path file, tal::Bytes content, tal::Port<tal::Clock> clock = {});

[[nodiscard]] Belonging belonging_of(std::string_view name);

[[nodiscard]] std::vector<Companion> companions(const tal::Path& video, const std::vector<tal::fs::Entry>& beside, bool foldered);

[[nodiscard]] tal::Path poster_of(const tal::Path& video, bool foldered);

[[nodiscard]] tal::Task<std::optional<Item>> item_of(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, int now);

}
