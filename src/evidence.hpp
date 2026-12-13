#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/clock.hpp"
#include "tal/port.hpp"

namespace twa {

enum class Form { film, series };

struct Clues {
    std::string title{};
    std::optional<int> year{};
    bool edition = false;
    std::optional<std::chrono::seconds> length{};
    std::string picture{};
    std::vector<std::string> also{};
};

// The number of a work at a source or another site: the kind of the number (the id of a source,
// "imdb", or of a site, "filmweb") and the number as the site writes it.
struct Identity {
    std::string kind{};
    std::string id{};

    friend bool operator==(const Identity&, const Identity&) = default;
};

struct Candidate {
    std::string source{};
    std::string id{};
    Form form = Form::film;
    std::string title{};
    std::string original{};
    std::vector<std::string> others{};
    std::vector<int> years{};
    std::optional<std::chrono::minutes> runtime{};
    std::string thumbnail{};
    std::optional<int> episodes{};
    std::vector<std::string> also_at{};
    std::vector<Identity> numbers{};

    friend bool operator==(const Candidate&, const Candidate&) = default;
};

enum class NameFit { same, shortened, near, far, numbered, none };

enum class YearFit { same, abroad, late, century, swapped, season, other, none };

enum class LengthFit { same, pal, cut, sample, other, none };

struct Weighing {
    NameFit name_fit = NameFit::none;
    YearFit year_fit = YearFit::none;
    LengthFit length_fit = LengthFit::none;
    std::optional<int> year{};
    double by_name = 1.0;
    double by_year = 1.0;
    double by_length = 1.0;

    [[nodiscard]] double score() const { return by_name * by_year * by_length; }

    friend bool operator==(const Weighing&, const Weighing&) = default;
};

enum class Verdict { certain, close, none };

struct Judged {
    std::size_t best = 0;
    double certainty = 0.0;
    std::vector<double> certainties{};
    std::vector<Weighing> weighings{};
    Verdict verdict = Verdict::none;

    friend bool operator==(const Judged&, const Judged&) = default;
};

[[nodiscard]] std::string normalized(std::string_view title);

[[nodiscard]] std::string_view main_part(std::string_view given);

[[nodiscard]] double likeness(std::string_view one, std::string_view other);

[[nodiscard]] std::optional<int> part_of(std::string_view normalized_title);

[[nodiscard]] int this_year(const tal::Port<tal::Clock>& clock);

[[nodiscard]] bool plausible_year(int year, int now);

[[nodiscard]] std::optional<std::pair<int, double>> season_against(int clue, const std::vector<int>& years, int now);

[[nodiscard]] bool edition_marked(std::string_view stem);

[[nodiscard]] Weighing weighed(const Clues& clues, const Candidate& one, int now);

[[nodiscard]] Judged judged(const Clues& clues, const std::vector<Candidate>& candidates, int now);

}
