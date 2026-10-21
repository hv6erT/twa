#include "tagged.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// The meaning of music tags, and of a video's title. talcite hands over fields in the spelling of
// their format (TPE2, ALBUMARTIST, aART) and translates nothing; this is where a field gets its
// meaning. The title of a Matroska file (its TITLE) names the film when the file's name does not.
// The function is pure: it takes the description from the metadata seam and does not touch the
// disk, so it can be tested without audio files.
//
// One table, where order is precedence. A row is (meaning, scheme, key); for each meaning the first
// row present in the file wins and gives all its values. Schemes are not mixed, because three tags
// in one MP3 usually say the same thing three times, sometimes in three states of freshness. Schemes
// start with the container's own (below, `order_of`), and ID3v1 always comes last: it cuts values to
// 30 characters and knows no multiple values. The keys follow the MusicBrainz Picard documentation
// (tag mapping): what Picard writes, foobar2000, Mp3tag and beets write too.
//
// Faithful, not guessing. The album artist stays empty when there is none: whether to use "the first
// track artist" or "Various Artists" for a compilation is decided by album recognition, which sees
// all tracks rather than one. The release year and the original release year stand apart (DATE 2011
// with ORIGINALDATE 1973 is a remaster), and recognition decides which goes into the name.
namespace twa::shelf {

namespace {

using talcite::meta::Field;
using talcite::meta::Scheme;
using talcite::meta::Value;

enum class Want : std::uint8_t {
    title,
    artists,
    artist,
    album,
    album_artist,
    released,
    original,
    track,
    tracks,
    disc,
    discs,
    compilation,
    genre,
    album_id,
    group_id,
    artist_id,
    album_artist_id,
    recording_id,
    track_id,
};

struct Row {
    Want want;
    Scheme scheme;
    std::string_view key;
};

// MusicBrainz identifiers under the keys twa writes them with in NFO files (musicbrainzalbum and so
// on).
constexpr std::array<std::pair<Want, std::string_view>, 6> named_ids{{
    {Want::album_id, "musicbrainzalbum"},
    {Want::group_id, "musicbrainzreleasegroup"},
    {Want::artist_id, "musicbrainzartist"},
    {Want::album_artist_id, "musicbrainzalbumartist"},
    {Want::recording_id, "musicbrainzrecording"},
    {Want::track_id, "musicbrainztrack"},
}};

constexpr auto rows = std::to_array<Row>({
    {Want::title, Scheme::id3v2, "TIT2"},
    {Want::title, Scheme::vorbis, "TITLE"},
    {Want::title, Scheme::itunes, "©nam"},
    {Want::title, Scheme::ape, "TITLE"},
    {Want::title, Scheme::id3v1, "title"},
    {Want::title, Scheme::matroska, "TITLE"},

    // A separate list of artists (Picard: ARTISTS); when present, it says more than one string "A
    // feat. B".
    {Want::artists, Scheme::id3v2, "TXXX:Artists"},
    {Want::artists, Scheme::id3v2, "TXXX:ARTISTS"},
    {Want::artists, Scheme::vorbis, "ARTISTS"},
    {Want::artists, Scheme::itunes, "----:com.apple.iTunes:ARTISTS"},
    {Want::artists, Scheme::ape, "ARTISTS"},

    {Want::artist, Scheme::id3v2, "TPE1"},
    {Want::artist, Scheme::vorbis, "ARTIST"},
    {Want::artist, Scheme::itunes, "©ART"},
    {Want::artist, Scheme::ape, "ARTIST"},
    {Want::artist, Scheme::id3v1, "artist"},

    {Want::album, Scheme::id3v2, "TALB"},
    {Want::album, Scheme::vorbis, "ALBUM"},
    {Want::album, Scheme::itunes, "©alb"},
    {Want::album, Scheme::ape, "ALBUM"},
    {Want::album, Scheme::id3v1, "album"},

    {Want::album_artist, Scheme::id3v2, "TPE2"},
    {Want::album_artist, Scheme::vorbis, "ALBUMARTIST"},
    {Want::album_artist, Scheme::vorbis, "ALBUM ARTIST"},
    {Want::album_artist, Scheme::vorbis, "ALBUM_ARTIST"},
    {Want::album_artist, Scheme::itunes, "aART"},
    {Want::album_artist, Scheme::ape, "ALBUM ARTIST"},
    {Want::album_artist, Scheme::ape, "ALBUMARTIST"},

    {Want::released, Scheme::id3v2, "TDRC"},
    {Want::released, Scheme::id3v2, "TYER"},
    {Want::released, Scheme::vorbis, "DATE"},
    {Want::released, Scheme::vorbis, "YEAR"},
    {Want::released, Scheme::itunes, "©day"},
    {Want::released, Scheme::ape, "YEAR"},
    {Want::released, Scheme::id3v1, "year"},

    {Want::original, Scheme::id3v2, "TDOR"},
    {Want::original, Scheme::id3v2, "TORY"},
    {Want::original, Scheme::vorbis, "ORIGINALDATE"},
    {Want::original, Scheme::vorbis, "ORIGINALYEAR"},
    {Want::original, Scheme::ape, "ORIGINALYEAR"},

    {Want::track, Scheme::id3v2, "TRCK"},
    {Want::track, Scheme::vorbis, "TRACKNUMBER"},
    {Want::track, Scheme::itunes, "trkn"},
    {Want::track, Scheme::ape, "TRACK"},
    {Want::track, Scheme::id3v1, "track"},

    {Want::tracks, Scheme::vorbis, "TRACKTOTAL"},
    {Want::tracks, Scheme::vorbis, "TOTALTRACKS"},

    {Want::disc, Scheme::id3v2, "TPOS"},
    {Want::disc, Scheme::vorbis, "DISCNUMBER"},
    {Want::disc, Scheme::itunes, "disk"},
    {Want::disc, Scheme::ape, "DISC"},

    {Want::discs, Scheme::vorbis, "DISCTOTAL"},
    {Want::discs, Scheme::vorbis, "TOTALDISCS"},

    {Want::compilation, Scheme::id3v2, "TCMP"},
    {Want::compilation, Scheme::vorbis, "COMPILATION"},
    {Want::compilation, Scheme::itunes, "cpil"},
    {Want::compilation, Scheme::ape, "COMPILATION"},

    {Want::genre, Scheme::id3v2, "TCON"},
    {Want::genre, Scheme::vorbis, "GENRE"},
    {Want::genre, Scheme::itunes, "©gen"},
    {Want::genre, Scheme::itunes, "gnre"},
    {Want::genre, Scheme::ape, "GENRE"},
    {Want::genre, Scheme::id3v1, "genre"},

    {Want::album_id, Scheme::id3v2, "TXXX:MusicBrainz Album Id"},
    {Want::album_id, Scheme::vorbis, "MUSICBRAINZ_ALBUMID"},
    {Want::album_id, Scheme::itunes, "----:com.apple.iTunes:MusicBrainz Album Id"},
    {Want::album_id, Scheme::ape, "MUSICBRAINZ_ALBUMID"},

    {Want::group_id, Scheme::id3v2, "TXXX:MusicBrainz Release Group Id"},
    {Want::group_id, Scheme::vorbis, "MUSICBRAINZ_RELEASEGROUPID"},
    {Want::group_id, Scheme::itunes, "----:com.apple.iTunes:MusicBrainz Release Group Id"},
    {Want::group_id, Scheme::ape, "MUSICBRAINZ_RELEASEGROUPID"},

    {Want::artist_id, Scheme::id3v2, "TXXX:MusicBrainz Artist Id"},
    {Want::artist_id, Scheme::vorbis, "MUSICBRAINZ_ARTISTID"},
    {Want::artist_id, Scheme::itunes, "----:com.apple.iTunes:MusicBrainz Artist Id"},
    {Want::artist_id, Scheme::ape, "MUSICBRAINZ_ARTISTID"},

    {Want::album_artist_id, Scheme::id3v2, "TXXX:MusicBrainz Album Artist Id"},
    {Want::album_artist_id, Scheme::vorbis, "MUSICBRAINZ_ALBUMARTISTID"},
    {Want::album_artist_id, Scheme::itunes, "----:com.apple.iTunes:MusicBrainz Album Artist Id"},
    {Want::album_artist_id, Scheme::ape, "MUSICBRAINZ_ALBUMARTISTID"},

    // Mind the names: in Vorbis and MP4 "track id" is the recording, while the track of a release is
    // the "release track".
    {Want::recording_id, Scheme::id3v2, "UFID:http://musicbrainz.org"},
    {Want::recording_id, Scheme::vorbis, "MUSICBRAINZ_TRACKID"},
    {Want::recording_id, Scheme::itunes, "----:com.apple.iTunes:MusicBrainz Track Id"},
    {Want::recording_id, Scheme::ape, "MUSICBRAINZ_TRACKID"},

    {Want::track_id, Scheme::id3v2, "TXXX:MusicBrainz Release Track Id"},
    {Want::track_id, Scheme::vorbis, "MUSICBRAINZ_RELEASETRACKID"},
    {Want::track_id, Scheme::itunes, "----:com.apple.iTunes:MusicBrainz Release Track Id"},
    {Want::track_id, Scheme::ape, "MUSICBRAINZ_RELEASETRACKID"},
});

// The ID3v1 genres with the Winamp extension, numbered from zero. The same list reads "(13)" in
// TCON, the genre byte in ID3v1 and "gnre" in MP4 (numbered from one there).
constexpr auto genres = std::to_array<std::string_view>({
    "Blues", "Classic Rock", "Country", "Dance", "Disco", "Funk", "Grunge", "Hip-Hop", "Jazz", "Metal",
    "New Age", "Oldies", "Other", "Pop", "R&B", "Rap", "Reggae", "Rock", "Techno", "Industrial",
    "Alternative", "Ska", "Death Metal", "Pranks", "Soundtrack", "Euro-Techno", "Ambient", "Trip-Hop",
    "Vocal", "Jazz+Funk", "Fusion", "Trance", "Classical", "Instrumental", "Acid", "House", "Game",
    "Sound Clip", "Gospel", "Noise", "Alt. Rock", "Bass", "Soul", "Punk", "Space", "Meditative",
    "Instrumental Pop", "Instrumental Rock", "Ethnic", "Gothic", "Darkwave", "Techno-Industrial",
    "Electronic", "Pop-Folk", "Eurodance", "Dream", "Southern Rock", "Comedy", "Cult", "Gangsta Rap",
    "Top 40", "Christian Rap", "Pop/Funk", "Jungle", "Native American", "Cabaret", "New Wave",
    "Psychedelic", "Rave", "Showtunes", "Trailer", "Lo-Fi", "Tribal", "Acid Punk", "Acid Jazz", "Polka",
    "Retro", "Musical", "Rock & Roll", "Hard Rock", "Folk", "Folk-Rock", "National Folk", "Swing",
    "Fast-Fusion", "Bebop", "Latin", "Revival", "Celtic", "Bluegrass", "Avantgarde", "Gothic Rock",
    "Progressive Rock", "Psychedelic Rock", "Symphonic Rock", "Slow Rock", "Big Band", "Chorus",
    "Easy Listening", "Acoustic", "Humour", "Speech", "Chanson", "Opera", "Chamber Music", "Sonata",
    "Symphony", "Booty Bass", "Primus", "Porn Groove", "Satire", "Slow Jam", "Club", "Tango", "Samba",
    "Folklore", "Ballad", "Power Ballad", "Rhythmic Soul", "Freestyle", "Duet", "Punk Rock",
    "Drum Solo", "A Cappella", "Euro-House", "Dance Hall", "Goa", "Drum & Bass", "Club-House",
    "Hardcore", "Terror", "Indie", "BritPop", "Afro-Punk", "Polsk Punk", "Beat",
    "Christian Gangsta Rap", "Heavy Metal", "Black Metal", "Crossover", "Contemporary Christian",
    "Christian Rock", "Merengue", "Salsa", "Thrash Metal", "Anime", "JPop", "Synthpop", "Abstract",
    "Art Rock", "Baroque", "Bhangra", "Big Beat", "Breakbeat", "Chillout", "Downtempo", "Dub", "EBM",
    "Eclectic", "Electro", "Electroclash", "Emo", "Experimental", "Garage", "Global", "IDM", "Illbient",
    "Industro-Goth", "Jam Band", "Krautrock", "Leftfield", "Lounge", "Math Rock", "New Romantic",
    "Nu-Breakz", "Post-Punk", "Post-Rock", "Psytrance", "Shoegaze", "Space Rock", "Trop Rock",
    "World Music", "Neoclassical", "Audiobook", "Audio Theatre", "Neue Deutsche Welle", "Podcast",
    "Indie Rock", "G-Funk", "Dubstep", "Garage Rock", "Psybient",
});

// The schemes of one file, in order of precedence.
using Order = std::array<Scheme, 6>;

// The container's own scheme comes first. ID3v2 in front of a FLAC stream is a foreign tag (left by
// a program that did not know FLAC), while Vorbis comments are its own; in WavPack the own one is
// APE, in MP4 iTunes, in Matroska and WebM the title of the file. MP3 and unknown types keep the
// order of the table. ID3v1 always comes last.
[[nodiscard]] Order order_of(std::string_view type) {
    if (type == "audio/flac" || type == "audio/ogg")
        return {Scheme::vorbis, Scheme::id3v2, Scheme::ape, Scheme::itunes, Scheme::matroska, Scheme::id3v1};

    if (type == "audio/mp4" || type == "video/mp4" || type == "video/quicktime")
        return {Scheme::itunes, Scheme::id3v2, Scheme::vorbis, Scheme::ape, Scheme::matroska, Scheme::id3v1};

    if (type == "audio/x-wavpack" || type == "audio/x-ape" || type == "audio/x-musepack")
        return {Scheme::ape, Scheme::id3v2, Scheme::vorbis, Scheme::itunes, Scheme::matroska, Scheme::id3v1};

    if (type == "video/x-matroska" || type == "audio/x-matroska" || type == "video/webm" || type == "audio/webm")
        return {Scheme::matroska, Scheme::id3v2, Scheme::vorbis, Scheme::ape, Scheme::itunes, Scheme::id3v1};

    return {Scheme::id3v2, Scheme::ape, Scheme::vorbis, Scheme::itunes, Scheme::matroska, Scheme::id3v1};
}

// The rows of one meaning in order of precedence for this file: schemes by the container, and
// within a scheme by the table.
[[nodiscard]] std::vector<const Row*> ranked(const talcite::meta::Description& told, Want want) {
    std::vector<const Row*> made;

    for (const Scheme scheme : order_of(told.type))
        for (const Row& row : rows)
            if (row.want == want && row.scheme == scheme) made.push_back(&row);

    return made;
}

// The values of the first row present in the file, in the file's order.
[[nodiscard]] std::vector<const Value*> values(const talcite::meta::Description& told, Want want) {
    std::vector<const Value*> made;

    for (const Row* row : ranked(told, want)) {
        for (const Field& one : told.fields)
            if (one.scheme == row->scheme && one.key == row->key) made.push_back(&one.value);

        if (!made.empty()) return made;
    }

    return made;
}

// The text without blanks (spaces, tabs, line ends) at either end.
[[nodiscard]] std::string trimmed(std::string_view given) {
    const auto blank = [](char one) { return one == ' ' || one == '\t' || one == '\r' || one == '\n'; };

    while (!given.empty() && blank(given.front())) given.remove_prefix(1);

    while (!given.empty() && blank(given.back())) given.remove_suffix(1);

    return std::string{given};
}

// A value as text: a string trimmed, a number in decimal.
[[nodiscard]] std::string text_of(const Value& one) {
    if (const std::string* said = std::get_if<std::string>(&one)) return trimmed(*said);

    return std::to_string(std::get<std::int64_t>(one));
}

// The nonempty texts of a meaning, without repeats, in the file's order.
[[nodiscard]] std::vector<std::string> texts(const talcite::meta::Description& told, Want want) {
    std::vector<std::string> made;

    for (const Value* one : values(told, want))
        if (std::string said = text_of(*one); !said.empty() && std::find(made.begin(), made.end(), said) == made.end())
            made.push_back(std::move(said));

    return made;
}

// The first text of a meaning, or an empty string when there is none.
[[nodiscard]] std::string first(const talcite::meta::Description& told, Want want) {
    std::vector<std::string> all = texts(told, want);

    return all.empty() ? std::string{} : std::move(all.front());
}

// A positive number at `at` in the text, at most six digits; `at` moves past the digits. The rest
// of the text does not matter ("05", "5/12", "5 of 12").
[[nodiscard]] std::optional<int> leading(std::string_view given, std::size_t& at) {
    int made = 0;
    std::size_t digits = 0;

    while (at < given.size() && given[at] >= '0' && given[at] <= '9' && digits < 6) {
        made = made * 10 + (given[at] - '0');
        ++at;
        ++digits;
    }

    if (digits == 0 || made <= 0) return std::nullopt;

    return made;
}

struct Counted {
    std::optional<int> one;
    std::optional<int> all;
};

// A number and a count: "5/12" (ID3, APE, trkn from talcite), "5", or a plain number.
[[nodiscard]] Counted counted(const talcite::meta::Description& told, Want want) {
    const std::vector<const Value*> found = values(told, want);

    if (found.empty()) return {};

    if (const std::int64_t* number = std::get_if<std::int64_t>(found.front()))
        return {*number > 0 && *number < 1000000 ? std::optional<int>{static_cast<int>(*number)} : std::nullopt, {}};

    const std::string said = text_of(*found.front());
    std::size_t at = 0;
    Counted made;

    made.one = leading(said, at);

    if (at < said.size() && said[at] == '/') {
        ++at;
        made.all = leading(said, at);
    }

    return made;
}

// Just the number of a meaning, without the count.
[[nodiscard]] std::optional<int> lone(const talcite::meta::Description& told, Want want) {
    return counted(told, want).one;
}

// The year of a date in any form met in practice: "1999", "1999-03-04", "1999-03-04T12:00".
[[nodiscard]] std::optional<int> year(const talcite::meta::Description& told, Want want) {
    const std::vector<const Value*> found = values(told, want);

    if (found.empty()) return std::nullopt;

    const std::string said = text_of(*found.front());

    if (said.size() < 4 || !std::all_of(said.begin(), said.begin() + 4, [](char one) { return one >= '0' && one <= '9'; }))
        return std::nullopt;

    if (said.size() > 4 && said[4] >= '0' && said[4] <= '9') return std::nullopt;

    const int made = std::stoi(said.substr(0, 4));

    return made >= 1000 ? std::optional<int>{made} : std::nullopt;
}

// Whether a flag is set: a nonzero number, or the text "1", "true" or "yes" in any letter case.
[[nodiscard]] bool yes(const talcite::meta::Description& told, Want want) {
    const std::vector<const Value*> found = values(told, want);

    if (found.empty()) return false;

    if (const std::int64_t* number = std::get_if<std::int64_t>(found.front())) return *number != 0;

    std::string said = text_of(*found.front());

    for (char& one : said)
        if (one >= 'A' && one <= 'Z') one = static_cast<char>(one - 'A' + 'a');

    return said == "1" || said == "true" || said == "yes";
}

// The genre with the given ID3v1 number, or an empty string outside the list.
[[nodiscard]] std::string genre_at(std::int64_t index) {
    if (index < 0 || static_cast<std::size_t>(index) >= genres.size()) return {};

    return std::string{genres[static_cast<std::size_t>(index)]};
}

// Reads TCON: "(13)" is an ID3v1 number, "(13)Pop" a number refined by text (the text wins), "(RX)"
// and "(CR)" are remix and cover, and "((" is a literal parenthesis. A bare number ("13", as ID3v2.4
// writes it) is a number too.
[[nodiscard]] std::string genre_of(std::string said) {
    if (!said.empty() && said.size() <= 3 && std::all_of(said.begin(), said.end(), [](char one) { return one >= '0' && one <= '9'; }))
        if (std::string name = genre_at(std::stoi(said)); !name.empty()) return name;

    std::string last;

    while (said.size() >= 2 && said[0] == '(' && said[1] != '(') {
        const std::size_t closed = said.find(')');

        if (closed == std::string::npos) break;

        const std::string inside = said.substr(1, closed - 1);

        std::string name;

        if (inside == "RX") name = "Remix";
        else if (inside == "CR") name = "Cover";
        else if (!inside.empty() && inside.size() <= 3 && std::all_of(inside.begin(), inside.end(), [](char one) { return one >= '0' && one <= '9'; }))
            name = genre_at(std::stoi(inside));

        // A parenthesis the list does not know is not a reference; it stays as text, as it is.
        if (name.empty()) break;

        last = std::move(name);

        said = said.substr(closed + 1);
    }

    if (said.starts_with("((")) said = said.substr(1);

    return said.empty() ? last : said;
}

// The genres of the file, without repeats, with genre numbers turned into names.
[[nodiscard]] std::vector<std::string> genres_of(const talcite::meta::Description& told) {
    std::vector<std::string> made;

    const auto put = [&](std::string one) {
        if (!one.empty() && std::find(made.begin(), made.end(), one) == made.end()) made.push_back(std::move(one));
    };

    // A genre number depends on the scheme: ID3v1 counts from zero, "gnre" in MP4 from one.
    for (const Row* found : ranked(told, Want::genre)) {
        const Row& row = *found;
        bool any = false;

        for (const Field& one : told.fields) {
            if (one.scheme != row.scheme || one.key != row.key) continue;

            any = true;

            if (const std::int64_t* number = std::get_if<std::int64_t>(&one.value)) {
                put(genre_at(row.scheme == Scheme::itunes ? *number - 1 : *number));
                continue;
            }

            const std::string said = text_of(one.value);

            put(row.scheme == Scheme::id3v2 ? genre_of(said) : said);
        }

        if (any) break;
    }

    return made;
}

}

// What the tags of a file say: title, artists, album, years, track and disc numbers, genres and
// MusicBrainz identifiers, plus the duration. Artists come from the separate list when there is one.
Tagged tags_of(const talcite::meta::Description& told) {
    Tagged made;

    made.title = first(told, Want::title);
    made.artists = texts(told, Want::artists);

    if (made.artists.empty()) made.artists = texts(told, Want::artist);

    made.album = first(told, Want::album);
    made.album_artist = first(told, Want::album_artist);
    made.released = year(told, Want::released);
    made.original = year(told, Want::original);

    const Counted track = counted(told, Want::track);
    const Counted disc = counted(told, Want::disc);

    made.track = track.one;
    made.tracks = track.all ? track.all : lone(told, Want::tracks);
    made.disc = disc.one;
    made.discs = disc.all ? disc.all : lone(told, Want::discs);
    made.compilation = yes(told, Want::compilation);
    made.genres = genres_of(told);

    for (const auto& [want, key] : named_ids)
        if (std::string id = first(told, want); !id.empty()) made.ids.emplace(std::string{key}, std::move(id));

    made.duration = told.properties.duration;

    return made;
}

}
