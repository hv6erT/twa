#include "quality.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

// How good a release of a film or of an episode is (`quality_of`), what is usual of a library and
// how far from it a value lies (`spread_of`, `robust_z`), how likely a title is kept
// (`keep_chance`), how a library leans to the genres (`genre_affinity`) and the best a title can
// be had in (`ceiling_of`). All of it pure.
namespace twa {

namespace {

// The width of a picture whose factor is lowest (PAL) and highest (UHD), and the lowest factor.
constexpr double least_wide = 720.0;
constexpr double most_wide = 3840.0;
constexpr double least_picture = 0.25;

// The bits a pixel takes in a frame that make an H.264 picture of 1080p look good, and how that
// falls for larger pictures.
constexpr double good_bits = 0.10;
constexpr double full_pixels = 1920.0 * 1080.0;
constexpr double pixels_power = -0.3;

// The lowest factor of the bits, and of a recording made in a cinema.
constexpr double least_bits = 0.02;
constexpr double bootleg_origin = 0.08;

// The share of the reference length below which a cut tells, and the share of PAL's speed.
constexpr double cut_below = 0.9;
constexpr double pal_share = 23.976 / 25.0;
constexpr double pal_slack = 0.01;

// How much more a picture of the codec takes than H.264 for the same look.
double codec_cost(const std::string& codec) {
    if (codec == "mpeg2" || codec == "mpeg1") return 2.0;

    if (codec == "mpeg4") return 1.4;

    if (codec == "hevc") return 0.6;

    if (codec == "vp9") return 0.65;

    if (codec == "av1") return 0.5;

    return 1.0;
}

// The factor of the origin `one`.
double origin_factor(Origin one) {
    switch (one) {
        case Origin::remux: return 1.0;
        case Origin::bluray: return 0.92;
        case Origin::web_dl: return 0.88;
        case Origin::web_rip: return 0.78;
        case Origin::hdtv: return 0.65;
        case Origin::dvd: return 0.55;
    }

    return 0.5;
}

// The factor of the sound `one`: lossless of many channels best, then lossless of two; lossy of
// many channels by its bits; of two channels or one by its bits, from 128 kb/s to 192 kb/s.
double sound_factor(const Sound& one) {
    const bool many = one.channels >= 6;

    if (one.lossless) return many ? 1.0 : 0.95;

    if (many) return one.bitrate == 0 ? 0.85 : one.bitrate >= 448'000 ? 0.9 : 0.82;

    if (one.bitrate == 0) return 0.65;

    const double share = std::clamp((static_cast<double>(one.bitrate) - 128'000.0) / 64'000.0, 0.0, 1.0);

    return 0.5 + 0.2 * share;
}

}

// The quality of the release `one` against the length `reference` of its title, from 0 to 100: the
// weighted geometric mean of six factors in (0, 1] (`factor_weights`), so that one bad factor drags
// the whole. The picture by its width (720 → 0.25, 3840 → 1, on a logarithm); its bits by the bits a
// pixel takes in a frame, the codec's cost weighed (`codec_cost`), against what a picture of its
// size needs, a curve that saturates; its origin (a recording in a cinema 0.08 above all); its best
// sound (`sound_factor`); its whole by its length against the reference (PAL's speed is whole, a
// tenth short and more costs the share to the fourth power); its range (HDR 1, 10 bits 0.9, else
// 0.85). A factor not known is left out (`known`) and the score made of the others.
Quality quality_of(const Release& one, std::optional<std::chrono::minutes> reference) {
    Quality made;
    const std::size_t picture = static_cast<std::size_t>(Factor::picture);
    const std::size_t bits = static_cast<std::size_t>(Factor::bits);
    const std::size_t origin = static_cast<std::size_t>(Factor::origin);
    const std::size_t sound = static_cast<std::size_t>(Factor::sound);
    const std::size_t whole = static_cast<std::size_t>(Factor::whole);
    const std::size_t range = static_cast<std::size_t>(Factor::range);

    if (one.wide > 0 && one.high > 0) {
        const double wide = std::max(static_cast<double>(one.wide), static_cast<double>(one.high) * 4.0 / 3.0);

        made.parts[picture] = std::clamp(least_picture + (1.0 - least_picture) * std::log(wide / least_wide) / std::log(most_wide / least_wide), least_picture, 1.0);
        made.known[picture] = true;
        made.parts[range] = one.hdr ? 1.0 : one.depth >= 10 ? 0.9 : 0.85;
        made.known[range] = true;

        if (one.picture_bitrate > 0) {
            const double pixels = static_cast<double>(one.wide) * static_cast<double>(one.high);
            const double frames = one.frames > 0.0 ? one.frames : 24000.0 / 1001.0;
            const double per_pixel = static_cast<double>(one.picture_bitrate) / (pixels * frames) / codec_cost(one.codec);
            const double needed = good_bits * std::pow(pixels / full_pixels, pixels_power);

            made.parts[bits] = std::clamp(1.0 - std::exp(-per_pixel / needed), least_bits, 1.0);
            made.known[bits] = true;
        }
    }

    if (one.bootleg) {
        made.parts[origin] = bootleg_origin;
        made.known[origin] = true;
    } else if (one.origin) {
        made.parts[origin] = origin_factor(*one.origin);
        made.known[origin] = true;
    }

    if (one.sound) {
        made.parts[sound] = sound_factor(*one.sound);
        made.known[sound] = true;
    }

    if (one.length && reference && reference->count() > 0) {
        const double share = static_cast<double>(one.length->count()) / static_cast<double>(std::chrono::duration_cast<std::chrono::seconds>(*reference).count());
        const bool pal = std::abs(share - pal_share) <= pal_slack;

        made.parts[whole] = pal || share >= cut_below ? 1.0 : std::pow(std::max(share, 0.0), 4.0);
        made.parts[whole] = std::max(made.parts[whole], 1e-3);
        made.known[whole] = true;
    }

    made.score = quality_scored(made.parts, made.known);

    return made;
}

// 100 times the weighted geometric mean of the factors `parts` that are `known`, their weights made
// whole again; 0 when none is known.
double quality_scored(const std::array<double, factors>& parts, const std::array<bool, factors>& known) {
    double weights = 0.0;
    double logs = 0.0;

    for (std::size_t at = 0; at < factors; ++at) {
        if (!known[at]) continue;

        weights += factor_weights[at];
        logs += factor_weights[at] * std::log(std::max(parts[at], 1e-6));
    }

    return weights == 0.0 ? 0.0 : 100.0 * std::exp(logs / weights);
}

// `one` with each factor it does not know taken as what is `usual` in its library, and scored
// again, so that not knowing a factor neither costs nor gains; what it knows stays known.
Quality quality_filled(Quality one, const std::array<double, factors>& usual) {
    std::array<bool, factors> all{};

    for (std::size_t at = 0; at < factors; ++at) {
        if (!one.known[at]) one.parts[at] = usual[at];

        all[at] = one.known[at] || usual[at] > 0.0;
    }

    one.score = quality_scored(one.parts, all);

    return one;
}

// The median of each factor over the releases of `library` that know it; 0 for a factor none knows.
std::array<double, factors> factors_usual(const std::vector<Quality>& library) {
    std::array<double, factors> made{};

    for (std::size_t at = 0; at < factors; ++at) {
        std::vector<double> values;

        for (const Quality& one : library)
            if (one.known[at]) values.push_back(one.parts[at]);

        made[at] = values.empty() ? 0.0 : median_of(std::move(values));
    }

    return made;
}

// The best release a title can be had in, by its form and its year: a film from 2014 a remux of UHD
// with HDR and lossless sound of eight channels, an older film a remux of 1080p with lossless sound
// of six; a series before 2005 a DVD with lossy stereo, a later one a WEB-DL of 1080p with lossy
// sound of six channels. Its length is left out (it is whole).
Release ceiling_of(Form form, std::optional<int> year) {
    Release made;
    const int when = year.value_or(2000);

    made.frames = 24000.0 / 1001.0;

    if (form == Form::series && when < 2005) {
        made.wide = 720;
        made.high = 576;
        made.depth = 8;
        made.codec = "mpeg2";
        made.picture_bitrate = 6'000'000;
        made.frames = 25.0;
        made.origin = Origin::dvd;
        made.sound = Sound{"ac3", 2, false, 192'000};
    } else if (form == Form::series) {
        made.wide = 1920;
        made.high = 1080;
        made.depth = 8;
        made.codec = "h264";
        made.picture_bitrate = 8'000'000;
        made.origin = Origin::web_dl;
        made.sound = Sound{"eac3", 6, false, 640'000};
    } else if (when >= 2014) {
        made.wide = 3840;
        made.high = 2160;
        made.depth = 10;
        made.hdr = true;
        made.codec = "hevc";
        made.picture_bitrate = 60'000'000;
        made.origin = Origin::remux;
        made.sound = Sound{"truehd", 8, true, 0};
    } else {
        made.wide = 1920;
        made.high = 1080;
        made.depth = 8;
        made.codec = "h264";
        made.picture_bitrate = 30'000'000;
        made.origin = Origin::remux;
        made.sound = Sound{"truehd", 6, true, 0};
    }

    return made;
}

// The median of `values`, the mean of the middle two of an even count; 0 of none.
double median_of(std::vector<double> values) {
    if (values.empty()) return 0.0;

    std::sort(values.begin(), values.end());

    const std::size_t half = values.size() / 2;

    return values.size() % 2 == 1 ? values[half] : (values[half - 1] + values[half]) / 2.0;
}

// The median of `values` and their spread, 1.4826 times the median of their distances from it (as
// a standard deviation of a normal spread would be), but no less than `least_scale`, so that a
// library of one kind does not make every difference endless.
Spread spread_of(const std::vector<double>& values, double least_scale) {
    Spread made;

    made.median = median_of(values);

    std::vector<double> distances;

    for (const double value : values) distances.push_back(std::abs(value - made.median));

    made.scale = std::max(1.4826 * median_of(std::move(distances)), least_scale);

    return made;
}

// How many spreads `value` lies from the median, below it negative.
double robust_z(double value, const Spread& spread) { return (value - spread.median) / spread.scale; }

namespace {

constexpr std::size_t keep_terms = 7;

// The terms of the chance of keeping `one`: one for the bias, then its features in the order of
// `KeepWeights`, a flag one when set.
std::array<double, keep_terms> keep_terms_of(const KeepFeatures& one) {
    return {1.0, one.value, one.quality, one.size, one.copy ? 1.0 : 0.0, one.bootleg ? 1.0 : 0.0, one.classic ? 1.0 : 0.0};
}

// `weights` as the terms go, and back.
std::array<double, keep_terms> keep_terms_of(const KeepWeights& weights) {
    return {weights.bias, weights.value, weights.quality, weights.size, weights.copy, weights.bootleg, weights.classic};
}

KeepWeights keep_weights_of(const std::array<double, keep_terms>& terms) { return KeepWeights{terms[0], terms[1], terms[2], terms[3], terms[4], terms[5], terms[6]}; }

// σ(w·x).
double keep_sigmoid(const std::array<double, keep_terms>& weights, const std::array<double, keep_terms>& terms) {
    double sum = 0.0;

    for (std::size_t at = 0; at < keep_terms; ++at) sum += weights[at] * terms[at];

    return 1.0 / (1.0 + std::exp(-sum));
}

// The x of A·x = b for `a` symmetric and positive definite (Cholesky: A = L·Lᵀ, then two
// substitutions).
std::array<double, keep_terms> keep_solved(std::array<std::array<double, keep_terms>, keep_terms> a, std::array<double, keep_terms> b) {
    for (std::size_t column = 0; column < keep_terms; ++column) {
        double diagonal = a[column][column];

        for (std::size_t k = 0; k < column; ++k) diagonal -= a[column][k] * a[column][k];

        a[column][column] = std::sqrt(diagonal);

        for (std::size_t row = column + 1; row < keep_terms; ++row) {
            double sum = a[row][column];

            for (std::size_t k = 0; k < column; ++k) sum -= a[row][k] * a[column][k];

            a[row][column] = sum / a[column][column];
        }
    }

    for (std::size_t row = 0; row < keep_terms; ++row) {
        for (std::size_t k = 0; k < row; ++k) b[row] -= a[row][k] * b[k];

        b[row] /= a[row][row];
    }

    for (std::size_t row = keep_terms; row-- > 0;) {
        for (std::size_t k = row + 1; k < keep_terms; ++k) b[row] -= a[k][row] * b[k];

        b[row] /= a[row][row];
    }

    return b;
}

// How firmly the learned weights hold to `keep_start` (λ of ½λ‖w − w₀‖²), and when Newton's steps
// end.
constexpr double keep_hold = 1.0;
constexpr double keep_settled = 1e-10;
constexpr int keep_steps = 50;

}

// The chance a title of `one` is kept: σ(w·x) over a bias and its features (z robust over the
// library: of value, quality and gigabytes an hour; copy, bootleg, classic), by `weights`.
double keep_chance(const KeepFeatures& one, const KeepWeights& weights) { return keep_sigmoid(keep_terms_of(weights), keep_terms_of(one)); }

// The weights that the decisions `lessons` teach: the logistic regression of kept on the features,
// held to `keep_start` by a Gaussian prior (the most probable w of Σ log-likelihood − ½λ‖w − w₀‖²,
// λ = 1), by Newton's steps from w₀; `keep_start` without lessons. The order of the lessons does
// not matter.
KeepWeights keep_learned(const std::vector<KeepLesson>& lessons) {
    const std::array<double, keep_terms> start = keep_terms_of(keep_start);
    std::array<double, keep_terms> weights = start;

    if (lessons.empty()) return keep_start;

    for (int step = 0; step < keep_steps; ++step) {
        std::array<double, keep_terms> gradient{};
        std::array<std::array<double, keep_terms>, keep_terms> hessian{};

        for (std::size_t at = 0; at < keep_terms; ++at) {
            gradient[at] = keep_hold * (weights[at] - start[at]);
            hessian[at][at] = keep_hold;
        }

        for (const KeepLesson& one : lessons) {
            const std::array<double, keep_terms> terms = keep_terms_of(one.features);
            const double chance = keep_sigmoid(weights, terms);
            const double apart = chance - (one.kept ? 1.0 : 0.0);
            const double bend = chance * (1.0 - chance);

            for (std::size_t row = 0; row < keep_terms; ++row) {
                gradient[row] += apart * terms[row];

                for (std::size_t column = 0; column < keep_terms; ++column) hessian[row][column] += bend * terms[row] * terms[column];
            }
        }

        const std::array<double, keep_terms> moved = keep_solved(hessian, gradient);
        double largest = 0.0;

        for (std::size_t at = 0; at < keep_terms; ++at) {
            weights[at] -= moved[at];
            largest = std::max(largest, std::abs(moved[at]));
        }

        if (largest < keep_settled) break;
    }

    return keep_weights_of(weights);
}

// How much more the library of the titles of the genres `library` (a mask of `imdb_genres` each)
// holds of each genre than titles much voted for at IMDb do (`counted`: how many such titles, then
// how many of each genre): ln(((n + 1) / (N + G)) / p), smoothed by one of each. Nought for every
// genre without IMDb's counts (an index without genres) or without a library.
std::array<double, 28> genre_affinity(const std::vector<std::uint32_t>& library, const std::vector<std::uint32_t>& counted) {
    std::array<double, 28> made{};

    if (counted.size() != made.size() + 1 || counted[0] == 0 || library.empty()) return made;

    std::array<double, 28> held{};

    for (const std::uint32_t genres : library)
        for (std::size_t genre = 0; genre < made.size(); ++genre)
            if ((genres >> genre) & 1U) held[genre] += 1.0;

    const double all = static_cast<double>(library.size()) + static_cast<double>(made.size());

    for (std::size_t genre = 0; genre < made.size(); ++genre) {
        const double share = (static_cast<double>(counted[genre + 1]) + 1.0) / (static_cast<double>(counted[0]) + static_cast<double>(made.size()));

        made[genre] = std::log((held[genre] + 1.0) / all / share);
    }

    return made;
}

// What the genres `genres` add to a title's value: 0.4 times the greatest affinity among them,
// never below nought; nought without genres.
double genre_lift(std::uint32_t genres, const std::array<double, 28>& affinity) {
    double most = 0.0;

    for (std::size_t genre = 0; genre < affinity.size(); ++genre)
        if ((genres >> genre) & 1U) most = std::max(most, affinity[genre]);

    return 0.4 * most;
}

// Whether a title of `year` is a classic by the year `now`: older than 25 years, its weighted
// rating 7.5 or more of 50 000 votes or more.
bool classic_title(std::optional<int> year, int now, double weighted, std::uint32_t votes) { return year && now - *year > 25 && weighted >= 7.5 && votes >= 50'000; }

}
