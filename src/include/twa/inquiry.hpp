#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/match.hpp"
#include "twa/plan.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

namespace twa::shelf {

struct Question {
    std::filesystem::path from;
    Recognition known;
    std::vector<Candidate> had{};
    std::vector<std::string> skipped{};
    bool sequenced = false;
    std::optional<std::vector<Collection>> collections{};
};

struct Answer {
    std::filesystem::path from;
    Recognition known;
    std::vector<Candidate> found{};
    std::vector<Ranked> candidates{};
    std::vector<std::string> answered{};
    std::vector<Hitch> hitches{};
    std::vector<std::string> closed{};
    std::optional<std::vector<Collection>> collections{};
    bool fresh = false;
    bool complete = true;

    friend bool operator==(const Answer&, const Answer&) = default;
};

struct Remembrance;

struct Prepared {
    std::vector<Question> questions;
    std::vector<Answer> answers;
    std::shared_ptr<const Remembrance> memory;
};

[[nodiscard]] std::vector<std::size_t> askable(const Plan& plan);

[[nodiscard]] Question question_of(const Placement& one);

[[nodiscard]] talcite::Promise<Prepared> prepared(Plan plan, std::vector<std::size_t> these, Search search, codecs::Json codec,
                                                 std::shared_ptr<const Remembrance> known);

[[nodiscard]] talcite::Promise<Answer> inquired(Search search, Question question, std::vector<std::string> closed);

[[nodiscard]] talcite::Promise<Plan> answered(Plan plan, std::vector<Answer> answers, Search search, codecs::Json codec);

[[nodiscard]] talcite::Promise<void> remembered(Plan plan, std::shared_ptr<const Remembrance> memory, std::vector<Answer> answers);

}
