#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/clock.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "episodes.hpp"
#include "intake.hpp"
#include "sources.hpp"

namespace twa {

class ImdbSource;

inline constexpr std::string_view suggestions_name = "suggestions.json";

enum class Suggested { remove, upgrade, complete, add };

enum class Mark { best, keep, skip };

struct SeasonGaps {
    int season = 0;
    std::size_t expected = 0;
    std::size_t owned = 0;
    std::vector<Telecast> missing{};
    bool suggested = false;
    bool whole = false;

    friend bool operator==(const SeasonGaps&, const SeasonGaps&) = default;
};

struct Rated {
    double rating = 0.0;
    std::uint32_t votes = 0;

    friend bool operator==(const Rated&, const Rated&) = default;
};

struct RatingPrior {
    double mean = 0.0;
    double votes = 500.0;

    friend bool operator==(const RatingPrior&, const RatingPrior&) = default;
};

struct SeriesGaps {
    std::string id{};
    std::vector<SeasonGaps> seasons{};
    std::optional<Rated> rated{};
    RatingPrior prior{};
    double weighted = 0.0;

    [[nodiscard]] double covered() const;

    friend bool operator==(const SeriesGaps&, const SeriesGaps&) = default;
};

struct Suggestion {
    Suggested group = Suggested::complete;
    std::string key{};
    std::string place{};
    std::string name{};
    int season = 0;
    double priority = 0.0;
    std::string print{};
    std::optional<SeriesGaps> series{};

    friend bool operator==(const Suggestion&, const Suggestion&) = default;
};

struct Marked {
    std::string place{};
    Mark mark = Mark::skip;
    std::string print{};
    std::string suggestion{};
    std::string name{};

    friend bool operator==(const Marked&, const Marked&) = default;
};

struct PrintedFile {
    std::string place{};
    std::uint64_t size = 0;
    std::int64_t modified = 0;
};

struct SuggestionsChanged : tal::Event {};

[[nodiscard]] std::string season_code(int season);

[[nodiscard]] std::vector<SeasonGaps> season_gaps(const std::vector<Telecast>& listed, const Aired& owned, bool ended, std::chrono::sys_days today);

[[nodiscard]] RatingPrior rating_prior(std::vector<Rated> library);

[[nodiscard]] double weighted_rating(const std::optional<Rated>& one, const RatingPrior& prior);

[[nodiscard]] std::vector<Suggestion> gaps_suggested(const std::string& place, const std::string& name, const SeriesGaps& series);

[[nodiscard]] Aired episodes_owned(const std::vector<tal::fs::Entry>& files, int now);

[[nodiscard]] std::string item_print(std::vector<PrintedFile> files);

[[nodiscard]] tal::Path suggestions_file(const tal::Path& root);

[[nodiscard]] std::string marks_written(const std::vector<Marked>& marks);

[[nodiscard]] std::vector<Marked> marks_read(std::string_view text);

[[nodiscard]] bool marked_away(const std::vector<Marked>& marks, const Suggestion& one, const std::string& print);

class Suggestions {
public:
    Suggestions(std::shared_ptr<Intake> intake, std::shared_ptr<ImdbSource> imdb, tal::Port<tal::Clock> clock = {});

    ~Suggestions();

    Suggestions(const Suggestions&) = delete;
    Suggestions& operator=(const Suggestions&) = delete;

    [[nodiscard]] const std::vector<Suggestion>& all() const { return shown_; }

    [[nodiscard]] const std::vector<Marked>& marks() const { return marks_; }

    [[nodiscard]] bool counting() const { return !counted_; }

    [[nodiscard]] std::size_t done() const { return done_; }

    [[nodiscard]] std::size_t total() const { return total_; }

    void mark(const Suggestion& one, Mark how);

    void unmark(std::size_t at);

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    struct Series {
        tal::Path where{};
        std::string place{};
        std::string name{};
        std::vector<Identity> known{};
    };

    [[nodiscard]] tal::Task<void> marks_recalled();

    [[nodiscard]] tal::Task<void> counted();

    [[nodiscard]] tal::Task<void> gapped(Series one, RatingPrior prior);

    [[nodiscard]] tal::Task<void> marks_kept();

    void sifted();

    void told();

    std::shared_ptr<Intake> intake_;
    std::shared_ptr<ImdbSource> imdb_;
    tal::Port<tal::Clock> clock_;
    std::vector<Suggestion> found_;
    std::vector<Suggestion> shown_;
    std::vector<Marked> marks_;
    bool started_ = false;
    bool counted_ = false;
    bool recalled_ = false;
    bool writing_ = false;
    bool again_ = false;
    std::size_t done_ = 0;
    std::size_t total_ = 0;
    tal::Bell bell_;
    tal::Hook heard_;
    tal::Scope works_;
};

}
