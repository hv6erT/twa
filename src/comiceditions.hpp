#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/json.hpp"

#include "comics.hpp"
#include "evidence.hpp"

namespace twa {

struct ComicPeople {
    std::vector<std::string> writers{};
    std::vector<std::string> artists{};
    std::vector<std::string> authors{};
    std::vector<std::string> translators{};

    [[nodiscard]] bool empty() const { return writers.empty() && artists.empty() && authors.empty() && translators.empty(); }

    friend bool operator==(const ComicPeople&, const ComicPeople&) = default;
};

struct ComicVolume {
    ComicForm form = ComicForm::volume;
    std::string number{};
    std::string title{};
    std::optional<int> year{};
    std::string publisher{};
    ComicPeople people{};

    friend bool operator==(const ComicVolume&, const ComicVolume&) = default;
};

struct ComicEdition {
    std::string source{};
    std::string id{};
    std::string title{};
    std::vector<std::string> others{};
    std::optional<int> began{};
    std::string publisher{};
    std::string country{};
    std::string language{};
    bool manga = false;
    ComicPeople people{};
    std::optional<int> whole{};
    std::string address{};
    std::vector<ComicVolume> volumes{};

    friend bool operator==(const ComicEdition&, const ComicEdition&) = default;
};

struct ComicClues {
    std::string series{};
    std::optional<int> began{};
    bool manga = false;
    std::vector<Comic> held{};

    friend bool operator==(const ComicClues&, const ComicClues&) = default;
};

struct ComicsJudged {
    std::size_t best = 0;
    double certainty = 0.0;
    std::vector<double> certainties{};
    std::vector<double> series{};
    std::vector<std::size_t> groups{};
    Verdict verdict = Verdict::none;

    friend bool operator==(const ComicsJudged&, const ComicsJudged&) = default;
};

[[nodiscard]] std::vector<ComicEdition> catalogue_comics(const std::vector<tal::json::Value>& records, std::string_view asked);

[[nodiscard]] std::optional<ComicEdition> manga_edition(const tal::json::Value& media);

[[nodiscard]] std::optional<ComicEdition> vine_edition(const tal::json::Value& volume);

[[nodiscard]] std::optional<ComicVolume> vine_issue(const tal::json::Value& issue);

[[nodiscard]] tal::json::Value comic_edition_saved(const ComicEdition& one);

[[nodiscard]] std::optional<ComicEdition> comic_edition_read(const tal::json::Value& record);

[[nodiscard]] double comic_weight(const ComicClues& clues, const ComicEdition& one);

[[nodiscard]] ComicsJudged comics_judged(const ComicClues& clues, const std::vector<ComicEdition>& all);

[[nodiscard]] std::vector<Comic> comics_by(std::vector<Comic> known, const ComicEdition& one, bool renaming);

[[nodiscard]] std::vector<std::string> numbers_titled(const ComicEdition& one, const Comic& known);

[[nodiscard]] const ComicVolume* volume_of(const ComicEdition& one, const Comic& known);

[[nodiscard]] std::vector<const ComicEdition*> same_series(const std::vector<ComicEdition>& all, const ComicsJudged& judged, std::size_t at);

[[nodiscard]] ComicTold comic_described(const Comic& one, const ComicTold& told, Server server, const std::vector<const ComicEdition*>& known, bool chosen);

[[nodiscard]] std::optional<int> last_volume(const ComicEdition& one);

[[nodiscard]] std::string people_joined(const std::vector<std::string>& all);

}
