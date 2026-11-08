#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <tuple>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/plan.hpp"
#include "twa/codecs.hpp"
#include "twa/shelf.hpp"

#include "xml.hpp"

#include "assent.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"
#include "tagger.hpp"
#include "unwanted.hpp"

// Recognition with certainty, and the plan for tidying up films. The plan runs on the pool and does
// not come back to the loop, so the trials wait for the promise directly (`get`). Steps are
// compared as text, so that a mismatch shows the whole plan and not just that it differs.

using namespace twa::shelf;

namespace {

namespace stdfs = std::filesystem;

// A path from UTF-8 text.
stdfs::path pathed(const std::string& one) { return talcite::fs::from_string(one); }

// The path as UTF-8 text with forward slashes, the same on every system.
std::string slashed(const stdfs::path& one) {
    std::string made = talcite::fs::to_string(one);

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

// The XML codec over pugixml, for NFO files.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// Writes a file under `root`, creating its folders, and gives its path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / pathed(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// A film library at `root` with the given layout.
Library film(const stdfs::path& root, Layout layout = Layout::jellyfin) { return Library{root, layout, Realm::film}; }

// The tidy-up plan of the library, waited for directly.
Plan plan(const Library& on) { return planned(on, coded()).get(); }

// The steps as one line of text: "made X", "X -> Y", "trash X", separated by " | ".
std::string told(const std::vector<Step>& steps) {
    std::string made;

    for (const Step& one : steps) {
        if (!made.empty()) made += " | ";

        if (const auto* step = std::get_if<Made>(&one)) made += "made " + slashed(step->at);
        else if (const auto* moved = std::get_if<Moved>(&one)) made += slashed(moved->from) + " -> " + slashed(moved->to);
        else if (const auto* trashed = std::get_if<Trashed>(&one)) made += "trash " + slashed(trashed->from);
        else made += "?";
    }

    return made;
}

// The plan's item that comes from this relative path, or null.
const Placement* at(const Plan& from, const std::string& relative) {
    for (const Placement& one : from.placements)
        if (slashed(one.from) == relative) return &one;

    return nullptr;
}

// The origins of all items of the plan, separated by " | ".
std::string froms(const Plan& from) {
    std::string made;

    for (const Placement& one : from.placements) made += (made.empty() ? "" : " | ") + slashed(one.from);

    return made;
}

// A survey of a tree: the path, size and change time of each entry. A plan that writes nothing leaves
// the survey the same.
//
// Size and time are asked for by path, not taken from the directory entry: on Windows the entry
// carries a copy from the parent folder's index, which NTFS refreshes lazily, so the time of a
// subfolder that has just gained files could be stale there until someone opened the folder. The
// plan opens it, so a second survey would see a "change" nobody made.
using Survey = std::map<std::string, std::tuple<bool, std::uintmax_t, std::int64_t>>;

// Surveys the tree under `root`; entries that cannot be read get zeros.
Survey scanned(const stdfs::path& root) {
    Survey made;

    std::error_code why;

    for (const stdfs::directory_entry& one : stdfs::recursive_directory_iterator{root, why}) {
        const bool folder = one.is_directory(why);
        const std::uintmax_t size = folder ? 0 : stdfs::file_size(one.path(), why);
        const std::int64_t when = stdfs::last_write_time(one.path(), why).time_since_epoch().count();

        made[slashed(one.path().lexically_relative(root))] = {folder, size, when};
    }

    return made;
}

// The difference of two surveys in words (what is gone, what is new, what changed), so that a failure
// says which entry and not just that some entry changed.
std::string differed(const Survey& before, const Survey& after) {
    std::string made;

    const auto noted = [&made](const std::string& path, const char* what) {
        made += (made.empty() ? "" : " | ") + path + ' ' + what;
    };

    for (const auto& [path, was] : before) {
        const auto now = after.find(path);

        if (now == after.end()) noted(path, "gone");
        else if (std::get<1>(now->second) != std::get<1>(was)) noted(path, "resized");
        else if (now->second != was) noted(path, "touched");
    }

    for (const auto& one : after)
        if (!before.contains(one.first)) noted(one.first, "new");

    return made;
}

// The recognition of the path, which must exist; an empty one after a failed check.
Recognition known(const stdfs::path& path, const Library& on) {
    const std::optional<Recognition> made = recognition(path, on, coded());

    OUGHT(made.has_value());

    return made.value_or(Recognition{});
}

constexpr const char* heated =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<movie><title>Gorączka</title><originaltitle>Heat</originaltitle><year>1995</year></movie>\n";

}

// --- Recognition ---------------------------------------------------------------------------------

// A proper name means a person has already named the thing, so it is certain. A messy name with a
// year is a good guess. A title alone, without a year, is a weak one.
TRIAL("Recognition: a proper name is certain, a messy one with a year fair, a bare title weak") {
    const stdfs::path root = nooked("twa-rozpoznanie-pewnosc");
    const Library on = film(root);

    const Recognition tidy = known(put(root, "Heat (1995).mkv"), on);
    const Recognition scene = known(put(root, "Alien.1979.1080p.BluRay.x264-GRP.mkv"), on);
    const Recognition bare = known(put(root, "rocky.mkv"), on);

    SAME(tidy.certainty, Certainty::high);
    SAME(tidy.identity.title, std::string{"Heat"});
    SAME(tidy.identity.years.from, std::optional<int>{1995});
    OUGHT(tidy.evidence == std::vector<Evidence>{Evidence::name});

    SAME(scene.certainty, Certainty::fair);
    SAME(scene.identity.title, std::string{"Alien"});
    SAME(scene.identity.years.from, std::optional<int>{1979});

    SAME(bare.certainty, Certainty::low);
    SAME(bare.identity.title, std::string{"rocky"});
    OUGHT(!bare.identity.years.from.has_value());
}

// A name a ripping tool made up, or one of tags and numbers only, carries no title: the film is
// read from the title in its video's tags, which are then its evidence, judged like a name. A film
// folder of such a name is read from its content's tags, and a file inside speaks by the folder; a
// film in a bag by its own tags. A name with a title keeps it whatever the tags say, and a title in
// the tags that carries none either leaves the name as it is.
TRIAL("Recognition: a name without content is read from the title in the video's tags") {
    const stdfs::path root = nooked("twa-rozpoznanie-tagi");
    const Library on = film(root);
    const twa::codecs::Readers readers = faked(coded());

    const auto read = [&](const stdfs::path& path) {
        const std::optional<Recognition> made = recognition(path, on, readers);

        OUGHT(made.has_value());

        return made.value_or(Recognition{});
    };

    const auto titled = [](const std::string& title) { return "type|x|video/x-matroska\nmatroska|TITLE|" + title + "\n"; };

    const Recognition ripped = read(put(root, "title_t00.mkv", titled("Heat (1995)")));

    SAME(ripped.identity.title, std::string{"Heat"});
    SAME(ripped.identity.years.from, std::optional<int>{1995});
    SAME(ripped.certainty, Certainty::high);
    OUGHT(ripped.evidence == std::vector<Evidence>{Evidence::tags});

    const Recognition tagged = read(put(root, "1080p x264.mkv", titled("Gor\xC4\x85""czka")));

    SAME(tagged.identity.title, std::string{"Gor\xC4\x85""czka"});
    SAME(tagged.certainty, Certainty::low);
    OUGHT(tagged.evidence == std::vector<Evidence>{Evidence::tags});

    put(root, "B1_t00/B1_t00.mkv", titled("The.Dark.Knight.2008.1080p"));

    const Recognition disc = read(root / "B1_t00");

    SAME(disc.identity.title, std::string{"The Dark Knight"});
    SAME(disc.identity.years.from, std::optional<int>{2008});
    SAME(disc.certainty, Certainty::fair);
    OUGHT(disc.evidence == std::vector<Evidence>{Evidence::tags});

    const Recognition inside = read(root / "B1_t00" / "B1_t00.mkv");

    SAME(inside.identity.title, std::string{"The Dark Knight"});
    OUGHT(inside.evidence == std::vector<Evidence>{Evidence::tags});

    put(root, "Worek/Aliens.1986.mkv");
    put(root, "Worek/Heat.1995.mkv");

    const Recognition bagged = read(put(root, "Worek/00001.mkv", titled("Ronin (1998)")));

    SAME(bagged.identity.title, std::string{"Ronin"});
    SAME(bagged.identity.years.from, std::optional<int>{1998});
    OUGHT(bagged.evidence == std::vector<Evidence>{Evidence::tags});

    const Recognition named = read(put(root, "Alien.1979.mkv", titled("Something Else (2001)")));

    SAME(named.identity.title, std::string{"Alien"});
    OUGHT(named.evidence == std::vector<Evidence>{Evidence::name});

    const Recognition empty = read(put(root, "VTS_01_1.mkv", titled("title_t01")));

    SAME(empty.identity.title, std::string{"VTS 01 1"});
    OUGHT(empty.evidence == std::vector<Evidence>{Evidence::name});

    const Recognition bare = read(put(root, "00002.mkv"));

    SAME(bare.identity.title, std::string{"00002"});
    OUGHT(bare.evidence == std::vector<Evidence>{Evidence::name});
}

// The year is the last four-digit word before the release tail, but not the first word, since a
// title can be a number. The tail cuts the name at the first known word, regardless of case.
TRIAL("Recognition: messy names with a numeric title, a sequel, underscores, spaces and brackets") {
    const stdfs::path root = nooked("twa-rozpoznanie-scena");
    const Library on = film(root);

    const std::vector<std::tuple<std::string, std::string, int>> table = {
        {"1917.2019.1080p.WEB-DL.mkv", "1917", 2019},
        {"2001.A.Space.Odyssey.1968.2160p.UHD.mkv", "2001 A Space Odyssey", 1968},
        {"Rocky.II.1979.720p.mkv", "Rocky II", 1979},
        {"The.Thing.1982.REMASTERED.1080p.mkv", "The Thing", 1982},
        {"Blade_Runner_2049_(2017)_1080p.mkv", "Blade Runner 2049", 2017},
        {"Dune Part Two 2024 2160p HDR.mkv", "Dune Part Two", 2024},
        {"Suspiria.2018.PROPER.mkv", "Suspiria", 2018},
        {"Nosferatu.1922.mkv", "Nosferatu", 1922},
        {"Seven.1995.DVDRip.XviD-GRP.avi", "Seven", 1995},
        {"Ronin.1998.dubbing.pl.mkv", "Ronin", 1998},
        {"Heat - 1995 - 1080p.mkv", "Heat", 1995},
    };

    for (const auto& [name, title, year] : table) {
        const Recognition one = known(put(root, name), on);

        SAME(one.identity.title, title);
        SAME(one.identity.years.from, std::optional<int>{year});
        SAME(one.certainty, Certainty::fair);
    }
}

// Some ripping tools put a space after every dot. The dots are separators then, as in a name without
// spaces, so the year is found and the title has no dots; a title with an abbreviation among plain
// words keeps its dot.
TRIAL("Recognition: dots followed by spaces separate words, an abbreviation among plain words stays") {
    const stdfs::path root = nooked("twa-rozpoznanie-kropki");
    const Library on = film(root);

    const std::vector<std::tuple<std::string, std::string, int>> table = {
        {"Dyrygent. 1979. Film-edited.avi", "Dyrygent", 1979},
        {"A.place. in.the. Sun. Miejsce. pod. słońcem. 1951.mkv", "A place in the Sun Miejsce pod słońcem", 1951},
        {"20. 000. mil. podmorskiej. żeglugi. 1997.avi", "20 000 mil podmorskiej żeglugi", 1997},
        {"Mr. Smith Goes to Washington 1939.mkv", "Mr. Smith Goes to Washington", 1939},
    };

    for (const auto& [name, title, year] : table) {
        const Recognition one = known(put(root, name), on);

        SAME(one.identity.title, title);
        SAME(one.identity.years.from, std::optional<int>{year});
        SAME(one.certainty, Certainty::fair);
    }
}

// A release tag or an edition in two words ends the title also without a year, so a rip named
// without one is still asked about by its title; a year after an edition is still found. The first
// word never starts the tail, and a word that is an edition only in a pair stays in a title.
TRIAL("Recognition: release tags and editions end the title also without a year") {
    const stdfs::path root = nooked("twa-rozpoznanie-wydania");
    const Library on = film(root);

    const std::vector<std::tuple<std::string, std::string, std::optional<int>>> table = {
        {"Dyrygent.Film-edited.avi", "Dyrygent", std::nullopt},
        {"Alien Directors Cut.mkv", "Alien", std::nullopt},
        {"Alien Directors Cut 1979 1080p.mkv", "Alien", 1979},
        {"Blade.Runner.The.Final.Cut.1982.mkv", "Blade Runner The Final Cut", 1982},
        {"Amadeus.Collector's.Edition.1984.mkv", "Amadeus", 1984},
        {"Uncut Gems 2019.mkv", "Uncut Gems", 2019},
        {"Brazil.UNCUT.mkv", "Brazil", std::nullopt},
    };

    for (const auto& [name, title, year] : table) {
        const Recognition one = known(put(root, name), on);

        SAME(one.identity.title, title);
        SAME(one.identity.years.from, year);
    }
}

// A year in square brackets is the film's year; other brackets are identifiers and tags, and they go.
TRIAL("Recognition: a year in square brackets counts, other brackets go") {
    const stdfs::path root = nooked("twa-rozpoznanie-nawiasy");
    const Library on = film(root);

    const Recognition dated = known(put(root, "Dyrygent [1979].avi"), on);

    SAME(dated.identity.title, std::string{"Dyrygent"});
    SAME(dated.identity.years.from, std::optional<int>{1979});
    SAME(dated.certainty, Certainty::fair);

    const Recognition tagged = known(put(root, "Movie [1080p] [PL].mkv"), on);

    SAME(tagged.identity.title, std::string{"Movie"});
    OUGHT(!tagged.identity.years.from.has_value());
}

// A release's text NFO names the film's IMDb id: the one beside a loose film with the same stem, or
// any NFO in a film's folder. The id goes into the recognition, which says the release named it: the
// release group wrote it, so the item is not approved by it. An id glued to a letter or with too few
// digits is no id.
TRIAL("Recognition: an IMDb id from a release's text NFO") {
    const stdfs::path root = nooked("twa-rozpoznanie-nfo-imdb");
    const Library on = film(root);

    put(root, "Dyrygent.1979.Film-edited/grp-dyrygent.nfo", "  ___ GRP ___\r\n IMDb..: https://www.imdb.com/title/tt0080681/\r\n");
    put(root, "Dyrygent.1979.Film-edited/Dyrygent.1979.Film-edited.avi");

    const Recognition boxed = known(root / "Dyrygent.1979.Film-edited", on);

    SAME(boxed.ids, (std::map<std::string, std::string>{{"imdb", "tt0080681"}}));
    OUGHT(std::find(boxed.evidence.begin(), boxed.evidence.end(), Evidence::release) != boxed.evidence.end());
    OUGHT(std::find(boxed.evidence.begin(), boxed.evidence.end(), Evidence::ids) == boxed.evidence.end());
    SAME(boxed.identity.title, std::string{"Dyrygent"});

    put(root, "Potop.1974.nfo", "imdb tt0072021 ");
    SAME(known(put(root, "Potop.1974.avi"), on).ids, (std::map<std::string, std::string>{{"imdb", "tt0072021"}}));

    put(root, "Ronin.1998.nfo", "xtt0122690 and tt12345");
    OUGHT(known(put(root, "Ronin.1998.avi"), on).ids.empty());
}

// Without a year the title ends at the first release marker, also one stuck to the group. A number at
// the start and a number before 1900 are part of the title. A name with nothing left after the tail
// is cut is the title as a whole. A proper name is taken literally: a word that would be a tail in a
// messy name stays in the title.
TRIAL("Recognition: no year, a number in the title, a tail alone and a proper name") {
    const stdfs::path root = nooked("twa-rozpoznanie-bez-roku");
    const Library on = film(root);

    const std::vector<std::pair<std::string, std::string>> table = {
        {"Heat.DVDRip-GRP.mkv", "Heat"},
        {"1917.1080p.BluRay.mkv", "1917"},
        {"Overture.1812.mkv", "Overture 1812"},
        {"1080p.mkv", "1080p"},
    };

    for (const auto& [name, title] : table) {
        const Recognition one = known(put(root, name), on);

        SAME(one.identity.title, title);
        OUGHT(!one.identity.years.from.has_value());
        SAME(one.certainty, Certainty::low);
    }

    const Recognition tidy = known(put(root, "Beyond the Web (2011).mkv"), on);

    SAME(tidy.identity.title, std::string{"Beyond the Web"});
    SAME(tidy.identity.years.from, std::optional<int>{2011});
    SAME(tidy.certainty, Certainty::high);
}

// A file in a film folder speaks by the folder's name. A file in a bag of several films speaks by
// its own name.
TRIAL("Recognition: a file in a film folder speaks by the folder, in a bag by itself") {
    const stdfs::path root = nooked("twa-rozpoznanie-katalog");
    const Library on = film(root);

    const Recognition boxed = known(put(root, "Heat (1995)/whatever.mkv"), on);

    SAME(boxed.identity.title, std::string{"Heat"});
    SAME(boxed.certainty, Certainty::high);
    OUGHT(boxed.evidence == std::vector<Evidence>{Evidence::folder});

    put(root, "Kolekcja/Aliens.1986.mkv");
    put(root, "Kolekcja/Alien-trailer.mkv");

    const Recognition bagged = known(put(root, "Kolekcja/Alien.1979.mkv"), on);

    SAME(bagged.identity.title, std::string{"Alien"});
    SAME(bagged.identity.years.from, std::optional<int>{1979});
    SAME(bagged.certainty, Certainty::fair);
    OUGHT(bagged.evidence == std::vector<Evidence>{Evidence::name});

    put(root, "Samotny/Alien.1979.mkv");
    put(root, "Samotny/Alien-sample.mkv");

    const Recognition alone = known(root / "Samotny" / "Alien.1979.mkv", on);

    SAME(alone.identity.title, std::string{"Samotny"});
    OUGHT(alone.evidence == std::vector<Evidence>{Evidence::folder});
}

// An NFO with a title and year, or with a database id, means someone has already checked: certain.
// The original title wins over the translated one, since the name on disk is made from the
// recognition. A year the name lacks comes from the premiere. Without an XML provider the NFO does
// not count.
TRIAL("Recognition: an NFO gives certainty, the original title, the premiere year and ids") {
    const stdfs::path root = nooked("twa-rozpoznanie-nfo");
    const Library on = film(root);

    const stdfs::path heat = put(root, "heat.1995.720p/heat.1995.720p.mkv").parent_path();
    put(root, "heat.1995.720p/heat.1995.720p.nfo", heated);

    const Recognition read = known(heat, on);

    SAME(read.identity.title, std::string{"Heat"});
    SAME(read.certainty, Certainty::high);
    OUGHT(read.evidence == (std::vector<Evidence>{Evidence::name, Evidence::nfo}));

    const std::optional<Recognition> blind = recognition(heat, on, {});

    OUGHT(blind.has_value());
    SAME(blind->certainty, Certainty::fair);
    OUGHT(blind->evidence == std::vector<Evidence>{Evidence::name});

    const stdfs::path polish = put(root, "Gorączka.mkv");
    put(root, "Gorączka.nfo", "<movie><title>Gorączka</title><premiered>1995-12-15</premiered></movie>");

    const Recognition dated = known(polish, on);

    SAME(dated.identity.title, std::string{"Gorączka"});
    SAME(dated.identity.years.from, std::optional<int>{1995});
    SAME(dated.certainty, Certainty::high);

    const stdfs::path named = put(root, "Heat.1995.mkv");
    put(root, "Heat.1995.nfo", "<movie><title>Heat</title><premiered>1996-02-01</premiered></movie>");

    SAME(known(named, on).identity.years.from, std::optional<int>{1995});

    const stdfs::path alien = put(root, "Alien/Alien.mkv").parent_path();
    put(root, "Alien/movie.nfo", "<movie><uniqueid type=\"tmdb\">348</uniqueid></movie>");

    const Recognition ided = known(alien, on);

    SAME(ided.certainty, Certainty::high);
    OUGHT(ided.evidence == (std::vector<Evidence>{Evidence::name, Evidence::ids}));
    OUGHT(!ided.identity.years.from.has_value());

    const stdfs::path titled = put(root, "Rocky/Rocky.mkv").parent_path();
    put(root, "Rocky/movie.nfo", "<movie><title>Rocky</title></movie>");

    const Recognition yearless = known(titled, on);

    SAME(yearless.certainty, Certainty::low);
    OUGHT(yearless.evidence == (std::vector<Evidence>{Evidence::name, Evidence::nfo}));

    const stdfs::path broken = put(root, "Ronin/Ronin.mkv").parent_path();
    put(root, "Ronin/movie.nfo", "this is not xml <");

    SAME(known(broken, on).certainty, Certainty::low);
}

// --- Plan ----------------------------------------------------------------------------------------

// A loose film in the root gets a folder from the layout, and its companion files (subtitles in
// several languages, NFO, poster, a sample with the same stem) go with it under the new stem. Stems
// are compared ignoring case; a file with a longer stem and no dot or hyphen is not a companion.
TRIAL("Plan: a loose film in the root goes into its own folder with its companions") {
    const stdfs::path root = nooked("twa-plan-luzem");

    put(root, "Heat.1995.1080p.BluRay.x264-GRP.mkv");
    put(root, "Heat.1995.1080p.BluRay.x264-GRP.nfo", heated);
    put(root, "Heat.1995.1080p.BluRay.x264-GRP.en.srt");
    put(root, "heat.1995.1080p.bluray.x264-grp.pl.forced.srt");
    put(root, "Heat.1995.1080p.BluRay.x264-GRP-poster.jpg");
    put(root, "Heat.1995.1080p.BluRay.x264-GRP-sample.mkv");
    put(root, "Heat.1995.1080p.BluRay.x264-GRPS.txt");
    put(root, "readme.txt");

    const Plan made = plan(film(root));

    SAME(froms(made), std::string{"Heat.1995.1080p.BluRay.x264-GRP.mkv"});

    const Placement& one = made.placements.front();

    SAME(slashed(one.to), std::string{"Heat (1995)"});
    SAME(one.standing, Standing::doubtful);
    OUGHT(one.recognition.has_value());
    SAME(told(one.steps), std::string{"made Heat (1995)"
                                      " | Heat.1995.1080p.BluRay.x264-GRP.mkv -> Heat (1995)/Heat (1995).mkv"
                                      " | Heat.1995.1080p.BluRay.x264-GRP-poster.jpg -> Heat (1995)/Heat (1995)-poster.jpg"
                                      " | Heat.1995.1080p.BluRay.x264-GRP-sample.mkv -> Heat (1995)/Heat (1995)-sample.mkv"
                                      " | Heat.1995.1080p.BluRay.x264-GRP.en.srt -> Heat (1995)/Heat (1995).en.srt"
                                      " | Heat.1995.1080p.BluRay.x264-GRP.nfo -> Heat (1995)/Heat (1995).nfo"
                                      " | heat.1995.1080p.bluray.x264-grp.pl.forced.srt -> Heat (1995)/Heat (1995).pl.forced.srt"});
    OUGHT(made.clashes.empty());
}

// A badly named folder with one film goes whole; inside it the video and companions get names from
// the layout, and the steps inside already speak of the new place. A sample with another stem stays
// as it is.
TRIAL("Plan: a badly named folder goes whole, and the names inside change") {
    const stdfs::path root = nooked("twa-plan-katalog");

    put(root, "heat.1995.720p/heat.1995.720p.mkv");
    put(root, "heat.1995.720p/heat.1995.720p.en.srt");
    put(root, "heat.1995.720p/sample.mkv");
    put(root, "heat.1995.720p/poster.jpg");

    const Plan made = plan(film(root));

    SAME(froms(made), std::string{"heat.1995.720p"});

    const Placement& one = made.placements.front();

    SAME(slashed(one.to), std::string{"heat (1995)"});
    SAME(one.standing, Standing::doubtful);
    SAME(told(one.steps), std::string{"heat.1995.720p -> heat (1995)"
                                      " | heat (1995)/heat.1995.720p.mkv -> heat (1995)/heat (1995).mkv"
                                      " | heat (1995)/heat.1995.720p.en.srt -> heat (1995)/heat (1995).en.srt"});
}

// A well-named folder with a badly named video stays; only what is inside changes.
TRIAL("Plan: a good folder stays, and the bad names inside change") {
    const stdfs::path root = nooked("twa-plan-srodek");

    put(root, "Heat (1995)/heat.mkv");
    put(root, "Heat (1995)/heat.pl.srt");

    const Plan made = plan(film(root));

    const Placement& one = made.placements.front();

    SAME(one.standing, Standing::doubtful);
    SAME(told(one.steps), std::string{"Heat (1995)/heat.mkv -> Heat (1995)/Heat (1995).mkv"
                                      " | Heat (1995)/heat.pl.srt -> Heat (1995)/Heat (1995).pl.srt"});
    OUGHT(made.clashes.empty());
}

// A folder with two films is a bag: each film goes separately into its own folder, and the trailer
// of one of them goes with it.
TRIAL("Plan: a bag with two films splits into two folders") {
    const stdfs::path root = nooked("twa-plan-worek");

    put(root, "Kolekcja/Alien.1979.mkv");
    put(root, "Kolekcja/Alien.1979-trailer.mkv");
    put(root, "Kolekcja/Aliens.1986.mkv");

    const Plan made = plan(film(root));

    SAME(froms(made), std::string{"Kolekcja/Alien.1979.mkv | Kolekcja/Aliens.1986.mkv"});

    SAME(told(at(made, "Kolekcja/Alien.1979.mkv")->steps),
         std::string{"made Alien (1979)"
                     " | Kolekcja/Alien.1979.mkv -> Alien (1979)/Alien (1979).mkv"
                     " | Kolekcja/Alien.1979-trailer.mkv -> Alien (1979)/Alien (1979)-trailer.mkv"});
    SAME(told(at(made, "Kolekcja/Aliens.1986.mkv")->steps),
         std::string{"made Aliens (1986)"
                     " | Kolekcja/Aliens.1986.mkv -> Aliens (1986)/Aliens (1986).mkv"});
    SAME(at(made, "Kolekcja/Aliens.1986.mkv")->standing, Standing::doubtful);
    OUGHT(made.clashes.empty());
}

// A film with a shorter stem does not take another film for its companion. A film in a bag that
// already lies where the layout wants it is tidy. A film whose folder is the bag it lies in makes no
// folder and does not clash with itself; it only changes its name.
TRIAL("Plan: in a bag a film does not take another along, in its own folder it is only renamed") {
    const stdfs::path root = nooked("twa-plan-worek-trzon");

    put(root, "Sylwester/Rocky.mkv");
    put(root, "Sylwester/Rocky.II.1979.mkv");
    put(root, "Rocky (1976)/Rocky (1976).mkv");
    put(root, "Rocky (1976)/Rocky.III.1982.mkv");
    put(root, "Heat (1995)/Heat.1995.720p.mkv");
    put(root, "Heat (1995)/Alien.1979.mkv");

    const Plan made = plan(film(root));

    SAME(told(at(made, "Sylwester/Rocky.mkv")->steps), std::string{"made Rocky | Sylwester/Rocky.mkv -> Rocky/Rocky.mkv"});
    SAME(at(made, "Rocky (1976)/Rocky (1976).mkv")->standing, Standing::doubtful);
    OUGHT(at(made, "Rocky (1976)/Rocky (1976).mkv")->steps.empty());
    SAME(told(at(made, "Heat (1995)/Heat.1995.720p.mkv")->steps),
         std::string{"Heat (1995)/Heat.1995.720p.mkv -> Heat (1995)/Heat (1995).mkv"});
    SAME(at(made, "Heat (1995)/Heat.1995.720p.mkv")->standing, Standing::doubtful);
    OUGHT(made.clashes.empty());
}

// A film in its place is in the plan with empty steps, so that it shows it was looked at; so is a
// series in its place. Without approval neither is tidy: the name only proposes, so both wait for
// the person. A folder without a film and without an NFO is an unknown thing: it is in the plan,
// without recognition and without steps. Hidden files (`.twa`) and loose files that are not films do
// not concern the plan.
TRIAL("Plan: a film and a series in place without steps, a foreign folder unknown") {
    const stdfs::path root = nooked("twa-plan-porzadek");

    put(root, "Rocky (1976)/Rocky (1976).mkv");
    put(root, "Rocky (1976)/Rocky (1976).nfo", "<movie><title>Rocky</title><year>1976</year></movie>");
    put(root, "Show (2001)/Season 01/Show S01E01.mkv");
    put(root, "Notatki/lista.txt");
    put(root, ".twa/library.json", "{}");
    put(root, "okładka.jpg");

    const Plan made = plan(film(root));

    SAME(froms(made), std::string{"Notatki | Rocky (1976) | Show (2001)"});

    const Placement* show = at(made, "Show (2001)");

    SAME(show->standing, Standing::doubtful);
    OUGHT(show->steps.empty());
    SAME(show->parts.size(), std::size_t{1});

    const Placement* notes = at(made, "Notatki");

    SAME(notes->standing, Standing::unknown);
    OUGHT(!notes->recognition.has_value());
    OUGHT(notes->steps.empty());

    const Placement* rocky = at(made, "Rocky (1976)");

    SAME(rocky->standing, Standing::doubtful);
    OUGHT(rocky->steps.empty());
    SAME(slashed(rocky->to), std::string{"Rocky (1976)"});
    OUGHT(made.clashes.empty());
}

// A film known only by a bare title has no year in its target, so its name equals the target only
// because the target was made from it. That is not order: the film is to confirm, and tidying asks
// the sources about it.
TRIAL("Plan: a film with a bare title and nothing to do is to confirm, not in order") {
    const stdfs::path root = nooked("twa-plan-goly-tytul");

    put(root, "Heat/Heat.mkv");

    // The plan is kept: the item points into it.
    const Plan made = plan(film(root));
    const Placement* heat = at(made, "Heat");

    OUGHT(heat != nullptr);
    SAME(heat->standing, Standing::doubtful);
    OUGHT(heat->steps.empty());
}

// Two copies of one film for one target do not take it from each other: of one quality, the first
// by name goes there, and the other one faces it as another version, waiting for an answer. A copy
// in a folder, which cannot stand beside another, is a clash of its own, which knows the target and
// that one source. A remake with another year is another target, with no clash.
TRIAL("Plan: two copies for one target, the other one faces the first, a remake is another target") {
    const stdfs::path root = nooked("twa-plan-kolizja");

    put(root, "Heat.1995.720p.mkv");
    put(root, "Heat.1995.1080p.mkv");
    put(root, "Rocky.1976.mkv");
    put(root, "Rocky.1976.x/Rocky.1976.x.mkv");
    put(root, "Suspiria.1977.mkv");
    put(root, "Suspiria.2018.mkv");

    const Plan made = plan(film(root));

    SAME(made.clashes.size(), std::size_t{1});
    SAME(slashed(made.clashes.front().at), std::string{"Rocky (1976)"});
    SAME(made.clashes.front().from.size(), std::size_t{1});
    SAME(slashed(made.clashes.front().from.front()), std::string{"Rocky.1976.x"});

    SAME(at(made, "Heat.1995.1080p.mkv")->standing, Standing::doubtful);
    OUGHT(!at(made, "Heat.1995.1080p.mkv")->rival.has_value());
    SAME(at(made, "Heat.1995.720p.mkv")->standing, Standing::doubtful);
    SAME(slashed(*at(made, "Heat.1995.720p.mkv")->rival), std::string{"Heat (1995)/Heat (1995).mkv"});
    SAME(at(made, "Rocky.1976.mkv")->standing, Standing::doubtful);
    SAME(at(made, "Rocky.1976.x")->standing, Standing::clashing);
    SAME(at(made, "Suspiria.1977.mkv")->standing, Standing::doubtful);
    SAME(at(made, "Suspiria.2018.mkv")->standing, Standing::doubtful);
}

// A target taken by something else: a loose film whose folder already exists, and a folder whose new
// name is taken, each alone and both together. A film standing there in its place keeps no steps, and only
// the newcomers clash. A foreign folder is taken even though it has no file of that name, since two
// films in one folder are a bag.
TRIAL("Plan: a taken target is a clash of the newcomers, not of the host") {
    const auto clashed = [](const Plan& made) {
        std::vector<std::string> these;

        for (const Clash& one : made.clashes)
            for (const stdfs::path& from : one.from) these.push_back(slashed(one.at) + " <- " + slashed(from));

        return these;
    };

    const stdfs::path loose = nooked("twa-plan-zajete-luzem");

    put(loose, "Heat (1995)/Heat (1995).mkv");
    put(loose, "Heat.1995.2160p.mkv");

    const Plan one = plan(film(loose));

    SAME(at(one, "Heat (1995)")->standing, Standing::doubtful);
    OUGHT(at(one, "Heat (1995)")->steps.empty());
    SAME(at(one, "Heat.1995.2160p.mkv")->standing, Standing::clashing);
    OUGHT(clashed(one) == std::vector<std::string>{"Heat (1995) <- Heat.1995.2160p.mkv"});

    const stdfs::path boxed = nooked("twa-plan-zajete-katalog");

    put(boxed, "Heat (1995)/Heat (1995).mkv");
    put(boxed, "Heat.1995.DVDRip/Heat.1995.DVDRip.avi");

    const Plan two = plan(film(boxed));

    SAME(at(two, "Heat (1995)")->standing, Standing::doubtful);
    OUGHT(at(two, "Heat (1995)")->steps.empty());
    SAME(at(two, "Heat.1995.DVDRip")->standing, Standing::clashing);
    OUGHT(clashed(two) == std::vector<std::string>{"Heat (1995) <- Heat.1995.DVDRip"});

    const stdfs::path both = nooked("twa-plan-zajete-oba");

    put(both, "Heat (1995)/Heat (1995).mkv");
    put(both, "Heat.1995.2160p.mkv");
    put(both, "Heat.1995.DVDRip/Heat.1995.DVDRip.avi");

    OUGHT(clashed(plan(film(both))) ==
          (std::vector<std::string>{"Heat (1995) <- Heat.1995.2160p.mkv", "Heat (1995) <- Heat.1995.DVDRip"}));

    const stdfs::path other = nooked("twa-plan-zajete-inne");

    put(other, "Heat (1995)/Heat (1995).avi");
    put(other, "Heat.1995.2160p.mkv");

    OUGHT(clashed(plan(film(other))) == std::vector<std::string>{"Heat (1995) <- Heat.1995.2160p.mkv"});
}

// A film the library holds twice byte for byte: the copy in order stays, the other goes to the
// trash after a tick, and the two no longer clash over one target. Films of one size with other
// bytes are no copies, and stubs below a mebibyte are never taken for copies.
TRIAL("Plan: a byte-for-byte copy of a film waits for a tick to go to the trash, not for a clash") {
    const stdfs::path root = nooked("twa-plan-kopia");

    const std::string heat(1u << 20, 'h');

    put(root, "Heat (1995)/Heat (1995).mkv", heat);
    put(root, "heat.1995.mkv", heat);
    put(root, "Alien (1979)/Alien (1979).mkv", std::string(1u << 20, 'a'));
    put(root, "Aliens (1986)/Aliens (1986).mkv", std::string(1u << 20, 'b'));
    put(root, "Rocky (1976)/Rocky (1976).mkv", "zaslepka");
    put(root, "Rocky II (1979)/Rocky II (1979).mkv", "zaslepka");

    const Plan made = plan(film(root));

    const Placement* copy = at(made, "heat.1995.mkv");

    OUGHT(copy != nullptr);
    SAME(copy->standing, Standing::doubtful);
    OUGHT(copy->twin == std::optional<stdfs::path>{pathed("Heat (1995)/Heat (1995).mkv")});
    SAME(told(copy->steps), std::string{"trash heat.1995.mkv"});
    OUGHT(!at(made, "Heat (1995)")->twin.has_value());
    SAME(at(made, "Heat (1995)")->standing, Standing::doubtful);
    OUGHT(at(made, "Heat (1995)")->steps.empty());
    OUGHT(made.clashes.empty());

    for (const char* other : {"Alien (1979)", "Aliens (1986)", "Rocky (1976)", "Rocky II (1979)"})
        OUGHT(!at(made, other)->twin.has_value());

    // A film with two versions is no copy of a film on two discs that are both its first version:
    // its second version has no copy anywhere, so nothing of it goes to the trash.
    const stdfs::path versions = nooked("twa-plan-kopia-wersje");

    put(versions, "Heat (1995)/Heat (1995) - part1.mkv", heat);
    put(versions, "Heat (1995)/Heat (1995) - part2.mkv", heat);
    put(versions, "Heat.1995.Wersje/Heat (1995).mkv", heat);
    put(versions, "Heat.1995.Wersje/Heat (1995) - 4K.mkv", std::string(1u << 20, 'k'));

    const Plan twice = plan(film(versions));

    OUGHT(at(twice, "Heat.1995.Wersje") != nullptr && !at(twice, "Heat.1995.Wersje")->twin.has_value());
}

// A film whose folder already stands with another version of it, other bytes: no clash but an item
// to confirm, set to join beside the old video under a label, its subtitle following; the answer
// "in its place" sends the old video to the trash first.
TRIAL("Plan: another version of a film whose folder stands waits for an answer, not for a clash") {
    const stdfs::path root = nooked("twa-plan-wersja");

    put(root, "Heat (1995)/Heat (1995).mkv", std::string(1u << 20, 'h'));
    put(root, "Heat (1995).mkv", std::string(1u << 20, 'k'));
    put(root, "Heat (1995).en.srt", "napisy");

    const Plan made = plan(film(root));

    const Placement* other = at(made, "Heat (1995).mkv");

    OUGHT(other != nullptr);
    SAME(other->standing, Standing::doubtful);
    OUGHT(other->rival == std::optional<stdfs::path>{pathed("Heat (1995)/Heat (1995).mkv")});
    OUGHT(!other->twin.has_value());
    SAME(told(other->steps), std::string{"Heat (1995).mkv -> Heat (1995)/Heat (1995) - 2.mkv"
                                         " | Heat (1995).en.srt -> Heat (1995)/Heat (1995) - 2.en.srt"});
    OUGHT(made.clashes.empty());

    const std::size_t which = static_cast<std::size_t>(other - made.placements.data());
    const Plan replaced = rivaled(made, which, Rivalry::replace).get();
    const Placement& instead = replaced.placements[which];

    SAME(instead.standing, Standing::doubtful);
    SAME(told(instead.steps), std::string{"trash Heat (1995)/Heat (1995).mkv"
                                          " | Heat (1995).mkv -> Heat (1995)/Heat (1995).mkv"
                                          " | Heat (1995).en.srt -> Heat (1995)/Heat (1995).en.srt"});
    OUGHT(replaced.clashes.empty());
}

// Keep both with the names the person gave: the new version under its own name, its subtitle
// following, and the old one renamed first together with the files named after it, so that the new
// one may even take the old name; the plan clashes with nothing.
TRIAL("Plan: another version under given names, the old one renamed first with its companions") {
    const stdfs::path root = nooked("twa-plan-wersja-nazwy");

    put(root, "Heat (1995)/Heat (1995).mkv", std::string(1u << 20, 'h'));
    put(root, "Heat (1995)/Heat (1995).pl.srt", "stare napisy");
    put(root, "Heat (1995).mkv", std::string(1u << 20, 'k'));
    put(root, "Heat (1995).en.srt", "napisy");

    const Plan made = plan(film(root));
    const Placement* other = at(made, "Heat (1995).mkv");

    OUGHT(other != nullptr);
    SAME(other->suggested, pathed("Heat (1995)/Heat (1995) - 2.mkv"));

    const std::size_t which = static_cast<std::size_t>(other - made.placements.data());

    const Plan named = rivaled(made, which, Rivalry::version, "Heat (1995) - Lepsza.mkv", "Heat (1995) - Stara.mkv").get();

    SAME(told(named.placements[which].steps), std::string{"Heat (1995)/Heat (1995).mkv -> Heat (1995)/Heat (1995) - Stara.mkv"
                                                          " | Heat (1995)/Heat (1995).pl.srt -> Heat (1995)/Heat (1995) - Stara.pl.srt"
                                                          " | Heat (1995).mkv -> Heat (1995)/Heat (1995) - Lepsza.mkv"
                                                          " | Heat (1995).en.srt -> Heat (1995)/Heat (1995) - Lepsza.en.srt"});
    OUGHT(named.clashes.empty());

    // The new one takes the old name, the old one goes aside: no clash either.
    const Plan swapped = rivaled(made, which, Rivalry::version, "Heat (1995).mkv", "Heat (1995) - 1080p.mkv").get();

    SAME(told(swapped.placements[which].steps), std::string{"Heat (1995)/Heat (1995).mkv -> Heat (1995)/Heat (1995) - 1080p.mkv"
                                                            " | Heat (1995)/Heat (1995).pl.srt -> Heat (1995)/Heat (1995) - 1080p.pl.srt"
                                                            " | Heat (1995).mkv -> Heat (1995)/Heat (1995).mkv"
                                                            " | Heat (1995).en.srt -> Heat (1995)/Heat (1995).en.srt"});
    OUGHT(swapped.clashes.empty());
}

// A change of case alone is not a clash. On a case-insensitive file system (Windows, macOS)
// `Heat (1995)` already "exists", since it is the same folder; `equivalent` decides, not the text. On
// Linux the target simply does not exist.
TRIAL("Plan: a change of case alone is not a clash") {
    const stdfs::path root = nooked("twa-plan-wielkosc");

    put(root, "heat (1995)/heat (1995).mkv");
    put(root, "heat (1995)/heat (1995).nfo", "<movie><title>Heat</title><year>1995</year></movie>");

    const Plan made = plan(film(root));
    const Placement* one = at(made, "heat (1995)");

    OUGHT(one != nullptr);
    SAME(one->standing, Standing::doubtful);
    SAME(told(one->steps), std::string{"heat (1995) -> Heat (1995)"
                                       " | Heat (1995)/heat (1995).mkv -> Heat (1995)/Heat (1995).mkv"
                                       " | Heat (1995)/heat (1995).nfo -> Heat (1995)/Heat (1995).nfo"});
    OUGHT(made.clashes.empty());
}

// A link in the root is not a film of the library, so the plan leaves it alone. Where the system does
// not allow making a link (Windows without the privilege), the trial has nothing to check.
TRIAL("Plan: a link in the root is skipped") {
    const stdfs::path root = nooked("twa-plan-dowiazanie");
    const stdfs::path away = nooked("twa-plan-dowiazanie-cel");

    put(away, "Heat.1995.mkv");

    std::error_code why;

    stdfs::create_symlink(away / "Heat.1995.mkv", root / "Heat.1995.mkv", why);

    if (why) return;

    OUGHT(plan(film(root)).placements.empty());
}

// A change inside whose target is taken: two files in one folder want the same name.
TRIAL("Plan: a taken name inside a folder is a clash") {
    const stdfs::path root = nooked("twa-plan-srodek-zajety");

    put(root, "Heat (1995)/heat.mkv");
    put(root, "Heat (1995)/Heat (1995).pl.srt");
    put(root, "Heat (1995)/heat.pl.srt");

    const Plan made = plan(film(root));

    SAME(at(made, "Heat (1995)")->standing, Standing::clashing);
    SAME(made.clashes.size(), std::size_t{1});
}

// The plan writes nothing: the survey of the tree before and after is the same, change times included.
TRIAL("Plan: writes nothing") {
    const stdfs::path root = nooked("twa-plan-nic");

    put(root, "Heat.1995.1080p.mkv");
    put(root, "Heat.1995.1080p.en.srt");
    put(root, "heat.1995.720p/heat.1995.720p.mkv");
    put(root, "Kolekcja/Alien.1979.mkv");
    put(root, "Kolekcja/Aliens.1986.mkv");
    put(root, "Notatki/lista.txt");

    const auto before = scanned(root);

    const Plan made = plan(film(root));

    OUGHT(!made.placements.empty());
    SAME(differed(before, scanned(root)), std::string{});
    SAME(made.library.root, root);
}

// The plan follows the library's layout: the same mess under the Plex and Kodi layouts gives those
// layouts' names.
TRIAL("Plan: names follow the library's layout") {
    const stdfs::path root = nooked("twa-plan-uklad");

    put(root, "Heat.1995.1080p.mkv");

    for (const Layout layout : {Layout::jellyfin, Layout::plex, Layout::kodi, Layout::emby, Layout::neutral}) {
        const Library on = film(root, layout);
        const Plan made = plan(on);
        const Placement& one = made.placements.front();

        SAME(one.to, placed(one.recognition->identity, on));
        SAME(slashed(std::get<Moved>(one.steps.back()).to),
             slashed(one.to / pathed(named(one.recognition->identity, on, ".mkv"))));
    }
}

// A root with three hundred loose films, each with subtitles: each film gets its own, and the folder
// is read once rather than once per film to find the companions, which would be a square number of
// reads.
TRIAL("Plan: three hundred loose films, each with its own subtitles") {
    const stdfs::path root = nooked("twa-plan-trzysta");

    for (int at = 0; at < 300; ++at) {
        const std::string name = "Film" + std::to_string(at) + ".1990";

        put(root, name + ".mkv");
        put(root, name + ".pl.srt");
    }

    const Plan made = plan(film(root));

    SAME(made.placements.size(), std::size_t{300});

    SAME(told(at(made, "Film7.1990.mkv")->steps),
         std::string{"made Film7 (1990) | Film7.1990.mkv -> Film7 (1990)/Film7 (1990).mkv"
                     " | Film7.1990.pl.srt -> Film7 (1990)/Film7 (1990).pl.srt"});

    for (const Placement& one : made.placements) SAME(one.steps.size(), std::size_t{3});
}

// Companions go in the order of their names, not of their lowercased names: `PL` comes before `en`,
// since a capital letter has a smaller byte.
TRIAL("Plan: companions in name order, not in lowercase order") {
    const stdfs::path root = nooked("twa-plan-porzadek-nazw");

    put(root, "Heat (1995).mkv");
    put(root, "Heat (1995).en.srt");
    put(root, "Heat (1995).PL.srt");

    const Plan made = plan(film(root));

    SAME(told(made.placements.front().steps),
         std::string{"made Heat (1995) | Heat (1995).mkv -> Heat (1995)/Heat (1995).mkv"
                     " | Heat (1995).PL.srt -> Heat (1995)/Heat (1995).PL.srt"
                     " | Heat (1995).en.srt -> Heat (1995)/Heat (1995).en.srt"});
}

// --- Unicode and id markers ----------------------------------------------------------------------

// Companions are recognized by a name key that ignores Unicode case and normalization form:
// subtitles `żywot…` next to `Żywot…`, "Amélie" decomposed (as macOS gives it) next to the composed
// one, Hangul decomposed into jamo next to syllables, and combining marks in another order (a dot
// below and an accent above a letter, an accent and ypogegrammeni) are all the same set. The rest of
// the name starts after the companion's stem, even if that stem has a different length in bytes
// than the video's stem.
TRIAL("Plan: companions ignore Unicode case and normalization form") {
    const stdfs::path root = nooked("twa-plan-unicode");

    put(root, "Żywot.Briana.1979.mkv");
    put(root, "żywot.briana.1979.pl.srt");
    put(root, "Ame\xCC\x81lie.2001.mkv");
    put(root, "Am\xC3\xA9lie.2001.en.srt");
    put(root, "\xED\x95\x9C\xEA\xB5\xAD.2002.mkv");
    put(root, "\xE1\x84\x92\xE1\x85\xA1\xE1\x86\xAB\xE1\x84\x80\xE1\x85\xAE\xE1\x86\xA8.2002.ko.srt");
    put(root, "Za\xCC\x81\xCC\xA3.2003.mkv");
    put(root, "Za\xCC\xA3\xCC\x81.2003.pl.srt");
    put(root, "Zb\xCC\xA3.2003.de.srt");
    put(root, "\xCE\x92\xCE\xB1\xCD\x85\xCC\x81.2004.mkv");
    put(root, "\xCE\x92\xCE\xB1\xCC\x81\xCD\x85.2004.el.srt");

    const Plan made = plan(film(root));

    SAME(told(at(made, "Żywot.Briana.1979.mkv")->steps),
         std::string{"made Żywot Briana (1979) | Żywot.Briana.1979.mkv -> Żywot Briana (1979)/Żywot Briana (1979).mkv"
                     " | żywot.briana.1979.pl.srt -> Żywot Briana (1979)/Żywot Briana (1979).pl.srt"});
    SAME(told(at(made, "Ame\xCC\x81lie.2001.mkv")->steps),
         std::string{"made Ame\xCC\x81lie (2001) | Ame\xCC\x81lie.2001.mkv -> Ame\xCC\x81lie (2001)/Ame\xCC\x81lie (2001).mkv"
                     " | Am\xC3\xA9lie.2001.en.srt -> Ame\xCC\x81lie (2001)/Ame\xCC\x81lie (2001).en.srt"});
    SAME(told(at(made, "\xED\x95\x9C\xEA\xB5\xAD.2002.mkv")->steps).find(".2002.ko.srt -> \xED\x95\x9C\xEA\xB5\xAD (2002)/"
                                                                       "\xED\x95\x9C\xEA\xB5\xAD (2002).ko.srt") != std::string::npos,
         true);
    SAME(told(at(made, "Za\xCC\x81\xCC\xA3.2003.mkv")->steps),
         std::string{"made Za\xCC\x81\xCC\xA3 (2003) | Za\xCC\x81\xCC\xA3.2003.mkv -> Za\xCC\x81\xCC\xA3 (2003)/Za\xCC\x81\xCC\xA3 (2003).mkv"
                     " | Za\xCC\xA3\xCC\x81.2003.pl.srt -> Za\xCC\x81\xCC\xA3 (2003)/Za\xCC\x81\xCC\xA3 (2003).pl.srt"});

    // Ypogegrammeni is a combining mark, while its lowercase form is a base: the key sorts combining
    // marks before folding case, so both orders of the accents give one stem.
    OUGHT(told(at(made, "\xCE\x92\xCE\xB1\xCD\x85\xCC\x81.2004.mkv")->steps).find(".2004.el.srt") != std::string::npos);
}

// A character outside the combining class ranges is a base, even right after a range: "а"
// (Cyrillic) after a combining mark does not jump over it when sorting, so `Fͅа` and `Fаͅ` are two
// different stems.
TRIAL("Plan: a letter past a combining class range is not a combining mark") {
    const stdfs::path root = nooked("twa-plan-klasy");

    put(root, "F\xCD\x85\xD0\xB0.1990.mkv");
    put(root, "F\xCD\x85\xD0\xB0.1990.pl.srt");
    put(root, "F\xD0\xB0\xCD\x85.1990.en.srt");

    const std::string steps = told(at(plan(film(root)), "F\xCD\x85\xD0\xB0.1990.mkv")->steps);

    OUGHT(steps.find("F\xCD\x85\xD0\xB0.1990.pl.srt ->") != std::string::npos);
    OUGHT(steps.find("F\xD0\xB0\xCD\x85") == std::string::npos);
}

#ifndef _WIN32

// A name that is not UTF-8 (on Linux, any bytes) has its key byte for byte: its companion is the one
// with the same bytes, not any other "unreadable" one.
TRIAL("Plan: names outside UTF-8 do not merge into one") {
    const stdfs::path root = nooked("twa-plan-bajty");

    put(root, "Film\xFF.1999.mkv");
    put(root, "Film\xFF.1999.pl.srt");
    put(root, "Film\xFE.1999.en.srt");
    put(root, "Kino\xC3(.1999.mkv");
    put(root, "Kino\xC3(.1999.pl.srt");
    put(root, "Kino\xC3\xA8.1999.en.srt");

    const Plan made = plan(film(root));
    const std::string steps = told(at(made, "Film\xFF.1999.mkv")->steps);

    OUGHT(steps.find("Film\xFF.1999.pl.srt ->") != std::string::npos);
    OUGHT(steps.find("Film\xFE") == std::string::npos);

    // A lead byte without a continuation byte (`\xC3(`) is not "è", even if the bits could be put
    // together that way.
    const std::string kino = told(at(made, "Kino\xC3(.1999.mkv")->steps);

    OUGHT(kino.find("Kino\xC3(.1999.pl.srt ->") != std::string::npos);
    OUGHT(kino.find("Kino\xC3\xA8") == std::string::npos);
}

#endif

// Two targets differing only in case or Unicode form are one place on Windows and macOS, and a
// library is often shared with them over the network, so they are one place on Linux too: two
// copies of one film meet there as versions, the second facing the first, and a folder, which
// cannot stand beside another copy, clashes.
TRIAL("Plan: targets differing only in case are one place") {
    const stdfs::path root = nooked("twa-plan-kolizja-wielkosc");

    put(root, "heat.1995.720p.mkv");
    put(root, "Heat.1995.1080p.mkv");
    put(root, "Ame\xCC\x81lie.2001.mkv");
    put(root, "Am\xC3\xA9lie.2001.DVDRip/Am\xC3\xA9lie.2001.DVDRip.avi");

    const Plan made = plan(film(root));

    SAME(made.clashes.size(), std::size_t{1});
    OUGHT(!at(made, "Heat.1995.1080p.mkv")->rival.has_value());
    SAME(at(made, "heat.1995.720p.mkv")->standing, Standing::doubtful);
    SAME(slashed(*at(made, "heat.1995.720p.mkv")->rival), std::string{"Heat (1995)/Heat (1995).mkv"});
    SAME(at(made, "Ame\xCC\x81lie.2001.mkv")->standing, Standing::doubtful);
    SAME(at(made, "Am\xC3\xA9lie.2001.DVDRip")->standing, Standing::clashing);
}

// Id markers for Plex and Jellyfin stay in the name from the layout: the folder and the video carry
// their own, while foreign brackets (`[1080p]`) fall away. A folder that already has the layout name
// and a marker is tidy; it does not wait for a rename that would lose the id.
TRIAL("Plan: Plex and Jellyfin id markers stay in the name") {
    const stdfs::path root = nooked("twa-plan-znaczniki");

    put(root, "heat.1995 [tmdbid-949] [1080p]/heat.mkv");
    put(root, "heat.1995 [tmdbid-949] [1080p]/heat.nfo", heated);
    put(root, "Alien (1979) {tmdb-348}/Alien (1979) {tmdb-348}.mkv");
    put(root, "Alien (1979) {tmdb-348}/Alien (1979) {tmdb-348}.pl.srt");
    put(root, "Rocky.1976.{edition-Director's Cut}.{imdb-tt0075148}.mkv");
    put(root, "Rocky.1976.{edition-Director's Cut}.{imdb-tt0075148}.en.srt");

    const Plan made = plan(film(root));

    const Placement* heat = at(made, "heat.1995 [tmdbid-949] [1080p]");

    SAME(slashed(heat->to), std::string{"Heat (1995) [tmdbid-949]"});
    SAME(told(heat->steps), std::string{"heat.1995 [tmdbid-949] [1080p] -> Heat (1995) [tmdbid-949]"
                                        " | Heat (1995) [tmdbid-949]/heat.mkv -> Heat (1995) [tmdbid-949]/Heat (1995).mkv"
                                        " | Heat (1995) [tmdbid-949]/heat.nfo -> Heat (1995) [tmdbid-949]/Heat (1995).nfo"});

    const Placement* alien = at(made, "Alien (1979) {tmdb-348}");

    SAME(alien->standing, Standing::doubtful);
    OUGHT(alien->steps.empty());
    OUGHT(alien->steps.empty());

    // A Plex edition is a version label: in the Jellyfin layout it goes after a hyphen, behind the id.
    SAME(told(at(made, "Rocky.1976.{edition-Director's Cut}.{imdb-tt0075148}.mkv")->steps),
         std::string{"made Rocky (1976)"
                     " | Rocky.1976.{edition-Director's Cut}.{imdb-tt0075148}.mkv -> Rocky (1976)/Rocky (1976) {imdb-tt0075148} - Director's Cut.mkv"
                     " | Rocky.1976.{edition-Director's Cut}.{imdb-tt0075148}.en.srt -> Rocky (1976)/Rocky (1976) {imdb-tt0075148} - Director's Cut.en.srt"});
}

// --- Versions, parts and extras ------------------------------------------------------------------

namespace {

// The targets of all clashes of the plan, separated by " | ".
std::string clashes_of(const Plan& one) {
    std::string made;

    for (const Clash& each : one.clashes) made += (made.empty() ? "" : " | ") + slashed(each.at);

    return made;
}

}

// Versions in one folder are one film, not a bag: a labeled version reads as the same film and must
// not aim at a taken file and clash. A folder with versions, a part with subtitles, a suffixed
// trailer and extras in subfolders, named as Jellyfin wants, is tidy.
TRIAL("Plan: versions in a Jellyfin folder are one tidy film") {
    const stdfs::path root = nooked("twa-plan-wersje");

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Heat (1995)/Heat (1995) - Director's Cut.mkv");
    put(root, "Heat (1995)/Heat (1995) - Director's Cut.pl.srt");
    put(root, "Heat (1995)/Heat (1995) - 2160p.mkv");
    put(root, "Heat (1995)/Heat (1995)-trailer.mkv");
    put(root, "Heat (1995)/Trailers/Teaser.mkv");
    put(root, "Heat (1995)/Featurettes/Making of.mkv");
    put(root, "Heat (1995)/Making of-behindthescenes.mkv");

    const Plan made = plan(film(root));

    SAME(froms(made), std::string{"Heat (1995)"});
    SAME(at(made, "Heat (1995)")->standing, Standing::doubtful);
    OUGHT(at(made, "Heat (1995)")->steps.empty());
    OUGHT(made.clashes.empty());
}

// A label passes between notations: in Plex `{edition-…}` before the extension, elsewhere after a
// hyphen; companions follow their own version, not the main one, even though they also start with
// the main one's name.
TRIAL("Plan: the version label follows the layout, companions follow their version") {
    const stdfs::path root = nooked("twa-plan-wydania");

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Heat (1995)/Heat (1995).pl.srt");
    put(root, "Heat (1995)/Heat (1995) - Director's Cut.mkv");
    put(root, "Heat (1995)/Heat (1995) - Director's Cut.pl.srt");

    const Plan plex = plan(film(root, Layout::plex));

    SAME(told(at(plex, "Heat (1995)")->steps),
         std::string{"Heat (1995)/Heat (1995) - Director's Cut.mkv -> Heat (1995)/Heat (1995) {edition-Director's Cut}.mkv"
                     " | Heat (1995)/Heat (1995) - Director's Cut.pl.srt -> Heat (1995)/Heat (1995) {edition-Director's Cut}.pl.srt"});

    const stdfs::path back = nooked("twa-plan-wydania-plex");

    put(back, "Heat (1995)/Heat (1995).mkv");
    put(back, "Heat (1995)/Heat (1995) {edition-Director's Cut}.mkv");

    SAME(told(at(plan(film(back)), "Heat (1995)")->steps),
         std::string{"Heat (1995)/Heat (1995) {edition-Director's Cut}.mkv -> Heat (1995)/Heat (1995) - Director's Cut.mkv"});

    OUGHT(plan(film(back, Layout::plex)).placements.front().steps.empty());
}

// A resolution is not a Plex edition: Plex takes "Heat (1995) - 1080p.mkv" as another version of
// the same film, so the label stays after a hyphen in Plex too, and an earlier {edition-1080p} goes
// back to it; an edition proper still becomes {edition-...}.
TRIAL("Plan: in Plex a resolution stays a version, not an edition") {
    const stdfs::path root = nooked("twa-plan-plex-rozdzielczosc");

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Heat (1995)/Heat (1995) - 1080p.mkv");
    put(root, "Heat (1995)/Heat (1995) - 2.mkv");

    OUGHT(plan(film(root, Layout::plex)).placements.front().steps.empty());

    const stdfs::path back = nooked("twa-plan-plex-rozdzielczosc-wstecz");

    put(back, "Heat (1995)/Heat (1995).mkv");
    put(back, "Heat (1995)/Heat (1995) {edition-2160p}.mkv");

    SAME(told(at(plan(film(back, Layout::plex)), "Heat (1995)")->steps),
         std::string{"Heat (1995)/Heat (1995) {edition-2160p}.mkv -> Heat (1995)/Heat (1995) - 2160p.mkv"});

    // A source tag is a version too; a cut named by a tag (Extended) is an edition.
    const stdfs::path tags = nooked("twa-plan-plex-znaczniki");

    put(tags, "Heat (1995)/Heat (1995).mkv");
    put(tags, "Heat (1995)/Heat (1995) - BluRay.mkv");
    put(tags, "Heat (1995)/Heat (1995) - Extended.mkv");

    SAME(told(at(plan(film(tags, Layout::plex)), "Heat (1995)")->steps),
         std::string{"Heat (1995)/Heat (1995) - Extended.mkv -> Heat (1995)/Heat (1995) {edition-Extended}.mkv"});
}

// Tidying cleans the name of the only version of a film: what a site or a copy left after the
// hyphen goes, with the companions; a label that says what the version is stays, in English or in
// another language of twa, and so does every label among several versions, which tells them apart.
// The parts of one version lose the noise too, and keep their numbers; a Plex edition stays.
TRIAL("Plan: the only version loses a label that names nothing, a telling one stays") {
    const stdfs::path root = nooked("twa-plan-etykiety");

    put(root, "Diabeł ubiera się u Prady 2 (2026)/Diabeł ubiera się u Prady 2 (2026) - Bajeczki24, oglądaj za darmo_2026-10-29_14-37-55-copy.mp4");
    put(root, "Diabeł ubiera się u Prady 2 (2026)/Diabeł ubiera się u Prady 2 (2026) - Bajeczki24, oglądaj za darmo_2026-10-29_14-37-55-copy.pl.srt");
    put(root, "Heat (1995)/Heat (1995) - 1080p.mkv");
    put(root, "Alien (1979)/Alien (1979) - Wersja reżyserska.mkv");
    put(root, "Ronin (1998)/Ronin (1998) - 2009 Remaster.mkv");
    put(root, "Dune (2021)/Dune (2021) - kopia.mkv");
    put(root, "Dune (2021)/Dune (2021) - 2160p.mkv");
    put(root, "Potop (1974)/Potop (1974) - kopia - cd1.mkv");
    put(root, "Potop (1974)/Potop (1974) - kopia - cd2.mkv");

    const Plan made = plan(film(root));

    SAME(told(at(made, "Diabeł ubiera się u Prady 2 (2026)")->steps),
         std::string{"Diabeł ubiera się u Prady 2 (2026)/Diabeł ubiera się u Prady 2 (2026) - Bajeczki24, oglądaj za darmo_2026-10-29_14-37-55-copy.mp4"
                     " -> Diabeł ubiera się u Prady 2 (2026)/Diabeł ubiera się u Prady 2 (2026).mp4"
                     " | Diabeł ubiera się u Prady 2 (2026)/Diabeł ubiera się u Prady 2 (2026) - Bajeczki24, oglądaj za darmo_2026-10-29_14-37-55-copy.pl.srt"
                     " -> Diabeł ubiera się u Prady 2 (2026)/Diabeł ubiera się u Prady 2 (2026).pl.srt"});
    OUGHT(at(made, "Heat (1995)")->steps.empty());
    OUGHT(at(made, "Alien (1979)")->steps.empty());
    OUGHT(at(made, "Ronin (1998)")->steps.empty());
    OUGHT(at(made, "Dune (2021)")->steps.empty());
    SAME(told(at(made, "Potop (1974)")->steps),
         std::string{"Potop (1974)/Potop (1974) - kopia - cd1.mkv -> Potop (1974)/Potop (1974) - part1.mkv"
                     " | Potop (1974)/Potop (1974) - kopia - cd2.mkv -> Potop (1974)/Potop (1974) - part2.mkv"});
    OUGHT(made.clashes.empty());

    // A Plex edition is explicit by itself, whatever it says: it stays in Plex, and elsewhere it
    // becomes the label after a hyphen.
    const stdfs::path plex = nooked("twa-plan-etykiety-plex");

    put(plex, "Gattaca (1997)/Gattaca (1997) {edition-Moja}.mkv");

    OUGHT(plan(film(plex, Layout::plex)).placements.front().steps.empty());
    SAME(told(plan(film(plex)).placements.front().steps),
         std::string{"Gattaca (1997)/Gattaca (1997) {edition-Moja}.mkv -> Gattaca (1997)/Gattaca (1997) - Moja.mkv"});
}

// A messy folder with versions: the base is the folder's name (every version starts with it, as
// Jellyfin requires), so the folder and both versions get names from the layout, and the label stays.
TRIAL("Plan: versions in a badly named folder go together under the layout name") {
    const stdfs::path root = nooked("twa-plan-wersje-balagan");

    put(root, "Heat 1995 [1080p]/Heat 1995 [1080p].mkv");
    put(root, "Heat 1995 [1080p]/Heat 1995 [1080p] - Directors Cut.mkv");

    const Plan made = plan(film(root));

    SAME(told(at(made, "Heat 1995 [1080p]")->steps),
         std::string{"Heat 1995 [1080p] -> Heat (1995)"
                     " | Heat (1995)/Heat 1995 [1080p].mkv -> Heat (1995)/Heat (1995).mkv"
                     " | Heat (1995)/Heat 1995 [1080p] - Directors Cut.mkv -> Heat (1995)/Heat (1995) - Directors Cut.mkv"});
    OUGHT(made.clashes.empty());
}

// Parts: `cd1`, `.pt2`, `disc a` become ` - partN` in every layout, with subtitles following their
// part. A version with parts keeps its names, since no server says how to write the two together.
TRIAL("Plan: parts get ` - partN`, a version with parts stays") {
    const stdfs::path root = nooked("twa-plan-czesci");

    put(root, "Heat (1995)/Heat (1995)-cd1.mkv");
    put(root, "Heat (1995)/Heat (1995)-cd1.pl.srt");
    put(root, "Heat (1995)/Heat (1995)-cd2.mkv");
    put(root, "Heat (1995)/Heat (1995) - DC - part1.mkv");
    put(root, "Heat (1995)/Heat (1995) - DC - part2.mkv");

    for (const Layout layout : {Layout::jellyfin, Layout::plex, Layout::kodi}) {
        const Plan made = plan(film(root, layout));

        SAME(told(at(made, "Heat (1995)")->steps),
             std::string{"Heat (1995)/Heat (1995)-cd1.mkv -> Heat (1995)/Heat (1995) - part1.mkv"
                         " | Heat (1995)/Heat (1995)-cd1.pl.srt -> Heat (1995)/Heat (1995) - part1.pl.srt"
                         " | Heat (1995)/Heat (1995)-cd2.mkv -> Heat (1995)/Heat (1995) - part2.mkv"});
        OUGHT(made.clashes.empty());
    }

    const stdfs::path letters = nooked("twa-plan-czesci-litery");

    put(letters, "Alien (1979)/Alien (1979).disc a.mkv");
    put(letters, "Alien (1979)/Alien (1979).disc b.mkv");

    SAME(told(at(plan(film(letters)), "Alien (1979)")->steps),
         std::string{"Alien (1979)/Alien (1979).disc a.mkv -> Alien (1979)/Alien (1979) - part1.mkv"
                     " | Alien (1979)/Alien (1979).disc b.mkv -> Alien (1979)/Alien (1979) - part2.mkv"});
}

// In a file name only the words the servers read make a part, and the work words of twa's
// languages: "BD1" or "Płyta 2" at the end of a name is not a part, since a server would not play
// it as one. Those words name a disc only as a whole folder's name.
TRIAL("Plan: a folder's disc word at the end of a file name makes no part") {
    const stdfs::path root = nooked("twa-plan-czesci-slowa");

    put(root, "Heat (1995)/Heat (1995) BD1.mkv");
    put(root, "Heat (1995)/Heat (1995) BD2.mkv");
    put(root, "Ronin (1998)/Ronin (1998) P\xC5\x82yta 1.mkv");
    put(root, "Ronin (1998)/Ronin (1998) P\xC5\x82yta 2.mkv");

    const Plan made = plan(film(root));

    OUGHT(!made.placements.empty());

    for (const Placement& one : made.placements) OUGHT(told(one.steps).find("part1") == std::string::npos);
}

// The Polish words for a part, in any case, make parts the way cd and part do, also in a name with a
// space after every dot; the parts are written the servers' way, " - partN".
TRIAL("Plan: Polish part words make parts, written the servers' way") {
    const auto steps_of = [](const std::string& name, const std::vector<std::string>& files) {
        const stdfs::path root = nooked(name);

        for (const std::string& one : files) put(root, one);

        return told(plan(film(root)).placements.front().steps);
    };

    SAME(steps_of("twa-plan-czesc-kropki",
                  {"20. 000. mil. podmorskiej. żeglugi. 1997. Część. 1.avi", "20. 000. mil. podmorskiej. żeglugi. 1997. Część. 2.avi"}),
         std::string{"made 20 000 mil podmorskiej żeglugi (1997)"
                     " | 20. 000. mil. podmorskiej. żeglugi. 1997. Część. 1.avi -> 20 000 mil podmorskiej żeglugi (1997)/20 000 mil podmorskiej żeglugi (1997) - part1.avi"
                     " | 20. 000. mil. podmorskiej. żeglugi. 1997. Część. 2.avi -> 20 000 mil podmorskiej żeglugi (1997)/20 000 mil podmorskiej żeglugi (1997) - part2.avi"});

    SAME(steps_of("twa-plan-czesc-wielkie", {"Potop.1974.CZĘŚĆ.1.avi", "Potop.1974.CZĘŚĆ.2.avi"}),
         std::string{"made Potop (1974)"
                     " | Potop.1974.CZĘŚĆ.1.avi -> Potop (1974)/Potop (1974) - part1.avi"
                     " | Potop.1974.CZĘŚĆ.2.avi -> Potop (1974)/Potop (1974) - part2.avi"});

    SAME(steps_of("twa-plan-czesc-skrot", {"Potop (1974)/Potop (1974) cz.1.avi", "Potop (1974)/Potop (1974) cz.2.avi"}),
         std::string{"Potop (1974)/Potop (1974) cz.1.avi -> Potop (1974)/Potop (1974) - part1.avi"
                     " | Potop (1974)/Potop (1974) cz.2.avi -> Potop (1974)/Potop (1974) - part2.avi"});
}

// A Roman numeral after a part word makes a part, in either case ("Część II", "cz. III", "Part IV"),
// written the servers' way; without the word it stays a title ("Rocky II"), and a numeral that is
// not canonical is no number at all.
TRIAL("Plan: Roman numerals after a part word make parts, alone they stay a title") {
    const auto steps_of = [](const std::string& name, const std::vector<std::string>& files) {
        const stdfs::path root = nooked(name);

        for (const std::string& one : files) put(root, one);

        std::string all;

        for (const Placement& one : plan(film(root)).placements) all += (all.empty() ? "" : " || ") + told(one.steps);

        return all;
    };

    SAME(steps_of("twa-plan-rzymskie", {"Potop (1974) - Część I.avi", "Potop (1974) - Część II.avi"}),
         std::string{"made Potop (1974)"
                     " | Potop (1974) - Część I.avi -> Potop (1974)/Potop (1974) - part1.avi"
                     " | Potop (1974) - Część II.avi -> Potop (1974)/Potop (1974) - part2.avi"});
    SAME(steps_of("twa-plan-rzymskie-skrot", {"Potop (1974) cz. i.avi", "Potop (1974) cz. ii.avi", "Potop (1974) cz. iii.avi"}),
         std::string{"made Potop (1974)"
                     " | Potop (1974) cz. i.avi -> Potop (1974)/Potop (1974) - part1.avi"
                     " | Potop (1974) cz. ii.avi -> Potop (1974)/Potop (1974) - part2.avi"
                     " | Potop (1974) cz. iii.avi -> Potop (1974)/Potop (1974) - part3.avi"});
    SAME(steps_of("twa-plan-rzymskie-part", {"Kill Bill (2003) Part IV.mkv", "Kill Bill (2003) Part III.mkv",
                                             "Kill Bill (2003) Part II.mkv", "Kill Bill (2003) Part I.mkv"}),
         std::string{"made Kill Bill (2003)"
                     " | Kill Bill (2003) Part I.mkv -> Kill Bill (2003)/Kill Bill (2003) - part1.mkv"
                     " | Kill Bill (2003) Part II.mkv -> Kill Bill (2003)/Kill Bill (2003) - part2.mkv"
                     " | Kill Bill (2003) Part III.mkv -> Kill Bill (2003)/Kill Bill (2003) - part3.mkv"
                     " | Kill Bill (2003) Part IV.mkv -> Kill Bill (2003)/Kill Bill (2003) - part4.mkv"});
    SAME(steps_of("twa-plan-rzymskie-tytul", {"Rocky.II.1979.mkv"}),
         std::string{"made Rocky II (1979) | Rocky.II.1979.mkv -> Rocky II (1979)/Rocky II (1979).mkv"});
    SAME(steps_of("twa-plan-rzymskie-zle", {"Potop (1974) - Część IIII.avi", "Potop (1974) - Część IIIII.avi"}),
         std::string{"made Potop (1974)"
                     " | Potop (1974) - Część IIII.avi -> Potop (1974)/Potop (1974) - Część IIII.avi"
                     " | Potop (1974) - Część IIIII.avi -> Potop (1974)/Potop (1974) - Część IIIII.avi"});
}

// A count of parts makes parts without a part word: "1 z 2", "1z2", "1 of 2", and in brackets
// "[1-2]" or "(1-2)". The count must be the number of parts there are, so a count that does not fit
// leaves the names alone; a range of years in brackets is never a count, and as the label of the
// only version it names nothing, so it goes.
TRIAL("Plan: a count of parts makes parts, and it must fit") {
    const auto steps_of = [](const std::string& name, const std::vector<std::string>& files) {
        const stdfs::path root = nooked(name);

        for (const std::string& one : files) put(root, one);

        std::string all;

        for (const Placement& one : plan(film(root)).placements) all += (all.empty() ? "" : " || ") + told(one.steps);

        return all;
    };

    SAME(steps_of("twa-plan-z-sklejone", {"Potop (1974) 1z2.avi", "Potop (1974) 2z2.avi"}),
         std::string{"made Potop (1974)"
                     " | Potop (1974) 1z2.avi -> Potop (1974)/Potop (1974) - part1.avi"
                     " | Potop (1974) 2z2.avi -> Potop (1974)/Potop (1974) - part2.avi"});
    SAME(steps_of("twa-plan-z-spacje", {"Potop.1974.cz.1.z.2.avi", "Potop.1974.cz.2.z.2.avi"}),
         std::string{"made Potop (1974)"
                     " | Potop.1974.cz.1.z.2.avi -> Potop (1974)/Potop (1974) - part1.avi"
                     " | Potop.1974.cz.2.z.2.avi -> Potop (1974)/Potop (1974) - part2.avi"});
    SAME(steps_of("twa-plan-of", {"Heat (1995) 1 of 2.mkv", "Heat (1995) 2 of 2.mkv"}),
         std::string{"made Heat (1995)"
                     " | Heat (1995) 1 of 2.mkv -> Heat (1995)/Heat (1995) - part1.mkv"
                     " | Heat (1995) 2 of 2.mkv -> Heat (1995)/Heat (1995) - part2.mkv"});
    SAME(steps_of("twa-plan-nawias", {"Heat (1995) [1-2].mkv", "Heat (1995) [2-2].mkv"}),
         std::string{"made Heat (1995)"
                     " | Heat (1995) [1-2].mkv -> Heat (1995)/Heat (1995) - part1.mkv"
                     " | Heat (1995) [2-2].mkv -> Heat (1995)/Heat (1995) - part2.mkv"});
    SAME(steps_of("twa-plan-z-zla-liczba", {"Heat (1995)/Heat (1995) 1z3.mkv", "Heat (1995)/Heat (1995) 2z3.mkv"}),
         std::string{"Heat (1995)/Heat (1995) 1z3.mkv -> Heat (1995)/Heat (1995) - 1z3.mkv"
                     " | Heat (1995)/Heat (1995) 2z3.mkv -> Heat (1995)/Heat (1995) - 2z3.mkv"});
    SAME(steps_of("twa-plan-lata", {"Heat (1995)/Heat (1995) [1995-2001].mkv"}),
         std::string{"Heat (1995)/Heat (1995) [1995-2001].mkv -> Heat (1995)/Heat (1995).mkv"});
}

// A lone part read from a messy name keeps its number when its word is never a piece of a title:
// the film's name replaces the guessed base, and without the number the part would pass for the
// whole film. A lone "Part 2" still stays a piece of the title. Part words of the other languages
// of twa make parts like the Polish ones.
TRIAL("Plan: a lone disc or Polish part keeps its number, part words of other languages") {
    const auto steps_of = [](const std::string& name, const std::vector<std::string>& files) {
        const stdfs::path root = nooked(name);

        for (const std::string& one : files) put(root, one);

        return told(plan(film(root)).placements.front().steps);
    };

    SAME(steps_of("twa-plan-sama-czesc", {"Potop.1974.CZĘŚĆ.1.avi"}),
         std::string{"made Potop (1974) | Potop.1974.CZĘŚĆ.1.avi -> Potop (1974)/Potop (1974) - part1.avi"});
    SAME(steps_of("twa-plan-sama-plyta", {"Heat.1995.CD2.avi"}),
         std::string{"made Heat (1995) | Heat.1995.CD2.avi -> Heat (1995)/Heat (1995) - part2.avi"});
    SAME(steps_of("twa-plan-sama-part", {"Kill.Bill.Vol.2.2004.Part.2.mkv"}),
         std::string{"made Kill Bill Vol 2 (2004) | Kill.Bill.Vol.2.2004.Part.2.mkv -> Kill Bill Vol 2 (2004)/Kill Bill Vol 2 (2004).mkv"});

    SAME(steps_of("twa-plan-teil", {"Das.Boot.1981.Teil.1.mkv", "Das.Boot.1981.Teil.2.mkv"}),
         std::string{"made Das Boot (1981)"
                     " | Das.Boot.1981.Teil.1.mkv -> Das Boot (1981)/Das Boot (1981) - part1.mkv"
                     " | Das.Boot.1981.Teil.2.mkv -> Das Boot (1981)/Das Boot (1981) - part2.mkv"});
    SAME(steps_of("twa-plan-chast", {"Война и мир 1966 Часть 1.mkv", "Война и мир 1966 Часть 2.mkv"}),
         std::string{"made Война и мир (1966)"
                     " | Война и мир 1966 Часть 1.mkv -> Война и мир (1966)/Война и мир (1966) - part1.mkv"
                     " | Война и мир 1966 Часть 2.mkv -> Война и мир (1966)/Война и мир (1966) - part2.mkv"});
}

// A film's folder holds one film, so a work's part right after the year in its name is a film of its
// own, as before the year: "Nazwa filmu (2010) Część 2" is "Nazwa filmu Część 2" from 2010, and two
// such folders are two films with their own places, no clash. So is a release name of a folder, with
// its dots as spaces, and a part with a Roman numeral, a dash or an abbreviation. A disc after the
// year is the medium, not a title, and stays out of it, as do a count of parts and a lettered part.
// The tidy form is as sure as a tidy name, a release name as a release name.
TRIAL("Plan: a work's part after the year in a folder's name stays in the title") {
    const stdfs::path root = nooked("twa-plan-czesc-po-roku");

    put(root, "Nazwa filmu (2010) CZęść 1/film.mkv");
    put(root, "Nazwa filmu (2010) CZęść 2/film.mkv");
    put(root, "Das.Boot.1981.Teil.2/film.mkv");
    put(root, "Heat (1995) CD1/film.mkv");
    put(root, "Ran (1985) 1 z 2/film.mkv");
    put(root, "Kosmos (2001) cz. 2/film.mkv");
    put(root, "Saga.2004.Part-II/film.mkv");
    put(root, "Alien (1979) Part B/film.mkv");

    const Plan made = plan(film(root));

    OUGHT(made.clashes.empty());

    const auto known = [&made](const char* from) -> const Recognition* {
        const Placement* one = at(made, from);

        return one != nullptr && one->recognition ? &*one->recognition : nullptr;
    };

    for (const auto& [from, title, year, sure] :
         {std::tuple{"Nazwa filmu (2010) CZęść 1", "Nazwa filmu CZęść 1", 2010, Certainty::high},
          std::tuple{"Nazwa filmu (2010) CZęść 2", "Nazwa filmu CZęść 2", 2010, Certainty::high},
          std::tuple{"Das.Boot.1981.Teil.2", "Das Boot Teil 2", 1981, Certainty::fair},
          std::tuple{"Heat (1995) CD1", "Heat", 1995, Certainty::fair},
          std::tuple{"Ran (1985) 1 z 2", "Ran", 1985, Certainty::fair},
          std::tuple{"Kosmos (2001) cz. 2", "Kosmos cz. 2", 2001, Certainty::high},
          std::tuple{"Saga.2004.Part-II", "Saga Part-II", 2004, Certainty::fair},
          std::tuple{"Alien (1979) Part B", "Alien", 1979, Certainty::fair}}) {
        const Recognition* one = known(from);

        OUGHT(one != nullptr);

        if (one == nullptr) continue;

        SAME(one->identity.title, std::string{title});
        SAME(one->identity.years.from, std::optional<int>{year});
        SAME(one->certainty, sure);
    }

    SAME(at(made, "Nazwa filmu (2010) CZęść 1")->to, talcite::fs::from_string("Nazwa filmu CZęść 1 (2010)"));
    SAME(at(made, "Nazwa filmu (2010) CZęść 2")->to, talcite::fs::from_string("Nazwa filmu CZęść 2 (2010)"));
}

// Siblings make a part. "…Part 2 (2011)" is a title; `cd1` and `cd3` without `cd2` are not parts but
// two versions under their own labels; a lone loose `Part 2` is a piece of the title.
TRIAL("Plan: a part without siblings or with a gap stays in the name") {
    const stdfs::path root = nooked("twa-plan-czesci-pulapki");

    put(root, "Harry Potter and the Deathly Hallows Part 2 (2011)/Harry Potter and the Deathly Hallows Part 2 (2011).mkv");
    put(root, "Heat (1995)/Heat (1995) - cd1.mkv");
    put(root, "Heat (1995)/Heat (1995) - cd3.mkv");
    put(root, "Kill.Bill.Vol.2.2004.Part.2.mkv");

    const Plan made = plan(film(root));

    SAME(at(made, "Harry Potter and the Deathly Hallows Part 2 (2011)")->standing, Standing::doubtful);
    OUGHT(at(made, "Harry Potter and the Deathly Hallows Part 2 (2011)")->steps.empty());
    SAME(at(made, "Heat (1995)")->standing, Standing::doubtful);
    OUGHT(at(made, "Heat (1995)")->steps.empty());
    OUGHT(made.clashes.empty());

    const Placement* bill = at(made, "Kill.Bill.Vol.2.2004.Part.2.mkv");

    OUGHT(bill != nullptr && bill->recognition.has_value());

    if (bill != nullptr && bill->recognition) SAME(bill->recognition->identity.title, std::string{"Kill Bill Vol 2"});
}

// Versions in a bag and loose in the root are one item: the first video is the source, the rest is
// in `along`, and everything goes to one folder, with no clash between versions. The lens sees every
// video.
TRIAL("Plan: versions in a bag and in the root go together") {
    const stdfs::path root = nooked("twa-plan-wersje-worek");

    put(root, "Filmy/Heat (1995).mkv");
    put(root, "Filmy/Heat (1995) - Director's Cut.mkv");
    put(root, "Filmy/Alien (1979).mkv");
    put(root, "Rocky (1976) - pt1.avi");
    put(root, "Rocky (1976) - pt2.avi");

    const Plan made = plan(film(root));

    SAME(froms(made), std::string{"Filmy/Alien (1979).mkv | Filmy/Heat (1995).mkv | Rocky (1976) - pt1.avi"});
    OUGHT(made.clashes.empty());

    const Placement* heat = at(made, "Filmy/Heat (1995).mkv");

    SAME(told(heat->steps), std::string{"made Heat (1995)"
                                        " | Filmy/Heat (1995).mkv -> Heat (1995)/Heat (1995).mkv"
                                        " | Filmy/Heat (1995) - Director's Cut.mkv -> Heat (1995)/Heat (1995) - Director's Cut.mkv"});
    SAME(heat->along.size(), std::size_t{1});

    SAME(told(at(made, "Rocky (1976) - pt1.avi")->steps),
         std::string{"made Rocky (1976)"
                     " | Rocky (1976) - pt1.avi -> Rocky (1976)/Rocky (1976) - part1.avi"
                     " | Rocky (1976) - pt2.avi -> Rocky (1976)/Rocky (1976) - part2.avi"});

    std::string seen;

    for (const Judgment& one : judged(made)) seen += (seen.empty() ? "" : " | ") + slashed(one.from);

    SAME(seen, std::string{"Filmy/Alien (1979).mkv | Filmy/Heat (1995).mkv | Filmy/Heat (1995) - Director's Cut.mkv"
                           " | Rocky (1976) - pt1.avi | Rocky (1976) - pt2.avi"});
}

// Suffixed extras are not a second film, also after a hyphen with spaces around it, as people write
// it by hand ("Alien (1979) - Interview.mkv"), and a release group after a release marker
// (`x264-SHORT`) is not an extra. Two videos that would get the same name go separately, the second
// facing the first as another version.
TRIAL("Plan: extras suffixes, the release group and indistinguishable videos") {
    const stdfs::path root = nooked("twa-plan-dodatki");

    put(root, "Alien (1979)/Alien (1979).mkv");
    put(root, "Alien (1979)/Alien (1979)-featurette.mkv");
    put(root, "Alien (1979)/Alien (1979) - Interview.mkv");
    put(root, "Alien (1979)/Ridley-interview.mkv");
    put(root, "Rocky (1976)/Rocky (1976).mkv");
    put(root, "Rocky (1976)/Scene.mkv");
    put(root, "Some.Movie.2010.1080p.x264-SHORT.mkv");
    put(root, "Heat (1995)/Heat.1995.mkv");
    put(root, "Heat (1995)/Heat.1995.DVDRip.mkv");

    const Plan made = plan(film(root));

    SAME(at(made, "Alien (1979)")->standing, Standing::doubtful);
    OUGHT(at(made, "Alien (1979)")->steps.empty());
    OUGHT(at(made, "Some.Movie.2010.1080p.x264-SHORT.mkv") != nullptr);

    // By name alone only a trailer and a sample are extras; Scene.mkv is a film, so the folder is a
    // bag.
    OUGHT(at(made, "Rocky (1976)/Scene.mkv") != nullptr);
    OUGHT(at(made, "Heat (1995)/Heat.1995.mkv") != nullptr);
    OUGHT(at(made, "Heat (1995)/Heat.1995.DVDRip.mkv") != nullptr);
    OUGHT(!at(made, "Heat (1995)/Heat.1995.DVDRip.mkv")->rival.has_value());
    SAME(slashed(*at(made, "Heat (1995)/Heat.1995.mkv")->rival), std::string{"Heat (1995)/Heat (1995).mkv"});
    SAME(clashes_of(made), std::string{});
}

// The scan gives the versions and extras of a film in its folder: the main one first, then by label,
// parts in order; extras from suffixes and from extras folders, with their kind.
TRIAL("Scan: versions, parts and extras of a film") {
    const stdfs::path root = nooked("twa-skan-wersje");

    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Heat (1995)/Heat (1995) - Director's Cut - part2.mkv");
    put(root, "Heat (1995)/Heat (1995) - Director's Cut - part1.mkv");
    put(root, "Heat (1995)/Heat (1995) - 2160p.mkv");
    put(root, "Heat (1995)/Heat (1995)-trailer.mkv");
    put(root, "Heat (1995)/Trailers/Teaser.mkv");
    put(root, "Heat (1995)/Featurettes/Making of.mkv");
    put(root, "Heat (1995)/Featurettes/notes.txt");
    put(root, "Heat (1995)/Shortsighted/Other film.mkv");

    const std::vector<Item> items = scanned(root, film(root), coded());

    SAME(items.size(), std::size_t{1});

    if (items.size() != 1) return;

    const Item& heat = items.front();

    SAME(slashed(heat.content.lexically_relative(root)), std::string{"Heat (1995)/Heat (1995).mkv"});
    SAME(heat.cuts.size(), std::size_t{3});

    if (heat.cuts.size() == 3) {
        SAME(heat.cuts[0].label, std::string{});
        SAME(heat.cuts[1].label, std::string{"2160p"});
        SAME(heat.cuts[2].label, std::string{"Director's Cut"});
        SAME(heat.cuts[2].parts.size(), std::size_t{2});

        if (heat.cuts[2].parts.size() == 2)
            SAME(slashed(heat.cuts[2].parts[0].filename()), std::string{"Heat (1995) - Director's Cut - part1.mkv"});
    }

    SAME(heat.extras.size(), std::size_t{3});

    if (heat.extras.size() == 3) {
        SAME(slashed(heat.extras[0].path.lexically_relative(root)), std::string{"Heat (1995)/Featurettes/Making of.mkv"});
        OUGHT(heat.extras[0].kind == Bonus::featurette);
        OUGHT(heat.extras[1].kind == Bonus::trailer);
        OUGHT(heat.extras[2].kind == Bonus::trailer);
    }
}

// The limits of parsing, each with its reason: a part number has up to three digits (`part01`); no
// letter stands before the part word (`Concept1` is a label beside the main version, not a part),
// but nothing may stand there (CD1.avi and CD2.avi are bare part numbers); part letters are a to d
// (`disc e` stays a label); a space alone does not separate a label (`Heat (1995) Director's Cut`
// is another film in a bag); a label in square brackets loses the brackets.
TRIAL("Plan: the limits of parsing version and part names") {
    const auto steps_of = [](const std::vector<std::string>& files) {
        const stdfs::path root = nooked("twa-plan-granice");

        for (const std::string& one : files) put(root, "Heat (1995)/" + one);

        const Plan made = plan(film(root));

        std::string all = clashes_of(made).empty() ? "" : "clash " + clashes_of(made);

        for (const Placement& one : made.placements)
            if (!one.steps.empty()) all += (all.empty() ? "" : " | ") + told(one.steps);

        return all;
    };

    SAME(steps_of({"Heat (1995) - part01.mkv", "Heat (1995) - part02.mkv"}),
         std::string{"Heat (1995)/Heat (1995) - part01.mkv -> Heat (1995)/Heat (1995) - part1.mkv"
                     " | Heat (1995)/Heat (1995) - part02.mkv -> Heat (1995)/Heat (1995) - part2.mkv"});
    SAME(steps_of({"Heat (1995).mkv", "Heat (1995) - Concept1.mkv"}), std::string{});
    SAME(steps_of({"CD1.avi", "CD2.avi"}), std::string{"Heat (1995)/CD1.avi -> Heat (1995)/Heat (1995) - part1.avi"
                                                       " | Heat (1995)/CD2.avi -> Heat (1995)/Heat (1995) - part2.avi"});
    SAME(steps_of({"Heat (1995).disc a.mkv", "Heat (1995).disc b.mkv", "Heat (1995).disc e.mkv"}),
         std::string{"Heat (1995)/Heat (1995).disc a.mkv -> Heat (1995)/Heat (1995) - part1.mkv"
                     " | Heat (1995)/Heat (1995).disc b.mkv -> Heat (1995)/Heat (1995) - part2.mkv"
                     " | Heat (1995)/Heat (1995).disc e.mkv -> Heat (1995)/Heat (1995) - disc e.mkv"});
    SAME(steps_of({"Heat (1995).mkv", "Heat (1995) Director's Cut.mkv"}),
         std::string{"clash Heat (1995) | Heat (1995)/Heat (1995) Director's Cut.mkv -> Heat (1995)/Heat (1995).mkv"});
    SAME(steps_of({"Heat (1995) [Director's Cut].mkv"}),
         std::string{"Heat (1995)/Heat (1995) [Director's Cut].mkv -> Heat (1995)/Heat (1995) - Director's Cut.mkv"});
}

// Part siblings, counted honestly: a lone `cd1` is a label, and so are parts next to a version
// without a number, since the run 1…n must be complete. A label after a dot is a version (Jellyfin
// reads it so), and an extras suffix after a dot works only for a trailer and a sample.
TRIAL("Plan: a lone part, a part next to the whole, and a label after a dot") {
    const auto steps_of = [](const std::vector<std::string>& files) {
        const stdfs::path root = nooked("twa-plan-rodzenstwo");

        for (const std::string& one : files) put(root, "Heat (1995)/" + one);

        std::string all;

        for (const Placement& one : plan(film(root)).placements)
            if (!one.steps.empty()) all += (all.empty() ? "" : " | ") + told(one.steps);

        return all;
    };

    SAME(steps_of({"Heat (1995)-cd1.mkv"}), std::string{"Heat (1995)/Heat (1995)-cd1.mkv -> Heat (1995)/Heat (1995) - cd1.mkv"});
    SAME(steps_of({"Heat (1995).mkv", "Heat (1995)-cd1.mkv", "Heat (1995)-cd2.mkv"}),
         std::string{"Heat (1995)/Heat (1995)-cd1.mkv -> Heat (1995)/Heat (1995) - cd1.mkv"
                     " | Heat (1995)/Heat (1995)-cd2.mkv -> Heat (1995)/Heat (1995) - cd2.mkv"});
    SAME(steps_of({"Heat (1995).mkv", "Heat (1995).featurette.mkv"}),
         std::string{"Heat (1995)/Heat (1995).featurette.mkv -> Heat (1995)/Heat (1995) - featurette.mkv"});
}

// Two versions that would be left with one name go separately, the second facing the first as
// another version; otherwise one would overwrite the other unasked. A companion matching videos
// with equal stems goes once, with the first; one matching a longer stem goes with that one. A
// title outside the versions, with a guessed base, stays a separate film.
TRIAL("Plan: indistinguishable versions, companions with equal stems, a guessed base") {
    const stdfs::path same_name = nooked("twa-plan-jedna-nazwa");

    put(same_name, "Heat (1995)/Heat (1995) - DC.mkv");
    put(same_name, "Heat (1995)/Heat (1995).DC.mkv");

    const Plan named = plan(film(same_name));

    SAME(clashes_of(named), std::string{});
    SAME(slashed(*at(named, "Heat (1995)/Heat (1995).DC.mkv")->rival), std::string{"Heat (1995)/Heat (1995).mkv"});

    // Loose in the root the target does not exist yet, so only the second facing the first protects
    // from overwriting.
    const stdfs::path loose_name = nooked("twa-plan-jedna-nazwa-luzem");

    put(loose_name, "Heat (1995) - DC.mkv");
    put(loose_name, "Heat (1995) [DC].mkv");

    const Plan loose = plan(film(loose_name));

    SAME(clashes_of(loose), std::string{});
    OUGHT(!at(loose, "Heat (1995) - DC.mkv")->rival.has_value());
    OUGHT(at(loose, "Heat (1995) [DC].mkv")->rival.has_value());

    const stdfs::path equal = nooked("twa-plan-rowne-trzony");

    put(equal, "Heat 1995/Heat 1995.mkv");
    put(equal, "Heat 1995/Heat 1995.avi");
    put(equal, "Heat 1995/Heat 1995.srt");

    SAME(told(at(plan(film(equal)), "Heat 1995")->steps),
         std::string{"Heat 1995 -> Heat (1995)"
                     " | Heat (1995)/Heat 1995.avi -> Heat (1995)/Heat (1995).avi"
                     " | Heat (1995)/Heat 1995.srt -> Heat (1995)/Heat (1995).srt"
                     " | Heat (1995)/Heat 1995.mkv -> Heat (1995)/Heat (1995).mkv"});

    const stdfs::path dashed = nooked("twa-plan-wersja-myslnik");

    put(dashed, "Heat (1995)/Heat (1995).mkv");
    put(dashed, "Heat (1995)/Heat (1995)-DC.mkv");
    put(dashed, "Heat (1995)/Heat (1995)-DC.pl.srt");

    SAME(told(at(plan(film(dashed)), "Heat (1995)")->steps),
         std::string{"Heat (1995)/Heat (1995)-DC.mkv -> Heat (1995)/Heat (1995) - DC.mkv"
                     " | Heat (1995)/Heat (1995)-DC.pl.srt -> Heat (1995)/Heat (1995) - DC.pl.srt"});

    const stdfs::path guessed = nooked("twa-plan-podstawa-zgadnieta");

    put(guessed, "Kill Bill/Kill.Bill.Vol.2.2004.Part.2.mkv");
    put(guessed, "Kill Bill/Kill.Bill.Vol.2.2004.avi");

    SAME(froms(plan(film(guessed))), std::string{"Kill Bill/Kill.Bill.Vol.2.2004.Part.2.mkv | Kill Bill/Kill.Bill.Vol.2.2004.avi"});
}

// Recognizing a version: in a film folder a version speaks by the folder; in a bag by its base,
// without the label, so a year in the label (`2009 Remaster`) does not pose as the film's year, and
// the certainty is as for a proper name.
TRIAL("Recognition: a version in a film folder and in a bag") {
    const stdfs::path root = nooked("twa-rozpoznanie-wersje");

    const stdfs::path inside = put(root, "Heat (1995)/Heat (1995) - Director's Cut.mkv");

    put(root, "Heat (1995)/Heat (1995).mkv");

    const Recognition one = known(inside, film(root));

    OUGHT(one.evidence == std::vector<Evidence>{Evidence::folder});

    const stdfs::path bagged = put(root, "Filmy/Heat (1995) - 2009 Remaster.mkv");

    put(root, "Filmy/Alien (1979).mkv");

    const Recognition two = known(bagged, film(root));

    SAME(two.identity.title, std::string{"Heat"});
    OUGHT(two.identity.years.from == std::optional<int>{1995});
    OUGHT(two.certainty == Certainty::high);
}

// --- Extras and pitfalls by layout ---------------------------------------------------------------

namespace {

// The steps of the plan for a Heat (1995) folder holding these files, under the given layout.
std::string extras_steps(const std::vector<std::string>& files, Layout layout) {
    const stdfs::path root = nooked("twa-plan-dodatki-uklad");

    for (const std::string& one : files) put(root, "Heat (1995)/" + one);

    const Plan made = plan(film(root, layout));
    const Placement* heat = at(made, "Heat (1995)");

    return heat == nullptr ? std::string{"?"} : told(heat->steps);
}

}

// Extras go where the layout's server will see them, and only those move. Plex knows eight suffixes
// after a hyphen: `-deletedscene` becomes `-deleted`, a clip and `extras` go to "other", a trailer
// after a dot gets a hyphen. Jellyfin sees everything. Samples always stay.
TRIAL("Plan: extras in Plex and in Jellyfin") {
    // A trailer's subtitles follow it; a bare trailer.mkv is known to Plex only in a folder;
    // theme-music is not an extra.
    const std::vector<std::string> files{"Heat (1995).mkv", "Heat (1995).trailer.mkv", "Heat (1995).trailer.srt",
                                         "Making of-deletedscene.mkv", "Teaser-clip.mkv", "trailer.mkv", "extras/x.mkv",
                                         "Samples/s.mkv", "theme-music/t.mp3"};

    SAME(extras_steps(files, Layout::plex),
         std::string{"made Heat (1995)/Trailers"
                     " | Heat (1995)/Heat (1995).trailer.mkv -> Heat (1995)/Heat (1995)-trailer.mkv"
                     " | Heat (1995)/Heat (1995).trailer.srt -> Heat (1995)/Heat (1995)-trailer.srt"
                     " | Heat (1995)/Making of-deletedscene.mkv -> Heat (1995)/Making of-deleted.mkv"
                     " | Heat (1995)/Teaser-clip.mkv -> Heat (1995)/Teaser-other.mkv"
                     " | Heat (1995)/trailer.mkv -> Heat (1995)/Trailers/trailer.mkv"
                     " | Heat (1995)/extras -> Heat (1995)/Other"});
    SAME(extras_steps(files, Layout::jellyfin), std::string{});
    SAME(extras_steps({"Heat (1995).mkv", "theme-music/t.mp3", "backdrops/b.mkv"}, Layout::plex), std::string{});
    SAME(extras_steps(files, Layout::neutral), std::string{});

    // A target folder that already exists stays untouched: merging is not renaming.
    SAME(extras_steps({"Heat (1995).mkv", "extras/x.mkv", "Other/y.mkv"}, Layout::plex), std::string{});
}

// Kodi sees only `Extras`: extras folders go inside under their own names, and suffixed extras
// without the suffix; Kodi knows a trailer after a hyphen. An existing `extras` is taken as it is.
TRIAL("Plan: extras in Kodi and in Emby") {
    SAME(extras_steps({"Heat (1995).mkv", "Heat (1995)-trailer.mkv", "Trailers/t.mkv", "Featurettes/f.mkv",
                       "Making of-featurette.mkv"},
                      Layout::kodi),
         std::string{"made Heat (1995)/Extras"
                     " | Heat (1995)/Making of-featurette.mkv -> Heat (1995)/Extras/Making of.mkv"
                     " | Heat (1995)/Featurettes -> Heat (1995)/Extras/Featurettes"
                     " | Heat (1995)/Trailers -> Heat (1995)/Extras/Trailers"});
    SAME(extras_steps({"Heat (1995).mkv", "Making of-featurette.mkv", "extras/x.mkv"}, Layout::kodi),
         std::string{"Heat (1995)/Making of-featurette.mkv -> Heat (1995)/extras/Making of.mkv"});

    // Samples stay, a picture with an extras suffix is not an extra, and a folder goes into the existing
    // `extras`.
    SAME(extras_steps({"Heat (1995).mkv", "Heat (1995)-featurette.jpg", "Samples/s.mkv", "extras/x.mkv", "Trailers/t.mkv"},
                      Layout::kodi),
         std::string{"Heat (1995)/Trailers -> Heat (1995)/extras/Trailers"});

    // Emby knows the folders and a trailer after a hyphen: `Other` goes to `Extras`, a featurette to its
    // own folder.
    SAME(extras_steps({"Heat (1995).mkv", "Heat (1995)-trailer.mkv", "Other/o.mkv", "Making of-featurette.mkv"}, Layout::emby),
         std::string{"made Heat (1995)/Featurettes"
                     " | Heat (1995)/Making of-featurette.mkv -> Heat (1995)/Featurettes/Making of.mkv"
                     " | Heat (1995)/Other -> Heat (1995)/Extras"});

    // A trailer after a dot gets a hyphen; a clip goes to `Extras`; a new folder is made once.
    SAME(extras_steps({"Heat (1995).mkv", "Heat (1995).trailer.mkv", "A-featurette.mkv", "B-featurette.mkv", "Teaser-clip.mkv"},
                      Layout::emby),
         std::string{"made Heat (1995)/Featurettes | made Heat (1995)/Extras"
                     " | Heat (1995)/Heat (1995).trailer.mkv -> Heat (1995)/Heat (1995)-trailer.mkv"
                     " | Heat (1995)/A-featurette.mkv -> Heat (1995)/Featurettes/A.mkv"
                     " | Heat (1995)/B-featurette.mkv -> Heat (1995)/Featurettes/B.mkv"
                     " | Heat (1995)/Teaser-clip.mkv -> Heat (1995)/Extras/Teaser.mkv"});
}

// Plex pitfalls: more than eight parts, or parts in different formats, make the item doubtful, even
// when the names are already right. Jellyfin has no such limits.
TRIAL("Plan: Plex pitfalls with parts") {
    const stdfs::path many = nooked("twa-plan-zatory-wiele");

    for (int at = 1; at <= 9; ++at) put(many, "Heat (1995)/Heat (1995) - part" + std::to_string(at) + ".mkv");

    const Plan plex = plan(film(many, Layout::plex));

    SAME(at(plex, "Heat (1995)")->standing, Standing::doubtful);
    OUGHT(at(plex, "Heat (1995)")->doubts == std::vector<Doubt>{Doubt::parts_many});
    SAME(at(plan(film(many)), "Heat (1995)")->standing, Standing::doubtful);
    OUGHT(at(plan(film(many)), "Heat (1995)")->steps.empty());

    const stdfs::path mixed = nooked("twa-plan-zatory-formaty");

    put(mixed, "Heat (1995)/Heat (1995) - part1.mkv");
    put(mixed, "Heat (1995)/Heat (1995) - part2.avi");

    OUGHT(at(plan(film(mixed, Layout::plex)), "Heat (1995)")->doubts == std::vector<Doubt>{Doubt::parts_mixed});
    OUGHT(at(plan(film(mixed)), "Heat (1995)")->doubts.empty());
}

// Dropping in with versions: approved, a folder with versions comes in under the layout names, and
// versions picked together go as one item into one folder.
TRIAL("Plan: dropping in versions as a folder and loose") {
    const stdfs::path root = nooked("twa-wrzut-wersje-cel");
    const stdfs::path away = nooked("twa-wrzut-wersje-zrodlo");

    const stdfs::path folder = away / "Heat (1995)";

    put(away, "Heat (1995)/Heat (1995).mkv");
    put(away, "Heat (1995)/Heat (1995).Directors Cut.mkv");

    const stdfs::path main = put(away, "Alien (1979).mkv");
    const stdfs::path cut = put(away, "Alien (1979) - Directors Cut.mkv");

    put(away, "Alien (1979) - Directors Cut.pl.srt");

    const Plan made = approving(dropped(film(root), {folder, main, cut}, root, false, coded()).get());

    SAME(made.placements.size(), std::size_t{2});

    std::string all;

    for (const Placement& one : made.placements)
        for (const Step& step : one.steps)
            if (const auto* file = std::get_if<Brought>(&step))
                all += (all.empty() ? "" : " | ") + slashed(file->at);

    SAME(all, std::string{"Alien (1979)/Alien (1979) - Directors Cut.mkv | Alien (1979)/Alien (1979) - Directors Cut.pl.srt"
                          " | Alien (1979)/Alien (1979).mkv"
                          " | Heat (1995)/Heat (1995) - Directors Cut.mkv | Heat (1995)/Heat (1995).mkv"});
    OUGHT(made.clashes.empty());
}

// A dropped and approved folder with an extra the server would not see: the extras folder is made
// right after the item's folder. Versions to confirm, picked together and brought in as they are,
// land as they are, both of them.
TRIAL("Plan: dropping in with extras, and versions as they are") {
    const stdfs::path root = nooked("twa-wrzut-dodatki-cel");
    const stdfs::path away = nooked("twa-wrzut-dodatki-zrodlo");

    const stdfs::path folder = away / "Heat (1995)";

    put(away, "Heat (1995)/Heat (1995).mkv");
    put(away, "Heat (1995)/Making of-featurette.mkv");

    const Plan made = approving(dropped(film(root, Layout::emby), {folder}, root, false, coded()).get());

    SAME(made.placements.size(), std::size_t{1});

    const std::vector<Step>& steps = made.placements.front().steps;

    OUGHT(steps.size() >= 2 && steps[0] == Step{Made{pathed("Heat (1995)")}} && steps[1] == Step{Made{pathed("Heat (1995)/Featurettes")}});
    OUGHT(std::find(steps.begin(), steps.end(),
                    Step{Brought{folder / "Making of-featurette.mkv", pathed("Heat (1995)/Featurettes/Making of.mkv"), false}}) !=
          steps.end());

    const stdfs::path loose = nooked("twa-wrzut-wersje-jak-sa");

    const stdfs::path main = put(loose, "Heat 1995/Heat 1995.mkv");
    const stdfs::path cut = put(loose, "Heat 1995/Heat 1995 - DC.mkv");

    const Plan asis = brought_in(dropped(film(root), {main, cut}, root, false, coded()).get());

    SAME(asis.placements.size(), std::size_t{1});

    std::string all;

    for (const Step& step : asis.placements.front().steps)
        if (const auto* file = std::get_if<Brought>(&step)) all += (all.empty() ? "" : " | ") + slashed(file->at);

    SAME(all, std::string{"Heat 1995.mkv | Heat 1995 - DC.mkv"});
}

// System folders of a NAS and of the system are not items: the trash, thumbnails and snapshots of
// Synology and QNAP, the Windows trash and index, `lost+found`. A film whose name starts with `#` is
// a film.
TRIAL("Plan: skips NAS system folders, not a film starting with #") {
    const stdfs::path root = nooked("twa-plan-nas");

    put(root, "#recycle/Old (1990)/Old (1990).mkv");
    put(root, "@eaDir/Heat (1995)/SYNOINDEX_MEDIA_INFO");
    put(root, "@Recycle/x.mkv");
    put(root, "#snapshot/y.mkv");
    put(root, "$RECYCLE.BIN/z.mkv");
    put(root, "System Volume Information/w.mkv");
    put(root, "lost+found/v.mkv");
    put(root, "Thumbs.db");
    put(root, "Heat (1995)/Heat (1995).mkv");
    put(root, "Heat (1995)/@eaDir/Heat (1995).mkv@SynoEAStream");
    put(root, "#Alive (2020)/#Alive (2020).mkv");

    const Plan made = plan(film(root));

    SAME(froms(made), std::string{"#Alive (2020) | Heat (1995)"});
    SAME(at(made, "Heat (1995)")->standing, Standing::doubtful);
    OUGHT(at(made, "Heat (1995)")->steps.empty());

    const std::vector<Item> items = scanned(root, film(root), coded());

    std::string names;

    for (const Item& one : items) names += (names.empty() ? "" : " | ") + slashed(one.path.filename());

    SAME(names, std::string{"#Alive (2020) | Heat (1995)"});
}

// --- Discs in subfolders -------------------------------------------------------------------------

// A layout from the CD era: a film split into disc subfolders. The parts go into the film folder as
// ` - partN` with their disc's subtitles; a subfolder left empty goes to the trash, while one with
// something left in it stays.
TRIAL("Plan: discs in subfolders go into the film folder, empty ones to the trash") {
    const stdfs::path root = nooked("twa-plan-plyty");

    put(root, "Heat (1995)/CD1/heat-a.avi");
    put(root, "Heat (1995)/CD1/heat-a.srt");
    put(root, "Heat (1995)/CD2/heat-b.avi");
    put(root, "Heat (1995)/CD2/heat-b.srt");
    put(root, "Heat (1995)/CD2/okladka.jpg");

    for (const Layout layout : {Layout::jellyfin, Layout::plex, Layout::emby, Layout::kodi}) {
        const Plan made = plan(film(root, layout));
        const Placement* heat = at(made, "Heat (1995)");

        OUGHT(heat != nullptr);

        if (heat == nullptr) continue;

        SAME(told(heat->steps), std::string{"Heat (1995)/CD1/heat-a.avi -> Heat (1995)/Heat (1995) - part1.avi"
                                            " | Heat (1995)/CD1/heat-a.srt -> Heat (1995)/Heat (1995) - part1.srt"
                                            " | Heat (1995)/CD2/heat-b.avi -> Heat (1995)/Heat (1995) - part2.avi"
                                            " | Heat (1995)/CD2/heat-b.srt -> Heat (1995)/Heat (1995) - part2.srt"
                                            " | trash Heat (1995)/CD1"});
        SAME(heat->standing, Standing::doubtful);
        OUGHT(made.clashes.empty());
    }

    // A folder going under the layout name: the steps inside already speak of the new place.
    const stdfs::path other = nooked("twa-plan-plyty-nazwa");

    put(other, "Heat.1995.dvdrip/Disc 1/a.avi");
    put(other, "Heat.1995.dvdrip/Disc 2/b.avi");

    SAME(told(at(plan(film(other)), "Heat.1995.dvdrip")->steps),
         std::string{"Heat.1995.dvdrip -> Heat (1995)"
                     " | Heat (1995)/Disc 1/a.avi -> Heat (1995)/Heat (1995) - part1.avi"
                     " | Heat (1995)/Disc 2/b.avi -> Heat (1995)/Heat (1995) - part2.avi"
                     " | trash Heat (1995)/Disc 1 | trash Heat (1995)/Disc 2"});
}

// A disc of a film may be named in any language twa knows, as a disc of a series is: "Płyta 1",
// "BD1", "Disque 1", "Диск 1" are discs here too.
TRIAL("Plan: discs named in other languages go into the film folder too") {
    const stdfs::path root = nooked("twa-plan-plyty-jezyki");

    put(root, "Heat (1995)/P\xC5\x82yta 1/heat-a.avi");
    put(root, "Heat (1995)/P\xC5\x82yta 2/heat-b.avi");
    put(root, "Ronin (1998)/BD1/ronin-a.mkv");
    put(root, "Ronin (1998)/BD2/ronin-b.mkv");
    put(root, "Alien (1979)/\xD0\x94\xD0\xB8\xD1\x81\xD0\xBA 1/alien-a.avi");
    put(root, "Alien (1979)/\xD0\x94\xD0\xB8\xD1\x81\xD0\xBA 2/alien-b.avi");

    const Plan made = plan(film(root, Layout::jellyfin));

    const Placement* heat = at(made, "Heat (1995)");
    const Placement* ronin = at(made, "Ronin (1998)");
    const Placement* alien = at(made, "Alien (1979)");

    OUGHT(heat != nullptr && ronin != nullptr && alien != nullptr);

    if (heat != nullptr)
        SAME(told(heat->steps), std::string{"Heat (1995)/P\xC5\x82yta 1/heat-a.avi -> Heat (1995)/Heat (1995) - part1.avi"
                                            " | Heat (1995)/P\xC5\x82yta 2/heat-b.avi -> Heat (1995)/Heat (1995) - part2.avi"
                                            " | trash Heat (1995)/P\xC5\x82yta 1 | trash Heat (1995)/P\xC5\x82yta 2"});

    if (ronin != nullptr)
        SAME(told(ronin->steps), std::string{"Ronin (1998)/BD1/ronin-a.mkv -> Ronin (1998)/Ronin (1998) - part1.mkv"
                                             " | Ronin (1998)/BD2/ronin-b.mkv -> Ronin (1998)/Ronin (1998) - part2.mkv"
                                             " | trash Ronin (1998)/BD1 | trash Ronin (1998)/BD2"});

    if (alien != nullptr) OUGHT(told(alien->steps).find("Alien (1979)/Alien (1979) - part2.avi") != std::string::npos);
}

// Discs are discs only in a complete run, with one film in each and under a name that is entirely a
// disc marker. Otherwise the folder stays as it was, unknown, since there is no film on top.
TRIAL("Plan: discs only in a complete run, one film each, under a bare marker") {
    const stdfs::path root = nooked("twa-plan-plyty-nie");

    put(root, "Dziura (1990)/CD1/a.avi");
    put(root, "Dziura (1990)/CD3/c.avi");
    put(root, "Jedna (1991)/CD1/a.avi");
    put(root, "Dwa (1992)/CD1/a.avi");
    put(root, "Dwa (1992)/CD1/b.avi");
    put(root, "Dwa (1992)/CD2/c.avi");
    put(root, "Nazwa (1993)/Nazwa CD1/a.avi");
    put(root, "Nazwa (1993)/Nazwa CD2/b.avi");
    put(root, "Liczby (1994)/1/a.avi");
    put(root, "Liczby (1994)/2/b.avi");
    put(root, "Pusta (1995)/CD1/a.avi");
    put(root, "Pusta (1995)/CD2/okladka.jpg");

    const Plan made = plan(film(root));

    for (const char* name : {"Dziura (1990)", "Jedna (1991)", "Dwa (1992)", "Nazwa (1993)", "Liczby (1994)", "Pusta (1995)"}) {
        const Placement* one = at(made, name);

        OUGHT(one != nullptr);

        if (one != nullptr) {
            SAME(one->standing, Standing::unknown);
            OUGHT(one->steps.empty());
        }
    }

    // An extra in a disc does not count; a sample goes with its disc as a companion. A file named
    // like a disc is not a disc and does not break the run.
    const stdfs::path extras = nooked("twa-plan-plyty-dodatki");

    put(extras, "Heat (1995)/cd 1/a.avi");
    put(extras, "Heat (1995)/cd 1/a-sample.avi");
    put(extras, "Heat (1995)/cd 2/b.avi");
    put(extras, "Heat (1995)/cd 3");

    SAME(told(at(plan(film(extras)), "Heat (1995)")->steps),
         std::string{"Heat (1995)/cd 1/a.avi -> Heat (1995)/Heat (1995) - part1.avi"
                     " | Heat (1995)/cd 1/a-sample.avi -> Heat (1995)/Heat (1995) - part1-sample.avi"
                     " | Heat (1995)/cd 2/b.avi -> Heat (1995)/Heat (1995) - part2.avi"
                     " | trash Heat (1995)/cd 1 | trash Heat (1995)/cd 2"});
}

// Plex pitfalls count as for parts side by side: parts in different formats make a doubtful item.
TRIAL("Plan: discs in different formats are doubtful in Plex") {
    const stdfs::path root = nooked("twa-plan-plyty-plex");

    put(root, "Heat (1995)/CD1/a.avi");
    put(root, "Heat (1995)/CD2/b.mkv");

    const Plan made = plan(film(root, Layout::plex));

    SAME(at(made, "Heat (1995)")->standing, Standing::doubtful);
}

// The scan and the lens: a folder with discs is a film in parts, and its content is the first part.
TRIAL("Shelf: discs in subfolders are one version in parts") {
    const stdfs::path root = nooked("twa-polka-plyty");

    put(root, "Heat (1995)/CD1/a.avi");
    put(root, "Heat (1995)/CD2/b.avi");

    const std::vector<Item> items = scanned(root, film(root), coded());

    SAME(items.size(), std::size_t{1});

    if (items.size() != 1) return;

    SAME(items.front().card.identity.title, std::string{"Heat"});
    SAME(slashed(items.front().content.lexically_relative(root)), std::string{"Heat (1995)/CD1/a.avi"});
    SAME(items.front().cuts.size(), std::size_t{1});

    if (items.front().cuts.size() == 1) SAME(items.front().cuts.front().parts.size(), std::size_t{2});
}

// A disc image (VIDEO_TS, BDMV and `.iso`) is a film whose inside is not looked into; the folder goes
// under the layout name whole.
TRIAL("Plan: VIDEO_TS, BDMV and ISO are a film not looked into") {
    const stdfs::path root = nooked("twa-plan-obraz");

    put(root, "Heat.1995.dvd/VIDEO_TS/VTS_01_1.VOB");
    put(root, "Alien 1979 bluray/BDMV/STREAM/00001.m2ts");
    put(root, "Rocky.1976/rocky.iso");

    const Plan made = plan(film(root));

    SAME(told(at(made, "Heat.1995.dvd")->steps), std::string{"Heat.1995.dvd -> Heat (1995)"});
    SAME(told(at(made, "Alien 1979 bluray")->steps), std::string{"Alien 1979 bluray -> Alien (1979)"});
    SAME(told(at(made, "Rocky.1976")->steps), std::string{"Rocky.1976 -> Rocky (1976)"});

    const std::vector<Item> items = scanned(root, film(root), coded());

    SAME(items.size(), std::size_t{3});
}

// Old subtitle formats follow the video like any companion: MicroDVD in `.txt`, the VobSub pair
// `.sub` and `.idx`.
TRIAL("Plan: MicroDVD and VobSub subtitles follow the film") {
    const stdfs::path root = nooked("twa-plan-napisy");

    put(root, "Heat (1995)/heat.dvdrip.avi");
    put(root, "Heat (1995)/heat.dvdrip.txt", "{0}{25}Dzień dobry");
    put(root, "Heat (1995)/heat.dvdrip.sub");
    put(root, "Heat (1995)/heat.dvdrip.idx");

    SAME(told(at(plan(film(root)), "Heat (1995)")->steps),
         std::string{"Heat (1995)/heat.dvdrip.avi -> Heat (1995)/Heat (1995).avi"
                     " | Heat (1995)/heat.dvdrip.idx -> Heat (1995)/Heat (1995).idx"
                     " | Heat (1995)/heat.dvdrip.sub -> Heat (1995)/Heat (1995).sub"
                     " | Heat (1995)/heat.dvdrip.txt -> Heat (1995)/Heat (1995).txt"});
}

// A candidate chosen for a film on discs draws the steps anew: the discs still go into the film
// folder, under the candidate's name, followed by an NFO for the candidate.
TRIAL("Plan: a candidate for a film on discs keeps the discs in the plan") {
    const stdfs::path root = nooked("twa-plan-plyty-kandydat");

    put(root, "Goraczka/CD1/a.avi");
    put(root, "Goraczka/CD2/b.avi");

    Library on = film(root);

    on.described = false;

    Plan made = plan(on);

    std::size_t which = made.placements.size();

    for (std::size_t one = 0; one < made.placements.size(); ++one)
        if (slashed(made.placements[one].from) == "Goraczka") which = one;

    OUGHT(which < made.placements.size());

    if (which == made.placements.size()) return;

    Candidate heat;

    heat.source = "tmdb";
    heat.id = "949";
    heat.card.identity.kind = Kind::movie;
    heat.card.identity.title = "Heat";
    heat.card.identity.years.from = 1995;

    made.placements[which].candidates = {Ranked{heat, 0.9}};

    const Plan picked = chosen(made, which, 0).get();

    SAME(told(picked.placements[which].steps),
         std::string{"Goraczka -> Heat (1995)"
                     " | Heat (1995)/CD1/a.avi -> Heat (1995)/Heat (1995) - part1.avi"
                     " | Heat (1995)/CD2/b.avi -> Heat (1995)/Heat (1995) - part2.avi"
                     " | trash Heat (1995)/CD1 | trash Heat (1995)/CD2"});

    // With descriptions: a new NFO at the end, under the layout name in the film folder.
    made.library.described = true;

    const Plan noted = chosen(made, which, 0).get();
    const std::vector<Step>& steps = noted.placements[which].steps;

    OUGHT(!steps.empty());

    if (const auto* wrote = steps.empty() ? nullptr : std::get_if<Wrote>(&steps.back()); wrote != nullptr) {
        SAME(slashed(wrote->at), std::string{"Heat (1995)/Heat (1995).nfo"});
        OUGHT(wrote->fresh);
    } else {
        OUGHT(false);
    }
}

// A folder with discs whose name yields no title is unknown, like any such folder.
TRIAL("Plan: discs without a title in the folder name are an unknown item") {
    const stdfs::path root = nooked("twa-plan-plyty-bez");

    put(root, "(1995)/CD1/a.avi");
    put(root, "(1995)/CD2/b.avi");

    const Plan made = plan(film(root));
    const Placement* one = at(made, "(1995)");

    OUGHT(one != nullptr);

    if (one != nullptr) SAME(one->standing, Standing::unknown);
}

// The long loops of twa on the pool (a plan, a shelf scan, comparing two films) stop on their own
// once their promise is cancelled: they ask `unwanted` per item. Off the pool nobody rings, and the
// answer is no.
TRIAL("Planning: a cancelled pool job hears it, and outside the pool nothing rings") {
    OUGHT(!twa::unwanted());

    const auto began = std::make_shared<std::atomic<bool>>(false);
    const auto ended = std::make_shared<std::atomic<bool>>(false);

    talcite::Promise<void> job = talcite::run(talcite::io(), [began, ended] {
        began->store(true);

        while (!twa::unwanted()) std::this_thread::sleep_for(std::chrono::milliseconds{1});

        ended->store(true);
    });

    for (int tries = 0; tries < 2000 && !began->load(); ++tries) std::this_thread::sleep_for(std::chrono::milliseconds{1});

    OUGHT(began->load());

    job.cancel();

    for (int tries = 0; tries < 2000 && !ended->load(); ++tries) std::this_thread::sleep_for(std::chrono::milliseconds{1});

    OUGHT(ended->load());
}

// Two films in one folder whose names start alike: the subtitles of Toy.Story.2 continue the name
// of Toy.Story too, but belong to the film with the longest name they continue. Otherwise one film
// would take the other's subtitles, and the other would stop halfway when its own were gone.
TRIAL("Planning: a companion belongs to the film with the longest name it continues") {
    const stdfs::path root = nooked("twa-plan-podobne-nazwy");

    for (const char* one : {"Toy.Story.mkv", "Toy.Story.en.srt", "Toy.Story.nfo", "Toy.Story.2.mkv", "Toy.Story.2.srt", "heat.mkv",
                            "heat.srt", "heat.wave.mkv", "heat.wave.srt"})
        put(root, one);

    const Plan made = plan(film(root));

    SAME(told(at(made, "Toy.Story.mkv")->steps), std::string{"made Toy Story | Toy.Story.mkv -> Toy Story/Toy Story.mkv"
                                                             " | Toy.Story.en.srt -> Toy Story/Toy Story.en.srt"
                                                             " | Toy.Story.nfo -> Toy Story/Toy Story.nfo"});
    SAME(told(at(made, "Toy.Story.2.mkv")->steps), std::string{"made Toy Story 2 | Toy.Story.2.mkv -> Toy Story 2/Toy Story 2.mkv"
                                                               " | Toy.Story.2.srt -> Toy Story 2/Toy Story 2.srt"});
    SAME(told(at(made, "heat.mkv")->steps), std::string{"made heat | heat.mkv -> heat/heat.mkv | heat.srt -> heat/heat.srt"});
    SAME(told(at(made, "heat.wave.mkv")->steps),
         std::string{"made heat wave | heat.wave.mkv -> heat wave/heat wave.mkv | heat.wave.srt -> heat wave/heat wave.srt"});
}

// A film folder with Emby's extras folder "Specials" is a film, not a series without episodes; and
// the "._" shadow that macOS leaves next to a file on an SMB share is no second film, so the folder
// with its poster and NFO moves whole instead of being split as a bag.
TRIAL("Planning: Specials with extras is a film folder, and a ._ file is no second film") {
    const stdfs::path root = nooked("twa-plan-specials-cien");

    for (const char* one : {"Heat (1995)/Heat (1995).mkv", "Heat (1995)/Specials/featurette.mkv", "Alien.1979.1080p/Alien.1979.1080p.mkv",
                            "Alien.1979.1080p/._Alien.1979.1080p.mkv", "Alien.1979.1080p/poster.jpg", "Alien.1979.1080p/movie.nfo"})
        put(root, one);

    const Plan made = plan(film(root));

    SAME(made.placements.size(), std::size_t{2});
    OUGHT(at(made, "Heat (1995)") != nullptr && at(made, "Heat (1995)")->recognition->identity.kind == Kind::movie);
    OUGHT(at(made, "Alien.1979.1080p") != nullptr);
    SAME(told(at(made, "Alien.1979.1080p")->steps),
         std::string{"Alien.1979.1080p -> Alien (1979) | Alien (1979)/Alien.1979.1080p.mkv -> Alien (1979)/Alien (1979).mkv"});
}

// A film whose target stands under another spelling: on a case-sensitive disk "heat (1995)" and
// "Heat (1995)" are two folders, but a share seen from Windows or macOS, and the media server, take
// them for one. The loose film is then a clash instead of a second folder beside the first; a folder
// renamed only in case is no clash with itself.
TRIAL("Planning: a target that stands under another spelling is taken") {
    const stdfs::path root = nooked("twa-plan-wielkosc-liter");

    put(root, "heat (1995)/heat (1995).mkv");
    put(root, "Heat.1995.mkv");
    put(root, "alien (1979)/Alien (1979).mkv");

    const Plan made = plan(film(root));

    SAME(at(made, "Heat.1995.mkv")->standing, Standing::clashing);
    OUGHT(at(made, "alien (1979)")->standing != Standing::clashing);
}

// A folder that moves as a whole is checked inside too: its renames run after the move, so their
// targets are looked for where they stand now. An old, unrelated "Heat (1995).srt" in the folder is
// a clash before anything moves, not a stop halfway with the video renamed and the rest not.
TRIAL("Planning: the renames inside a folder that moves are checked against its content") {
    const stdfs::path root = nooked("twa-plan-wnetrze");

    put(root, "Heat.1995.1080p/Heat.1995.1080p.mkv");
    put(root, "Heat.1995.1080p/Heat.1995.1080p.srt");
    put(root, "Heat.1995.1080p/Heat (1995).srt");

    const Plan made = plan(film(root));

    SAME(at(made, "Heat.1995.1080p")->standing, Standing::clashing);
}

// A hard link, as Radarr makes them, under the exact name a rename aims at is the same file but an
// entry of its own: the rename would meet it, so it is a clash, not the item renamed onto itself.
TRIAL("Planning: a hard link under the target's name is a clash") {
    const stdfs::path root = nooked("twa-plan-twarde-dowiazanie");

    put(root, "Heat.1995.1080p/Heat.1995.1080p.mkv");
    put(root, "Heat.1995.1080p/Heat.1995.1080p.srt");

    std::error_code why;

    stdfs::create_hard_link(root / "Heat.1995.1080p/Heat.1995.1080p.srt", root / "Heat.1995.1080p/Heat (1995).srt", why);

    OUGHT(!why);
    SAME(at(plan(film(root)), "Heat.1995.1080p")->standing, Standing::clashing);
}

// A series whose seasons are called in Polish, with episodes named by their codes alone, is one
// series in every layout, tidied up or dropped in: its seasons are its seasons, and tidying names
// them as the layout does.
TRIAL("Plan: a series with seasons named Sezon 1, Sezon 2 is one series in every layout") {
    for (const Layout layout : {Layout::plex, Layout::neutral, Layout::jellyfin}) {
        const stdfs::path root = nooked("twa-plan-sezony-" + std::string{convention(layout).name});

        put(root, "Mój serial/Sezon 1/S01E01 - Początek.mkv");
        put(root, "Mój serial/Sezon 1/S01E02 - Drugi.mkv");
        put(root, "Mój serial/Sezon 2/S02E01 - Powrót.mkv");

        const Plan made = plan(film(root, layout));

        SAME(made.placements.size(), std::size_t{1});

        const Placement& one = made.placements.front();

        OUGHT(one.recognition && one.recognition->identity.kind == Kind::series);
        SAME(one.recognition->identity.title, std::string{"Mój serial"});
        SAME(one.parts.size(), std::size_t{3});
        OUGHT(told(one.steps).find("Mój serial/Sezon 2 -> Mój serial/Season 02") != std::string::npos);
        OUGHT(told(one.steps).find("Mój serial/Season 02/S02E01 - Powrót.mkv -> Mój serial/Season 02/Mój serial S02E01 - Powrót.mkv") !=
              std::string::npos);

        // Dropped in from outside it is one series too.
        const stdfs::path down = nooked("twa-plan-sezony-wrzut-" + std::string{convention(layout).name});
        const stdfs::path shelf = nooked("twa-plan-sezony-polka-" + std::string{convention(layout).name});

        put(down, "Mój serial/Sezon 1/S01E01 - Początek.mkv");
        put(down, "Mój serial/Sezon 2/S02E01 - Powrót.mkv");

        const Plan drop = dropped(film(shelf, layout), {down / talcite::fs::from_string("Mój serial")}, shelf, false, coded()).get();

        SAME(drop.placements.size(), std::size_t{1});
        OUGHT(drop.placements.front().recognition && drop.placements.front().recognition->identity.kind == Kind::series);
        SAME(drop.placements.front().parts.size(), std::size_t{2});
    }
}

// An NFO that gives only `<year>`, as Kodi and tinyMediaManager often write it, gives the year a
// name lacks, and with the title high certainty; `<premiered>` goes first when both are there, and
// a year that is no year counts for nothing.
TRIAL("Recognition: the year of an NFO's <year> when it has no premiere date") {
    const stdfs::path root = nooked("twa-rozpoznanie-rok-nfo");
    const Library on = film(root);

    put(root, "Jaws/Jaws.nfo", "<movie><title>Jaws</title><year>1975</year></movie>");
    put(root, "Duel/Duel.nfo", "<movie><title>Duel</title><year>1999</year><premiered>1971-11-13</premiered></movie>");
    put(root, "Hook/Hook.nfo", "<movie><title>Hook</title><year>ninety-one</year></movie>");

    const Recognition jaws = known(put(root, "Jaws/Jaws.mkv"), on);
    const Recognition duel = known(put(root, "Duel/Duel.mkv"), on);
    const Recognition hook = known(put(root, "Hook/Hook.mkv"), on);

    SAME(jaws.identity.years.from, std::optional<int>{1975});
    SAME(jaws.certainty, Certainty::high);
    SAME(duel.identity.years.from, std::optional<int>{1971});
    OUGHT(!hook.identity.years.from.has_value());
    SAME(hook.certainty, Certainty::low);
}
