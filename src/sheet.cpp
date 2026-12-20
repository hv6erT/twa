#include "sheet.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <numeric>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>

#include "tal/text.hpp"

#include "countrynames.hpp"
#include "info.hpp"
#include "languagenames.hpp"
#include "mediasaid.hpp"
#include "music.hpp"
#include "nfo.hpp"
#include "options.hpp"
#include "origin.hpp"
#include "photos.hpp"
#include "report.hpp"
#include "said.hpp"
#include "shelving.hpp"
#include "soundtags.hpp"

// The sheet of the card of properties: what an entry and its media are, in sections (General,
// Video, Audio, Subtitles, Chapters, Attachments of a film; Tags and Sound of a sound; Photo;
// Document; the description of an item of a library, the item, its seasons and its numbers at the
// sources; the file on the disk), each of groups of rows, and a head that sums the entry up. The
// rows say each value with an aside of its finer detail, the value as it is edited, and what kind
// of value it is: read only, a text, a flag, a choice, a number, a date, or an action that Enter
// takes; a value that could change but not now says why. Several entries make one sheet, each
// value theirs when they share it, else what each holds.
namespace twa {

namespace {

using tal::meta::Stream;

// The parts of `parts` that are not empty, joined by " · ".
std::string dotted(const std::vector<std::string>& parts) {
    std::string made;

    for (const std::string& one : parts)
        if (!one.empty()) made += (made.empty() ? "" : " · ") + one;

    return made;
}

// A length of time with its milliseconds, h:mm:ss.mmm (m:ss.mmm under an hour).
std::string clocked_exactly(std::chrono::milliseconds length) {
    char thousandths[8] = {};

    (void)std::snprintf(thousandths, sizeof thousandths, ".%03lld", static_cast<long long>(length.count() % 1000));

    return clocked(length) + thousandths;
}

// A length of time in seconds, to three places.
std::string seconds_said(std::chrono::milliseconds length) { return said::sheet::seconds(tal::text::number(static_cast<double>(length.count()) / 1000.0, 3)); }

// A size in its short form, and in bytes.
std::pair<std::string, std::string> sized(std::uint64_t bytes) { return {tal::text::size(bytes), said::sheet::bytes(tal::text::number(static_cast<double>(bytes), 0))}; }

// "yes" or "no".
std::string flag_said(bool on) { return on ? said::info::yes() : said::info::no(); }

// A flag as it is edited: "1" or "0".
std::string flag_raw(bool on) { return on ? "1" : "0"; }

// Every language as a choice: its code of ISO 639-2 and its name with it (`language_named`).
std::vector<SheetChoice> language_choices() {
    std::vector<SheetChoice> made;

    for (const LanguageName& one : language_names()) made.push_back(SheetChoice{one.code, language_named(one.code)});

    return made;
}

// The language of a stream: its BCP 47 tag or code as the file gives it, "und" (undetermined)
// when it gives none.
std::string language_said(const Stream& one) { return one.language.empty() ? std::string{"und"} : one.language; }

// What kind of code the language of a stream is: one of three letters, or none, is of ISO 639-2;
// any other (two letters, or with subtags) a tag of BCP 47.
std::string language_kind(const Stream& one) { return one.language.empty() || (one.language.size() == 3 && one.language.find('-') == std::string::npos) ? "ISO 639-2" : "BCP 47"; }

// The codec of a sound as it is sold (Dolby TrueHD with Dolby Atmos), else as it is named
// (`codec_named`) with its profile.
std::string sound_named(const Stream& one) { return one.commercial.empty() ? codec_named(one.codec) + (one.profile.empty() ? "" : " " + one.profile) : one.commercial; }

// The codec of a sound in a word or two, as the head and the titles of groups show it: TrueHD,
// TrueHD Atmos, DTS-HD MA, AAC LC.
std::string sound_short(const Stream& one) {
    std::string made = codec_short(one.codec);

    if (one.commercial.find("Master Audio") != std::string::npos) made = "DTS-HD MA";
    else if (one.commercial.find("DTS:X") != std::string::npos) made = "DTS:X";

    if (one.commercial.find("Atmos") != std::string::npos) made += " Atmos";
    else if (one.commercial.empty() && !one.profile.empty()) made += " " + one.profile;

    return made;
}

// The letters of a code of a language in capitals, as the head shows them (PL, EN).
std::string capitals(std::string code) {
    for (char& one : code)
        if (one >= 'a' && one <= 'z') one = static_cast<char>(one - 'a' + 'A');

    return code;
}

// The title of the group of the `number`th track of the section `section`, with what tells it
// apart after it.
std::string numbered(const std::string& section, std::size_t number, const std::string& rest) { return section + " #" + std::to_string(number) + (rest.empty() ? "" : " · " + rest); }

// The HDR of a picture in a word: Dolby Vision with its profile and the compatibility of its base
// layer (8.1), HDR10, HLG; empty for SDR.
std::string hdr_named(const Stream& one) {
    if (one.dolby_vision) return "Dolby Vision " + std::to_string(one.dolby_vision->profile) + (one.dolby_vision->compatibility != 0 ? "." + std::to_string(one.dolby_vision->compatibility) : std::string{});

    if (one.transfer == tal::meta::Transfer::pq) return "HDR10";

    if (one.transfer == tal::meta::Transfer::hlg) return "HLG";

    return {};
}

// The standard of the transfer of an HDR picture: SMPTE ST 2084 for PQ, ARIB STD-B67 for HLG;
// empty for another.
std::string transfer_standard(const Stream& one) {
    if (one.transfer == tal::meta::Transfer::pq) return "SMPTE ST 2084 (PQ)";

    if (one.transfer == tal::meta::Transfer::hlg) return "ARIB STD-B67 (HLG)";

    return {};
}

// The rows of the flags of a track: on by default, forced (not for a picture), for the hard of
// hearing and a commentary (for sound and subtitles); each as the file sets it, off when it says
// nothing.
void add_flag_rows(std::vector<SheetRow>& rows, const std::string& key, const Stream& one) {
    rows.push_back(SheetRow{key + ".default", said::sheet::names::by_default(), flag_said(one.by_default.value_or(false)), {}, RowKind::flag, flag_raw(one.by_default.value_or(false))});

    if (one.kind == Stream::Kind::video) return;

    rows.push_back(SheetRow{key + ".forced", said::sheet::names::forced(), flag_said(one.forced.value_or(false)), {}, RowKind::flag, flag_raw(one.forced.value_or(false))});
    rows.push_back(SheetRow{key + ".hearing", said::sheet::names::hearing(), flag_said(one.hearing_impaired.value_or(false)), {}, RowKind::flag, flag_raw(one.hearing_impaired.value_or(false))});
    rows.push_back(SheetRow{key + ".commentary", said::sheet::names::commentary(), flag_said(one.commentary.value_or(false)), {}, RowKind::flag, flag_raw(one.commentary.value_or(false))});
}

// The rows of the name (a text) and the language of a track, the language by its name with its
// code (a choice of every language), the kind of its code beside it.
void add_name_rows(std::vector<SheetRow>& rows, const std::string& key, const Stream& one) {
    rows.push_back(SheetRow{key + ".name", said::sheet::names::track_name(), one.name, {}, RowKind::text});
    rows.push_back(SheetRow{key + ".language", said::sheet::names::language(), language_named(language_said(one)), language_kind(one), RowKind::choice, language_said(one), language_choices()});
}

// The bitrate of a track, beside it the mode of its bitrate, its peak, and its bytes with their
// share of the file of `whole` bytes.
SheetRow bitrate_row(const std::string& key, const Stream& one, std::uint64_t whole) {
    std::string aside;

    if (one.bitrate_mode) aside = *one.bitrate_mode == tal::meta::BitrateMode::constant ? said::info::constant() : said::info::varying();

    if (one.peak_bitrate) aside = dotted({aside, said::info::peak(bitrate_said(*one.peak_bitrate))});

    if (one.bytes) {
        const std::string share = whole == 0 ? std::string{} : said::sheet::share(tal::text::number(std::round(static_cast<double>(*one.bytes) * 100.0 / static_cast<double>(whole)), 0));

        aside = dotted({aside, tal::text::size(*one.bytes), share});
    }

    return SheetRow{key + ".bitrate", said::info::names::bitrate(), one.bitrate ? bitrate_said(*one.bitrate) : std::string{}, aside, RowKind::read};
}

// The size of a picture with the aspect of the picture and of its pixels beside it (the pixels'
// from the picture's and the size); none without a size.
SheetRow size_row(const std::string& key, const Stream& one) {
    if (!one.width || !one.height || *one.width == 0 || *one.height == 0) return SheetRow{key + ".size", said::sheet::names::resolution(), {}, {}, RowKind::read};

    std::string aside;

    if (one.aspect && one.aspect->denominator != 0) {
        const std::uint64_t across = std::uint64_t{one.aspect->numerator} * *one.height;
        const std::uint64_t down = std::uint64_t{one.aspect->denominator} * *one.width;
        const std::uint64_t common = std::gcd(across, down);
        const std::string pixel = common == 0 ? std::string{"1:1"} : std::to_string(across / common) + ":" + std::to_string(down / common);

        aside = said::sheet::aspects(aspect_said(*one.aspect), pixel);
    }

    return SheetRow{key + ".size", said::sheet::names::resolution(), said::info::pixels(std::to_string(*one.width), std::to_string(*one.height)), aside, RowKind::read};
}

// The frames of a picture: the rate, with its fraction when it is not whole, whether it is
// constant and how many frames there are beside it.
SheetRow frames_row(const std::string& key, const Stream& one) {
    std::string value;
    std::vector<std::string> aside;

    if (one.frame_rate && one.frame_rate->denominator != 0) {
        const tal::meta::Ratio& rate = *one.frame_rate;

        value = said::info::frame_rate(tal::text::number(static_cast<double>(rate.numerator) / rate.denominator, rate.denominator == 1 ? 0 : 3));

        if (rate.denominator != 1) aside.push_back(std::to_string(rate.numerator) + "/" + std::to_string(rate.denominator));
    }

    if (one.constant_rate) aside.push_back(*one.constant_rate ? said::info::constant() : said::info::varying());

    if (one.frames) aside.push_back(said::info::frames_count(*one.frames, tal::text::number(static_cast<double>(*one.frames), 0)));

    return SheetRow{key + ".frames", said::info::names::frames(), value, dotted(aside), RowKind::read};
}

// The length of a track `one`, as exactly as the card says lengths, with its seconds beside it.
SheetRow lasting_row(const std::string& key, const Stream& one) {
    return SheetRow{key + ".duration", said::info::names::duration(), one.duration ? clocked_exactly(*one.duration) : std::string{}, one.duration ? seconds_said(*one.duration) : std::string{}, RowKind::read};
}

// The scan of a picture in words: progressive, interlaced, MBAFF; nothing when it is not known.
std::string scan_said(const Stream& one) {
    if (!one.scan) return {};

    switch (*one.scan) {
        case tal::meta::Scan::progressive: return said::sheet::scans::progressive();
        case tal::meta::Scan::interlaced: return said::sheet::scans::interlaced();
        case tal::meta::Scan::mbaff: return said::sheet::scans::mbaff();
    }

    return {};
}

// The coding of a picture of H.264: its entropy coding (CABAC or CAVLC), its frames of reference.
std::string coding_said(const Stream& one) {
    return dotted({one.cabac ? (*one.cabac ? "CABAC" : "CAVLC") : std::string{}, one.references ? said::sheet::references(*one.references, std::to_string(*one.references)) : std::string{}});
}

// The group of a picture, the `number`th: its codec (with its id in the file), profile, coding
// (`coding_said`), length, size and aspects, frames, scan, depth and sampling of colours (YUV or
// RGB), HDR (with the standard of its transfer; the mastering display and the light levels in rows
// of their own when it is HDR), colours (the transfer of SDR and the matrix beside them), bitrate
// (its share of the file of `whole` bytes), encoder, name, language and flag.
SheetGroup picture_group(const Stream& one, std::size_t number, std::uint64_t whole) {
    const std::string key = "video" + std::to_string(number);
    SheetGroup made{numbered(said::sheet::sections::video(), number, dotted({codec_short(one.codec), hdr_named(one)})), {}};
    std::vector<SheetRow>& rows = made.rows;
    const std::optional<tal::meta::Colour>& colour = one.colour;
    const bool hdr = one.transfer == tal::meta::Transfer::pq || one.transfer == tal::meta::Transfer::hlg || one.dolby_vision || (colour && colour->mastering);
    std::string profile = one.profile;

    for (std::size_t at = profile.find('@'); at != std::string::npos; at = profile.find('@', at + 3)) profile.replace(at, 1, " @ ");

    std::string hdr_value = hdr_named(one);
    std::string hdr_aside = transfer_standard(one);

    if (one.dolby_vision) {
        constexpr std::string_view apart = " · ";
        const std::string whole_said = vision_said(*one.dolby_vision);
        const std::size_t cut = whole_said.find(apart);

        if (one.transfer == tal::meta::Transfer::pq) hdr_value += " · HDR10";

        hdr_aside = dotted({cut == std::string::npos ? std::string{} : whole_said.substr(cut + apart.size()), hdr_aside});
    }

    std::string colours;
    std::string colours_aside;

    if (colour) {
        colours = dotted({colour->primaries ? primaries_named(*colour->primaries) : std::string{}, colour->full_range ? (*colour->full_range ? said::info::range_full() : said::info::range_limited()) : std::string{}});
        colours_aside = dotted({colour->transfer && !hdr ? transfer_named(*colour->transfer) : std::string{}, colour->matrix && !matrix_named(*colour->matrix).empty() ? said::sheet::matrix(matrix_named(*colour->matrix)) : std::string{}});
    }

    const std::string sampled = colour && colour->matrix && *colour->matrix == 0 ? "RGB" : !one.chroma.empty() ? "YUV" : std::string{};

    rows.push_back(SheetRow{key + ".codec", said::sheet::names::codec(), codec_named(one.codec), one.codec_id, RowKind::read});
    rows.push_back(SheetRow{key + ".profile", said::info::names::profile(), profile, {}, RowKind::read});
    rows.push_back(SheetRow{key + ".coding", said::sheet::names::coding(), coding_said(one), {}, RowKind::read});
    rows.push_back(lasting_row(key, one));
    rows.push_back(size_row(key, one));
    rows.push_back(frames_row(key, one));
    rows.push_back(SheetRow{key + ".scan", said::sheet::names::scan(), scan_said(one), {}, RowKind::read});
    rows.push_back(SheetRow{key + ".depth", said::sheet::names::depth(), dotted({one.depth ? said::info::bits(std::to_string(*one.depth)) : std::string{}, one.chroma}), sampled, RowKind::read});
    rows.push_back(SheetRow{key + ".hdr", said::info::names::hdr(), hdr_value, hdr_aside, RowKind::read});
    rows.push_back(SheetRow{key + ".colours", said::info::names::colours(), colours, colours_aside, RowKind::read});

    if (hdr) {
        std::string display;

        if (colour && colour->mastering) {
            const tal::meta::Mastering& shown = *colour->mastering;
            const std::string luminance = said::sheet::luminance(tal::text::number(shown.darkest, shown.darkest < 1 ? 4 : 0), tal::text::number(shown.brightest, 0));
            const std::optional<std::string> named_primaries = display_named(shown);

            display = named_primaries ? *named_primaries + " · " + luminance : luminance;
        }

        const std::string light = colour && colour->brightest_content && colour->brightest_frame ? said::sheet::light(std::to_string(*colour->brightest_content), std::to_string(*colour->brightest_frame)) : std::string{};

        rows.push_back(SheetRow{key + ".mastering", said::sheet::names::mastering(), display, display.empty() ? std::string{} : "SMPTE ST 2086", RowKind::read});
        rows.push_back(SheetRow{key + ".light", said::sheet::names::light(), light, light.empty() ? std::string{} : "CTA-861.3", RowKind::read});
    }

    rows.push_back(bitrate_row(key, one, whole));
    rows.push_back(SheetRow{key + ".encoder", said::info::names::encoder(), one.encoder, one.settings, RowKind::read});
    add_name_rows(rows, key, one);
    add_flag_rows(rows, key, one);

    return made;
}

// The group of a sound, the `number`th: its codec (with its id in the file, and whether it is
// lossless), channels (with how many and the layout), sampling, length, bitrate (its share of the
// file of `whole` bytes), delay, encoder, name, language and flags.
SheetGroup sound_group(const Stream& one, std::size_t number, std::uint64_t whole) {
    const std::string key = "audio" + std::to_string(number);
    const std::string layout = one.channels ? channelled(*one.channels) : std::string{};
    SheetGroup made{numbered(said::sheet::sections::audio(), number, dotted({language_said(one), sound_short(one) + (layout.empty() ? "" : " " + layout)})), {}};
    std::vector<SheetRow>& rows = made.rows;
    std::string sampling;
    std::string channels = layout;

    if (one.channels && *one.channels > 2) channels = dotted({layout, said::sheet::channels(*one.channels, std::to_string(*one.channels))});

    if (one.rate) sampling = said::info::kilohertz(tal::text::number(*one.rate / 1000.0, *one.rate % 1000 == 0 ? 0 : 1));

    if (one.depth) sampling = dotted({sampling, said::info::bits(std::to_string(*one.depth))});

    rows.push_back(SheetRow{key + ".codec", said::sheet::names::codec(), sound_named(one), dotted({one.codec_id, one.lossless.value_or(false) ? said::info::lossless() : std::string{}}), RowKind::read});
    rows.push_back(SheetRow{key + ".channels", said::info::names::channels(), channels, one.layout, RowKind::read});
    rows.push_back(SheetRow{key + ".sampling", said::info::names::sampling(), sampling, {}, RowKind::read});
    rows.push_back(lasting_row(key, one));
    rows.push_back(bitrate_row(key, one, whole));
    rows.push_back(SheetRow{key + ".delay", said::sheet::names::delay(), one.delay ? said::sheet::milliseconds(std::to_string(one.delay->count())) : std::string{}, said::sheet::after_picture(), RowKind::read});
    rows.push_back(SheetRow{key + ".encoder", said::info::names::encoder(), one.encoder, one.settings, RowKind::read});
    add_name_rows(rows, key, one);
    add_flag_rows(rows, key, one);

    return made;
}

// The group of subtitles, the `number`th: their format (with its id in the file and the count of
// their entries), length, name, language and flags.
SheetGroup words_group(const Stream& one, std::size_t number) {
    const std::string key = "subtitles" + std::to_string(number);
    SheetGroup made{numbered(said::sheet::sections::subtitles(), number, dotted({language_said(one), codec_short(one.codec)})), {}};
    std::vector<SheetRow>& rows = made.rows;
    const std::string entries = one.frames ? said::info::entries(*one.frames, tal::text::number(static_cast<double>(*one.frames), 0)) : std::string{};

    rows.push_back(SheetRow{key + ".format", said::sheet::names::format(), codec_named(one.codec), dotted({one.codec_id, entries}), RowKind::read});
    rows.push_back(lasting_row(key, one));
    add_name_rows(rows, key, one);
    add_flag_rows(rows, key, one);

    return made;
}

// The section General: the container with its version and its brands (the major one, the compatible
// ones after it), the title of the file (a text), the length, size and overall bitrate, where a
// film most likely comes from (`origin_of`, hedged; "—" when it cannot be told), when and by what it
// was written, its id.
SheetSection general_section(const tal::fs::Entry& entry, const tal::meta::Description& one) {
    SheetGroup group{said::sheet::groups::container(), {}};
    std::vector<SheetRow>& rows = group.rows;
    const tal::meta::Container container = one.container.value_or(tal::meta::Container{});
    const std::optional<std::chrono::milliseconds> length = one.properties.duration;
    const auto [brief, bytes] = sized(entry.size);
    std::string bitrate;

    if (one.properties.bitrate) bitrate = bitrate_said(*one.properties.bitrate);
    else if (length && length->count() > 0) bitrate = bitrate_said(static_cast<std::uint32_t>(std::min(8.0 * static_cast<double>(entry.size) * 1000.0 / static_cast<double>(length->count()), 4e9)));

    const std::string application = container.application.empty() ? container.library : container.application;

    std::string brands;

    for (std::size_t at = 1; at < container.brands.size(); ++at) brands += (brands.empty() ? "" : "/") + container.brands[at];

    if (!container.brands.empty()) brands = container.brands.front() + (brands.empty() ? std::string{} : " (" + brands + ")");

    rows.push_back(SheetRow{"general.format", said::info::names::container(), container.version.empty() ? container.format : said::info::versioned(container.format, container.version), one.type, RowKind::read});
    rows.push_back(SheetRow{"general.brands", said::sheet::names::brands(), brands, {}, RowKind::read});
    rows.push_back(SheetRow{"general.title", said::info::names::title(), tagged(one, {"title"}), {}, RowKind::text, tagged(one, {"title"})});
    rows.push_back(SheetRow{"general.duration", said::info::names::duration(), length ? clocked_exactly(*length) : std::string{}, length ? seconds_said(*length) : std::string{}, RowKind::read, length ? std::to_string(length->count()) : std::string{}});
    rows.push_back(SheetRow{"general.size", said::info::names::size(), brief, bytes, RowKind::read});
    rows.push_back(SheetRow{"general.bitrate", said::info::names::bitrate(), bitrate, bitrate.empty() ? std::string{} : said::sheet::overall(), RowKind::read});

    if (picture_of(one) != nullptr) {
        const std::optional<Origin> origin = origin_of(one);
        SheetRow& said_origin = rows.emplace_back(SheetRow{"general.origin", said::origin::name(), origin ? std::string{origin_named(*origin)} : std::string{}, {}, RowKind::read});

        if (origin) said_origin.hedge = said::origin::probably();
    }

    rows.push_back(SheetRow{"general.encoded", said::info::names::encoded(), container.made ? tal::text::date(*container.made, tal::text::Style::stamp) : std::string{}, {}, RowKind::read});
    rows.push_back(SheetRow{"general.application", said::info::names::application(), application, container.library == application ? std::string{} : container.library, RowKind::read});
    rows.push_back(SheetRow{"general.id", said::sheet::names::id(), container.id, {}, RowKind::read});

    return SheetSection{"general", said::sheet::sections::general(), {std::move(group)}};
}

// The sections of the tracks of a file of `whole` bytes: one group for each picture, sound and
// subtitles, numbered among those of their kind; a kind without a track has no section.
std::vector<SheetSection> track_sections(const tal::meta::Description& one, std::uint64_t whole) {
    SheetSection pictures{"video", said::sheet::sections::video(), {}};
    SheetSection sounds{"audio", said::sheet::sections::audio(), {}};
    SheetSection words{"subtitles", said::sheet::sections::subtitles(), {}};

    for (const Stream& stream : one.streams) {
        switch (stream.kind) {
            case Stream::Kind::video: pictures.groups.push_back(picture_group(stream, pictures.groups.size() + 1, whole)); break;
            case Stream::Kind::audio: sounds.groups.push_back(sound_group(stream, sounds.groups.size() + 1, whole)); break;
            case Stream::Kind::subtitle: words.groups.push_back(words_group(stream, words.groups.size() + 1)); break;
        }
    }

    std::vector<SheetSection> made;

    for (SheetSection* section : {&pictures, &sounds, &words})
        if (!section->groups.empty()) made.push_back(std::move(*section));

    return made;
}

// The section of the chapters: each one numbered with its start, its title a text, its language
// beside it.
SheetSection chapters_section(const tal::meta::Description& one) {
    SheetGroup group{said::sheet::groups::chapters(std::to_string(one.chapters.size())), {}};

    for (std::size_t at = 0; at < one.chapters.size(); ++at) {
        const tal::meta::Chapter& chapter = one.chapters[at];
        char number[24] = {};

        (void)std::snprintf(number, sizeof number, "%02zu", at + 1);
        group.rows.push_back(SheetRow{"chapter" + std::to_string(at + 1), std::string{number} + " · " + clocked_exactly(chapter.start), chapter.title, chapter.language, RowKind::text, chapter.title});
    }

    return SheetSection{"chapters", said::sheet::sections::chapters(), {std::move(group)}};
}

// The section of the attachments: each one by its name, its type, its size and what it says of
// itself.
SheetSection attachments_section(const tal::meta::Description& one) {
    SheetGroup group{said::sheet::groups::attachments(std::to_string(one.attachments.size())), {}};

    for (std::size_t at = 0; at < one.attachments.size(); ++at) {
        const tal::meta::Attachment& attached = one.attachments[at];

        group.rows.push_back(SheetRow{"attachment" + std::to_string(at + 1), attached.name, attached.type, dotted({tal::text::size(attached.size), attached.description}), RowKind::read});
    }

    return SheetSection{"attachments", said::sheet::sections::attachments(), {std::move(group)}};
}

// Whether `one` is a folder, or a link to one.
bool foldered(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// Whether the content of `one` cannot be written: it is read only, or its owner may not write it.
bool unwritable(const tal::fs::Entry& one) { return one.attributes.readonly || (one.rights && (*one.rights & 0200U) == 0); }

// Whether `one` is a sound whose tags tal writes: MP3 (also known by its tag of ID3v2 alone), FLAC,
// Ogg and MP4.
bool tags_written(const tal::meta::Description& one) {
    const std::string_view type = one.type;

    if (type == "audio/mpeg" || type == "audio/flac" || type == "audio/ogg" || type == "application/ogg" || type == "audio/mp4") return true;

    return type.empty() && std::any_of(one.fields.begin(), one.fields.end(), [](const tal::meta::Field& field) { return field.scheme == tal::meta::Scheme::id3v2; });
}

// Whether a description is of a Matroska or WebM file, whose headers change in place.
bool matroska(const tal::meta::Description& one) { return one.container && (one.container->format == "Matroska" || one.container->format == "WebM"); }

// `reason` given to every row of `section` that changes, so that it does not change now.
void lock_all(SheetSection& section, const std::string& reason) {
    for (SheetGroup& group : section.groups)
        for (SheetRow& row : group.rows)
            if (row.kind != RowKind::read && row.locked.empty()) row.locked = reason;
}

// A moment as the rows say it, to the second.
std::string stamp(std::chrono::system_clock::time_point when) { return tal::text::date(when, tal::text::Style::stamp); }

// A track and its count, "1/21", or the track alone; empty without one.
std::string counted(std::optional<int> one, std::optional<int> of) {
    if (!one) return {};

    return of ? std::to_string(*one) + "/" + std::to_string(*of) : std::to_string(*one);
}

// The rights `rights` as the row says them: rwxr-xr-x (755).
std::string rights_said(std::uint16_t rights) {
    char octal[8] = {};

    (void)std::snprintf(octal, sizeof octal, "%03o", static_cast<unsigned>(rights & 0777U));

    return said::info::rights_value(rights_text(rights), octal);
}

// The rights `rights` in three octal digits, as they are edited.
std::string octal_said(std::uint16_t rights) {
    char octal[8] = {};

    (void)std::snprintf(octal, sizeof octal, "%03o", static_cast<unsigned>(rights & 0777U));

    return octal;
}

// The orientations of EXIF as choices, 1 to 8, each by its words.
std::vector<SheetChoice> orientations() {
    std::vector<SheetChoice> made;

    for (std::uint8_t one = 1; one <= 8; ++one) made.push_back(SheetChoice{std::to_string(one), turned_text(one)});

    return made;
}

// Where the entry of `source` is known to be: for one of the system's trash, where it was before it
// was thrown away (the trash keeps it under a name of its own, as $R… on Windows); else where it
// is.
tal::Path known_place(const SheetSource& source) { return source.binned != nullptr ? source.binned->trashed.from : source.entry.where; }

// The section of the file on the disk of `source`, in groups: the file (its name, a text for one
// entry; its folder, kind with the type its content tells, size with its bytes, the target of a
// link), its days (the last change a date, the birth where it is known, and for an entry of the
// trash when it was thrown away) and its rights (three octal digits) or else its attributes
// (flags). An entry of the trash is named and placed as it was before (`known_place`).
SheetSection file_section(const SheetSource& source) {
    const tal::fs::Entry& entry = source.entry;
    const tal::meta::Description* described = source.described;
    const tal::Path place = known_place(source);
    SheetGroup file{said::sheet::groups::file(), {}};
    SheetGroup days{said::sheet::groups::dates(), {}};
    SheetGroup rights{entry.rights ? said::sheet::groups::rights() : said::sheet::groups::attributes(), {}};
    const std::string name = place.name().empty() ? place.text() : std::string{place.name()};

    file.rows.push_back(SheetRow{"file.name", said::info::names::name(), name, {}, RowKind::text, name});
    file.rows.push_back(SheetRow{"file.where", said::info::names::where(), place.parent().text(), {}, RowKind::read});
    file.rows.push_back(SheetRow{"file.kind", said::info::names::kind(), kind_of(entry), described != nullptr ? described->type : std::string{}, RowKind::read});

    if (!foldered(entry)) {
        const auto [brief, bytes] = sized(entry.size);

        file.rows.push_back(SheetRow{"file.size", said::info::names::size(), brief, bytes, RowKind::read, std::to_string(entry.size)});
    }

    if (entry.target) file.rows.push_back(SheetRow{"file.target", said::info::names::target(), entry.target->text(), {}, RowKind::read});

    days.rows.push_back(SheetRow{"file.modified", said::info::names::modified(), stamp(entry.modified), {}, RowKind::date, stamp(entry.modified)});

    if (entry.created) days.rows.push_back(SheetRow{"file.created", said::info::names::created(), stamp(*entry.created), {}, RowKind::read});

    if (source.binned != nullptr && source.binned->thrown != std::chrono::system_clock::time_point{})
        days.rows.push_back(SheetRow{"file.thrown", said::folder::thrown(), stamp(source.binned->thrown), {}, RowKind::read});

    if (entry.rights) {
        rights.rows.push_back(SheetRow{"file.rights", said::info::names::rights(), rights_said(*entry.rights), {}, RowKind::number, octal_said(*entry.rights)});
    } else {
        rights.rows.push_back(SheetRow{"file.readonly", said::info::names::readonly(), flag_said(entry.attributes.readonly), {}, RowKind::flag, flag_raw(entry.attributes.readonly)});
        rights.rows.push_back(SheetRow{"file.hidden", said::info::names::hidden(), flag_said(entry.attributes.hidden), {}, RowKind::flag, flag_raw(entry.attributes.hidden)});
        rights.rows.push_back(SheetRow{"file.system", said::info::names::system(), flag_said(entry.attributes.system), {}, RowKind::flag, flag_raw(entry.attributes.system)});
    }

    return SheetSection{"file", said::sheet::sections::file(), {std::move(file), std::move(days), std::move(rights)}};
}

// The section of a photo: its size, camera and place (read), the moment it was taken (a date), its
// orientation (a choice of the eight of EXIF), rating (a number 0 to 5, as stars), caption,
// keywords, author and copyright (texts).
SheetSection photo_section(const tal::meta::Description& one) {
    SheetGroup group{said::sheet::groups::photo(), {}};
    const tal::meta::Photo& photo = *one.photo;
    const auto text = [&one](PhotoField field) { return photo_text(one, field).value_or(std::string{}); };
    const std::string taken = taken_stamp(photo.taken).value_or(std::string{});
    const std::string camera = photo.model.starts_with(photo.make) || photo.make.empty() ? photo.model : photo.model.empty() ? photo.make : photo.make + " " + photo.model;
    const std::optional<std::int64_t> rating = photo_rating(one);
    std::string place;

    if (photo.place)
        place = said::info::spot(tal::text::number(std::abs(photo.place->latitude), 4), photo.place->latitude < 0 ? "S" : "N", tal::text::number(std::abs(photo.place->longitude), 4),
                                 photo.place->longitude < 0 ? "W" : "E");

    group.rows.push_back(SheetRow{"photo.dimensions", said::info::names::dimensions(), photo.width > 0 ? said::info::pixels(std::to_string(photo.width), std::to_string(photo.height)) : std::string{}, {}, RowKind::read});
    group.rows.push_back(SheetRow{"photo.camera", said::info::names::camera(), camera, {}, RowKind::read});
    group.rows.push_back(SheetRow{"photo.taken", said::info::names::taken(), taken, {}, RowKind::date, taken});
    group.rows.push_back(SheetRow{"photo.place", said::info::names::place(), place, {}, RowKind::read});
    group.rows.push_back(SheetRow{"photo.orientation", said::info::names::orientation(), turned_text(photo.orientation), {}, RowKind::choice, std::to_string(photo.orientation), orientations()});
    group.rows.push_back(SheetRow{"photo.rating", said::info::names::rating(), starred(rating), {}, RowKind::number, rating ? std::to_string(*rating) : std::string{}});
    group.rows.push_back(SheetRow{"photo.caption", said::info::names::caption(), text(PhotoField::caption), {}, RowKind::text, text(PhotoField::caption)});
    group.rows.push_back(SheetRow{"photo.keywords", said::info::names::keywords(), text(PhotoField::keywords), {}, RowKind::text, text(PhotoField::keywords)});
    group.rows.push_back(SheetRow{"photo.author", said::info::names::author(), text(PhotoField::author), {}, RowKind::text, text(PhotoField::author)});
    group.rows.push_back(SheetRow{"photo.copyright", said::info::names::copyright(), text(PhotoField::copyright), {}, RowKind::text, text(PhotoField::copyright)});

    return SheetSection{"photo", said::sheet::sections::photo(), {std::move(group)}};
}

// `sum` cut in the middle when long: "a3f1…9c0e".
std::string sum_short(const std::string& sum) { return sum.size() > 12 ? sum.substr(0, 4) + "…" + sum.substr(sum.size() - 4) : sum; }

// `bytes` in lower-case hexadecimal.
std::string hex_of(std::span<const std::byte> bytes) {
    std::string made;

    for (const std::byte one : bytes) {
        made += "0123456789abcdef"[std::to_integer<unsigned>(one) >> 4];
        made += "0123456789abcdef"[std::to_integer<unsigned>(one) & 15u];
    }

    return made;
}

// A number of decibels as a row says it: "−7,92 dB".
std::string decibels(double value) { return said::sheet::loud::db(tal::text::number(value, 2)); }

// The row of the loudness measured by the check (Zmierzona): the integrated loudness in LUFS and
// as R128 says it (to -23 LUFS), with the gain of ReplayGain 2.0 (to -18 LUFS) and the sample
// peak; an action that Enter takes into the tags. Before the check, what it would measure: FLAC
// is measured, other sound is not; while the check reads a FLAC, how far it is, loading.
SheetRow measured_row(const SheetSource& source) {
    const tal::meta::Description& one = *source.described;
    const bool flac = std::any_of(one.streams.begin(), one.streams.end(), [](const Stream& stream) { return stream.codec == "flac"; });
    const Checked* checked = source.checked;

    if (source.checking && flac) {
        SheetRow made{"loud.measured", said::sheet::names::measured(), said::sheet::check::counting(std::to_string(*source.checking)), {}, RowKind::read};

        made.loading = true;

        return made;
    }

    if (checked == nullptr || !checked->sound || (!checked->loudness && checked->histogram.empty()))
        return SheetRow{"loud.measured", said::sheet::names::measured(), "—", flac ? said::sheet::loud::press() : said::sheet::loud::unmeasurable(), RowKind::read};

    if (!checked->loudness) return SheetRow{"loud.measured", said::sheet::names::measured(), said::sheet::loud::silent(), {}, RowKind::read};

    const double lufs = *checked->loudness;
    const std::string value = dotted({said::sheet::loud::lufs(tal::text::number(lufs, 1)), said::sheet::loud::r128(tal::text::number(-23.0 - lufs, 1))});

    return SheetRow{"loud.measured", said::sheet::names::measured(), value, said::sheet::loud::aside(decibels(-18.0 - lufs), tal::text::number(checked->peak.value_or(0), 6)), RowKind::action};
}

// The group of the sums of the file of `source` (Sumy): CRC-32, MD5, SHA-1, SHA-256 and SHA-512
// once checked (how far while checking, loading), the row to compare a sum given with them, and a
// row for each file of sums beside it that names it.
SheetGroup sums_group(const SheetSource& source) {
    SheetGroup made{said::sheet::groups::sums(), {}};
    const Checked* checked = source.checked;
    const std::optional<std::string> matched = checked != nullptr && !source.compared.empty() ? compared(source.compared, *checked) : std::nullopt;

    using tal::checksums::Kind;

    for (const auto& [kind, name, which] : {std::tuple{"crc32", "CRC-32", Kind::crc32}, {"md5", "MD5", Kind::md5}, {"sha1", "SHA-1", Kind::sha1}, {"sha256", "SHA-256", Kind::sha256}, {"sha512", "SHA-512", Kind::sha512}}) {
        const std::string* sum = checked != nullptr ? &sum_of(*checked, which) : nullptr;
        std::string value = "—";
        std::string aside = said::sheet::sums::press();

        if (source.checking) {
            value = said::sheet::check::counting(std::to_string(*source.checking));
            aside = {};
        } else if (sum != nullptr && !sum->empty()) {
            value = *sum;
            aside = matched == std::string{kind} ? said::sheet::sums::matched() : std::string{};
        }

        made.rows.push_back(SheetRow{"sums." + std::string{kind}, name, value, aside, RowKind::read});
        made.rows.back().loading = source.checking.has_value();
    }

    std::string aside = said::sheet::sums::paste();

    if (!source.compared.empty()) {
        static const std::map<std::string, std::string, std::less<>> names{{"crc32", "CRC-32"}, {"md5", "MD5"}, {"sha1", "SHA-1"}, {"sha256", "SHA-256"}, {"sha512", "SHA-512"}, {"ffp", said::sheet::names::sound_md5()}};

        if (checked == nullptr) aside = said::sheet::sums::waiting();
        else if (matched) aside = said::sheet::sums::agrees(names.at(*matched));
        else aside = said::sheet::sums::fits_none();
    }

    made.rows.push_back(SheetRow{"sums.compare", said::sheet::names::compare(), source.compared, aside, RowKind::text, source.compared});

    if (source.beside != nullptr) {
        for (std::size_t at = 0; at < source.beside->size(); ++at) {
            const Beside& one = (*source.beside)[at];
            const std::optional<bool> agrees = checked != nullptr ? agreeing(one, *checked) : std::nullopt;
            const std::string kind = one.kind == "ffp" ? said::sheet::names::sound_md5() : one.kind == "crc32" ? std::string{"CRC-32"} : one.kind == "sha1" ? std::string{"SHA-1"} : capitals(one.kind);
            const std::string value = !agrees ? said::sheet::sums::beside_waiting(kind) : *agrees ? said::sheet::sums::beside_agrees(kind) : said::sheet::sums::beside_differs(kind);

            made.rows.push_back(SheetRow{"sums.beside" + std::to_string(at + 1), one.file, value, sum_short(one.sum), RowKind::read});
        }
    }

    return made;
}

// A number of bytes with spaces between thousands, as the language writes numbers.
std::string counted_bytes(std::uint64_t bytes) { return tal::text::number(static_cast<double>(bytes), 0); }

// The share of the bitrate of lossless sound in what PCM of its rate, depth and channels takes:
// "59% of 4 608 kb/s PCM"; empty when one of them is unknown.
std::string pcm_share(const tal::meta::Properties& is, const Stream* stream) {
    if (stream == nullptr || !stream->lossless.value_or(false) || !is.bitrate || !is.rate || !is.depth || !is.channels) return {};

    const std::uint64_t pcm = std::uint64_t{*is.rate} * *is.depth * *is.channels;

    if (pcm == 0) return {};

    return said::sheet::pcm(std::to_string(*is.bitrate * 100 / pcm), bitrate_said(static_cast<std::uint32_t>(std::min<std::uint64_t>(pcm, 4'000'000'000))));
}

// The mode of the channels of MPEG audio in words.
std::string mode_said(tal::meta::Mpeg::Mode mode) {
    switch (mode) {
        case tal::meta::Mpeg::Mode::stereo: return said::sheet::modes::stereo();
        case tal::meta::Mpeg::Mode::joint: return said::sheet::modes::joint();
        case tal::meta::Mpeg::Mode::dual: return said::sheet::modes::dual();
        case tal::meta::Mpeg::Mode::mono: return said::sheet::modes::mono();
    }

    return {};
}

// The version and layer of MPEG audio, as MediaInfo writes them: "MPEG-1 Layer III".
std::string mpeg_said(const tal::meta::Mpeg& one) {
    const std::string version = one.version == tal::meta::Mpeg::Version::one ? "MPEG-1" : one.version == tal::meta::Mpeg::Version::two ? "MPEG-2" : "MPEG-2.5";

    return version + " Layer " + (one.layer == 1 ? "I" : one.layer == 2 ? "II" : "III");
}

// The flags of MPEG audio: CRC of the frames, the original, copyright, the emphasis.
std::string mpeg_flags(const tal::meta::Mpeg& one) {
    const std::string emphasis = one.emphasis == 1 ? said::sheet::mpeg::emphasis("50/15 µs") : one.emphasis == 3 ? said::sheet::mpeg::emphasis("CCITT J.17") : std::string{};

    return dotted({one.guarded ? said::sheet::mpeg::crc() : std::string{}, one.original ? said::sheet::mpeg::original() : std::string{}, one.copyrighted ? said::sheet::mpeg::copyrighted() : std::string{}, emphasis});
}

// The scheme of the tags of `one` that twa writes into, in words; empty without any.
std::string scheme_named(const tal::meta::Description& one) {
    for (const tal::meta::Field& field : one.fields) {
        switch (field.scheme) {
            case tal::meta::Scheme::vorbis: return "Vorbis comment";
            case tal::meta::Scheme::id3v2: return "ID3v2";
            case tal::meta::Scheme::itunes: return "MP4 (iTunes)";
            default: break;
        }
    }

    return {};
}

// What the check of the sound says in a row: while it reads, how far (the row loading); after it,
// the frames whole, the damage and where it starts, or that there is nothing to compare with;
// before it, nothing.
std::pair<std::string, std::string> integrity_said(const SheetSource& source) {
    if (source.checking) return {said::sheet::check::counting(std::to_string(*source.checking)), {}};

    if (source.checked == nullptr || !source.checked->sound) return {"—", said::sheet::check::press()};

    const Checked& one = *source.checked;
    const std::string frames = std::to_string(one.frames);
    const std::string when = said::sheet::check::when(stamp(one.when));

    switch (one.verdict) {
        case tal::meta::Check::Verdict::sound: return {said::sheet::check::whole(one.frames, frames), when};
        case tal::meta::Check::Verdict::unproven: return {said::sheet::check::unproven(one.frames, frames), when};
        case tal::meta::Check::Verdict::damaged:
            if (one.damaged_at)
                return {said::sheet::check::damaged(one.damaged, std::to_string(one.damaged), clocked(one.damaged_when.value_or(std::chrono::milliseconds{0})), counted_bytes(*one.damaged_at)), when};

            return {said::sheet::check::differs(), when};
        case tal::meta::Check::Verdict::unsupported: break;
    }

    return {"—", {}};
}

// The rows of the fields of `one` beyond those the rows of tags name ("Inne pola"): a row that
// counts them and folds them out (`open`), then a row for each, a text when tal writes it by its
// key, read only with why when it does not.
std::vector<SheetRow> other_rows(const tal::meta::Description& one, bool open) {
    std::vector<std::pair<tal::meta::Scheme, std::string>> keys;

    for (const tal::meta::Field& field : one.fields) {
        if (!sound_scheme(field.scheme) || vocabulary_key(field.key)) continue;

        if (std::none_of(keys.begin(), keys.end(), [&field](const auto& held) { return held.first == field.scheme && held.second == field.key; })) keys.emplace_back(field.scheme, field.key);
    }

    std::vector<SheetRow> made;

    if (keys.empty()) return made;

    std::string listed;

    for (const auto& [scheme, key] : keys) listed += (listed.empty() ? "" : ", ") + key;

    made.push_back(SheetRow{"tags.others", said::sheet::names::others(), said::sheet::others(std::to_string(keys.size()), listed), open ? said::sheet::others_open() : said::sheet::others_closed(), RowKind::action});

    if (!open) return made;

    for (const auto& [scheme, key] : keys) {
        std::string value;

        for (const std::string& one_value : raw_values(one, scheme, key)) value += (value.empty() ? "" : "; ") + one_value;

        const bool writable = key_writable(scheme, key);

        made.push_back(SheetRow{raw_row_key(scheme, key), key, value, {}, writable ? RowKind::text : RowKind::read, value, {}, writable ? std::string{} : said::sheet::locked::field()});
    }

    return made;
}

// The value of the tag `key` (one of `brainz_keys`) of the sound `one`, read as `track`, as its row
// holds it: the track and the disc with their counts, the date or else the year.
std::string tag_raw(const Track& track, const tal::meta::Description& one, std::string_view key) {
    if (key == "tags.title") return track.title;
    if (key == "tags.artist") return track.artist;
    if (key == "tags.album") return track.album;
    if (key == "tags.album_artist") return track.album_artist;
    if (key == "tags.track") return counted(track.number, track.numbers);
    if (key == "tags.disc") return counted(track.disc, track.discs);
    if (key == "tags.date") return track.date.empty() && track.year ? std::to_string(*track.year) : track.date;
    if (key == "tags.label") return tag_text(one, "label");
    if (key == "tags.catalog") return tag_text(one, "catalog");
    if (key == "tags.isrc") return tag_text(one, "isrc");

    return {};
}

// How many tags of the sound `source` differ from what MusicBrainz says (`brainz_agrees`).
std::size_t brainz_differing(const SheetSource& source) {
    if (source.brainz == nullptr || source.described == nullptr) return 0;

    const Track track = track_of(source.entry.where, *source.described, 0);

    return static_cast<std::size_t>(std::count_if(brainz_keys.begin(), brainz_keys.end(), [&](std::string_view key) { return !brainz_agrees(*source.brainz, key, tag_raw(track, *source.described, key)); }));
}

// The note of the head on what MusicBrainz says of the sound `source`: all agrees, so many fields
// differ, the recording is not on its release, there is no such release, MusicBrainz cannot be
// reached; nothing when it is off, not asked or being asked (its section shows that it loads).
std::string brainz_note(const SheetSource& source) {
    if (source.brainz == nullptr) return {};

    switch (source.brainz->state) {
        case Brainz::State::found: {
            const std::size_t differing = brainz_differing(source);

            return differing == 0 ? said::sheet::head::brainz_agrees() : said::sheet::head::brainz_differs(differing, std::to_string(differing));
        }
        case Brainz::State::unmatched: return said::sheet::head::brainz_unmatched();
        case Brainz::State::missing: return said::sheet::head::brainz_missing();
        case Brainz::State::offline: return said::sheet::head::brainz_offline();
        case Brainz::State::asking:
        case Brainz::State::none:
        case Brainz::State::off: break;
    }

    return {};
}

// The section of what MusicBrainz says of a sound (`one`): its recording with its length, its
// release with its country, date and medium, the group of the release with the year it first came
// out, the artist of the release; each with the page of MusicBrainz beside it, which Enter opens.
// Before that, a row of how the asking stands, loading while MusicBrainz is asked.
SheetSection brainz_section(const Brainz& one) {
    SheetGroup group{said::sheet::groups::musicbrainz(), {}};
    const auto paged = [&group](std::string key, std::string label, std::string value, std::string_view kind, const std::string& id) {
        const std::string address = id.empty() ? std::string{} : brainz_address(kind, id);

        group.rows.push_back(SheetRow{std::move(key), std::move(label), std::move(value), address, address.empty() ? RowKind::read : RowKind::action, address});
    };

    if (one.release == nullptr) {
        std::string state;

        switch (one.state) {
            case Brainz::State::off: state = said::sheet::brainz::off(); break;
            case Brainz::State::missing: state = said::sheet::brainz::missing(); break;
            case Brainz::State::offline: state = said::sheet::brainz::offline(); break;
            case Brainz::State::asking:
            case Brainz::State::none:
            case Brainz::State::found:
            case Brainz::State::unmatched: break;
        }

        group.rows.push_back(SheetRow{"mb.state", said::sheet::names::brainz_state(), state, {}, RowKind::read});
        group.rows.back().loading = one.state == Brainz::State::asking;

        return SheetSection{"musicbrainz", said::sheet::sections::musicbrainz(), {std::move(group)}};
    }

    const AlbumRelease& release = *one.release;

    if (one.track && *one.track < release.tracks.size()) {
        const Released& track = release.tracks[*one.track];

        paged("mb.recording", said::sheet::names::recording(), dotted({track.title, track.length ? clocked(*track.length) : std::string{}}), "recording", track.recording_id);
    } else {
        group.rows.push_back(SheetRow{"mb.recording", said::sheet::names::recording(), said::sheet::brainz::unmatched(), {}, RowKind::read});
    }

    paged("mb.release", said::sheet::names::release(), dotted({release.title, release.country.empty() ? std::string{} : country_named(release.country), release.date, release.medium}), "release", release.id);
    paged("mb.group", said::sheet::names::release_group(), release.first_year ? said::sheet::brainz::first(std::to_string(*release.first_year)) : std::string{}, "release-group", release.group_id);
    paged("mb.artist", said::sheet::names::album_artist(), release.artist, "artist", release.artist_id);

    return SheetSection{"musicbrainz", said::sheet::sections::musicbrainz(), {std::move(group)}};
}

// The sections of the sound of `source`: Tags (texts, the track and the disc numbers with their
// counts, composer, label, catalogue number, ISRC, the other fields, each that MusicBrainz says
// otherwise with what it says beside it), Sound (its codec, sampling, channels, length with its
// samples, bitrate with its share of PCM, encoder, the blocks and the MD5 of FLAC, the version and
// the gapless numbers of MP3, what the check found), Loudness (ReplayGain from the tags or from
// LAME, and what was measured), Covers (each picture it holds) and MusicBrainz (`brainz_section`).
std::vector<SheetSection> sound_sections(const SheetSource& source) {
    const tal::Path& where = source.entry.where;
    const tal::meta::Description& one = *source.described;
    const Track track = track_of(where, one, 0);
    SheetGroup tags{said::sheet::groups::tags(), {}};
    SheetGroup sound{said::sheet::groups::sound(), {}};
    SheetGroup loudness{said::sheet::groups::loudness(), {}};
    const tal::meta::Properties& is = one.properties;
    const tal::meta::Stream* stream = one.streams.size() == 1 ? &one.streams.front() : nullptr;
    const auto text = [&tags](std::string key, std::string label, const std::string& value) { tags.rows.push_back(SheetRow{std::move(key), std::move(label), value, {}, RowKind::text, value}); };
    std::string sampling;

    text("tags.title", said::info::names::title(), tag_raw(track, one, "tags.title"));
    text("tags.artist", said::info::names::artist(), tag_raw(track, one, "tags.artist"));
    text("tags.composer", said::sheet::names::composer(), tag_text(one, "composer"));
    text("tags.album", said::info::names::album(), tag_raw(track, one, "tags.album"));
    text("tags.album_artist", said::sheet::names::album_artist(), tag_raw(track, one, "tags.album_artist"));
    tags.rows.push_back(SheetRow{"tags.track", said::sheet::names::track(), tag_raw(track, one, "tags.track"), {}, RowKind::number, tag_raw(track, one, "tags.track")});
    tags.rows.push_back(SheetRow{"tags.disc", said::sheet::names::disc(), tag_raw(track, one, "tags.disc"), {}, RowKind::number, tag_raw(track, one, "tags.disc")});
    text("tags.date", said::sheet::names::date(), tag_raw(track, one, "tags.date"));
    text("tags.genre", said::info::names::genre(), tagged(one, {"tcon", "genre", "©gen"}));
    text("tags.label", said::sheet::names::label(), tag_raw(track, one, "tags.label"));
    text("tags.catalog", said::sheet::names::catalog(), tag_raw(track, one, "tags.catalog"));
    text("tags.isrc", said::sheet::names::isrc(), tag_raw(track, one, "tags.isrc"));

    if (source.brainz != nullptr)
        for (SheetRow& row : tags.rows)
            if (std::find(brainz_keys.begin(), brainz_keys.end(), row.key) != brainz_keys.end() && !brainz_agrees(*source.brainz, row.key, row.raw))
                row.aside = said::sheet::brainz::differs(brainz_value(*source.brainz, row.key));

    for (SheetRow& row : other_rows(one, source.others_open)) tags.rows.push_back(std::move(row));

    if (is.rate) sampling = said::info::kilohertz(tal::text::number(*is.rate / 1000.0, *is.rate % 1000 == 0 ? 0 : 1));

    if (is.depth) sampling = dotted({sampling, said::info::bits(std::to_string(*is.depth))});

    const std::string samples = stream != nullptr && stream->samples ? said::sheet::samples(*stream->samples, counted_bytes(*stream->samples)) : std::string{};
    const std::string mode = stream != nullptr && stream->bitrate_mode ? (*stream->bitrate_mode == tal::meta::BitrateMode::constant ? said::info::constant() : said::info::varying()) : std::string{};

    sound.rows.push_back(SheetRow{"sound.format", said::sheet::names::format(), dotted({stream != nullptr ? sound_named(*stream) : std::string{}, stream != nullptr && stream->lossless.value_or(false) ? said::info::lossless() : std::string{}}), one.type, RowKind::read});
    sound.rows.push_back(SheetRow{"sound.sampling", said::info::names::sampling(), sampling, {}, RowKind::read});
    sound.rows.push_back(SheetRow{"sound.channels", said::info::names::channels(), is.channels ? channelled(*is.channels) : std::string{}, stream != nullptr ? stream->layout : std::string{}, RowKind::read});
    sound.rows.push_back(SheetRow{"sound.duration", said::info::names::duration(), is.duration ? clocked_exactly(*is.duration) : std::string{}, samples, RowKind::read, is.duration ? std::to_string(is.duration->count()) : std::string{}});
    sound.rows.push_back(SheetRow{"sound.bitrate", said::info::names::bitrate(), is.bitrate ? bitrate_said(*is.bitrate) : std::string{}, dotted({mode, pcm_share(is, stream)}), RowKind::read});
    sound.rows.push_back(SheetRow{"sound.encoder", said::info::names::encoder(), stream != nullptr ? stream->encoder : std::string{}, stream != nullptr ? stream->settings : std::string{}, RowKind::read});

    if (stream != nullptr && stream->blocking && stream->blocking->longest > 0) {
        const tal::meta::Blocking& blocking = *stream->blocking;
        const std::string blocks = blocking.shortest == blocking.longest || blocking.shortest == 0 ? std::to_string(blocking.longest) : std::to_string(blocking.shortest) + "–" + std::to_string(blocking.longest);
        const std::string frames = blocking.largest > 0 ? said::sheet::frames(tal::text::size(blocking.smallest), tal::text::size(blocking.largest)) : std::string{};

        sound.rows.push_back(SheetRow{"sound.blocks", said::sheet::names::blocks(), said::sheet::samples(blocking.longest, blocks), frames, RowKind::read});
    }

    if (stream != nullptr && (stream->md5 || stream->codec == "flac")) {
        std::string value = stream->md5 ? sum_short(hex_of(*stream->md5)) : said::sheet::check::md5_none();
        std::string aside = said::sheet::check::press();

        if (source.checked != nullptr && source.checked->sound) {
            const bool agrees = source.checked->verdict != tal::meta::Check::Verdict::damaged;

            if (stream->md5) value += " " + (agrees ? said::sheet::check::md5_agrees() : said::sheet::check::md5_differs());

            aside = said::sheet::check::when(stamp(source.checked->when));
        }

        sound.rows.push_back(SheetRow{"sound.md5", said::sheet::names::sound_md5(), value, aside, RowKind::read});
    }

    if (stream != nullptr && stream->mpeg) {
        const tal::meta::Mpeg& mpeg = *stream->mpeg;

        sound.rows.push_back(SheetRow{"sound.mpeg", said::sheet::names::mpeg(), dotted({mpeg_said(mpeg), mode_said(mpeg.mode), mpeg.mid_side ? said::sheet::modes::mid_side() : std::string{}, mpeg.intensity ? said::sheet::modes::intensity() : std::string{}}), mpeg_flags(mpeg), RowKind::read});

        if (mpeg.delay || mpeg.padding)
            sound.rows.push_back(SheetRow{"sound.gapless", said::sheet::names::gapless(), said::sheet::gapless(std::to_string(mpeg.delay.value_or(0)), std::to_string(mpeg.padding.value_or(0))), {}, RowKind::read});
    }

    const auto [integrity, integrity_aside] = integrity_said(source);

    sound.rows.push_back(SheetRow{"sound.integrity", said::sheet::names::integrity(), integrity, integrity_aside, RowKind::read});
    sound.rows.back().loading = source.checking.has_value();

    const tal::meta::Mpeg* lame = stream != nullptr && stream->mpeg ? &*stream->mpeg : nullptr;
    const auto gain = [&](std::string key, std::string label, std::string_view field, const std::optional<double>* from_lame, bool peak) {
        std::string value = tag_text(one, field);
        std::string aside;

        if (value.empty() && from_lame != nullptr && *from_lame) {
            aside = said::sheet::loud::lame();
            value = peak ? peak_written(**from_lame) : gain_written(**from_lame);
        }

        loudness.rows.push_back(SheetRow{std::move(key), std::move(label), value, aside, RowKind::text, tag_text(one, field)});
    };

    gain("tags.track_gain", said::sheet::names::track_gain(), "track_gain", lame != nullptr ? &lame->track_gain : nullptr, false);
    gain("tags.album_gain", said::sheet::names::album_gain(), "album_gain", lame != nullptr ? &lame->album_gain : nullptr, false);
    gain("tags.track_peak", said::sheet::names::track_peak(), "track_peak", lame != nullptr ? &lame->peak : nullptr, true);
    gain("tags.album_peak", said::sheet::names::album_peak(), "album_peak", nullptr, true);
    loudness.rows.push_back(measured_row(source));

    std::vector<SheetSection> made{SheetSection{"tags", said::sheet::sections::tags(), {std::move(tags)}}, SheetSection{"sound", said::sheet::sections::sound(), {std::move(sound)}},
                                   SheetSection{"loudness", said::sheet::sections::loudness(), {std::move(loudness)}}};

    if (!one.pictures.empty()) {
        SheetGroup covers{said::sheet::groups::covers(std::to_string(one.pictures.size())), {}};

        for (std::size_t at = 0; at < one.pictures.size(); ++at) {
            const tal::meta::Picture& picture = one.pictures[at];

            covers.rows.push_back(SheetRow{"cover" + std::to_string(at + 1), said::info::held_picture(picture.type), tal::text::size(picture.size), picture.said, RowKind::read});
        }

        made.push_back(SheetSection{"covers", said::sheet::sections::covers(), {std::move(covers)}});
    }

    if (source.brainz != nullptr) made.push_back(brainz_section(*source.brainz));

    if (!tags_written(one)) {
        lock_all(made[0], said::sheet::locked::tags());
        lock_all(made[2], said::sheet::locked::tags());
    }

    return made;
}

// The section of a PDF: its version, pages, the size of its first page, the pages with text, its
// bookmarks and whether it is encrypted.
SheetSection document_section(const tal::meta::Description& one) {
    SheetGroup group{said::sheet::groups::document(), {}};
    const tal::meta::Document& document = *one.document;

    group.rows.push_back(SheetRow{"document.version", said::info::names::version(), document.version, {}, RowKind::read});
    group.rows.push_back(SheetRow{"document.pages", said::info::names::pages(), std::to_string(document.pages), {}, RowKind::read});
    group.rows.push_back(SheetRow{"document.page_size", said::info::names::page_size(), document.sheets.empty() ? std::string{} : paged(document.sheets.front()), {}, RowKind::read});
    group.rows.push_back(SheetRow{"document.text", said::info::names::text_pages(), said::info::of(std::to_string(document.with_text), std::to_string(document.pages)), {}, RowKind::read});
    group.rows.push_back(SheetRow{"document.bookmarks", said::info::names::bookmarks(), std::to_string(document.bookmarks), {}, RowKind::read});
    group.rows.push_back(SheetRow{"document.encrypted", said::info::names::encrypted(), flag_said(document.encrypted), {}, RowKind::read});

    return SheetSection{"document", said::sheet::sections::document(), {std::move(group)}};
}

// What a file of an item is, as its row names it.
std::string belonging_said(Belonging one) {
    switch (one) {
        case Belonging::video: return said::item::video();
        case Belonging::subtitles: return said::item::subtitles();
        case Belonging::nfo: return said::item::nfo();
        case Belonging::poster: return said::item::picture();
        case Belonging::fanart: return said::item::background();
        case Belonging::extra: return said::item::extra();
        case Belonging::other: return said::item::other();
    }

    return said::item::other();
}

// The section of the description (NFO) of an item: each field a text, locked where twa may not
// write it (a release's description, or a library that keeps none), with what is so said in a row
// of its own.
SheetSection nfo_section(const Item& item) {
    SheetGroup group{said::sheet::groups::nfo(std::string{item.nfo.name()}), {}};
    const bool foreign = item.nfo_there && !item.described;
    const bool off = !item.nfo_there && !item.library.nfo;
    const std::string locked = foreign ? said::sheet::locked::foreign() : off ? said::sheet::locked::off() : std::string{};

    if (foreign) group.rows.push_back(SheetRow{"nfo.state", said::item::nfo(), said::item::foreign(), {}, RowKind::read});
    else if (off) group.rows.push_back(SheetRow{"nfo.state", said::item::nfo(), said::item::nfo_off(), {}, RowKind::read});
    else if (!item.nfo_there) group.rows.push_back(SheetRow{"nfo.state", said::item::nfo(), said::item::nfo_made(), {}, RowKind::read});

    for (const Field field : nfo_fields(item.kind)) {
        const std::string value = item.described ? nfo_value(*item.described, field) : std::string{};

        group.rows.push_back(SheetRow{"nfo." + std::string{nfo_tag(field)}, field_said(field), value, {}, RowKind::text, value, {}, locked});
    }

    return SheetSection{"nfo", said::sheet::sections::nfo(), {std::move(group)}};
}

// The section of the numbers of an item at the sources, each an action that opens its page, that of
// IMDb with its rating beside (`imdb_rating`) when the files of IMDb give one; that there is none
// without one; and, for an item that can be `linked` (a film, a series, an album), the row where
// the address of its page at a site is pasted (`PropertiesCard::give`).
SheetSection identity_section(const std::vector<Identity>& identities, const std::string& imdb_rating, bool linked) {
    SheetGroup group{said::sheet::groups::numbers(), {}};

    for (const Identity& one : identities) group.rows.push_back(SheetRow{"identity." + one.kind, source_named(one.kind), one.id, one.kind == "imdb" ? imdb_rating : std::string{}, RowKind::action, one.kind + ":" + one.id});

    if (identities.empty()) group.rows.push_back(SheetRow{"identity", {}, said::item::no_numbers(), {}, RowKind::read});

    if (linked) group.rows.push_back(SheetRow{"identity.link", said::sheet::link(), {}, said::sheet::link_hint(), RowKind::text});

    return SheetSection{"identity", said::sheet::sections::identity(), {std::move(group)}};
}

// The sections of the files of an item, each an action that opens it, and of its poster; an
// episode has no poster of its own.
std::vector<SheetSection> files_sections(const Item& item) {
    SheetGroup files{said::sheet::groups::files(std::to_string(item.files.size())), {}};

    for (const Companion& one : item.files) files.rows.push_back(SheetRow{"files." + one.where.text(), belonging_said(one.belonging), std::string{one.where.name()}, {}, RowKind::action, one.where.text()});

    std::vector<SheetSection> made{SheetSection{"files", said::sheet::sections::files(), {std::move(files)}}};

    if (item.kind != NfoKind::episode) {
        SheetGroup poster{said::sheet::groups::poster(), {}};

        poster.rows.push_back(SheetRow{"poster", said::item::picture(), item.poster_there ? std::string{item.poster.name()} : said::item::no_poster(), {}, RowKind::read});
        made.push_back(SheetSection{"poster", said::sheet::sections::poster(), {std::move(poster)}});
    }

    return made;
}

// The section of the seasons of a series: each season (an action that opens or closes it) with its
// episodes on the disk against those of the source, saying so of one whose episodes the source did
// not give; open, its episodes (their titles texts, which rename their files) with the source's
// title where it differs, and those missing.
SheetSection seasons_section(const Item& item, const std::vector<Telecast>& telecasts, const std::set<int>& open) {
    std::map<int, std::vector<const DiskEpisode*>> disk;
    std::map<int, std::vector<const Telecast*>> listed;
    std::set<int> seasons;
    std::set<int> unlisted;
    SheetGroup group{said::sheet::groups::seasons(), {}};

    for (const DiskEpisode& episode : item.episodes) {
        disk[episode.season].push_back(&episode);
        seasons.insert(episode.season);
    }

    for (const Telecast& episode : telecasts) {
        seasons.insert(episode.season);

        if (episode.number == 0) unlisted.insert(episode.season);
        else listed[episode.season].push_back(&episode);
    }

    for (const int season : seasons) {
        const std::vector<const DiskEpisode*>& have = disk[season];
        const std::vector<const Telecast*>& here = listed[season];
        std::vector<const Telecast*> missing;

        for (const Telecast* episode : here)
            if (std::none_of(have.begin(), have.end(), [episode](const DiskEpisode* mine) { return mine->number == episode->number; })) missing.push_back(episode);

        const bool opened = open.contains(season);
        const std::string named_season = season == 0 ? said::item::specials() : "Season " + std::string(season < 10 ? "0" : "") + std::to_string(season);
        std::string value = here.empty() ? std::to_string(have.size()) : said::item::counted(std::to_string(have.size()), std::to_string(here.size()));

        if (unlisted.contains(season)) value += " · " + said::item::unlisted();

        if (!missing.empty()) value += " · " + said::item::missing_in(episode_key(season, missing.front()->number)) + (missing.size() > 1 ? " +" + std::to_string(missing.size() - 1) : std::string{});

        group.rows.push_back(SheetRow{"season." + std::to_string(season), std::string{opened ? "▾ " : "▸ "} + named_season, value, {}, RowKind::action, std::to_string(season)});

        if (!opened) continue;

        for (const DiskEpisode* episode : have) {
            const std::string key = episode_key(episode->season, episode->number);
            const auto sourced = std::find_if(here.begin(), here.end(), [episode](const Telecast* told) { return told->number == episode->number; });
            const std::string aside = sourced != here.end() && !(*sourced)->title.empty() && (*sourced)->title != episode->title ? said::item::sourced((*sourced)->title) : std::string{};

            group.rows.push_back(SheetRow{"episode." + key, "  ✔ " + key, episode->title, aside, RowKind::text, episode->title});
        }

        for (const Telecast* episode : missing) {
            const std::string key = episode_key(episode->season, episode->number);

            group.rows.push_back(SheetRow{"missing." + key, "  · " + key, said::item::absent(episode->title), {}, RowKind::read});
        }
    }

    return SheetSection{"seasons", said::sheet::sections::seasons(), {std::move(group)}};
}

// A SHA-256 written short, as its first sixteen hex digits in fours: "9f3c 81aa 02de 7b41".
std::string print_said(const std::string& sum) {
    std::string made;

    for (std::size_t at = 0; at < 16 && at < sum.size(); at += 4) made += (made.empty() ? "" : " ") + sum.substr(at, 4);

    return made;
}

// The section of the review of an item in its place (`best`, once read): whether its version is
// the best possible, an action (Enter puts the mark on or takes it off). None before that is known.
std::optional<SheetSection> review_section(const SheetSource& source) {
    if (!source.best) return std::nullopt;

    SheetGroup group{said::sheet::groups::version(), {}};

    group.rows.push_back(SheetRow{"review.best", said::sheet::names::best(), flag_said(*source.best), *source.best ? said::sheet::best_unmark() : said::sheet::best_mark(), RowKind::action});

    return SheetSection{"review", said::sheet::sections::review(), {std::move(group)}};
}

// The section of the print of the film of an item in a library of films (`printable`): its samples
// as the library keeps them (none yet before a review or an intake prints it), the print of all its
// bytes, or that it is not counted yet (an action: Enter counts it, reading the whole file) or is
// being counted; the file it is the twin of, and the place its print says it had. Elsewhere only
// the twin and the place, none with neither.
std::optional<SheetSection> print_section(const SheetSource& source) {
    SheetGroup group{said::sheet::groups::print(), {}};

    if (source.printable) {
        const Print* print = source.print;
        const bool counted = print != nullptr && !print->whole.empty();

        group.rows.push_back(SheetRow{"print.samples", said::sheet::names::print_samples(), print != nullptr ? print_said(print->samples) : said::prints::none(), {}, RowKind::read});

        if (counted) group.rows.push_back(SheetRow{"print.whole", said::sheet::names::print_whole(), print_said(print->whole), {}, RowKind::read});
        else if (source.printing) group.rows.push_back(SheetRow{"print.whole", said::sheet::names::print_whole(), said::prints::counting(), {}, RowKind::read, {}, {}, {}, {}, false, 0, true});
        else group.rows.push_back(SheetRow{"print.whole", said::sheet::names::print_whole(), said::prints::uncounted(), said::prints::count_hint(tal::text::size(source.entry.size)), RowKind::action});

        group.rows.push_back(SheetRow{"print.twin", said::sheet::names::print_twin(), source.twin.empty() ? said::prints::none() : said::prints::twin(source.twin), {}, RowKind::read});
    } else if (!source.twin.empty()) {
        group.rows.push_back(SheetRow{"print.twin", said::sheet::names::print_twin(), said::prints::twin(source.twin), {}, RowKind::read});
    }

    if (!source.printed.empty()) group.rows.push_back(SheetRow{"print.printed", {}, said::prints::from(source.printed), {}, RowKind::read});

    if (group.rows.empty()) return std::nullopt;

    return SheetSection{"print", said::sheet::sections::print(), {std::move(group)}};
}

// The chips of a film: the size, codec with its profile and HDR (lit) of its picture, its frames,
// its length, each sound with its channels and language, the languages of its subtitles.
void add_film_chips(SheetHead& made, const tal::meta::Description& one) {
    if (const Stream* picture = picture_of(one)) {
        if (picture->width && picture->height) made.chips.push_back({std::to_string(*picture->width) + "×" + std::to_string(*picture->height)});

        const std::string profile = picture->profile.substr(0, picture->profile.find('@'));

        made.chips.push_back({codec_short(picture->codec) + (profile.empty() ? "" : " " + profile)});

        if (const std::string hdr = hdr_named(*picture); !hdr.empty()) made.chips.push_back({hdr, true});

        if (picture->frame_rate && picture->frame_rate->denominator != 0) {
            const double rate = static_cast<double>(picture->frame_rate->numerator) / picture->frame_rate->denominator;

            made.chips.push_back({said::info::frame_rate(tal::text::number(rate, picture->frame_rate->denominator == 1 ? 0 : 3))});
        }
    }

    if (one.properties.duration) made.chips.push_back({clocked(*one.properties.duration)});

    std::vector<std::string> words;

    for (const Stream& stream : one.streams) {
        if (stream.kind == Stream::Kind::audio) {
            const std::string channels = stream.channels ? " " + channelled(*stream.channels) : std::string{};

            made.chips.push_back({dotted({sound_short(stream) + channels, capitals(stream.language)})});
        } else if (stream.kind == Stream::Kind::subtitle) {
            words.push_back((stream.language.empty() ? stream.codec : capitals(stream.language)) + (stream.forced.value_or(false) ? " " + said::info::flags::forced() : std::string{}));
        }
    }

    if (!words.empty()) {
        std::string listed;

        for (const std::string& word : words) listed += (listed.empty() ? "" : ", ") + word;

        made.chips.push_back({said::sheet::subtitles_chip(listed)});
    }
}

// What the check of the sound of `one` found, as the head says it: ✓ with what agreed (the MD5 of
// the sound of FLAC, the CRC of the music of MP3, the pages of Ogg), ✗ damaged, or ? nothing to
// compare with.
std::string verdict_said(const Checked& checked, const tal::meta::Description& one) {
    switch (checked.verdict) {
        case tal::meta::Check::Verdict::damaged: return said::sheet::head::damaged();
        case tal::meta::Check::Verdict::unproven: return said::sheet::head::unproven();
        case tal::meta::Check::Verdict::unsupported: return {};
        case tal::meta::Check::Verdict::sound: break;
    }

    const std::string codec = one.streams.size() == 1 ? one.streams.front().codec : std::string{};

    if (codec == "flac") return said::sheet::head::md5();

    if (codec == "mp3" || codec == "mp2" || codec == "mp1") return said::sheet::head::music();

    return said::sheet::head::pages();
}

// The head of one entry, by what it is. A film: the title (the item's, else the file's own, else
// its name), a line of the year, the original title and the director, its chips (`add_film_chips`). A
// sound: its title, a line of the artist, the album with its year and the track; chips of its
// codec, sampling, channels, length, bitrate with its share of PCM and ReplayGain. A photo: its
// size and camera, the moment it was taken. A PDF: its version, pages with their size. Any other:
// its kind. Each ends with the size (with the bitrate of a film, then where it most likely comes
// from, after a faint ≈), then the rights and the last change of what is no media. The state: that
// of the item (✓ when in its place) with what it holds, the numbers and the chapters; of a sound
// what its check found, what MusicBrainz says and its tags.
SheetHead head_of(const SheetSource& source) {
    SheetHead made;
    const tal::meta::Description* one = source.described;
    const Nfo* nfo = source.item != nullptr && source.item->described ? &*source.item->described : nullptr;
    const std::string own = one != nullptr ? tagged(*one, {"title"}) : std::string{};
    const std::string nfo_title = nfo != nullptr ? nfo_value(*nfo, Field::nfo_title) : std::string{};
    const tal::Path place = known_place(source);
    const std::string name = place.name().empty() ? place.text() : std::string{place.name()};
    const Medium medium = one != nullptr ? medium_of(*one) : Medium::none;

    made.title = !nfo_title.empty() ? nfo_title : !own.empty() ? own : name;

    if (nfo != nullptr) {
        const std::string year = nfo_value(*nfo, Field::nfo_year);
        const std::string original = nfo_value(*nfo, Field::nfo_original);
        const std::string director = nfo_value(*nfo, Field::nfo_director);

        made.line = dotted({year.empty() ? std::string{} : "(" + year + ")", original == made.title ? std::string{} : original, director.empty() ? std::string{} : said::sheet::directed(director)});
    }

    switch (medium) {
        case Medium::video: {
            add_film_chips(made, *one);

            std::string bitrate;

            if (one->properties.duration && one->properties.duration->count() > 0)
                bitrate = bitrate_said(static_cast<std::uint32_t>(std::min(8.0 * static_cast<double>(source.entry.size) * 1000.0 / static_cast<double>(one->properties.duration->count()), 4e9)));

            made.chips.push_back({dotted({tal::text::size(source.entry.size), bitrate})});

            if (const std::optional<Origin> origin = origin_of(*one)) made.chips.push_back(SheetChip{std::string{origin_named(*origin)}, false, false, said::origin::guess()});

            break;
        }
        case Medium::sound: {
            const Track track = track_of(source.entry.where, *one, 0);
            const tal::meta::Properties& is = one->properties;
            const std::string album = track.album.empty() ? std::string{} : track.album + (track.year ? " (" + std::to_string(*track.year) + ")" : std::string{});

            if (!track.title.empty()) made.title = track.title;

            made.line = dotted({track.artist, album, track.number ? said::sheet::tracked(counted(track.number, track.numbers)) : std::string{}});
            if (const std::string format = one->streams.size() == 1 ? sound_short(one->streams.front()) : codec_short(one->type); !format.empty()) made.chips.push_back({format});

            if (is.rate) made.chips.push_back({dotted({said::info::kilohertz(tal::text::number(*is.rate / 1000.0, *is.rate % 1000 == 0 ? 0 : 1)), is.depth ? said::info::bits(std::to_string(*is.depth)) : std::string{}})});

            if (is.channels) made.chips.push_back({channelled(*is.channels)});

            if (is.duration) made.chips.push_back({clocked(*is.duration)});

            if (is.bitrate) {
                const std::string share = pcm_share(is, one->streams.size() == 1 ? &one->streams.front() : nullptr);
                const std::size_t percent = share.find('%');

                made.chips.push_back({dotted({bitrate_said(*is.bitrate), percent == std::string::npos ? std::string{} : said::sheet::pcm_chip(share.substr(0, percent))})});
            }

            if (const std::optional<double> gain = gain_of(tag_text(*one, "track_gain"))) made.chips.push_back({said::sheet::loud::chip(decibels(*gain))});

            made.chips.push_back({tal::text::size(source.entry.size)});
            break;
        }
        case Medium::photo: {
            const tal::meta::Photo& photo = *one->photo;

            made.line = dotted({photo.make.empty() || photo.model.starts_with(photo.make) ? photo.model : photo.make + " " + photo.model, taken_stamp(photo.taken).value_or(std::string{})});

            if (photo.width > 0) made.chips.push_back({said::info::pixels(std::to_string(photo.width), std::to_string(photo.height))});

            made.chips.push_back({one->type});
            made.chips.push_back({tal::text::size(source.entry.size)});
            break;
        }
        case Medium::pdf: {
            const tal::meta::Document& document = *one->document;

            if (made.line.empty()) made.line = source.entry.where.parent().text();

            made.chips.push_back({"PDF " + document.version});
            made.chips.push_back({dotted({said::sheet::pages(document.pages, std::to_string(document.pages)), document.sheets.empty() ? std::string{} : paged(document.sheets.front())})});
            made.chips.push_back({tal::text::size(source.entry.size)});
            break;
        }
        case Medium::none: {
            if (made.line.empty()) made.line = source.entry.where.parent().text();

            made.chips.push_back({kind_of(source.entry)});

            if (!foldered(source.entry)) made.chips.push_back({tal::text::size(source.entry.size)});

            break;
        }
    }

    if (medium == Medium::pdf || medium == Medium::none) {
        if (source.entry.rights) made.chips.push_back({rights_text(*source.entry.rights)});

        made.chips.push_back({said::sheet::changed_on(stamp(source.entry.modified))});
    }

    std::vector<std::string> notes{source.placed && !source.standing.empty() ? "✓ " + source.standing : source.standing};

    if (nfo != nullptr) notes.push_back("✓ " + said::sheet::described());

    for (const Identity& identity : source.identities) notes.push_back(source_named(identity.kind) + " " + identity.id);

    if (one != nullptr && !one->chapters.empty()) notes.push_back(said::sheet::chapters_note(one->chapters.size(), std::to_string(one->chapters.size())));

    if (one != nullptr && one->damaged) notes.push_back(said::info::damaged());

    if (source.checked != nullptr && source.checked->sound) notes.push_back(verdict_said(*source.checked, *one));

    notes.push_back(brainz_note(source));

    if (one != nullptr && medium == Medium::sound && !scheme_named(*one).empty()) notes.push_back(said::sheet::head::tags(scheme_named(*one)));

    made.standing = dotted(notes);

    return made;
}

// The values of `values` with how many times each is there, the most first (then in the order they
// first come): "1996 ×11, 1997 ×1"; with more than three different, how many there are.
std::string differing_values(const std::vector<std::string>& values) {
    std::vector<std::pair<std::string, std::size_t>> counts;

    for (const std::string& one : values) {
        const auto found = std::find_if(counts.begin(), counts.end(), [&one](const auto& held) { return held.first == one; });

        if (found == counts.end()) counts.emplace_back(one, 1);
        else ++found->second;
    }

    if (counts.size() > 3) return said::sheet::different(std::to_string(counts.size()));

    std::stable_sort(counts.begin(), counts.end(), [](const auto& left, const auto& right) { return left.second > right.second; });

    std::string made;

    for (const auto& [value, many] : counts) made += (made.empty() ? "" : ", ") + said::sheet::times(value.empty() ? std::string{"—"} : value, std::to_string(many));

    return said::sheet::different(made);
}

// The rows that are each file's own in several (a value that is seldom the same): the titles, the
// track numbers, the caption of a photo.
bool own_of(std::string_view key) { return key == "tags.title" || key == "tags.track" || key == "general.title" || key == "photo.caption"; }

// The rows whose values add up in several: the sizes and the lengths.
bool summed_of(std::string_view key) { return key == "file.size" || key == "sound.duration" || key == "general.duration"; }

// One row out of the same row of every sheet (`rows`, none where a sheet lacks it): its value when
// all share it, else `different`; each one's raw value in `values`; locked when any is; hedged as
// the first that is. Sizes and lengths are summed.
SheetRow merged(const std::vector<const SheetRow*>& rows) {
    const SheetRow* first = nullptr;

    for (const SheetRow* one : rows)
        if (one != nullptr && first == nullptr) first = one;

    SheetRow made = *first;
    std::vector<std::string> said_values;
    std::vector<std::string> raws;

    made.values.clear();

    for (const SheetRow* one : rows) {
        said_values.push_back(one != nullptr ? one->value : std::string{});
        raws.push_back(one != nullptr ? one->raw : std::string{});
        made.values.push_back(one != nullptr ? one->raw : std::string{});

        if (one != nullptr && made.locked.empty()) made.locked = one->locked;

        if (one == nullptr && made.locked.empty() && made.kind != RowKind::read) made.locked = said::sheet::locked::some();
    }

    made.own = own_of(made.key);
    made.hedge.clear();

    for (const SheetRow* one : rows)
        if (one != nullptr && made.hedge.empty()) made.hedge = one->hedge;

    const bool same = std::all_of(said_values.begin(), said_values.end(), [&said_values](const std::string& one) { return one == said_values.front(); });

    if (summed_of(made.key)) {
        std::uint64_t total = 0;

        for (const std::string& raw : raws) total += raw.empty() ? 0 : std::stoull(raw);

        if (made.key == "file.size") {
            const auto [brief, bytes] = sized(total);

            made.value = brief;
            made.aside = bytes;
        } else {
            made.value = said::sheet::together(clocked_exactly(std::chrono::milliseconds{static_cast<std::int64_t>(total)}));
            made.aside = {};
        }

        made.raw = std::to_string(total);
    } else if (same) {
        made.aside = said::sheet::same_in(std::to_string(rows.size()));
    } else {
        made.value = differing_values(said_values);
        made.raw = {};
        made.aside = made.kind == RowKind::read || !made.locked.empty() ? std::string{} : made.own ? said::sheet::each_table(std::to_string(rows.size())) : said::sheet::one_for_all();
    }

    return made;
}

// The chips of several entries, each what they are and how many are so ("FLAC ×12", "96 kHz ×10 ·
// 44,1 kHz ×2") by the rows `keys` of their sheets; the entries in the minority of any of them odd.
std::vector<SheetChip> tallied(const std::vector<PropertySheet>& sheets, const std::vector<std::string>& keys, std::set<std::size_t>& odd, std::vector<std::string>& why) {
    std::vector<SheetChip> made;

    for (const std::string& key : keys) {
        std::vector<std::pair<std::string, std::size_t>> counts;
        std::vector<std::string> values;

        for (const PropertySheet& sheet : sheets) {
            const SheetRow* row = row_in(sheet, key);

            values.push_back(row != nullptr ? row->value : std::string{});
        }

        for (const std::string& one : values) {
            const auto found = std::find_if(counts.begin(), counts.end(), [&one](const auto& held) { return held.first == one; });

            if (found == counts.end()) counts.emplace_back(one, 1);
            else ++found->second;
        }

        if (counts.size() == 1 && counts.front().first.empty()) continue;

        std::stable_sort(counts.begin(), counts.end(), [](const auto& left, const auto& right) { return left.second > right.second; });

        std::string chip;

        for (const auto& [value, many] : counts) chip += (chip.empty() ? "" : " · ") + said::sheet::times(value.empty() ? std::string{"—"} : value, std::to_string(many));

        made.push_back(SheetChip{chip, false});

        if (counts.size() < 2) continue;

        for (std::size_t at = 0; at < values.size(); ++at)
            if (values[at] != counts.front().first) odd.insert(at);

        const SheetRow* labelled = nullptr;

        for (const PropertySheet& sheet : sheets)
            if (labelled == nullptr) labelled = row_in(sheet, key);

        if (labelled != nullptr) why.push_back(tal::text::lowered(labelled->label));
    }

    return made;
}

// What MusicBrainz says of several sounds, counted: "MusicBrainz: ✓ 10 agree · ≠ 2 differ · ✗ 1 not
// found · 3 waiting" (for the network); empty when none of them has a release that MusicBrainz
// answered for. Those still being asked are not counted: the head shows that they load.
std::string brainz_counted(const std::vector<SheetSource>& sources) {
    std::size_t agree = 0;
    std::size_t differ = 0;
    std::size_t lost = 0;
    std::size_t waiting = 0;

    for (const SheetSource& one : sources) {
        if (one.brainz == nullptr) continue;

        switch (one.brainz->state) {
            case Brainz::State::found: (brainz_differing(one) == 0 ? agree : differ) += 1; break;
            case Brainz::State::unmatched:
            case Brainz::State::missing: ++lost; break;
            case Brainz::State::offline: ++waiting; break;
            case Brainz::State::asking:
            case Brainz::State::none:
            case Brainz::State::off: break;
        }
    }

    if (agree + differ + lost + waiting == 0) return {};

    return said::sheet::many_brainz::said(dotted({agree > 0 ? said::sheet::many_brainz::agree(agree, std::to_string(agree)) : std::string{},
                                                  differ > 0 ? said::sheet::many_brainz::differ(differ, std::to_string(differ)) : std::string{},
                                                  lost > 0 ? said::sheet::many_brainz::lost(lost, std::to_string(lost)) : std::string{},
                                                  waiting > 0 ? said::sheet::many_brainz::waiting(waiting, std::to_string(waiting)) : std::string{}}));
}

// The rows of tags of several sounds that MusicBrainz says otherwise for some of them: beside each,
// in how many of those it knows the tag agrees (`brainz_agrees`), the rows of `sheets` of each.
void compare_brainz(const std::vector<SheetSource>& sources, const std::vector<PropertySheet>& sheets, PropertySheet& made) {
    for (SheetSection& section : made.sections)
        for (SheetGroup& group : section.groups)
            for (SheetRow& row : group.rows) {
                if (std::find(brainz_keys.begin(), brainz_keys.end(), row.key) == brainz_keys.end()) continue;

                std::size_t known = 0;
                std::size_t agreeing = 0;

                for (std::size_t at = 0; at < sources.size() && at < sheets.size(); ++at) {
                    const SheetRow* own = row_in(sheets[at], row.key);

                    if (sources[at].brainz == nullptr || own == nullptr || brainz_value(*sources[at].brainz, row.key).empty()) continue;

                    ++known;

                    if (brainz_agrees(*sources[at].brainz, row.key, own->raw)) ++agreeing;
                }

                if (agreeing < known) row.aside = said::sheet::brainz::agree(std::to_string(agreeing), std::to_string(known));
            }
}

// What the checks of several sounds found, counted: "✓ 11 agree · ✗ 1 damaged · ? 2 with nothing to
// compare · 3 unchecked", then those damaged by name; empty when none of them is a checked sound.
std::string verdicts_counted(const std::vector<SheetSource>& sources) {
    std::size_t sound = 0;
    std::size_t damaged = 0;
    std::size_t unproven = 0;
    std::size_t unchecked = 0;
    std::string names;

    for (const SheetSource& one : sources) {
        if (one.described == nullptr || medium_of(*one.described) != Medium::sound) continue;

        if (one.checked == nullptr || !one.checked->sound) {
            ++unchecked;

            continue;
        }

        if (one.checked->verdict == tal::meta::Check::Verdict::sound) ++sound;
        else if (one.checked->verdict == tal::meta::Check::Verdict::unproven) ++unproven;
        else if (one.checked->verdict == tal::meta::Check::Verdict::damaged) {
            ++damaged;
            names += (names.empty() ? "" : ", ") + std::string{one.entry.where.name()};
        }
    }

    if (sound + damaged + unproven == 0) return {};

    return dotted({sound > 0 ? said::sheet::many_checks::sound(sound, std::to_string(sound)) : std::string{}, damaged > 0 ? said::sheet::many_checks::damaged(damaged, std::to_string(damaged)) : std::string{},
                   unproven > 0 ? said::sheet::many_checks::unproven(unproven, std::to_string(unproven)) : std::string{},
                   unchecked > 0 ? said::sheet::many_checks::unchecked(unchecked, std::to_string(unchecked)) : std::string{}, names.empty() ? std::string{} : said::sheet::many_checks::names(names)});
}

// The row of the loudness of several sounds that are one whole album (`album_whole`): what each
// measured gated together (`tal::meta::together`), with the gain and the peak of the album, an
// action that Enter takes into the tags of all; how many lack a measure while some do. None when
// they are not one album.
std::optional<SheetRow> album_row(const std::vector<SheetSource>& sources) {
    if (sources.empty() || std::any_of(sources.begin(), sources.end(), [](const SheetSource& one) { return !one.album_whole; })) return std::nullopt;

    std::vector<tal::meta::Loudness> parts;
    std::size_t missing = 0;

    for (const SheetSource& one : sources) {
        if (one.checked == nullptr || !one.checked->sound || one.checked->histogram.empty()) ++missing;
        else parts.push_back(loudness_of(*one.checked));
    }

    if (missing > 0) return SheetRow{"loud.album", said::sheet::names::album_measured(), said::sheet::loud::missing(missing, std::to_string(missing)), said::sheet::loud::press(), RowKind::read};

    const tal::meta::Loudness album = tal::meta::together(parts);

    if (!album.integrated) return SheetRow{"loud.album", said::sheet::names::album_measured(), said::sheet::loud::silent(), {}, RowKind::read};

    const std::string value = dotted({said::sheet::loud::lufs(tal::text::number(*album.integrated, 1)), said::sheet::loud::r128(tal::text::number(-23.0 - *album.integrated, 1))});

    return SheetRow{"loud.album", said::sheet::names::album_measured(), value, said::sheet::loud::album_aside(decibels(-18.0 - *album.integrated), tal::text::number(album.peak, 6)), RowKind::action};
}

// The head of several entries: how many, their size and length together and what they all are
// (when one kind); chips of their kinds counted (`tallied`); a warning naming those that stand out;
// loading while MusicBrainz is asked for any of them.
SheetHead head_of(const std::vector<SheetSource>& sources, const std::vector<PropertySheet>& sheets) {
    SheetHead made;
    std::uint64_t bytes = 0;
    std::chrono::milliseconds length{0};
    std::vector<std::string> kinds;

    for (const SheetSource& one : sources) {
        if (!foldered(one.entry)) bytes += one.entry.size;

        if (one.described != nullptr && one.described->properties.duration) length += *one.described->properties.duration;

        kinds.push_back(one.described != nullptr && one.described->streams.size() == 1 ? sound_short(one.described->streams.front()) : one.described != nullptr ? one.described->type : kind_of(one.entry));
    }

    const bool alike = std::all_of(kinds.begin(), kinds.end(), [&kinds](const std::string& one) { return one == kinds.front(); });

    made.title = said::sheet::many(sources.size(), std::to_string(sources.size()));
    made.line = dotted({tal::text::size(bytes), length.count() > 0 ? said::sheet::together(clocked(length)) : std::string{}, alike && !kinds.front().empty() ? said::sheet::all(kinds.front()) : std::string{}});

    std::set<std::size_t> odd;
    std::vector<std::string> why;

    made.chips = tallied(sheets, {"sound.format", "sound.sampling", "sound.channels", "photo.dimensions", "document.version", "file.kind"}, odd, why);

    if (!odd.empty()) {
        std::string names;

        for (const std::size_t at : odd) names += (names.empty() ? "" : ", ") + std::string{sources[at].entry.where.name()};

        std::string reasons;

        for (const std::string& one : why) reasons += (reasons.empty() ? "" : ", ") + one;

        made.standing = said::sheet::odd(odd.size(), std::to_string(odd.size()), reasons, names);
    }

    if (std::string verdicts = verdicts_counted(sources); !verdicts.empty()) made.standing = dotted({verdicts, made.standing});

    if (std::string brainz = brainz_counted(sources); !brainz.empty()) made.standing = dotted({made.standing, brainz});

    made.loading = std::any_of(sources.begin(), sources.end(), [](const SheetSource& one) { return one.brainz != nullptr && one.brainz->state == Brainz::State::asking; });

    return made;
}

// The sections of a description, by its medium: a film's (or any with tracks) General, Video,
// Audio, Subtitles, Chapters and Attachments (what changes locked for a container other than
// Matroska); a sound's Tags, Sound and Covers; a photo; a PDF. What changes the content is locked
// for a file that cannot be written.
std::vector<SheetSection> media_sections(const SheetSource& source) {
    const tal::meta::Description& one = *source.described;
    const Medium medium = medium_of(one);
    std::vector<SheetSection> made;

    switch (medium == Medium::none && !one.streams.empty() ? Medium::video : medium) {
        case Medium::video: {
            made.push_back(general_section(source.entry, one));

            for (SheetSection& section : track_sections(one, source.entry.size)) made.push_back(std::move(section));

            if (!one.chapters.empty()) made.push_back(chapters_section(one));

            if (!one.attachments.empty()) made.push_back(attachments_section(one));

            if (!matroska(one))
                for (SheetSection& section : made) lock_all(section, said::sheet::locked::format());

            break;
        }
        case Medium::sound: made = sound_sections(source); break;
        case Medium::photo: made.push_back(photo_section(one)); break;
        case Medium::pdf: made.push_back(document_section(one)); break;
        case Medium::none: break;
    }

    if (unwritable(source.entry))
        for (SheetSection& section : made) lock_all(section, said::sheet::locked::readonly());

    return made;
}

// The section MediaInfo of `entry` described by `one`: a group for each section of its report
// (`report_of`) under its heading, a row for each field the text has, as the text says it.
SheetSection mediainfo_section(const tal::fs::Entry& entry, const tal::meta::Description& one) {
    const Report report = report_of(entry, one);
    SheetSection made{"mediainfo", said::sheet::sections::mediainfo(), {}};

    for (std::size_t at = 0; at < report.sections.size(); ++at) {
        const ReportSection& section = report.sections[at];
        SheetGroup group{section_title(section), {}};

        for (const ReportField& field : section.fields)
            if (!field.text.empty()) group.rows.push_back(SheetRow{"mediainfo." + std::to_string(at) + "." + field.key, field_name(field.key), field.text, {}, RowKind::read});

        if (!group.rows.empty()) made.groups.push_back(std::move(group));
    }

    return made;
}

}

// What several values that differ are, as a row says them (`differing_values`).
std::string differing(const std::vector<std::string>& values) { return differing_values(values); }

// Whether the entries of `row` hold it otherwise: its values are not all one.
bool differs(const SheetRow& row) { return std::any_of(row.values.begin(), row.values.end(), [&row](const std::string& one) { return one != row.values.front(); }); }

// The key of the episode `number` of the season `season`, as its rows name it: "S01E02".
std::string episode_key(int season, int number) {
    char made[16];

    (void)std::snprintf(made, sizeof made, "S%02dE%02d", season, number);

    return made;
}

// The row of `key` in `sheet`, or none.
const SheetRow* row_in(const PropertySheet& sheet, const std::string& key) {
    for (const SheetSection& section : sheet.sections)
        for (const SheetGroup& group : section.groups)
            for (const SheetRow& row : group.rows)
                if (row.key == key) return &row;

    return nullptr;
}

// `sheet` read only, as for entries of the system's trash: every row that could be changed only
// read, and the rows that do something (`RowKind::action`) gone.
PropertySheet frozen(PropertySheet sheet) {
    for (SheetSection& section : sheet.sections)
        for (SheetGroup& group : section.groups) {
            std::erase_if(group.rows, [](const SheetRow& row) { return row.kind == RowKind::action; });

            for (SheetRow& row : group.rows) row.kind = RowKind::read;
        }

    return sheet;
}

// The sheet of `source`: its head (`head_of`), the sections of its media as far as its
// description tells them (`media_sections`), those of its item when it is one (the description,
// the numbers, the files and the poster, the seasons of a series, the twins), the file on the disk,
// and what MediaInfo would say of it (`mediainfo_section`).
PropertySheet sheet_of(const SheetSource& source) {
    PropertySheet made;

    made.head = head_of(source);

    if (source.described != nullptr)
        for (SheetSection& section : media_sections(source)) made.sections.push_back(std::move(section));

    if (source.item != nullptr) {
        made.sections.push_back(nfo_section(*source.item));
        made.sections.push_back(identity_section(source.identities, source.imdb_rating, source.item->kind != NfoKind::episode && source.item->kind != NfoKind::artist));

        for (SheetSection& section : files_sections(*source.item)) made.sections.push_back(std::move(section));

        if (source.item->kind == NfoKind::tvshow) {
            static const std::vector<Telecast> none;
            static const std::set<int> closed;

            made.sections.push_back(seasons_section(*source.item, source.telecasts != nullptr ? *source.telecasts : none, source.open_seasons != nullptr ? *source.open_seasons : closed));
        }

        if (std::optional<SheetSection> print = print_section(source)) made.sections.push_back(std::move(*print));

        if (std::optional<SheetSection> review = review_section(source)) made.sections.push_back(std::move(*review));
    }

    made.sections.push_back(file_section(source));

    if (!foldered(source.entry)) made.sections.back().groups.push_back(sums_group(source));

    if (source.described != nullptr && !foldered(source.entry)) made.sections.push_back(mediainfo_section(source.entry, *source.described));

    return made;
}

// The sheet of `sources`: of one, its own (`sheet_of`); of several, one sheet of what they hold
// together. The sections of their media when they are all of one medium, then the file without its
// name; each row by its key out of theirs (`merged`), a group with rows of each one's own split in
// two, the shared rows first. The head sums them up (`head_of`). An item's sections are not there.
PropertySheet sheet_of(const std::vector<SheetSource>& sources) {
    if (sources.size() == 1) return sheet_of(sources.front());

    PropertySheet made;

    if (sources.empty()) return made;

    std::vector<PropertySheet> sheets;
    std::optional<Medium> medium;
    bool alike = true;

    for (const SheetSource& one : sources) {
        PropertySheet sheet;
        const Medium own = one.described != nullptr ? medium_of(*one.described) : Medium::none;

        if (!medium) medium = own;
        else if (*medium != own) alike = false;

        if (one.described != nullptr) sheet.sections = media_sections(one);

        sheet.sections.push_back(file_section(one));
        sheets.push_back(std::move(sheet));
    }

    for (const PropertySheet& sheet : sheets)
        for (const SheetSection& section : sheet.sections) {
            if (!alike && section.id != "file") continue;

            auto there = std::find_if(made.sections.begin(), made.sections.end(), [&section](const SheetSection& held) { return held.id == section.id; });

            if (there == made.sections.end()) {
                made.sections.push_back(SheetSection{section.id, section.name, {}});
                there = std::prev(made.sections.end());
            }

            for (const SheetGroup& group : section.groups) {
                auto kept = std::find_if(there->groups.begin(), there->groups.end(), [&group](const SheetGroup& held) { return held.title == group.title; });

                if (kept == there->groups.end()) {
                    there->groups.push_back(SheetGroup{group.title, {}});
                    kept = std::prev(there->groups.end());
                }

                for (const SheetRow& row : group.rows) {
                    if (row.key == "file.name" || row.key == "file.where" || row.key == "file.target") continue;

                    if (std::none_of(kept->rows.begin(), kept->rows.end(), [&row](const SheetRow& held) { return held.key == row.key; })) kept->rows.push_back(SheetRow{row.key, row.label, {}, {}, row.kind});
                }
            }
        }

    for (SheetSection& section : made.sections) {
        std::vector<SheetGroup> groups;

        for (SheetGroup& group : section.groups) {
            SheetGroup shared{group.title, {}};
            SheetGroup each{said::sheet::groups::each(group.title), {}};

            for (const SheetRow& row : group.rows) {
                std::vector<const SheetRow*> rows;

                for (const PropertySheet& sheet : sheets) rows.push_back(row_in(sheet, row.key));

                SheetRow one = merged(rows);

                (one.own ? each : shared).rows.push_back(std::move(one));
            }

            if (!each.rows.empty() && !shared.rows.empty()) shared.title = said::sheet::groups::shared(group.title);

            if (!shared.rows.empty()) groups.push_back(std::move(shared));

            if (!each.rows.empty()) groups.push_back(std::move(each));
        }

        section.groups = std::move(groups);
    }

    std::erase_if(made.sections, [](const SheetSection& one) { return one.groups.empty(); });

    if (std::optional<SheetRow> album = album_row(sources))
        for (SheetSection& section : made.sections)
            if (section.id == "loudness" && !section.groups.empty()) section.groups.front().rows.push_back(std::move(*album));

    compare_brainz(sources, sheets, made);
    made.head = head_of(sources, sheets);

    return made;
}

}
