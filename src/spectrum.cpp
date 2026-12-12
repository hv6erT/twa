#include "spectrum.hpp"

#include <algorithm>
#include <array>
#include <cmath>

// Whether lossless sound was lossy once (`spectrum_judged`), as its spectrum tells: an encoder cuts
// the band above its lowpass with a wall, steeper than any mastering, at a frequency typical of it,
// and MP3 drops the band over 16 kHz in some frames and not in others (sfb21). Old analogue
// recordings fall off gently and steadily, so they raise no alarm. The same spectrum tells sound
// resampled up (nothing over 22.05 kHz at 96 kHz) and 16 bits written as 24. All of it pure.
namespace twa {

namespace {

// The lowpasses typical of encoders (LAME's of 128 kb/s old and new, 160, 192, V0, 256 and 320; AAC
// and Vorbis keep near them), in hertz, and how near a cutoff must lie to be one of them: the
// cutoff is where the encoder's transition ends, a few hundred hertz past its lowpass.
constexpr std::array<double, 7> encoder_cutoffs{16000.0, 17000.0, 17500.0, 19000.0, 19500.0, 20000.0, 20500.0};
constexpr double near_cutoff = 300.0;

// The slope that counts as one of the evidence, in dB over 500 Hz, and the most it counts.
constexpr double slope_unit = 25.0;
constexpr double slope_most = 2.0;

// The share of half the rate over which a cutoff is the converter's own filter (a CD's wall near
// 22 kHz), which says nothing of an encoder.
constexpr double reached_by_filter = 0.95;

// How far over the floor a bin must stand to hold sound, and a frame's middle to be loud.
constexpr double over_floor = 10.0;
constexpr double loud_over_floor = 30.0;

// The power of `decibels`, and back.
double power_of(double decibels) { return std::pow(10.0, decibels / 10.0); }

double decibels_of(double power) { return 10.0 * std::log10(power + 1e-20); }

// The mean in dB of the power of `bins` from `low` to `high` hertz (`hertz` a bin), -200 of none.
double band_of(const std::vector<double>& bins, double hertz, double low, double high) {
    double sum = 0;
    std::size_t count = 0;

    for (std::size_t at = 0; at < bins.size(); ++at) {
        const double frequency = static_cast<double>(at) * hertz;

        if (frequency < low || frequency > high) continue;

        sum += power_of(bins[at]);
        ++count;
    }

    return count == 0 ? -200.0 : decibels_of(sum / static_cast<double>(count));
}

// The `share` quantile of `values`.
double quantile(std::vector<double> values, double share) {
    if (values.empty()) return -200.0;

    std::sort(values.begin(), values.end());

    return values[static_cast<std::size_t>(share * static_cast<double>(values.size() - 1))];
}

}

// What the spectra of a track say: the mean power of each bin over the frames, smoothed over
// ±250 Hz; the floor, the tenth part of the bins over 1 kHz; the cutoff, the highest frequency
// standing 10 dB over the floor (found smoothed, then the last bin over it within those 250 Hz),
// none when the bins over 1 kHz lie within 10 dB of each other (the
// band whole); the slope, how much the power falls from the half kilohertz under the cutoff to the
// one over it, none for a cutoff within the last twentieth below half the rate (the converter's
// filter); the holes, the share of the loud frames (2–8 kHz 30 dB over the floor) in which the
// band of 16–20 kHz falls to the floor, at a rate that has it. Lossy by
// σ(1.8·slope/25 + 1.2·holes + 0.8·[a cutoff of an encoder] − 2.4), the slope's part no more than
// 2, so that a wall alone, without holes or a cutoff typical of an encoder, is not enough. Upsampled: over 48 kHz with nothing over 23 kHz; padded: 24 bits of which 16 at most are used.
// And the mean power in `spectrum_bands` bands from 0 to half the rate, for drawing.
SpectrumJudged spectrum_judged(const tal::meta::Spectra& spectra) {
    SpectrumJudged made;

    made.rate = spectra.rate;
    made.depth = spectra.depth;
    made.used = spectra.used;
    made.padded = spectra.depth >= 24 && spectra.used > 0 && spectra.used <= 16;

    if (spectra.frames.empty() || spectra.size == 0 || spectra.rate == 0) return made;

    const std::size_t count = spectra.frames.front().size();
    const double hertz = static_cast<double>(spectra.rate) / static_cast<double>(spectra.size);
    const double nyquist = static_cast<double>(spectra.rate) / 2.0;
    std::vector<double> mean(count, 0.0);

    for (const std::vector<float>& frame : spectra.frames)
        for (std::size_t at = 0; at < count && at < frame.size(); ++at) mean[at] += power_of(frame[at]);

    for (double& one : mean) one = decibels_of(one / static_cast<double>(spectra.frames.size()));

    const auto reach = static_cast<std::size_t>(250.0 / hertz);
    std::vector<double> smooth(count);
    std::vector<double> above;

    for (std::size_t at = 0; at < count; ++at) {
        double sum = 0;
        std::size_t many = 0;

        for (std::size_t near = at > reach ? at - reach : 0; near <= at + reach && near < count; ++near) {
            sum += power_of(mean[near]);
            ++many;
        }

        smooth[at] = decibels_of(sum / static_cast<double>(many));

        if (static_cast<double>(at) * hertz > 1000.0) above.push_back(smooth[at]);
    }

    const double floor = quantile(above, 0.1);
    const bool whole = quantile(above, 0.95) - floor < over_floor;

    if (!whole)
        for (std::size_t at = count; at-- > 0;)
            if (smooth[at] >= floor + over_floor) {
                std::size_t sharp = std::min(at + reach, count - 1);

                while (sharp > (at > reach ? at - reach : 0) && mean[sharp] < floor + over_floor) --sharp;

                made.cutoff = static_cast<double>(sharp) * hertz;

                break;
            }

    if (made.cutoff && *made.cutoff < reached_by_filter * nyquist)
        made.slope = std::max(0.0, band_of(mean, hertz, *made.cutoff - 750.0, *made.cutoff - 250.0) - band_of(mean, hertz, *made.cutoff + 250.0, *made.cutoff + 750.0));

    if (nyquist > 16500.0) {
        std::size_t loud = 0;
        std::size_t holes = 0;

        for (const std::vector<float>& frame : spectra.frames) {
            const std::vector<double> bins(frame.begin(), frame.end());

            if (band_of(bins, hertz, 2000.0, 8000.0) < floor + loud_over_floor) continue;

            ++loud;

            if (band_of(bins, hertz, 16000.0, std::min(20000.0, nyquist - 500.0)) < floor + over_floor) ++holes;
        }

        made.holes = loud == 0 ? 0.0 : static_cast<double>(holes) / static_cast<double>(loud);
    }

    made.marked = made.cutoff && std::any_of(encoder_cutoffs.begin(), encoder_cutoffs.end(), [&made](double one) { return std::abs(*made.cutoff - one) <= near_cutoff; });
    made.lossy = 1.0 / (1.0 + std::exp(-lossy_logit(made)));
    made.upsampled = spectra.rate > 48000 && band_of(mean, hertz, 23000.0, nyquist) < floor + over_floor;

    for (std::size_t band = 0; band < spectrum_bands; ++band)
        made.bands.push_back(static_cast<float>(band_of(mean, hertz, nyquist * static_cast<double>(band) / spectrum_bands, nyquist * static_cast<double>(band + 1) / spectrum_bands)));

    return made;
}

// The logit of the chance that `one` was lossy once.
double lossy_logit(const SpectrumJudged& one) { return 1.8 * std::min(one.slope / slope_unit, slope_most) + 1.2 * one.holes + 0.8 * (one.marked ? 1.0 : 0.0) - 2.4; }

// The chance an album of the tracks `all` was lossy once: σ of the mean of their logits; 0 of none.
double lossy_together(const std::vector<SpectrumJudged>& all) {
    if (all.empty()) return 0.0;

    double sum = 0;

    for (const SpectrumJudged& one : all) sum += lossy_logit(one);

    return 1.0 / (1.0 + std::exp(-sum / static_cast<double>(all.size())));
}

// The mean power of the bands of `all` (those that have them), band by band, in dB.
std::vector<float> bands_together(const std::vector<SpectrumJudged>& all) {
    std::vector<double> sum(spectrum_bands, 0.0);
    std::size_t many = 0;

    for (const SpectrumJudged& one : all) {
        if (one.bands.size() != spectrum_bands) continue;

        for (std::size_t band = 0; band < spectrum_bands; ++band) sum[band] += power_of(one.bands[band]);

        ++many;
    }

    std::vector<float> made;

    if (many == 0) return made;

    for (const double one : sum) made.push_back(static_cast<float>(decibels_of(one / static_cast<double>(many))));

    return made;
}

}
