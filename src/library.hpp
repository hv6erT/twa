#pragma once

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "memories.hpp"

namespace twa {

enum class Holding { films, music, memories, audiobooks, ebooks, comics };

enum class Server { jellyfin, plex, kodi, audiobookshelf, kavita, komga };

[[nodiscard]] constexpr bool of_books(Holding one) { return one == Holding::audiobooks || one == Holding::ebooks; }

[[nodiscard]] std::vector<Server> servers_of(Holding one);

struct Reports {
    bool misplaced = true;
    bool missing = true;
    bool narrow = true;
    bool junk = true;
    bool albums = true;
    bool lossless = true;
    bool broken = true;

    friend bool operator==(const Reports&, const Reports&) = default;
};

enum class Titling { original_latin, own, original };

struct Library {
    Holding holding = Holding::films;
    Server server = Server::jellyfin;
    bool nfo = true;
    bool certain = false;
    int trash_days = 30;
    bool retag = false;
    bool convert = false;
    int choosing = 0;
    MemoryLayout layout = MemoryLayout::days;
    bool dated_names = true;
    bool write_dates = true;
    Titling titling = Titling::original_latin;
    Reports reports{};
    std::vector<std::string> folded{};

    friend bool operator==(const Library&, const Library&) = default;
};

enum class Found { none, library, old, broken };

struct Shelf {
    Found found = Found::none;
    Library library;
    std::string trouble;

    friend bool operator==(const Shelf&, const Shelf&) = default;
};

inline constexpr std::array<int, 4> choosing_thresholds{0, 70, 80, 90};

inline constexpr std::string_view den = ".twa";

inline constexpr std::string_view described_in = "library.json";

inline constexpr std::string_view aside = ".twa-stara";

[[nodiscard]] std::string_view holding_word(Holding one);

[[nodiscard]] std::string_view server_word(Server one);

[[nodiscard]] std::string_view titling_word(Titling one);

[[nodiscard]] std::string_view layout_word(MemoryLayout one);

[[nodiscard]] std::string written(const Library& one);

[[nodiscard]] Shelf read_shelf(std::string_view text);

[[nodiscard]] tal::Task<Shelf> shelf_at(tal::Port<tal::fs::Files> files, tal::Path root);

[[nodiscard]] tal::Task<std::optional<std::pair<tal::Path, Shelf>>> shelf_of(tal::Port<tal::fs::Files> files, tal::Path folder);

class ShelfFinder {
public:
    explicit ShelfFinder(tal::Port<tal::fs::Files> files) : files_(std::move(files)) {}

    [[nodiscard]] tal::Task<std::optional<std::pair<tal::Path, Shelf>>> of(tal::Path folder);

private:
    tal::Port<tal::fs::Files> files_;
    std::map<std::string, std::optional<std::pair<tal::Path, Shelf>>> found_;
};

[[nodiscard]] tal::Task<void> found_library(tal::Port<tal::fs::Files> files, tal::Path root, Library library);

[[nodiscard]] tal::Task<void> rewrite_library(tal::Port<tal::fs::Files> files, tal::Path root, Library library);

[[nodiscard]] tal::Task<tal::Path> set_aside(tal::Port<tal::fs::Files> files, tal::Path root);

[[nodiscard]] bool named_as_den(const tal::fs::Entry& entry);

[[nodiscard]] std::optional<std::size_t> den_of(const std::vector<tal::fs::Entry>& entries);

[[nodiscard]] bool removal_confirmed(std::string_view typed, std::string_view name);

[[nodiscard]] std::string under(const tal::Path& root, const tal::Path& file);

[[nodiscard]] tal::Path joined_under(const tal::Path& root, std::string_view relative);

[[nodiscard]] std::string kept_place(const tal::Path& place, const tal::Path& root);

[[nodiscard]] tal::Path place_kept(const std::string& text, const tal::Path& root);

[[nodiscard]] tal::Path rebased(const tal::Path& place, const tal::Path& from, const tal::Path& to);

[[nodiscard]] bool video(std::string_view name);

[[nodiscard]] bool sound(std::string_view name);

struct Census {
    std::size_t folders = 0;
    std::size_t videos = 0;
    std::size_t sounds = 0;
    std::size_t nfos = 0;
    std::vector<tal::Path> samples;
    std::size_t photos = 0;
    std::size_t dated = 0;
    std::vector<tal::Path> pictures{};
    std::vector<tal::Path> songs{};
    std::size_t chaptered = 0;
    std::size_t readable = 0;
    std::size_t printed = 0;
    std::vector<tal::Path> volumes{};
    std::size_t comics = 0;
    std::vector<tal::Path> strips{};

    friend bool operator==(const Census&, const Census&) = default;
};

[[nodiscard]] Holding guessed(const Census& census);

struct Named {
    std::string title;
    std::optional<int> year;
    std::optional<int> last_year;
    std::optional<int> season;
    std::optional<int> episode;
    std::string episode_title;
    std::optional<int> part;
    std::string tail{};
    bool dated = false;
    bool episodic = false;
    std::optional<int> last_episode{};
    std::vector<std::string> also{};
    std::string edition{};

    [[nodiscard]] bool serial() const { return season.has_value() || episode.has_value() || episodic; }

    [[nodiscard]] bool numbered() const { return season.has_value() && episode.has_value(); }

    friend bool operator==(const Named&, const Named&) = default;
};

[[nodiscard]] Named named(const tal::Path& file, int now);

[[nodiscard]] std::string edition_of(std::string_view text);

[[nodiscard]] std::string file_safe(std::string_view text);

[[nodiscard]] std::string placed(const Named& name, Server server, std::string_view extension);

[[nodiscard]] std::string marks_kept(std::string target, std::string_view now);

}
