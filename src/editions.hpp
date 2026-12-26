#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/json.hpp"

#include "books.hpp"
#include "evidence.hpp"
#include "library.hpp"

namespace twa {

enum class EditionForm { recording, ebook, paper, work };

struct BookEdition {
    std::string source{};
    std::string id{};
    EditionForm form = EditionForm::work;
    std::string author{};
    std::string title{};
    std::string original{};
    std::vector<std::string> readers{};
    std::optional<std::chrono::seconds> length{};
    std::optional<int> year{};
    std::optional<int> first_year{};
    std::string series{};
    std::string volume{};
    std::string publisher{};
    std::string language{};
    std::string isbn{};
    std::vector<std::string> covers{};
    int part = 0;

    friend bool operator==(const BookEdition&, const BookEdition&) = default;
};

struct BookAsked {
    Holding holding = Holding::audiobooks;
    std::string author{};
    std::string title{};

    friend bool operator==(const BookAsked&, const BookAsked&) = default;
};

struct BookClues {
    Holding holding = Holding::audiobooks;
    std::string author{};
    std::string title{};
    std::string narrator{};
    std::optional<std::chrono::seconds> length{};
    std::optional<int> year{};

    friend bool operator==(const BookClues&, const BookClues&) = default;
};

struct BookJudged {
    std::size_t best = 0;
    double certainty = 0.0;
    bool exact = false;
    std::vector<double> certainties{};
    std::vector<double> books{};
    Verdict verdict = Verdict::none;

    friend bool operator==(const BookJudged&, const BookJudged&) = default;
};

[[nodiscard]] std::optional<BookEdition> library_edition(const tal::json::Value& record);

[[nodiscard]] std::optional<BookEdition> open_edition(const tal::json::Value& work);

[[nodiscard]] tal::json::Value edition_saved(const BookEdition& one);

[[nodiscard]] std::optional<BookEdition> edition_read(const tal::json::Value& record);

[[nodiscard]] std::vector<BookEdition> editions_joined(std::vector<BookEdition> all);

[[nodiscard]] bool same_book(const BookEdition& one, const BookEdition& other);

[[nodiscard]] bool read_by(const BookEdition& one, std::string_view narrator);

[[nodiscard]] double edition_weight(const BookClues& clues, const BookEdition& one);

[[nodiscard]] BookJudged editions_judged(const BookClues& clues, const std::vector<BookEdition>& all);

[[nodiscard]] Book book_by(Book known, const BookEdition& one, bool exact);

[[nodiscard]] std::optional<std::chrono::seconds> whole_length(const BookClues& clues, const std::vector<BookEdition>& all, const BookJudged& judged);

[[nodiscard]] std::string cover_address(std::string_view cover);

}
