#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"

#include "tal/testing.hpp"

#include "albums.hpp"
#include "albumsaid.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "incoming.hpp"
#include "inquiry.hpp"
#include "library.hpp"
#include "measured.hpp"
#include "music.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "playlists.hpp"
#include "said.hpp"
#include "seen.hpp"
#include "shelving.hpp"
#include "sources.hpp"
#include "tidying.hpp"

// The music of a library: a track as its tags say it, whatever scheme holds them, and where every
// server wants it: the artist of the album, the album with its year, the discs, the number and the
// title.

namespace {

using tal::Path;
using tal::meta::Field;
using tal::meta::Scheme;
using namespace std::chrono_literals;
using twa::Recognized;
using twa::Standing;
using twa::TidyStep;
using twa::Track;
using twa::trial::Desk;
using twa::trial::mp3;

// A description holding `fields`, `seconds` long.
tal::meta::Description told(std::vector<Field> fields, int seconds = 0) {
    tal::meta::Description made;

    made.fields = std::move(fields);

    if (seconds > 0) made.properties.duration = std::chrono::seconds{seconds};

    return made;
}

// A track of `album` by `artist` (the artist of the album), numbered `number`, of `year`.
std::string tagged(const std::string& artist, const std::string& album, const std::string& title, const std::string& number, const std::string& year = "1981") {
    return mp3({{"TPE2", artist}, {"TALB", album}, {"TIT2", title}, {"TRCK", number}, {"TDRC", year}});
}

// The library of music /Muzyka of the disk of `desk`: an album named by its tags, one only by its
// folder, an artist with an album in place, an album of two discs, a folder of tracks of three
// albums, a track alone with tags and one without, a note.
void stock(Desk& desk) {
    desk.make_folder("/Muzyka/Gould - Goldberg");
    desk.write_file("/Muzyka/Gould - Goldberg/01 aria.mp3", tagged("Bach", "Goldberg-Variationen", "Aria", "1/2"));
    desk.write_file("/Muzyka/Gould - Goldberg/02.mp3", tagged("Bach", "Goldberg-Variationen", "Variatio 1", "2/2"));
    desk.write_file("/Muzyka/Gould - Goldberg/cover.jpg", "c");
    desk.make_folder("/Muzyka/Kult - Spokojnie (1988)");
    desk.write_file("/Muzyka/Kult - Spokojnie (1988)/01 Spokojnie.mp3", "bez tagów");
    desk.make_folder("/Muzyka/Chopin/Nokturny (1996)");
    desk.write_file("/Muzyka/Chopin/Nokturny (1996)/01 - Nokturn.mp3", tagged("Chopin", "Nokturny", "Nokturn", "1", "1996"));
    desk.make_folder("/Muzyka/The Wall/CD1");
    desk.make_folder("/Muzyka/The Wall/CD2");
    desk.write_file("/Muzyka/The Wall/CD1/01.mp3", mp3({{"TPE1", "Pink Floyd"}, {"TALB", "The Wall"}, {"TIT2", "In the Flesh?"}, {"TRCK", "1"}, {"TPOS", "1/2"}, {"TDRC", "1979"}}));
    desk.write_file("/Muzyka/The Wall/CD2/01.mp3", mp3({{"TPE1", "Pink Floyd"}, {"TALB", "The Wall"}, {"TIT2", "Hey You"}, {"TRCK", "1"}, {"TDRC", "1979"}}));
    desk.make_folder("/Muzyka/Mix");
    desk.write_file("/Muzyka/Mix/a.mp3", tagged("A", "Jeden", "a", "1"));
    desk.write_file("/Muzyka/Mix/b.mp3", tagged("B", "Dwa", "b", "1"));
    desk.write_file("/Muzyka/Mix/c.mp3", tagged("C", "Trzy", "c", "1"));
    desk.write_file("/Muzyka/luzem.mp3", tagged("Kult", "Tata 2", "Arahja", "3", "1996"));
    desk.write_file("/Muzyka/szum.mp3", "bez tagów");
    desk.write_file("/Muzyka/notatki.txt", "n");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));
}

// A release of "Album" by "Band" of the year `year` (its group's first `first`), its three tracks
// of the lengths `lengths` in seconds.
twa::AlbumRelease release(std::string id, std::optional<int> year, std::optional<int> first, std::vector<int> lengths, std::string country = "GB") {
    twa::AlbumRelease made;
    const std::vector<std::string> titles{"One", "Two", "Three"};

    made.source = "musicbrainz";
    made.id = std::move(id);
    made.group_id = "g";
    made.title = "Album";
    made.artist = "Band";
    made.year = year;
    made.first_year = first;
    made.country = std::move(country);
    made.medium = "CD";

    for (std::size_t at = 0; at < lengths.size(); ++at) made.tracks.push_back(twa::Released{1, static_cast<int>(at + 1), titles[at % 3], {}, std::chrono::seconds{lengths[at]}, "r" + std::to_string(at)});

    return made;
}

// The album on the disk: "Album" by "Band" of `year`, its tracks of the lengths `lengths`.
twa::AlbumClues album_clues(std::optional<int> year, std::vector<int> lengths) {
    twa::AlbumClues made{"Band", "Album", year, {}};
    const std::vector<std::string> titles{"One", "Two", "Three"};

    for (std::size_t at = 0; at < lengths.size(); ++at) {
        Track one;

        one.title = titles[at % 3];
        one.number = static_cast<int>(at + 1);
        one.length = std::chrono::seconds{lengths[at]};
        made.tracks.push_back(std::move(one));
    }

    return made;
}

// Whether `where` is on the disk of `desk`.
bool on_disk(Desk& desk, const std::string& where) {
    return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value();
}

}

// Dates, numbers of tracks and discs as tags write them; a track from ID3v2, from Vorbis comments,
// from iTunes, each field taken from the first scheme that holds it (ID3v2 before ID3v1).
TRIAL("Music: a track as its tags say it") {
    SAME(twa::year_said("1996-05-01", 2026), std::optional<int>{1996});
    SAME(twa::year_said("1996", 2026), std::optional<int>{1996});
    SAME(twa::year_said("2049", 2026), std::optional<int>{});
    SAME(twa::year_said("96", 2026), std::optional<int>{});
    SAME(twa::numbers_said("5/12"), (std::pair<std::optional<int>, std::optional<int>>{5, 12}));
    SAME(twa::numbers_said("05"), (std::pair<std::optional<int>, std::optional<int>>{5, std::nullopt}));
    SAME(twa::numbers_said("0/0"), (std::pair<std::optional<int>, std::optional<int>>{}));

    const Track mp3 = twa::track_of(Path{"/M/a.mp3"},
                                    told({{Scheme::id3v2, "TIT2", std::string{"Nokturn b-moll"}}, {Scheme::id3v2, "TPE1", std::string{"Maria João Pires"}},
                                          {Scheme::id3v2, "TALB", std::string{"Nokturny"}}, {Scheme::id3v2, "TDRC", std::string{"1996-03"}},
                                          {Scheme::id3v2, "TRCK", std::string{"1/21"}}, {Scheme::id3v2, "TPOS", std::string{"1/2"}},
                                          {Scheme::id3v2, "TXXX:MusicBrainz Album Id", std::string{"r-1"}}, {Scheme::id3v1, "title", std::string{"Nokturn b-mo"}}},
                                         347),
                                    2026);

    SAME(mp3.title, std::string{"Nokturn b-moll"});
    SAME(mp3.credited(), std::string{"Maria João Pires"});
    SAME(mp3.year, std::optional<int>{1996});
    SAME(mp3.number, std::optional<int>{1});
    SAME(mp3.numbers, std::optional<int>{21});
    SAME(mp3.disc, std::optional<int>{1});
    SAME(mp3.discs, std::optional<int>{2});
    SAME(mp3.release_id, std::string{"r-1"});
    SAME(mp3.length, std::optional<std::chrono::seconds>{347});

    const Track flac = twa::track_of(Path{"/M/b.flac"},
                                     told({{Scheme::vorbis, "TITLE", std::string{"Aria"}}, {Scheme::vorbis, "ARTIST", std::string{"Glenn Gould"}},
                                           {Scheme::vorbis, "ALBUMARTIST", std::string{"Bach"}}, {Scheme::vorbis, "TRACKNUMBER", std::string{"1"}},
                                           {Scheme::vorbis, "TRACKTOTAL", std::string{"32"}}, {Scheme::vorbis, "DATE", std::string{"1981"}}}),
                                     2026);

    SAME(flac.credited(), std::string{"Bach"});
    SAME(flac.numbers, std::optional<int>{32});

    const Track m4a = twa::track_of(Path{"/M/c.m4a"}, told({{Scheme::itunes, "\xC2\xA9nam", std::string{"Track"}}, {Scheme::itunes, "trkn", std::string{"5/12"}}}), 2026);

    SAME(m4a.title, std::string{"Track"});
    SAME(m4a.number, std::optional<int>{5});
}

// Where tracks go: "Artist/Album (Year)/NN - Title.ext" on every server, the discs of an album of
// many in "Disc N", the names made safe, an album without an artist under Various Artists, a track
// without tags by its own name.
TRIAL("Music: where the servers want a track") {
    Track one;

    one.where = Path{"/M/x/01 aria.flac"};
    one.title = "Aria: da capo";
    one.artist = "Glenn Gould";
    one.album_artist = "Bach, Johann Sebastian";
    one.album = "Goldberg-Variationen";
    one.year = 1981;
    one.number = 1;
    one.disc = 2;

    SAME(twa::track_placed(one, false, "flac"), std::string{"Bach, Johann Sebastian/Goldberg-Variationen (1981)/01 - Aria - da capo.flac"});
    SAME(twa::track_placed(one, true, "flac"), std::string{"Bach, Johann Sebastian/Goldberg-Variationen (1981)/Disc 2/01 - Aria - da capo.flac"});

    Track bare;

    bare.where = Path{"/M/x/nagranie.mp3"};
    bare.album = "Składanka";

    SAME(twa::track_placed(bare, false, "mp3"), std::string{"Various Artists/Składanka/nagranie.mp3"});
    SAME(twa::album_folder("AC/DC", "Back in Black", 1980), std::string{"AC-DC/Back in Black (1980)"});
}

// A library of music recognized from the disk: an album by the commonest of its tags, its files
// with their places (the rest of the folder beside the tracks); an album without tags by the name
// of its folder; an artist of albums in place; the discs from their folders and tags; a folder
// whose tracks disagree on the album to be decided; a track alone by its tags, or unknown.
TRIAL("Music: albums recognized from tags and names") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    stock(desk);

    twa::Recognition known{files, Path{"/Muzyka"}, twa::Library{twa::Holding::music}};

    known.start(Path{"/Muzyka"}, tal::wait(desk.loop, desk.memory->list(Path{"/Muzyka"})));
    QUIETED(desk.loop);

    const Recognized* goldberg = known.of("Gould - Goldberg");

    OUGHT(goldberg != nullptr);
    SAME(goldberg->standing, Standing::moving);
    SAME(goldberg->target, std::string{"Bach/Goldberg-Variationen (1981)"});
    SAME(goldberg->name.title, std::string{"Goldberg-Variationen"});
    SAME(goldberg->inside, (std::vector<std::pair<std::string, std::string>>{{"Gould - Goldberg/01 aria.mp3", "Bach/Goldberg-Variationen (1981)/01 - Aria.mp3"},
                                                                             {"Gould - Goldberg/02.mp3", "Bach/Goldberg-Variationen (1981)/02 - Variatio 1.mp3"},
                                                                             {"Gould - Goldberg/cover.jpg", "Bach/Goldberg-Variationen (1981)/cover.jpg"}}));
    SAME(goldberg->length, twa::said::shelf::tracks(2, "2"));

    const Recognized* kult = known.of("Kult - Spokojnie (1988)");

    OUGHT(kult != nullptr);
    SAME(kult->standing, Standing::moving);
    SAME(kult->target, std::string{"Kult/Spokojnie (1988)"});

    const Recognized* chopin = known.of("Chopin");

    OUGHT(chopin != nullptr);
    SAME(chopin->standing, Standing::placed);
    SAME(chopin->albums, std::size_t{1});

    const Recognized* wall = known.of("The Wall");

    OUGHT(wall != nullptr);
    SAME(wall->inside, (std::vector<std::pair<std::string, std::string>>{{"The Wall/CD1/01.mp3", "Pink Floyd/The Wall (1979)/Disc 1/01 - In the Flesh.mp3"},
                                                                         {"The Wall/CD2/01.mp3", "Pink Floyd/The Wall (1979)/Disc 2/01 - Hey You.mp3"}}));

    SAME(known.of("Mix")->standing, Standing::deciding);
    SAME(known.of("luzem.mp3")->standing, Standing::moving);
    SAME(known.of("luzem.mp3")->inside, (std::vector<std::pair<std::string, std::string>>{{"luzem.mp3", "Kult/Tata 2 (1996)/03 - Arahja.mp3"}}));
    SAME(known.of("szum.mp3")->standing, Standing::unknown);
    OUGHT(known.of("notatki.txt") == nullptr);
}

// What sends an album to be decided: tracks of which only half agree on the album, tracks that
// would land on the same file; an artist with an album in place and one not moves only the files
// of the one not in place.
TRIAL("Music: an album half agreeing, tracks landing on one file, an artist partly in place") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    desk.make_folder("/Muzyka/Pół");
    desk.write_file("/Muzyka/Pół/a.mp3", tagged("Band", "Jeden", "a", "1"));
    desk.write_file("/Muzyka/Pół/b.mp3", tagged("Band", "Jeden", "b", "2"));
    desk.write_file("/Muzyka/Pół/c.mp3", tagged("Band", "Dwa", "c", "3"));
    desk.write_file("/Muzyka/Pół/d.mp3", tagged("Band", "Trzy", "d", "4"));
    desk.make_folder("/Muzyka/Dwa razy");
    desk.write_file("/Muzyka/Dwa razy/a.mp3", tagged("Band", "Album", "To samo", "1"));
    desk.write_file("/Muzyka/Dwa razy/b.mp3", tagged("Band", "Album", "To samo", "1"));
    desk.make_folder("/Muzyka/Chopin/Nokturny (1996)");
    desk.write_file("/Muzyka/Chopin/Nokturny (1996)/01 - Nokturn.mp3", tagged("Chopin", "Nokturny", "Nokturn", "1", "1996"));
    desk.make_folder("/Muzyka/Chopin/Etiudy");
    desk.write_file("/Muzyka/Chopin/Etiudy/01.mp3", tagged("Chopin", "Etiudy", "Etiuda", "1", "1990"));
    tal::wait(desk.loop, twa::found_library(files, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));

    twa::Recognition known{files, Path{"/Muzyka"}, twa::Library{twa::Holding::music}};

    known.start(Path{"/Muzyka"}, tal::wait(desk.loop, desk.memory->list(Path{"/Muzyka"})));
    QUIETED(desk.loop);

    SAME(known.of("Pół")->standing, Standing::deciding);
    SAME(known.of("Dwa razy")->standing, Standing::deciding);
    SAME(known.of("Chopin")->standing, Standing::moving);
    SAME(known.of("Chopin")->albums, std::size_t{2});
    SAME(known.of("Chopin")->inside, (std::vector<std::pair<std::string, std::string>>{{"Chopin/Etiudy/01.mp3", "Chopin/Etiudy (1990)/01 - Etiuda.mp3"}}));
}

// An album put in place file by file through the log: the folders of its target made, its tracks
// and cover moved, the folder it left cleared; the log read back with the clearing; taken back,
// all of it goes back, the folder cleared made again.
TRIAL("Music: an album put in place and taken back") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    const Path root{"/Muzyka"};

    stock(desk);

    Recognized album{Standing::moving, {}, "Gould - Goldberg", "Bach/Goldberg-Variationen (1981)"};

    album.inside = {{"Gould - Goldberg/01 aria.mp3", "Bach/Goldberg-Variationen (1981)/01 - Aria.mp3"}, {"Gould - Goldberg/cover.jpg", "Bach/Goldberg-Variationen (1981)/cover.jpg"}};

    const std::vector<TidyStep> steps = twa::planned(root, root / "Gould - Goldberg", true, album);

    SAME(steps, (std::vector<TidyStep>{{TidyStep::Deed::make, {}, root / "Bach"},
                                       {TidyStep::Deed::make, {}, root / "Bach" / "Goldberg-Variationen (1981)"},
                                       {TidyStep::Deed::move, root / "Gould - Goldberg" / "01 aria.mp3", root / "Bach" / "Goldberg-Variationen (1981)" / "01 - Aria.mp3"},
                                       {TidyStep::Deed::move, root / "Gould - Goldberg" / "cover.jpg", root / "Bach" / "Goldberg-Variationen (1981)" / "cover.jpg"},
                                       {TidyStep::Deed::clear, {}, root / "Gould - Goldberg"}}));

    twa::TidyLog written{{}, steps, {}};

    SAME(twa::TidyLog::read(written.saved()), std::optional<twa::TidyLog>{written});

    auto log = std::make_shared<twa::TidyLog>();

    log->steps = steps;
    (void)tal::wait(desk.loop, twa::carried_out(files, root, log));

    OUGHT(on_disk(desk, "/Muzyka/Bach/Goldberg-Variationen (1981)/01 - Aria.mp3"));
    OUGHT(on_disk(desk, "/Muzyka/Gould - Goldberg"));

    desk.remove("/Muzyka/Gould - Goldberg/02.mp3");

    auto again = std::make_shared<twa::TidyLog>();

    again->steps = steps;
    tal::wait(desk.loop, twa::take_back_steps(files, root, log));

    OUGHT(on_disk(desk, "/Muzyka/Gould - Goldberg/01 aria.mp3"));
    OUGHT(!on_disk(desk, "/Muzyka/Bach"));

    (void)tal::wait(desk.loop, twa::carried_out(files, root, again));

    OUGHT(!on_disk(desk, "/Muzyka/Gould - Goldberg"));
    SAME(again->steps.back().done, true);
    SAME(again->steps.back().doing, false);

    tal::wait(desk.loop, twa::take_back_steps(files, root, again));

    OUGHT(on_disk(desk, "/Muzyka/Gould - Goldberg/cover.jpg"));
    OUGHT(!on_disk(desk, "/Muzyka/Bach/Goldberg-Variationen (1981)"));
}

// The card of a folder of a library of music: the album as its artist and title, its year, its
// tracks and their format; an artist by its albums.
TRIAL("Music: the folder card of a library of music") {
    Desk desk;
    tal::testing::Scene scene{{.screen = {140, 20}}};
    tal::Document document{scene.time()};

    stock(desk);

    const auto card = std::make_shared<twa::FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"});

    (void)document.children().add(card->viewed());
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(card->recognition() != nullptr && !card->recognition()->running());
    OUGHT(scene.where(twa::said::shelf::album()).has_value());
    OUGHT(scene.where(twa::said::shelf::format()).has_value());
    OUGHT(scene.where("Bach – Goldberg-Variationen").has_value());
    OUGHT(scene.where(twa::said::shelf::tracks(2, "2")).has_value());
    OUGHT(scene.where(twa::said::shelf::albums(1, "1")).has_value());
    OUGHT(scene.where("MP3").has_value());
    OUGHT(scene.where("1979").has_value());
}

// An album coming into a library of music: recognized where it lies (outside the library, as
// the paste of it is), its files placed one by one
// under its album, the folders made; a file there already stays and is not placed again; moved,
// the folders it leaves go, its disc before the album.
TRIAL("Music: an album coming into the library") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    const twa::Library music{twa::Holding::music};

    stock(desk);
    desk.make_folder("/Pobrane/Spokojnie/CD1");
    desk.write_file("/Pobrane/Spokojnie/CD1/01.mp3", mp3({{"TPE1", "Kult"}, {"TALB", "Spokojnie"}, {"TIT2", "Spokojnie"}, {"TRCK", "1"}, {"TPOS", "1/2"}, {"TDRC", "1988"}}));
    desk.make_folder("/Pobrane/Spokojnie/CD2");
    desk.write_file("/Pobrane/Spokojnie/CD2/01.mp3", mp3({{"TPE1", "Kult"}, {"TALB", "Spokojnie"}, {"TIT2", "Wódka"}, {"TRCK", "1"}, {"TPOS", "2/2"}, {"TDRC", "1988"}}));
    desk.make_folder("/Muzyka/Kult/Spokojnie (1988)/Disc 2");
    desk.write_file("/Muzyka/Kult/Spokojnie (1988)/Disc 2/01 - Wódka.mp3", "w");

    twa::Recognition known{files, Path{"/Muzyka"}, music};

    known.start(Path{"/Pobrane"}, tal::wait(desk.loop, desk.memory->list(Path{"/Pobrane"})));
    QUIETED(desk.loop);

    const Recognized* album = known.of("Spokojnie");

    OUGHT(album != nullptr);
    SAME(album->standing, Standing::moving);

    twa::Arrival coming;

    coming.entry = tal::wait(desk.loop, desk.memory->look(Path{"/Pobrane/Spokojnie"})).value();
    coming.known = *album;
    OUGHT(!tal::wait(desk.loop, twa::clash_of(files, Path{"/Muzyka"}, coming.entry, coming.known, true, 2026)).has_value());

    const twa::Operation::Shelving made = tal::wait(desk.loop, twa::shelving_of(files, Path{"/Muzyka"}, music, twa::Operation::Kind::move, {coming}, twa::Options{}.vetting(), std::make_shared<twa::SieveMemory>(), 2026));

    SAME(made.placings.size(), std::size_t{1});
    SAME(made.placings.front().source.where, Path{"/Pobrane/Spokojnie/CD1/01.mp3"});
    SAME(made.placings.front().to, Path{"/Muzyka/Kult/Spokojnie (1988)/Disc 1/01 - Spokojnie.mp3"});
    SAME(made.before.size(), std::size_t{1});
    SAME(made.before.front().to, Path{"/Muzyka/Kult/Spokojnie (1988)/Disc 1"});
    SAME(made.emptied, (std::vector<Path>{Path{"/Pobrane/Spokojnie/CD1"}, Path{"/Pobrane/Spokojnie"}}));
}

// What lies in the folders of discs goes with their tracks: the cover, the log and the scans of a
// disc into its folder, those of a folder without a sound under its name; of a folder a playlist
// lists tracks of, what else is in it with them. Junk goes into the library's trash, so nothing is
// left where the album was, and an album so laid is in its place. Where the folder of one disc
// becomes the album's, its cover goes after the name of the disc.
TRIAL("Music: the files in the folders of discs go with their tracks") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    const twa::Library music{twa::Holding::music};
    const auto disc_track = [](const std::string& title, const std::string& number, const std::string& disc) {
        return mp3({{"TPE1", "Kult"}, {"TALB", "Spokojnie"}, {"TIT2", title}, {"TRCK", number}, {"TPOS", disc}, {"TDRC", "1988"}});
    };
    const auto carry = [&](const std::string& name) {
        twa::Recognition known{files, Path{"/Muzyka"}, music};

        known.start(Path{"/Pobrane"}, tal::wait(desk.loop, desk.memory->list(Path{"/Pobrane"})));
        QUIETED(desk.loop);

        twa::Arrival coming;

        coming.entry = tal::wait(desk.loop, desk.memory->look(Path{"/Pobrane/" + name})).value();
        coming.known = *known.of(name);

        twa::Operations queue;
        const std::shared_ptr<twa::Operation> moving =
            queue.shelve(twa::Operation::Kind::move, files, tal::wait(desk.loop, twa::shelving_of(files, Path{"/Muzyka"}, music, twa::Operation::Kind::move, {coming}, twa::Options{}.vetting(), std::make_shared<twa::SieveMemory>(), 2026)));

        QUIETED(desk.loop);

        return moving->stage() == twa::Stage::done && !on_disk(desk, "/Pobrane/" + name);
    };

    tal::wait(desk.loop, desk.memory->make(Path{"/Muzyka"}));
    tal::wait(desk.loop, twa::found_library(files, Path{"/Muzyka"}, music));

    for (const char* one : {"/Pobrane/a/CD1", "/Pobrane/a/CD2/Scans", "/Pobrane/a/CD3", "/Pobrane/a/Bonus"}) desk.make_folder(one);

    desk.write_file("/Pobrane/a/CD1/01.mp3", disc_track("Hej", "1", "1/2"));
    desk.write_file("/Pobrane/a/CD1/cover.jpg", "1");
    desk.write_file("/Pobrane/a/CD2/01.mp3", disc_track("Axe", "1", "2/2"));
    desk.write_file("/Pobrane/a/CD2/cover.jpg", "2");
    desk.write_file("/Pobrane/a/CD2/rip.log", "log");
    desk.write_file("/Pobrane/a/CD2/info.txt", "junk");
    desk.write_file("/Pobrane/a/CD2/Scans/cover.jpg", "scan");
    desk.write_file("/Pobrane/a/CD3/teledysk.mkv", "film");
    desk.write_file("/Pobrane/a/Bonus/c.mp3", disc_track("Krew", "1", "3/3"));
    desk.write_file("/Pobrane/a/Bonus/cover.jpg", "3");
    desk.write_file("/Pobrane/a/kult.m3u", "CD1/01.mp3\nCD2/01.mp3\nBonus/c.mp3\n");
    desk.write_file("/Pobrane/a/cover.jpg", "0");

    OUGHT(carry("a"));

    const std::string album = "/Muzyka/Kult/Spokojnie (1988)";

    for (const char* one : {"/cover.jpg", "/Disc 1/01 - Hej.mp3", "/Disc 1/cover.jpg", "/Disc 2/01 - Axe.mp3", "/Disc 2/cover.jpg", "/Disc 2/rip.log", "/Disc 2/Scans/cover.jpg", "/CD3/teledysk.mkv", "/Disc 3/01 - Krew.mp3", "/Disc 3/cover.jpg"})
        OUGHT(on_disk(desk, album + one));

    OUGHT(!on_disk(desk, album + "/Disc 2/info.txt") && !on_disk(desk, album + "/Bonus"));

    twa::AlbumRead laid = tal::wait(desk.loop, twa::album_read(files, Path{album}, 2026));

    SAME(twa::album_named(Path{"/Muzyka"}, Path{album}, std::move(laid.tracks), laid.rest, 2026).standing, Standing::placed);

    desk.make_folder("/Pobrane/b/CD1");
    desk.write_file("/Pobrane/b/CD1/01.mp3", tagged("Kult", "Tata", "Arahja", "1", "1990"));
    desk.write_file("/Pobrane/b/CD1/cover.jpg", "1");
    desk.write_file("/Pobrane/b/cover.jpg", "0");

    OUGHT(carry("b"));
    OUGHT(on_disk(desk, "/Muzyka/Kult/Tata (1990)/cover.jpg") && on_disk(desk, "/Muzyka/Kult/Tata (1990)/CD1-cover.jpg"));
}

// An album seen while its discs were still being filled, the folder of the album not changed since:
// what comes in checks the folders of the discs too and reads the album anew; a folder card takes
// what was seen. An album whose discs stand as they did opens no file again.
TRIAL("Music: a disc filled after the album was seen") {
    Desk desk;
    const auto measured = std::make_shared<twa::Measured>(desk.memory, true);
    const tal::Port<tal::fs::Files> files{measured};
    const twa::Library music{twa::Holding::music};
    auto fill = [&desk, minute = 0](const std::string& folder, const std::string& name, const std::string& bytes) mutable {
        tal::fs::Changing how;

        // A real disk stamps a folder that gets a file; the disk in memory does not.
        how.modified = std::chrono::system_clock::time_point{std::chrono::minutes{++minute}};
        desk.write_file(folder + "/" + name, bytes);
        tal::wait(desk.loop, desk.memory->change(Path{folder}, how));
    };
    const auto tracks = [&](bool checks) {
        twa::Recognition known{files, Path{"/Muzyka"}, music};

        known.set_checks_beneath(checks);
        known.start(Path{"/Pobrane"}, tal::wait(desk.loop, desk.memory->list(Path{"/Pobrane"})));
        QUIETED(desk.loop);

        return known.of("a") != nullptr ? known.of("a")->inside.size() : std::size_t{0};
    };

    tal::wait(desk.loop, desk.memory->make(Path{"/Muzyka"}));
    tal::wait(desk.loop, twa::found_library(files, Path{"/Muzyka"}, music));

    for (const char* one : {"/Pobrane/a/CD1", "/Pobrane/a/CD2"}) desk.make_folder(one);

    SAME(tracks(false), std::size_t{0});

    fill("/Pobrane/a/CD1", "01.mp3", tagged("Kult", "Tata", "Arahja", "1", "1990"));

    SAME(tracks(false), std::size_t{0});
    SAME(tracks(true), std::size_t{1});

    fill("/Pobrane/a/CD2", "01.mp3", tagged("Kult", "Tata", "Celina", "2", "1990"));

    SAME(tracks(true), std::size_t{2});

    measured->reset();

    SAME(tracks(true), std::size_t{2});
    SAME(measured->counts().opens, std::uint64_t{0});
    SAME(measured->counts().lists, std::uint64_t{1});
    SAME(tracks(false), std::size_t{2});
}

// The releases of an album weighed: two of one group told apart by the lengths of their tracks;
// a reissue by the year its group first came out, a year one off weaker, another against; the
// same count for it; a track missing or one the release does not have each a gap against it.
// The tags the chosen release would give.
TRIAL("Music: the releases of an album weighed") {
    const twa::AlbumClues disk = album_clues(1979, {201, 179, 241});
    const twa::AlbumRelease uk = release("uk", 1979, 1979, {200, 180, 240});
    const twa::AlbumRelease us = release("us", 1979, 1979, {210, 170, 250});

    SAME(twa::album_weighed(disk, uk).near, std::size_t{3});
    SAME(twa::album_weighed(disk, us).near, std::size_t{0});
    OUGHT(twa::album_weighed(disk, uk).by_lengths > 1000.0 * twa::album_weighed(disk, us).by_lengths);

    // Lengths far from every track (a day long, against a release whose tracks are as long) weigh
    // within bounds, never no number at all.
    const twa::AlbumWeighing endless = twa::album_weighed(album_clues(1979, {86400, 86400, 86400}), release("day", 1979, 1979, {1, 1, 1}));

    OUGHT(!std::isnan(endless.by_lengths) && endless.by_lengths > 0.0 && !std::isnan(endless.score()));

    const twa::AlbumWeighing reissue = twa::album_weighed(disk, release("re", 2011, 1979, {200, 180, 240}));
    const twa::AlbumWeighing near = twa::album_weighed(disk, release("near", 2011, 1978, {200, 180, 240}));
    const twa::AlbumWeighing later = twa::album_weighed(disk, release("later", 1985, 1985, {200, 180, 240}));

    SAME(reissue.year_fit, twa::ReleaseYearFit::first);
    SAME(near.year_fit, twa::ReleaseYearFit::near);
    SAME(later.year_fit, twa::ReleaseYearFit::other);
    OUGHT(reissue.score() > near.score() && near.score() > later.score());
    OUGHT(twa::album_weighed(disk, uk).score() > reissue.score());

    const twa::AlbumWeighing fewer = twa::album_weighed(album_clues(1979, {201, 179}), uk);
    const twa::AlbumWeighing more = twa::album_weighed(album_clues(1979, {201, 179, 241, 100}), uk);

    SAME(twa::album_weighed(disk, uk).by_count, 4.0);
    SAME(fewer.count_fit, twa::CountFit::fewer);
    SAME(fewer.missing, std::size_t{1});
    SAME(more.count_fit, twa::CountFit::more);
    SAME(more.extra, std::size_t{1});
    OUGHT(fewer.score() < twa::album_weighed(disk, uk).score());
    OUGHT(more.score() < twa::album_weighed(disk, uk).score());

    const std::vector<Track> tagged_as = twa::retagged(disk.tracks, uk);

    SAME(tagged_as[2].album, std::string{"Album"});
    SAME(tagged_as[2].album_artist, std::string{"Band"});
    SAME(tagged_as[2].numbers, std::optional<int>{3});
    SAME(tagged_as[2].recording_id, std::string{"r2"});
    SAME(tagged_as[2].release_id, std::string{"uk"});
    SAME(tagged_as[2].year, std::optional<int>{1979});
}

// The tracks of the disk paired with those of a release: by their numbers when the release has
// every one of them; else aligned in their order by length and title, a bonus track among them
// left out and a track the rip lacks skipped; the names a ripper gives say nothing.
TRIAL("Music: the tracks of an album paired") {
    const twa::AlbumRelease five = release("five", 1979, 1979, {200, 180, 240, 300, 150});
    twa::AlbumClues numbered = album_clues(1979, {300, 200});

    numbered.tracks[0].number = 4;
    SAME(twa::paired(numbered.tracks, five), (std::vector<std::optional<std::size_t>>{3, 1}));

    twa::AlbumClues loose = album_clues(1979, {200, 180, 95, 240, 150});

    for (Track& one : loose.tracks) {
        one.number.reset();
        one.title = "Track 0" + std::to_string(&one - loose.tracks.data() + 1);
    }

    SAME(twa::paired(loose.tracks, five), (std::vector<std::optional<std::size_t>>{0, 1, std::nullopt, 2, 4}));

    const twa::AlbumWeighing weighed = twa::album_weighed(loose, five);

    SAME(weighed.extra, std::size_t{1});
    SAME(weighed.missing, std::size_t{1});
    SAME(weighed.near, std::size_t{4});
    SAME(weighed.titled, std::size_t{0});
}

// Albums judged at two levels: the shares of the editions of one album add up, so two the same
// make the album certain and the CD of the first country its edition; the marks of an edition
// and the title without them; the numbers in the tags, the table of contents and AcoustID each
// strong; a bootleg weaker. Without releases, none.
TRIAL("Music: albums and their editions judged") {
    const twa::AlbumClues disk = album_clues(1979, {201, 179, 241});
    twa::AlbumRelease us = release("us", 1979, 1979, {200, 180, 240}, "US");
    twa::AlbumRelease de = release("de", 1979, 1979, {200, 180, 240}, "DE");
    twa::AlbumRelease other = release("single", 1979, 1979, {200});

    other.group_id = "s";
    other.title = "Single";

    const twa::AlbumJudged judged = twa::albums_judged(disk, {us, other, de});

    SAME(judged.best, std::size_t{2});
    SAME(judged.verdict, twa::Verdict::certain);
    SAME(judged.groups.size(), std::size_t{2});
    SAME(judged.groups[0].id, std::string{"g"});
    SAME(judged.groups[0].editions, (std::vector<std::size_t>{2, 0}));
    OUGHT(judged.groups[0].share > 0.95);
    OUGHT(judged.edition > 0.49 && judged.edition < 0.51);
    SAME(twa::albums_judged(disk, {}).verdict, twa::Verdict::none);

    SAME(twa::edition_marks("OK Computer [2011 Remastered] (Deluxe Edition)"), (std::vector<std::string>{"remaster", "deluxe"}));
    SAME(twa::album_title_normalized("The Wall (Deluxe Edition)"), std::string{"wall"});
    SAME(twa::album_title_normalized("Abbey Road (Remastered 2019)"), std::string{"abbey road"});
    SAME(twa::album_title_normalized("Live (At Leeds)"), std::string{"live at leeds"});

    twa::AlbumClues deluxe = disk;
    twa::AlbumRelease marked = release("dx", 2011, 1979, {200, 180, 240});

    deluxe.album = "Album (Deluxe Edition)";
    deluxe.marks = {"deluxe"};
    marked.disambiguation = "deluxe edition";
    SAME(twa::album_weighed(deluxe, marked).by_edition, 3.0);
    SAME(twa::album_weighed(deluxe, us).by_edition, 0.5);
    SAME(twa::album_weighed(disk, marked).by_edition, 0.8);
    SAME(twa::album_weighed(deluxe, us).by_title, 10.0);

    twa::AlbumClues tagged = disk;

    tagged.tracks[0].release_id = "de";
    tagged.tracks[1].recording_id = "r1";
    SAME(twa::album_weighed(tagged, de).by_ids, 2500.0);
    SAME(twa::album_weighed(tagged, other).by_ids, 0.3);

    twa::AlbumClues read = disk;

    read.read = {"de"};
    SAME(twa::album_weighed(read, de).by_disc, 50.0);
    SAME(twa::album_weighed(read, us).by_disc, 0.5);

    twa::AlbumClues heard = disk;

    heard.printed = 3;
    heard.heard = {{"de", 3}, {"us", 1}};
    SAME(twa::album_weighed(heard, de).by_heard, 125.0);
    SAME(twa::album_weighed(heard, us).by_heard, 1.25);
    SAME(twa::album_weighed(heard, other).by_heard, 0.125);

    us.status = "Bootleg";
    SAME(twa::album_weighed(disk, us).by_status, 0.3);
}

// MusicBrainz on a script of the network: the search by title and artist with our User-Agent,
// the first releases looked up for their tracks, groups and years, at one request a second; the
// answer kept, so the same album is not asked again. The Cover Art Archive gives the front covers
// of a release, of its group when the release has none (404).
TRIAL("Music: MusicBrainz and the Cover Art Archive") {
    Desk desk;
    using Line = twa::trial::ScriptedWeb::Line;

    desk.make_folder("/Muzyka");
    desk.web->script = {
        Line{"/ws/2/release/?", 200, R"({"releases": [{"id": "r-1", "score": 100}, {"id": "r-2", "score": 90}]})"},
        Line{"/ws/2/release/r-1?", 200,
             R"({"id": "r-1", "title": "Album", "date": "2011-05-02", "country": "GB", "artist-credit": [{"name": "Band", "joinphrase": " & ", "artist": {"id": "a-1"}}, {"name": "Friends"}],
                 "release-group": {"id": "g-1", "first-release-date": "1979-11-30"},
                 "media": [{"position": 1, "format": "CD", "tracks": [{"position": 1, "title": "One", "length": 200400, "recording": {"id": "rec-1"}}]},
                           {"position": 2, "format": "CD", "tracks": [{"position": 1, "title": "Two", "length": 179600, "artist-credit": [{"name": "Guest"}], "recording": {"id": "rec-2"}}]}]})"},
        Line{"/ws/2/release/r-2?", 503, "{}", {tal::net::Header{"Retry-After", "0"}}, 1},
        Line{"/ws/2/release/r-2?", 200, R"({"id": "r-2", "title": "Album", "date": "1979", "media": []})"},
        Line{"coverartarchive.org/release/r-1", 404, "{}"},
        Line{"coverartarchive.org/release-group/g-1", 200,
             R"({"images": [{"front": false, "image": "https://c/back.jpg"}, {"front": true, "image": "https://c/front.jpg", "thumbnails": {"250": "https://c/front-250.jpg", "1200": "https://c/front-1200.jpg"}}]})"},
    };

    SAME(twa::MusicBrainzSource::searched(twa::AlbumAsked{"AC/DC", "Back \"in\" Black"}), std::string{R"(release:"Back \"in\" Black" AND artist:"AC/DC")"});
    SAME(twa::MusicBrainzSource::searched(twa::AlbumAsked{std::string{twa::various_artists}, "Bravo Hits"}), std::string{R"(release:"Bravo Hits")"});

    const std::vector<std::shared_ptr<twa::Source>> sources{std::make_shared<twa::MusicBrainzSource>(), std::make_shared<twa::CoverArtSource>()};
    twa::Inquiry inquiry{tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, sources};
    const auto started = std::chrono::steady_clock::now();
    const std::vector<twa::AlbumRelease> found = tal::wait(desk.loop, inquiry.releases(twa::AlbumAsked{"Band", "Album"}));

    OUGHT(std::chrono::steady_clock::now() - started >= 1900ms);
    SAME(found.size(), std::size_t{2});
    SAME(found[0].artist, std::string{"Band & Friends"});
    SAME(found[0].artist_id, std::string{"a-1"});
    SAME(found[0].year, std::optional<int>{2011});
    SAME(found[0].first_year, std::optional<int>{1979});
    SAME(found[0].discs, 2);
    SAME(found[0].medium, std::string{"CD"});
    SAME(found[0].tracks, (std::vector<twa::Released>{{1, 1, "One", "", std::chrono::milliseconds{200400}, "rec-1"}, {2, 1, "Two", "Guest", std::chrono::milliseconds{179600}, "rec-2"}}));
    SAME(found[1].year, std::optional<int>{1979});

    const tal::net::Request& searched = desk.web->asked.front();

    OUGHT(searched.url.text().find("query=release%3A%22Album%22%20AND%20artist%3A%22Band%22") != std::string::npos);
    OUGHT(std::any_of(searched.headers.begin(), searched.headers.end(), [](const tal::net::Header& one) { return one.name == "User-Agent" && one.value == twa::user_agent; }));

    const std::size_t asked = desk.web->asked.size();

    SAME(tal::wait(desk.loop, inquiry.releases(twa::AlbumAsked{"band", "ALBUM"})), found);
    SAME(desk.web->asked.size(), asked);

    const std::vector<twa::Poster> covers = tal::wait(desk.loop, inquiry.covers({twa::Identity{"musicbrainz", "r-1"}, twa::Identity{"musicbrainz-group", "g-1"}}));

    SAME(covers, (std::vector<twa::Poster>{{"https://c/front-250.jpg", "https://c/front-1200.jpg", {}, 0, 0}}));

    twa::CoverArtSource archive;

    OUGHT(tal::wait(desk.loop, archive.covers(twa::Identity{"musicbrainz", "r-1"})).empty());
}

// MusicBrainz for an album without a title: the releases it is named by first, then those of its
// table of contents (none for one it does not know); by the titles of its tracks the releases
// most of the recordings found are on. The group's title, the status, the disambiguation and the
// barcode of a release, kept with the answers.
TRIAL("Music: MusicBrainz by the table of contents and by the titles of tracks") {
    Desk desk;
    using Line = twa::trial::ScriptedWeb::Line;

    desk.make_folder("/Muzyka");
    desk.web->script = {
        Line{"/ws/2/discid/disc-1?", 200, R"({"releases": [{"id": "r-3"}, {"id": "r-6"}]})"},
        Line{"/ws/2/discid/unknown?", 404, "{}"},
        Line{"/ws/2/recording/?", 200, R"({"recordings": [{"releases": [{"id": "r-4"}, {"id": "r-5"}]}, {"releases": [{"id": "r-5"}]}]})"},
        Line{"/ws/2/release/r-3?", 200,
             R"({"id": "r-3", "title": "OK Computer", "status": "Official", "disambiguation": "deluxe", "barcode": "0724", "release-group": {"id": "g-3", "title": "OK Computer"}, "media": []})"},
        Line{"/ws/2/release/r-4?", 200, R"({"id": "r-4", "title": "Four", "media": []})"},
        Line{"/ws/2/release/r-5?", 200, R"({"id": "r-5", "title": "Five", "media": []})"},
        Line{"/ws/2/release/r-6?", 200, R"({"id": "r-6", "title": "Six", "media": []})"},
    };

    SAME(twa::MusicBrainzSource::searched(twa::AlbumAsked{"Band", "", {"One", "", "Two"}}), std::string{R"((recording:"One" OR recording:"Two") AND artist:"Band")"});
    SAME(twa::MusicBrainzSource::searched(twa::AlbumAsked{}), std::string{});

    const std::vector<std::shared_ptr<twa::Source>> sources{std::make_shared<twa::MusicBrainzSource>()};
    twa::Inquiry inquiry{tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, sources};
    const std::vector<twa::AlbumRelease> read = tal::wait(desk.loop, inquiry.releases(twa::AlbumAsked{{}, {}, {}, "disc-1", {"r-6"}}));
    const auto ids = [](const std::vector<twa::AlbumRelease>& found) {
        std::vector<std::string> made;

        for (const twa::AlbumRelease& one : found) made.push_back(one.id);

        return made;
    };

    SAME(ids(read), (std::vector<std::string>{"r-6", "r-3"}));
    SAME(read[1].group_title, std::string{"OK Computer"});
    SAME(read[1].status, std::string{"Official"});
    SAME(read[1].disambiguation, std::string{"deluxe"});
    SAME(read[1].barcode, std::string{"0724"});

    const std::size_t asked = desk.web->asked.size();

    SAME(tal::wait(desk.loop, inquiry.releases(twa::AlbumAsked{{}, {}, {}, "disc-1", {"r-6"}})), read);
    SAME(desk.web->asked.size(), asked);
    SAME(ids(tal::wait(desk.loop, inquiry.releases(twa::AlbumAsked{"Band", "", {"One", "Two"}}))), (std::vector<std::string>{"r-5", "r-4"}));
    OUGHT(tal::wait(desk.loop, inquiry.releases(twa::AlbumAsked{{}, {}, {}, "unknown"})).empty());
}

// W10b. A playlist as it is written: the paths of its tracks (backslashes, "./"), the artist and
// the title of "#EXTINF", the lines of other kinds and the paths beyond the folder passed; an .m3u
// in Windows-1250 read as that. Its name says an album without its number, nothing as a disc's.
// The catalogue number of the name of a folder; the formats and the qualities are none. The
// barcode and the catalogue number of the tags.
TRIAL("Music: playlists read, their names, catalogue numbers in the names of folders") {
    const auto read_as = [](std::string_view bytes, bool eight) { return twa::listed_in_playlist(twa::playlist_read(bytes, eight)); };
    const std::vector<twa::Listed> read = read_as(
        "#EXTM3U\r\n#EXTINF:215,Kult - Hurra\r\nb.mp3\r\n\r\n#EXTINF:200,Wódka\r\n.\\a.mp3\r\n# a note\r\nBonus\\c.mp3\r\nhttp://x/y.mp3\r\nC:\\Muzyka\\z.mp3\r\n/z.mp3\r\n  d.mp3  ", false);

    SAME(read, (std::vector<twa::Listed>{{"b.mp3", "Kult", "Hurra", 215s}, {"a.mp3", "", "Wódka", 200s}, {"Bonus/c.mp3"}, {"d.mp3"}}));
    SAME(read_as("W\xF3" "dka", false), std::vector<twa::Listed>{{"Wódka"}});
    SAME(read_as("W\xC3\xB3" "dka", false), std::vector<twa::Listed>{{"Wódka"}});
    SAME(read_as("\xEF\xBB\xBF" "a.mp3", true), std::vector<twa::Listed>{{"a.mp3"}});
    SAME(twa::listing_named("00 - Kult - Spokojnie (1988)"), std::string{"Kult - Spokojnie (1988)"});
    SAME(twa::listing_named("00-kult-spokojnie"), std::string{"kult-spokojnie"});
    SAME(twa::listing_named("CD1"), std::string{});
    SAME(twa::listing_named("01"), std::string{});
    SAME(twa::catalog_named("Kult - Spokojnie (1988) [SRCS-9431]"), std::string{"SRCS-9431"});
    SAME(twa::catalog_named("Keith Jarrett - The Köln Concert (ECM 1064)"), std::string{"ECM 1064"});
    SAME(twa::catalog_named("Album [FLAC 24-96] (2LP) [MP3@320] [24bit-96kHz] (1997) [CD1] [Hi-Res] (Vol. 2)"), std::string{});
    SAME(twa::catalog_named("Album (Deluxe Edition)"), std::string{});

    const Track coded = twa::track_of(Path{"/a.flac"}, told({Field{Scheme::vorbis, "BARCODE", std::string{"0724384260927"}}, Field{Scheme::id3v2, "TXXX:CATALOGNUMBER", std::string{"SRCS-9431"}}}), 2026);

    SAME(coded.barcode, std::string{"0724384260927"});
    SAME(coded.catalog, std::string{"SRCS-9431"});
}

// W10b. The tracks of an album without tags as its playlist lists them: the one of two playlists
// that lists more of them; a number by its order on its disc, the artist and the title of
// "#EXTINF", a folder within it the playlist lists a disc after those of the folder itself; the
// name of the playlist names the album where the folder does not.
TRIAL("Music: an album without tags numbered, titled and named by its playlist") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    desk.make_folder("/Muzyka/rip/Bonus");
    desk.write_file("/Muzyka/rip/a.mp3", "bez tagów");
    desk.write_file("/Muzyka/rip/b.mp3", "bez tagów");
    desk.write_file("/Muzyka/rip/Bonus/c.mp3", "bez tagów");
    desk.write_file("/Muzyka/rip/00 - Kult - Spokojnie (1988).m3u", "#EXTM3U\r\n#EXTINF:215,Kult - Hurra\r\nb.mp3\r\n#EXTINF:200,Kult - W\xF3" "dka\r\n.\\a.mp3\r\nBonus\\c.mp3\r\n");
    desk.write_file("/Muzyka/rip/CD1.m3u8", "a.mp3\n");

    const std::vector<Track> tracks = tal::wait(desk.loop, twa::album_tracks(files, Path{"/Muzyka/rip"}, 2026));

    SAME(tracks.size(), std::size_t{3});

    if (tracks.size() != 3) return;

    SAME(tracks[0].where.text(), std::string{"/Muzyka/rip/Bonus/c.mp3"});
    SAME(tracks[0].disc, std::optional<int>{2});
    SAME(tracks[0].number, std::optional<int>{1});
    SAME(tracks[1].title, std::string{"Wódka"});
    SAME(tracks[1].artist, std::string{"Kult"});
    SAME(tracks[1].number, std::optional<int>{2});
    SAME(tracks[2].title, std::string{"Hurra"});
    SAME(tracks[2].number, std::optional<int>{1});
    SAME(tracks[2].listed, std::string{"Kult - Spokojnie (1988)"});

    const Recognized album = twa::album_named(Path{"/Muzyka"}, Path{"/Muzyka/rip"}, tracks, {}, 2026);

    SAME(album.target, std::string{"Kult/Spokojnie (1988)"});
    SAME(album.standing, Standing::moving);
    OUGHT(std::find(album.inside.begin(), album.inside.end(), std::pair<std::string, std::string>{"rip/b.mp3", "Kult/Spokojnie (1988)/Disc 1/01 - Hurra.mp3"}) != album.inside.end());
    OUGHT(std::find(album.inside.begin(), album.inside.end(), std::pair<std::string, std::string>{"rip/Bonus/c.mp3", "Kult/Spokojnie (1988)/Disc 2/01 - c.mp3"}) != album.inside.end());

    desk.write_file("/Muzyka/rip/a.mp3", tagged("Kult", "Spokojnie", "Wódka", "5", "1988"));

    const std::vector<Track> tagged_tracks = tal::wait(desk.loop, twa::album_tracks(files, Path{"/Muzyka/rip"}, 2026));

    SAME(tagged_tracks[1].number, std::optional<int>{5});
}

// W10b. The numbers of album.nfo, the barcode and the catalogue number weighed: the release it
// names much for it, a release of the group it names for it; the same barcode (a UPC and its EAN
// one) and the same catalogue number (written otherwise) for it, others saying nothing; each said.
TRIAL("Music: album.nfo, the barcode and the catalogue number weighed") {
    twa::AlbumClues disk = album_clues(1979, {201, 179, 241});
    twa::AlbumRelease uk = release("uk", 1979, 1979, {200, 180, 240});
    twa::AlbumRelease other = release("other", 1979, 1979, {200, 180, 240});

    other.group_id = "g-other";
    disk.described = {"uk", "g"};

    SAME(twa::album_weighed(disk, uk).by_described, 50.0);
    OUGHT(twa::album_weighed(disk, uk).described);
    SAME(twa::album_weighed(disk, release("us", 1979, 1979, {200, 180, 240})).by_described, 10.0);
    SAME(twa::album_weighed(disk, other).by_described, 1.0);

    disk.described.clear();
    disk.barcode = "724384260927";
    disk.catalog = "srcs 9431";
    uk.barcode = "0724384260927";
    uk.catalog = "SRCS-9431";
    other.barcode = "5099902987422";

    const twa::AlbumWeighing coded = twa::album_weighed(disk, uk);

    SAME(coded.by_barcode, 30.0);
    SAME(coded.by_catalog, 5.0);
    SAME(twa::album_weighed(disk, other).by_barcode, 1.0);
    SAME(twa::album_weighed(disk, other).by_catalog, 1.0);
    OUGHT(coded.score() > twa::album_weighed(disk, other).score());
    SAME(twa::barcode_normalized("0 724384 260927"), std::string{"724384260927"});
    SAME(twa::catalog_normalized("SRCS-9431"), std::string{"srcs9431"});

    const std::vector<twa::Evidence> spoken = twa::album_evidence(disk, uk, coded);
    const auto has = [&spoken](const std::string& what, const std::string& text) {
        return std::any_of(spoken.begin(), spoken.end(), [&](const twa::Evidence& one) { return one.what == what && one.said == text && one.weight > 0; });
    };

    OUGHT(has(twa::said::intake::ev_barcode(), twa::said::intake::ev_code_same()));
    OUGHT(has(twa::said::intake::ev_catalog(), twa::said::intake::ev_code_same()));

    disk.described = {"g"};

    const std::vector<twa::Evidence> grouped = twa::album_evidence(disk, uk, twa::album_weighed(disk, uk));

    OUGHT(std::any_of(grouped.begin(), grouped.end(), [](const twa::Evidence& one) { return one.what == twa::said::intake::ev_nfo() && one.said == twa::said::intake::ev_nfo_group(); }));
}

// W10b. MusicBrainz asked by the barcode (its digits) and by the catalogue number, a few releases
// of each, the answer kept by them.
TRIAL("Music: MusicBrainz by the barcode and by the catalogue number") {
    Desk desk;
    using Line = twa::trial::ScriptedWeb::Line;

    desk.make_folder("/Muzyka");
    desk.web->script = {
        Line{"query=barcode%3A%220724384260927%22", 200, R"({"releases": [{"id": "r-1"}]})"},
        Line{"query=catno%3A%22SRCS-9431%22", 200, R"({"releases": [{"id": "r-2"}, {"id": "r-1"}]})"},
        Line{"/ws/2/release/r-1?", 200, R"({"id": "r-1", "title": "One", "barcode": "0724384260927", "media": []})"},
        Line{"/ws/2/release/r-2?", 200, R"({"id": "r-2", "title": "Two", "media": []})"},
    };

    const std::vector<std::shared_ptr<twa::Source>> sources{std::make_shared<twa::MusicBrainzSource>()};
    twa::Inquiry inquiry{tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, sources};
    twa::AlbumAsked asked;

    asked.barcode = "0 724384 260927";
    asked.catalog = "SRCS-9431";

    std::vector<std::string> ids;

    for (const twa::AlbumRelease& one : tal::wait(desk.loop, inquiry.releases(asked))) ids.push_back(one.id);

    SAME(ids, (std::vector<std::string>{"r-1", "r-2"}));

    const std::size_t before = desk.web->asked.size();

    (void)tal::wait(desk.loop, inquiry.releases(asked));
    SAME(desk.web->asked.size(), before);
}

// W10e. How the tracks of an album keep their order, disc by disc: a number missing below the
// highest; one track in two formats, the lossless one better, of two lossy ones the one of the
// higher bitrate; a number held by two other tracks. Recognized, the album keeps it under the
// root, and seen.json keeps it.
TRIAL("Music: the order of the tracks of an album: gaps, numbers twice, two formats") {
    const auto track = [](const std::string& where, std::optional<int> disc, int number, const std::string& title, std::optional<std::uint32_t> bitrate = std::nullopt) {
        Track made;

        made.where = Path{where};
        made.disc = disc;
        made.number = number;
        made.title = title;
        made.bitrate = bitrate;

        return made;
    };
    const std::vector<Track> tracks{track("/M/a/01 - Hej.mp3", 1, 1, "Hej"),          track("/M/a/02 - Wódka.mp3", 1, 2, "Wódka"),         track("/M/a/02 - Wódka.flac", 1, 2, "wódka"),
                                    track("/M/a/04 - Arahja.mp3", 1, 4, "Arahja"),    track("/M/a/2-01 - Celina.ogg", 2, 1, "Celina", 160), track("/M/a/2-01 - Celina.mp3", 2, 1, "Celina", 320),
                                    track("/M/a/2-02 - Inna.mp3", 2, 2, "Inna"),      track("/M/a/2-02 - Obca.mp3", 2, 2, "Obca")};
    const twa::TrackOrder order = twa::track_order(tracks);

    SAME(order.missing, (std::vector<std::pair<int, int>>{{1, 3}}));
    SAME(order.repeated, (std::vector<std::pair<int, int>>{{2, 2}}));
    SAME(order.twins, (std::vector<std::pair<std::size_t, std::size_t>>{{2, 1}, {5, 4}}));
    SAME(order.lossless, (std::vector<bool>{true, false}));
    OUGHT(twa::lossless_sound("FLAC") && twa::lossless_sound("wv") && !twa::lossless_sound("m4a") && !twa::lossless_sound("mp3"));
    SAME(twa::track_order({track("/M/a/1.mp3", std::nullopt, 1, ""), track("/M/a/1b.mp3", std::nullopt, 1, "")}).repeated, (std::vector<std::pair<int, int>>{{1, 1}}));

    std::vector<Track> named = tracks;

    for (Track& one : named) {
        one.album = "Spokojnie";
        one.album_artist = "Kult";
        one.year = 1988;
    }

    const Recognized album = twa::album_named(Path{"/M"}, Path{"/M/a"}, named, {}, 2026);

    SAME(album.order.missing, order.missing);
    SAME(album.order.discs, 2);
    SAME(album.order.twins.front(), (twa::TrackTwin{"wódka", "a/02 - Wódka.flac", "a/02 - Wódka.mp3", true}));
    SAME(twa::recognized_read(twa::recognized_saved(album)).value_or(Recognized{}).order, album.order);
}
