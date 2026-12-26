#include "origin.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>

#include "mediasaid.hpp"

// Where a film most likely comes from, in the scale the world of releases uses: a disc repacked
// (Remux) or encoded anew (BluRay), a service's file as it gave it (WEB-DL) or encoded anew
// (WEBRip), a broadcast (HDTV), a DVD. Only the streams count, never the name of the file; when
// their signs are too weak or say different things, there is no guess.
namespace twa {

namespace {

using tal::meta::Stream;

// The bitrates of a picture from which on it is as a disc holds it: the services give 1080p at
// about 5 to 10 Mb/s and 2160p at about 15 to 25 Mb/s, Blu-ray discs about 20 to 35 Mb/s and UHD
// Blu-ray discs about 50 to 80 Mb/s.
constexpr std::uint32_t disc_bitrate = 18'000'000;
constexpr std::uint32_t disc_bitrate_uhd = 40'000'000;

// The AC-3 of a Blu-ray disc, 640 kb/s; DVDs, broadcasts and services give 448 kb/s or less.
constexpr std::uint32_t disc_ac3 = 640'000;

// The picture of standard definition at most: that of PAL, the larger of the two.
constexpr std::uint32_t standard_wide = 720;
constexpr std::uint32_t standard_high = 576;

// The picture of a UHD disc or service from: 3840 wide, or as high as no picture of 1080 lines in
// any frame is.
constexpr std::uint32_t uhd_wide = 3200;
constexpr std::uint32_t uhd_high = 1800;

// The most frames between two key frames of a picture cut into segments; x264 and x265 left to
// themselves put 250.
constexpr int most_segment = 200;

// The profiles of Dolby Vision: 5 only the services give, 7 only UHD Blu-ray discs, 8 mostly the
// services.
constexpr std::uint8_t vision_of_services = 5;
constexpr std::uint8_t vision_of_discs = 7;
constexpr std::uint8_t vision_mostly_services = 8;

// What the streams of a film show of where they come from: the picture encoded anew, of MPEG-2,
// interlaced; the sound MP2 of a broadcast; the subtitles drawn of a DVD; what only a disc has (a
// sound without loss, DTS or AC-3 of 640 kb/s apart) and what only a service has (even segments,
// AV1 or VP9 as given); E-AC-3 and AAC, which the services give most; Dolby Vision mostly of the
// services; the bitrate of the picture.
struct Signs {
    bool encoded = false;
    bool mpeg2 = false;
    bool interlaced = false;
    bool broadcast_sound = false;
    bool dvd_words = false;
    bool disc = false;
    bool disc_sound = false;
    bool service = false;
    bool eac3 = false;
    bool aac = false;
    bool service_vision = false;
    std::optional<std::uint32_t> bitrate;
};

// The bitrate of the picture `one`: as given, else from its bytes and length, else from the length
// of the whole `length`; none when nothing tells it.
std::optional<std::uint32_t> picture_bitrate(const Stream& one, std::optional<std::chrono::milliseconds> length) {
    if (one.bitrate) return one.bitrate;

    const std::optional<std::chrono::milliseconds> lasting = one.duration ? one.duration : length;

    if (!one.bytes || !lasting || lasting->count() <= 0) return std::nullopt;

    return static_cast<std::uint32_t>(std::min(8.0 * static_cast<double>(*one.bytes) * 1000.0 / static_cast<double>(lasting->count()), 4e9));
}

// Whether the picture `one` was encoded anew: x264 or x265 left their name or settings in it,
// ffmpeg wrote the encoder it used ("Lavc60.31.102 hevc_nvenc", which it does not write of a
// picture it only copies), or HandBrake wrote the file (`application`).
bool reencoded(const Stream& one, std::string_view application) {
    return one.encoder.starts_with("x264") || one.encoder.starts_with("x265") || one.encoder.starts_with("Lavc") || !one.settings.empty() || application.find("HandBrake") != std::string_view::npos;
}

// Whether the settings of x264 or x265 in the picture `one` cut it into even segments, as streaming
// needs and only the services do: no key frames at the changes of scene, and one every few seconds.
// The quickest preset of x264 leaves the changes of scene out too, but keeps its key frames as far
// apart as ever.
bool segmented(const Stream& one) {
    constexpr std::string_view between = " / ";
    constexpr std::string_view distance = "keyint=";
    bool even = false;
    bool close = false;

    for (std::size_t at = 0; at < one.settings.size();) {
        const std::size_t end = std::min(one.settings.find(between, at), one.settings.size());
        const std::string_view setting = std::string_view{one.settings}.substr(at, end - at);

        if (setting == "scenecut=0") even = true;

        if (setting.starts_with(distance)) {
            int frames = 0;
            const std::string_view said = setting.substr(distance.size());
            const auto [stopped, fault] = std::from_chars(said.data(), said.data() + said.size(), frames);

            close = fault == std::errc{} && stopped == said.data() + said.size() && frames <= most_segment;
        }

        at = end + between.size();
    }

    return even && close;
}

// The signs of `one` with the picture `picture` (`Signs`).
Signs signs_of(const tal::meta::Description& one, const Stream& picture) {
    const std::string application = one.container ? one.container->application : std::string{};
    Signs made;

    const bool even = segmented(picture);

    made.encoded = !even && reencoded(picture, application);
    made.mpeg2 = picture.codec == "mpeg2";
    made.interlaced = picture.scan == tal::meta::Scan::interlaced || picture.scan == tal::meta::Scan::mbaff;
    made.service = even || (!made.encoded && (picture.codec == "av1" || picture.codec == "vp9"));
    made.disc = application.find("MakeMKV") != std::string::npos;
    made.bitrate = picture_bitrate(picture, one.properties.duration);

    if (picture.dolby_vision) {
        made.disc = made.disc || picture.dolby_vision->profile == vision_of_discs;
        made.service = made.service || picture.dolby_vision->profile == vision_of_services;
        made.service_vision = picture.dolby_vision->profile == vision_mostly_services;
    }

    for (const Stream& stream : one.streams) {
        if (stream.kind == Stream::Kind::audio) {
            const bool lossless = stream.lossless.value_or(false) || stream.codec == "truehd" || stream.codec == "pcm" || stream.codec == "flac";

            if (lossless || stream.codec == "dts" || (stream.codec == "ac3" && stream.bitrate && *stream.bitrate >= disc_ac3)) made.disc_sound = true;

            if (stream.codec == "eac3") made.eac3 = true;

            if (stream.codec == "aac") made.aac = true;

            if (stream.codec == "mp2") made.broadcast_sound = true;
        } else if (stream.kind == Stream::Kind::subtitle) {
            if (stream.codec == "pgs") made.disc = true;

            if (stream.codec == "vobsub") made.dvd_words = true;

            if (stream.codec == "webvtt" || stream.codec == "ttml") made.service = true;
        }
    }

    return made;
}

// A film of standard definition: a DVD's MPEG-2 or its subtitles drawn, or encoded anew from a DVD
// (its picture anamorphic or 720 wide); a service's when it was not encoded anew and sounds as
// services do.
std::optional<Origin> standard_origin(const Stream& picture, const Signs& signs) {
    if (signs.mpeg2 || signs.dvd_words) return Origin::dvd;

    if (signs.encoded) {
        const bool anamorphic = picture.aspect && picture.width && picture.height && static_cast<std::uint64_t>(picture.aspect->numerator) * *picture.height != static_cast<std::uint64_t>(picture.aspect->denominator) * *picture.width;

        return anamorphic || picture.width == standard_wide ? std::optional<Origin>{Origin::dvd} : std::nullopt;
    }

    if ((signs.service || signs.eac3 || signs.aac) && !signs.disc && !signs.disc_sound) return Origin::web_dl;

    return std::nullopt;
}

}

// Where the film `one` most likely comes from, by its streams; none without a picture, or when the
// signs are too weak or say different things. In order: a picture of standard definition is a
// DVD's or a service's (`standard_origin`); one interlaced, of MPEG-2 or with the sound MP2 is a
// broadcast's; one encoded anew is from a disc when its sound or subtitles are a disc's, from a
// service when its sound is E-AC-3 or its subtitles a service's (AAC and the rest anyone encodes);
// one not encoded anew is a disc repacked by the signs of a disc or its bitrate, a service's by
// the signs of a service or a lower bitrate, or by its sound and Dolby Vision when the bitrate is
// not known.
std::optional<Origin> origin_of(const tal::meta::Description& one) {
    const Stream* picture = picture_of(one);

    if (picture == nullptr || !picture->width || !picture->height) return std::nullopt;

    const Signs signs = signs_of(one, *picture);

    if (*picture->width <= standard_wide && *picture->height <= standard_high) return standard_origin(*picture, signs);

    if (signs.interlaced || signs.mpeg2 || signs.broadcast_sound) return Origin::hdtv;

    if (signs.encoded) {
        const bool disc = signs.disc || signs.disc_sound;
        const bool service = signs.service || signs.eac3;

        if (disc == service) return std::nullopt;

        return disc ? Origin::bluray : Origin::web_rip;
    }

    const bool disc = signs.disc || signs.disc_sound;

    if (disc && signs.service) return std::nullopt;

    if (disc) return Origin::remux;

    if (signs.service) return Origin::web_dl;

    const bool service = signs.eac3 || signs.aac || signs.service_vision;

    if (signs.bitrate) {
        const bool uhd = *picture->width >= uhd_wide || *picture->height >= uhd_high;

        if (*signs.bitrate < (uhd ? disc_bitrate_uhd : disc_bitrate)) return Origin::web_dl;

        return service ? std::nullopt : std::optional<Origin>{Origin::remux};
    }

    return service ? std::optional<Origin>{Origin::web_dl} : std::nullopt;
}

// The name of `one` as the world of releases says it.
std::string_view origin_named(Origin one) {
    switch (one) {
        case Origin::remux: return "Remux";
        case Origin::bluray: return "BluRay";
        case Origin::web_dl: return "WEB-DL";
        case Origin::web_rip: return "WEBRip";
        case Origin::hdtv: return "HDTV";
        case Origin::dvd: return "DVD";
    }

    return {};
}

}
