#pragma once

#include <cstddef>
#include <cstdint>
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

[[nodiscard]] std::size_t contested(const std::vector<Ranked>& ranked);

enum class Confidence : std::uint8_t { minimal, low, medium, high, full };

[[nodiscard]] Confidence confidence(const Ranked& one);

[[nodiscard]] Identity adopted(const Candidate& one);

[[nodiscard]] bool alike(const Candidate& one, const Candidate& two);

void completed(Card& into, const Card& from);

[[nodiscard]] std::vector<Candidate> merged(std::vector<Candidate> theirs, std::span<const std::string> order);

[[nodiscard]] std::string plained(std::string_view title);

inline constexpr std::string_view handmade_source = "entered";

[[nodiscard]] Candidate handmade(Identity identity);

[[nodiscard]] bool handmade(const Candidate& one);

}
