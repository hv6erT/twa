#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "evidence.hpp"
#include "incoming.hpp"

namespace twa {

enum class Factor { picture, bits, origin, sound, whole, range };

inline constexpr std::size_t factors = 6;

inline constexpr std::array<double, factors> factor_weights{0.25, 0.25, 0.20, 0.15, 0.10, 0.05};

struct Quality {
    double score = 0.0;
    std::array<double, factors> parts{};
    std::array<bool, factors> known{};

    friend bool operator==(const Quality&, const Quality&) = default;
};

struct Spread {
    double median = 0.0;
    double scale = 1.0;

    friend bool operator==(const Spread&, const Spread&) = default;
};

struct KeepFeatures {
    double value = 0.0;
    double quality = 0.0;
    double size = 0.0;
    bool copy = false;
    bool bootleg = false;
    bool classic = false;

    friend bool operator==(const KeepFeatures&, const KeepFeatures&) = default;
};

struct KeepWeights {
    double bias = 2.0;
    double value = 1.6;
    double quality = 0.9;
    double size = -0.4;
    double copy = -4.0;
    double bootleg = -3.0;
    double classic = 1.2;

    friend bool operator==(const KeepWeights&, const KeepWeights&) = default;
};

inline constexpr KeepWeights keep_start{};

struct KeepLesson {
    KeepFeatures features{};
    bool kept = false;
    std::string place{};
    std::string name{};

    friend bool operator==(const KeepLesson&, const KeepLesson&) = default;
};

[[nodiscard]] Quality quality_of(const Release& one, std::optional<std::chrono::minutes> reference);

[[nodiscard]] Quality quality_filled(Quality one, const std::array<double, factors>& usual);

[[nodiscard]] double quality_scored(const std::array<double, factors>& parts, const std::array<bool, factors>& known);

[[nodiscard]] std::array<double, factors> factors_usual(const std::vector<Quality>& library);

[[nodiscard]] Release ceiling_of(Form form, std::optional<int> year);

[[nodiscard]] double median_of(std::vector<double> values);

[[nodiscard]] Spread spread_of(const std::vector<double>& values, double least_scale);

[[nodiscard]] double robust_z(double value, const Spread& spread);

[[nodiscard]] double keep_chance(const KeepFeatures& one, const KeepWeights& weights);

[[nodiscard]] KeepWeights keep_learned(const std::vector<KeepLesson>& lessons);

[[nodiscard]] std::array<double, 28> genre_affinity(const std::vector<std::uint32_t>& library, const std::vector<std::uint32_t>& counted);

[[nodiscard]] double genre_lift(std::uint32_t genres, const std::array<double, 28>& affinity);

[[nodiscard]] bool classic_title(std::optional<int> year, int now, double weighted, std::uint32_t votes);

}
