#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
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

enum class Ground { kind, description, picture, note, link, sample, system, checksum, torrent, archive, foreign_description, playlist, listed, unknown, executable, program };

struct Vetted {
    Lot lot = Lot::kept;
    Ground ground = Ground::kind;

    friend bool operator==(const Vetted&, const Vetted&) = default;
};

struct Vetting {
    std::vector<std::string> kept;
    std::vector<std::string> junk;
    std::vector<std::string> blocked;
    std::vector<std::string> notes{};

    friend bool operator==(const Vetting&, const Vetting&) = default;
};

struct Furnish {
    bool artwork = true;
    bool descriptions = true;
    bool covers = true;
    bool music = true;

    friend bool operator==(const Furnish&, const Furnish&) = default;
};

inline constexpr std::size_t head_bytes = 64;

inline constexpr std::uint64_t picture_glance = std::uint64_t{16} << 10;

struct FileHead {
    tal::Bytes bytes{};
    std::optional<int> wide{};

    friend bool operator==(const FileHead&, const FileHead&) = default;
};

class SieveMemory {
public:
    [[nodiscard]] const FileHead* recalled(const tal::fs::Entry& one) const;

    void keep(const tal::fs::Entry& one, FileHead head);

private:
    struct Held {
        std::uint64_t size = 0;
        std::chrono::system_clock::time_point modified{};
        FileHead head{};
    };

    std::map<std::string, Held> held_;
};

[[nodiscard]] bool artwork_named(std::string_view stem);

[[nodiscard]] Vetted vetted(std::string_view place, const tal::Bytes& head, const Vetting& rules);

[[nodiscard]] bool picture_named(std::string_view name);

[[nodiscard]] tal::Task<FileHead> head_read(tal::Port<tal::fs::Files> files, tal::fs::Entry one, std::shared_ptr<SieveMemory> memory);

[[nodiscard]] tal::Task<Vetted> vetted(tal::Port<tal::fs::Files> files, tal::fs::Entry one, std::string place, Vetting rules, std::shared_ptr<SieveMemory> memory);

[[nodiscard]] std::string ground_said(Ground one);

[[nodiscard]] std::vector<std::string> endings_of(std::string_view text);

[[nodiscard]] std::string endings_said(const std::vector<std::string>& endings);

}
