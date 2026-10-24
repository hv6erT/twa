#include "mediawords.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <utility>

#include "twa/lang.hpp"

// How twa speaks of what a media file holds: codecs, channels, running times, bit and sampling
// rates. One place for every window that shows them (Info, the quick view, the clash window): three
// copies of these tables had drifted apart, and the same file got two names for one codec in two
// windows — and Info did not know MPEG-2 at all, because it looked for ffmpeg's names, which the
// readers of tags do not give.

namespace twa::ui {

// A codec by the name people know it under, from the short name the readers of tags give it
// (talcite-adapters: "h264", "mpeg2", "ac3"); an unknown one in capitals, every kind of PCM as PCM.
std::string codec_name(std::string_view codec) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 37> names{{
        {"h264", "H.264"},       {"hevc", "HEVC"},         {"av1", "AV1"},         {"vp9", "VP9"},
        {"vp8", "VP8"},          {"mpeg4", "MPEG-4"},      {"mpeg2", "MPEG-2"},    {"mpeg1", "MPEG-1"},
        {"msmpeg4", "MS MPEG-4"}, {"vc1", "VC-1"},         {"theora", "Theora"},   {"prores", "ProRes"},
        {"mjpeg", "MJPEG"},      {"ffv1", "FFV1"},         {"aac", "AAC"},         {"ac3", "AC-3"},
        {"eac3", "E-AC-3"},      {"dts", "DTS"},           {"truehd", "TrueHD"},   {"flac", "FLAC"},
        {"alac", "ALAC"},        {"mp3", "MP3"},           {"mp2", "MP2"},         {"mp1", "MP1"},
        {"opus", "Opus"},        {"vorbis", "Vorbis"},     {"wavpack", "WavPack"}, {"ape", "Monkey's Audio"},
        {"musepack", "Musepack"}, {"wmav2", "WMA"},        {"srt", "SRT"},         {"ass", "ASS"},
        {"ssa", "SSA"},          {"webvtt", "WebVTT"},     {"pgs", "PGS"},         {"vobsub", "VobSub"},
        {"dvb", "DVB"}}};

    for (const auto& [given, shown] : names)
        if (codec == given) return std::string{shown};

    if (codec.starts_with("pcm")) return "PCM";

    std::string made{codec};

    std::transform(made.begin(), made.end(), made.begin(), [](unsigned char one) { return static_cast<char>(std::toupper(one)); });

    return made;
}

// Channels as people name them: none, mono, stereo, and 5.1, 6.1 and 7.1 for the counts that mean
// them; any other count only as a count, since the count alone does not tell 3.1 from 4.0.
std::string channels_of(std::uint16_t many) {
    const Lang& said = Lang::instance();

    switch (many) {
        case 0: return said.get("clash", "none");
        case 1: return said.get("clash", "mono");
        case 2: return said.get("clash", "stereo");
        case 6: return "5.1";
        case 7: return "6.1";
        case 8: return "7.1";
        default: return filled(said.get("clash", "channels"), {std::to_string(many)});
    }
}

// A running time as the players show it: m:ss, or h:mm:ss from an hour.
std::string clocked(std::chrono::milliseconds much) {
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(much).count();
    const long long hours = seconds / 3600;
    const long long minutes = seconds / 60 % 60;
    const long long rest = seconds % 60;

    char made[32];

    if (hours > 0) std::snprintf(made, sizeof made, "%lld:%02lld:%02lld", hours, minutes, rest);
    else std::snprintf(made, sizeof made, "%lld:%02lld", minutes, rest);

    return made;
}

// Bits a second, in megabits with one decimal from a megabit, otherwise in kilobits; the decimal
// sign and the units from the language.
std::string paced(std::uint64_t bits) {
    const Lang& said = Lang::instance();

    if (bits >= 1'000'000) {
        const std::uint64_t tenths = (bits + 50'000) / 100'000;

        return filled(said.get("info", "rate", "mega"), {pointed(std::to_string(tenths / 10) + "." + std::to_string(tenths % 10))});
    }

    return filled(said.get("info", "rate", "kilo"), {std::to_string((bits + 500) / 1000)});
}

// A sampling rate in kilohertz with the language's decimal separator, without a zero after it:
// 44,1 kHz in Polish, 48 kHz rather than 48.0 kHz.
std::string rated(std::uint32_t hertz) {
    std::string made = std::to_string(hertz / 1000);

    if (const std::uint32_t tenth = hertz % 1000 / 100; tenth != 0) made += Lang::instance().get("meta", "decimal") + std::to_string(tenth);

    return made + " kHz";
}

// A number written with a point, with the language's decimal mark instead.
std::string pointed(std::string_view with_point) {
    std::string made{with_point};

    if (const std::size_t at = made.find('.'); at != std::string::npos) made.replace(at, 1, Lang::instance().get("meta", "decimal"));

    return made;
}

}
