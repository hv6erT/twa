#include "tagged.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// **Znaczenie znaczników muzycznych.** talcite oddaje pola w pisowni formatu — TPE2, ALBUMARTIST,
// aART — i niczego nie tłumaczy; tu dopiero pole dostaje znaczenie. Funkcja jest czysta: bierze opis
// z szwu metadanych i nie dotyka dysku, więc próbuje się ją bez plików dźwiękowych.
//
// **Jedna tabela, kolejność to pierwszeństwo.** Wiersz to (znaczenie, schemat, klucz); dla każdego
// znaczenia wygrywa pierwszy wiersz, który w pliku jest, i daje wszystkie swoje wartości — schematów
// nie mieszamy, bo trzy znaczniki w jednym MP3 mówią zwykle to samo trzy razy, czasem w trzech
// stanach aktualności. Schematy idą od własnego dla kontenera (niżej, `order_of`), a ID3v1 zawsze
// na końcu — ucina do 30 znaków i nie zna wielu wartości. Klucze za dokumentacją MusicBrainz Picard (mapowanie znaczników): to, co
// pisze Picard, piszą też foobar2000, Mp3tag i beets.
//
// **Wierność, nie domysły.** Wykonawca albumu zostaje pusty, gdy go nie ma — o „pierwszy wykonawca
// utworu" i „Various Artists" przy składance rozstrzyga rozpoznanie albumu, które widzi wszystkie
// utwory, a nie jeden. Rok wydania i rok pierwszego wydania stoją osobno (DATE 2011 przy ORIGINALDATE
// 1973 to remaster), a który pójdzie do nazwy, mówi rozpoznanie.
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

// Identyfikatory MusicBrainz pod kluczami, którymi twa zapisuje je w NFO (`musicbrainzalbum`…).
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

    // Lista wykonawców osobno (Picard: ARTISTS) — gdy jest, mówi więcej niż jeden napis „A feat. B".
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

    // Uwaga na nazwy: w Vorbis i MP4 „track id" to nagranie, a utwór wydania ma „release track".
    {Want::recording_id, Scheme::id3v2, "UFID:http://musicbrainz.org"},
    {Want::recording_id, Scheme::vorbis, "MUSICBRAINZ_TRACKID"},
    {Want::recording_id, Scheme::itunes, "----:com.apple.iTunes:MusicBrainz Track Id"},
    {Want::recording_id, Scheme::ape, "MUSICBRAINZ_TRACKID"},

    {Want::track_id, Scheme::id3v2, "TXXX:MusicBrainz Release Track Id"},
    {Want::track_id, Scheme::vorbis, "MUSICBRAINZ_RELEASETRACKID"},
    {Want::track_id, Scheme::itunes, "----:com.apple.iTunes:MusicBrainz Release Track Id"},
    {Want::track_id, Scheme::ape, "MUSICBRAINZ_RELEASETRACKID"},
});

// Gatunki ID3v1 z rozszerzeniem Winampa, numerowane od zera — ten sam słownik czyta „(13)" w TCON,
// bajt gatunku w ID3v1 i „gnre" w MP4 (tam od jedynki).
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

// **Schemat własny kontenera pierwszy.** ID3v2 przed strumieniem FLAC to obcy znacznik (zostawiony przez
// program, który FLAC-a nie znał), a komentarze Vorbis — jego własne; w WavPacku własny jest APE,
// w MP4 — iTunes. Dla MP3 i nieznanych zostaje porządek z tabeli. ID3v1 zawsze na końcu.
using Order = std::array<Scheme, 5>;

[[nodiscard]] Order order_of(std::string_view type) {
    if (type == "audio/flac" || type == "audio/ogg") return {Scheme::vorbis, Scheme::id3v2, Scheme::ape, Scheme::itunes, Scheme::id3v1};

    if (type == "audio/mp4" || type == "video/mp4" || type == "video/quicktime")
        return {Scheme::itunes, Scheme::id3v2, Scheme::vorbis, Scheme::ape, Scheme::id3v1};

    if (type == "audio/x-wavpack" || type == "audio/x-ape" || type == "audio/x-musepack")
        return {Scheme::ape, Scheme::id3v2, Scheme::vorbis, Scheme::itunes, Scheme::id3v1};

    return {Scheme::id3v2, Scheme::ape, Scheme::vorbis, Scheme::itunes, Scheme::id3v1};
}

// Wiersze danego znaczenia w porządku pierwszeństwa dla tego pliku: schematami według kontenera,
// w schemacie — według tabeli.
[[nodiscard]] std::vector<const Row*> ranked(const talcite::meta::Description& told, Want want) {
    std::vector<const Row*> made;

    for (const Scheme scheme : order_of(told.type))
        for (const Row& row : rows)
            if (row.want == want && row.scheme == scheme) made.push_back(&row);

    return made;
}

// Wartości pierwszego wiersza, który w pliku jest, w kolejności z pliku.
[[nodiscard]] std::vector<const Value*> values(const talcite::meta::Description& told, Want want) {
    std::vector<const Value*> made;

    for (const Row* row : ranked(told, want)) {
        for (const Field& one : told.fields)
            if (one.scheme == row->scheme && one.key == row->key) made.push_back(&one.value);

        if (!made.empty()) return made;
    }

    return made;
}

[[nodiscard]] std::string trimmed(std::string_view given) {
    const auto blank = [](char one) { return one == ' ' || one == '\t' || one == '\r' || one == '\n'; };

    while (!given.empty() && blank(given.front())) given.remove_prefix(1);

    while (!given.empty() && blank(given.back())) given.remove_suffix(1);

    return std::string{given};
}

[[nodiscard]] std::string text_of(const Value& one) {
    if (const std::string* said = std::get_if<std::string>(&one)) return trimmed(*said);

    return std::to_string(std::get<std::int64_t>(one));
}

[[nodiscard]] std::vector<std::string> texts(const talcite::meta::Description& told, Want want) {
    std::vector<std::string> made;

    for (const Value* one : values(told, want))
        if (std::string said = text_of(*one); !said.empty() && std::find(made.begin(), made.end(), said) == made.end())
            made.push_back(std::move(said));

    return made;
}

[[nodiscard]] std::string first(const talcite::meta::Description& told, Want want) {
    std::vector<std::string> all = texts(told, want);

    return all.empty() ? std::string{} : std::move(all.front());
}

// Liczba naturalna z początku napisu; reszta napisu nie przeszkadza („05", „5/12", „5 of 12").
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

// Numer i liczba: „5/12" (ID3, APE, trkn z talcite), „5" albo liczba wprost.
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

[[nodiscard]] std::optional<int> lone(const talcite::meta::Description& told, Want want) {
    return counted(told, want).one;
}

// Rok z daty w każdej spotykanej postaci: „1999", „1999-03-04", „1999-03-04T12:00".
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

[[nodiscard]] bool yes(const talcite::meta::Description& told, Want want) {
    const std::vector<const Value*> found = values(told, want);

    if (found.empty()) return false;

    if (const std::int64_t* number = std::get_if<std::int64_t>(found.front())) return *number != 0;

    std::string said = text_of(*found.front());

    for (char& one : said)
        if (one >= 'A' && one <= 'Z') one = static_cast<char>(one - 'A' + 'a');

    return said == "1" || said == "true" || said == "yes";
}

[[nodiscard]] std::string genre_at(std::int64_t index) {
    if (index < 0 || static_cast<std::size_t>(index) >= genres.size()) return {};

    return std::string{genres[static_cast<std::size_t>(index)]};
}

// TCON: „(13)" to numer z ID3v1, „(13)Pop" — numer z doprecyzowaniem (wygrywa napis), „(RX)" i „(CR)"
// to remiks i przeróbka, „((" — nawias dosłowny. Sama liczba („13", tak pisze 2.4) też jest numerem.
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

        // Nawias, którego słownik nie zna, nie jest odnośnikiem — zostaje napisem, jak stoi.
        if (name.empty()) break;

        last = std::move(name);

        said = said.substr(closed + 1);
    }

    if (said.starts_with("((")) said = said.substr(1);

    return said.empty() ? last : said;
}

[[nodiscard]] std::vector<std::string> genres_of(const talcite::meta::Description& told) {
    std::vector<std::string> made;

    const auto put = [&](std::string one) {
        if (!one.empty() && std::find(made.begin(), made.end(), one) == made.end()) made.push_back(std::move(one));
    };

    // Numer gatunku zależy od schematu: ID3v1 liczy od zera, „gnre" w MP4 — od jedynki.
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
