#include "music.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <map>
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
// the year bounded by `now`, the date kept as the tag writes it. Its sound as its first stream of
// sound has it: the codec with its profile, the bitrate (the file's when the stream knows none), the
// rate, the encoder and the lowpass of its settings, whether it is lossless (by its ending when the
// stream does not say).
Track track_of(const tal::Path& where, const tal::meta::Description& told, int now) {
    Track made;

    made.where = where;

    if (told.properties.duration) made.length = *told.properties.duration;

    if (told.properties.bitrate) made.bitrate = *told.properties.bitrate;

    const auto sound = std::find_if(told.streams.begin(), told.streams.end(), [](const tal::meta::Stream& one) { return one.kind == tal::meta::Stream::Kind::audio; });

    if (sound != told.streams.end()) {
        made.codec = sound->codec;
        made.profile = sound->profile;
        made.rate = sound->rate;
        made.encoder = sound->encoder;
        made.lowpass = lowpass_read(sound->settings);

        if (sound->bitrate) made.bitrate = *sound->bitrate;
    }

    made.lossless = sound != told.streams.end() && sound->lossless ? *sound->lossless : lossless_sound(where.extension());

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
        } else if (named_as(key, {"BARCODE", "UPC", "EAN", "TXXX:BARCODE", "TXXX:UPC", "TXXX:EAN", "----:com.apple.iTunes:BARCODE", "----:com.apple.iTunes:UPC"})) {
            first(made.barcode, value);
        } else if (named_as(key, {"CATALOGNUMBER", "TXXX:CATALOGNUMBER", "----:com.apple.iTunes:CATALOGNUMBER"})) {
            first(made.catalog, value);
        }
    }

    return made;
}

namespace {

// `title`, a title of `track`, without the number of the track before it ("01 - Title", "1.
// Title", "01 Title" of track 1; not "3 Libras", whose number may be its own), without the artist
// of the track or of its album before it ("Band - Title"), without an ending of sound after it ("Title.mp3"), its underscores as spaces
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

// Whether a file of sound of the ending `extension` (without its dot, any case) holds its sound
// without loss: FLAC, WAV, AIFF, APE, WavPack, DSD. ALAC hides in .m4a among AAC, so .m4a is not.
bool lossless_sound(std::string_view extension) {
    const std::string lowered = tal::text::lowered(extension);

    for (const std::string_view one : {"flac", "wav", "aiff", "aif", "ape", "wv", "dsf", "dff"})
        if (lowered == one) return true;

    return false;
}

// The lowpass of an encoder's settings as MediaInfo writes them ("-V 0 -q 0 -lowpass 19.5"), in
// hertz; none when they name none.
std::optional<std::uint32_t> lowpass_read(std::string_view settings) {
    constexpr std::string_view mark = "-lowpass ";
    const std::size_t at = settings.find(mark);

    if (at == std::string_view::npos) return std::nullopt;

    std::string_view rest = settings.substr(at + mark.size());
    unsigned whole = 0;
    const auto [end, trouble] = std::from_chars(rest.data(), rest.data() + rest.size(), whole);

    if (trouble != std::errc{} || whole == 0 || whole > 48) return std::nullopt;

    std::uint32_t hertz = whole * 1000;

    rest = rest.substr(static_cast<std::size_t>(end - rest.data()));

    if (rest.size() >= 2 && rest[0] == '.' && rest[1] >= '0' && rest[1] <= '9') hertz += static_cast<std::uint32_t>(rest[1] - '0') * 100;

    return hertz;
}

// How the tracks of an album keep their order (W10e), each disc on its own (a track without a
// disc on the first), of the tracks that have numbers: the numbers missing below the highest one
// (a gap: disc and number); one track in two formats (the same disc, number and title, another
// ending: `twins`, the better first: lossless before lossy, then the higher bitrate, then the
// first by path), whether the better is lossless where the worse is not (`lossless`, one for each
// twin); a number held twice otherwise (`repeated`).
TrackOrder track_order(const std::vector<Track>& tracks) {
    TrackOrder made;
    std::map<int, std::map<int, std::vector<std::size_t>>> discs;

    for (std::size_t at = 0; at < tracks.size(); ++at)
        if (tracks[at].number) discs[tracks[at].disc.value_or(1)][*tracks[at].number].push_back(at);

    const auto better = [&tracks](std::size_t one, std::size_t other) {
        const bool lossless = lossless_sound(tracks[one].where.extension());

        if (lossless != lossless_sound(tracks[other].where.extension())) return lossless;

        if (tracks[one].bitrate.value_or(0) != tracks[other].bitrate.value_or(0)) return tracks[one].bitrate.value_or(0) > tracks[other].bitrate.value_or(0);

        return tracks[one].where.text() < tracks[other].where.text();
    };

    for (const auto& [disc, numbers] : discs) {
        int highest = 0;

        for (const auto& [number, held] : numbers) {
            highest = std::max(highest, number);

            std::vector<std::size_t> rest = held;

            while (!rest.empty()) {
                const std::size_t first = rest.front();
                const std::string title = tal::text::lowered(tracks[first].title);
                std::vector<std::size_t> same{first};
                std::vector<std::size_t> other;

                for (std::size_t at = 1; at < rest.size(); ++at) {
                    const std::size_t one = rest[at];
                    const bool alike = !title.empty() && tal::text::lowered(tracks[one].title) == title;
                    const bool new_ending = std::none_of(same.begin(), same.end(), [&](std::size_t kept) { return tal::text::lowered(tracks[kept].where.extension()) == tal::text::lowered(tracks[one].where.extension()); });

                    (alike && new_ending ? same : other).push_back(one);
                }

                std::sort(same.begin(), same.end(), better);

                for (std::size_t at = 1; at < same.size(); ++at) {
                    made.twins.emplace_back(same.front(), same[at]);
                    made.lossless.push_back(lossless_sound(tracks[same.front()].where.extension()) && !lossless_sound(tracks[same[at]].where.extension()));
                }

                if (!other.empty() && std::find(made.repeated.begin(), made.repeated.end(), std::pair{disc, number}) == made.repeated.end()) made.repeated.emplace_back(disc, number);

                rest = std::move(other);
            }
        }

        for (int number = 1; number < highest; ++number)
            if (!numbers.contains(number)) made.missing.emplace_back(disc, number);
    }

    return made;
}

// The text of a playlist of `bytes`: of an .m3u8 (`eight`) UTF-8; of an .m3u UTF-8 where it is
// that, else Windows-1250. A mark of UTF-8 before it goes.
std::string listing_decoded(std::string_view bytes, bool eight) {
    if (bytes.starts_with("\xEF\xBB\xBF")) bytes.remove_prefix(3);

    return eight || tal::text::valid(bytes) ? std::string{bytes} : decoded_1250(bytes);
}

// The tracks a playlist of `text` lists, in its order (W10b): the path of each relative to the
// playlist, its backslashes as slashes and without "./" before it, with the artist and the title
// of "#EXTINF:seconds,Artist - Title" before it (the title alone without " - "). The other lines
// beginning with "#", addresses ("http://…") and paths from the root of a disk ("/…", "C:\…",
// "\\server\…") are passed, as no folder of an album holds them.
std::vector<Listed> listing_read(std::string_view text) {
    std::vector<Listed> made;
    Listed next;
    std::size_t at = 0;

    while (at <= text.size()) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        std::string line{text.substr(at, end - at)};

        at = end + 1;

        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();

        line.erase(0, std::min(line.find_first_not_of(" \t"), line.size()));

        if (line.empty()) continue;

        if (line.starts_with('#')) {
            if (line.size() > 8 && tal::text::lowered(line.substr(0, 8)) == "#extinf:") {
                const std::size_t comma = line.find(',');
                const std::string said = comma == std::string::npos ? std::string{} : line.substr(comma + 1);
                const std::size_t dash = said.find(" - ");

                next = Listed{};

                if (dash != std::string::npos && dash > 0) {
                    next.artist = said.substr(0, dash);
                    next.title = said.substr(dash + 3);
                } else {
                    next.title = said;
                }
            }

            continue;
        }

        std::replace(line.begin(), line.end(), '\\', '/');

        while (line.starts_with("./")) line.erase(0, 2);

        const bool rooted = line.starts_with('/') || (line.size() > 1 && line[1] == ':') || line.find("://") != std::string::npos;

        if (!rooted) {
            next.path = line;
            made.push_back(std::move(next));
        }

        next = Listed{};
    }

    return made;
}

// The artist and the album the name of a playlist (its stem) says, as the name of a folder of an
// album says them ("Band - Album (1997)"), without a number before it ("00 - Band - Album",
// "00-band-album") — empty for a name of a disc ("CD1") or of nothing but a number.
std::string listing_named(std::string_view stem) {
    static const std::regex numbered{R"(^\s*\d{1,3}\s*[-._ ]\s*(.+)$)"};
    std::string made{stem};
    std::smatch found;

    if (std::regex_match(made, found, numbered)) made = found.str(1);

    if (disc_named(made) || made.find_first_not_of("0123456789 -_.") == std::string::npos) return {};

    return made;
}

// The catalogue number the name of a folder of an album gives in brackets (W10b): the first part in
// square or round brackets that holds letters and digits and is not all of formats, qualities,
// kinds of release and numbers, word by word ("[SRCS-9431]", "(ECM 1064)"; not "[FLAC 24-96]",
// "(2LP)", "[MP3@320]", "[24bit-96kHz]", "(1997)"); empty without one.
std::string catalog_named(std::string_view name) {
    static const std::regex bracketed{R"([\[(]([^\])]+)[\])])"};
    static const std::regex formal{
        R"(^(?:flac|mp3|aac|alac|ogg|opus|wav|ape|wv|m4a|web|webrip|cd|cdm|cds|cdr|ep|lp|vinyl|sacd|dsd\d*|hdcd|hi|res|hires|lossless|lossy|cbr|vbr|v0|v2|kbps|khz|bit|remaster(?:ed)?|deluxe|edition|bonus|single|vol\.?|volume|part|pt\.?|\d*(?:cd|lp|ep)s?|(?:cd|disc|disk)\d+|\d+(?:\.\d+)?(?:bit|khz|kbps|k)?)$)",
        std::regex::icase};
    const std::string text{name};

    for (auto at = std::sregex_iterator{text.begin(), text.end(), bracketed}; at != std::sregex_iterator{}; ++at) {
        const std::string inside = at->str(1);
        const bool letters = std::any_of(inside.begin(), inside.end(), [](unsigned char one) { return std::isalpha(one) != 0; });
        const bool digits = std::any_of(inside.begin(), inside.end(), [](unsigned char one) { return std::isdigit(one) != 0; });

        if (!letters || !digits) continue;

        bool alien = false;
        std::size_t from = 0;

        while (from < inside.size()) {
            const std::size_t end = std::min(inside.find_first_of(" ,;-_/@", from), inside.size());
            const std::string word = inside.substr(from, end - from);

            if (!word.empty() && !std::regex_match(word, formal)) alien = true;

            from = end + 1;
        }

        if (alien) {
            const std::size_t first = inside.find_first_not_of(' ');
            const std::size_t last = inside.find_last_not_of(' ');

            return inside.substr(first, last - first + 1);
        }
    }

    return {};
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
