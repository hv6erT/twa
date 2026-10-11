#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "twa/card.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

namespace twa::shelf {

struct Ranked {
    Candidate candidate;
    double score = 0;
    double coverage = 1;

    friend bool operator==(const Ranked&, const Ranked&) = default;
};

[[nodiscard]] std::vector<Ranked> ranked(const Recognition& ours, std::vector<Candidate> theirs);

[[nodiscard]] bool assured(const Ranked& best);

[[nodiscard]] bool decisive(const std::vector<Ranked>& ranked);

[[nodiscard]] Identity adopted(const Candidate& one);

[[nodiscard]] bool alike(const Candidate& one, const Candidate& two);

void completed(Card& into, const Card& from);

[[nodiscard]] std::vector<Candidate> merged(std::vector<Candidate> theirs, std::span<const std::string> order);

[[nodiscard]] std::string plained(std::string_view title);

}
