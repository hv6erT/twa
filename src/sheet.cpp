#include "sheet.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string_view>
#include <utility>

#include "tal/text.hpp"

#include "info.hpp"
#include "mediasaid.hpp"
#include "nfo.hpp"
#include "options.hpp"
#include "said.hpp"

// The sheet of a card of media properties: what a file and its media are, in sections (General,
// Video, Audio, Subtitles, Chapters, Attachments, the description of an item of a library, its
// numbers at the sources, the file on the disk), each of groups of rows, and a head that sums the
// film up. The rows say each value with an aside of its finer detail, and what kind of value it
// is: read only, a text or a flag, which the editing of the card will change.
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

// The language of a stream: its BCP 47 tag or code as the file gives it, "und" (undetermined)
// when it gives none.
std::string language_said(const Stream& one) { return one.language.empty() ? std::string{"und"} : one.language; }

// What kind of code the language of a stream is: one of three letters, or none, is of ISO 639-2;
// any other (two letters, or with subtags) a tag of BCP 47.
std::string language_kind(const Stream& one) { return one.language.empty() || (one.language.size() == 3 && one.language.find('-') == std::string::npos) ? "ISO 639-2" : "BCP 47"; }

// The codec of a sound as it is sold (Dolby TrueHD with Dolby Atmos), else its codec with its
// profile.
std::string sound_named(const Stream& one) { return one.commercial.empty() ? one.codec + (one.profile.empty() ? "" : " " + one.profile) : one.commercial; }

// The letters of a code of a language in capitals, as the head shows them (PL, EN).
std::string capitals(std::string code) {
    for (char& one : code)
        if (one >= 'a' && one <= 'z') one = static_cast<char>(one - 'a' + 'A');

    return code;
}

// The title of the group of the `number`th track of the section `section`, with what tells it
// apart after it.
std::string numbered(const std::string& section, std::size_t number, const std::string& rest) { return section + " #" + std::to_string(number) + (rest.empty() ? "" : " · " + rest); }

// The HDR of a picture in a word: Dolby Vision with its profile, HDR10, HLG; empty for SDR.
std::string hdr_named(const Stream& one) {
    if (one.dolby_vision) return "Dolby Vision " + std::to_string(one.dolby_vision->profile);

    if (one.transfer == tal::meta::Transfer::pq) return "HDR10";

    if (one.transfer == tal::meta::Transfer::hlg) return "HLG";

    return {};
}

// The rows of the flags of a track: on by default, forced (not for a picture), for the hard of
// hearing and a commentary (for sound and subtitles); each as the file sets it, off when it says
// nothing.
void flagged(std::vector<SheetRow>& rows, const std::string& key, const Stream& one) {
    rows.push_back(SheetRow{key + ".default", said::sheet::names::by_default(), flag_said(one.by_default.value_or(false)), {}, RowKind::flag});

    if (one.kind == Stream::Kind::video) return;

    rows.push_back(SheetRow{key + ".forced", said::sheet::names::forced(), flag_said(one.forced.value_or(false)), {}, RowKind::flag});
    rows.push_back(SheetRow{key + ".hearing", said::sheet::names::hearing(), flag_said(one.hearing_impaired.value_or(false)), {}, RowKind::flag});
    rows.push_back(SheetRow{key + ".commentary", said::sheet::names::commentary(), flag_said(one.commentary.value_or(false)), {}, RowKind::flag});
}

// The rows of the name and the language of a track, both texts.
void named(std::vector<SheetRow>& rows, const std::string& key, const Stream& one) {
    rows.push_back(SheetRow{key + ".name", said::sheet::names::track_name(), one.name, {}, RowKind::text});
    rows.push_back(SheetRow{key + ".language", said::sheet::names::language(), language_said(one), language_kind(one), RowKind::text});
}

// The bitrate of a track with its bytes and the mode of its bitrate beside it.
SheetRow bitrate_row(const std::string& key, const Stream& one) {
    std::string aside;

    if (one.bitrate_mode) aside = *one.bitrate_mode == tal::meta::BitrateMode::constant ? said::info::constant() : said::info::varying();

    if (one.peak_bitrate) aside = dotted({aside, said::info::peak(bitrate_said(*one.peak_bitrate))});

    if (one.bytes) aside = dotted({aside, tal::text::size(*one.bytes)});

    return SheetRow{key + ".bitrate", said::info::names::bitrate(), one.bitrate ? bitrate_said(*one.bitrate) : std::string{}, aside, RowKind::read};
}

// The group of a picture, the `number`th: its codec, profile, size and aspect, frames, depth and
// sampling of colours, HDR, colours, bitrate, encoder, name, language and flag.
SheetGroup picture_group(const Stream& one, std::size_t number) {
    const std::string key = "video" + std::to_string(number);
    SheetGroup made{numbered(said::sheet::sections::video(), number, dotted({one.codec, hdr_named(one)})), {}};
    std::vector<SheetRow>& rows = made.rows;
    const std::string size = one.width && one.height ? said::info::pixels(std::to_string(*one.width), std::to_string(*one.height)) : std::string{};
    const std::string colours = colours_said(one);
    const std::string hdr = hdr_said(one);

    rows.push_back(SheetRow{key + ".codec", said::sheet::names::codec(), one.codec, {}, RowKind::read});
    rows.push_back(SheetRow{key + ".profile", said::info::names::profile(), one.profile, {}, RowKind::read});
    rows.push_back(SheetRow{key + ".size", said::sheet::names::resolution(), size, one.aspect ? said::sheet::aspect(aspect_said(*one.aspect)) : std::string{}, RowKind::read});
    rows.push_back(SheetRow{key + ".frames", said::info::names::frames(), frames_said(one), {}, RowKind::read});
    rows.push_back(SheetRow{key + ".depth", said::sheet::names::depth(), dotted({one.depth ? said::info::bits(std::to_string(*one.depth)) : std::string{}, one.chroma}), {}, RowKind::read});
    rows.push_back(SheetRow{key + ".hdr", said::info::names::hdr(), hdr, {}, RowKind::read});
    rows.push_back(SheetRow{key + ".colours", said::info::names::colours(), colours, {}, RowKind::read});
    rows.push_back(bitrate_row(key, one));
    rows.push_back(SheetRow{key + ".encoder", said::info::names::encoder(), one.encoder, one.settings, RowKind::read});
    named(rows, key, one);
    flagged(rows, key, one);

    return made;
}

// The group of a sound, the `number`th: its codec, channels, sampling, bitrate, delay, encoder,
// name, language and flags.
SheetGroup sound_group(const Stream& one, std::size_t number) {
    const std::string key = "audio" + std::to_string(number);
    const std::string channels = one.channels ? channelled(*one.channels) : std::string{};
    SheetGroup made{numbered(said::sheet::sections::audio(), number, dotted({language_said(one), sound_named(one) + (channels.empty() ? "" : " " + channels)})), {}};
    std::vector<SheetRow>& rows = made.rows;
    std::string sampling;

    if (one.rate) sampling = said::info::kilohertz(tal::text::number(*one.rate / 1000.0, *one.rate % 1000 == 0 ? 0 : 1));

    if (one.depth) sampling = dotted({sampling, said::info::bits(std::to_string(*one.depth))});

    rows.push_back(SheetRow{key + ".codec", said::sheet::names::codec(), sound_named(one), one.lossless.value_or(false) ? said::info::lossless() : std::string{}, RowKind::read});
    rows.push_back(SheetRow{key + ".channels", said::info::names::channels(), channels, one.layout, RowKind::read});
    rows.push_back(SheetRow{key + ".sampling", said::info::names::sampling(), sampling, {}, RowKind::read});
    rows.push_back(bitrate_row(key, one));
    rows.push_back(SheetRow{key + ".delay", said::sheet::names::delay(), one.delay ? said::sheet::milliseconds(std::to_string(one.delay->count())) : std::string{}, said::sheet::after_picture(), RowKind::read});
    rows.push_back(SheetRow{key + ".encoder", said::info::names::encoder(), one.encoder, one.settings, RowKind::read});
    named(rows, key, one);
    flagged(rows, key, one);

    return made;
}

// The group of subtitles, the `number`th: their format with the count of their entries, name,
// language and flags.
SheetGroup words_group(const Stream& one, std::size_t number) {
    const std::string key = "subtitles" + std::to_string(number);
    SheetGroup made{numbered(said::sheet::sections::subtitles(), number, dotted({language_said(one), one.codec})), {}};
    std::vector<SheetRow>& rows = made.rows;
    const std::string entries = one.frames ? said::info::entries(*one.frames, tal::text::number(static_cast<double>(*one.frames), 0)) : std::string{};

    rows.push_back(SheetRow{key + ".format", said::sheet::names::format(), one.codec, entries, RowKind::read});
    named(rows, key, one);
    flagged(rows, key, one);

    return made;
}

// The section General: the container with its version, the title of the file (a text, since
// Matroska keeps one), the length, size and overall bitrate, when and by what it was written, its
// id.
SheetSection general_section(const tal::fs::Entry& entry, const tal::meta::Description& one) {
    SheetGroup group{said::sheet::groups::container(), {}};
    std::vector<SheetRow>& rows = group.rows;
    const tal::meta::Container container = one.container.value_or(tal::meta::Container{});
    const std::optional<std::chrono::milliseconds> length = one.properties.duration;
    const auto [brief, bytes] = sized(entry.size);
    std::string bitrate;

    if (one.properties.bitrate) bitrate = bitrate_said(*one.properties.bitrate);
    else if (length && length->count() > 0) bitrate = bitrate_said(static_cast<std::uint32_t>(std::min(8.0 * static_cast<double>(entry.size) * 1000.0 / static_cast<double>(length->count()), 4e9)));

    const bool matroska = container.format == "Matroska" || container.format == "WebM";
    const std::string application = container.application.empty() ? container.library : container.application;

    rows.push_back(SheetRow{"general.format", said::info::names::container(), container.version.empty() ? container.format : said::info::versioned(container.format, container.version), one.type, RowKind::read});
    rows.push_back(SheetRow{"general.title", said::info::names::title(), tagged(one, {"title"}), {}, matroska ? RowKind::text : RowKind::read});
    rows.push_back(SheetRow{"general.duration", said::info::names::duration(), length ? clocked_exactly(*length) : std::string{}, length ? seconds_said(*length) : std::string{}, RowKind::read});
    rows.push_back(SheetRow{"general.size", said::info::names::size(), brief, bytes, RowKind::read});
    rows.push_back(SheetRow{"general.bitrate", said::info::names::bitrate(), bitrate, bitrate.empty() ? std::string{} : said::sheet::overall(), RowKind::read});
    rows.push_back(SheetRow{"general.encoded", said::info::names::encoded(), container.made ? tal::text::date(*container.made, tal::text::Style::stamp) : std::string{}, {}, RowKind::read});
    rows.push_back(SheetRow{"general.application", said::info::names::application(), application, container.library == application ? std::string{} : container.library, RowKind::read});
    rows.push_back(SheetRow{"general.id", said::sheet::names::id(), container.id, {}, RowKind::read});

    return SheetSection{"general", said::sheet::sections::general(), {std::move(group)}};
}

// The sections of the tracks: one group for each picture, sound and subtitles, numbered among
// those of their kind; a kind without a track has no section.
std::vector<SheetSection> track_sections(const tal::meta::Description& one) {
    SheetSection pictures{"video", said::sheet::sections::video(), {}};
    SheetSection sounds{"audio", said::sheet::sections::audio(), {}};
    SheetSection words{"subtitles", said::sheet::sections::subtitles(), {}};

    for (const Stream& stream : one.streams) {
        switch (stream.kind) {
            case Stream::Kind::video: pictures.groups.push_back(picture_group(stream, pictures.groups.size() + 1)); break;
            case Stream::Kind::audio: sounds.groups.push_back(sound_group(stream, sounds.groups.size() + 1)); break;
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
        group.rows.push_back(SheetRow{"chapter" + std::to_string(at + 1), std::string{number} + " · " + clocked_exactly(chapter.start), chapter.title, chapter.language, RowKind::text});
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

// The section of the description (NFO) of an item, each field a text; none when the item has no
// description twa can read.
std::optional<SheetSection> nfo_section(const Item& item) {
    if (!item.described) return std::nullopt;

    SheetGroup group{said::sheet::groups::nfo(std::string{item.nfo.name()}), {}};

    for (const Field field : nfo_fields(item.kind)) group.rows.push_back(SheetRow{"nfo." + std::to_string(static_cast<int>(field)), field_said(field), nfo_value(*item.described, field), {}, RowKind::text});

    return SheetSection{"nfo", said::sheet::sections::nfo(), {std::move(group)}};
}

// The section of the numbers of an item at the sources; none without a number.
std::optional<SheetSection> identity_section(const std::vector<Identity>& identities) {
    if (identities.empty()) return std::nullopt;

    SheetGroup group{said::sheet::groups::numbers(), {}};

    for (const Identity& one : identities) group.rows.push_back(SheetRow{"identity." + one.kind, source_named(one.kind), one.id, {}, RowKind::read});

    return SheetSection{"identity", said::sheet::sections::identity(), {std::move(group)}};
}

// The section of the file on the disk: the rows of the Info of one entry without its media
// (`properties_of`), those that the Info changes texts.
SheetSection file_section(const tal::fs::Entry& entry) {
    SheetGroup group{said::sheet::groups::file(), {}};

    for (const Property& one : properties_of({entry}, {}, 0)) {
        const std::string key = "file." + std::to_string(static_cast<int>(one.field));

        group.rows.push_back(SheetRow{key, one.label, one.value == "—" ? std::string{} : one.value, {}, one.editable ? RowKind::text : RowKind::read});
    }

    return SheetSection{"file", said::sheet::sections::file(), {std::move(group)}};
}

// The head: the title (the item's, else the file's own, else its name), a line of the year, the
// original title and the director from the description, the chips of the picture (size, codec,
// HDR, frames), the length, the sounds, the subtitles, the size with the bitrate; and the state of
// the item with what it holds.
SheetHead head_of(const SheetSource& source) {
    SheetHead made;
    const tal::meta::Description* one = source.described;
    const Nfo* nfo = source.item != nullptr && source.item->described ? &*source.item->described : nullptr;
    const std::string own = one != nullptr ? tagged(*one, {"title"}) : std::string{};
    const std::string nfo_title = nfo != nullptr ? nfo_value(*nfo, Field::nfo_title) : std::string{};

    made.title = !nfo_title.empty() ? nfo_title : !own.empty() ? own : std::string{source.entry.where.name()};

    if (nfo != nullptr) {
        const std::string year = nfo_value(*nfo, Field::nfo_year);
        const std::string original = nfo_value(*nfo, Field::nfo_original);
        const std::string director = nfo_value(*nfo, Field::nfo_director);

        made.line = dotted({year.empty() ? std::string{} : "(" + year + ")", original == made.title ? std::string{} : original, director.empty() ? std::string{} : said::sheet::directed(director)});
    }

    if (one != nullptr) {
        if (const Stream* picture = picture_of(*one)) {
            if (picture->width && picture->height) made.chips.push_back(std::to_string(*picture->width) + "×" + std::to_string(*picture->height));

            const std::string profile = picture->profile.substr(0, picture->profile.find('@'));

            made.chips.push_back(picture->codec + (profile.empty() ? "" : " " + profile));

            if (const std::string hdr = hdr_named(*picture); !hdr.empty()) made.chips.push_back(hdr);

            if (picture->frame_rate && picture->frame_rate->denominator != 0) {
                const double rate = static_cast<double>(picture->frame_rate->numerator) / picture->frame_rate->denominator;

                made.chips.push_back(said::info::frame_rate(tal::text::number(rate, picture->frame_rate->denominator == 1 ? 0 : 3)));
            }
        }

        if (one->properties.duration) made.chips.push_back(clocked(*one->properties.duration));

        std::vector<std::string> words;

        for (const Stream& stream : one->streams) {
            if (stream.kind == Stream::Kind::audio) {
                const std::string channels = stream.channels ? " " + channelled(*stream.channels) : std::string{};

                made.chips.push_back(dotted({sound_named(stream) + channels, capitals(stream.language)}));
            } else if (stream.kind == Stream::Kind::subtitle) {
                words.push_back((stream.language.empty() ? stream.codec : capitals(stream.language)) + (stream.forced.value_or(false) ? " " + said::info::flags::forced() : std::string{}));
            }
        }

        if (!words.empty()) {
            std::string listed;

            for (const std::string& word : words) listed += (listed.empty() ? "" : ", ") + word;

            made.chips.push_back(said::sheet::subtitles_chip(listed));
        }
    }

    std::string bitrate;

    if (one != nullptr && one->properties.duration && one->properties.duration->count() > 0)
        bitrate = bitrate_said(static_cast<std::uint32_t>(std::min(8.0 * static_cast<double>(source.entry.size) * 1000.0 / static_cast<double>(one->properties.duration->count()), 4e9)));

    made.chips.push_back(dotted({tal::text::size(source.entry.size), bitrate}));

    std::vector<std::string> notes{source.standing};

    if (nfo != nullptr) notes.push_back(said::sheet::described());

    for (const Identity& identity : source.identities) notes.push_back(source_named(identity.kind) + " " + identity.id);

    if (one != nullptr && !one->chapters.empty()) notes.push_back(said::sheet::chapters_note(one->chapters.size(), std::to_string(one->chapters.size())));

    made.standing = dotted(notes);

    return made;
}

}

// The sheet of `source`: its head (`head_of`), then the sections General, Video, Audio,
// Subtitles, Chapters and Attachments as far as its description tells them, the description and
// numbers of its item when it is one, and the file on the disk. A section without rows is left out.
PropertySheet sheet_of(const SheetSource& source) {
    PropertySheet made;

    made.head = head_of(source);

    if (source.described != nullptr) {
        const tal::meta::Description& one = *source.described;

        made.sections.push_back(general_section(source.entry, one));

        for (SheetSection& section : track_sections(one)) made.sections.push_back(std::move(section));

        if (!one.chapters.empty()) made.sections.push_back(chapters_section(one));

        if (!one.attachments.empty()) made.sections.push_back(attachments_section(one));
    }

    if (source.item != nullptr)
        if (std::optional<SheetSection> nfo = nfo_section(*source.item)) made.sections.push_back(std::move(*nfo));

    if (std::optional<SheetSection> numbers = identity_section(source.identities)) made.sections.push_back(std::move(*numbers));

    made.sections.push_back(file_section(source.entry));

    return made;
}

}
