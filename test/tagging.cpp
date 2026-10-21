#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "talcite/meta.hpp"
#include "tagged.hpp"

#include "proving.hpp"

// The meaning of music tags (`tags_of`). The descriptions are written here by hand, in the
// spelling talcite hands them over in; parsing the files has its own trials in talcite-adapters,
// on files made by other tools, and here we only check what each field means. The keys are those
// MusicBrainz Picard writes.

using namespace twa::shelf;
using talcite::meta::Description;
using talcite::meta::Field;
using talcite::meta::Scheme;

namespace {

// A text field of the given tag scheme.
[[nodiscard]] Field said(Scheme scheme, std::string key, std::string value) { return {scheme, std::move(key), std::move(value)}; }

// A numeric field of the given tag scheme.
[[nodiscard]] Field counted(Scheme scheme, std::string key, std::int64_t value) { return {scheme, std::move(key), value}; }

// A file description holding just these fields.
[[nodiscard]] Description described(std::vector<Field> fields) {
    Description made;

    made.fields = std::move(fields);

    return made;
}

}

TRIAL("Tags: ID3v2.4 from Picard, every meaning at once") {
    Description told = described({
        said(Scheme::id3v2, "TIT2", "Money"),
        said(Scheme::id3v2, "TPE1", "Pink Floyd"),
        said(Scheme::id3v2, "TPE2", "Pink Floyd"),
        said(Scheme::id3v2, "TALB", "The Dark Side of the Moon"),
        said(Scheme::id3v2, "TDRC", "2011-09-26"),
        said(Scheme::id3v2, "TDOR", "1973-03-01"),
        said(Scheme::id3v2, "TRCK", "6/10"),
        said(Scheme::id3v2, "TPOS", "1/1"),
        said(Scheme::id3v2, "TCON", "Progressive Rock"),
        said(Scheme::id3v2, "TXXX:MusicBrainz Album Id", "album-id"),
        said(Scheme::id3v2, "TXXX:MusicBrainz Release Group Id", "group-id"),
        said(Scheme::id3v2, "TXXX:MusicBrainz Artist Id", "artist-id"),
        said(Scheme::id3v2, "TXXX:MusicBrainz Album Artist Id", "artist-id"),
        said(Scheme::id3v2, "TXXX:MusicBrainz Release Track Id", "track-id"),
        said(Scheme::id3v2, "UFID:http://musicbrainz.org", "recording-id"),
    });

    told.properties.duration = std::chrono::milliseconds{382000};

    const Tagged got = tags_of(told);

    same(got.title, std::string{"Money"});
    ought(got.artists == std::vector<std::string>{"Pink Floyd"});
    same(got.album, std::string{"The Dark Side of the Moon"});
    same(got.album_artist, std::string{"Pink Floyd"});
    ought(got.released == 2011);
    ought(got.original == 1973);
    ought(got.track == 6);
    ought(got.tracks == 10);
    ought(got.disc == 1);
    ought(got.discs == 1);
    ought(!got.compilation);
    ought(got.genres == std::vector<std::string>{"Progressive Rock"});
    ought(got.ids == std::map<std::string, std::string>{
                         {"musicbrainzalbum", "album-id"},
                         {"musicbrainzreleasegroup", "group-id"},
                         {"musicbrainzartist", "artist-id"},
                         {"musicbrainzalbumartist", "artist-id"},
                         {"musicbrainztrack", "track-id"},
                         {"musicbrainzrecording", "recording-id"},
                     });
    ought(got.duration == std::chrono::milliseconds{382000});
}

// ID3v2.3: the year in TYER, the first release in TORY, the genre as an ID3v1 number. Beside it an
// ID3v1 tag with the title cut to 30 characters: ID3v2 wins, and the schemes do not mix.
TRIAL("Tags: ID3v2.3 with TYER, TORY and genres by number, ID3v1 only as a fallback") {
    const Tagged got = tags_of(described({
        said(Scheme::id3v2, "TIT2", "A Very Long Title That Goes On And On"),
        said(Scheme::id3v2, "TYER", "1999"),
        said(Scheme::id3v2, "TORY", "1980"),
        said(Scheme::id3v2, "TRCK", "05"),
        said(Scheme::id3v2, "TCON", "(13)"),
        said(Scheme::id3v2, "TCON", "(17)Rock & Roll"),
        said(Scheme::id3v2, "TCON", "(RX)"),
        said(Scheme::id3v1, "title", "A Very Long Title That Goes On"),
        said(Scheme::id3v1, "artist", "Z ID3v1"),
        counted(Scheme::id3v1, "genre", 0),
    }));

    same(got.title, std::string{"A Very Long Title That Goes On And On"});
    ought(got.artists == std::vector<std::string>{"Z ID3v1"});
    ought(got.released == 1999);
    ought(got.original == 1980);
    ought(got.track == 5);
    ought(!got.tracks);
    ought(got.genres == std::vector<std::string>{"Pop", "Rock & Roll", "Remix"});
}

TRIAL("Tags: Vorbis with a list of artists, album artist in another spelling, separate totals, a compilation") {
    const Tagged got = tags_of(described({
        said(Scheme::vorbis, "TITLE", "Tytuł"),
        said(Scheme::vorbis, "ARTIST", "Pierwszy feat. Drugi"),
        said(Scheme::vorbis, "ARTISTS", "Pierwszy"),
        said(Scheme::vorbis, "ARTISTS", "Drugi"),
        said(Scheme::vorbis, "ALBUM ARTIST", "Różni wykonawcy"),
        said(Scheme::vorbis, "DATE", "1999-03-04"),
        said(Scheme::vorbis, "ORIGINALYEAR", "1980"),
        said(Scheme::vorbis, "TRACKNUMBER", "3"),
        said(Scheme::vorbis, "TRACKTOTAL", "10"),
        said(Scheme::vorbis, "DISCNUMBER", "2"),
        said(Scheme::vorbis, "DISCTOTAL", "2"),
        said(Scheme::vorbis, "COMPILATION", "1"),
        said(Scheme::vorbis, "GENRE", "Jazz"),
        said(Scheme::vorbis, "GENRE", "Funk"),
        said(Scheme::vorbis, "GENRE", "Jazz"),
        said(Scheme::vorbis, "MUSICBRAINZ_TRACKID", "recording-id"),
        said(Scheme::vorbis, "MUSICBRAINZ_RELEASETRACKID", "track-id"),
    }));

    ought(got.artists == std::vector<std::string>{"Pierwszy", "Drugi"});
    same(got.album_artist, std::string{"Różni wykonawcy"});
    ought(got.released == 1999);
    ought(got.original == 1980);
    ought(got.track == 3);
    ought(got.tracks == 10);
    ought(got.disc == 2);
    ought(got.discs == 2);
    ought(got.compilation);
    ought(got.genres == std::vector<std::string>{"Jazz", "Funk"});

    // In Vorbis "track id" is the recording, while the release's track has "release track".
    ought(got.ids == std::map<std::string, std::string>{{"musicbrainzrecording", "recording-id"}, {"musicbrainztrack", "track-id"}});
}

TRIAL("Tags: iTunes with pairs as text, numbers, gnre counted from one, custom fields") {
    const Tagged got = tags_of(described({
        said(Scheme::itunes, "©nam", "Tytuł"),
        said(Scheme::itunes, "©ART", "Wykonawca"),
        said(Scheme::itunes, "aART", "Wykonawca albumu"),
        said(Scheme::itunes, "©alb", "Album"),
        said(Scheme::itunes, "©day", "1999-03-04T08:00:00Z"),
        said(Scheme::itunes, "trkn", "5/12"),
        said(Scheme::itunes, "disk", "1/2"),
        counted(Scheme::itunes, "cpil", 1),
        counted(Scheme::itunes, "gnre", 14),
        said(Scheme::itunes, "----:com.apple.iTunes:MusicBrainz Album Id", "album-id"),
        said(Scheme::itunes, "----:com.apple.iTunes:MusicBrainz Track Id", "recording-id"),
    }));

    same(got.title, std::string{"Tytuł"});
    ought(got.artists == std::vector<std::string>{"Wykonawca"});
    same(got.album_artist, std::string{"Wykonawca albumu"});
    ought(got.released == 1999);
    ought(got.track == 5);
    ought(got.tracks == 12);
    ought(got.disc == 1);
    ought(got.discs == 2);
    ought(got.compilation);
    ought(got.genres == std::vector<std::string>{"Pop"});
    ought(got.ids == std::map<std::string, std::string>{{"musicbrainzalbum", "album-id"}, {"musicbrainzrecording", "recording-id"}});
}

TRIAL("Tags: APE before ID3v1, ID3v1 genre number counted from zero") {
    const Tagged got = tags_of(described({
        said(Scheme::ape, "TITLE", "Z APE"),
        said(Scheme::ape, "ALBUM ARTIST", "AA"),
        said(Scheme::ape, "TRACK", "7/9"),
        said(Scheme::ape, "YEAR", "2001"),
        said(Scheme::id3v1, "title", "Z ID3v1"),
        said(Scheme::id3v1, "album", "Album z ID3v1"),
        counted(Scheme::id3v1, "track", 3),
        counted(Scheme::id3v1, "genre", 17),
    }));

    same(got.title, std::string{"Z APE"});
    same(got.album, std::string{"Album z ID3v1"});
    same(got.album_artist, std::string{"AA"});
    ought(got.track == 7);
    ought(got.tracks == 9);
    ought(got.released == 2001);
    ought(got.genres == std::vector<std::string>{"Rock"});
}

TRIAL("Tags: fidelity, a missing value stays missing and is not guessed") {
    const Tagged none = tags_of(Description{});

    ought(none == Tagged{});

    // The album artist does not come from the track artist; a year or a number that cannot be read
    // does not exist; empty values are dropped.
    const Tagged got = tags_of(described({
        said(Scheme::id3v2, "TPE1", "Tylko utwór"),
        said(Scheme::id3v2, "TPE1", ""),
        said(Scheme::id3v2, "TDRC", "abcd"),
        said(Scheme::id3v2, "TORY", "19999"),
        said(Scheme::id3v2, "TRCK", "0"),
        said(Scheme::id3v2, "TPOS", "/2"),
        said(Scheme::id3v2, "TCMP", "0"),
        said(Scheme::id3v2, "TCON", "((nawias"),
        said(Scheme::id3v2, "TCON", "13"),
        said(Scheme::id3v2, "TCON", "(999)"),
    }));

    ought(got.artists == std::vector<std::string>{"Tylko utwór"});
    ought(got.album_artist.empty());
    ought(!got.released);
    ought(!got.original);
    ought(!got.track);
    ought(!got.disc);
    ought(!got.compilation);
    ought(got.genres == std::vector<std::string>{"(nawias", "Pop", "(999)"});
}

// ID3v2 in front of a FLAC stream was left by a program that did not know FLAC; FLAC's own tags
// are the Vorbis comments. In MP3 the same two schemes rank the other way round.
TRIAL("Tags: the container's own scheme wins over a foreign one") {
    Description flac = described({
        said(Scheme::id3v2, "TIT2", "Z obcego ID3"),
        said(Scheme::vorbis, "TITLE", "Z komentarzy FLAC"),
        said(Scheme::id3v2, "TPE1", "Tylko w ID3"),
    });

    flac.type = "audio/flac";

    const Tagged got = tags_of(flac);

    same(got.title, std::string{"Z komentarzy FLAC"});
    ought(got.artists == std::vector<std::string>{"Tylko w ID3"});

    Description mp3 = flac;

    mp3.type = "audio/mpeg";

    same(tags_of(mp3).title, std::string{"Z obcego ID3"});

    Description wavpack = described({
        said(Scheme::id3v2, "TIT2", "Z ID3v2"),
        said(Scheme::id3v2, "TPE1", "Wykonawca z ID3v2"),
        said(Scheme::ape, "TITLE", "Z APE"),
        said(Scheme::ape, "ARTIST", "Wykonawca z APE"),
    });

    wavpack.type = "audio/x-wavpack";

    // Multiple values come from one scheme: the artists of two tag schemes are not merged.
    const Tagged own = tags_of(wavpack);

    same(own.title, std::string{"Z APE"});
    ought(own.artists == std::vector<std::string>{"Wykonawca z APE"});
}

// The title of a Matroska file is the field TITLE of its own scheme, which goes first in Matroska
// and WebM; in other containers it ranks after their own schemes.
TRIAL("Tags: the title of a Matroska file") {
    Description mkv = described({
        said(Scheme::id3v2, "TIT2", "Z ID3"),
        said(Scheme::matroska, "TITLE", "Heat"),
    });

    mkv.type = "video/x-matroska";

    same(tags_of(mkv).title, std::string{"Heat"});

    Description webm = mkv;

    webm.type = "video/webm";

    same(tags_of(webm).title, std::string{"Heat"});

    Description mp4 = described({
        said(Scheme::matroska, "TITLE", "Heat"),
        said(Scheme::itunes, "\xC2\xA9nam", "Z MP4"),
    });

    mp4.type = "video/mp4";

    same(tags_of(mp4).title, std::string{"Z MP4"});
    same(tags_of(described({said(Scheme::matroska, "TITLE", "Heat")})).title, std::string{"Heat"});
}
