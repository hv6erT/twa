#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/match.hpp"
#include "twa/plan.hpp"
#include "twa/shelf.hpp"

#include "image.hpp"
#include "pictures.hpp"
#include "tagger.hpp"
#include "xml.hpp"

#include "assent.hpp"
#include "proving.hpp"
#include "stage.hpp"

// The music plan: an album in the root and under an artist folder is an item, its tracks go under
// the names of the layout, discs under Plex move out into the album folder, clashes leave a file
// with its name, and doubts from the tags make the item one to confirm. After a candidate: a new
// place with the same track names, album.nfo and the folder cover. The tags come from a fake
// provider behind the seam, so the plan goes the real way through the disk.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// The path with forward slashes, so that expectations read the same on every system.
std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

// Creates a file with `content` at a relative path under `root`, with its folders, and returns its
// path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / talcite::fs::from_string(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// Whether something exists at the relative path under `root`.
bool there(const stdfs::path& root, const std::string& relative) {
    std::error_code why;

    return stdfs::exists(root / talcite::fs::from_string(relative), why);
}

// The XML seam over pugixml, as the program uses it.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// A music library at `root`, laid out for Plex unless told otherwise.
Library music(const stdfs::path& root, Layout layout = Layout::plex) { return Library{root, layout, Realm::music}; }

// The plan of the library, with tags read by the fake tagger.
Plan drawn(const Library& on) { return planned(on, faked(coded())).get(); }

// The item that comes from this relative path; throws when there is none.
// The name comes as a view: a string made from a literal would be a temporary, and the compiler would
// suspect the returned reference of pointing into it.
const Placement& at(const Plan& from, std::string_view relative) {
    for (const Placement& one : from.placements)
        if (slashed(one.from) == relative) return one;

    throw std::runtime_error{"There is no item " + std::string{relative} + "."};
}

// The index of the item that comes from this relative path; throws when there is none.
std::size_t index_of(const Plan& from, const std::string& relative) {
    for (std::size_t made = 0; made < from.placements.size(); ++made)
        if (slashed(from.placements[made].from) == relative) return made;

    throw std::runtime_error{"There is no item " + relative + "."};
}

// The item's steps as text, one line per step: "made X", "moved X > Y", "trashed X",
// "wrote X (fresh|filled)", "brought X > Y".
std::vector<std::string> steps_of(const Placement& one) {
    std::vector<std::string> made;

    for (const Step& step : one.steps) {
        if (const auto* each = std::get_if<Made>(&step)) made.push_back("made " + slashed(each->at));
        else if (const auto* each = std::get_if<Moved>(&step)) made.push_back("moved " + slashed(each->from) + " > " + slashed(each->to));
        else if (const auto* each = std::get_if<Trashed>(&step)) made.push_back("trashed " + slashed(each->from));
        else if (const auto* each = std::get_if<Wrote>(&step))
            made.push_back("wrote " + slashed(each->at) + (each->fresh ? " fresh" : " filled"));
        else if (const auto* each = std::get_if<Brought>(&step))
            made.push_back("brought " + slashed(each->origin.parent_path().filename() / each->origin.filename()) + " > " + slashed(each->at));
    }

    return made;
}

// The lines joined, each ending with a newline.
std::string lines(const std::vector<std::string>& all) {
    std::string made;

    for (const std::string& one : all) made += one + "\n";

    return made;
}

// The item's steps as one text.
std::string told(const Placement& one) { return lines(steps_of(one)); }

// The fake tags of a track: album, artist, track number and title, the year 1979 and any further
// lines.
std::string tagged(const std::string& album, const std::string& artist, const std::string& track, const std::string& title,
                   const std::string& more = {}) {
    return id3(album, artist, track, title, "id3v2|TDRC|1979\n" + more);
}

// A MusicBrainz candidate: a release group with its artist and the year of the first release.
Candidate group(std::string title, std::string by, int year) {
    Candidate made;

    made.source = "musicbrainz";
    made.id = "f2026101";
    made.card.identity.kind = Kind::album;
    made.card.identity.title = std::move(title);
    made.card.identity.by = std::move(by);
    made.card.identity.years.from = year;
    made.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"musicbrainzreleasegroup", "f2026101"}}});

    return made;
}

// The plan of the library with `one` chosen as the only candidate for the item at `relative`.
Plan chose(const Library& on, const std::string& relative, Candidate one) {
    Plan made = drawn(on);

    const std::size_t which = index_of(made, relative);

    made.placements[which].candidates = {Ranked{std::move(one), 1.0}};

    return chosen(std::move(made), which, 0).get();
}

}

// The folders in these trials differ from the layout's names by more than letter case: on Windows
// pink floyd and Pink Floyd are one folder, so the artist folder would not be created.
TRIAL("Music plan: an album under an artist folder goes under Artist/Album (year), its tracks under number and title") {
    const stdfs::path root = nooked("twa-l12d-album");

    put(root, "floyd/the wall/a.mp3", tagged("The Wall", "Pink Floyd", "1/26", "In the Flesh"));
    put(root, "floyd/the wall/a.lrc", "[00:00] tekst");
    put(root, "floyd/the wall/b.mp3", tagged("The Wall", "Pink Floyd", "2/26", "The Thin Ice"));
    put(root, "floyd/the wall/folder.jpg");

    const Plan plan = drawn(music(root));

    same(plan.placements.size(), std::size_t{1});

    const Placement& one = at(plan, "floyd/the wall");

    same(slashed(one.to), std::string{"Pink Floyd/The Wall (1979)"});
    same(told(one), lines({"made Pink Floyd", "moved floyd/the wall > Pink Floyd/The Wall (1979)",
                                              "moved Pink Floyd/The Wall (1979)/a.mp3 > Pink Floyd/The Wall (1979)/01 - In the Flesh.mp3",
                                              "moved Pink Floyd/The Wall (1979)/a.lrc > Pink Floyd/The Wall (1979)/01 - In the Flesh.lrc",
                                              "moved Pink Floyd/The Wall (1979)/b.mp3 > Pink Floyd/The Wall (1979)/02 - The Thin Ice.mp3"}));

    // Agreeing tags without a MusicBrainz id give medium certainty: to confirm, without doubts.
    same(static_cast<int>(one.standing), static_cast<int>(Standing::doubtful));
    ought(one.doubts.empty());
}

TRIAL("Music plan: an album in the root gets an artist folder, and an existing folder is not created a second time") {
    const stdfs::path root = nooked("twa-l12d-korzen");

    put(root, "Nowy folder/01.mp3", tagged("Animals", "Pink Floyd", "1/5", "Dogs"));
    put(root, "Pink Floyd/Meddle (1971)/01 - Echoes.mp3", "");

    const Plan plan = drawn(music(root));

    same(told(at(plan, "Nowy folder")), lines({"moved Nowy folder > Pink Floyd/Animals (1979)",
                                                                  "moved Pink Floyd/Animals (1979)/01.mp3 > Pink Floyd/Animals (1979)/01 - Dogs.mp3"}));

    // An album known from its name alone, in its place: no steps and no doubts from the tags, and it
    // waits for approval, since a name only proposes.
    const Placement& named = at(plan, "Pink Floyd/Meddle (1971)");

    ought(named.steps.empty());
    ought(named.doubts.empty());
    same(static_cast<int>(named.standing), static_cast<int>(Standing::doubtful));
}

TRIAL("Music plan: under Plex tracks from discs move out into the album with the disc number, an empty disc goes to the trash") {
    const stdfs::path root = nooked("twa-l12d-plyty");

    put(root, "Artist/Album (1979)/CD1/x.mp3", tagged("Album", "Artist", "1/2", "One", "id3v2|TPOS|1/2\n"));
    put(root, "Artist/Album (1979)/CD1/x.cue", "cue");
    put(root, "Artist/Album (1979)/CD2/y.mp3", tagged("Album", "Artist", "1/2", "Two", "id3v2|TPOS|2/2\n"));
    put(root, "Artist/Album (1979)/CD2/scan.jpg");
    put(root, "Artist/Album (1979)/Scans/front.jpg");
    put(root, "Artist/Album (1979)/Bonus/z.mp3", tagged("Bonus", "Artist", "1/1", "Z"));

    same(told(at(drawn(music(root)), "Artist/Album (1979)")),
         lines({"moved Artist/Album (1979)/CD1/x.mp3 > Artist/Album (1979)/101 - One.mp3",
                                   "moved Artist/Album (1979)/CD1/x.cue > Artist/Album (1979)/101 - One.cue",
                                   "moved Artist/Album (1979)/CD2/y.mp3 > Artist/Album (1979)/201 - Two.mp3",
                                   "trashed Artist/Album (1979)/CD1"}));

    // Jellyfin reads discs from subfolders, so they stay, and the tracks are renamed inside.
    same(told(at(drawn(music(root, Layout::jellyfin)), "Artist/Album (1979)")),
         lines({"moved Artist/Album (1979)/CD1/x.mp3 > Artist/Album (1979)/CD1/101 - One.mp3",
                                   "moved Artist/Album (1979)/CD1/x.cue > Artist/Album (1979)/CD1/101 - One.cue",
                                   "moved Artist/Album (1979)/CD2/y.mp3 > Artist/Album (1979)/CD2/201 - Two.mp3"}));
}

TRIAL("Music plan: an album in the root with only discs or with a hidden folder is an album, not an artist") {
    const stdfs::path root = nooked("twa-l12d-plyty-korzen");

    put(root, "Album (1979)/CD1/x.mp3", tagged("Album", "Artist", "1/1", "One", "id3v2|TPOS|1/2\n"));
    put(root, "Album (1979)/CD2/y.mp3", tagged("Album", "Artist", "1/1", "Two", "id3v2|TPOS|2/2\n"));
    put(root, "Other/01.mp3", tagged("Other", "Artist", "1/1", "One"));
    put(root, "Other/.AppleDouble/01.mp3", "");

    const Plan plan = drawn(music(root));

    same(plan.placements.size(), std::size_t{2});
    same(slashed(at(plan, "Album (1979)").to), std::string{"Artist/Album (1979)"});
    same(slashed(at(plan, "Other").to), std::string{"Artist/Other (1979)"});
}

TRIAL("Music plan: audio with the same stem is a separate track, not a companion") {
    const stdfs::path root = nooked("twa-l12d-formaty");

    put(root, "Artist/Album (1979)/a.flac", tagged("Album", "Artist", "2/2", "B"));
    put(root, "Artist/Album (1979)/a.mp3", tagged("Album", "Artist", "1/2", "A"));

    same(told(at(drawn(music(root)), "Artist/Album (1979)")),
         lines({"moved Artist/Album (1979)/a.flac > Artist/Album (1979)/02 - B.flac",
                "moved Artist/Album (1979)/a.mp3 > Artist/Album (1979)/01 - A.mp3"}));
}

TRIAL("Music plan: a target freed by another track waits for it, and a clash leaves the track with its companions") {
    const stdfs::path root = nooked("twa-l12d-zderzenia");

    put(root, "Artist/Album (1979)/02 - B.mp3", tagged("Album", "Artist", "3/9", "B"));
    put(root, "Artist/Album (1979)/a.mp3", tagged("Album", "Artist", "2/9", "B"));
    put(root, "Artist/Album (1979)/c.mp3", tagged("Album", "Artist", "4/9", "C"));
    put(root, "Artist/Album (1979)/c.lrc", "tekst");
    put(root, "Artist/Album (1979)/d.mp3", tagged("Album", "Artist", "4/9", "C"));
    put(root, "Artist/Album (1979)/05 - E.lrc", "cudzy tekst");
    put(root, "Artist/Album (1979)/e.mp3", tagged("Album", "Artist", "5/9", "E"));
    put(root, "Artist/Album (1979)/e.lrc", "tekst");

    // a waits until 02 - B frees its place; d aims where c already goes; e travels with lyrics whose
    // name is taken by another file, so it stays whole, together with the track.
    same(told(at(drawn(music(root)), "Artist/Album (1979)")),
         lines({"moved Artist/Album (1979)/02 - B.mp3 > Artist/Album (1979)/03 - B.mp3",
                                   "moved Artist/Album (1979)/a.mp3 > Artist/Album (1979)/02 - B.mp3",
                                   "moved Artist/Album (1979)/c.mp3 > Artist/Album (1979)/04 - C.mp3",
                                   "moved Artist/Album (1979)/c.lrc > Artist/Album (1979)/04 - C.lrc"}));
}

TRIAL("Music plan: in a disc that stays, a target taken by a file of the disc leaves the track") {
    const stdfs::path root = nooked("twa-l12d-plyta-zajeta");

    put(root, "Artist/Album (1979)/CD1/x.mp3", tagged("Album", "Artist", "1/1", "One", "id3v2|TPOS|1/2\n"));
    put(root, "Artist/Album (1979)/CD1/x.lrc", "tekst");
    put(root, "Artist/Album (1979)/CD1/101 - One.lrc", "cudzy tekst");
    put(root, "Artist/Album (1979)/CD2/y.mp3", tagged("Album", "Artist", "1/1", "Two", "id3v2|TPOS|2/2\n"));

    same(told(at(drawn(music(root, Layout::jellyfin)), "Artist/Album (1979)")),
         lines({"moved Artist/Album (1979)/CD2/y.mp3 > Artist/Album (1979)/CD2/201 - Two.mp3"}));
}

TRIAL("Music plan: an artist folder in a different letter case keeps its own spelling") {
    const stdfs::path root = nooked("twa-l12d-pisownia");

    put(root, "pink floyd/the wall/a.mp3", tagged("The Wall", "Pink Floyd", "1/1", "A"));
    put(root, "Nowy folder/a.mp3", tagged("Animals", "Pink Floyd", "1/1", "Dogs"));

    const Plan plan = drawn(music(root));

    same(told(at(plan, "pink floyd/the wall")),
         lines({"moved pink floyd/the wall > pink floyd/The Wall (1979)",
                "moved pink floyd/The Wall (1979)/a.mp3 > pink floyd/The Wall (1979)/01 - A.mp3"}));
    same(slashed(at(plan, "Nowy folder").to), std::string{"pink floyd/Animals (1979)"});

    // After a candidate too: the candidate's artist lands in the folder that already exists.
    same(slashed(at(chose(music(root), "Nowy folder", group("Animals", "Pink Floyd", 1977)), "Nowy folder").to),
         std::string{"pink floyd/Animals (1977)"});
}

// Inside the artist folder the album folder may stand under another spelling too: on a share seen
// from Windows "the wall (1979)" and "The Wall (1979)" are one folder, so moving another album there
// would make a second folder beside it on a case-sensitive disk. It is a clash instead.
TRIAL("Music plan: an album folder that stands inside the artist under another spelling is taken") {
    const stdfs::path root = nooked("twa-l12d-pisownia-albumu");

    put(root, "Pink Floyd/the wall (1979)/notes.txt", "notatki");
    put(root, "Nowy folder/a.mp3", tagged("The Wall", "Pink Floyd", "1/1", "A"));

    const Plan plan = drawn(music(root));

    same(slashed(at(plan, "Nowy folder").to), std::string{"Pink Floyd/The Wall (1979)"});
    same(static_cast<int>(at(plan, "Nowy folder").standing), static_cast<int>(Standing::clashing));
}

TRIAL("Music plan: a file named after the artist is not the artist's folder") {
    const stdfs::path root = nooked("twa-l12d-plik-wykonawcy");

    put(root, "Queen", "to plik");
    put(root, "x/a.mp3", tagged("Album", "queen", "1/1", "A"));

    same(slashed(at(drawn(music(root)), "x").to), std::string{"queen/Album (1979)"});
}

TRIAL("Music plan: a cycle of swaps stays in place") {
    const stdfs::path root = nooked("twa-l12d-kolo");

    put(root, "Artist/Album (1979)/01 - A.mp3", tagged("Album", "Artist", "2/2", "B"));
    put(root, "Artist/Album (1979)/02 - B.mp3", tagged("Album", "Artist", "1/2", "A"));

    ought(at(drawn(music(root)), "Artist/Album (1979)").steps.empty());
}

TRIAL("Music plan: tags that disagree or differ from the folder name are doubts") {
    const stdfs::path root = nooked("twa-l12d-watpliwe");

    put(root, "Artist/Whatever/01 - A.mp3", tagged("Real Album", "Artist", "1/2", "A"));
    put(root, "Artist/Whatever/02 - B.mp3", tagged("Real Album", "Artist", "2/2", "B"));
    put(root, "Artist/One (1979)/01 - A.mp3", tagged("One", "Artist", "1/3", "A"));
    put(root, "Artist/One (1979)/02 - B.mp3", tagged("Two", "Artist", "2/3", "B"));
    put(root, "Artist/One (1979)/03 - C.mp3", tagged("One", "Artist", "3/3", "C"));
    put(root, "Artist/Pink Floyd - The Wall/01 - A.mp3", tagged("The Wall", "Artist", "1/1", "A"));

    const Plan plan = drawn(music(root));

    same(at(plan, "Artist/Whatever").doubts, std::vector<Doubt>{Doubt::tags_unlike});
    same(at(plan, "Artist/One (1979)").doubts, std::vector<Doubt>{Doubt::tags_mixed});
    same(static_cast<int>(at(plan, "Artist/One (1979)").standing), static_cast<int>(Standing::doubtful));

    // The title from the tags is contained in the folder name, so it is the same album.
    ought(at(plan, "Artist/Pink Floyd - The Wall").doubts.empty());
}

TRIAL("Music plan: a loose track is an unknown item, a folder without audio an artist, hidden ones do not exist") {
    const stdfs::path root = nooked("twa-l12d-luzem");

    put(root, "song.mp3", "");
    put(root, "Artist/loose.mp3", "");
    put(root, "Artist/Album (1979)/01 - A.mp3", "");
    put(root, "Artist/notes.txt", "notatki");
    put(root, "Artist/weak/a.mp3", "");
    put(root, ".hidden/01 - A.mp3", "");
    put(root, "Empty/readme.txt", "nic");

    const Plan plan = drawn(music(root));

    same(plan.placements.size(), std::size_t{4});
    ought(!at(plan, "song.mp3").recognition);
    same(static_cast<int>(at(plan, "song.mp3").standing), static_cast<int>(Standing::unknown));
    ought(!at(plan, "Artist/loose.mp3").recognition);

    const Placement& album = at(plan, "Artist/Album (1979)");

    // An album known from its name alone has no doubts from the tags, even when the name is weak.
    ought(at(plan, "Artist/weak").doubts.empty());

    ought(album.recognition.has_value());
    same(album.recognition->identity.by, std::string{"Artist"});
    ought(album.steps.empty());
}

TRIAL("Music plan: a candidate moves the album to its place with the same track names and adds album.nfo") {
    const stdfs::path root = nooked("twa-l12d-kandydat");

    put(root, "floyd/the wall/a.mp3", tagged("The Wall", "Pink Floyd", "1/26", "In the Flesh"));
    put(root, "floyd/the wall/a.lrc", "tekst");

    const Plan plan = chose(music(root), "floyd/the wall", group("The Wall", "Pink Floyd", 1980));

    same(told(at(plan, "floyd/the wall")),
         lines({"made Pink Floyd", "moved floyd/the wall > Pink Floyd/The Wall (1980)",
                                   "moved Pink Floyd/The Wall (1980)/a.mp3 > Pink Floyd/The Wall (1980)/01 - In the Flesh.mp3",
                                   "moved Pink Floyd/The Wall (1980)/a.lrc > Pink Floyd/The Wall (1980)/01 - In the Flesh.lrc",
                                   "wrote Pink Floyd/The Wall (1980)/album.nfo fresh"}));
    same(static_cast<int>(at(plan, "floyd/the wall").standing), static_cast<int>(Standing::certain));

    // "None of them": the album stays with the recognition from the tags, without an NFO.
    {
        Plan made = drawn(music(root));

        const std::size_t which = index_of(made, "floyd/the wall");

        made.placements[which].candidates = {Ranked{group("The Wall", "Pink Floyd", 1980), 1.0}};

        const Plan none = chosen(std::move(made), which, std::nullopt).get();

        same(slashed(at(none, "floyd/the wall").to), std::string{"Pink Floyd/The Wall (1979)"});

        for (const std::string& step : steps_of(at(none, "floyd/the wall"))) ought(step.rfind("wrote", 0) == std::string::npos);
    }

    // A step from outside the album folder that lands inside it is not carried to the new place as a
    // step within the album.
    {
        Plan made = drawn(music(root));

        const std::size_t which = index_of(made, "floyd/the wall");

        made.placements[which].steps.push_back(Moved{"elsewhere.jpg", made.placements[which].to / "folder.jpg"});
        made.placements[which].candidates = {Ranked{group("The Wall", "Pink Floyd", 1980), 1.0}};

        const std::string steps = told(chosen(std::move(made), which, 0).get().placements[which]);

        ought(steps.find("elsewhere.jpg") == std::string::npos);
        ought(steps.find("folder.jpg") == std::string::npos);
    }

    // An existing album.nfo is filled in; a library without NFO files gets no such step.
    put(root, "floyd/the wall/ALBUM.NFO", "<album/>");

    ought(steps_of(at(chose(music(root), "floyd/the wall", group("The Wall", "Pink Floyd", 1980)), "floyd/the wall")).back() ==
          "wrote Pink Floyd/The Wall (1980)/album.nfo filled");

    Library bare = music(root);

    bare.described = false;

    for (const std::string& step : steps_of(at(chose(bare, "floyd/the wall", group("The Wall", "Pink Floyd", 1980)), "floyd/the wall")))
        ought(step.rfind("wrote", 0) == std::string::npos);
}

TRIAL("Music plan: a candidate for an album nobody recognized moves only the folder") {
    Placement unknown;

    unknown.from = "x";

    Placement given = unknown;

    given.candidates = {Ranked{group("The Wall", "Pink Floyd", 1979), 1.0}};
    given.chosen = 0;

    const stdfs::path root = nooked("twa-l12d-nieznany");

    std::error_code why;

    stdfs::create_directories(root / "x", why);

    Plan plan;
    plan.library = music(root);
    plan.placements = {unknown};

    plan.placements.front().candidates = given.candidates;

    const Plan made = chosen(std::move(plan), 0, 0).get();

    same(told(made.placements.front()),
         lines({"made Pink Floyd", "moved x > Pink Floyd/The Wall (1979)", "wrote Pink Floyd/The Wall (1979)/album.nfo fresh"}));
}

TRIAL("Music execution: the discs move out, an empty one goes to the trash, undo brings everything back") {
    const stdfs::path root = nooked("twa-l12d-wykonanie");

    put(root, "band/album/CD1/x.mp3", tagged("Album", "Artist", "1/2", "One", "id3v2|TPOS|1/2\n"));
    put(root, "band/album/CD2/y.mp3", tagged("Album", "Artist", "1/2", "Two", "id3v2|TPOS|2/2\n"));
    put(root, "band/album/CD2/scan.jpg");
    put(root, "band/desktop.ini", "widok");

    Plan plan = drawn(music(root));

    for (Placement& one : plan.placements) one.standing = Standing::certain;

    History history{root, twa::codecs::json()};

    const Entry entry = carried(history, plan, {}, coded()).get().value();

    ought(entry.missed.empty());
    ought(there(root, "Artist/Album (1979)/101 - One.mp3"));
    ought(there(root, "Artist/Album (1979)/201 - Two.mp3"));
    ought(!there(root, "Artist/Album (1979)/CD1"));
    ought(there(root, "Artist/Album (1979)/CD2/scan.jpg"));

    // The band folder the album left went to the trash together with its Explorer settings.
    ought(!there(root, "band"));

    const Entry undone = carried(history, reversed(history, entry).get()).get().value();

    ought(undone.missed.empty());
    ought(there(root, "band/album/CD1/x.mp3"));
    ought(there(root, "band/album/CD2/y.mp3"));
    ought(there(root, "band/desktop.ini"));
    ought(!there(root, "Artist"));
}

// Trashing empty folders is a matter for tidying up: an undo that takes an album out of an artist
// folder that existed before tidying up leaves that folder as it was, junk included.
TRIAL("Music execution: undo does not throw away a folder that stood before tidying up") {
    const stdfs::path root = nooked("twa-l12d-cofniecie-kosz");

    put(root, "Pink Floyd/desktop.ini", "widok");
    put(root, "Nowy folder/a.mp3", tagged("Animals", "Pink Floyd", "1/1", "Dogs"));

    Plan plan = drawn(music(root));

    for (Placement& one : plan.placements) one.standing = Standing::certain;

    History history{root, twa::codecs::json()};

    const Entry entry = carried(history, plan, {}, coded()).get().value();

    ought(there(root, "Pink Floyd/Animals (1979)/01 - Dogs.mp3"));
    ought(!there(root, "Nowy folder"));

    const Entry undone = carried(history, reversed(history, entry).get()).get().value();

    ought(undone.missed.empty());
    ought(there(root, "Nowy folder/a.mp3"));
    ought(there(root, "Pink Floyd/desktop.ini"));
}

TRIAL("Album matching: with the same title and year the same artist wins") {
    Recognition ours;

    ours.identity.kind = Kind::album;
    ours.identity.title = "The Wall";
    ours.identity.by = "Pink Floyd";
    ours.identity.years.from = 1979;

    const std::vector<Ranked> made = ranked(ours, {group("The Wall", "Someone Else", 1979), group("The Wall", "Pink Floyd", 1979)});

    same(made.front().candidate.card.identity.by, std::string{"Pink Floyd"});
    ought(made.front().score > made.back().score);

    // A candidate without an artist is weighed by its title alone, like a film.
    ought(ranked(ours, {group("The Wall", "", 1979)}).front().score > 0.99);

    // The artist goes from the candidate into the identity, since it stands in the path above the
    // title.
    same(adopted(group("The Wall", "Pink Floyd", 1979)).by, std::string{"Pink Floyd"});
}

namespace {

// A cover source: it does not search, knows albums by their release group id and gives a picture
// for them.
class Covers : public Source {
public:
    // The display name of the source.
    [[nodiscard]] std::string_view name() const override { return "Okładki"; }

    // The source id.
    [[nodiscard]] std::string_view id() const override { return "okladki"; }

    // It searches for nothing.
    [[nodiscard]] bool suits(Kind) const override { return false; }

    // No candidates.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::ready(std::vector<Candidate>{});
    }

    // The candidate's own card.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::ready(std::move(one));
    }

    // Counts the question and gives a tiny PNG.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        asked.fetch_add(1);

        return talcite::ready(talcite::Bytes(png()));
    }

    // Pictures for every album card.
    [[nodiscard]] bool pictures(const Card& one) const override { return one.identity.kind == Kind::album; }

    // A 1x1 PNG.
    static talcite::Bytes png() {
        constexpr unsigned char made[] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44,
                                          0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f,
                                          0x15, 0xc4, 0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xf8,
                                          0xcf, 0xc0, 0xf0, 0x1f, 0x00, 0x05, 0x00, 0x01, 0xff, 0x89, 0x99, 0x3d, 0x1d, 0x00, 0x00,
                                          0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

        talcite::Bytes bytes;

        for (const unsigned char one : made) bytes.push_back(std::byte{one});

        return bytes;
    }

    std::atomic<int> asked{0};
};

}

TRIAL("Before execution: an album cover without an address comes from the picture source and goes in as folder") {
    const stdfs::path root = nooked("twa-l12d-okladka");

    put(root, "Artist/Album (1979)/01 - A.mp3", tagged("Album", "Artist", "1/1", "A"));

    const auto covers = std::make_shared<Covers>();

    Search search;

    search.sources = {talcite::Seam<Source>{covers}};

    const Candidate lead = group("Album", "Artist", 1979);

    ought(picturable(search, lead));
    ought(!picturable(Search{}, lead));
    same(std::string{pictured_as(Kind::album)}, std::string{"folder"});
    same(std::string{pictured_as(Kind::movie)}, std::string{"poster"});

    Plan plan = chose(music(root), "Artist/Album (1979)", lead);

    plan.placements.front().pictured = true;

    const Plan ready = readied(plan, search, talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}).get();

    same(covers->asked.load(), 1);

    const auto* moved = std::get_if<Moved>(&ready.placements.front().steps.back());

    ought(moved != nullptr);

    if (moved != nullptr) same(slashed(moved->to), std::string{"Artist/Album (1979)/folder.png"});

    // A library without NFO files gets the cover too; the preparation is then only for the cover.
    {
        Library bare = music(root);

        bare.described = false;

        Plan only = chose(bare, "Artist/Album (1979)", lead);

        // The plan window hands back the chosen items as certain, also one whose only step will be
        // the cover.
        only.placements.front().pictured = true;
        only.placements.front().standing = Standing::certain;

        const Plan got = readied(only, search, talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}).get();

        same(covers->asked.load(), 2);
        ought(told(got.placements.front()).find("folder.png") != std::string::npos);
    }

    // An album that already has a cover (cover.* or folder.*) does not ask for one.
    put(root, "Artist/Album (1979)/cover.jpg");

    Plan again = chose(music(root), "Artist/Album (1979)", lead);

    again.placements.front().pictured = true;

    const Plan kept = readied(again, search, talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()}).get();

    same(covers->asked.load(), 2);
    ought(!kept.placements.front().pictured);
}

// --- Dropping music in --------------------------------------------------------------------------

namespace {

// The fake tags of a track with the same MusicBrainz album id on every track, which makes the
// recognition certain.
std::string identified(const std::string& track, const std::string& title, const std::string& more = {}) {
    return tagged("Album", "Artist", track, title, "id3v2|TXXX:MusicBrainz Album Id|a1\n" + more);
}

}

TRIAL("Music drop in: a certain album arrives at its place in the layout file by file, with track names") {
    const stdfs::path root = nooked("twa-l12d-wrzut");
    const stdfs::path outside = nooked("twa-l12d-wrzut-zrodlo");

    put(outside, "whatever/CD1/x.mp3", identified("1/1", "One", "id3v2|TPOS|1/2\n"));
    put(outside, "whatever/CD1/x.lrc", "tekst");
    put(outside, "whatever/CD2/y.mp3", identified("1/1", "Two", "id3v2|TPOS|2/2\n"));
    put(outside, "whatever/folder.jpg");

    const Plan plan = dropped(music(root), {outside / "whatever"}, root, false, faked(coded())).get();

    same(plan.placements.size(), std::size_t{1});

    const Placement& one = plan.placements.front();

    same(static_cast<int>(one.standing), static_cast<int>(Standing::certain));
    same(one.parts.size(), std::size_t{2});
    same(told(one), lines({"made Artist", "made Artist/Album (1979)", "brought CD1/x.lrc > Artist/Album (1979)/101 - One.lrc",
                           "brought CD1/x.mp3 > Artist/Album (1979)/101 - One.mp3",
                           "brought CD2/y.mp3 > Artist/Album (1979)/201 - Two.mp3",
                           "brought whatever/folder.jpg > Artist/Album (1979)/folder.jpg"}));

    // Jellyfin: the discs arrive as subfolders, each created before its files.
    same(told(dropped(music(root, Layout::jellyfin), {outside / "whatever"}, root, false, faked(coded())).get().placements.front()),
         lines({"made Artist", "made Artist/Album (1979)", "made Artist/Album (1979)/CD1",
                "brought CD1/x.lrc > Artist/Album (1979)/CD1/101 - One.lrc",
                "brought CD1/x.mp3 > Artist/Album (1979)/CD1/101 - One.mp3", "made Artist/Album (1979)/CD2",
                "brought CD2/y.mp3 > Artist/Album (1979)/CD2/201 - Two.mp3",
                "brought whatever/folder.jpg > Artist/Album (1979)/folder.jpg"}));

    History history{root, twa::codecs::json()};

    const Entry entry = carried(history, plan, {}, coded()).get().value();

    ought(entry.missed.empty());
    ought(there(root, "Artist/Album (1979)/101 - One.mp3"));
    ought(there(root, "Artist/Album (1979)/201 - Two.mp3"));
    ought(there(outside, "whatever/CD1/x.mp3"));
}

// Music dropped in: waiting for approval, an album keeps the place its tags give it; brought in as it
// is, it lands under its own name, and a loose track as it is; a candidate arranges the album with
// track names.
TRIAL("Music drop in: an uncertain album lands as it is when brought, and a candidate arranges it with track names") {
    const stdfs::path root = nooked("twa-l12d-wrzut-niepewny");
    const stdfs::path outside = nooked("twa-l12d-wrzut-niepewny-zrodlo");

    put(outside, "whatever/a.mp3", tagged("Album", "Artist", "1/1", "A"));
    put(outside, "song.mp3", "");

    put(outside, "Artist/loose.mp3", "");
    put(outside, "Artist/Other/b.mp3", tagged("Other", "Artist", "1/1", "B"));

    // Pointed at in any order, in the plan in order; an artist folder with a loose track is not an
    // album but a folder of things: its album and its loose track are items of their own, marked
    // with the folder.
    Plan plan = dropped(music(root), {outside / "whatever", outside / "song.mp3", outside / "Artist"}, root, false,
                        faked(coded())).get();

    same(plan.placements.size(), std::size_t{4});
    same(slashed(plan.placements[0].from.filename()), std::string{"Other"});
    same(plan.placements[0].container, outside / "Artist");
    ought(plan.placements[0].recognition.has_value());
    same(slashed(plan.placements[1].from.filename()), std::string{"loose.mp3"});
    same(plan.placements[1].container, outside / "Artist");

    const std::size_t which = 3;

    same(static_cast<int>(plan.placements[which].standing), static_cast<int>(Standing::doubtful));
    same(told(plan.placements[which]),
         lines({"made Artist", "made Artist/Album (1979)", "brought whatever/a.mp3 > Artist/Album (1979)/01 - A.mp3"}));

    const Plan landing = brought_in(plan);

    same(told(landing.placements[which]), lines({"made whatever", "brought whatever/a.mp3 > whatever/a.mp3"}));
    same(told(landing.placements[2]), lines({"brought " + slashed(outside.filename() / "song.mp3") + " > song.mp3"}));

    plan.placements[which].candidates = {Ranked{group("The Wall", "Pink Floyd", 1979), 1.0}};

    const Plan made = chosen(std::move(plan), which, 0).get();

    same(told(made.placements[which]),
         lines({"made Pink Floyd", "made Pink Floyd/The Wall (1979)", "brought whatever/a.mp3 > Pink Floyd/The Wall (1979)/01 - A.mp3",
                "wrote Pink Floyd/The Wall (1979)/album.nfo fresh"}));
    same(static_cast<int>(made.placements[which].standing), static_cast<int>(Standing::certain));
}

namespace {

// The person's answer about the clash of the file `incoming` with the album at its place.
Ruling ruling(const stdfs::path& incoming, Ruling::Way way, std::string named = {}, std::string displaced = {}) {
    Ruling made;

    made.incoming = incoming;
    made.way = way;
    made.named = std::move(named);
    made.displaced = std::move(displaced);

    return made;
}

}

// An album dropped onto the one the library holds merges with it: a folder that stands is not made
// again, an identical track is left out, a new one comes. A track at a seat the album already fills
// clashes with the track there by its disc and number from the tags, also under another name and
// extension (FLAC against an untidy MP3), and nothing of it comes until the person answers. Replace
// sends the old track to the trash first, its lyrics follow the new name, and undo brings them
// back. An album whose every file is there is present: nothing happens to it.
TRIAL("Music drop in: an album merges with the one at its place, and a track at a taken seat waits for an answer") {
    const stdfs::path root = nooked("twa-l12d-spor");
    const stdfs::path outside = nooked("twa-l12d-spor-zrodlo");

    put(root, "Artist/Album (1979)/One.mp3", identified("1/3", "One", "id3v2|COMM|stary\n"));
    put(root, "Artist/Album (1979)/One.lrc", "stary tekst");
    put(root, "Artist/Album (1979)/02 - Two.mp3", identified("2/3", "Two"));

    put(outside, "whatever/a.flac", identified("1/3", "One", "id3v2|COMM|nowy\n"));
    put(outside, "whatever/b.mp3", identified("2/3", "Two"));
    put(outside, "whatever/c.mp3", identified("3/3", "Three"));
    put(outside, "same/b.mp3", identified("2/3", "Two"));

    const Plan plan = dropped(music(root), {outside / "whatever"}, root, false, faked(coded())).get();

    same(plan.placements.size(), std::size_t{1});

    const Placement& one = plan.placements.front();

    same(one.contests.size(), std::size_t{1});
    same(one.contests.front().incoming, outside / "whatever" / "a.flac");
    same(slashed(one.contests.front().present), std::string{"Artist/Album (1979)/One.mp3"});
    same(slashed(one.contests.front().suggested), std::string{"Artist/Album (1979)/01 - One.flac"});
    same(one.contests.front().disc, std::optional<int>{1});
    same(one.contests.front().number, std::optional<int>{1});
    same(static_cast<int>(one.standing), static_cast<int>(Standing::doubtful));
    same(static_cast<int>(verdict(one)), static_cast<int>(Verdict::version));
    same(told(one), lines({"brought whatever/c.mp3 > Artist/Album (1979)/03 - Three.mp3"}));
    ought(plan.clashes.empty());

    const Plan present = dropped(music(root), {outside / "same"}, root, false, faked(coded())).get();

    ought(present.placements.front().present);
    ought(present.placements.front().steps.empty());
    ought(present.placements.front().contests.empty());

    Plan answered = ruled(plan, 0, {ruling(outside / "whatever" / "a.flac", Ruling::Way::replace)}).get();

    same(told(answered.placements.front()), lines({"trashed Artist/Album (1979)/One.mp3", "moved Artist/Album (1979)/One.lrc > Artist/Album (1979)/01 - One.lrc",
                                                  "brought whatever/a.flac > Artist/Album (1979)/01 - One.flac",
                                                  "brought whatever/c.mp3 > Artist/Album (1979)/03 - Three.mp3"}));
    ought(answered.clashes.empty());

    answered.placements.front().standing = Standing::certain;

    History history{root, twa::codecs::json()};

    const Entry entry = carried(history, answered, {}, coded()).get().value();

    ought(entry.missed.empty());
    ought(there(root, "Artist/Album (1979)/01 - One.flac"));
    ought(there(root, "Artist/Album (1979)/01 - One.lrc"));
    ought(!there(root, "Artist/Album (1979)/One.mp3"));
    ought(there(root, "Artist/Album (1979)/03 - Three.mp3"));

    const Entry undone = carried(history, reversed(history, entry).get()).get().value();

    ought(undone.missed.empty());
    ought(there(root, "Artist/Album (1979)/One.mp3"));
    ought(there(root, "Artist/Album (1979)/One.lrc"));
    ought(!there(root, "Artist/Album (1979)/01 - One.flac"));
    ought(!there(root, "Artist/Album (1979)/03 - Three.mp3"));
}

// Keep both brings the new track beside the old one under the layout's name when it is free, and
// its lyrics after it, under the names the person gave when given, the old one renamed first so
// that the new one may take its name; a cover of other bytes clashes by name, and Skip brings
// nothing of it.
TRIAL("Music drop in: keep both puts a track beside the old one, the old one renamed when asked, and skip brings nothing") {
    const stdfs::path root = nooked("twa-l12d-spor-oba");
    const stdfs::path outside = nooked("twa-l12d-spor-oba-zrodlo");

    put(root, "Artist/Album (1979)/One.mp3", identified("1/2", "One", "id3v2|COMM|stary\n"));
    put(root, "Artist/Album (1979)/One.lrc", "stary tekst");
    put(root, "Artist/Album (1979)/02 - Two.mp3", identified("2/2", "Two", "id3v2|COMM|stary\n"));
    put(root, "Artist/Album (1979)/cover.jpg", "stara okladka");

    put(outside, "whatever/x.mp3", identified("1/2", "One", "id3v2|COMM|nowy\n"));
    put(outside, "whatever/x.lrc", "nowy tekst");
    put(outside, "whatever/y.mp3", identified("2/2", "Two", "id3v2|COMM|nowy\n"));
    put(outside, "whatever/cover.jpg", "nowa okladka");

    const Plan plan = dropped(music(root), {outside / "whatever"}, root, false, faked(coded())).get();
    const Placement& one = plan.placements.front();

    same(one.contests.size(), std::size_t{3});
    same(slashed(one.contests[0].suggested), std::string{"Artist/Album (1979)/01 - One.mp3"});
    same(slashed(one.contests[1].suggested), std::string{"Artist/Album (1979)/02 - Two (2).mp3"});
    same(slashed(one.contests[2].present), std::string{"Artist/Album (1979)/cover.jpg"});
    same(slashed(one.contests[2].suggested), std::string{"Artist/Album (1979)/cover (2).jpg"});
    ought(!one.contests[2].number.has_value());
    ought(one.steps.empty());

    const Plan answered = ruled(plan, 0,
                                {ruling(outside / "whatever" / "x.mp3", Ruling::Way::both),
                                 ruling(outside / "whatever" / "y.mp3", Ruling::Way::both, "02 - Two.mp3", "02 - Two (old).mp3"),
                                 ruling(outside / "whatever" / "cover.jpg", Ruling::Way::skip)})
                              .get();

    same(told(answered.placements.front()),
         lines({"brought whatever/x.lrc > Artist/Album (1979)/01 - One.lrc", "brought whatever/x.mp3 > Artist/Album (1979)/01 - One.mp3",
                "moved Artist/Album (1979)/02 - Two.mp3 > Artist/Album (1979)/02 - Two (old).mp3",
                "brought whatever/y.mp3 > Artist/Album (1979)/02 - Two.mp3"}));
    ought(answered.clashes.empty());

    // An answer given again takes the place of the first one.
    const Plan again = ruled(answered, 0, {ruling(outside / "whatever" / "y.mp3", Ruling::Way::skip)}).get();

    same(again.placements.front().rulings.size(), std::size_t{3});
    same(told(again.placements.front()),
         lines({"brought whatever/x.lrc > Artist/Album (1979)/01 - One.lrc", "brought whatever/x.mp3 > Artist/Album (1979)/01 - One.mp3"}));
}

TRIAL("Music execution: album.nfo after a candidate speaks of the album, not of episodes") {
    const stdfs::path root = nooked("twa-l12d-nfo");

    put(root, "x/a.mp3", tagged("Album", "Artist", "1/1", "A"));
    put(root, "x/b.mp3", tagged("Album", "Artist", "2/2", "B"));

    Plan plan = chose(music(root), "x", group("The Wall", "Pink Floyd", 1979));

    for (Placement& one : plan.placements) one.standing = Standing::certain;

    History history{root, twa::codecs::json()};

    const Entry entry = carried(history, plan, {}, coded()).get().value();

    ought(entry.missed.empty());

    std::ifstream input{root / "Pink Floyd" / "The Wall (1979)" / "album.nfo", std::ios::binary};

    const std::string nfo{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

    ought(nfo.find("<album>") != std::string::npos);
    ought(nfo.find("The Wall") != std::string::npos);
    ought(nfo.find("Pink Floyd") != std::string::npos);
}


namespace {

// The source of an album candidate that counts questions about episodes; an album has none.
class Counting : public Source {
public:
    // The display name of the source.
    [[nodiscard]] std::string_view name() const override { return "MusicBrainz"; }

    // The source id, as in the candidates.
    [[nodiscard]] std::string_view id() const override { return "musicbrainz"; }

    // Only albums.
    [[nodiscard]] bool suits(Kind kind) const override { return kind == Kind::album; }

    // No candidates.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(Identity, Tongue) override {
        return talcite::ready(std::vector<Candidate>{});
    }

    // The candidate's own card.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue) override {
        return talcite::ready(std::move(one));
    }

    // Counts the question and answers with no episodes.
    [[nodiscard]] talcite::Promise<std::vector<Card>> episodes(Candidate, int, Tongue) override {
        asked.fetch_add(1);

        return talcite::ready(std::vector<Card>{});
    }

    // An empty poster.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::ready(talcite::Bytes{});
    }

    std::atomic<int> asked{0};
};

}

TRIAL("Before execution: an album with tracks gets details, but nobody asks about its episodes") {
    const stdfs::path root = nooked("twa-l12d-bez-odcinkow");

    put(root, "x/a.mp3", tagged("Album", "Artist", "1/2", "A"));
    put(root, "x/b.mp3", tagged("Album", "Artist", "2/2", "B"));

    const auto source = std::make_shared<Counting>();

    Search search;

    search.sources = {talcite::Seam<Source>{source}};

    Plan plan = chose(music(root), "x", group("The Wall", "Pink Floyd", 1979));

    for (Placement& one : plan.placements) one.standing = Standing::certain;

    const Plan ready = readied(plan, search, {}).get();

    ought(ready.placements.front().described.has_value());
    same(source->asked.load(), 0);
}
