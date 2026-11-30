#include "mediasaid.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include "tal/text.hpp"

#include "said.hpp"

// The words in which the cards of properties tell what media are: lengths, channels, bitrates,
// frame rates, aspects, HDR and colours by the names of their standards, the tags of a sound.
namespace twa {

namespace {

// A codec of the meta streams: its short name, as tal::meta gives it; how people name it in a word
// or two; how MediaInfo names it in full; whether it is a picture of text (subtitles drawn).
struct Codec {
    std::string_view id;
    std::string_view short_name;
    std::string_view full_name;
    bool drawn = false;
};

// The codecs twa names.
constexpr Codec codecs[] = {
    {"hevc", "HEVC", "HEVC (H.265)"}, {"h264", "AVC", "AVC (H.264)"}, {"av1", "AV1", "AV1"}, {"vp9", "VP9", "VP9"},
    {"vp8", "VP8", "VP8"}, {"mpeg1", "MPEG-1", "MPEG-1 Video"}, {"mpeg2", "MPEG-2", "MPEG-2 Video"},
    {"mpeg4", "MPEG-4", "MPEG-4 Visual"}, {"vc1", "VC-1", "VC-1"}, {"ffv1", "FFV1", "FFV1"}, {"theora", "Theora", "Theora"},
    {"mjpeg", "MJPEG", "Motion JPEG"}, {"prores", "ProRes", "Apple ProRes"},
    {"truehd", "TrueHD", "Dolby TrueHD"}, {"ac3", "AC-3", "Dolby Digital (AC-3)"}, {"eac3", "E-AC-3", "Dolby Digital Plus (E-AC-3)"},
    {"dts", "DTS", "DTS"}, {"aac", "AAC", "AAC"}, {"flac", "FLAC", "FLAC"}, {"alac", "ALAC", "Apple Lossless (ALAC)"},
    {"opus", "Opus", "Opus"}, {"vorbis", "Vorbis", "Vorbis"}, {"mp3", "MP3", "MPEG Audio Layer 3 (MP3)"},
    {"mp2", "MP2", "MPEG Audio Layer 2 (MP2)"}, {"mp1", "MP1", "MPEG Audio Layer 1 (MP1)"}, {"pcm", "PCM", "PCM"},
    {"wavpack", "WavPack", "WavPack"},
    {"srt", "SRT", "SubRip (UTF-8)"}, {"ass", "ASS", "Advanced SubStation Alpha (ASS)"}, {"ssa", "SSA", "SubStation Alpha (SSA)"},
    {"webvtt", "WebVTT", "WebVTT"}, {"mov_text", "Timed Text", "Timed Text (tx3g)"}, {"ttml", "TTML", "TTML"},
    {"cea608", "CEA-608", "CEA-608"}, {"pgs", "PGS", "PGS", true}, {"vobsub", "VobSub", "VobSub", true}, {"dvb", "DVB", "DVB", true}};

// The codec named `codec`, or none when twa does not know it.
const Codec* codec_of(std::string_view codec) {
    for (const Codec& one : codecs)
        if (one.id == codec) return &one;

    return nullptr;
}

}

// The name of the primaries of a mastering display, by the chromaticities of BT.2020, Display P3
// and BT.709 (red, green, blue, to a thousandth); none for others.
std::optional<std::string> display_named(const tal::meta::Mastering& display) {
    using Primaries = std::array<double, 6>;
    constexpr std::array<std::pair<std::string_view, Primaries>, 3> known{{{"BT.2020", {0.708, 0.292, 0.170, 0.797, 0.131, 0.046}},
                                                                          {"Display P3", {0.680, 0.320, 0.265, 0.690, 0.150, 0.060}},
                                                                          {"BT.709", {0.640, 0.330, 0.300, 0.600, 0.150, 0.060}}}};

    for (const auto& [name, values] : known) {
        bool same = true;

        for (std::size_t at = 0; at < 3; ++at)
            same = same && std::abs(display.primaries[at].x - values[2 * at]) < 0.001 && std::abs(display.primaries[at].y - values[2 * at + 1]) < 0.001;

        if (same) return std::string{name};
    }

    return std::nullopt;
}

// A codec as MediaInfo names it in full: HEVC (H.265), Dolby Digital (AC-3), SubRip (UTF-8);
// subtitles drawn as pictures say so; a codec twa does not know keeps the name it has.
std::string codec_named(std::string_view codec) {
    const Codec* one = codec_of(codec);

    if (one == nullptr) return std::string{codec};

    return one->drawn ? said::sheet::drawn(std::string{one->full_name}) : std::string{one->full_name};
}

// A codec in a word or two, as the head of a card shows it: HEVC, AC-3, TrueHD; a codec twa does
// not know keeps the name it has.
std::string codec_short(std::string_view codec) {
    const Codec* one = codec_of(codec);

    return one == nullptr ? std::string{codec} : std::string{one->short_name};
}

// A length of time as h:mm:ss, or m:ss under an hour.
std::string clocked(std::chrono::milliseconds length) {
    const long long seconds = static_cast<long long>(length.count() / 1000);
    char text[32] = {};

    if (seconds >= 3600) (void)std::snprintf(text, sizeof text, "%lld:%02lld:%02lld", seconds / 3600, seconds / 60 % 60, seconds % 60);
    else (void)std::snprintf(text, sizeof text, "%lld:%02lld", seconds / 60, seconds % 60);

    return text;
}

// The channels `many` as a layout says them: mono, stereo, 5.1, 7.1, or the number alone.
std::string channelled(std::uint16_t many) {
    switch (many) {
        case 1: return said::info::mono();
        case 2: return said::info::stereo();
        case 6: return "5.1";
        case 8: return "7.1";
        default: return std::to_string(many);
    }
}

// The texts of the tags of `one` under any of `keys` (in any letter case), joined by ", ".
std::string tagged(const tal::meta::Description& one, std::initializer_list<std::string_view> keys) {
    std::string made;

    for (const tal::meta::Field& field : one.fields) {
        const auto* text = std::get_if<std::string>(&field.value);

        if (text == nullptr || text->empty()) continue;

        const std::string key = tal::text::lowered(field.key);

        if (std::none_of(keys.begin(), keys.end(), [&key](std::string_view wanted) { return key == wanted; })) continue;

        if (made.find(*text) == std::string::npos) made += (made.empty() ? "" : ", ") + *text;
    }

    return made;
}

// A bitrate in kilobits a second, or in megabits from ten of them, as MediaInfo writes it.
std::string bitrate_said(std::uint32_t bits) {
    if (bits < 10'000'000) return said::info::kilobits(tal::text::number(std::round(bits / 1000.0), 0));

    return said::info::megabits(tal::text::number(bits / 1e6, 1));
}

// A frame rate in frames a second, whole or to three places, with the fraction it is when it is
// not whole (24000/1001).
std::string rate_said(const tal::meta::Ratio& rate) {
    const double frames = static_cast<double>(rate.numerator) / rate.denominator;

    if (rate.denominator == 1) return said::info::frame_rate(tal::text::number(frames, 0));

    return said::info::frame_rate_exact(tal::text::number(frames, 3), std::to_string(rate.numerator) + "/" + std::to_string(rate.denominator));
}

// A display aspect as MediaInfo writes it: the common ones as a ratio (16:9, 4:3), the others as
// a number to one (2,40:1).
std::string aspect_said(const tal::meta::Ratio& aspect) {
    constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 5> common{{{1, 1}, {5, 4}, {4, 3}, {3, 2}, {16, 9}}};

    for (const auto& [across, down] : common)
        if (aspect.numerator == across && aspect.denominator == down) return std::to_string(across) + ":" + std::to_string(down);

    return tal::text::number(static_cast<double>(aspect.numerator) / aspect.denominator, 2) + ":1";
}

// Dolby Vision as MediaInfo names it: the profile with the compatibility of the base layer's
// signal ("8.1"), the layers there (BL, EL, RPU) and what the base layer is compatible with (1
// HDR10, 2 SDR, 4 HLG, 6 Blu-ray).
std::string vision_said(const tal::meta::DolbyVision& vision) {
    std::string made = "Dolby Vision " + std::to_string(vision.profile) + (vision.compatibility != 0 ? "." + std::to_string(vision.compatibility) : std::string{});
    std::string layers;

    for (const auto& [present, name] : {std::pair{vision.bl, "BL"}, std::pair{vision.el, "EL"}, std::pair{vision.rpu, "RPU"}})
        if (present) layers += (layers.empty() ? "" : "+") + std::string{name};

    if (!layers.empty()) made += " · " + layers;

    constexpr std::array<std::pair<std::uint8_t, std::string_view>, 4> compatible{{{1, "HDR10"}, {2, "SDR"}, {4, "HLG"}, {6, "Blu-ray"}}};

    for (const auto& [code, name] : compatible)
        if (vision.compatibility == code) made += " · " + said::info::compatible(std::string{name});

    return made;
}

// The HDR of a picture: Dolby Vision (`vision_said`), the transfer (PQ, HLG), the mastering display
// (its primaries when known, its luminance) and the light levels; empty for a picture that says
// none of them.
std::string hdr_said(const tal::meta::Stream& stream) {
    std::vector<std::string> parts;

    if (stream.dolby_vision) parts.push_back(vision_said(*stream.dolby_vision));

    if (stream.transfer == tal::meta::Transfer::pq) parts.emplace_back("PQ");
    else if (stream.transfer == tal::meta::Transfer::hlg) parts.emplace_back("HLG");

    if (stream.colour && stream.colour->mastering) {
        const tal::meta::Mastering& display = *stream.colour->mastering;
        const std::string darkest = tal::text::number(display.darkest, display.darkest < 1 ? 4 : 0);
        const std::string brightest = tal::text::number(display.brightest, 0);
        const std::optional<std::string> name = display_named(display);

        parts.push_back(name ? said::info::display(*name, darkest, brightest) : said::info::display_plain(darkest, brightest));
    }

    if (stream.colour && stream.colour->brightest_content && stream.colour->brightest_frame)
        parts.push_back(said::info::light(std::to_string(*stream.colour->brightest_content), std::to_string(*stream.colour->brightest_frame)));

    std::string made;

    for (const std::string& part : parts) made += (made.empty() ? "" : " · ") + part;

    return made;
}

// The colours of a picture by their names: the primaries, the transfer, the matrix and the range.
std::string colours_said(const tal::meta::Stream& stream) {
    if (!stream.colour) return {};

    const tal::meta::Colour& colour = *stream.colour;
    std::vector<std::string> parts;

    if (colour.primaries) parts.push_back(primaries_named(*colour.primaries));

    if (colour.transfer) parts.push_back(transfer_named(*colour.transfer));

    if (colour.matrix) parts.push_back(matrix_named(*colour.matrix));

    if (colour.full_range) parts.push_back(*colour.full_range ? said::info::range_full() : said::info::range_limited());

    std::string made;

    for (const std::string& part : parts)
        if (!part.empty()) made += (made.empty() ? "" : " · ") + part;

    return made;
}

// The frames of a picture: the rate, whether it is constant, and how many there are.
std::string frames_said(const tal::meta::Stream& stream) {
    std::vector<std::string> parts;

    if (stream.frame_rate) parts.push_back(rate_said(*stream.frame_rate));

    if (stream.constant_rate) parts.push_back(*stream.constant_rate ? said::info::constant() : said::info::varying());

    if (stream.frames) parts.push_back(said::info::frames_count(*stream.frames, tal::text::number(static_cast<double>(*stream.frames), 0)));

    std::string made;

    for (const std::string& part : parts) made += (made.empty() ? "" : " · ") + part;

    return made;
}

// What a track adds to its description: its bitrate (with its peak), the mode of its bitrate,
// whether it is lossless, its delay after the picture when there is one, its bytes and the flags
// it has set (on by default, forced, for the hard of hearing, a commentary), each after " · ".
std::string track_said(const tal::meta::Stream& stream) {
    std::string made;

    if (stream.bitrate) made += " · " + bitrate_said(*stream.bitrate);

    if (stream.peak_bitrate) made += (stream.bitrate ? " (" : " · (") + said::info::peak(bitrate_said(*stream.peak_bitrate)) + ")";

    if (stream.bitrate_mode) made += " · " + (*stream.bitrate_mode == tal::meta::BitrateMode::constant ? said::info::flow_constant() : said::info::flow_varying());

    if (stream.lossless.value_or(false)) made += " · " + said::info::lossless();

    if (stream.delay && stream.delay->count() != 0) made += " · " + said::info::delay(std::to_string(stream.delay->count()));

    if (stream.bytes) made += " · " + tal::text::size(*stream.bytes);

    if (stream.by_default.value_or(false)) made += " · " + said::info::flags::default_();

    if (stream.forced.value_or(false)) made += " · " + said::info::flags::forced();

    if (stream.hearing_impaired.value_or(false)) made += " · " + said::info::flags::hearing();

    if (stream.commentary.value_or(false)) made += " · " + said::info::flags::commentary();

    return made;
}

// The first picture of a description, none without one.
const tal::meta::Stream* picture_of(const tal::meta::Description& one) {
    const auto found = std::find_if(one.streams.begin(), one.streams.end(), [](const tal::meta::Stream& stream) { return stream.kind == tal::meta::Stream::Kind::video; });

    return found == one.streams.end() ? nullptr : &*found;
}

// The primaries of ITU-T H.273 by their code, by the names of their standards; "code N" for one
// not named, nothing for "unspecified".
std::string primaries_named(std::uint8_t code) {
    switch (code) {
        case 1: return "BT.709";
        case 2: return {};
        case 4: return "BT.470 M";
        case 5: return "BT.601 PAL";
        case 6: return "BT.601 NTSC";
        case 7: return "SMPTE 240M";
        case 8: return "Generic film";
        case 9: return "BT.2020";
        case 10: return "XYZ";
        case 11: return "DCI P3";
        case 12: return "Display P3";
        case 22: return "EBU Tech 3213";
        default: return said::info::code(std::to_string(code));
    }
}

// The transfer of ITU-T H.273 by its code: the names of the standards, PQ and HLG, linear;
// "code N" for one not named, nothing for "unspecified".
std::string transfer_named(std::uint8_t code) {
    switch (code) {
        case 1: return "BT.709";
        case 2: return {};
        case 4: return "BT.470 M";
        case 5: return "BT.470 BG";
        case 6: return "BT.601";
        case 7: return "SMPTE 240M";
        case 8: return said::info::linear();
        case 11: return "xvYCC";
        case 13: return "sRGB";
        case 14: return "BT.2020 (10 bit)";
        case 15: return "BT.2020 (12 bit)";
        case 16: return "PQ";
        case 17: return "SMPTE ST 428-1";
        case 18: return "HLG";
        default: return said::info::code(std::to_string(code));
    }
}

// The matrix of ITU-T H.273 by its code: RGB, the names of the standards (BT.2020 with constant
// luminance or not), YCgCo, ICtCp; "code N" for one not named, nothing for "unspecified".
std::string matrix_named(std::uint8_t code) {
    switch (code) {
        case 0: return "RGB";
        case 1: return "BT.709";
        case 2: return {};
        case 4: return "FCC 73.682";
        case 5: return "BT.470 BG";
        case 6: return "BT.601";
        case 7: return "SMPTE 240M";
        case 8: return "YCgCo";
        case 9: return "BT.2020 NCL";
        case 10: return "BT.2020 CL";
        case 14: return "ICtCp";
        default: return said::info::code(std::to_string(code));
    }
}

}
