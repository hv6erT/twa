#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/meta.hpp"
#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/convention.hpp"
#include "twa/shelf.hpp"

namespace twa::shelf {

struct Look {
    std::filesystem::path name;
    std::uintmax_t size = 0;
    std::chrono::sys_seconds changed{};
    std::optional<talcite::meta::Description> told;
    std::vector<std::string> beside;
    bool folder = false;
};

enum class Medium : std::uint8_t { video, audio, other };

enum class Side : std::uint8_t { neither, incoming, present };

enum class Ground : std::uint8_t {
    resolution,
    light,
    depth,
    pace,
    lossless,
    sampling,
    channels,
    voices,
    subtitles,
    cover,
    newer,
    larger
};

struct Weighing {
    enum class Way : std::uint8_t { identical, better, equal, apart, facts };

    Way way = Way::facts;
    Side side = Side::neither;
    std::vector<Ground> grounds;
    std::vector<Ground> against;
    std::chrono::seconds gap{};
    bool retagged = false;
};

[[nodiscard]] Medium medium_of(const Look& one);

[[nodiscard]] std::optional<std::chrono::milliseconds> lasting(const Look& one);

[[nodiscard]] std::optional<std::uint64_t> pace_of(const Look& one);

[[nodiscard]] const talcite::meta::Stream* picture_of(const Look& one);

[[nodiscard]] std::vector<const talcite::meta::Stream*> voices_of(const Look& one);

[[nodiscard]] std::vector<std::string> subtitles_of(const Look& one);

[[nodiscard]] bool lossless(std::string_view codec);

[[nodiscard]] std::string tongue(std::string_view said);

[[nodiscard]] std::vector<std::string> beside_of(const std::filesystem::path& file, std::span<const std::filesystem::path> around);

[[nodiscard]] std::string title_of(const Look& one);

[[nodiscard]] std::string artist_of(const Look& one);

[[nodiscard]] bool same_bytes(const std::filesystem::path& one, const std::filesystem::path& two);

[[nodiscard]] talcite::Promise<Look> looked(talcite::fs::Entry one, std::vector<std::filesystem::path> around, codecs::Meta meta);

[[nodiscard]] talcite::Promise<Look> looked(std::filesystem::path file, codecs::Meta meta);

[[nodiscard]] Look looked_here(const std::filesystem::path& file, const codecs::Meta& meta);

[[nodiscard]] std::optional<std::string> rung(const talcite::meta::Stream& picture);

[[nodiscard]] Side ahead(Ground ground, const Look& incoming, const Look& present);

[[nodiscard]] Weighing judged(const Look& incoming, const Look& present, std::optional<bool> same);

[[nodiscard]] std::string numbered_aside(std::string_view name, std::span<const std::string> taken);

[[nodiscard]] std::optional<std::string> edition_of(const std::filesystem::path& name);

[[nodiscard]] std::string version_label(const Look& incoming);

enum class Flaw : std::uint8_t { empty, unportable, taken, ending, extra, part, unprefixed, forgetful };

struct Naming {
    bool library = false;
    bool film = false;
    Layout layout = Layout::neutral;
    std::string folder;
    std::string original;
    bool present = false;
};

[[nodiscard]] std::vector<Flaw> flaws(std::string_view name, const Naming& how, std::span<const std::string> taken);

[[nodiscard]] bool blocking(Flaw one);

}
