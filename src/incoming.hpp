#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clock.hpp"
#include "tal/fs.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "albums.hpp"
#include "books.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "origin.hpp"
#include "shelving.hpp"
#include "vetting.hpp"

namespace twa {

struct Sound {
    std::string codec{};
    std::uint16_t channels = 0;
    bool lossless = false;
    std::uint32_t bitrate = 0;

    friend bool operator==(const Sound&, const Sound&) = default;
};

struct Release {
    tal::Path where{};
    std::uint64_t size = 0;
    std::chrono::system_clock::time_point modified{};
    std::uint32_t wide = 0;
    std::uint32_t high = 0;
    std::uint16_t depth = 0;
    bool hdr = false;
    std::string codec{};
    std::uint32_t bitrate = 0;
    std::vector<std::string> sounds{};
    std::vector<std::string> subtitles{};
    std::optional<std::chrono::seconds> length{};
    double frames = 0.0;
    std::uint32_t picture_bitrate = 0;
    bool picture_guessed = false;
    std::optional<Sound> sound{};
    std::uint32_t sounds_bitrate = 0;
    std::optional<Origin> origin{};
    bool bootleg = false;
    std::size_t pages = 0;

    friend bool operator==(const Release&, const Release&) = default;
};

enum class Settling { replace, both, discard, skip };

enum class Merit { resolution, hdr, depth, codec, bitrate, polish_sound, polish_subtitles, sounds, pages };

struct Comparison {
    bool same = false;
    bool version = false;
    int score = 0;
    std::vector<Merit> better{};
    std::vector<Merit> worse{};
    Settling proposed = Settling::both;

    friend bool operator==(const Comparison&, const Comparison&) = default;
};

inline constexpr std::uint64_t sample_bytes = std::uint64_t{1} << 20;

inline constexpr std::chrono::seconds version_gap{180};

[[nodiscard]] std::string language_of(std::string_view said);

[[nodiscard]] std::string subtitle_language(std::string_view name);

[[nodiscard]] int resolution_tier(const Release& one);

[[nodiscard]] std::string resolution_said(const Release& one);

[[nodiscard]] Comparison compared(const Release& coming, const Release& present, bool same, bool moving);

[[nodiscard]] bool bootleg_named(std::string_view name);

[[nodiscard]] bool lossless_stream(const tal::meta::Stream& one);

[[nodiscard]] Release release_from(const tal::fs::Entry& entry, const std::optional<tal::meta::Description>& told);

[[nodiscard]] tal::Task<Release> release_of(tal::Port<tal::fs::Files> files, tal::Path video, std::vector<tal::Path> beside = {});

[[nodiscard]] tal::Task<Release> release_of(tal::Port<tal::fs::Files> files, tal::fs::Entry video, std::vector<tal::Path> beside = {});

[[nodiscard]] tal::Task<bool> same_bytes(tal::Port<tal::fs::Files> files, tal::Path one, tal::Path other);

struct Clash {
    tal::Path present{};
    bool series = false;
    Release coming{};
    Release there{};
    Comparison comparison{};
    Settling settling = Settling::both;
    std::size_t episodes_there = 0;
    std::size_t episodes_coming = 0;
    std::size_t episodes_both = 0;

    friend bool operator==(const Clash&, const Clash&) = default;
};

struct Furnishing {
    tal::Path to{};
    tal::Bytes content{};
    std::string from{};
    tal::Path aside{};
    tal::Path replacing{};

    friend bool operator==(const Furnishing&, const Furnishing&) = default;
};

struct Arrival {
    tal::fs::Entry entry{};
    Recognized known{};
    std::optional<Clash> clash{};
    std::vector<Furnishing> adds{};
    bool reviewed = false;
    bool junk = false;
    std::vector<tal::Path> aside{};
    std::optional<AlbumRelease> retag{};
    std::optional<Book> tagging{};
    bool removed = false;
    std::vector<tal::Path> leaving{};
    std::map<std::string, std::vector<ComicChange>> describing{};
};

[[nodiscard]] tal::Task<void> note_folders_made(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path folder, std::vector<Operation::Trace>& before, std::set<std::string>& noted);

[[nodiscard]] tal::Task<bool> same_as_there(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path one, tal::Path there);

[[nodiscard]] std::string version_label(const Clash& clash, std::string_view stem);

[[nodiscard]] Vetting vetting_of(Vetting rules, Holding holding);

[[nodiscard]] tal::Task<std::optional<Clash>> clash_of(tal::Port<tal::fs::Files> files, tal::Path root, tal::fs::Entry entry, Recognized known, bool moving, int now);

struct Sifted {
    tal::Path from{};
    std::string place{};
    Vetted said{};
    tal::Path to{};
    std::optional<int> wide{};

    friend bool operator==(const Sifted&, const Sifted&) = default;
};

[[nodiscard]] tal::Task<std::vector<Sifted>> sifted_of(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Operation::Kind kind, Arrival one, Vetting rules, std::shared_ptr<SieveMemory> memory,
                                                       int now);

[[nodiscard]] tal::Task<Operation::Shelving> shelving_of(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Operation::Kind kind, std::vector<Arrival> arrivals, Vetting rules,
                                                         std::shared_ptr<SieveMemory> memory, int now, tal::Port<tal::Clock> clock = {}, bool sweep = false);

[[nodiscard]] tal::Task<std::vector<tal::fs::Entry>> laid_of(tal::Port<tal::fs::Files> files, tal::fs::Entry entry);

struct Nested;

[[nodiscard]] tal::Task<std::vector<Sifted>> sifted_in_place(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, Vetting rules, std::shared_ptr<SieveMemory> memory,
                                                             std::vector<tal::fs::Entry> laid, Nested nested);

struct Nested {
    std::vector<std::pair<tal::Path, tal::Path>> subtitles{};
    std::vector<tal::Path> aside{};
    std::vector<tal::Path> emptied{};

    friend bool operator==(const Nested&, const Nested&) = default;
};

[[nodiscard]] std::string nested_language(std::string_view name);

[[nodiscard]] tal::Task<Nested> nested_in_place(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, Vetting rules, std::shared_ptr<SieveMemory> memory,
                                                 std::vector<tal::fs::Entry> laid);

[[nodiscard]] tal::Task<Nested> nested_of(tal::Port<tal::fs::Files> files, tal::Path folder, tal::Path to, std::string stem, std::set<std::string> taken, Vetting rules,
                                          std::shared_ptr<SieveMemory> memory, std::vector<tal::fs::Entry> inside);

[[nodiscard]] std::optional<tal::fs::Entry> largest_of(const tal::Path& folder, const std::vector<tal::fs::Entry>& laid);

[[nodiscard]] std::vector<tal::fs::Entry> lying_in(const tal::Path& folder, const std::vector<tal::fs::Entry>& laid);

}
