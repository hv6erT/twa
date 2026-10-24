#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "twa/card.hpp"
#include "twa/codecs.hpp"
#include "twa/convention.hpp"
#include "twa/listings.hpp"
#include "twa/recall.hpp"

namespace twa::shelf {

constexpr int max_trash_days = 3650;

constexpr int max_recheck_days = 3650;

struct Library {
    std::filesystem::path root;
    Layout layout = Layout::jellyfin;
    Realm realm = Realm::film;
    bool described = true;
    std::optional<Tidy> tidy{};
    bool trusted = false;
    std::optional<int> trash_days{};
    std::optional<int> recheck_days{};
};

[[nodiscard]] std::optional<Library> library(const std::filesystem::path& path,
                                          std::span<const Library> shelves);

enum class Media : std::uint8_t { other, video, audio, book, image, subtitle, nfo };

[[nodiscard]] Media media(const std::filesystem::path& file);

[[nodiscard]] std::string_view media_word(Media one);

[[nodiscard]] std::optional<Media> media_named(std::string_view said);

enum class Bonus : std::uint8_t { trailer, sample, behind, deleted, featurette, interview, scene, shorts, clip, other };

struct Cut {
    std::string label;
    std::vector<std::filesystem::path> parts;
};

struct Extra {
    std::filesystem::path path;
    Bonus kind = Bonus::other;
};

struct Item {
    Card card;
    std::filesystem::path path;
    std::filesystem::path content;
    std::optional<std::uintmax_t> size;
    std::chrono::sys_seconds added{};
    std::filesystem::path poster;
    std::filesystem::path fanart;
    std::filesystem::path thumb;
    std::filesystem::path nfo;
    std::vector<Cut> cuts;
    std::vector<Extra> extras;
};

[[nodiscard]] std::filesystem::path placed(const Identity& one, const Library& on);

[[nodiscard]] std::string named(const Identity& one, const Library& on, std::string_view extension);

[[nodiscard]] std::optional<Identity> guessed(const std::filesystem::path& path, const Library& on, Listings* listings = nullptr);

enum class Certainty : std::uint8_t { low, fair, high };

enum class Evidence : std::uint8_t { name, folder, nfo, ids, release, tags };

struct Held {
    std::optional<int> season;
    int number = 0;

    friend bool operator==(const Held&, const Held&) = default;
};

struct Recognition {
    Identity identity;
    Certainty certainty = Certainty::low;
    std::vector<Evidence> evidence;
    std::map<std::string, std::string> ids{};
    std::optional<std::chrono::seconds> runtime{};
    std::vector<Held> held{};
    std::vector<Identity> alternatives{};
};

[[nodiscard]] Recognition described_by(Recognition made, const std::filesystem::path& nfo, const codecs::Xml& codec,
                                       const Recall* kept = nullptr, const std::filesystem::path& root = {});

[[nodiscard]] std::optional<Recognition> recognition(const std::filesystem::path& path, const Library& on,
                                                     const codecs::Readers& readers);

struct Inspection {
    std::optional<Realm> realm;
    std::optional<Layout> layout;
    std::size_t folders = 0;
    std::size_t described = 0;
    std::optional<std::filesystem::path> below{};
};

[[nodiscard]] bool promising(std::span<const talcite::fs::Entry> listed);

[[nodiscard]] Inspection inspected(const std::filesystem::path& root,
                              codecs::Xml codec,
                              std::size_t most = 200);

[[nodiscard]] std::vector<Item> scanned(const std::filesystem::path& folder, const Library& on,
                                        const codecs::Readers& readers);

[[nodiscard]] std::vector<Item> scanned(const std::filesystem::path& folder,
                                        std::span<const talcite::fs::Entry> listed,
                                        const Library& on, const codecs::Readers& readers);

struct Scanned {
    std::vector<Item> items;
    std::map<std::filesystem::path, Noted> notes;
};

[[nodiscard]] Scanned scanned(const std::filesystem::path& folder, std::span<const talcite::fs::Entry> listed,
                              std::span<const talcite::fs::Entry> these, const Library& on, const codecs::Readers& readers,
                              const Recall& kept);

[[nodiscard]] talcite::Promise<std::uintmax_t> weighed(const std::filesystem::path& folder);

struct Episode {
    std::filesystem::path video;
    std::filesystem::path nfo;
    Identity identity;
};

[[nodiscard]] talcite::Promise<std::vector<Episode>> episodes(Item series, Library on, codecs::Readers readers);

}
