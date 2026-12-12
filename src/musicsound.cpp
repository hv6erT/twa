#include "musicsound.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <tuple>
#include <utility>

#include "tal/text.hpp"

#include "quality.hpp"

// How good the sound of music is (`track_q`, `album_sounded`) and which tracks are the same
// recording on two albums (`recordings_doubled`). A lossy track's bitrate is weighed by how well
// its codec spends it, as MP3 would need (the MP3 equivalent), then saturated: q = 1 − e^(−(b −
// 48)/85), MP3 128 → 0.61, V0 → 0.90, 320 → 0.96; lossless is 1. A lowpass the encoder wrote
// bounds it: the band of the file reaches no higher. All of it pure.
namespace twa {

namespace {

// The bitrates (kb/s, as MP3) whose lowpass LAME sets by default, by that lowpass (kHz): between
// them it goes straight, above the last it is the last.
constexpr std::array<std::pair<double, double>, 6> lowpass_steps{{{11.0, 64.0}, {16.0, 128.0}, {17.0, 160.0}, {18.5, 192.0}, {19.5, 256.0}, {20.0, 320.0}}};

// The least q, so that a track of no worth is still weighed.
constexpr double least_q = 0.05;

// The seconds two tracks of one recording may differ in length and still be one (a remaster of
// another length is another).
constexpr std::int64_t same_length_ms = 3000;

// How many bits a kilobit of `one`'s codec is worth as MP3: Vorbis 1.25, AAC-LC 1.3, HE-AAC 1.8,
// Opus 1.9, Musepack 1.25; MP3 and what is not known 1.
double codec_worth(const Track& one) {
    const std::string codec = tal::text::lowered(one.codec);

    if (codec == "vorbis" || codec == "musepack") return 1.25;

    if (codec == "opus") return 1.9;

    if (codec == "aac") return one.profile.starts_with("HE-AAC") ? 1.8 : 1.3;

    return 1.0;
}

// The copy that stays of one recording comes first: the higher q (by fiftieths, so that the same
// sound measured a little apart is the same), then not on a compilation, then the older album,
// then the first album and track.
struct RecordingCopy {
    std::size_t album = 0;
    std::size_t track = 0;
    double q = 0.0;
    bool gathered = false;
    int year = 9999;

    [[nodiscard]] bool before(const RecordingCopy& other) const {
        return std::tuple{-std::lround(q * 50.0), gathered, year, album, track} < std::tuple{-std::lround(other.q * 50.0), other.gathered, other.year, other.album, other.track};
    }
};

}

// Whether `one` holds its sound without loss: by its stream, else by its codec (FLAC, ALAC, APE,
// WavPack, PCM, TTA).
bool lossless_codec(const Track& one) {
    if (one.lossless) return true;

    const std::string codec = tal::text::lowered(one.codec);

    for (const std::string_view lossless : {"flac", "alac", "ape", "wavpack", "pcm", "tta"})
        if (codec == lossless) return true;

    return false;
}

// The q of MP3 at `kilobits` kb/s: 1 − e^(−(b − 48)/85), no less than 0.05 and no more than 1.
double bitrate_q(double kilobits) { return std::clamp(1.0 - std::exp(-(kilobits - 48.0) / 85.0), least_q, 1.0); }

// The bitrate (kb/s, as MP3) a lowpass of `hertz` stands for: by LAME's own steps
// (`lowpass_steps`), straight between them, under the first in proportion to it.
double lowpass_kilobits(std::uint32_t hertz) {
    const double kilohertz = static_cast<double>(hertz) / 1000.0;

    if (kilohertz <= lowpass_steps.front().first) return lowpass_steps.front().second * kilohertz / lowpass_steps.front().first;

    for (std::size_t at = 1; at < lowpass_steps.size(); ++at) {
        const auto [low, low_bits] = lowpass_steps[at - 1];
        const auto [high, high_bits] = lowpass_steps[at];

        if (kilohertz <= high) return low_bits + (high_bits - low_bits) * (kilohertz - low) / (high - low);
    }

    return lowpass_steps.back().second;
}

// The q of the track `one`: 1 when lossless, but that of its cutoff (`lowpass_kilobits`) when its
// spectrum tells it was lossy once; of lossy sound the q of its bitrate as MP3 (`bitrate_q`), no
// more than that of its lowpass; none without a bitrate.
std::optional<double> track_q(const Track& one) {
    if (lossless_codec(one)) return one.cutoff ? bitrate_q(lowpass_kilobits(*one.cutoff)) : 1.0;

    if (!one.bitrate || *one.bitrate == 0) return std::nullopt;

    double q = bitrate_q(static_cast<double>(*one.bitrate) / 1000.0 * codec_worth(one));

    if (one.lowpass) q = std::min(q, bitrate_q(lowpass_kilobits(*one.lowpass)));

    return q;
}

// Where the sound of `one` comes from, as far as its file tells: its codec (with its profile), its
// rate and its encoder.
std::string sound_source(const Track& one) {
    return tal::text::lowered(one.codec) + (one.profile.empty() ? std::string{} : " " + one.profile) + "/" + (one.rate ? std::to_string(*one.rate) : std::string{}) + "/" + one.encoder;
}

// The sound of an album of `tracks`: the q of each (`track_q`), the album's the median of those
// known, their spread the median of their distances from it; its sources (`sound_source`), each
// track's; mixed when it has more than one source or a spread over `mixed_spread`, its weakest the
// tracks of the lowest q (within a hundredth).
AlbumSound album_sounded(const std::vector<Track>& tracks) {
    AlbumSound made;
    std::vector<double> known;

    for (const Track& one : tracks) {
        const std::optional<double> q = track_q(one);
        const std::string source = sound_source(one);
        const auto found = std::find(made.sources.begin(), made.sources.end(), source);

        made.tracks.push_back(q);
        made.source_of.push_back(static_cast<std::size_t>(found - made.sources.begin()));

        if (found == made.sources.end()) made.sources.push_back(source);

        if (q) known.push_back(*q);
    }

    if (known.empty()) return made;

    made.q = median_of(known);

    std::vector<double> distances;

    for (const double q : known) distances.push_back(std::abs(q - *made.q));

    made.spread = median_of(std::move(distances));
    made.mixed = made.sources.size() > 1 || made.spread > mixed_spread;

    if (made.mixed) {
        const double lowest = *std::min_element(known.begin(), known.end());

        for (std::size_t at = 0; at < made.tracks.size(); ++at)
            if (made.tracks[at] && *made.tracks[at] <= lowest + 0.01) made.weakest.push_back(at);
    }

    return made;
}

// Whether `tracks` are a compilation: credited to Various Artists, or by more than one artist.
bool compilation(const std::vector<Track>& tracks) {
    std::vector<std::string> artists;

    for (const Track& one : tracks) {
        if (one.album_artist == various_artists) return true;

        const std::string artist = tal::text::folded(one.artist);

        if (!artist.empty() && std::find(artists.begin(), artists.end(), artist) == artists.end()) artists.push_back(artist);
    }

    return artists.size() > 1;
}

// The tracks of `albums` (their sounds `sounds`) that are a recording another album holds: of each
// recording (by its MusicBrainz id) the copy that stays is the first (`RecordingCopy::before`); every other
// copy whose length is within three seconds of it is doubled by it. By album, each double with the
// album and the track of the copy that stays.
std::vector<std::vector<RecordingDouble>> recordings_doubled(const std::vector<std::vector<Track>>& albums, const std::vector<AlbumSound>& sounds) {
    std::vector<std::vector<RecordingDouble>> made(albums.size());
    std::map<std::string, std::vector<RecordingCopy>> recordings;

    for (std::size_t album = 0; album < albums.size(); ++album) {
        const bool gathered = compilation(albums[album]);

        for (std::size_t track = 0; track < albums[album].size(); ++track) {
            const Track& one = albums[album][track];

            if (one.recording_id.empty() || !one.length) continue;

            double q = 0.0;

            if (album < sounds.size() && track < sounds[album].tracks.size() && sounds[album].tracks[track]) q = *sounds[album].tracks[track];

            recordings[one.recording_id].push_back(RecordingCopy{album, track, q, gathered, one.year.value_or(9999)});
        }
    }

    for (auto& [recording, copies] : recordings) {
        if (copies.size() < 2) continue;

        std::sort(copies.begin(), copies.end(), [](const RecordingCopy& a, const RecordingCopy& b) { return a.before(b); });

        const RecordingCopy& stays = copies.front();
        const std::int64_t length = albums[stays.album][stays.track].length->count();

        for (std::size_t at = 1; at < copies.size(); ++at) {
            const RecordingCopy& other = copies[at];

            if (other.album == stays.album || std::abs(albums[other.album][other.track].length->count() - length) > same_length_ms) continue;

            made[other.album].push_back(RecordingDouble{other.track, stays.album, stays.track});
        }
    }

    for (std::vector<RecordingDouble>& doubles : made) std::sort(doubles.begin(), doubles.end(), [](const RecordingDouble& a, const RecordingDouble& b) { return a.track < b.track; });

    return made;
}

}
