#include "music.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <regex>
#include <utility>
#include <variant>

#include "tal/text.hpp"

#include "codepages.hpp"

// The music of a library: a track as its tags say it (whatever scheme holds them: ID3, Vorbis,
// iTunes, APE, ID3v1), and where the layout of the servers puts it: the artist of the album, the
// album with its year, the discs of an album of many, the number and the title of the track.
namespace twa {

namespace {

// The value of `field` as a text: a number written out.
std::string text_of(const tal::meta::Field& field) {
    if (const auto* said = std::get_if<std::string>(&field.value)) return *said;

    return std::to_string(std::get<std::int64_t>(field.value));
}

// Whether the key `key` of a field is one of `names`, in any case of letters.
bool named_as(std::string_view key, std::initializer_list<std::string_view> names) {
    const std::string lowered = tal::text::lowered(key);

    for (const std::string_view one : names)
        if (lowered == tal::text::lowered(one)) return true;

    return false;
}

// A whole number at the start of `text` (after spaces); none without one.
std::optional<int> leading(std::string_view text) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);

    int made = 0;
    const auto [end, trouble] = std::from_chars(text.data(), text.data() + text.size(), made);

    if (trouble != std::errc{} || end == text.data()) return std::nullopt;

    return made;
}

}

// The year a date of tags says ("1996", "1996-05-01", "1996/05"): its first four digits when they
// make a year between 1860 and `now`; none else.
std::optional<int> year_said(std::string_view date, int now) {
    if (date.size() < 4) return std::nullopt;

    int made = 0;
    const auto [end, trouble] = std::from_chars(date.data(), date.data() + 4, made);

    if (trouble != std::errc{} || end != date.data() + 4 || made < 1860 || made > now) return std::nullopt;

    return made;
}

// The number and the count of a track or a disc as tags write them ("5/12", "5", "05 of 12").
std::pair<std::optional<int>, std::optional<int>> numbers_said(std::string_view text) {
    const std::optional<int> first = leading(text);
    const std::size_t slash = text.find_first_of("/");
    const std::optional<int> second = slash == std::string_view::npos ? std::nullopt : leading(text.substr(slash + 1));

    return {first && *first > 0 ? first : std::nullopt, second && *second > 0 ? second : std::nullopt};
}

// The track at `where` as the tags of `told` say it: the first value of each field in the order of
// the schemes the file holds (ID3v2, Vorbis, iTunes, APE before ID3v1), its length from the file;
// the year bounded by `now`, the date kept as the tag writes it.
Track track_of(const tal::Path& where, const tal::meta::Description& told, int now) {
    Track made;

    made.where = where;

    if (told.properties.duration) made.length = *told.properties.duration;

    const auto first = [](std::string& into, const std::string& value) {
        if (into.empty() && !value.empty()) into = value;
    };

    for (const tal::meta::Field& one : told.fields) {
        const std::string value = text_of(one);
        const std::string_view key = one.key;

        if (named_as(key, {"TIT2", "TITLE", "\xC2\xA9nam", "title"})) first(made.title, value);
        else if (named_as(key, {"TPE1", "ARTIST", "\xC2\xA9" "ART", "artist"})) first(made.artist, value);
        else if (named_as(key, {"TPE2", "ALBUMARTIST", "ALBUM ARTIST", "aART"})) first(made.album_artist, value);
        else if (named_as(key, {"TALB", "ALBUM", "\xC2\xA9" "alb", "album"})) first(made.album, value);
        else if (named_as(key, {"TDRC", "TYER", "DATE", "YEAR", "\xC2\xA9" "day", "year"})) {
            if (!made.year) made.year = year_said(value, now);

            first(made.date, value);
        } else if (named_as(key, {"TRCK", "TRACKNUMBER", "trkn", "TRACK", "track"})) {
            const auto [number, numbers] = numbers_said(value);

            if (!made.number) made.number = number;
            if (!made.numbers) made.numbers = numbers;
        } else if (named_as(key, {"TPOS", "DISCNUMBER", "disk", "DISC"})) {
            const auto [disc, discs] = numbers_said(value);

            if (!made.disc) made.disc = disc;
            if (!made.discs) made.discs = discs;
        } else if (named_as(key, {"TRACKTOTAL", "TOTALTRACKS"})) {
            if (!made.numbers) made.numbers = leading(value);
        } else if (named_as(key, {"DISCTOTAL", "TOTALDISCS"})) {
            if (!made.discs) made.discs = leading(value);
        } else if (named_as(key, {"TXXX:MusicBrainz Album Id", "MUSICBRAINZ_ALBUMID", "----:com.apple.iTunes:MusicBrainz Album Id"})) {
            first(made.release_id, value);
        } else if (named_as(key, {"UFID:http://musicbrainz.org", "MUSICBRAINZ_TRACKID", "----:com.apple.iTunes:MusicBrainz Track Id"})) {
            first(made.recording_id, value);
        }
    }

    return made;
}

namespace {

// `title`, a title of `track`, without the number of the track before it ("01 - Title", "1.
// Title", "01 Title" of track 1; not "3 Libras", whose number may be its own), without the artist of the track or of its album before it
// ("Band - Title"), without an ending of sound after it ("Title.mp3"), its underscores as spaces
// when it has no spaces and its spaces single; `title` as it is where nothing would be left.
std::string title_cleaned(std::string title, const Track& track) {
    static const std::regex numbered{R"(^\s*(?:(\d{1,3})\s*[-.]\s*|(0\d)\s+)(.+)$)"};
    static const std::regex ended{R"(^(.+)\.(?:mp3|flac|m4a|ogg|opus|wav|wma|aac|ape|wv)$)", std::regex::icase};
    static const std::regex spaces{R"(\s{2,})"};
    const std::string given = title;
    std::smatch found;

    if (track.number && std::regex_match(title, found, numbered) && std::stoi(found.str(found[1].matched ? 1 : 2)) == *track.number) title = found.str(3);

    if (const std::size_t dash = title.find(" - "); dash != std::string::npos && dash > 0) {
        const std::string who = tal::text::lowered(title.substr(0, dash));

        if ((!track.artist.empty() && who == tal::text::lowered(track.artist)) || (!track.album_artist.empty() && who == tal::text::lowered(track.album_artist))) title = title.substr(dash + 3);
    }

    if (std::regex_match(title, found, ended)) title = found.str(1);

    if (title.find(' ') == std::string::npos) std::replace(title.begin(), title.end(), '_', ' ');

    title = std::regex_replace(title, spaces, " ");

    const std::size_t first = title.find_first_not_of(' ');
    const std::size_t last = title.find_last_not_of(' ');

    return first == std::string::npos ? given : title.substr(first, last - first + 1);
}

}

// The number of the disc a folder of an album names ("Disc 2", "CD2", "CD 1", "Disk 1", "Dysk 1",
// "Płyta 1", also with a title after it: "CD1 - Live"); none for another, and none for a number
// past `most_discs`, which no album has, or for 0.
std::optional<int> disc_named(std::string_view name) {
    constexpr int most_discs = 999;
    static const std::regex disc{R"(^\s*(?:disc|disk|cd|dysk|p(?:ł|Ł|l)yta)\s*(\d{1,3})(?:\s*(?:[-–:._]|\().*)?$)", std::regex::icase};
    const std::string text{name};
    std::smatch found;

    if (!std::regex_match(text, found, disc)) return std::nullopt;

    const int made = std::stoi(found.str(1));

    return made > 0 && made <= most_discs ? std::optional<int>{made} : std::nullopt;
}

// `one` as its tags mean it, for naming it (W10c, W10d). Its title, artist, album and the artist of
// its album put right where they are UTF-8 once read as Windows-1250 or -1252 (`unmangled`). A
// title tag "CD1 - Title" ("Disc 1 - ", "CD 1 - ") gives its disc and keeps "Title". Without a
// title tag the name of the file gives it: a disc before it ("CD1 - "), a disc and a number ("1-01
// Title"), or a number ("01 - Title", "01. Title", "01 Title"); then "Artist - Title" gives the
// artist when the tags have none. The title then goes without the number of the track before it
// ("01 - Title" of track 1), without the artist of the tags before it ("Band - Title"), without
// an ending of sound after it ("Title.mp3"), its underscores as spaces when it has no spaces and
// its spaces single. A disc or a number the tags give stays.
Track track_tidied(Track one) {
    static const std::regex disc_first{R"(^\s*(?:cd|disc|disk|dysk)\s*(\d{1,3})\s*[-–._]\s*(.+)$)", std::regex::icase};
    static const std::regex disc_track{R"(^\s*(\d{1,2})-(\d{1,3})(?:\s*[-.]\s*|[\s_]+)(.+)$)"};
    static const std::regex track_first{R"(^\s*(\d{1,3})(?:\s*[-.]\s*|[\s_]+)(.+)$)"};
    std::smatch found;

    const auto disc_given = [&one](const std::string& digits) {
        if (!one.disc) one.disc = std::stoi(digits);
    };

    for (std::string* text : {&one.title, &one.artist, &one.album, &one.album_artist}) *text = unmangled(*text);

    if (!one.title.empty()) {
        if (std::regex_match(one.title, found, disc_first)) {
            disc_given(found.str(1));
            one.title = found.str(2);
        }

        one.title = title_cleaned(one.title, one);

        return one;
    }

    std::string rest{one.where.stem()};

    if (std::regex_match(rest, found, disc_first)) {
        disc_given(found.str(1));
        rest = found.str(2);
    }

    if (std::regex_match(rest, found, disc_track)) {
        disc_given(found.str(1));

        if (!one.number) one.number = std::stoi(found.str(2));

        rest = found.str(3);
    } else if (std::regex_match(rest, found, track_first)) {
        if (!one.number) one.number = std::stoi(found.str(1));

        rest = found.str(2);
    }

    if (const std::size_t dash = rest.find(" - "); dash != std::string::npos && dash > 0) {
        const std::string who = rest.substr(0, dash);

        if (one.artist.empty()) {
            one.artist = who;
            rest = rest.substr(dash + 3);
        } else if (tal::text::lowered(who) == tal::text::lowered(one.artist) || tal::text::lowered(who) == tal::text::lowered(one.album_artist)) {
            rest = rest.substr(dash + 3);
        }
    }

    one.title = title_cleaned(rest, one);

    return one;
}

// The folder of an album under the root: "Artist/Album (Year)", each part made safe for every
// system (`file_safe`); "Various Artists" for an album without an artist.
std::string album_folder(const std::string& artist, const std::string& album, std::optional<int> year) {
    const std::string who = file_safe(artist.empty() ? std::string{various_artists} : artist);
    const std::string what = file_safe(album) + (year ? " (" + std::to_string(*year) + ")" : std::string{});

    return who + "/" + what;
}

// Where `track` goes under the root, as every server reads it: the folder of its album
// (`album_folder`, by the artist of the album, else of the track), a folder "Disc N" for an album
// of `many_discs`, then "NN - Title" with the ending `extension`; the number two digits wide (three
// past 99), none when the tags give none.
std::string track_placed(const Track& track, bool many_discs, std::string_view extension) {
    std::string made = album_folder(track.credited(), track.album, track.year) + "/";

    if (many_discs) made += "Disc " + std::to_string(track.disc.value_or(1)) + "/";

    if (track.number) {
        char number[16];

        (void)std::snprintf(number, sizeof number, "%02d", *track.number);
        made += std::string{number} + " - ";
    }

    made += file_safe(track.title.empty() ? std::string{track.where.stem()} : track.title);

    if (!extension.empty()) made += "." + std::string{extension};

    return made;
}

}
