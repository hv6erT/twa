#include "info.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <initializer_list>
#include <tuple>
#include <utility>
#include <variant>

#include "tal/clock.hpp"
#include "tal/document.hpp"
#include "tal/key.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "evidence.hpp"
#include "itemforms.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "photos.hpp"
#include "said.hpp"

namespace twa {

namespace {

// The rights the letters `letters` (as rwxr-xr-x) say, in three octal digits; what is not a
// letter of rights counts as none.
std::string octal_of(std::string_view letters) {
    unsigned made = 0;

    for (std::size_t at = 0; at < 9 && at < letters.size(); ++at)
        if (letters[at] != '-') made |= 1U << (8 - at);

    char text[8] = {};

    (void)std::snprintf(text, sizeof text, "%03o", made);

    return text;
}

// Whether `one` is a folder, or a link to one.
bool foldered(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// How many of `entries` are files rather than folders.
std::size_t files_shown(const std::vector<tal::fs::Entry>& entries) { return static_cast<std::size_t>(std::count_if(entries.begin(), entries.end(), [](const tal::fs::Entry& one) { return !foldered(one); })); }

// The name of `one` as the card shows it: the last part, or the whole path for a root.
std::string named(const tal::fs::Entry& one) { return one.where.name().empty() ? one.where.text() : std::string{one.where.name()}; }

// The path an Info record keeps, if it keeps one.
std::optional<tal::Path> path_of(const tal::json::Value& record) {
    if (record.kind() != tal::json::Kind::object) return std::nullopt;

    const tal::json::Value* path = record.find("path");

    if (path == nullptr || path->kind() != tal::json::Kind::string || path->string().empty()) return std::nullopt;

    return tal::Path::restored(path->string());
}

// What kind of entry `one` is, as the card says it.
std::string kind_of(const tal::fs::Entry& one) {
    switch (one.type) {
        case tal::fs::Type::folder: return said::info::folder();
        case tal::fs::Type::file: return said::info::file();
        case tal::fs::Type::link: return said::info::link();
        case tal::fs::Type::device: return said::info::device();
        case tal::fs::Type::other: break;
    }

    return said::info::other();
}

// The value every one of `entries` has by `value`, or "different" when they differ; nothing for no
// entries.
template <typename F>
std::string shared(const std::vector<tal::fs::Entry>& entries, F value) {
    if (entries.empty()) return {};

    const std::string first = value(entries.front());

    for (const tal::fs::Entry& one : entries)
        if (value(one) != first) return said::info::different();

    return first;
}

// "[x]" when every one of `entries` has the attribute `flag`, "[ ]" when none has it, "[-]" when
// some have.
template <typename F>
std::string ticked(const std::vector<tal::fs::Entry>& entries, F flag) {
    const auto on = static_cast<std::size_t>(std::count_if(entries.begin(), entries.end(), flag));

    return on == entries.size() ? "[x]" : on == 0 ? "[ ]" : "[-]";
}

// The digits of `text` from `at` as a number, `at` moved past them; none without a digit there.
std::optional<int> number_at(std::string_view text, std::size_t& at) {
    int made = 0;
    const auto [end, fault] = std::from_chars(text.data() + at, text.data() + text.size(), made);

    if (fault != std::errc{} || end == text.data() + at) return std::nullopt;

    at = static_cast<std::size_t>(end - text.data());

    return made;
}

// The kind of media a description tells: a photo, a film (a stream of pictures), a sound, a PDF,
// or none of them.
enum class Medium { none, photo, video, sound, pdf };

// The medium of `one`.
Medium medium_of(const tal::meta::Description& one) {
    if (one.photo) return Medium::photo;

    if (one.document) return Medium::pdf;

    if (std::any_of(one.streams.begin(), one.streams.end(), [](const tal::meta::Stream& stream) { return stream.kind == tal::meta::Stream::Kind::video; })) return Medium::video;

    if (one.properties.duration || one.properties.rate || one.type.starts_with("audio/")) return Medium::sound;

    return Medium::none;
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

// A size of a page in points as its name (A4, A5, A3, Letter, Legal) when it is one, standing or
// lying, else in millimetres.
std::string paged(const tal::meta::Sheet& one) {
    const double wide = one.width * 25.4 / 72;
    const double high = one.height * 25.4 / 72;
    constexpr std::array<std::tuple<std::string_view, double, double>, 5> known{{{"A4", 210, 297}, {"A5", 148, 210}, {"A3", 297, 420}, {"Letter", 216, 279}, {"Legal", 216, 356}}};
    const auto near = [](double one_side, double other) { return std::abs(one_side - other) < 2.5; };

    for (const auto& [name, short_side, long_side] : known)
        if ((near(wide, short_side) && near(high, long_side)) || (near(wide, long_side) && near(high, short_side))) return std::string{name};

    return said::info::millimetres(tal::text::number(std::round(wide), 0), tal::text::number(std::round(high), 0));
}

// The orientation `one` of EXIF as words: as it stands, turned right, upside down, turned left,
// and each of them mirrored.
std::string turned_text(std::uint8_t one) {
    switch (one) {
        case 2: return said::info::orientations::mirrored();
        case 3: return said::info::orientations::upside();
        case 4: return said::info::orientations::mirrored_upside();
        case 5: return said::info::orientations::mirrored_left();
        case 6: return said::info::orientations::right();
        case 7: return said::info::orientations::mirrored_right();
        case 8: return said::info::orientations::left();
        default: return said::info::orientations::normal();
    }
}

// The value of a photo's rating as stars, ★★★★☆, or that it was rejected.
std::string starred(std::optional<std::int64_t> rating) {
    if (!rating) return "☆☆☆☆☆";

    if (*rating < 0) return said::info::rejected();

    std::string made;

    for (std::int64_t one = 1; one <= 5; ++one) made += one <= *rating ? "★" : "☆";

    return made;
}

// The names of attachments the card lists; the count tells of the rest.
constexpr std::size_t most_named = 5;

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

// One value, or what several hold: theirs when they hold the same, else "different".
std::string agreed(const std::vector<std::string>& values) {
    if (values.empty()) return {};

    return std::all_of(values.begin(), values.end(), [&values](const std::string& one) { return one == values.front(); }) ? values.front() : said::info::different();
}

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

// The moment a photo was taken (ISO 8601, "2024-07-08T09:10:11" with an offset or without) as
// the language writes a moment, read as the time of the place where it was taken; none for text
// of another form.
std::optional<std::string> taken_stamp(std::string_view taken) {
    if (taken.size() < 19) return std::nullopt;

    std::string plain{taken.substr(0, 19)};

    plain[10] = ' ';

    const std::optional<std::chrono::system_clock::time_point> when = stamped(plain);

    if (!when) return std::nullopt;

    return tal::text::date(*when, tal::text::Style::stamp);
}

// The rows of the media of the entries `described` (a description for each, none for a folder or
// what was not read): a head of the group, then the rows of what they are, when all those read
// are of one medium; each value what they all hold, "different" for the rest, the length of all of
// them summed. While `read` of the `files` are read, a row says so. A photo's time, caption,
// keywords, rating, author, copyright and orientation change.
std::vector<Property> media_properties(const std::vector<std::optional<tal::meta::Description>>& described, std::size_t read, std::size_t files) {
    std::vector<Property> made;
    std::vector<const tal::meta::Description*> all;

    for (const std::optional<tal::meta::Description>& one : described)
        if (one) all.push_back(&*one);

    const bool many = files > 1;

    if (many && read < files) made.push_back(Property{Field::reading, said::info::names::reading(), said::info::read(std::to_string(read), std::to_string(files)), false});

    if (all.empty()) return made;

    const Medium kind = medium_of(*all.front());

    if (kind == Medium::none || std::any_of(all.begin(), all.end(), [kind](const tal::meta::Description* one) { return medium_of(*one) != kind; })) return made;

    const auto each = [&all](auto value) {
        std::vector<std::string> values;

        for (const tal::meta::Description* one : all) values.push_back(value(*one));

        return agreed(values);
    };
    const auto row = [&made](Field field, std::string label, std::string value, bool editable = false) {
        if (!value.empty() || editable) made.push_back(Property{field, std::move(label), value.empty() ? std::string{"—"} : std::move(value), editable});
    };
    const auto summed = [&all]() {
        std::chrono::milliseconds total{0};

        for (const tal::meta::Description* one : all) total += one->properties.duration.value_or(std::chrono::milliseconds{0});

        return total.count() > 0 ? clocked(total) : std::string{};
    };

    switch (kind) {
        case Medium::photo: {
            made.push_back(Property{Field::group, (all.size() > 1 ? said::info::groups::photos() : said::info::groups::photo()), {}, false});
            row(Field::dimensions, said::info::names::dimensions(), each([](const tal::meta::Description& one) {
                return one.photo->width > 0 ? said::info::pixels(std::to_string(one.photo->width), std::to_string(one.photo->height)) : std::string{};
            }));
            row(Field::camera, said::info::names::camera(), each([](const tal::meta::Description& one) {
                const std::string& make = one.photo->make;
                const std::string& model = one.photo->model;

                return model.starts_with(make) || make.empty() ? model : model.empty() ? make : make + " " + model;
            }));
            row(Field::taken, said::info::names::taken(), each([](const tal::meta::Description& one) { return taken_stamp(one.photo->taken).value_or(std::string{}); }), true);
            row(Field::place, said::info::names::place(), each([](const tal::meta::Description& one) {
                if (!one.photo->place) return std::string{};

                const tal::meta::Place& at = *one.photo->place;

                return said::info::spot(tal::text::number(std::abs(at.latitude), 4), at.latitude < 0 ? "S" : "N", tal::text::number(std::abs(at.longitude), 4), at.longitude < 0 ? "W" : "E");
            }));
            row(Field::orientation, said::info::names::orientation(), each([](const tal::meta::Description& one) { return turned_text(one.photo->orientation); }), true);
            row(Field::rating, said::info::names::rating(), each([](const tal::meta::Description& one) { return starred(photo_rating(one)); }), true);
            row(Field::caption, said::info::names::caption(), each([](const tal::meta::Description& one) { return photo_text(one, PhotoField::caption).value_or(std::string{}); }), true);
            row(Field::keywords, said::info::names::keywords(), each([](const tal::meta::Description& one) { return photo_text(one, PhotoField::keywords).value_or(std::string{}); }), true);
            row(Field::author, said::info::names::author(), each([](const tal::meta::Description& one) { return photo_text(one, PhotoField::author).value_or(std::string{}); }), true);
            row(Field::copyright, said::info::names::copyright(), each([](const tal::meta::Description& one) { return photo_text(one, PhotoField::copyright).value_or(std::string{}); }), true);
            break;
        }
        case Medium::sound: {
            made.push_back(Property{Field::group, (all.size() > 1 ? said::info::groups::sounds() : said::info::groups::sound()), {}, false});
            row(Field::duration, said::info::names::duration(), summed());
            row(Field::sampling, said::info::names::sampling(), each([](const tal::meta::Description& one) {
                const tal::meta::Properties& is = one.properties;

                if (!is.rate) return std::string{};

                const std::string rate = said::info::kilohertz(tal::text::number(*is.rate / 1000.0, *is.rate % 1000 == 0 ? 0 : 1));

                return is.depth ? said::info::sampled(rate, std::to_string(*is.depth)) : rate;
            }));
            row(Field::channels, said::info::names::channels(), each([](const tal::meta::Description& one) { return one.properties.channels ? channelled(*one.properties.channels) : std::string{}; }));
            row(Field::bitrate, said::info::names::bitrate(), each([](const tal::meta::Description& one) {
                return one.properties.bitrate ? said::info::kilobits(tal::text::number(std::round(*one.properties.bitrate / 1000.0), 0)) : std::string{};
            }));
            row(Field::bitrate_mode, said::info::names::bitrate_mode(), each([](const tal::meta::Description& one) {
                if (one.streams.size() != 1 || !one.streams.front().bitrate_mode) return std::string{};

                return *one.streams.front().bitrate_mode == tal::meta::BitrateMode::constant ? said::info::constant() : said::info::varying();
            }));
            row(Field::encoder, said::info::names::encoder(), each([](const tal::meta::Description& one) {
                if (one.streams.size() != 1) return std::string{};

                const tal::meta::Stream& sound = one.streams.front();

                return sound.settings.empty() ? sound.encoder : sound.encoder + " · " + sound.settings;
            }));
            row(Field::title, said::info::names::title(), each([](const tal::meta::Description& one) { return tagged(one, {"tit2", "title", "©nam"}); }));
            row(Field::artist, said::info::names::artist(), each([](const tal::meta::Description& one) { return tagged(one, {"tpe1", "artist", "©art"}); }));
            row(Field::album, said::info::names::album(), each([](const tal::meta::Description& one) { return tagged(one, {"talb", "album", "©alb"}); }));
            row(Field::year, said::info::names::year(), each([](const tal::meta::Description& one) { return tagged(one, {"tdrc", "tyer", "date", "year", "©day"}); }));
            row(Field::genre, said::info::names::genre(), each([](const tal::meta::Description& one) { return tagged(one, {"tcon", "genre", "©gen"}); }));
            row(Field::cover, said::info::names::cover(), each([](const tal::meta::Description& one) { return one.pictures.empty() ? said::info::none() : said::info::held_picture(one.pictures.front().type); }));
            break;
        }
        case Medium::video: {
            made.push_back(Property{Field::group, (all.size() > 1 ? said::info::groups::videos() : said::info::groups::video()), {}, false});
            row(Field::duration, said::info::names::duration(), summed());
            row(Field::container, said::info::names::container(), each([](const tal::meta::Description& one) {
                if (!one.container) return std::string{};

                return one.container->version.empty() ? one.container->format : said::info::versioned(one.container->format, one.container->version);
            }));
            row(Field::application, said::info::names::application(), each([](const tal::meta::Description& one) {
                if (!one.container) return std::string{};

                const std::string& application = one.container->application;
                const std::string& library = one.container->library;

                return library.empty() || library == application ? application : application.empty() ? library : application + " · " + library;
            }));
            row(Field::encoded, said::info::names::encoded(), each([](const tal::meta::Description& one) {
                return one.container && one.container->made ? tal::text::date(*one.container->made, tal::text::Style::stamp) : std::string{};
            }));

            const auto pictured = [](auto value) {
                return [value](const tal::meta::Description& one) {
                    const tal::meta::Stream* picture = picture_of(one);

                    return picture == nullptr ? std::string{} : value(*picture);
                };
            };

            row(Field::profile, said::info::names::profile(), each(pictured([](const tal::meta::Stream& one) { return one.profile; })));
            row(Field::frames, said::info::names::frames(), each(pictured(frames_said)));
            row(Field::aspect, said::info::names::aspect(), each(pictured([](const tal::meta::Stream& one) { return one.aspect ? aspect_said(*one.aspect) : std::string{}; })));
            row(Field::chroma, said::info::names::chroma(), each(pictured([](const tal::meta::Stream& one) { return one.chroma; })));
            row(Field::hdr, said::info::names::hdr(), each(pictured(hdr_said)));
            row(Field::colours, said::info::names::colours(), each(pictured(colours_said)));
            row(Field::encoder, said::info::names::encoder(), each(pictured([](const tal::meta::Stream& one) { return one.encoder; })));
            row(Field::settings, said::info::names::settings(), each(pictured([](const tal::meta::Stream& one) { return one.settings; })));
            row(Field::chapters, said::info::names::chapters(), each([](const tal::meta::Description& one) {
                return one.chapters.empty() ? std::string{} : std::to_string(one.chapters.size());
            }));
            row(Field::attachments, said::info::names::attachments(), each([](const tal::meta::Description& one) {
                if (one.attachments.empty()) return std::string{};

                std::string names;

                for (std::size_t at = 0; at < one.attachments.size() && at < most_named; ++at) names += (at == 0 ? "" : ", ") + one.attachments[at].name;

                return std::to_string(one.attachments.size()) + " · " + names + (one.attachments.size() > most_named ? ", …" : "");
            }));

            const auto streams = [](const tal::meta::Description& one, tal::meta::Stream::Kind wanted) {
                std::string made_text;

                for (const tal::meta::Stream& stream : one.streams) {
                    if (stream.kind != wanted) continue;

                    std::string said_stream = stream.codec;

                    if (wanted == tal::meta::Stream::Kind::audio) said_stream = stream.commercial.empty() ? stream.codec + (stream.profile.empty() ? "" : " " + stream.profile) : stream.commercial;

                    if (wanted == tal::meta::Stream::Kind::video) {
                        if (stream.width && stream.height) said_stream += " " + std::to_string(*stream.width) + "×" + std::to_string(*stream.height);

                        if (stream.depth) said_stream += " · " + said::info::bits(std::to_string(*stream.depth));

                        if (stream.transfer == tal::meta::Transfer::pq) said_stream += " · HDR10";
                        else if (stream.transfer == tal::meta::Transfer::hlg) said_stream += " · HLG";
                    } else if (wanted == tal::meta::Stream::Kind::audio) {
                        if (stream.channels) said_stream += " " + channelled(*stream.channels);

                        if (!stream.language.empty()) said_stream += " · " + stream.language;
                    } else {
                        said_stream = stream.language.empty() ? stream.codec : stream.language;

                        if (stream.frames) said_stream += " · " + said::info::entries(*stream.frames, tal::text::number(static_cast<double>(*stream.frames), 0));
                    }

                    said_stream += track_said(stream);

                    made_text += (made_text.empty() ? "" : wanted == tal::meta::Stream::Kind::subtitle ? ", " : "; ") + said_stream;
                }

                return made_text;
            };

            row(Field::video, said::info::names::video(), each([&streams](const tal::meta::Description& one) { return streams(one, tal::meta::Stream::Kind::video); }));
            row(Field::audio, said::info::names::audio(), each([&streams](const tal::meta::Description& one) { return streams(one, tal::meta::Stream::Kind::audio); }));
            row(Field::subtitles, said::info::names::subtitles(), each([&streams](const tal::meta::Description& one) { return streams(one, tal::meta::Stream::Kind::subtitle); }));
            row(Field::cover, said::info::names::cover(), each([](const tal::meta::Description& one) { return one.pictures.empty() ? said::info::none() : said::info::held_picture(one.pictures.front().type); }));
            break;
        }
        case Medium::pdf: {
            made.push_back(Property{Field::group, (all.size() > 1 ? said::info::groups::pdfs() : said::info::groups::pdf()), {}, false});
            row(Field::version, said::info::names::version(), each([](const tal::meta::Description& one) { return one.document->version; }));
            row(Field::pages, said::info::names::pages(), each([](const tal::meta::Description& one) { return std::to_string(one.document->pages); }));
            row(Field::page_size, said::info::names::page_size(), each([](const tal::meta::Description& one) { return one.document->sheets.empty() ? std::string{} : paged(one.document->sheets.front()); }));
            row(Field::text_pages, said::info::names::text_pages(), each([](const tal::meta::Description& one) {
                return said::info::of(std::to_string(one.document->with_text), std::to_string(one.document->pages));
            }));
            row(Field::bookmarks, said::info::names::bookmarks(), each([](const tal::meta::Description& one) { return std::to_string(one.document->bookmarks); }));
            row(Field::encrypted, said::info::names::encrypted(), each([](const tal::meta::Description& one) { return one.document->encrypted ? said::info::yes() : said::info::no(); }));
            break;
        }
        case Medium::none: break;
    }

    if (std::any_of(all.begin(), all.end(), [](const tal::meta::Description* one) { return one->damaged; }))
        made.push_back(Property{Field::damaged, said::info::names::damaged(), said::info::damaged(), false});

    return made;
}

// The moment `text` says in local time: a day as 2026-11-18, 18.11.2026 or 11/18/2026 (the way
// of the separator tells which), then if it likes the time as 14:52 or 14:52:07, with AM or PM
// after the American day; none for text that is not such a moment or names no real one (31.02).
std::optional<std::chrono::system_clock::time_point> stamped(std::string_view text) {
    const std::string_view trimmed = tal::text::trimmed(text);
    std::size_t at = 0;
    const std::optional<int> first = number_at(trimmed, at);

    if (!first || at >= trimmed.size()) return std::nullopt;

    const char separator = trimmed[at];

    if (separator != '-' && separator != '.' && separator != '/') return std::nullopt;

    ++at;

    const std::optional<int> second = number_at(trimmed, at);

    if (!second || at >= trimmed.size() || trimmed[at] != separator) return std::nullopt;

    ++at;

    const std::optional<int> third = number_at(trimmed, at);

    if (!third) return std::nullopt;

    std::tm made{};

    made.tm_year = (separator == '-' ? *first : *third) - 1900;
    made.tm_mon = (separator == '-' ? *second : separator == '.' ? *second : *first) - 1;
    made.tm_mday = separator == '-' ? *third : separator == '.' ? *first : *second;
    made.tm_isdst = -1;

    if (at < trimmed.size() && (trimmed[at] == ' ' || trimmed[at] == 'T')) {
        ++at;

        const std::optional<int> hours = number_at(trimmed, at);

        if (!hours || at >= trimmed.size() || trimmed[at] != ':') return std::nullopt;

        ++at;

        const std::optional<int> minutes = number_at(trimmed, at);

        if (!minutes) return std::nullopt;

        made.tm_hour = *hours;
        made.tm_min = *minutes;

        if (at < trimmed.size() && trimmed[at] == ':') {
            ++at;

            const std::optional<int> seconds = number_at(trimmed, at);

            if (!seconds) return std::nullopt;

            made.tm_sec = *seconds;
        }

        const std::string rest = tal::text::lowered(tal::text::trimmed(trimmed.substr(at)));

        if (separator == '/' && (rest == "am" || rest == "pm")) {
            if (made.tm_hour < 1 || made.tm_hour > 12) return std::nullopt;

            made.tm_hour = made.tm_hour % 12 + (rest == "pm" ? 12 : 0);
            at = trimmed.size();
        }
    }

    if (at != trimmed.size()) return std::nullopt;

    const std::tm wanted = made;
    const std::time_t moment = std::mktime(&made);

    if (moment == static_cast<std::time_t>(-1) || made.tm_year != wanted.tm_year || made.tm_mon != wanted.tm_mon || made.tm_mday != wanted.tm_mday ||
        made.tm_hour != wanted.tm_hour || made.tm_min != wanted.tm_min || made.tm_sec != wanted.tm_sec)
        return std::nullopt;

    return std::chrono::system_clock::from_time_t(moment);
}

// The rights `rights` as rwxr-xr-x.
std::string rights_text(std::uint16_t rights) {
    std::string made;

    for (int bit = 8; bit >= 0; --bit) made += (rights >> bit & 1U) != 0 ? "rwx"[(8 - bit) % 3] : '-';

    return made;
}

// A card of the properties of `entry`, alone or following a folder card, or of the entries marked
// there when there are several, as `files` gives them. The card tells `Moved` when it shows other
// entries; it keeps the properties picked for copying (`pick`) and tells `PropertyAsked` when a
// property is to be changed or the picked ones copied.
InfoCard::InfoCard(tal::Port<tal::fs::Files> files, std::optional<tal::fs::Entry> entry) : files_(std::move(files)) {
    if (!entry) return;

    entries_.push_back(std::move(*entry));
    described_.resize(1);
    looks_.run(read(generation_));
}

// Stops the look-ups before the rest goes.
InfoCard::~InfoCard() { looks_.cancel(); }

// An Info out of its record in a layout: its id, the card it follows, and the entry it showed,
// looked up again.
std::shared_ptr<InfoCard> InfoCard::restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record) {
    auto made = std::make_shared<InfoCard>(std::move(files));

    made->named_from(record);
    made->followed_from(record);

    if (const std::optional<tal::Path> path = path_of(record)) made->looks_.run(made->looked({*path}, made->generation_));

    return made;
}

// "Info" with the arrow to the pane followed; while nothing is followed, "Info" with the name, or
// with the count of several.
std::string InfoCard::title() const {
    if (!source_id().empty() || entries_.empty()) return arrowed(said::info::title());

    if (entries_.size() > 1) return said::info::title() + ": " + said::info::count(entries_.size(), std::to_string(entries_.size()));

    return said::info::title() + ": " + named(entries_.front());
}

// The Info as the layout keeps it: its kind and id, the entry and the card followed.
tal::json::Value InfoCard::saved() const {
    tal::json::Value made = recorded();

    if (entries_.size() == 1) made.put("path", std::string{entries_.front().where.stored()});

    followed_into(made);

    return made;
}

// A view of the card for a pane.
std::shared_ptr<View> InfoCard::viewed() { return std::make_shared<InfoView>(std::static_pointer_cast<InfoCard>(shared_from_this())); }

// The properties of `entries`, in order, each with its name, its value and whether it changes. One
// entry: its name, folder, kind, size (not of a folder; the bytes beside it when it is told
// shorter), last change, birth when known, then its rights where the system gives them or else
// read-only, hidden and system, and the target of a link. Several: how many, their folder, the size
// of their files, and the last change, birth, rights or attributes they share ("different", or [-]
// for an attribute some have). Then the rows of their media as far as `described` (`read` of them)
// tells.
std::vector<Property> properties_of(const std::vector<tal::fs::Entry>& entries, const std::vector<std::optional<tal::meta::Description>>& described, std::size_t read) {
    std::vector<Property> made;
    const auto stamp = [](const std::chrono::system_clock::time_point& when) { return tal::text::date(when, tal::text::Style::stamp); };
    const auto sized = [](std::uint64_t bytes) {
        const std::string brief = tal::text::size(bytes);
        const std::string whole = tal::text::number(static_cast<double>(bytes), 0);

        return brief == whole + " B" || brief == whole + "\u00a0B" ? brief : said::info::size_value(brief, whole);
    };

    if (entries.empty()) return made;

    const bool many = entries.size() > 1;
    const bool rights = std::all_of(entries.begin(), entries.end(), [](const tal::fs::Entry& one) { return one.rights.has_value(); });
    const bool born = std::all_of(entries.begin(), entries.end(), [](const tal::fs::Entry& one) { return one.created.has_value(); });

    if (many) {
        std::uint64_t bytes = 0;

        for (const tal::fs::Entry& one : entries)
            if (!foldered(one)) bytes += one.size;

        made.push_back(Property{Field::marked, said::info::names::marked(), said::info::count(entries.size(), std::to_string(entries.size())), false});
        made.push_back(Property{Field::where, said::info::names::where(), shared(entries, [](const tal::fs::Entry& one) { return one.where.parent().text(); }), false});
        made.push_back(Property{Field::size, said::info::names::size(), sized(bytes), false});
    } else {
        const tal::fs::Entry& one = entries.front();

        made.push_back(Property{Field::name, said::info::names::name(), named(one), true});
        made.push_back(Property{Field::where, said::info::names::where(), one.where.parent().text(), false});
        made.push_back(Property{Field::kind, said::info::names::kind(), kind_of(one), false});

        if (!foldered(one)) made.push_back(Property{Field::size, said::info::names::size(), sized(one.size), false});
    }

    made.push_back(Property{Field::modified, said::info::names::modified(), shared(entries, [&stamp](const tal::fs::Entry& one) { return stamp(one.modified); }), true});

    if (born) made.push_back(Property{Field::created, said::info::names::created(), shared(entries, [&stamp](const tal::fs::Entry& one) { return stamp(*one.created); }), false});

    if (rights) {
        made.push_back(Property{Field::rights, said::info::names::rights(), shared(entries, [](const tal::fs::Entry& one) {
                                    char octal[8];

                                    (void)std::snprintf(octal, sizeof octal, "%03o", static_cast<unsigned>(*one.rights & 0777U));

                                    return said::info::rights_value(rights_text(*one.rights), octal);
                                }),
                                true});
    } else {
        made.push_back(Property{Field::readonly, said::info::names::readonly(), ticked(entries, [](const tal::fs::Entry& one) { return one.attributes.readonly; }), true});
        made.push_back(Property{Field::hidden, said::info::names::hidden(), ticked(entries, [](const tal::fs::Entry& one) { return one.attributes.hidden; }), true});
        made.push_back(Property{Field::system, said::info::names::system(), ticked(entries, [](const tal::fs::Entry& one) { return one.attributes.system; }), true});
    }

    if (!many && entries.front().target) made.push_back(Property{Field::target, said::info::names::target(), entries.front().target->text(), false});

    std::vector<Property> media = media_properties(described, read, files_shown(entries));

    made.insert(made.end(), std::make_move_iterator(media.begin()), std::make_move_iterator(media.end()));

    return made;
}

// The properties of the entries shown, with those of their media read so far (`properties_of`);
// for an item of a library, its rows first (`item_properties`) and those of its file under them.
std::vector<Property> InfoCard::properties() const {
    std::vector<Property> made = item_properties();

    if (!made.empty()) made.push_back(Property{Field::group, said::item::file(), {}, false, {}});

    std::vector<Property> own = properties_of(entries_, described_, read_);

    made.insert(made.end(), std::make_move_iterator(own.begin()), std::make_move_iterator(own.end()));

    return made;
}

// Whether the media of the entries shown are still being read.
bool InfoCard::reading() const { return read_ < files_shown(entries_); }

// The properties as lines of text, "name: value"; with no entry, that there is nothing to show.
std::vector<std::string> InfoCard::lines() const {
    std::vector<std::string> made;

    for (const Property& one : properties())
        if (one.field != Field::group) made.push_back(one.label + ": " + one.value);

    if (made.empty()) made.push_back(said::preview::nothing());

    return made;
}

// Picks the property `one` for copying, or puts it back (`Moved`, so that the views show it).
void InfoCard::pick(Field one) {
    if (!picked_.erase(one)) picked_.insert(one);

    Moved made;

    told(made);
}

// Tells `PropertyAsked`: the program is to turn the attribute `one`, to give the property `one` the
// value `text`, or to copy those picked; a field of the description of an item, or the title of its
// episode `key`, the card writes itself (`describe`, `episode_named`). A photo turned counts as
// turned at once, until it is read again, so that the next turn goes on from there.
void InfoCard::ask(PropertyAsked::What what, Field one, std::string text, std::string key) {
    if (what == PropertyAsked::What::set && item_ && one >= Field::nfo_title && one <= Field::nfo_plot) {
        describe({{one, std::move(text)}});

        return;
    }

    if (what == PropertyAsked::What::set && item_ && one == Field::episode) {
        writes_.run(episode_named(std::move(key), std::move(text)));

        return;
    }

    PropertyAsked made{what, one, std::move(text), std::move(key)};

    told(made);

    if (what != PropertyAsked::What::set || one != Field::orientation || (made.text != "left" && made.text != "right")) return;

    for (std::optional<tal::meta::Description>& held_one : described_)
        if (held_one && held_one->photo) held_one->photo->orientation = turned(held_one->photo->orientation, made.text == "right");
}

// Tells `PropertyRefused`: the program could not give the property `one` the value `text`, for
// `why`; the views change it again from there.
void InfoCard::refused(Field one, std::string text, std::string why, std::string key) const {
    PropertyRefused made{one, std::move(text), std::move(why), std::move(key)};

    told(made);
}

// Looks the entries shown up again, after their properties changed.
void InfoCard::relook() {
    std::vector<tal::Path> paths;

    for (const tal::fs::Entry& one : entries_) paths.push_back(one.where);

    looks_.run(looked(std::move(paths), ++generation_));
}

// Shows the entry at `where`, looked up, in the place of those shown: after the one shown was
// renamed in a card that follows nothing.
void InfoCard::look(tal::Path where) {
    looks_.run(looked({std::move(where)}, ++generation_));
}

// Shows `entry` (and those marked beside it, when several are marked in the card followed).
void InfoCard::shown(std::optional<tal::fs::Entry> entry) {
    const FolderCard* from = source();
    std::vector<tal::fs::Entry> marked = from != nullptr ? from->marked() : std::vector<tal::fs::Entry>{};

    if (marked.size() > 1) {
        held(std::move(marked));

        return;
    }

    std::vector<tal::fs::Entry> one;

    if (entry) one.push_back(std::move(*entry));

    held(std::move(one));
}

// The marks of the card followed changed: the entries shown follow.
void InfoCard::marked() {
    if (const FolderCard* from = source()) shown(from->current());
}

// Shows the entries at `where` looked up anew, as long as nothing else was shown meanwhile
// (`generation`); one no longer there is left out.
tal::Task<void> InfoCard::looked(std::vector<tal::Path> where, std::uint64_t generation) {
    std::vector<tal::fs::Entry> found;

    for (const tal::Path& one : where) {
        try {
            tal::Task<tal::fs::Entry> looking = files_->look(one);

            found.push_back(co_await std::move(looking));
        } catch (const tal::Trouble&) {
        }
    }

    if (generation != generation_) co_return;

    held(std::move(found));
}

// Holds `entries` as those shown: the title follows, and the views (`Moved`). What they are is read
// anew (`read`), and a single one as an item of a library (`itemized`); an entry shown before keeps
// what it was meanwhile, so that its rows stay put.
void InfoCard::held(std::vector<tal::fs::Entry> entries) {
    std::vector<std::optional<tal::meta::Description>> kept(entries.size());

    for (std::size_t at = 0; at < entries.size(); ++at)
        for (std::size_t was = 0; was < entries_.size() && was < described_.size(); ++was)
            if (entries[at].where.same(entries_[was].where)) kept[at] = described_[was];

    if (entries.size() != 1 || !item_ || !entries.front().where.same(item_->where)) {
        item_.reset();
        telecasts_.clear();
        open_seasons_.clear();

        if (!poster_picture_.empty()) {
            poster_picture_.clear();
            ++pictured_;
        }
    }

    entries_ = std::move(entries);
    described_ = std::move(kept);
    read_ = 0;
    ++generation_;
    retitled();
    looks_.run(read(generation_));

    if (entries_.size() == 1) looks_.run(itemized(entries_.front(), generation_));

    Moved made;

    told(made);
}

// Reads what the files shown are (`tal::meta::described`), one after another, as long as nothing
// else is shown meanwhile (`generation`); a file that cannot be read is nothing. The views hear
// `Moved` after the first file, then after every 25th and the last one.
tal::Task<void> InfoCard::read(std::uint64_t generation) {
    for (std::size_t at = 0; at < entries_.size(); ++at) {
        if (generation != generation_) co_return;

        if (foldered(entries_[at])) continue;

        const tal::Path where = entries_[at].where;
        std::optional<tal::meta::Description> found;

        try {
            tal::Task<tal::meta::Description> reading = tal::meta::described(where, files_);

            found = co_await std::move(reading);
        } catch (const tal::Trouble&) {
        }

        if (generation != generation_) co_return;

        described_[at] = std::move(found);
        ++read_;

        if (read_ == 1 || read_ % 25 == 0 || read_ == files_shown(entries_)) {
            Moved made;

            told(made);
        }
    }
}

// The note under the row of `field` while it changes, its value `value` (the rights as rwx) in
// `many` entries.
std::string noted_how(Field field, const std::string& value, bool many) {
    switch (field) {
        case Field::rights: return said::info::rights_note(octal_of(value));
        case Field::modified:
        case Field::taken: return said::info::day_note();
        case Field::rating: return said::info::rating_note();
        case Field::keywords: return many ? said::info::keywords_note() : said::info::text_note();
        default: return said::info::text_note();
    }
}

// The rows of an Info view: the mark of a property picked for copying, its name (the part "hint"),
// its value and ✎ with a space after it where it changes (the part "own"); under the property being
// changed, a row of the note that tells how (the part "hint"), or why the value is refused (the
// part "warn").
class InfoView::Rows : public tal::Model {
public:
    // Shows `properties`, those of `picked` marked, with no note.
    void set(std::vector<Property> properties, std::set<Field> picked) {
        properties_ = std::move(properties);
        picked_ = std::move(picked);
        note_.reset();
        told(tal::Changes{tal::Changes::Kind::reset});
    }

    // Puts the note `text` under the row of the property `under` (a refusal when `wrong`), or
    // takes the note away without `under`.
    void noted(std::optional<std::size_t> under, std::string text = {}, bool wrong = false) {
        if (under) note_ = Note{*under, std::move(text), wrong};
        else note_.reset();

        told(tal::Changes{tal::Changes::Kind::reset});
    }

    // The property on `row`, or none on the note and past the end.
    [[nodiscard]] const Property* at(std::size_t row) const {
        if (note_ && row == note_->under + 1) return nullptr;

        const std::size_t index = note_ && row > note_->under + 1 ? row - 1 : row;

        return index < properties_.size() ? &properties_[index] : nullptr;
    }

    // The row of the property `field` (of the key `key`, where several share the field), or none.
    [[nodiscard]] std::optional<std::size_t> row_of(Field field, const std::string& key = {}) const {
        for (std::size_t index = 0; index < properties_.size(); ++index)
            if (properties_[index].field == field && (key.empty() || properties_[index].key == key)) return note_ && index > note_->under ? index + 1 : index;

        return std::nullopt;
    }

    // The text of the note, or nothing without one.
    [[nodiscard]] std::string note() const { return note_ ? note_->text : std::string{}; }

    [[nodiscard]] std::size_t rows() const override { return properties_.size() + (note_ ? 1 : 0); }

    // The text of the row `row` in the column `column`.
    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const Property* one = at(row);

        if (one == nullptr) return column == 0 ? tal::Entry{"  " + note_->text, note_->wrong ? "warn" : "hint", {}, tal::Elide::end, true} : tal::Entry{};

        if (one->field == Field::group) return column == 0 ? tal::Entry{"   ── " + one->label + " ──", "group", {}, tal::Elide::end, true} : tal::Entry{};

        switch (column) {
            case 0: return tal::Entry{picked_.contains(one->field) ? "•" : " ", "own", {}, tal::Elide::none, false};
            case 1: return tal::Entry{one->label, "hint", {}, tal::Elide::end, false};
            case 2: return tal::Entry{one->value, {}, {}, tal::Elide::end, false};
            default: return tal::Entry{one->editable ? "✎ " : "", "own", {}, tal::Elide::none, false};
        }
    }

private:
    struct Note {
        std::size_t under = 0;
        std::string text;
        bool wrong = false;
    };

    std::vector<Property> properties_;
    std::set<Field> picked_;
    std::optional<Note> note_;
};

// The table of an Info view: a table whose field of changing, while there is one, stands over the
// value of the row of the property changed.
class InfoView::Sheet : public tal::Table {
public:
    // The columns of the rows: the mark, the name, the value, ✎.
    explicit Sheet(std::shared_ptr<Rows> rows)
        : tal::Table(std::move(rows), std::vector<tal::Heading>{{std::string{}, tal::Share{0, pick_wide}, tal::Edge::start},
                                                               {std::string{}, tal::Share{0, label_wide}, tal::Edge::start},
                                                               {std::string{}, tal::Share{1, 10}, tal::Edge::start},
                                                               {std::string{}, tal::Share{0, edit_wide}, tal::Edge::end}}) {}

    // The row whose value the field covers, or none.
    std::optional<std::size_t> covered;

    // Whether the field takes the focus once it is laid out.
    bool focusing = false;

protected:
    // The rows, then the field over the value of the row covered, while that row is seen; a field
    // whose row is not seen gets no room.
    void arrange(tal::Area inside) override {
        tal::Table::arrange(inside);

        for (tal::Node& one : children()) {
            const bool seen = covered && *covered >= top() && *covered < top() + window();
            const int x = pick_wide + label_wide + 2;
            const int wide = inside.size.wide - x - edit_wide - 1;

            if (!seen || wide <= 0) {
                one.placed(tal::Area{inside.at, {0, 0}});

                continue;
            }

            one.placed(tal::Area{{inside.at.x + x, inside.at.y + static_cast<int>(*covered - top())}, {wide, 1}});
        }
    }

private:
    static constexpr int pick_wide = 2;
    static constexpr int label_wide = 18;
    static constexpr int edit_wide = 3;
};

// A view of an Info card, in the class "info-view": the card's properties in a table without
// titles, shown anew whenever the card shows other entries, and how to use it. Space picks the
// property under the cursor for copying or puts it back; Ctrl+C asks to copy those picked (the one
// under the cursor without any); the heads of groups and the row of reading are neither. Enter or
// a double click on a property that changes: an attribute turns at once, a photo turns right, the
// rest is changed in the row itself (`edit`). On a photo's rating a digit 0 to 5 gives it at once,
// on its orientation ← and → turn it.
InfoView::InfoView(std::shared_ptr<InfoCard> card) : View(card), rows_(std::make_shared<Rows>()) {
    add_class("info-view");

    tal::Column& column = children().add<tal::Column>();

    column.share(tal::Share{1, 0});
    poster_ = &column.children().add<PosterPicture>();
    sheet_ = &column.children().add<Sheet>(rows_);
    sheet_->heading = false;
    sheet_->share(tal::Share{1, 3});

    hint_ = &column.children().add<tal::Label>(said::info::hint());
    hint_->add_class("hint");
    hint_->wrap = true;

    hooks_.add(card->on<Moved>([this](Moved&) { reshown(); }));
    hooks_.add(card->on<PropertyRefused>([this](PropertyRefused& what) {
        const std::optional<std::size_t> row = rows_->row_of(what.field, what.key);
        const Property* one = row ? rows_->at(*row) : nullptr;

        if (one != nullptr && one->editable) edit(*one, what.text, what.reason);
    }));
    hooks_.add(sheet_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        const Property* one = rows_->at(what.row);

        if (one == nullptr || editor_ != nullptr) return;

        if (item_picked(*one)) return;

        if (!one->editable) return;

        if (one->field == Field::readonly || one->field == Field::hidden || one->field == Field::system) info().ask(PropertyAsked::What::toggle, one->field);
        else if (one->field == Field::orientation) info().ask(PropertyAsked::What::set, one->field, "right");
        else edit(*one);
    }));
    hooks_.add(sheet_->on<tal::Changed>([this](tal::Changed& what) {
        if (editor_ == nullptr || !what.of(sheet_->current) || sheet_->covered == *sheet_->current) return;

        const std::size_t to = *sheet_->current;
        const std::size_t from = *sheet_->covered;

        if (to == from + 1) {
            sheet_->current = from;

            return;
        }

        if (given()) sheet_->current = to > from ? to - 1 : to;
        else sheet_->current = from;
    }));
    hooks_.add(sheet_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (editor_ != nullptr) return;

        const Property* one = rows_->at(*sheet_->current);
        const bool mark = one != nullptr && one->field != Field::group && one->field != Field::reading;
        const char32_t typed = what.key.mods() == tal::Mods{} ? what.key.letter() : 0;
        const tal::Code code = what.key.mods() == tal::Mods{} ? what.key.code() : tal::Code::none;

        if (typed == U'p' && info().item() && info().item()->kind != NfoKind::episode) {
            what.take();
            info().ask_item(ItemAsked::What::poster);
        } else if (one != nullptr && one->field == Field::season && (code == tal::Code::left || code == tal::Code::right)) {
            what.take();

            if (one->label.starts_with("▾") == (code == tal::Code::left)) info().toggle_season(std::stoi(one->key));
        } else if (what.key == *tal::Key::from_string("Space")) {
            what.take();

            if (mark) info().pick(one->field);
        } else if (what.key == tal::Key{U'c', tal::Mods{.ctrl = true}}) {
            what.take();

            if (mark) info().ask(PropertyAsked::What::copy, one->field);
        } else if (one != nullptr && one->editable && one->field == Field::rating && typed >= U'0' && typed <= U'5') {
            what.take();
            info().ask(PropertyAsked::What::set, one->field, std::string(1, static_cast<char>(typed)));
        } else if (one != nullptr && one->editable && one->field == Field::orientation && (code == tal::Code::left || code == tal::Code::right)) {
            what.take();

            info().ask(PropertyAsked::What::set, one->field, code == tal::Code::left ? "left" : "right");
        }
    }));
    reshown();
}

// The card shown.
InfoCard& InfoView::info() const { return static_cast<InfoCard&>(card()); }

// Enter on a row of an item that does something other than change in its row: a number opens the
// page of the item at its source, a file opens, the poster asks for the posters of the source,
// "fill from the source" asks for its description, a season opens or closes; whether it was such.
bool InfoView::item_picked(const Property& one) {
    switch (one.field) {
        case Field::identity: {
            const std::size_t colon = one.key.find(':');

            if (colon == std::string::npos) return true;

            const std::string kind = one.key.substr(0, colon);
            const std::string id = one.key.substr(colon + 1);
            const bool series = info().item() && info().item()->kind == NfoKind::tvshow;
            std::string address;

            if (kind == "tmdb") address = std::string{"https://www.themoviedb.org/"} + (series ? "tv/" : "movie/") + id;
            else if (kind == "imdb") address = "https://www.imdb.com/title/" + id + "/";
            else if (kind == "wikidata") address = "https://www.wikidata.org/wiki/" + id;
            else if (kind == "tvmaze") address = "https://www.tvmaze.com/shows/" + id;
            else if (kind == "anilist") address = "https://anilist.co/anime/" + id;

            if (tal::Document* in = document(); in != nullptr && !address.empty()) in->follow(address);

            return true;
        }
        case Field::companion: info().open(one.key); return true;
        case Field::poster: info().ask_item(ItemAsked::What::poster); return true;
        case Field::nfo_fill: info().ask_item(ItemAsked::What::fill); return true;
        case Field::nfo_identify: info().ask_item(ItemAsked::What::identify); return true;
        case Field::season: info().toggle_season(std::stoi(one.key)); return true;
        case Field::item:
        case Field::nfo_foreign:
        case Field::missing: return true;
        default: return false;
    }
}

// The focus goes to the field of changing while there is one, else to the table.
void InfoView::focus_in() {
    if (editor_ == nullptr) sheet_->focus();
    else if (editor_->focusable()) editor_->focus();
    else sheet_->focusing = true;
}

// The table of the properties.
tal::Table& InfoView::table() const { return *sheet_; }

// The lines shown, in order.
std::vector<std::string> InfoView::lines() const { return info().lines(); }

// The property being changed in its row, or none.
std::optional<Field> InfoView::editing() const {
    if (editor_ == nullptr || !sheet_->covered) return std::nullopt;

    const Property* one = rows_->at(*sheet_->covered);

    return one != nullptr ? std::optional<Field>{one->field} : std::nullopt;
}

// The note under the row being changed, or nothing.
std::string InfoView::note() const { return rows_->note(); }

// Shows the card's properties in place of those shown, the cursor kept where it stood; a change
// going on is dropped, since the entries it changed may be others now.
void InfoView::reshown() {
    if (editor_ != nullptr) ended();

    const std::size_t at = *sheet_->current;

    rows_->set(info().properties(), info().picked());

    if (rows_->rows() != 0) sheet_->current = std::min(at, rows_->rows() - 1);

    hint_->text = info().item() ? said::item::hint() : said::info::hint();

    if (info().pictured() == pictured_) return;

    pictured_ = info().pictured();

    if (info().poster_picture().empty()) poster_->clear();
    else poster_->hold(info().poster_picture());
}

// Changes `one` in its row: a field over its value with `text` (its value as it stands without
// it) and, under the row, how it goes, or `why` the text was refused. The rights are changed by
// their letters: ← and → go along them, Space turns one, three octal digits give all of them;
// the day of the last change takes Ctrl+N for now.
void InfoView::edit(const Property& one, std::optional<std::string> text, std::string why) {
    if (editor_ != nullptr) ended();

    const bool rights = one.field == Field::rights;
    const bool day = one.field == Field::modified;
    const std::vector<tal::fs::Entry>& entries = info().entries();
    const std::vector<std::optional<tal::meta::Description>>& described = info().described();
    const bool many = entries.size() > 1;
    std::string value = one.value == said::info::different() || one.value == "—" ? std::string{} : one.value;

    if (rights && !entries.empty() && entries.front().rights) value = rights_text(*entries.front().rights);
    else if (day && !entries.empty()) value = tal::text::date(entries.front().modified, tal::text::Style::stamp);
    else if (one.field == Field::name && !entries.empty()) value = std::string{entries.front().where.name()};
    else if (one.field == Field::rating && !described.empty() && described.front() && !many) value = photo_rating(*described.front()) ? std::to_string(*photo_rating(*described.front())) : std::string{};

    first_ = value;
    digits_.clear();
    key_ = one.key;

    const std::optional<std::size_t> row = rows_->row_of(one.field, one.key);

    if (!row) return;

    const std::string note = !why.empty() ? why : noted_how(one.field, value, many);

    rows_->noted(*row, note, !why.empty());
    sheet_->current = *row;
    sheet_->covered = *row;
    editor_ = &sheet_->children().add<tal::Field>(text.value_or(value));
    editor_->share(tal::Share{1, 1});

    if (!why.empty()) editor_->add_class("wrong");

    const std::string& shown = *editor_->text;
    const std::size_t dot = one.field == Field::name && !entries.empty() && entries.front().type != tal::fs::Type::folder ? shown.rfind('.') : std::string::npos;

    editor_->cursor = rights ? 0 : dot != std::string::npos && dot > 0 ? dot : shown.size();
    editing_.add(editor_->on<tal::KeyEvent>([this](tal::KeyEvent& what) { keyed(what); }));
    editing_.add(editor_->on<tal::Arranged>([this](tal::Arranged&) {
        if (editor_ == nullptr || !sheet_->focusing || !editor_->focusable()) return;

        sheet_->focusing = false;
        editor_->focus();
    }));
    editing_.add(editor_->on<tal::Changed>([this](tal::Changed& what) {
        if (editor_ == nullptr || !what.of(editor_->text) || !editor_->has_class("wrong")) return;

        editor_->drop_class("wrong");

        if (const std::optional<Field> field = editing()) rows_->noted(sheet_->covered, noted_how(*field, *editor_->text, info().entries().size() > 1));
    }));
    sheet_->focusing = true;
}

// The keys of the field of changing: Enter takes the text (Ctrl+Enter replacing the keywords of
// several photos), Esc leaves it, ↑ ↓ and Tab take it and go on; in the rights, ← → go along the
// letters, Space turns one, the octal digits make the whole (three of them), and nothing else is
// typed; in a day, Ctrl+N writes the moment it is.
void InfoView::keyed(tal::KeyEvent& what) {
    const std::optional<Field> field = editing();

    if (!field) return;

    const tal::Code code = what.key.code();
    const bool plain = what.key.mods() == tal::Mods{};

    if (code == tal::Code::enter && (plain || what.key.mods() == tal::Mods{.ctrl = true})) {
        what.take();
        (void)given(!plain);

        return;
    }

    if (plain && code == tal::Code::escape) {
        what.take();
        ended();

        return;
    }

    if (plain && (code == tal::Code::up || code == tal::Code::down || code == tal::Code::tab)) {
        what.take();

        const std::size_t from = *sheet_->covered;

        if (!given()) return;

        if (code == tal::Code::up && from > 0) sheet_->current = from - 1;
        else if (code != tal::Code::up && from + 1 < rows_->rows()) sheet_->current = from + 1;

        return;
    }

    if ((*field == Field::modified || *field == Field::taken) && what.key == tal::Key{U'n', tal::Mods{.ctrl = true}}) {
        what.take();
        editor_->text = tal::text::date(std::chrono::system_clock::now(), tal::text::Style::stamp);
        editor_->cursor = editor_->text->size();

        return;
    }

    if (*field != Field::rights) return;

    if (plain && (code == tal::Code::left || code == tal::Code::right || code == tal::Code::home || code == tal::Code::end)) {
        what.take();

        const std::size_t at = *editor_->cursor;

        editor_->cursor = code == tal::Code::left ? (at == 0 ? 0 : at - 1) : code == tal::Code::right ? std::min<std::size_t>(at + 1, 8) : code == tal::Code::home ? 0 : 8;

        return;
    }

    what.take();

    const char32_t typed = what.key.mods() == tal::Mods{} || what.key.mods() == tal::Mods{.shift = true} ? what.key.letter() : 0;

    if (typed == 0) return;

    std::string letters = *editor_->text;

    if (typed == U' ' && letters.size() == 9) {
        const std::size_t at = std::min<std::size_t>(*editor_->cursor, 8);

        letters[at] = letters[at] == '-' ? "rwx"[at % 3] : '-';
        digits_.clear();
    } else if (typed >= U'0' && typed <= U'7') {
        digits_ += static_cast<char>(typed);

        if (digits_.size() < 3) return;

        unsigned made = 0;

        (void)std::from_chars(digits_.data(), digits_.data() + digits_.size(), made, 8);
        letters = rights_text(static_cast<std::uint16_t>(made));
        digits_.clear();
    } else {
        return;
    }

    const std::size_t at = *editor_->cursor;

    editor_->text = letters;
    editor_->cursor = at;
    rows_->noted(sheet_->covered, said::info::rights_note(octal_of(letters)));
}

// Takes the text of the field of changing: as it came, or empty where a value cannot be (a day,
// the rights, a rating), nothing is asked; empty text clears a caption, keywords, an author or a
// copyright of a photo; a name that cannot be one,
// a text that is no day or a rating that is no digit 0 to 5 is refused, the field turning red with
// the note why under it and staying; any other text is asked of the program (`PropertyAsked` to
// set, the rights in octal; the keywords of several photos added to theirs unless `replacing`),
// and the field goes. Whether the field went.
bool InfoView::given(bool replacing) {
    const std::optional<Field> field = editing();

    if (!field) return true;

    const std::string text = *editor_->text;

    const bool clears = *field == Field::caption || *field == Field::keywords || *field == Field::author || *field == Field::copyright || (*field >= Field::nfo_title && *field <= Field::nfo_plot);

    if (text == first_ || (text.empty() && *field != Field::name && !clears)) {
        ended();

        return true;
    }

    std::optional<std::string> why;

    if (*field == Field::name) why = flaw(text);
    else if ((*field == Field::modified || *field == Field::taken) && !stamped(text)) why = said::forms::date_wrong();
    else if (*field == Field::rating && (text.size() != 1 || text[0] < '0' || text[0] > '5')) why = said::info::rating_wrong();
    else if (*field == Field::nfo_year && !text.empty() && (text.size() != 4 || !std::all_of(text.begin(), text.end(), [](char one) { return one >= '0' && one <= '9'; }) || !plausible_year(std::stoi(text), this_year(tal::Port<tal::Clock>{}))))
        why = said::item::year_wrong();
    else if (*field == Field::nfo_runtime && !text.empty() && (text.size() > 4 || !std::all_of(text.begin(), text.end(), [](char one) { return one >= '0' && one <= '9'; }))) why = said::item::runtime_wrong();
    else if (*field == Field::episode) why = flaw(text);

    if (why) {
        editor_->add_class("wrong");
        rows_->noted(sheet_->covered, *why, true);

        return false;
    }

    const std::string asked = *field == Field::rights ? octal_of(text) : text;
    const bool adding = *field == Field::keywords && info().entries().size() > 1 && !replacing;

    const std::string key = key_;

    ended();
    info().ask(adding ? PropertyAsked::What::add : PropertyAsked::What::set, *field, asked, key);

    return true;
}

// Ends the change in the row: the field and the note go, the focus back to the table. The field is
// kept until the next change ends, since this may run in a handler of its own events.
void InfoView::ended() {
    if (editor_ == nullptr) return;

    editing_ = tal::Hooks{};

    tal::Field* going = editor_;

    editor_ = nullptr;
    sheet_->covered.reset();
    sheet_->focusing = false;
    rows_->noted(std::nullopt);
    gone_ = sheet_->children().remove(*going);
    sheet_->focus();
}

}
