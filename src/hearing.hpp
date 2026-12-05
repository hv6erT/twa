#pragma once

#include <chrono>
#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "music.hpp"

namespace twa {

class Source;

inline constexpr std::string_view fpcalc_name = "fpcalc";

inline constexpr std::string_view acoustid_secret = "twa: AcoustID";

struct Fingerprint {
    std::chrono::milliseconds length{};
    std::string fingerprint{};

    friend bool operator==(const Fingerprint&, const Fingerprint&) = default;
};

struct Heard {
    std::string recording{};
    double score = 0.0;
    std::vector<std::string> releases{};

    friend bool operator==(const Heard&, const Heard&) = default;
};

struct Listened {
    std::map<std::string, std::size_t> heard{};
    std::size_t printed = 0;
    std::vector<std::string> releases{};
    std::string why{};
    bool keyless = false;

    friend bool operator==(const Listened&, const Listened&) = default;
};

inline constexpr std::size_t most_printed = 3;

[[nodiscard]] tal::Path fpcalc_path();

[[nodiscard]] tal::Task<bool> fpcalc_present(tal::Port<tal::fs::Files> files = {});

[[nodiscard]] tal::Task<Fingerprint> printed(tal::Path track, tal::Path program);

[[nodiscard]] Fingerprint print_read(std::string_view output);

[[nodiscard]] std::vector<std::size_t> sampled(std::size_t count, std::size_t most);

[[nodiscard]] tal::Task<Listened> listened(std::vector<Track> tracks, Source& source, tal::Path program, std::size_t most = most_printed);

}
