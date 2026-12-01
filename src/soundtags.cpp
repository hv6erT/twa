#include "soundtags.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "tal/text.hpp"

// The fields of the tags of sound as twa names them, under the keys each scheme gives them (Vorbis,
// ID3v2, MP4, APE), the fields kept by their keys ("Inne pola"), and the texts of ReplayGain and of
// ISRC. A key is compared without regard to letter case, as Vorbis comments are; the © of MP4 keys
// comes in UTF-8, as tal reads it.
namespace twa {

namespace {

// A field of twa and its keys in small letters.
struct Named {
    std::string_view field;
    std::vector<std::string_view> keys;
};

// The fields of twa with their keys: those of the vocabulary that the rows of tags show.
const std::vector<Named>& named_fields() {
    static const std::vector<Named> made{
        {"title", {"tit2", "title", "\xC2\xA9nam"}},
        {"artist", {"tpe1", "artist", "\xC2\xA9" "art"}},
        {"album_artist", {"tpe2", "albumartist", "album artist", "aart"}},
        {"album", {"talb", "album", "\xC2\xA9" "alb"}},
        {"date", {"tdrc", "tyer", "tdat", "time", "trda", "date", "year", "\xC2\xA9" "day"}},
        {"genre", {"tcon", "genre", "\xC2\xA9gen", "gnre"}},
        {"track", {"trck", "tracknumber", "trkn", "track", "tracktotal", "totaltracks"}},
        {"disc", {"tpos", "discnumber", "disk", "disc", "disctotal", "totaldiscs"}},
        {"composer", {"tcom", "composer", "\xC2\xA9wrt"}},
        {"label", {"tpub", "label", "publisher", "----:com.apple.itunes:label"}},
        {"catalog", {"catalognumber", "txxx:catalognumber", "----:com.apple.itunes:catalognumber"}},
        {"isrc", {"tsrc", "isrc", "----:com.apple.itunes:isrc"}},
        {"track_gain", {"replaygain_track_gain", "txxx:replaygain_track_gain", "----:com.apple.itunes:replaygain_track_gain"}},
        {"track_peak", {"replaygain_track_peak", "txxx:replaygain_track_peak", "----:com.apple.itunes:replaygain_track_peak"}},
        {"album_gain", {"replaygain_album_gain", "txxx:replaygain_album_gain", "----:com.apple.itunes:replaygain_album_gain"}},
        {"album_peak", {"replaygain_album_peak", "txxx:replaygain_album_peak", "----:com.apple.itunes:replaygain_album_peak"}},
        {"musicbrainz",
         {"musicbrainz_trackid", "musicbrainz_albumid", "musicbrainz_releasegroupid", "musicbrainz_albumartistid", "ufid:http://musicbrainz.org", "txxx:musicbrainz album id",
          "txxx:musicbrainz release group id", "txxx:musicbrainz album artist id", "----:com.apple.itunes:musicbrainz track id", "----:com.apple.itunes:musicbrainz album id",
          "----:com.apple.itunes:musicbrainz release group id", "----:com.apple.itunes:musicbrainz album artist id"}},
        {"pictures", {"metadata_block_picture", "coverart", "coverartmime", "apic", "covr"}},
    };

    return made;
}

// The scheme of the name `said` (as `scheme_said` gives it).
std::optional<tal::meta::Scheme> scheme_named(std::string_view said) {
    if (said == "vorbis") return tal::meta::Scheme::vorbis;

    if (said == "id3v2") return tal::meta::Scheme::id3v2;

    if (said == "itunes") return tal::meta::Scheme::itunes;

    return std::nullopt;
}

// The number at the start of `text`, after spaces, with a sign (a U+2212 minus too) and a decimal
// point or comma, and what follows it with the spaces after it taken away; none without a number.
std::optional<std::pair<double, std::string>> number_and_rest(std::string_view text) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);

    std::string plain;

    if (text.starts_with("\xE2\x88\x92")) {
        plain = "-";
        text.remove_prefix(3);
    }

    std::size_t used = 0;

    for (const char one : text) {
        if ((one >= '0' && one <= '9') || one == '.' || ((one == '-' || one == '+') && plain.empty())) plain += one;
        else if (one == ',') plain += '.';
        else break;

        ++used;
    }

    char* end = nullptr;
    const double made = std::strtod(plain.c_str(), &end);

    if (plain.empty() || end != plain.c_str() + plain.size()) return std::nullopt;

    std::string rest{text.substr(used)};

    while (!rest.empty() && rest.front() == ' ') rest.erase(rest.begin());

    while (!rest.empty() && rest.back() == ' ') rest.pop_back();

    return std::pair{made, tal::text::lowered(rest)};
}

}

// The text of the field `field` of twa in `one` (the first key that holds it): composer, label,
// catalog, isrc, track_gain, track_peak, album_gain, album_peak, and those of the vocabulary.
std::string tag_text(const tal::meta::Description& one, std::string_view field) {
    const auto named = std::find_if(named_fields().begin(), named_fields().end(), [field](const Named& held) { return held.field == field; });

    if (named == named_fields().end()) return {};

    for (const std::string_view wanted : named->keys)
        for (const tal::meta::Field& held : one.fields) {
            const auto* text = std::get_if<std::string>(&held.value);

            if (text != nullptr && !text->empty() && tal::text::lowered(held.key) == wanted) return *text;
        }

    return {};
}

// Whether `key` is the key of a field that the rows of tags show by name or of a picture, so not
// one of the other fields.
bool vocabulary_key(std::string_view key) {
    const std::string lowered = tal::text::lowered(key);

    for (const Named& one : named_fields())
        if (std::find(one.keys.begin(), one.keys.end(), lowered) != one.keys.end()) return true;

    return lowered.starts_with("apic") || lowered.starts_with("ufid");
}

// Whether `scheme` is a scheme of tags of sound that tal writes fields into by their keys.
bool sound_scheme(tal::meta::Scheme scheme) { return scheme == tal::meta::Scheme::vorbis || scheme == tal::meta::Scheme::id3v2 || scheme == tal::meta::Scheme::itunes; }

// Whether tal writes the field `key` of `scheme` by its key: any Vorbis comment, the text frames
// and TXXX of ID3v2, the © items and the freeform items of MP4.
bool key_writable(tal::meta::Scheme scheme, std::string_view key) {
    if (scheme == tal::meta::Scheme::vorbis) return !key.empty() && key.find('=') == std::string_view::npos;

    if (scheme == tal::meta::Scheme::id3v2) {
        if (key.starts_with("TXXX:")) return true;

        return key.size() == 4 && key[0] == 'T' && key != "TXXX" && std::all_of(key.begin() + 1, key.end(), [](char one) { return (one >= 'A' && one <= 'Z') || (one >= '0' && one <= '9'); });
    }

    if (scheme == tal::meta::Scheme::itunes) return key.starts_with("----:") || (key.starts_with("\xC2\xA9") && key.size() == 5);

    return false;
}

// The name of `scheme` in the keys of rows.
std::string scheme_said(tal::meta::Scheme scheme) {
    switch (scheme) {
        case tal::meta::Scheme::vorbis: return "vorbis";
        case tal::meta::Scheme::id3v2: return "id3v2";
        case tal::meta::Scheme::itunes: return "itunes";
        default: return {};
    }
}

// The key of the row of the field `key` of `scheme`: "tags.raw:vorbis:ENCODER".
std::string raw_row_key(tal::meta::Scheme scheme, std::string_view key) { return "tags.raw:" + scheme_said(scheme) + ":" + std::string{key}; }

// The scheme and the key of the field of the row `row` ("tags.raw:id3v2:TXXX:SOURCE"); none for
// another row.
std::optional<std::pair<tal::meta::Scheme, std::string>> raw_of_row(std::string_view row) {
    if (!row.starts_with("tags.raw:")) return std::nullopt;

    row.remove_prefix(9);

    const std::size_t colon = row.find(':');

    if (colon == std::string_view::npos) return std::nullopt;

    const std::optional<tal::meta::Scheme> scheme = scheme_named(row.substr(0, colon));

    if (!scheme || colon + 1 >= row.size()) return std::nullopt;

    return std::pair{*scheme, std::string{row.substr(colon + 1)}};
}

// The values of the field `key` of `scheme` in `one`, numbers in decimal.
std::vector<std::string> raw_values(const tal::meta::Description& one, tal::meta::Scheme scheme, std::string_view key) {
    std::vector<std::string> made;

    for (const tal::meta::Field& held : one.fields) {
        if (held.scheme != scheme || held.key != key) continue;

        made.push_back(std::holds_alternative<std::string>(held.value) ? std::get<std::string>(held.value) : std::to_string(std::get<std::int64_t>(held.value)));
    }

    return made;
}

// The gain of a ReplayGain text: a number with "dB" after it or nothing ("-7.92 dB", "+1,5");
// none for another text.
std::optional<double> gain_of(std::string_view text) {
    const auto made = number_and_rest(text);

    return made && (made->second.empty() || made->second == "db") ? std::optional<double>{made->first} : std::nullopt;
}

// The peak of a ReplayGain text ("0.988525"): a number not below zero alone; none for another.
std::optional<double> peak_of(std::string_view text) {
    const auto made = number_and_rest(text);

    return made && made->second.empty() && made->first >= 0 ? std::optional<double>{made->first} : std::nullopt;
}

// A gain as ReplayGain writes it, as foobar2000 and rsgain do: "-7.92 dB".
std::string gain_written(double decibels) {
    char made[32];

    (void)std::snprintf(made, sizeof made, "%.2f dB", decibels);

    return std::string_view{made} == "-0.00 dB" ? std::string{"0.00 dB"} : std::string{made};
}

// A peak as ReplayGain writes it: "0.988525".
std::string peak_written(double peak) {
    char made[32];

    (void)std::snprintf(made, sizeof made, "%.6f", peak);

    return made;
}

// `text` as an ISRC is kept: the dashes and spaces left out, the letters in capitals.
std::string isrc_plain(std::string_view text) {
    std::string made;

    for (const char one : text) {
        if (one == '-' || one == ' ') continue;

        made += static_cast<char>(std::toupper(static_cast<unsigned char>(one)));
    }

    return made;
}

// Whether `text` is an ISRC (ISO 3901): two letters of the country, three letters or digits of
// the registrant, two digits of the year and five of the recording, dashes and spaces aside.
bool isrc_valid(std::string_view text) {
    const std::string plain = isrc_plain(text);
    const auto letter = [](char one) { return one >= 'A' && one <= 'Z'; };
    const auto digit = [](char one) { return one >= '0' && one <= '9'; };

    if (plain.size() != 12 || !letter(plain[0]) || !letter(plain[1])) return false;

    for (std::size_t at = 2; at < 5; ++at)
        if (!letter(plain[at]) && !digit(plain[at])) return false;

    return std::all_of(plain.begin() + 5, plain.end(), digit);
}

}
