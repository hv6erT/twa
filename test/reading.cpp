#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "titles.hpp"

#include "tal/testing.hpp"

// The title and the year of a work's name (`readings`): the tidy form, release names with their
// tags, the shell around them, and the readings a choice leaves for the sources to decide; the
// tags by their words and shapes (`tag_of`), and the title of an episode after its code
// (`untailed`).

using namespace twa::shelf;

namespace {

// The readings of a name, each as "title|year", with nothing after the bar for no year.
std::vector<std::string> spelled_out(std::string_view name) {
    std::vector<std::string> made;

    for (const Named& one : readings(name)) made.push_back(one.title + "|" + (one.years.from ? std::to_string(*one.years.from) : ""));

    return made;
}

// The readings of a name in one line, separated by " ; ", so that a failure shows them all.
std::string read(std::string_view name) {
    std::string made;

    for (const std::string& one : spelled_out(name)) made += (made.empty() ? "" : " ; ") + one;

    return made;
}

// The likeliest reading of a name, as "title|year".
std::string likeliest(std::string_view name) {
    const std::vector<std::string> all = spelled_out(name);

    return all.empty() ? std::string{} : all.front();
}

// Whether a reading after the likeliest one is `wanted`.
bool offered(std::string_view name, const std::string& wanted) {
    const std::vector<std::string> all = spelled_out(name);

    for (std::size_t at = 1; at < all.size(); ++at)
        if (all[at] == wanted) return true;

    return false;
}

}

// A tidy name has the one reading its writer meant, with a range of years for a series; a
// catalogue's article behind a comma goes back in front, and an "aka" gives both titles.
TRIAL("Titles: a tidy name has the reading its writer meant") {
    SAME(read("Heat (1995)"), std::string{"Heat|1995"});
    SAME(readings("Show (2001-2004)").front().years, (Years{2001, 2004}));
    SAME(read("Matrix, The (1999)"), std::string{"The Matrix|1999"});
    SAME(read("Ringu aka The Ring (1998)"), std::string{"Ringu|1998 ; The Ring|1998"});
    SAME(read("Amelie, Le Fabuleux Destin (2001)"), std::string{"Amelie, Le Fabuleux Destin|2001"});
    SAME(read("Kimi no Na wa (2016) [BD 1080p HEVC FLAC]"), std::string{"Kimi no Na wa|2016"});
    OUGHT(readings("").empty());
    OUGHT(readings("[GRP]").empty());
}

// The names of releases: the year is the last one before the first strong tag, never the first
// word, and the title is what precedes it, also in other scripts and with dots for spaces.
TRIAL("Titles: a release name gives its title and year") {
    SAME(likeliest("The.Matrix.1999.1080p.BluRay.x264-SPARKS"), std::string{"The Matrix|1999"});
    SAME(likeliest("Heat_1995_DVDRip"), std::string{"Heat|1995"});
    SAME(likeliest("Dyrygent. 1979. Film-edited"), std::string{"Dyrygent|1979"});
    SAME(likeliest("1917.2019.1080p.WEB-DL"), std::string{"1917|2019"});
    SAME(likeliest("2001.A.Space.Odyssey.1968.1080p"), std::string{"2001 A Space Odyssey|1968"});
    SAME(likeliest("Blade.Runner.2049.2017.2160p.UHD"), std::string{"Blade Runner 2049|2017"});
    SAME(likeliest("Mr. Smith Goes to Washington 1939"), std::string{"Mr. Smith Goes to Washington|1939"});
    SAME(likeliest("Rejs 1970 polski film"), std::string{"Rejs|1970"});
    SAME(likeliest("Сталкер.1979.BDRip.720p"), std::string{"Сталкер|1979"});
    SAME(likeliest("Inception.2010.1080p.BluRay.DTS-HD.MA.5.1.x264-GRP"), std::string{"Inception|2010"});
    SAME(likeliest("Heat 1995 1080p.BluRay.x264"), std::string{"Heat|1995"});
    SAME(likeliest("1917"), std::string{"1917|"});
}

// A weak tag before the year is a word of the title; an edition right before the year ends the
// title, and the title with it is the next reading.
TRIAL("Titles: a weak tag before the year is a word of the title, an edition is not") {
    SAME(likeliest("The.Web.2013.1080p"), std::string{"The Web|2013"});
    SAME(likeliest("The.Extended.Family.2018.720p"), std::string{"The Extended Family|2018"});
    SAME(likeliest("The.Proper.Way.2010.DVDRip"), std::string{"The Proper Way|2010"});
    SAME(likeliest("Mr.Web.Dl.2015"), std::string{"Mr Web Dl|2015"});
    SAME(likeliest("Step.Up.3D.2010.720p"), std::string{"Step Up 3D|2010"});
    SAME(likeliest("Ghost.in.the.Shell.2.0.2008.1080p"), std::string{"Ghost in the Shell 2.0|2008"});
    SAME(likeliest("Lektor 2008"), std::string{"Lektor|2008"});
    SAME(likeliest("Uncut.Gems.2019.1080p"), std::string{"Uncut Gems|2019"});

    SAME(likeliest("Heat.Extended.1995.1080p"), std::string{"Heat|1995"});
    OUGHT(offered("Heat.Extended.1995.1080p", "Heat Extended|1995"));
    SAME(likeliest("Alien Directors Cut 1979 720p"), std::string{"Alien|1979"});
    SAME(likeliest("Die.Hard.1988.REMASTERED.Open.Matte.1080p"), std::string{"Die Hard|1988"});
}

// Without a year the tail starts at the first strong tag, or earlier at a tag that only tags
// follow; a weak tag among words stays in the title, and the title up to the strong tag is the next
// reading.
TRIAL("Titles: without a year the tail starts where only tags follow") {
    SAME(likeliest("Heat.AMZN.WEB-DL.DDP5.1.H.264-NTb"), std::string{"Heat|"});
    SAME(likeliest("Heat.IMAX.2160p"), std::string{"Heat|"});
    SAME(likeliest("Heat.H.264.AAC2.0"), std::string{"Heat|"});
    SAME(likeliest("Heat.HDTS.XViD"), std::string{"Heat|"});
    SAME(likeliest("Heat.CAM"), std::string{"Heat|"});
    SAME(likeliest("Heat.NAPISY.PL.720p"), std::string{"Heat|"});
    SAME(likeliest("Heat Lektor PL"), std::string{"Heat|"});
    SAME(likeliest("Heat.3D.HSBS.1080p"), std::string{"Heat|"});
    SAME(likeliest("Heat.DoVi.HDR10+.2160p"), std::string{"Heat|"});
    SAME(likeliest("Heat.READNFO.DVDRip"), std::string{"Heat|"});
    SAME(likeliest("Heat.Open.Matte.1080p"), std::string{"Heat|"});
    SAME(likeliest("Seksmisja.PL"), std::string{"Seksmisja|"});
    SAME(likeliest("The.Extended.Family.1080p"), std::string{"The Extended Family|"});

    SAME(likeliest("Ghost in the Shell 2.0"), std::string{"Ghost in the Shell|"});
    OUGHT(offered("Ghost in the Shell 2.0", "Ghost in the Shell 2.0|"));
    SAME(likeliest("Alien Directors Cut"), std::string{"Alien|"});
    OUGHT(offered("Alien Directors Cut", "Alien Directors Cut|"));
}

// Brackets hold marks, groups and tags, and the lenticular ones of Chinese releases too; a group in
// parentheses that starts with a tag is a part of the tail; a year set apart goes before a bare
// one.
TRIAL("Titles: brackets and parentheses around tags are left out") {
    SAME(likeliest("[SubsPlease] Suzume no Tojimari (1080p) [ABCD1234]"), std::string{"Suzume no Tojimari|"});
    SAME(likeliest("Inception (2010) (1080p BluRay x265 10bit AAC 5.1 Tigole)"), std::string{"Inception|2010"});
    SAME(likeliest("[YTS.MX] Inception (2010) [1080p] [BluRay] [5.1]"), std::string{"Inception|2010"});
    SAME(likeliest("Heat (1080p BluRay)"), std::string{"Heat|"});
    SAME(likeliest("Heat (1995) (Remastered)"), std::string{"Heat|1995"});
    SAME(likeliest("Blade Runner (1982) (The Final Cut)"), std::string{"Blade Runner|1982"});
    SAME(likeliest("Kiler [1997] [DVDRip] [Lektor PL]"), std::string{"Kiler|1997"});
    SAME(likeliest("\xE3\x80\x90\xE9\xAB\x98\xE6\xB8\x85\xE3\x80\x91\xE9\x9C\xB8\xE7\x8E\x8B\xE5\x88\xAB\xE5\xA7\xAC.1993.1080p"),
         std::string{"\xE9\x9C\xB8\xE7\x8E\x8B\xE5\x88\xAB\xE5\xA7\xAC|1993"});
    SAME(likeliest("Heat (1995) - 2009 Remaster"), std::string{"Heat|1995"});
    SAME(likeliest("Psy (1992) [Lektor PL] [1080p]"), std::string{"Psy|1992"});
}

// The address of a site, before the title or in parentheses after it, is no part of the title; a
// Polish title with the language after a dot is not a site.
TRIAL("Titles: the addresses of sites are left out") {
    SAME(likeliest("www.TamilBlasters.xyz - Heat (1995)"), std::string{"Heat|1995"});
    SAME(likeliest("www.Torrenting.com - The Matrix 1999 1080p"), std::string{"The Matrix|1999"});
    SAME(likeliest("www.Torrent9.com.Heat.1995.1080p"), std::string{"Heat|1995"});
    SAME(likeliest("Heat.1995.1080p-[rarbg.to]"), std::string{"Heat|1995"});
    SAME(likeliest("Heat 1995 (www.filmy.pl)"), std::string{"Heat|1995"});
    SAME(likeliest("Heat 1995 4.37GB"), std::string{"Heat|1995"});
    SAME(likeliest("Kiler.1997.PL.DVDRip"), std::string{"Kiler|1997"});
}

// A year in front of the title counts when parentheses or a dash set it apart; the year of a date
// counts as the year.
TRIAL("Titles: a year in front of the title, and the year of a date") {
    SAME(likeliest("1999 - The Matrix"), std::string{"The Matrix|1999"});
    OUGHT(offered("1999 - The Matrix", "1999 - The Matrix|"));
    SAME(read("(1999) The Matrix"), std::string{"The Matrix|1999"});
    SAME(likeliest("The Matrix (1999.1080p)"), std::string{"The Matrix|1999"});
    SAME(likeliest("The Matrix 1999-03-31"), std::string{"The Matrix|1999"});
    SAME(likeliest("The.Matrix.1999.03.31.720p"), std::string{"The Matrix|1999"});
}

// A bare year at the end of the title may be its last word: the title with it, without a year, is
// the next reading; so is the first of several years. A year that words follow is only a year.
TRIAL("Titles: a number at the end of the title is another reading") {
    SAME(read("Blade.Runner.2049.1080p.BluRay"), std::string{"Blade Runner|2049 ; Blade Runner 2049|"});
    SAME(read("Death Race 2000"), std::string{"Death Race|2000 ; Death Race 2000|"});
    OUGHT(offered("Wonder.Woman.1984.2160p.WEB", "Wonder Woman 1984|"));
    OUGHT(offered("Class.of.1984.DVDRip", "Class of 1984|"));
    OUGHT(offered("Blade.Runner.1982.Final.Cut.2007.1080p", "Blade Runner|1982"));
    SAME(read("Rejs 1970 polski film"), std::string{"Rejs|1970"});
    SAME(read("Heat (1995) PL"), std::string{"Heat|1995"});
}

// Tags by their words and by their shapes, with a release group after a dash; the weak ones are
// words of titles too, and an ordinary word is no tag.
TRIAL("Titles: tags by their words and shapes") {
    const auto role = [](std::string_view token) { return tag_of(token) ? std::optional<Role>{tag_of(token)->role} : std::nullopt; };
    const auto weak = [](std::string_view token) { return tag_of(token) && tag_of(token)->weak; };

    SAME(role("1080p"), std::optional<Role>{Role::resolution});
    SAME(role("2160P"), std::optional<Role>{Role::resolution});
    SAME(role("4K"), std::optional<Role>{Role::resolution});
    SAME(role("x264-GRP"), std::optional<Role>{Role::codec});
    SAME(role("H.265"), std::optional<Role>{Role::codec});
    SAME(role("DDP5.1"), std::optional<Role>{Role::sound});
    SAME(role("DD+7.1"), std::optional<Role>{Role::sound});
    SAME(role("AAC2.0"), std::optional<Role>{Role::sound});
    SAME(role("WEB-DL"), std::optional<Role>{Role::source});
    SAME(role("WEB-DL-GRP"), std::optional<Role>{Role::source});
    SAME(role("AMZN"), std::optional<Role>{Role::service});
    SAME(role("PLSUBBED"), std::optional<Role>{Role::language});
    SAME(role("Film-edited"), std::optional<Role>{Role::edition});
    SAME(role("10-bit"), std::optional<Role>{Role::picture});
    SAME(role("4.37GB"), std::optional<Role>{Role::size});

    OUGHT(weak("Web"));
    OUGHT(weak("Extended"));
    OUGHT(weak("PL"));
    OUGHT(weak("5.1"));
    OUGHT(!weak("BluRay"));
    OUGHT(!tag_of("Heat").has_value());
    OUGHT(!tag_of("Cut").has_value());
    OUGHT(!tag_of("2049").has_value());
}

// The title of an episode after its code loses the release tail by the same rules, in a name with
// dots for spaces; a tidy one stays whole.
TRIAL("Titles: the title of an episode loses its release tail") {
    SAME(untailed(".Pilot.720p.HDTV.x264-GRP"), std::string{"Pilot"});
    SAME(untailed(".The.Bridge.DDP5.1.H.264-NTb"), std::string{"The Bridge"});
    SAME(untailed(".PROPER.720p.HDTV"), std::string{});
    SAME(untailed(".720p.HDTV"), std::string{});
    SAME(untailed(" - Into the Web"), std::string{"Into the Web"});
    SAME(untailed(" - Dama w woalce [720p]"), std::string{"Dama w woalce"});
    SAME(untailed(" - Samotny Dom [cz\xC4\x99\xC5\x9B\xC4\x87 I, HD]"), std::string{"Samotny Dom"});
}

// What is left of a release's tags torn from their brackets ("720p]" of "[720p]") is no episode
// title, in a name with spaces and in one with dots, nor are tags alone in the spaced form twa
// writes; a weak tag ("Web") and a number ("100") may be titles, and a title with a tag in its
// words stays whole. A parenthesis or a bracket that a cut left open or closed goes from a title,
// and so do parentheses at the end that hold only tags.
TRIAL("Titles: an episode title that is only the tags of a release is none") {
    SAME(untailed(" 720p]"), std::string{});
    SAME(untailed("720p]"), std::string{});
    SAME(untailed(" [720p]"), std::string{});
    SAME(untailed(" - 1080p WEB-DL"), std::string{});
    SAME(spaced_title("720p]"), std::string{});
    SAME(spaced_title("[720p]"), std::string{});
    SAME(spaced_title("1080p WEB-DL x264 - DTS"), std::string{});
    SAME(spaced_title("1080p WEB"), std::string{});
    SAME(spaced_title("Web"), std::string{"Web"});
    SAME(spaced_title("Extended"), std::string{"Extended"});
    SAME(spaced_title("100"), std::string{"100"});
    SAME(spaced_title("Into the Web"), std::string{"Into the Web"});
    SAME(spaced_title("The 1080p Affair"), std::string{"The 1080p Affair"});
    SAME(spaced_title("Dama w woalce [720p]"), std::string{"Dama w woalce"});
    SAME(spaced_title("Dama w woalce]"), std::string{"Dama w woalce"});
    SAME(spaced_title("[Dama w woalce"), std::string{"Dama w woalce"});

    // Parentheses at the end that hold only tags go; ones with words or a year stay.
    SAME(untailed(" - Chrzciny (1080p)"), std::string{"Chrzciny"});
    SAME(untailed(" - Chrzciny (1080p) (WEB-DL)"), std::string{"Chrzciny"});
    SAME(spaced_title("Chrzciny (720p HDTV)"), std::string{"Chrzciny"});
    SAME(spaced_title("Samotny Dom (cz\xC4\x99\xC5\x9B\xC4\x87 I)"), std::string{"Samotny Dom (cz\xC4\x99\xC5\x9B\xC4\x87 I)"});
    SAME(spaced_title("Powr\xC3\xB3t (1990)"), std::string{"Powr\xC3\xB3t (1990)"});
    SAME(spaced_title("(1080p)"), std::string{});

    OUGHT(release_only("720p"));
    OUGHT(release_only("720p]"));
    OUGHT(release_only("1080p - BluRay"));
    OUGHT(!release_only(""));
    OUGHT(!release_only("-"));
    OUGHT(!release_only("Web"));
    OUGHT(!release_only("Extended PL"));
    OUGHT(!release_only("Pilot 720p"));
}

// A version's label says what the version is when its words are tags, words of a version in a
// language of twa, years, dashes and the small words between them, at least one of the first two;
// what a site or a copy leaves in a name says nothing.
TRIAL("Titles: a version's label that says what the version is") {
    OUGHT(descriptive("1080p"));
    OUGHT(descriptive("Extended"));
    OUGHT(descriptive("Director's Cut"));
    OUGHT(descriptive("2009 Remaster"));
    OUGHT(descriptive("Versi\xC3\xB3n del director"));
    OUGHT(descriptive("WERSJA RE\xC5\xBBYSERSKA"));
    OUGHT(descriptive("\xD0\xA0\xD0\xB5\xD0\xB6\xD0\xB8\xD1\x81\xD1\x81\xD1\x91\xD1\x80\xD1\x81\xD0\xBA\xD0\xB0\xD1\x8F "
                      "\xD0\xB2\xD0\xB5\xD1\x80\xD1\x81\xD0\xB8\xD1\x8F"));
    OUGHT(descriptive("\xEA\xB0\x90\xEB\x8F\x85\xED\x8C\x90"));
    OUGHT(descriptive("Lektor PL"));
    OUGHT(descriptive("(Wersja re\xC5\xBCyserska)"));
    OUGHT(descriptive("Wersja re\xC5\xBCyserska, 1080p"));
    OUGHT(!descriptive("Bajeczki24, ogl\xC4\x85" "daj za darmo_2026-10-29_14-37-55-copy"));
    OUGHT(!descriptive("copy"));
    OUGHT(!descriptive("2"));
    OUGHT(!descriptive("2009"));
    OUGHT(!descriptive("of the"));
    OUGHT(!descriptive(""));
}

// A folder may describe the work in parentheses after its title: a range of years with words after
// it, or another title before the year, which is the next reading.
TRIAL("Titles: a description in parentheses after the title") {
    SAME(read("Poirot (1989-2013, serial)"), std::string{"Poirot|1989"});
    SAME(likeliest("Zadzwo\xC5\x84 do Saula (Better Call Saul, 2015, serial)"), std::string{"Zadzwo\xC5\x84 do Saula|2015"});
    OUGHT(offered("Zadzwo\xC5\x84 do Saula (Better Call Saul, 2015, serial)", "Better Call Saul|2015"));
    SAME(read("Dark (2017-2020)"), std::string{"Dark|2017"});
}

// A name whose words are joined by dashes reads like one with dots for spaces: the dashes of tags,
// dates and ranges of years stay, a real hyphen of the title goes, and a name with dots for spaces
// or a single dash keeps its dashes; an episode title after the code loses its tail the same way.
TRIAL("Titles: dashes for spaces") {
    SAME(likeliest("The-Dark-Knight-2008-1080p-BluRay-x264"), std::string{"The Dark Knight|2008"});
    SAME(likeliest("the-dark-knight-2008"), std::string{"the dark knight|2008"});
    SAME(likeliest("Mission-Impossible-Fallout-2018-2160p-WEB-DL-DDP5.1-HDR-HEVC-GRP"), std::string{"Mission Impossible Fallout|2018"});
    SAME(likeliest("Pulp-Fiction-1080p-WEB-DL-GRP"), std::string{"Pulp Fiction|"});
    SAME(likeliest("Blade-Runner-2049-2017-1080p"), std::string{"Blade Runner 2049|2017"});
    SAME(likeliest("Ojciec-chrzestny-1972-PL-1080p"), std::string{"Ojciec chrzestny|1972"});
    SAME(likeliest("Spider-Man-2002"), std::string{"Spider Man|2002"});
    SAME(likeliest("Poirot-1989-2013"), std::string{"Poirot|1989"});
    SAME(likeliest("Koncert-1999-03-31-1080p"), std::string{"Koncert|1999"});
    SAME(likeliest("The.Dark.Knight.2008.1080p.WEB-DL-GRP"), std::string{"The Dark Knight|2008"});
    SAME(likeliest("Spider-Man.2002.1080p"), std::string{"Spider-Man|2002"});
    SAME(likeliest("X-Men (2000)"), std::string{"X-Men|2000"});
    SAME(untailed("-Pilot-720p-HDTV-x264-GRP"), std::string{"Pilot"});
}

// A name carries no title when a ripping tool made it up, or when it holds only strong tags,
// dashes and numbers; a year, a weak tag and any word are content.
TRIAL("Titles: a name without content") {
    for (const char* one : {"title_t00", "Title_T03", "title00", "B1_t00", "a12_t001", "VTS_01_1", "00001", "1080p", "[GRP] 1080p x264",
                            "01 - 1080p", "", "[GRP]"})
        OUGHT(contentless(one));

    for (const char* one : {"1984", "Web", "Heat", "title", "title_t0", "B_t00", "VTS_1_1", "Heat_t00", "T2", "2001 1080p"})
        OUGHT(!contentless(one));
}
