#include "report.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "tal/json.hpp"
#include "tal/text.hpp"

#include "languagenames.hpp"
#include "said.hpp"
#include "soundtags.hpp"

// The full report of what a file holds (W5a), in the form MediaInfo writes it: sections General,
// Video, Audio, Text, Image and Menu, each field by the name MediaInfo gives it, its value written
// as MediaInfo writes it, so that the text can stand where someone asks for "mediainfo". Only what
// tal reads goes in: a field tal does not know is left out, not guessed. The same fields make the
// JSON of `mediainfo --Output=JSON`, by its keys and with the values as it gives them, with twa
// named as the library that made it.
namespace twa {

namespace {

// A field of a report: its key in the JSON of MediaInfo, its name in the text of MediaInfo, its
// name in the language of twa; `json` false for a field that only the text has.
struct Named {
    std::string_view key;
    std::string_view name;
    std::string (*own)();
    bool json = true;
};

// The fields a report knows, in the order MediaInfo writes them within a section.
const std::vector<Named>& named_fields() {
    namespace names = said::report::names;
    static const std::vector<Named> made{
        {"UniqueID", "Unique ID", &names::unique_id},
        {"ID", "ID", &names::id},
        {"CompleteName", "Complete name", &names::complete_name, false},
        {"Format", "Format", &names::format},
        {"Format_Info", "Format/Info", &names::format_info, false},
        {"Format_Commercial_IfAny", "Commercial name", &names::commercial},
        {"Format_Version", "Format version", &names::format_version},
        {"Format_Profile", "Format profile", &names::format_profile},
        {"Format_Settings", "Format settings", &names::format_settings, false},
        {"Format_Settings_CABAC", "Format settings, CABAC", &names::cabac},
        {"Format_Settings_RefFrames", "Format settings, Reference frames", &names::reference_frames},
        {"Format_Settings_Mode", "Mode", &names::mode},
        {"Format_Settings_ModeExtension", "Mode extension", &names::mode_extension},
        {"HDR_Format", "HDR format", &names::hdr_format},
        {"CodecID", "Codec ID", &names::codec_id},
        {"CodecID_Compatible", "Codec ID/Compatible", &names::codec_id_compatible},
        {"CodecID_Info", "Codec ID/Info", &names::codec_id_info, false},
        {"FileSize", "File size", &names::file_size},
        {"Duration", "Duration", &names::duration},
        {"OverallBitRate_Mode", "Overall bit rate mode", &names::overall_bit_rate_mode},
        {"OverallBitRate", "Overall bit rate", &names::overall_bit_rate},
        {"BitRate_Mode", "Bit rate mode", &names::bit_rate_mode},
        {"BitRate", "Bit rate", &names::bit_rate},
        {"BitRate_Maximum", "Maximum bit rate", &names::maximum_bit_rate},
        {"Width", "Width", &names::width},
        {"Height", "Height", &names::height},
        {"DisplayAspectRatio", "Display aspect ratio", &names::display_aspect_ratio},
        {"FrameRate_Mode", "Frame rate mode", &names::frame_rate_mode},
        {"Channels", "Channel(s)", &names::channels},
        {"ChannelLayout", "Channel layout", &names::channel_layout},
        {"SamplingRate", "Sampling rate", &names::sampling_rate},
        {"FrameRate", "Frame rate", &names::frame_rate},
        {"ColorSpace", "Color space", &names::color_space},
        {"ChromaSubsampling", "Chroma subsampling", &names::chroma_subsampling},
        {"BitDepth", "Bit depth", &names::bit_depth},
        {"ScanType", "Scan type", &names::scan_type},
        {"BitsPixel_Frame", "Bits/(Pixel*Frame)", &names::bits_pixel_frame, false},
        {"Compression_Mode", "Compression mode", &names::compression_mode},
        {"Video_Delay", "Delay relative to video", &names::delay},
        {"ReplayGain_Gain", "Replay gain", &names::replay_gain},
        {"ReplayGain_Peak", "Replay gain peak", &names::replay_gain_peak},
        {"ElementCount", "Count of elements", &names::element_count},
        {"StreamSize", "Stream size", &names::stream_size},
        {"Movie", "Movie name", &names::movie},
        {"Album_ReplayGain_Gain", "Album replay gain", &names::album_replay_gain},
        {"Album_ReplayGain_Peak", "Album replay gain peak", &names::album_replay_gain_peak},
        {"Album", "Album", &names::album},
        {"Album_Performer", "Album/Performer", &names::album_performer},
        {"Part", "Part", &names::part},
        {"Part_Position", "Part/Position", &names::part_position},
        {"Part_Position_Total", "Part/Total", &names::part_total},
        {"Track", "Track name", &names::track},
        {"Track_Position", "Track name/Position", &names::track_position},
        {"Track_Position_Total", "Track name/Total", &names::track_total},
        {"Performer", "Performer", &names::performer},
        {"Composer", "Composer", &names::composer},
        {"Label", "Label", &names::label},
        {"Genre", "Genre", &names::genre},
        {"Recorded_Date", "Recorded date", &names::recorded_date},
        {"Encoded_Date", "Encoded date", &names::encoded_date},
        {"Title", "Title", &names::title},
        {"Encoded_Application", "Writing application", &names::writing_application},
        {"Encoded_Library", "Writing library", &names::writing_library},
        {"Encoded_Library_Settings", "Encoding settings", &names::encoding_settings},
        {"Language", "Language", &names::language},
        {"Default", "Default", &names::by_default},
        {"Forced", "Forced", &names::forced},
        {"colour_range", "Color range", &names::color_range},
        {"colour_primaries", "Color primaries", &names::color_primaries},
        {"transfer_characteristics", "Transfer characteristics", &names::transfer},
        {"matrix_coefficients", "Matrix coefficients", &names::matrix},
        {"MasteringDisplay_ColorPrimaries", "Mastering display color primaries", &names::mastering_primaries},
        {"MasteringDisplay_Luminance", "Mastering display luminance", &names::mastering_luminance},
        {"MaxCLL", "Maximum Content Light Level", &names::max_cll},
        {"MaxFALL", "Maximum Frame-Average Light Level", &names::max_fall},
        {"Cover", "Cover", &names::cover},
        {"Attachments", "Attachments", &names::attachments},
        {"ISRC", "ISRC", &names::isrc},
        {"extra.CATALOGNUMBER", "CATALOGNUMBER", &names::catalog_number},
        {"extra.MD5_Unencoded", "MD5 of the unencoded content", &names::md5},
    };

    return made;
}

// The field of `key`, or none.
const Named* named(std::string_view key) {
    const auto found = std::find_if(named_fields().begin(), named_fields().end(), [key](const Named& one) { return one.key == key; });

    return found == named_fields().end() ? nullptr : &*found;
}

// `value` with `decimals` places, with a point as MediaInfo writes it, whatever the language.
std::string fixed(double value, int decimals) {
    char made[64];

    (void)std::snprintf(made, sizeof made, "%.*f", decimals, value);

    return made;
}

// `text` with its ASCII letters in capitals, as MediaInfo writes hexadecimal.
std::string uppercased(std::string text) {
    for (char& one : text)
        if (one >= 'a' && one <= 'z') one = static_cast<char>(one - 'a' + 'A');

    return text;
}

// "Yes" or "No".
std::string yes_no(bool on) { return on ? "Yes" : "No"; }

// The name in MediaInfo of the format of `type` (a type of MIME) as a whole; empty when unknown.
std::string format_of_type(std::string_view type) {
    static const std::array<std::pair<std::string_view, std::string_view>, 16> formats{{{"audio/flac", "FLAC"},
                                                                                         {"audio/mpeg", "MPEG Audio"},
                                                                                         {"audio/ogg", "Ogg"},
                                                                                         {"audio/mp4", "MPEG-4"},
                                                                                         {"audio/x-wav", "Wave"},
                                                                                         {"audio/wav", "Wave"},
                                                                                         {"audio/x-wavpack", "WavPack"},
                                                                                         {"video/mp4", "MPEG-4"},
                                                                                         {"video/x-msvideo", "AVI"},
                                                                                         {"video/mp2t", "MPEG-TS"},
                                                                                         {"image/jpeg", "JPEG"},
                                                                                         {"image/png", "PNG"},
                                                                                         {"image/webp", "WebP"},
                                                                                         {"image/heic", "HEIF"},
                                                                                         {"image/gif", "GIF"},
                                                                                         {"application/pdf", "PDF"}}};

    for (const auto& [mime, format] : formats)
        if (mime == type) return std::string{format};

    return {};
}

// The format of a stream of `codec` (as tal names it) as MediaInfo names it, with what it is
// (Format/Info); the format alone when MediaInfo gives no more, nothing for a codec it would name
// otherwise than we know.
std::pair<std::string, std::string> format_of_codec(std::string_view codec) {
    static const std::array<std::array<std::string_view, 3>, 26> formats{{{"hevc", "HEVC", "High Efficiency Video Coding"},
                                                                          {"h264", "AVC", "Advanced Video Codec"},
                                                                          {"av1", "AV1", "AOMedia Video 1"},
                                                                          {"vp9", "VP9", ""},
                                                                          {"vp8", "VP8", ""},
                                                                          {"mpeg4", "MPEG-4 Visual", ""},
                                                                          {"mpeg2", "MPEG Video", ""},
                                                                          {"mpeg1", "MPEG Video", ""},
                                                                          {"aac", "AAC", "Advanced Audio Codec"},
                                                                          {"ac3", "AC-3", "Audio Coding 3"},
                                                                          {"eac3", "E-AC-3", "Enhanced AC-3"},
                                                                          {"dts", "DTS", "Digital Theater Systems"},
                                                                          {"truehd", "MLP FBA", "Meridian Lossless Packing FBA"},
                                                                          {"flac", "FLAC", "Free Lossless Audio Codec"},
                                                                          {"mp3", "MPEG Audio", ""},
                                                                          {"mp2", "MPEG Audio", ""},
                                                                          {"opus", "Opus", ""},
                                                                          {"vorbis", "Vorbis", ""},
                                                                          {"alac", "ALAC", "Apple Lossless Audio Codec"},
                                                                          {"pcm", "PCM", ""},
                                                                          {"wavpack", "WavPack", ""},
                                                                          {"srt", "UTF-8", ""},
                                                                          {"ass", "ASS", "Advanced SubStation Alpha"},
                                                                          {"ssa", "SSA", "SubStation Alpha"},
                                                                          {"pgs", "PGS", ""},
                                                                          {"vobsub", "VobSub", ""}}};

    for (const auto& one : formats)
        if (one[0] == codec) return {std::string{one[1]}, std::string{one[2]}};

    return {};
}

// What MediaInfo says the codec of `id` is (Codec ID/Info); empty for one it says nothing of.
std::string codec_id_info(std::string_view id) {
    if (id == "S_TEXT/UTF8") return "UTF-8 Plain Text";
    if (id == "S_TEXT/ASS") return "Advanced Sub Station Alpha";
    if (id == "S_HDMV/PGS") return "The same subtitle format used on BDs/HD-DVDs";
    if (id == "avc1") return "Advanced Video Coding";
    if (id == "hvc1") return "High Efficiency Video Coding";

    return {};
}

// The codec of `one` by its identifier as MediaInfo writes it: AAC with its object type (A_AAC-2 in
// Matroska, mp4a-40-2 in MP4 for Low Complexity).
std::string codec_id_of(const tal::meta::Stream& one) {
    if (one.codec == "aac" && one.profile == "LC") {
        if (one.codec_id == "A_AAC") return "A_AAC-2";
        if (one.codec_id == "mp4a") return "mp4a-40-2";
    }

    return one.codec_id;
}

// The codecs that lose what they code.
bool lossy(std::string_view codec) {
    static const std::array<std::string_view, 9> lossy_codecs{"mp3", "mp2", "mp1", "aac", "ac3", "eac3", "opus", "vorbis", "musepack"};

    return std::find(lossy_codecs.begin(), lossy_codecs.end(), codec) != lossy_codecs.end();
}

// The primaries of colour of code `code` (ISO/IEC 23091-2) as MediaInfo names them.
std::string primaries_named(std::uint8_t code) {
    switch (code) {
        case 1: return "BT.709";
        case 4: return "BT.470 System M";
        case 5: return "BT.601 PAL";
        case 6: return "BT.601 NTSC";
        case 7: return "SMPTE 240M";
        case 8: return "Generic film";
        case 9: return "BT.2020";
        case 10: return "XYZ";
        case 11: return "DCI P3";
        case 12: return "Display P3";
        case 22: return "EBU Tech 3213";
        default: return {};
    }
}

// The transfer of code `code` (ISO/IEC 23091-2) as MediaInfo names it.
std::string transfer_named(std::uint8_t code) {
    switch (code) {
        case 1: return "BT.709";
        case 4: return "BT.470 System M";
        case 5: return "BT.470 System B/G";
        case 6: return "BT.601";
        case 7: return "SMPTE 240M";
        case 8: return "Linear";
        case 11: return "xvYCC";
        case 13: return "sRGB/sYCC";
        case 14: return "BT.2020 (10-bit)";
        case 15: return "BT.2020 (12-bit)";
        case 16: return "PQ";
        case 17: return "SMPTE 428M";
        case 18: return "HLG";
        default: return {};
    }
}

// The matrix of code `code` (ISO/IEC 23091-2) as MediaInfo names it.
std::string matrix_named(std::uint8_t code) {
    switch (code) {
        case 0: return "Identity";
        case 1: return "BT.709";
        case 4: return "FCC 73.682";
        case 5: return "BT.470 System B/G";
        case 6: return "BT.601";
        case 7: return "SMPTE 240M";
        case 8: return "YCgCo";
        case 9: return "BT.2020 non-constant";
        case 10: return "BT.2020 constant";
        case 14: return "ICtCp";
        default: return {};
    }
}

// The primaries of a mastering display as MediaInfo writes them: the name of a known gamut (to
// within a thousandth), else each primary and the white point by their coordinates.
std::string mastering_primaries(const tal::meta::Mastering& one) {
    struct Gamut {
        std::string_view name;
        std::array<double, 8> points;
    };
    static const std::array<Gamut, 4> gamuts{{{"BT.2020", {0.708, 0.292, 0.170, 0.797, 0.131, 0.046, 0.3127, 0.3290}},
                                              {"Display P3", {0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.3127, 0.3290}},
                                              {"DCI P3", {0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.314, 0.351}},
                                              {"BT.709", {0.640, 0.330, 0.300, 0.600, 0.150, 0.060, 0.3127, 0.3290}}}};
    const std::array<double, 8> held{one.primaries[0].x, one.primaries[0].y, one.primaries[1].x, one.primaries[1].y, one.primaries[2].x, one.primaries[2].y, one.white.x, one.white.y};

    for (const Gamut& gamut : gamuts) {
        bool same = true;

        for (std::size_t at = 0; at < held.size(); ++at) same = same && std::abs(held[at] - gamut.points[at]) < 0.001;

        if (same) return std::string{gamut.name};
    }

    const auto point = [](const tal::meta::Chromaticity& at) { return "x=" + fixed(at.x, 6) + " y=" + fixed(at.y, 6); };

    return "R: " + point(one.primaries[0]) + ", G: " + point(one.primaries[1]) + ", B: " + point(one.primaries[2]) + ", White point: " + point(one.white);
}

// A luminance in cd/m², whole as it is or with four places.
std::string luminance_of(double value) { return value == std::floor(value) ? fixed(value, 0) : fixed(value, 4); }

// The display aspect ratio `ratio` as MediaInfo names it: a known fraction ("16:9"), else so much
// to one ("2.40:1").
std::string aspect_named(const tal::meta::Ratio& ratio) {
    if (ratio.denominator == 0) return {};

    const double value = static_cast<double>(ratio.numerator) / ratio.denominator;
    static const std::array<std::pair<double, std::string_view>, 6> known{{{4.0 / 3, "4:3"}, {16.0 / 9, "16:9"}, {16.0 / 10, "16:10"}, {5.0 / 4, "5:4"}, {3.0 / 2, "3:2"}, {1.0, "1:1"}}};

    for (const auto& [fraction, said] : known)
        if (std::abs(value - fraction) < 0.001) return std::string{said};

    return fixed(value, 2) + ":1";
}

// `when` in UTC as MediaInfo writes a moment: "2022-01-12 08:14:27 UTC".
std::string utc_of(std::chrono::system_clock::time_point when) {
    const auto seconds = std::chrono::floor<std::chrono::seconds>(when);
    const auto day = std::chrono::floor<std::chrono::days>(seconds);
    const std::chrono::year_month_day date{day};
    const std::chrono::hh_mm_ss time{seconds - day};
    char made[48];

    (void)std::snprintf(made, sizeof made, "%04d-%02u-%02u %02d:%02d:%02d UTC", static_cast<int>(date.year()), static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()),
                        static_cast<int>(time.hours().count()), static_cast<int>(time.minutes().count()), static_cast<int>(time.seconds().count()));

    return made;
}

// `length` in seconds with three places, as the JSON of MediaInfo gives a duration.
std::string seconds_of(std::chrono::milliseconds length) {
    const std::int64_t count = length.count();
    const std::int64_t whole = (count < 0 ? -count : count);
    char made[48];

    (void)std::snprintf(made, sizeof made, "%s%lld.%03lld", count < 0 ? "-" : "", static_cast<long long>(whole / 1000), static_cast<long long>(whole % 1000));

    return made;
}

// The writing library `encoder` as the JSON of MediaInfo gives it: x264 and x265 with " - " between
// the name and the version.
std::string library_raw(const std::string& encoder) {
    if ((encoder.starts_with("x264 ") || encoder.starts_with("x265 ")) && encoder.size() > 5) return encoder.substr(0, 4) + " - " + encoder.substr(5);

    return encoder;
}

// The first value of the tag `key` (of any scheme, its case aside) of `one`; empty when none.
std::string tag_raw(const tal::meta::Description& one, std::string_view key) {
    for (const tal::meta::Field& held : one.fields)
        if (tal::text::lowered(held.key) == tal::text::lowered(key)) return std::holds_alternative<std::string>(held.value) ? std::get<std::string>(held.value) : std::to_string(std::get<std::int64_t>(held.value));

    return {};
}

// A section being filled: fields added in any order, written in the order MediaInfo keeps.
class Filling {
public:
    // A section of `kind`.
    explicit Filling(std::string kind) { made_.kind = std::move(kind); }

    // The field `key` with `text` in the text and `raw` in the JSON; nothing when the text is
    // empty. `listed` false keeps it out of the text.
    void add(std::string_view key, std::string text, std::string raw, bool listed = true) {
        if (text.empty() && raw.empty()) return;

        made_.fields.push_back(ReportField{std::string{key}, listed ? std::move(text) : std::string{}, std::move(raw)});
    }

    // The same text in the text and in the JSON.
    void add(std::string_view key, const std::string& said) { add(key, said, said); }

    // The section, its fields in the order of `named_fields` (the rest after them as they came).
    [[nodiscard]] ReportSection done() {
        const auto rank = [](const ReportField& one) {
            const auto found = std::find_if(named_fields().begin(), named_fields().end(), [&one](const Named& known) { return known.key == one.key; });

            return static_cast<std::size_t>(found - named_fields().begin());
        };

        std::stable_sort(made_.fields.begin(), made_.fields.end(), [&rank](const ReportField& one, const ReportField& other) { return rank(one) < rank(other); });

        return std::move(made_);
    }

private:
    ReportSection made_;
};

// The ID, the flags, the title and the language of `one` into `section`; the flags only for
// Matroska (`flagged`), where MediaInfo writes them.
void common_of(Filling& section, const tal::meta::Stream& one, bool flagged) {
    if (one.number) section.add("ID", std::to_string(*one.number));

    section.add("Title", one.name);

    if (!one.language.empty() && one.language != "und") {
        const LanguageName* known = language_known(one.language);

        section.add("Language", known != nullptr ? known->english : one.language, known != nullptr ? language_tag(*known) : one.language);
    }

    if (flagged && one.by_default) section.add("Default", yes_no(*one.by_default));

    if (flagged && one.forced) section.add("Forced", yes_no(*one.forced));
}

// The size of a stream of `bytes` with its share of the file of `whole` bytes, "51.4 GiB (90%)".
void stream_size(Filling& section, std::optional<std::uint64_t> bytes, std::uint64_t whole) {
    if (!bytes) return;

    const std::string share = whole > 0 ? " (" + std::to_string(static_cast<std::uint64_t>(std::llround(static_cast<double>(*bytes) * 100.0 / static_cast<double>(whole)))) + "%)" : std::string{};

    section.add("StreamSize", bytes_reported(*bytes) + share, std::to_string(*bytes));
}

// The HDR formats of the picture `one` as MediaInfo writes them: Dolby Vision by its configuration
// (its version, its profile with the compatibility of its base layer, its codec and level, its
// layers) and SMPTE ST 2086 for HDR10 (PQ with a mastering display), both joined by " / ". The base
// layer is told HDR10 compatible only when the picture is HDR10, and the profile has the number of
// the compatibility after it only when it tells one or beside HDR10, as MediaInfo writes them.
void hdr_of(Filling& section, const tal::meta::Stream& one) {
    const bool hdr10 = one.colour && one.colour->transfer == 16 && one.colour->mastering;

    if (!one.dolby_vision) {
        if (hdr10) {
            section.add("HDR_Format", "SMPTE ST 2086, HDR10 compatible", "SMPTE ST 2086");
            section.add("HDR_Format_Compatibility", {}, "HDR10", false);
        }

        return;
    }

    const tal::meta::DolbyVision& vision = *one.dolby_vision;
    constexpr std::array<std::string_view, 7> compatible{"", "HDR10", "SDR", "", "HLG", "", "Blu-ray"};
    const std::string_view base = vision.compatibility < compatible.size() && (vision.compatibility != 1 || hdr10) ? compatible[vision.compatibility] : std::string_view{};
    const std::string_view family = vision.profile <= 1 || vision.profile == 9 ? "dvav" : vision.profile == 10 ? "dav1" : "dvhe";
    const std::string number = (vision.profile < 10 ? "0" : "") + std::to_string(vision.profile);
    const std::string codec = (vision.profile > 10 ? number : std::string{family}) + "." + number;
    const std::string level = (vision.level < 10 ? "0" : "") + std::to_string(vision.level);
    const std::string version = std::to_string(vision.version_major) + "." + std::to_string(vision.version_minor);
    std::string layers;

    for (const auto& [present, name] : {std::pair{vision.bl, "BL"}, std::pair{vision.el, "EL"}, std::pair{vision.rpu, "RPU"}})
        if (present) layers += (layers.empty() ? "" : "+") + std::string{name};

    std::string text = "Dolby Vision, Version " + version + ", Profile " + std::to_string(vision.profile) + (base.empty() && !hdr10 ? "" : "." + std::to_string(vision.compatibility)) + ", " + codec + "." + level;

    if (!layers.empty()) text += ", " + layers;

    if (!base.empty()) text += ", " + std::string{base} + " compatible";

    const std::string more = hdr10 ? " / " : "";

    section.add("HDR_Format", text + (hdr10 ? " / SMPTE ST 2086, HDR10 compatible" : ""), "Dolby Vision" + (hdr10 ? more + "SMPTE ST 2086" : ""));
    section.add("HDR_Format_Version", {}, version + more, false);
    section.add("HDR_Format_Profile", {}, codec + more, false);
    section.add("HDR_Format_Level", {}, level + more, false);
    section.add("HDR_Format_Settings", {}, layers.empty() ? std::string{} : layers + more, false);

    if (!base.empty() || hdr10) section.add("HDR_Format_Compatibility", {}, std::string{base} + (hdr10 ? " / HDR10" : ""), false);
}

// The duration of the stream `one`, when it has its own: in the JSON in seconds with nine places
// for Matroska (`flagged`), whose tags give it in nanoseconds, else with three.
void lasting_of(Filling& section, const tal::meta::Stream& one, bool flagged) {
    if (one.duration) section.add("Duration", time_reported(*one.duration), flagged ? fixed(static_cast<double>(one.duration->count()) / 1000.0, 9) : seconds_of(*one.duration));
}

// The settings of a picture of H.264 as MediaInfo writes them: "CABAC / 4 Ref Frames" in the text,
// and each apart, CABAC "Yes" or "No" and the frames of reference.
void settings_of(Filling& section, const tal::meta::Stream& one) {
    if (!one.cabac && !one.references) return;

    std::string said = one.cabac == true ? "CABAC" : "";

    if (one.references) said += (said.empty() ? "" : " / ") + std::to_string(*one.references) + " Ref Frames";

    section.add("Format_Settings", said, {});

    if (one.cabac) section.add("Format_Settings_CABAC", *one.cabac ? "Yes" : "No");

    if (one.references) section.add("Format_Settings_RefFrames", std::to_string(*one.references) + (*one.references == 1 ? " frame" : " frames"), std::to_string(*one.references));
}

// The scan of a picture by MediaInfo's name: Progressive, Interlaced, MBAFF; none unknown.
std::string scan_named(const tal::meta::Stream& one) {
    if (!one.scan) return {};

    switch (*one.scan) {
        case tal::meta::Scan::progressive: return "Progressive";
        case tal::meta::Scan::interlaced: return "Interlaced";
        case tal::meta::Scan::mbaff: return "MBAFF";
    }

    return {};
}

// The brands of an MP4, the major one first, as MediaInfo writes them: the profile of the major
// one (Base Media of isom and its kin, Version 2 of mp42), the codec "isom (isom/iso2/avc1/mp41)"
// with the compatible ones; in the JSON the major one and the compatible ones apart.
void brands_of(Filling& section, const std::vector<std::string>& brands) {
    const std::string& major = brands.front();
    std::string compatible;

    for (std::size_t at = 1; at < brands.size(); ++at) compatible += (compatible.empty() ? "" : "/") + brands[at];

    if (major == "isom" || (major.size() == 4 && major.starts_with("iso") && major[3] >= '2' && major[3] <= '9')) section.add("Format_Profile", "Base Media");
    else if (major == "mp42") section.add("Format_Profile", "Base Media / Version 2");

    section.add("CodecID", major + (compatible.empty() ? std::string{} : " (" + compatible + ")"), major);
    section.add("CodecID_Compatible", {}, compatible, false);
}

// The section of the video stream `one` of a file of `whole` bytes (`flagged` for Matroska).
ReportSection video_of(const tal::meta::Stream& one, std::uint64_t whole, bool flagged) {
    Filling section{"Video"};
    const auto [format, info] = format_of_codec(one.codec);

    common_of(section, one, flagged);
    section.add("Format", format);
    section.add("Format_Info", info, {});

    if (!one.profile.empty()) {
        const std::size_t at = one.profile.find('@');
        const std::size_t tier = at == std::string::npos ? std::string::npos : one.profile.find('@', at + 1);

        section.add("Format_Profile", one.profile, one.profile.substr(0, at));

        if (at != std::string::npos) {
            const std::string level = one.profile.substr(at + 1, tier == std::string::npos ? std::string::npos : tier - at - 1);

            section.add("Format_Level", {}, level.starts_with("L") ? level.substr(1) : level, false);
        }

        if (tier != std::string::npos) section.add("Format_Tier", {}, one.profile.substr(tier + 1), false);
    }

    settings_of(section, one);
    hdr_of(section, one);
    lasting_of(section, one, flagged);
    section.add("ScanType", scan_named(one));

    const std::optional<tal::meta::Colour>& colour = one.colour;

    section.add("CodecID", one.codec_id);
    section.add("CodecID_Info", codec_id_info(one.codec_id), {});

    if (one.bitrate) section.add("BitRate", bitrate_reported(*one.bitrate, false), std::to_string(*one.bitrate));

    if (one.width) section.add("Width", grouped(*one.width) + " pixels", std::to_string(*one.width));

    if (one.height) section.add("Height", grouped(*one.height) + " pixels", std::to_string(*one.height));

    if (one.aspect && one.aspect->denominator > 0) section.add("DisplayAspectRatio", aspect_named(*one.aspect), fixed(static_cast<double>(one.aspect->numerator) / one.aspect->denominator, 3));

    if (one.constant_rate) section.add("FrameRate_Mode", *one.constant_rate ? "Constant" : "Variable", *one.constant_rate ? "CFR" : "VFR");

    if (one.frame_rate && one.frame_rate->denominator > 0) {
        const double fps = static_cast<double>(one.frame_rate->numerator) / one.frame_rate->denominator;
        const bool fraction = one.frame_rate->denominator != 1;

        section.add("FrameRate", fixed(fps, 3) + (fraction ? " (" + std::to_string(one.frame_rate->numerator) + "/" + std::to_string(one.frame_rate->denominator) + ")" : std::string{}) + " FPS", fixed(fps, 3));

        if (fraction) {
            section.add("FrameRate_Num", {}, std::to_string(one.frame_rate->numerator), false);
            section.add("FrameRate_Den", {}, std::to_string(one.frame_rate->denominator), false);
        }

        if (one.bitrate && one.width && one.height && *one.width > 0 && *one.height > 0 && fps > 0)
            section.add("BitsPixel_Frame", fixed(static_cast<double>(*one.bitrate) / (static_cast<double>(*one.width) * *one.height * fps), 3));
    }

    if (one.frames) section.add("FrameCount", {}, std::to_string(*one.frames), false);

    if (!one.chroma.empty()) {
        section.add("ColorSpace", "YUV");
        section.add("ChromaSubsampling", one.chroma);
    }

    if (one.depth) section.add("BitDepth", std::to_string(*one.depth) + " bits", std::to_string(*one.depth));

    stream_size(section, one.bytes, whole);
    section.add("Encoded_Library", one.encoder, library_raw(one.encoder));
    section.add("Encoded_Library_Settings", one.settings);

    if (colour) {
        if (colour->full_range) section.add("colour_range", *colour->full_range ? "Full" : "Limited");

        if (colour->primaries) section.add("colour_primaries", primaries_named(*colour->primaries));

        if (colour->transfer) section.add("transfer_characteristics", transfer_named(*colour->transfer));

        if (colour->matrix) section.add("matrix_coefficients", matrix_named(*colour->matrix));

        if (colour->mastering) {
            section.add("MasteringDisplay_ColorPrimaries", mastering_primaries(*colour->mastering));
            section.add("MasteringDisplay_Luminance", "min: " + fixed(colour->mastering->darkest, 4) + " cd/m2, max: " + luminance_of(colour->mastering->brightest) + " cd/m2");
        }

        if (colour->brightest_content) section.add("MaxCLL", std::to_string(*colour->brightest_content) + " cd/m2");

        if (colour->brightest_frame) section.add("MaxFALL", std::to_string(*colour->brightest_frame) + " cd/m2");
    }

    return section.done();
}

// The gain of ReplayGain in the tag `gain_tag` of `one` under `gain` ("-7.92 dB", the JSON without
// the unit) and its peak in `peak_tag` under `peak` ("0.988525"), as MediaInfo writes them; nothing
// for a tag that holds no number.
void gains_of(Filling& section, const tal::meta::Description& one, std::string_view gain_tag, std::string_view peak_tag, std::string_view gain, std::string_view peak) {
    const auto number = [&one](std::string_view tag) -> std::optional<double> {
        const std::string held = tag_raw(one, tag);
        const std::size_t start = held.find_first_not_of(' ');
        double value = 0;

        if (start == std::string::npos || std::from_chars(held.data() + start, held.data() + held.size(), value).ec != std::errc{}) return std::nullopt;

        return value;
    };

    if (const std::optional<double> held = number(gain_tag)) section.add(gain, fixed(*held, 2) + " dB", fixed(*held, 2));

    if (const std::optional<double> held = number(peak_tag)) section.add(peak, fixed(*held, 6));
}

// The section of the audio stream `one` of a file of `whole` bytes, which lasts as it says
// (`lasting_of`); `sound` the file when the stream is its only one, which else lasts as the file
// does, and has the gain of its tags (`flagged` for Matroska, `video` when the file has video too).
// MPEG audio in joint stereo says the extension of its mode.
ReportSection audio_of(const tal::meta::Stream& one, std::uint64_t whole, const tal::meta::Description* sound, bool flagged, bool video) {
    Filling section{"Audio"};
    auto [format, info] = format_of_codec(one.codec);

    if (one.codec == "aac" && !one.profile.empty()) {
        section.add("Format", format + " " + one.profile, format);
        section.add("Format_AdditionalFeatures", {}, one.profile, false);

        if (one.profile == "LC") section.add("Format_Info", info + " Low Complexity", {});
    } else {
        section.add("Format", format);
        section.add("Format_Info", info, {});
    }

    common_of(section, one, flagged);
    section.add("Format_Commercial_IfAny", one.commercial);

    if (one.mpeg) {
        const tal::meta::Mpeg& mpeg = *one.mpeg;
        const std::string version = mpeg.version == tal::meta::Mpeg::Version::one ? "1" : mpeg.version == tal::meta::Mpeg::Version::two ? "2" : "2.5";

        section.add("Format_Version", "Version " + version, version);
        section.add("Format_Profile", "Layer " + std::to_string(mpeg.layer));

        if (mpeg.mode == tal::meta::Mpeg::Mode::joint) {
            constexpr std::array<std::string_view, 4> extensions{"", "Intensity Stereo", "MS Stereo", "Intensity Stereo + MS Stereo"};
            const std::string extension{extensions[(mpeg.mid_side ? 2u : 0u) | (mpeg.intensity ? 1u : 0u)]};

            section.add("Format_Settings", "Joint stereo" + (extension.empty() ? std::string{} : " / " + extension), {});
            section.add("Format_Settings_Mode", {}, "Joint stereo", false);
            section.add("Format_Settings_ModeExtension", {}, extension, false);
        }
    }

    section.add("CodecID", codec_id_of(one));

    if (one.duration) lasting_of(section, one, flagged);
    else if (sound != nullptr && sound->properties.duration) section.add("Duration", time_reported(*sound->properties.duration), seconds_of(*sound->properties.duration));

    if (sound != nullptr) gains_of(section, *sound, "REPLAYGAIN_TRACK_GAIN", "REPLAYGAIN_TRACK_PEAK", "ReplayGain_Gain", "ReplayGain_Peak");

    if (one.bitrate_mode) section.add("BitRate_Mode", *one.bitrate_mode == tal::meta::BitrateMode::constant ? "Constant" : "Variable", *one.bitrate_mode == tal::meta::BitrateMode::constant ? "CBR" : "VBR");

    if (one.bitrate) section.add("BitRate", bitrate_reported(*one.bitrate, true), std::to_string(*one.bitrate));

    if (one.peak_bitrate) section.add("BitRate_Maximum", bitrate_reported(*one.peak_bitrate, true), std::to_string(*one.peak_bitrate));

    if (one.channels) section.add("Channels", std::to_string(*one.channels) + (*one.channels == 1 ? " channel" : " channels"), std::to_string(*one.channels));

    section.add("ChannelLayout", one.layout);

    if (one.rate) section.add("SamplingRate", sampling_reported(*one.rate), std::to_string(*one.rate));

    if (one.samples) section.add("SamplingCount", {}, std::to_string(*one.samples), false);

    const bool lossless = one.lossless.value_or(false);

    if (one.depth && (lossless || one.codec == "pcm")) section.add("BitDepth", std::to_string(*one.depth) + " bits", std::to_string(*one.depth));

    if (lossless || one.lossless || lossy(one.codec)) section.add("Compression_Mode", lossless ? "Lossless" : "Lossy");

    if (video && one.delay && one.delay->count() != 0) section.add("Video_Delay", (one.delay->count() < 0 ? "-" : "") + time_reported(std::chrono::milliseconds{std::abs(one.delay->count())}), seconds_of(*one.delay));

    stream_size(section, one.bytes, whole);
    section.add("Encoded_Library", one.encoder);

    if (one.md5) {
        std::string hex;

        for (const std::byte part : *one.md5) {
            hex += "0123456789ABCDEF"[std::to_integer<unsigned>(part) >> 4];
            hex += "0123456789ABCDEF"[std::to_integer<unsigned>(part) & 15u];
        }

        section.add("extra.MD5_Unencoded", hex);
    }

    return section.done();
}

// The section of the subtitles `one` (`flagged` for Matroska): with its duration and its encoder
// when the container gives them.
ReportSection text_of(const tal::meta::Stream& one, bool flagged) {
    Filling section{"Text"};

    common_of(section, one, flagged);
    section.add("Format", format_of_codec(one.codec).first);
    section.add("CodecID", one.codec_id);
    section.add("CodecID_Info", codec_id_info(one.codec_id), {});
    lasting_of(section, one, flagged);

    if (one.frames) section.add("ElementCount", std::to_string(*one.frames));

    section.add("Encoded_Library", one.encoder);

    return section.done();
}

// The tags of the sound `one` into `section` as MediaInfo writes them for a file of sound: the
// album, the part, the track (each with its position and total as the tags hold them), the people,
// the label, the genre, the date, the ISRC and whether a cover is there.
void tags_of(Filling& section, const tal::meta::Description& one) {
    const auto position = [&](std::string_view key, std::string_view total_key, std::string_view position_said, std::string_view total_said) {
        const std::string held = tag_raw(one, key);
        const std::string total = tag_raw(one, total_key);
        const std::size_t slash = held.find('/');

        if (!total.empty() || slash == std::string::npos) {
            section.add(position_said, held);
            section.add(total_said, total);
        } else {
            section.add(position_said, held.substr(0, slash));
            section.add(total_said, held.substr(slash + 1));
        }
    };

    gains_of(section, one, "REPLAYGAIN_ALBUM_GAIN", "REPLAYGAIN_ALBUM_PEAK", "Album_ReplayGain_Gain", "Album_ReplayGain_Peak");
    section.add("Album", tag_text(one, "album"));
    section.add("Album_Performer", tag_text(one, "album_artist"));

    if (!tag_raw(one, "DISCNUMBER").empty()) section.add("Part", tag_raw(one, "DISCNUMBER"));
    else position("TPOS", "DISCTOTAL", "Part_Position", "Part_Position_Total");

    section.add("Track", tag_text(one, "title"));

    if (!tag_raw(one, "TRACKNUMBER").empty() && tag_raw(one, "TRACKTOTAL").empty()) section.add("Track_Position", tag_raw(one, "TRACKNUMBER"));
    else if (!tag_raw(one, "TRACKNUMBER").empty()) position("TRACKNUMBER", "TRACKTOTAL", "Track_Position", "Track_Position_Total");
    else position("TRCK", "", "Track_Position", "Track_Position_Total");

    section.add("Performer", tag_text(one, "artist"));
    section.add("Composer", tag_text(one, "composer"));
    section.add("Label", tag_text(one, "label"));
    section.add("Genre", tag_text(one, "genre"));
    section.add("Recorded_Date", tag_text(one, "date"));
    section.add("ISRC", tag_text(one, "isrc"));
    section.add("extra.CATALOGNUMBER", tag_raw(one, "CATALOGNUMBER"));

    if (!one.pictures.empty()) section.add("Cover", "Yes");
}

}

// `bytes` as MediaInfo writes a size: under a KiB in bytes, else in the largest of KiB, MiB, GiB or
// TiB that makes at least one, with three figures and from a hundred on whole and grouped ("1.77
// KiB", "72.0 KiB", "450 MiB", "1 006 KiB").
std::string bytes_reported(std::uint64_t bytes) {
    if (bytes < 1024) return std::to_string(bytes) + " Bytes";

    static const std::array<std::string_view, 4> units{"KiB", "MiB", "GiB", "TiB"};
    double value = static_cast<double>(bytes) / 1024.0;
    std::size_t unit = 0;

    while (value >= 1024.0 && unit + 1 < units.size()) {
        value /= 1024.0;
        ++unit;
    }

    const std::string number = value < 9.995 ? fixed(value, 2) : value < 99.95 ? fixed(value, 1) : grouped(static_cast<std::uint64_t>(std::llround(value)));

    return number + " " + std::string{units[unit]};
}

// `length` as MediaInfo writes a duration: "500 ms", "1 s 21 ms", "5 min 12 s", "2 h 35 min".
std::string time_reported(std::chrono::milliseconds length) {
    const std::int64_t all = length.count();

    if (all < 1000) return std::to_string(all) + " ms";

    if (all < 60'000) return std::to_string(all / 1000) + " s " + std::to_string(all % 1000) + " ms";

    if (all < 3'600'000) return std::to_string(all / 60'000) + " min " + std::to_string(all / 1000 % 60) + " s";

    return std::to_string(all / 3'600'000) + " h " + std::to_string(all / 60'000 % 60) + " min";
}

// `bits` a second as MediaInfo writes a bitrate: under 10 kb/s in b/s; under 100 kb/s with a place;
// under 1 000 kb/s whole, or of a `sound` with a place when that place is all there is ("352.8
// kb/s"); under 10 Mb/s whole in kb/s; above, in Mb/s with a place under 100.
std::string bitrate_reported(std::uint64_t bits, bool sound) {
    if (bits < 10'000) return grouped(bits) + " b/s";

    const double kilo = static_cast<double>(bits) / 1000.0;

    if (bits < 100'000) return fixed(kilo, 1) + " kb/s";

    if (bits < 1'000'000) return sound && bits % 100 == 0 && bits % 1000 != 0 ? fixed(kilo, 1) + " kb/s" : grouped(static_cast<std::uint64_t>(std::llround(kilo))) + " kb/s";

    if (bits < 10'000'000) return grouped(static_cast<std::uint64_t>(std::llround(kilo))) + " kb/s";

    const double mega = kilo / 1000.0;

    return (mega < 99.95 ? fixed(mega, 1) : grouped(static_cast<std::uint64_t>(std::llround(mega)))) + " Mb/s";
}

// `hertz` as MediaInfo writes a sampling rate: under 10 kHz in Hz ("8 000 Hz"), else in kHz with as
// many places as it has, one at least below 100 ("44.1 kHz", "22.05 kHz", "48.0 kHz", "192 kHz").
std::string sampling_reported(std::uint32_t hertz) {
    if (hertz < 10'000) return grouped(hertz) + " Hz";

    if (hertz % 1000 == 0) return std::to_string(hertz / 1000) + (hertz < 100'000 ? ".0" : "") + " kHz";

    std::string made = fixed(hertz / 1000.0, 3);

    while (made.back() == '0') made.pop_back();

    return made + " kHz";
}

// `number` with its thousands parted by spaces, as MediaInfo writes counts ("3 840").
std::string grouped(std::uint64_t number) {
    const std::string digits = std::to_string(number);
    std::string made;

    for (std::size_t at = 0; at < digits.size(); ++at) {
        if (at > 0 && (digits.size() - at) % 3 == 0) made += ' ';

        made += digits[at];
    }

    return made;
}

// The number written in hexadecimal by `hex` (of any length, as a UID of 128 bits) in decimal;
// empty for what is not hexadecimal.
std::string decimal_of(std::string_view hex) {
    std::vector<unsigned> digits{0};

    for (const char one : hex) {
        const int value = one >= '0' && one <= '9' ? one - '0' : one >= 'a' && one <= 'f' ? one - 'a' + 10 : one >= 'A' && one <= 'F' ? one - 'A' + 10 : -1;

        if (value < 0) return {};

        unsigned carry = static_cast<unsigned>(value);

        for (unsigned& digit : digits) {
            const unsigned next = digit * 16 + carry;

            digit = next % 10;
            carry = next / 10;
        }

        for (; carry > 0; carry /= 10) digits.push_back(carry % 10);
    }

    std::string made;

    for (auto at = digits.rbegin(); at != digits.rend(); ++at) made += static_cast<char>('0' + *at);

    return hex.empty() ? std::string{} : made;
}

// The report of `entry` as `one` describes it: General (what the file is, its size, its length and
// bitrate, its title, what wrote it, its attachments; for sound, its tags), then a section for each
// stream (Video, Audio, Text), Image for a photo and Menu for the chapters.
Report report_of(const tal::fs::Entry& entry, const tal::meta::Description& one) {
    Report made{std::string{entry.where.text()}, {}};
    Filling general{"General"};
    const tal::meta::Container* container = one.container ? &*one.container : nullptr;
    const bool flagged = container != nullptr && (container->format == "Matroska" || container->format == "WebM");
    const auto video = std::find_if(one.streams.begin(), one.streams.end(), [](const tal::meta::Stream& stream) { return stream.kind == tal::meta::Stream::Kind::video; });
    const bool has_video = video != one.streams.end();
    const bool sound_only = !has_video && one.streams.size() == 1 && one.streams.front().kind == tal::meta::Stream::Kind::audio;
    std::string format = container != nullptr ? container->format : format_of_type(one.type);
    const std::string name{entry.where.name()};
    const std::size_t dot = name.rfind('.');

    if (format.empty() && sound_only) format = format_of_codec(one.streams.front().codec).first;

    if (container != nullptr && !container->id.empty() && flagged) general.add("UniqueID", decimal_of(container->id) + " (0x" + uppercased(container->id) + ")", decimal_of(container->id));

    general.add("CompleteName", made.where, {});
    general.add("Format", format);

    if (format == "FLAC") general.add("Format_Info", "Free Lossless Audio Codec", {});

    if (container != nullptr && flagged && !container->version.empty()) general.add("Format_Version", "Version " + container->version, container->version);

    if (container != nullptr && container->format == "MPEG-4" && !container->brands.empty()) brands_of(general, container->brands);

    general.add("FileSize", bytes_reported(entry.size), std::to_string(entry.size));

    if (one.properties.duration) {
        const std::chrono::milliseconds length = *one.properties.duration;

        general.add("Duration", time_reported(length), seconds_of(length));

        if (sound_only && one.streams.front().bitrate_mode) {
            const bool constant = *one.streams.front().bitrate_mode == tal::meta::BitrateMode::constant;

            general.add("OverallBitRate_Mode", constant ? "Constant" : "Variable", constant ? "CBR" : "VBR");
        }

        if (length.count() > 0) {
            const std::uint64_t overall = (entry.size * 8000 + static_cast<std::uint64_t>(length.count()) / 2) / static_cast<std::uint64_t>(length.count());

            general.add("OverallBitRate", bitrate_reported(overall, false), std::to_string(overall));
        }
    }

    if (has_video && video->frame_rate && video->frame_rate->denominator > 0) {
        const std::string fps = fixed(static_cast<double>(video->frame_rate->numerator) / video->frame_rate->denominator, 3);

        general.add("FrameRate", fps + " FPS", fps);
    }

    if (has_video) {
        const std::string title = tag_text(one, "title");

        general.add("Title", {}, title, false);
        general.add("Movie", title);
    } else if (!one.streams.empty()) {
        general.add("Title", {}, tag_text(one, "title"), false);
        tags_of(general, one);
    }

    if (container != nullptr && container->made) general.add("Encoded_Date", utc_of(*container->made));

    if (container != nullptr) {
        general.add("Encoded_Application", container->application);
        general.add("Encoded_Library", container->library);
    } else if (sound_only && !one.streams.front().mpeg) {
        general.add("Encoded_Application", tag_raw(one, "ENCODER"));
    }

    if (!one.attachments.empty()) {
        std::string names;

        for (const tal::meta::Attachment& attachment : one.attachments) names += (names.empty() ? "" : " / ") + attachment.name;

        general.add("Attachments", names);
    }

    std::size_t videos = 0;
    std::size_t audios = 0;
    std::size_t texts = 0;

    for (const tal::meta::Stream& stream : one.streams) {
        if (stream.kind == tal::meta::Stream::Kind::video) ++videos;
        else if (stream.kind == tal::meta::Stream::Kind::audio) ++audios;
        else ++texts;
    }

    for (const auto& [key, count] : {std::pair{"VideoCount", videos}, {"AudioCount", audios}, {"TextCount", texts}, {"ImageCount", std::size_t{one.photo ? 1u : 0u}}, {"MenuCount", std::size_t{one.chapters.empty() ? 0u : 1u}}})
        if (count > 0) general.add(key, {}, std::to_string(count), false);

    if (dot != std::string::npos && dot + 1 < name.size()) general.add("FileExtension", {}, tal::text::lowered(name.substr(dot + 1)), false);

    general.add("File_Modified_Date", {}, utc_of(entry.modified), false);
    made.sections.push_back(general.done());

    for (const tal::meta::Stream& stream : one.streams) {
        if (stream.kind == tal::meta::Stream::Kind::video) made.sections.push_back(video_of(stream, entry.size, flagged));
        else if (stream.kind == tal::meta::Stream::Kind::audio) made.sections.push_back(audio_of(stream, entry.size, sound_only ? &one : nullptr, flagged, has_video));
        else made.sections.push_back(text_of(stream, flagged));
    }

    if (one.photo) {
        Filling image{"Image"};

        image.add("Format", format);

        if (one.photo->width > 0) image.add("Width", grouped(one.photo->width) + " pixels", std::to_string(one.photo->width));

        if (one.photo->height > 0) image.add("Height", grouped(one.photo->height) + " pixels", std::to_string(one.photo->height));

        made.sections.push_back(image.done());
    }

    if (!one.chapters.empty()) {
        ReportSection menu{"Menu", 0, {}};

        for (const tal::meta::Chapter& chapter : one.chapters) {
            const std::int64_t at = chapter.start.count();
            char stamp[32];

            (void)std::snprintf(stamp, sizeof stamp, "%02lld:%02lld:%02lld.%03lld", static_cast<long long>(at / 3'600'000), static_cast<long long>(at / 60'000 % 60), static_cast<long long>(at / 1000 % 60),
                                static_cast<long long>(at % 1000));

            const std::string title = chapter.language.empty() || chapter.language == "und" ? chapter.title : chapter.language + ":" + chapter.title;
            std::string moment{stamp};

            std::replace(moment.begin(), moment.end(), ':', '_');
            std::replace(moment.begin(), moment.end(), '.', '_');
            menu.fields.push_back(ReportField{"extra._" + moment, title, title});
        }

        made.sections.push_back(std::move(menu));
    }

    for (const std::string_view kind : {"Video", "Audio", "Text"}) {
        const auto count = std::count_if(made.sections.begin(), made.sections.end(), [kind](const ReportSection& section) { return section.kind == kind; });
        std::size_t order = 0;

        if (count > 1)
            for (ReportSection& section : made.sections)
                if (section.kind == kind) section.order = ++order;
    }

    return made;
}

// The name of the field of `key`: MediaInfo's, or (`own`) in the language of twa; a chapter by
// its moment ("00:00:00.000").
std::string field_name(std::string_view key, bool own) {
    if (key.starts_with("extra._")) {
        std::string moment{key.substr(7)};

        if (moment.size() == 12) {
            moment[2] = ':';
            moment[5] = ':';
            moment[8] = '.';
        }

        return moment;
    }

    const Named* found = named(key);

    if (found == nullptr) return std::string{key};

    return own ? found->own() : std::string{found->name};
}

// The heading of `one`: its kind, with its number among those of its kind when there are several
// ("Audio #2"); in the language of twa when `own`.
std::string section_title(const ReportSection& one, bool own) {
    std::string kind = one.kind;

    if (own) {
        if (one.kind == "General") kind = said::report::sections::general();
        else if (one.kind == "Video") kind = said::report::sections::video();
        else if (one.kind == "Audio") kind = said::report::sections::audio();
        else if (one.kind == "Text") kind = said::report::sections::text();
        else if (one.kind == "Image") kind = said::report::sections::image();
        else if (one.kind == "Menu") kind = said::report::sections::menu();
    }

    return one.order > 0 ? kind + " #" + std::to_string(one.order) : kind;
}

// A line of the text: `name` padded to 41 columns, then ": " and `value`.
std::string report_line(std::string_view name, std::string_view value) {
    std::string made{name};
    const int wide = tal::text::width(name);

    if (wide < 41) made.append(static_cast<std::size_t>(41 - wide), ' ');

    return made + ": " + std::string{value};
}

// The text of `reports` a line each, as MediaInfo writes them one after another: each section its
// heading, its fields and an empty line, and one more after each report; the names MediaInfo's,
// or (`own`) those of twa. A field only the JSON has is not there.
std::vector<ReportLine> report_lines(const std::vector<Report>& reports, bool own) {
    std::vector<ReportLine> made;

    for (std::size_t report = 0; report < reports.size(); ++report) {
        if (report > 0) made.push_back(ReportLine{{}, false, report, 0});

        for (std::size_t section = 0; section < reports[report].sections.size(); ++section) {
            const ReportSection& one = reports[report].sections[section];

            if (section > 0) made.push_back(ReportLine{{}, false, report, section});

            made.push_back(ReportLine{section_title(one, own), true, report, section});

            for (const ReportField& field : one.fields)
                if (!field.text.empty()) made.push_back(ReportLine{report_line(field_name(field.key, own), field.text), false, report, section});
        }
    }

    return made;
}

// The JSON of `reports` in the shape of `mediainfo --Output=JSON`: an object of one report, an
// array of several; in each, the library that made it (twa) and the file with its tracks, each its
// type, its number among its kind when there are several, and its fields by their keys, those of
// "extra" apart.
std::string report_json(const std::vector<Report>& reports) {
    std::vector<tal::json::Value> made;

    for (const Report& report : reports) {
        tal::json::Value library = tal::json::Value::object();
        tal::json::Value media = tal::json::Value::object();
        tal::json::Value tracks = tal::json::Value::array();
        tal::json::Value whole = tal::json::Value::object();

        library.put("name", "twa");
        library.put("version", TWA_VERSION);

        for (const ReportSection& section : report.sections) {
            tal::json::Value track = tal::json::Value::object();
            tal::json::Value extra = tal::json::Value::object();

            track.put("@type", section.kind);

            if (section.order > 0) track.put("@typeorder", std::to_string(section.order));

            for (const ReportField& field : section.fields) {
                const Named* known = named(field.key);

                if (field.raw.empty() || (known != nullptr && !known->json)) continue;

                if (field.key.starts_with("extra.")) extra.put(field.key.substr(6), field.raw);
                else track.put(field.key, field.raw);
            }

            if (extra.size() > 0) track.put("extra", std::move(extra));

            tracks.push(std::move(track));
        }

        media.put("@ref", report.where);
        media.put("track", std::move(tracks));
        whole.put("creatingLibrary", std::move(library));
        whole.put("media", std::move(media));
        made.push_back(std::move(whole));
    }

    if (made.size() == 1) return tal::json::written(made.front(), true);

    tal::json::Value all = tal::json::Value::array();

    for (tal::json::Value& one : made) all.push(std::move(one));

    return tal::json::written(all, true);
}

}
