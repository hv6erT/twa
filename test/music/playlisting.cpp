#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/text.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "incoming.hpp"
#include "library.hpp"
#include "music.hpp"
#include "operations.hpp"
#include "options.hpp"
#include "playlists.hpp"
#include "shelving.hpp"
#include "stepping.hpp"
#include "vetting.hpp"

// The playlists of albums: which tracks they list, also once the files got other names, what the
// album misses by them; and the playlist that goes into a library with its album, written anew
// where the tracks get other places, taken back with the rest.

namespace {

using namespace std::chrono_literals;
using tal::Path;
using twa::AlbumListing;
using twa::Listed;
using twa::ListedTrack;
using twa::Operation;
using twa::Track;
using twa::trial::Desk;
using twa::trial::mp3;

// A track of the album Spokojnie by Kult, `seconds` long.
std::string track(const std::string& title, const std::string& number, int seconds, const std::string& disc = {}) {
    std::vector<std::pair<std::string, std::string>> frames{{"TPE2", "Kult"}, {"TALB", "Spokojnie"}, {"TIT2", title}, {"TRCK", number}, {"TDRC", "1988"}};

    if (!disc.empty()) frames.emplace_back("TPOS", disc);

    return mp3(frames, std::chrono::seconds{seconds});
}

// How the playlist of the album in `folder` of the disk of `desk` lists it.
AlbumListing listing_of(Desk& desk, const std::string& folder) { return tal::wait(desk.loop, twa::album_read(tal::Port<tal::fs::Files>{desk.memory}, Path{folder}, 2026)).listing; }

// The codes and titles of the tracks of `one` that are missing: "1-04 Arahja".
std::vector<std::string> missing_of(const AlbumListing& one) {
    std::vector<std::string> made;

    for (const ListedTrack& track_of : one.tracks)
        if (!track_of.local) made.push_back(std::to_string(track_of.disc) + "-" + std::to_string(track_of.number) + " " + track_of.title);

    return made;
}

// The bytes of `bytes` with its entries at `paths`.
std::optional<std::string> repointed(std::string_view bytes, bool eight, std::vector<std::optional<std::string>> paths) { return twa::playlist_repointed(twa::playlist_read(bytes, eight), paths); }

// What the file at `where` of the disk of `desk` holds; nothing for one not there.
std::string text_at(Desk& desk, const std::string& where) {
    const std::optional<tal::Bytes> got = tal::wait(desk.loop, desk.memory->read(Path{where}));

    return got ? tal::text::of(*got) : std::string{};
}

// A library of music at /Muzyka and an album to come in from /Pobrane/rip: two tracks of three its
// playlist lists, named by nothing but their numbers, beside a playlist of a stream.
struct Coming {
    Coming() {
        desk.make_folder("/Muzyka");
        tal::wait(desk.loop, twa::found_library(files, Path{"/Muzyka"}, music));
        desk.make_folder("/Pobrane/rip");
        desk.write_file("/Pobrane/rip/a.mp3", track("Hej, czy nie wiecie", "1", 200));
        desk.write_file("/Pobrane/rip/b.mp3", track("Wódka", "2", 180));
        desk.write_file("/Pobrane/rip/lista.m3u", written);
        desk.write_file("/Pobrane/rip/radio.m3u8", "#EXTM3U\n#EXT-X-VERSION:3\n#EXTINF:10,\nkawalek1.ts\n");
    }

    // The steps that carry /Pobrane/rip into the library, copied or moved (`kind`), the sieve
    // ruling as `rules` say.
    Operation::Shelving shelving(Operation::Kind kind, const twa::Vetting& rules = twa::Options{}.vetting()) {
        twa::Recognition known{files, Path{"/Muzyka"}, music};

        known.start(Path{"/Pobrane"}, tal::wait(desk.loop, desk.memory->list(Path{"/Pobrane"})));
        QUIETED(desk.loop);

        const twa::Recognized* album = known.of("rip");

        OUGHT(album != nullptr);

        twa::Arrival coming;

        coming.entry = tal::wait(desk.loop, desk.memory->look(Path{"/Pobrane/rip"})).value();

        if (album != nullptr) coming.known = *album;

        return tal::wait(desk.loop, twa::shelving_of(files, Path{"/Muzyka"}, music, kind, {coming}, rules, std::make_shared<twa::SieveMemory>(), 2026));
    }

    // Whether something stands at `where`.
    bool there(const std::string& where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value(); }

    const std::string written = "#EXTM3U\r\n#EXTINF:200,Kult - Hej, czy nie wiecie\r\na.mp3\r\n#EXTINF:180,Kult - W\xF3" "dka\r\nb.mp3\r\n#EXTINF:240,Kult - Arahja\r\nc.mp3\r\n";
    const std::string rewritten = "#EXTM3U\r\n#EXTINF:200,Kult - Hej, czy nie wiecie\r\n01 - Hej, czy nie wiecie.mp3\r\n#EXTINF:180,Kult - W\xF3" "dka\r\n02 - W\xF3" "dka.mp3\r\n#EXTINF:240,Kult - Arahja\r\nc.mp3\r\n";
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    const twa::Library music{twa::Holding::music};
};

}

// Paths from the root of a disk are read from the folder they share, the folders of discs kept;
// a single one by the name of its file; those of two disks passed.
TRIAL("Playlists: paths from the root of a disk") {
    const auto paths_of = [](std::string_view bytes) {
        std::vector<std::string> made;

        for (const Listed& one : twa::listed_in_playlist(twa::playlist_read(bytes, false))) made.push_back(one.path);

        return made;
    };

    SAME(paths_of("C:\\Muzyka\\Album\\CD1\\01.mp3\nc:\\muzyka\\Album\\CD2\\01.mp3\n"), (std::vector<std::string>{"CD1/01.mp3", "CD2/01.mp3"}));
    SAME(paths_of("\\\\nas\\m\\Album\\01.mp3\n\\\\nas\\m\\Album\\02.mp3\n"), (std::vector<std::string>{"01.mp3", "02.mp3"}));
    SAME(paths_of("/m/Album/01.mp3\n"), std::vector<std::string>{"01.mp3"});
    SAME(paths_of("C:\\a\\01.mp3\nD:\\a\\02.mp3\n03.mp3\n"), std::vector<std::string>{"03.mp3"});
    SAME(twa::path_between(Path{"/a/b"}, Path{"/a/b/c/d.mp3"}), std::string{"c/d.mp3"});
    SAME(twa::path_between(Path{"/a/b/x"}, Path{"/a/b/c/d.mp3"}), std::string{"../c/d.mp3"});
}

// Written anew, a playlist keeps its comments, its order, its ends of lines, its backslashes and
// its letters; letters Windows-1250 does not have, or any in a playlist of none, make it UTF-8 with
// its mark. Nothing is written when no path changes.
TRIAL("Playlists: written anew with everything else as it was") {
    SAME(repointed("# x\r\nCD1\\a.mp3\r\n\r\nb.mp3", false, {"Disc 1/01.mp3", std::nullopt}), std::optional<std::string>{"# x\r\nDisc 1\\01.mp3\r\n\r\nb.mp3"});
    SAME(repointed("a.mp3\n", false, {"a.mp3"}), std::optional<std::string>{});
    SAME(repointed("\xB3" "a.mp3\n", false, {"ż.mp3"}), std::optional<std::string>{"\xBF.mp3\n"});
    SAME(repointed("\xB3" "a.mp3\n", false, {"Ø.mp3"}), std::optional<std::string>{"\xEF\xBB\xBFØ.mp3\n"});
    SAME(repointed("ła.mp3\n", false, {"ż.mp3"}), std::optional<std::string>{"ż.mp3\n"});
    SAME(repointed("a.mp3\n", false, {"ż.mp3"}), std::optional<std::string>{"\xEF\xBB\xBFż.mp3\n"});
    SAME(repointed("\xEF\xBB\xBF" "a.mp3\n", true, {"ż.mp3"}), std::optional<std::string>{"\xEF\xBB\xBFż.mp3\n"});
}

// What an album misses by its playlist: the track at its end no number of the tags tells, by its
// number and title; a file shorter than the playlist says cut short. The same once the files got
// the names of the library, known by their titles and lengths. A playlist fewer than three in five
// of whose tracks are there is of something else.
TRIAL("Playlists: the tracks an album misses, also under other names") {
    Desk desk;
    const std::string list = "#EXTM3U\n#EXTINF:200,Kult - Hej\na.mp3\n#EXTINF:180,Kult - Wódka\nb.mp3\n#EXTINF:300,Kult - Axe\nc.mp3\n#EXTINF:240,Kult - Arahja\nd.mp3\n";

    for (const auto& [folder, names] : std::vector<std::pair<std::string, std::vector<std::string>>>{{"/nowe", {"a", "b", "c"}}, {"/stare", {"01 - Hej", "02 - Wódka", "03 - Axe"}}}) {
        desk.make_folder(folder);
        desk.write_file(folder + "/" + names[0] + ".mp3", track("Hej", "1", 200));
        desk.write_file(folder + "/" + names[1] + ".mp3", track("Wódka", "2", 180));
        desk.write_file(folder + "/" + names[2] + ".mp3", track("Axe", "3", 100));
        desk.write_file(folder + "/kult.m3u8", list);

        const AlbumListing made = listing_of(desk, folder);

        SAME(made.name, std::string{"kult.m3u8"});
        SAME(missing_of(made), std::vector<std::string>{"1-4 Arahja"});
        SAME(made.cut(), std::size_t{1});
        OUGHT(made.tracks.size() == 4 && made.tracks[2].cut);
    }

    desk.remove("/nowe/a.mp3");
    desk.remove("/nowe/b.mp3");

    SAME(listing_of(desk, "/nowe").tracks.size(), std::size_t{0});
}

// The tracks of a folder a playlist lists are a disc, one missing there of that disc; the playlist
// in the folder of a disc tells of that disc alone, the album's own first.
TRIAL("Playlists: discs and folders of an album") {
    Desk desk;

    desk.make_folder("/a/CD1");
    desk.make_folder("/a/CD2");
    desk.write_file("/a/CD1/01.mp3", track("Hej", "1", 200, "1/2"));
    desk.write_file("/a/CD1/02.mp3", track("Wódka", "2", 180, "1/2"));
    desk.write_file("/a/CD2/01.mp3", track("Axe", "1", 100, "2/2"));
    desk.write_file("/a/CD2/02.mp3", track("Krew", "2", 100, "2/2"));
    desk.write_file("/a/CD1/cd1.m3u", "01.mp3\n02.mp3\n03 - Arahja.mp3\n");
    desk.write_file("/a/CD2/cd2.m3u", "01.mp3\n02.mp3\n03 - Tan.mp3\n");

    SAME(missing_of(listing_of(desk, "/a")), (std::vector<std::string>{"1-3 Arahja", "2-3 Tan"}));

    desk.write_file("/a/calosc.m3u", "CD1/01.mp3\nCD1/02.mp3\nCD2/01.mp3\nCD2/02.mp3\nCD2/03 - Tan.mp3\n");

    SAME(missing_of(listing_of(desk, "/a")), std::vector<std::string>{"2-3 Tan"});
}

// Moved in, the album takes its playlist with it, written anew: each track where it lies now, the
// one missing as it was, the letters and the ends of lines too; the old one lies in the library's
// trash, the playlist of the stream too. Taken back, all is as it was. The library then still tells
// what the album misses, and the playlist of an album in its place needs nothing written.
TRIAL("Playlists: an album moved into a library with its playlist, and back") {
    Coming one;
    Desk& desk = one.desk;
    twa::Operations queue;
    const std::shared_ptr<Operation> moving = queue.shelve(Operation::Kind::move, one.files, one.shelving(Operation::Kind::move));

    QUIETED(desk.loop);

    const std::string album = "/Muzyka/Kult/Spokojnie (1988)";

    OUGHT(moving->stage() == twa::Stage::done);
    SAME(text_at(desk, album + "/lista.m3u"), one.rewritten);
    OUGHT(!one.there("/Pobrane/rip") && !one.there(album + "/radio.m3u8"));
    SAME(missing_of(listing_of(desk, album)), std::vector<std::string>{"1-3 Arahja"});

    const std::vector<tal::fs::Entry> thrown = tal::wait(desk.loop, desk.memory->list(twa::library_trash(Path{"/Muzyka"})));

    SAME(thrown.size(), std::size_t{2});

    const std::shared_ptr<Operation> undoing = queue.replay(Operation::Kind::undo, one.files, moving->traces(), "undo");
    QUIETED(desk.loop);

    SAME(text_at(desk, "/Pobrane/rip/lista.m3u"), one.written);
    OUGHT(one.there("/Pobrane/rip/a.mp3"));
    OUGHT(one.there("/Pobrane/rip/radio.m3u8"));
    OUGHT(undoing->stage() == twa::Stage::done);
    OUGHT(!one.there(album));
}

// Copied in, the source keeps its playlist as it was; the copy is written anew. Playlists on the
// list of junk stay out, as do those of a library of films.
TRIAL("Playlists: copied in, on the list of junk, among films") {
    Coming one;
    Desk& desk = one.desk;
    twa::Operations queue;
    twa::Vetting rules = twa::Options{}.vetting();

    (void)queue.shelve(Operation::Kind::copy, one.files, one.shelving(Operation::Kind::copy));
    QUIETED(desk.loop);

    SAME(text_at(desk, "/Muzyka/Kult/Spokojnie (1988)/lista.m3u"), one.rewritten);
    SAME(text_at(desk, "/Pobrane/rip/lista.m3u"), one.written);

    Coming other;

    rules.junk.emplace_back("m3u");

    const Operation::Shelving barred = other.shelving(Operation::Kind::copy, rules);

    SAME(barred.placings.size(), std::size_t{2});
    SAME(twa::vetted("lista.m3u", {}, twa::Options{}.vetting()), (twa::Vetted{twa::Lot::junk, twa::Ground::playlist}));
    SAME(twa::vetted("lista.m3u", {}, rules), (twa::Vetted{twa::Lot::junk, twa::Ground::listed}));
}

// Cut short once the playlist written anew waits in the library's trash, the coming in is finished
// by its log: the playlist comes to its place.
TRIAL("Playlists: a coming in cut short finished with its playlist") {
    Coming one;
    Desk& desk = one.desk;
    const tal::Port<tal::fs::Files> slow{desk.slow};
    auto queue = std::make_shared<twa::Operations>();
    const Operation::Shelving coming = one.shelving(Operation::Kind::move);

    desk.slow->freeze();
    (void)queue->shelve(Operation::Kind::move, slow, coming);

    for (int turns = 0; turns < 60 && !one.there("/Muzyka/Kult/Spokojnie (1988)/01 - Hej, czy nie wiecie.mp3"); ++turns) {
        desk.slow->thaw();
        desk.slow->freeze();
        QUIETED(desk.loop);
    }

    queue = std::make_shared<twa::Operations>();
    desk.slow->thaw();
    QUIETED(desk.loop);

    const std::optional<twa::TidyLog> log = tal::wait(desk.loop, twa::pending_tidy(slow, Path{"/Muzyka"}));

    OUGHT(log.has_value() && !one.there("/Muzyka/Kult/Spokojnie (1988)/lista.m3u"));

    if (!log) return;

    (void)queue->finish(Operation::Kind::finish, slow, Path{"/Muzyka"}, std::make_shared<twa::TidyLog>(*log));
    QUIETED(desk.loop);

    SAME(text_at(desk, "/Muzyka/Kult/Spokojnie (1988)/lista.m3u"), one.rewritten);
    OUGHT(!one.there("/Pobrane/rip"));
}

// The playlists in the folders of discs go with their tracks. In place, a track thrown away for its
// better format gives its line of the playlist to that one, the old playlist into the trash.
TRIAL("Playlists: in the folders of discs, and a track thrown away for a better format") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    const twa::Library music{twa::Holding::music};

    desk.make_folder("/Muzyka");
    tal::wait(desk.loop, twa::found_library(files, Path{"/Muzyka"}, music));
    desk.make_folder("/Pobrane/a/CD1");
    desk.make_folder("/Pobrane/a/CD2");
    desk.write_file("/Pobrane/a/CD1/x.mp3", track("Hej", "1", 200, "1/2"));
    desk.write_file("/Pobrane/a/CD2/y.mp3", track("Axe", "1", 100, "2/2"));
    desk.write_file("/Pobrane/a/CD2/cd2.m3u", "y.mp3\n");

    const auto arrival_of = [&](const std::string& where, bool reviewed) {
        twa::Arrival made;
        twa::AlbumRead read = tal::wait(desk.loop, twa::album_read(files, Path{where}, 2026));

        made.entry = tal::wait(desk.loop, desk.memory->look(Path{where})).value();
        made.known = tal::wait(desk.loop, twa::album_recognized(files, reviewed ? Path{"/Muzyka"} : Path{"/Pobrane"}, Path{where}, std::move(read.tracks), 2026));
        made.reviewed = reviewed;

        return made;
    };
    const auto carry = [&](twa::Arrival one) {
        twa::Operations queue;
        const Operation::Shelving made = tal::wait(desk.loop, twa::shelving_of(files, Path{"/Muzyka"}, music, Operation::Kind::move, {std::move(one)}, twa::Options{}.vetting(), std::make_shared<twa::SieveMemory>(), 2026));

        (void)queue.shelve(Operation::Kind::move, files, made);
        QUIETED(desk.loop);
    };

    carry(arrival_of("/Pobrane/a", false));

    const std::string album = "/Muzyka/Kult/Spokojnie (1988)";

    SAME(text_at(desk, album + "/Disc 2/cd2.m3u"), std::string{"01 - Axe.mp3\n"});
    OUGHT(!tal::wait(desk.loop, desk.memory->look(Path{"/Pobrane/a"})).has_value());

    const std::string pair = "/Muzyka/Kult/Tata (1990)";
    const std::vector<std::pair<std::string, std::string>> frames{{"TPE2", "Kult"}, {"TALB", "Tata"}, {"TIT2", "Arahja"}, {"TRCK", "1"}, {"TDRC", "1990"}};

    desk.make_folder(pair);
    desk.write_file(pair + "/01 - Arahja.flac", mp3(frames, 200s));
    desk.write_file(pair + "/01 - Arahja.mp3", mp3(frames, 200s));
    desk.write_file(pair + "/tata.m3u", "01 - Arahja.mp3\n");

    twa::Arrival doubled = arrival_of(pair, true);

    SAME(doubled.known.order.twins.size(), std::size_t{1});

    doubled.aside.push_back(Path{pair + "/01 - Arahja.mp3"});
    std::erase_if(doubled.known.inside, [](const auto& one) { return one.first.ends_with(".mp3"); });
    carry(std::move(doubled));

    SAME(text_at(desk, pair + "/tata.m3u"), std::string{"01 - Arahja.flac\n"});
    OUGHT(!tal::wait(desk.loop, desk.memory->look(Path{pair + "/01 - Arahja.mp3"})).has_value());
}
