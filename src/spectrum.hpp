#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "tal/meta.hpp"

namespace twa {

inline constexpr double lossy_from = 0.85;

inline constexpr std::size_t spectrum_bands = 64;

struct SpectrumJudged {
    std::uint32_t rate = 0;
    std::uint16_t depth = 0;
    std::uint16_t used = 0;
    std::optional<double> cutoff{};
    double slope = 0.0;
    double holes = 0.0;
    bool marked = false;
    double lossy = 0.0;
    bool upsampled = false;
    bool padded = false;
    std::vector<float> bands{};

    friend bool operator==(const SpectrumJudged&, const SpectrumJudged&) = default;
};

[[nodiscard]] SpectrumJudged spectrum_judged(const tal::meta::Spectra& spectra);

[[nodiscard]] double lossy_logit(const SpectrumJudged& one);

[[nodiscard]] double lossy_together(const std::vector<SpectrumJudged>& all);

[[nodiscard]] std::vector<float> bands_together(const std::vector<SpectrumJudged>& all);

}
