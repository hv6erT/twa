#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

namespace twa {

enum class Lot { kept, junk, blocked };

enum class Ground { kind, description, picture, note, link, sample, system, checksum, torrent, archive, foreign_description, listed, unknown, executable, program };

struct Vetted {
    Lot lot = Lot::kept;
    Ground ground = Ground::kind;

    friend bool operator==(const Vetted&, const Vetted&) = default;
};

struct Vetting {
    std::vector<std::string> kept;
    std::vector<std::string> junk;
    std::vector<std::string> blocked;

    friend bool operator==(const Vetting&, const Vetting&) = default;
};

struct Furnish {
    bool artwork = true;
    bool descriptions = true;
    bool covers = true;
    bool music = true;

    friend bool operator==(const Furnish&, const Furnish&) = default;
};

struct Reports {
    bool misplaced = true;
    bool missing = true;
    bool narrow = true;
    bool junk = true;
    bool copies = true;
    bool albums = true;

    friend bool operator==(const Reports&, const Reports&) = default;
};

inline constexpr std::size_t head_bytes = 64;

[[nodiscard]] bool artwork_named(std::string_view stem);

[[nodiscard]] Vetted vetted(std::string_view place, const tal::Bytes& head, const Vetting& rules);

[[nodiscard]] tal::Task<Vetted> vetted(tal::Port<tal::fs::Files> files, tal::Path file, std::string place, Vetting rules);

[[nodiscard]] std::string ground_said(Ground one);

[[nodiscard]] std::vector<std::string> endings_of(std::string_view text);

[[nodiscard]] std::string endings_said(const std::vector<std::string>& endings);

}
