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

#include "tal/bytes.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/progress.hpp"
#include "tal/task.hpp"

#include "evidence.hpp"

namespace twa {

inline constexpr std::array<std::string_view, 4> imdb_files{"title.ratings.tsv.gz", "title.episode.tsv.gz", "title.basics.tsv.gz", "title.akas.tsv.gz"};

inline constexpr std::string_view imdb_address = "https://datasets.imdbws.com/";

inline constexpr std::string_view imdb_index_name = "index.bin";

inline constexpr std::string_view imdb_crew_file = "title.crew.tsv.gz";

inline constexpr std::string_view imdb_names_file = "name.basics.tsv.gz";

inline constexpr std::string_view imdb_crew_name = "crew.bin";

inline constexpr std::uint32_t crew_least_votes = 500;

inline constexpr std::array<std::string_view, 28> imdb_genres{"Action",  "Adult",   "Adventure", "Animation", "Biography", "Comedy",     "Crime",   "Documentary", "Drama",    "Family",
                                                               "Fantasy", "Film-Noir", "Game-Show", "History",   "Horror",    "Music",      "Musical", "Mystery",     "News",     "Reality-TV",
                                                               "Romance", "Sci-Fi",  "Short",     "Sport",     "Talk-Show", "Thriller",   "War",     "Western"};

struct ImdbTitle {
    std::string id{};
    Form form = Form::film;
    std::string title{};
    std::string original{};
    std::vector<std::string> others{};
    std::optional<int> start{};
    std::optional<int> end{};
    std::optional<std::chrono::minutes> runtime{};
    std::optional<double> rating{};
    std::uint32_t votes = 0;
    std::uint32_t episodes = 0;
    std::uint32_t genres = 0;

    friend bool operator==(const ImdbTitle&, const ImdbTitle&) = default;
};

struct ImdbEpisode {
    int season = 0;
    int number = 0;
    std::string title{};
    std::optional<std::chrono::minutes> runtime{};

    friend bool operator==(const ImdbEpisode&, const ImdbEpisode&) = default;
};

struct Creator {
    std::uint32_t person = 0;
    bool directed = false;
    bool wrote = false;

    friend bool operator==(const Creator&, const Creator&) = default;
};

[[nodiscard]] tal::Path imdb_folder(const tal::Path& settings_file);

[[nodiscard]] std::optional<std::uint32_t> imdb_number(std::string_view id);

[[nodiscard]] std::string imdb_id(std::uint32_t number);

[[nodiscard]] std::optional<std::uint32_t> person_number(std::string_view id);

[[nodiscard]] std::string person_id(std::uint32_t number);

class ImdbBuilding {
public:
    ImdbBuilding();

    ~ImdbBuilding();

    ImdbBuilding(const ImdbBuilding&) = delete;
    ImdbBuilding& operator=(const ImdbBuilding&) = delete;

    void take_rating(std::string_view line);

    void take_episode(std::string_view line);

    void take_title(std::string_view line);

    void take_other_title(std::string_view line);

    void feed(std::size_t which, std::string_view line);

    [[nodiscard]] std::size_t titles() const;

    [[nodiscard]] tal::Task<void> write(tal::fs::File into, std::string date);

private:
    struct Held;

    std::unique_ptr<Held> held_;
};

class CrewBuilding {
public:
    explicit CrewBuilding(std::vector<std::uint32_t> films);

    ~CrewBuilding();

    CrewBuilding(const CrewBuilding&) = delete;
    CrewBuilding& operator=(const CrewBuilding&) = delete;

    void take_crew(std::string_view line);

    void take_name(std::string_view line);

    void feed(std::size_t which, std::string_view line);

    [[nodiscard]] tal::Task<void> write(tal::fs::File into, std::string date);

private:
    struct Held;

    std::unique_ptr<Held> held_;
};

[[nodiscard]] tal::Task<void> build_imdb_crew(tal::Port<tal::fs::Files> files, tal::Path folder, std::string date, bool names, tal::Progress* progress, const tal::Pause* pause);

[[nodiscard]] tal::Task<std::optional<std::string>> imdb_dated(tal::Port<tal::fs::Files> files, tal::Path folder);

[[nodiscard]] tal::Task<void> build_imdb(tal::Port<tal::fs::Files> files, tal::Path folder, std::string date, tal::Progress* progress, const tal::Pause* pause);

class ImdbIndex {
public:
    [[nodiscard]] static tal::Task<std::shared_ptr<ImdbIndex>> opened(tal::Port<tal::fs::Files> files, tal::Path file);

    ImdbIndex(const ImdbIndex&) = delete;
    ImdbIndex& operator=(const ImdbIndex&) = delete;

    ~ImdbIndex();

    [[nodiscard]] const std::string& date() const;

    [[nodiscard]] std::size_t size() const;

    [[nodiscard]] const std::vector<std::uint32_t>& genres() const;

    [[nodiscard]] tal::Task<std::vector<ImdbTitle>> sought(Form form, std::string title, std::optional<int> year, std::size_t most) const;

    [[nodiscard]] tal::Task<std::optional<ImdbTitle>> found(std::string id);

    [[nodiscard]] tal::Task<std::vector<ImdbEpisode>> episodes(std::string id) const;

    [[nodiscard]] tal::Task<std::vector<std::uint32_t>> films_voted(std::uint32_t least) const;

    struct Held;

    explicit ImdbIndex(std::unique_ptr<Held> held);

private:
    [[nodiscard]] tal::Task<ImdbTitle> title_at(std::uint32_t at) const;

    [[nodiscard]] tal::Task<std::string> text_at(std::uint32_t at) const;

    [[nodiscard]] tal::Task<std::vector<std::uint32_t>> posted(std::uint64_t word) const;

    [[nodiscard]] tal::Task<std::vector<ImdbTitle>> fitting(Form form, std::optional<int> year, std::vector<std::uint32_t> places, std::size_t most) const;

    std::unique_ptr<Held> held_;
};

class ImdbCrew {
public:
    [[nodiscard]] static tal::Task<std::shared_ptr<ImdbCrew>> opened(tal::Port<tal::fs::Files> files, tal::Path file);

    ImdbCrew(const ImdbCrew&) = delete;
    ImdbCrew& operator=(const ImdbCrew&) = delete;

    ~ImdbCrew();

    [[nodiscard]] const std::string& date() const;

    [[nodiscard]] bool named() const;

    [[nodiscard]] std::vector<Creator> creators(std::uint32_t film) const;

    [[nodiscard]] std::vector<std::uint32_t> works(std::uint32_t person) const;

    [[nodiscard]] std::string name(std::uint32_t person) const;

    struct Held;

    explicit ImdbCrew(std::unique_ptr<Held> held);

private:
    std::unique_ptr<Held> held_;
};

}
