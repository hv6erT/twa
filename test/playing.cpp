#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"
#include "talcite/meta.hpp"
#include "twa/codecs.hpp"
#include "twa/shelf.hpp"

#include "tags.hpp"
#include "tagger.hpp"
#include "xml.hpp"

#include "tal/testing.hpp"

// Music from tags: an album from the vote of its tracks, a track from its own tags, discs in
// directories and in tags, certainty from the vote. The tags come from a fake provider behind the
// seam (`tagger.hpp`), so the scan takes the real path through the disk and the seam, without audio
// files. One trial at the end goes through the real talcite-tags parser, on an MP3 made by a
// third-party tool.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

struct Tree {
    stdfs::path root;

    // A fresh, empty directory under the system's temporary directory.
    Tree() {
        static std::atomic<int> counted{0};

        root = stdfs::temp_directory_path() / ("twa-muzyka-" + std::to_string(counted.fetch_add(1)));

        std::error_code why;

        stdfs::remove_all(root, why);
        stdfs::create_directories(root, why);
    }

    // Removes the directory with everything in it.
    ~Tree() {
        std::error_code why;

        stdfs::remove_all(root, why);
    }

    Tree(const Tree&) = delete;
    Tree& operator=(const Tree&) = delete;

    // Creates a file at a UTF-8 path relative to the root, with its directories, and returns its path.
    stdfs::path file(const std::string& relative, const std::string& content) const {
        const stdfs::path where = root / talcite::fs::from_string(relative);

        std::error_code why;

        stdfs::create_directories(where.parent_path(), why);

        std::ofstream{where, std::ios::binary} << content;

        return where;
    }

    // A music library in the Plex layout rooted at the tree.
    [[nodiscard]] Library shelf() const { return Library{root, Layout::plex, Realm::music}; }

    // A path in the tree from UTF-8 text, not from a literal passed to std::filesystem::path, which on
    // Windows reads the system code page and loses non-ASCII letters.
    [[nodiscard]] stdfs::path at(const std::string& relative) const { return root / talcite::fs::from_string(relative); }
};

// A path as UTF-8 text.
[[nodiscard]] std::string text(const stdfs::path& one) { return talcite::fs::to_string(one); }

// The item whose file name is `name`, or null.
[[nodiscard]] const Item* item(const std::vector<Item>& all, const std::string& name) {
    for (const Item& one : all)
        if (text(one.path.filename()) == name) return &one;

    return nullptr;
}

}

TRIAL("Music: album and tracks from tags, although the directory and files have arbitrary names") {
    const Tree tree;

    tree.file("Nowy folder/track01.mp3", id3("The Wall", "Pink Floyd", "1/26", "In the Flesh?", "id3v2|TDRC|2011\nid3v2|TDOR|1979\n"));
    tree.file("Nowy folder/track02.mp3", id3("The Wall", "Pink Floyd", "2/26", "The Thin Ice", "id3v2|TDRC|2011\nid3v2|TDOR|1979\n"));

    const std::vector<Item> albums = scanned(tree.root, tree.shelf(), faked());
    const Item* album = item(albums, "Nowy folder");

    OUGHT(album != nullptr);

    if (album != nullptr) {
        SAME(static_cast<int>(album->card.identity.kind), static_cast<int>(Kind::album));
        SAME(album->card.identity.title, std::string{"The Wall"});
        SAME(album->card.identity.by, std::string{"Pink Floyd"});

        // The year of the first release, not of the remaster.
        OUGHT(album->card.identity.years.from == 1979);
    }

    const std::vector<Item> tracks = scanned(tree.at("Nowy folder"), tree.shelf(), faked());

    SAME(tracks.size(), std::size_t{2});

    if (tracks.size() == 2) {
        SAME(tracks[1].card.identity.title, std::string{"The Thin Ice"});
        OUGHT(tracks[1].card.identity.number == 2);
        OUGHT(!tracks[1].card.identity.disc);
        SAME(tracks[1].card.identity.parent->title, std::string{"The Wall"});
        SAME(named(tracks[1].card.identity, tree.shelf(), ".mp3"), std::string{"02 - The Thin Ice.mp3"});
    }

    const std::optional<Recognition> known = recognition(tree.at("Nowy folder"), tree.shelf(), faked());

    OUGHT(known.has_value());

    if (known) {
        OUGHT(known->evidence == std::vector<Evidence>{Evidence::tags});
        SAME(static_cast<int>(known->certainty), static_cast<int>(Certainty::fair));
    }
}

// The same MusicBrainz album id in every track is a database id the person's tagger wrote: the
// recognition carries it and says it knows the album by its ids, as an NFO with ids would. Mere
// agreement and different ids carry none.
TRIAL("Music: the same MusicBrainz id in all tracks gives high certainty, disagreement gives low") {
    const Tree tree;
    const std::string id = "id3v2|TXXX:MusicBrainz Album Id|album-id\n";

    tree.file("Zgodny/1.mp3", id3("A", "B", "1", "Jeden", id));
    tree.file("Zgodny/2.mp3", id3("A", "B", "2", "Dwa", id));
    tree.file("Niezgodny/1.mp3", id3("Większość", "B", "1", "Jeden"));
    tree.file("Niezgodny/2.mp3", id3("Większość", "B", "2", "Dwa"));
    tree.file("Niezgodny/3.mp3", id3("Mniejszość", "B", "3", "Trzy"));

    const std::optional<Recognition> agreed = recognition(tree.at("Zgodny"), tree.shelf(), faked());

    OUGHT(agreed && agreed->certainty == Certainty::high);
    OUGHT(agreed && agreed->evidence == (std::vector<Evidence>{Evidence::tags, Evidence::ids}));
    OUGHT(agreed && agreed->ids == (std::map<std::string, std::string>{{"musicbrainzalbum", "album-id"}}));

    const std::optional<Recognition> torn = recognition(tree.at("Niezgodny"), tree.shelf(), faked());

    OUGHT(torn && torn->identity.title == "Większość");
    OUGHT(torn && torn->certainty == Certainty::low);
    OUGHT(torn && torn->ids.empty());

    // Matching names with different ids are two releases under one title: fair certainty.
    tree.file("Dwa wydania/1.mp3", id3("A", "B", "1", "Jeden", id));
    tree.file("Dwa wydania/2.mp3", id3("A", "B", "2", "Dwa", "id3v2|TXXX:MusicBrainz Album Id|inne-id\n"));

    const std::optional<Recognition> mixed = recognition(tree.at("Dwa wydania"), tree.shelf(), faked());

    OUGHT(mixed && mixed->certainty == Certainty::fair);
    OUGHT(mixed && mixed->evidence == std::vector<Evidence>{Evidence::tags});
}

// A file without any tag does not vote and does not pretend it said something: the agreement of
// the rest stays an agreement, and the track itself goes by its name.
TRIAL("Music: a track without tags does not spoil the vote and is recognized by its name") {
    const Tree tree;

    tree.file("Album/1.mp3", id3("Album", "X", "1", "Jeden"));
    tree.file("Album/2.mp3", id3("Album", "X", "2", "Dwa"));
    tree.file("Album/03 - Bez.mp3", "x");

    const std::optional<Recognition> album = recognition(tree.at("Album"), tree.shelf(), faked());

    OUGHT(album && album->certainty == Certainty::fair);

    const std::optional<Recognition> bare = recognition(tree.at("Album/03 - Bez.mp3"), tree.shelf(), faked());

    OUGHT(bare && bare->identity.number == 3 && bare->identity.title == "Bez");
    OUGHT(bare && bare->evidence != std::vector<Evidence>{Evidence::tags});
}

TRIAL("Music: discs in directories CD1 and CD2 come from the disc name, also without tags") {
    const Tree tree;

    tree.file("Pink Floyd/The Wall/CD1/01 - In the Flesh.mp3", id3("The Wall", "Pink Floyd", "1", "In the Flesh?"));
    tree.file("Pink Floyd/The Wall/CD2/01 - Hey You.mp3", id3("The Wall", "Pink Floyd", "1", "Hey You"));

    const std::vector<Item> albums = scanned(tree.at("Pink Floyd"), tree.shelf(), faked());

    SAME(albums.size(), std::size_t{1});

    // A disc is not an item: the album has no loose tracks, and disc directories are not items.
    OUGHT(scanned(tree.at("Pink Floyd/The Wall"), tree.shelf(), faked()).empty());

    for (const twa::codecs::Readers& readers : {faked(), twa::codecs::Readers{}}) {
        const std::vector<Item> second = scanned(tree.at("Pink Floyd/The Wall/CD2"), tree.shelf(), readers);

        SAME(second.size(), std::size_t{1});

        if (second.size() == 1) {
            const Identity& one = second.front().card.identity;

            OUGHT(one.disc == 2);
            OUGHT(one.number == 1);
            SAME(one.parent->title, std::string{"The Wall"});
            SAME(named(one, tree.shelf(), ".mp3"), std::string{"201 - Hey You.mp3"});
        }
    }
}

TRIAL("Music: several discs in one directory from tags; a single disc gets no disc numbers") {
    const Tree tree;

    tree.file("Dwie/a.mp3", id3("Dwie", "X", "1", "A", "id3v2|TPOS|1/2\n"));
    tree.file("Dwie/b.mp3", id3("Dwie", "X", "1", "B", "id3v2|TPOS|2/2\n"));
    tree.file("Jedna/a.mp3", id3("Jedna", "X", "1", "A", "id3v2|TPOS|1/1\n"));

    const std::vector<Item> two = scanned(tree.at("Dwie"), tree.shelf(), faked());

    SAME(two.size(), std::size_t{2});

    if (two.size() == 2) {
        OUGHT(two[0].card.identity.disc == 1);
        OUGHT(two[1].card.identity.disc == 2);
    }

    const std::vector<Item> one = scanned(tree.at("Jedna"), tree.shelf(), faked());

    OUGHT(one.size() == 1 && !one.front().card.identity.disc);
}

TRIAL("Music: a compilation without an album artist is Various Artists, otherwise the first artist") {
    const Tree tree;

    tree.file("Składanka/1.mp3", "id3v2|TALB|Hity\nid3v2|TPE1|Ktoś\nid3v2|TRCK|1\nid3v2|TCMP|1\n");
    tree.file("Składanka/2.mp3", "id3v2|TALB|Hity\nid3v2|TPE1|Ktoś inny\nid3v2|TRCK|2\nid3v2|TCMP|1\n");
    tree.file("Solo/1.mp3", "id3v2|TALB|Sam\nid3v2|TPE1|Ona\nid3v2|TRCK|1\n");

    const std::vector<Item> albums = scanned(tree.root, tree.shelf(), faked());
    const Item* various = item(albums, "Składanka");
    const Item* solo = item(albums, "Solo");

    OUGHT(various != nullptr && various->card.identity.by == "Various Artists");
    OUGHT(solo != nullptr && solo->card.identity.by == "Ona");

    // The compilation flag also goes into the album's description, like genres and ids.
    OUGHT(various != nullptr && various->card.description.get<bool>(Trait::compilation) != nullptr);
}

TRIAL("Music: album and track description from tags, with genres and MusicBrainz ids") {
    const Tree tree;

    tree.file("Album/1.mp3", id3("Album", "W", "1", "Jeden",
                                 "id3v2|TCON|Jazz\nid3v2|TXXX:MusicBrainz Album Id|album-id\nid3v2|UFID:http://musicbrainz.org|recording-id\n"));

    const std::vector<Item> albums = scanned(tree.root, tree.shelf(), faked());

    OUGHT(albums.size() == 1);

    if (albums.size() == 1) {
        const auto* genres = albums.front().card.description.get<std::vector<std::string>>(Trait::genre);
        const auto* ids = albums.front().card.description.get<std::map<std::string, std::string>>(Trait::ids);

        OUGHT(genres != nullptr && *genres == std::vector<std::string>{"Jazz"});
        OUGHT(ids != nullptr && *ids == std::map<std::string, std::string>{{"musicbrainzalbum", "album-id"}});
    }

    const std::vector<Item> tracks = scanned(tree.at("Album"), tree.shelf(), faked());

    OUGHT(tracks.size() == 1);

    if (tracks.size() == 1) {
        const auto* ids = tracks.front().card.description.get<std::map<std::string, std::string>>(Trait::ids);

        OUGHT(ids != nullptr && *ids == std::map<std::string, std::string>{{"musicbrainzrecording", "recording-id"}});
    }
}

TRIAL("Music: without a tag seam the album and the track go by their names") {
    const Tree tree;

    tree.file("Band/Album (1999)/05 - Song.mp3", id3("Inny", "Ktoś", "9", "Inny tytuł"));

    const std::vector<Item> albums = scanned(tree.at("Band"), tree.shelf(), {});

    OUGHT(albums.size() == 1 && albums.front().card.identity.title == "Album" && albums.front().card.identity.by == "Band");

    const std::vector<Item> tracks = scanned(tree.at("Band/Album (1999)"), tree.shelf(), {});

    OUGHT(tracks.size() == 1 && tracks.front().card.identity.number == 5 && tracks.front().card.identity.title == "Song");

    const std::optional<Recognition> known = recognition(tree.at("Band/Album (1999)"), tree.shelf(), {});

    OUGHT(known && known->evidence == std::vector<Evidence>{Evidence::name});
}

TRIAL("Music: an album with only discs in subdirectories is an album also at the shelf root") {
    const Tree tree;

    tree.file("Podwójny/CD1/01 - A.mp3", "x");
    tree.file("Podwójny/CD2/01 - B.mp3", "x");

    const std::vector<Item> albums = scanned(tree.root, tree.shelf(), {});

    OUGHT(albums.size() == 1 && albums.front().card.identity.kind == Kind::album);

    // Disc directories under an album at the root are not items either, nor albums named "CD1".
    OUGHT(scanned(tree.at("Podwójny"), tree.shelf(), {}).empty());

    const std::vector<Item> second = scanned(tree.at("Podwójny/CD2"), tree.shelf(), {});

    OUGHT(second.size() == 1 && second.front().card.identity.disc == 2);
}

// An album with disc directories is an album on several discs even if no tag says so, so a track
// lying loose next to the directories keeps the disc number from its tags.
TRIAL("Music: a loose track next to disc directories takes its disc number from tags") {
    const Tree tree;

    tree.file("Album/Intro.mp3", id3("Album", "X", "1", "Intro", "id3v2|TPOS|1\n"));
    tree.file("Album/CD1/01.mp3", id3("Album", "X", "1", "A"));
    tree.file("Album/CD2/01.mp3", id3("Album", "X", "1", "B"));

    const std::vector<Item> loose = scanned(tree.at("Album"), tree.shelf(), faked());

    OUGHT(loose.size() == 1 && loose.front().card.identity.disc == 1);
}

TRIAL("Music: a disc number without a disc count also says there are several discs") {
    const Tree tree;

    tree.file("Album/a.mp3", id3("Album", "X", "1", "A", "id3v2|TPOS|1\n"));
    tree.file("Album/b.mp3", id3("Album", "X", "1", "B", "id3v2|TPOS|2\n"));

    const std::vector<Item> tracks = scanned(tree.at("Album"), tree.shelf(), faked());

    OUGHT(tracks.size() == 2 && tracks[1].card.identity.disc == 2);
}

// Tags are read once per run: the album's vote and the recognition of tracks take from one read.
// The vote asks at most eight tracks, spread evenly over the album; here the first 7 tracks name
// one album and the remaining 13 another, so the first eight in a row would have outvoted the rest.
TRIAL("Music: tags once per run, and a vote of eight tracks spread over the album") {
    const Tree tree;

    tree.file("Krótki/1.mp3", id3("K", "X", "1", "A"));
    tree.file("Krótki/2.mp3", id3("K", "X", "2", "B"));
    tree.file("Krótki/3.mp3", id3("K", "X", "3", "C"));

    auto counted = std::make_shared<Faked>();
    const twa::codecs::Readers readers{{}, twa::codecs::Meta{counted}};

    SAME(scanned(tree.at("Krótki"), tree.shelf(), readers).size(), std::size_t{3});
    SAME(counted->asked.load(), 3);

    for (int at = 1; at <= 20; ++at) {
        const std::string number = (at < 10 ? "0" : "") + std::to_string(at);

        tree.file("Długi/" + number + ".mp3", id3(at <= 7 ? "Wstęp" : "Reszta", "X", std::to_string(at), "T"));
    }

    auto spread = std::make_shared<Faked>();
    const std::vector<Item> albums = scanned(tree.root, tree.shelf(), twa::codecs::Readers{{}, twa::codecs::Meta{spread}});
    const Item* longer = item(albums, "Długi");

    OUGHT(longer != nullptr && longer->card.identity.title == "Reszta");
    SAME(spread->asked.load(), 3 + 8);
}

TRIAL("Music: a track recognized from its own tags says so in the evidence") {
    const Tree tree;

    tree.file("Album/x.mp3", id3("Album", "X", "4", "Czwarty"));

    const std::optional<Recognition> known = recognition(tree.at("Album/x.mp3"), tree.shelf(), faked());

    OUGHT(known && known->identity.number == 4 && known->evidence == std::vector<Evidence>{Evidence::tags});
}

// An NFO is a description someone has already corrected; tags add only what it lacks.
TRIAL("Music: the description from album.nfo beats the tags, and the tags add what is missing") {
    const Tree tree;

    tree.file("Album/1.mp3", id3("Album", "W", "1", "Jeden", "id3v2|TCON|Jazz\nid3v2|TXXX:MusicBrainz Album Id|album-id\n"));
    tree.file("Album/album.nfo", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<album><title>Album</title><genre>Rock</genre></album>\n");

    const twa::codecs::Readers readers{twa::codecs::Xml{talcite::adapters::pugixml::codec()},
                                       twa::codecs::Meta{std::make_shared<Faked>()}};
    const std::vector<Item> albums = scanned(tree.root, tree.shelf(), readers);

    OUGHT(albums.size() == 1);

    if (albums.size() == 1) {
        const auto* genres = albums.front().card.description.get<std::vector<std::string>>(Trait::genre);
        const auto* ids = albums.front().card.description.get<std::map<std::string, std::string>>(Trait::ids);

        OUGHT(genres != nullptr && *genres == std::vector<std::string>{"Rock"});
        OUGHT(ids != nullptr && ids->at("musicbrainzalbum") == "album-id");
    }
}

namespace {

constexpr std::string_view mp3_v24 =
    "4944330400000000016754495432000000180000035a61c5bcc3b3c582c48720e697a5e69cac20f09f8eb50054504531"
    "000000100000035069657277737a79004472756769005452434b00000006000003352f313200545858580000001f0000"
    "034d75736963427261696e7a20416c62756d204964006635613362326331004150494300000058000003696d6167652f"
    "706e67000350727ac3b3640089504e470d0a1a0a0000000d4948445200000001000000010802000000907753de000000"
    "0c49444154789c6338c1c50500027a00dd6727427d0000000049454e44ae426082000000000000000000000000000000"
    "00ffe338c0000000000000000000496e666f0000000f00000003000001b000aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaad5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5d5"
    "d5ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff000000004c617666206c616d6500"
    "00000000000000000000002402a000000000000001b089c89c3500000000000000000000000000000000000000000000"
    "00000000000000000000000000000000000000000000000000ffe318c4000af006d5b9410002ff4770db60060f83e0fb"
    "d408020720f83e7f1383e0fa2081c441f07df820ebbfc31c06fd218e5dfce74fbba5cb2a6c7ffffb7ade75696b4abff9"
    "f6ffe318c40f0ff8deb00198300029ebca1da9483d0a6d858095481db636683b2c34891aaadff7f140e61c798e0a963d"
    "e58582a226ffd415110b0afffa9a2a35c63952b550ec63952bffe318c40a0d38a27009c900004287554392d540280134"
    "422965244d5a144891223d50341dcb035ffffffffff897acef12f59de25eb3bc4b4c414d45332e313030555555555555"
    "55";

// The bytes written as hex digits.
[[nodiscard]] std::string bytes_of(std::string_view hex) {
    std::string made;

    for (std::size_t at = 0; at + 1 < hex.size(); at += 2) made += static_cast<char>(std::stoi(std::string{hex.substr(at, 2)}, nullptr, 16));

    return made;
}

}

// A real parse of an MP3 made by ffmpeg and mutagen: title and track number from ID3v2.4. The file
// gives no album, so the album stays from the directory name.
TRIAL("Music: the real talcite-tags parser on an MP3 in an album") {
    const Tree tree;

    tree.file("Zespół/Płyta (2001)/plik.mp3", bytes_of(mp3_v24));

    const twa::codecs::Readers readers{{}, twa::codecs::Meta{talcite::adapters::tags::provider({})}};
    const std::vector<Item> tracks = scanned(tree.at("Zespół/Płyta (2001)"), tree.shelf(), readers);

    SAME(tracks.size(), std::size_t{1});

    if (tracks.size() == 1) {
        const Identity& one = tracks.front().card.identity;

        SAME(one.title, std::string{"Zażółć 日本 🎵"});
        OUGHT(one.number == 5);
        SAME(one.parent->title, std::string{"Płyta"});
        SAME(one.parent->by, std::string{"Zespół"});
    }
}
