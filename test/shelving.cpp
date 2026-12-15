#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/secrets.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "library.hpp"
#include "options.hpp"
#include "said.hpp"
#include "shelving.hpp"
#include "sources.hpp"

// A folder of a library of films, recognized in the background from what the disk says: each film
// or folder of one in place, to be moved, to be decided or unknown, its title, year and length, the
// counts under the table, which sift the rows, and Esc, which stops the recognition.

namespace {

using namespace std::chrono_literals;
using tal::Path;
using tal::testing::Scene;
using twa::FolderCard;
using twa::FolderView;
using twa::Standing;
using twa::trial::Desk;

// A view of `card` put in `document`.
FolderView& viewed(tal::Document& document, const std::shared_ptr<FolderCard>& card) { return static_cast<FolderView&>(document.children().add(card->viewed())); }

// The library of films /Filmy of the disk of `desk`, for Jellyfin: a film in place with its
// description, one to be moved, one without a year, a snapshot, a series of two episodes, a note
// and a folder beside it outside the library.
void shelve(Desk& desk) {
    desk.make_folder("/Filmy/Alien (1979)");
    desk.write_file("/Filmy/Alien (1979)/Alien (1979).mkv", std::string(50, 'a'));
    desk.write_file("/Filmy/Alien (1979)/Alien (1979).nfo", "<movie><title>Alien</title><runtime>117</runtime></movie>");
    desk.write_file("/Filmy/Alien (1979)/0-zwiastun.mkv", "z");
    desk.write_file("/Filmy/Diuna.2021.2160p.WEB-DL.mkv", "d");
    desk.write_file("/Filmy/Heat [1080p].mkv", "h");
    desk.write_file("/Filmy/VID_2024_wesele.mp4", "v");
    desk.make_folder("/Filmy/Poirot (1989-2013)/Season 01");
    desk.write_file("/Filmy/Poirot (1989-2013)/Season 01/Poirot S01E01 - The Adventure of the Clapham Cook.mkv", "1");
    desk.write_file("/Filmy/Poirot (1989-2013)/Season 01/Poirot S01E02 - Murder in the Mews.mkv", "2");
    desk.write_file("/Filmy/notatki.txt", "n");
    desk.make_folder("/Inne");
    desk.write_file("/Inne/Heat [1080p].mkv", "h");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
}

// The state `card` gives the entry `name`, or waiting for one it does not recognize.
Standing standing(const FolderCard& card, const std::string& name) {
    const twa::Recognized* known = card.recognition() != nullptr ? card.recognition()->of(name) : nullptr;

    return known != nullptr ? known->standing : Standing::waiting;
}

}

// The signs of the states, the snapshots of cameras and the length in a description.
TRIAL("Shelving: the signs, the snapshots and the length of a description") {
    SAME(std::string{twa::standing_sign(Standing::placed)}, std::string{"✔"});
    SAME(std::string{twa::standing_sign(Standing::moving)}, std::string{"→"});
    SAME(std::string{twa::standing_sign(Standing::deciding)}, std::string{"?"});
    SAME(std::string{twa::standing_sign(Standing::unknown)}, std::string{"·"});
    SAME(std::string{twa::standing_sign(Standing::waiting)}, std::string{"⧗"});

    for (const char* one : {"VID_20240512.mp4", "IMG_1234.MOV", "DSC01234.avi", "PXL_20230101_101010.mp4", "20240512_183000.mp4"}) OUGHT(twa::snapshot(one));

    for (const char* one : {"Alien (1979).mkv", "Diuna.2021.mkv", "Vidocq (2001).mkv", "2001 - A Space Odyssey.mkv"}) OUGHT(!twa::snapshot(one));

    SAME(twa::runtime_of("<movie><runtime>117</runtime></movie>"), std::string{"1:57"});
    SAME(twa::runtime_of("<runtime> 45 </runtime>"), std::string{"0:45"});
    SAME(twa::runtime_of("<runtime>2h</runtime>"), std::string{});
    SAME(twa::runtime_of("<runtime>0</runtime>"), std::string{});
    SAME(twa::runtime_of("<movie/>"), std::string{});
}

// A folder of a library of films shows the state of each film or folder of one, then the name,
// the title, the year and the length; the note has no state. The counts under the table say how
// many stand each way, and a click on one shows only those, again all. A folder outside a library
// shows plain entries.
TRIAL("Shelving: a folder of a library, its entries recognized and counted") {
    Desk desk;
    Scene scene{{.screen = {120, 20}}};
    tal::Document document{scene.time()};

    shelve(desk);

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"});
    FolderCard& folder = *card;

    (void)viewed(document, card);
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(folder.recognition() != nullptr && !folder.recognition()->running());
    SAME(standing(folder, "Alien (1979)"), Standing::placed);
    SAME(standing(folder, "Diuna.2021.2160p.WEB-DL.mkv"), Standing::moving);
    SAME(standing(folder, "Heat [1080p].mkv"), Standing::deciding);
    SAME(standing(folder, "VID_2024_wesele.mp4"), Standing::unknown);
    OUGHT(standing(folder, "Poirot (1989-2013)") == Standing::placed || standing(folder, "Poirot (1989-2013)") == Standing::moving);
    OUGHT(folder.recognition()->of("notatki.txt") == nullptr);
    OUGHT(folder.recognition()->of(".twa") == nullptr);
    SAME(folder.recognition()->of("Alien (1979)")->length, std::string{"1:57"});
    SAME(folder.recognition()->of("Alien (1979)")->now, std::string{"Alien (1979)/Alien (1979).mkv"});
    SAME(folder.recognition()->of("Poirot (1989-2013)")->episodes, std::size_t{2});
    SAME(folder.recognition()->of("Diuna.2021.2160p.WEB-DL.mkv")->target, std::string{"Diuna (2021)/Diuna (2021).mkv"});

    OUGHT(scene.where(twa::said::shelf::state()).has_value());
    OUGHT(scene.where("Diuna  ").has_value() || scene.where("Diuna ").has_value());
    OUGHT(scene.where(twa::said::shelf::undecided("Heat")).has_value());
    OUGHT(scene.where("1:57").has_value());

    const std::string placed = "✔ " + twa::said::shelf::placed(std::to_string(folder.recognition()->counted(Standing::placed)));
    const std::string moving = "→ " + twa::said::shelf::moving("1");
    const std::optional<tal::Spot> count = scene.where(moving);

    OUGHT(scene.where(placed).has_value());
    OUGHT(scene.where("? " + twa::said::shelf::deciding("1")).has_value());
    OUGHT(scene.where("· " + twa::said::shelf::unknown("1")).has_value());
    OUGHT(count.has_value());

    const std::vector<std::string> all = folder.names();

    scene.click(*count);
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(folder.sifted(), std::optional<Standing>{Standing::moving});
    SAME(folder.names(), (std::vector<std::string>{"..", "Diuna.2021.2160p.WEB-DL.mkv"}));

    scene.wait(1s);
    scene.click(*count);
    scene.wait(0ms);

    OUGHT(!folder.sifted());
    SAME(folder.names(), all);

    folder.go(Path{"/Inne"});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(folder.recognition() == nullptr);
    OUGHT(!scene.where(twa::said::shelf::state()).has_value());
}

// One series in folders of the years its seasons came out: of one series when the seasons of the
// earlier year all come before those of the later, joined into the folder of the first year; a
// remake (its first season again) is another, and so is one a source knows by another number.
// Coming in, a later season finds the series in the library; one of its own folder finds none.
TRIAL("Shelving: one series under the years of its seasons") {
    const auto series = [](const std::string& folder, int year, std::vector<int> seasons) {
        twa::Recognized made{Standing::placed, {}, folder + "/Season 01/Nazwa S01E01.mkv", folder + "/Season 01/Nazwa S01E01.mkv"};

        made.name.title = "Nazwa";
        made.name.year = year;
        made.episodes = seasons.size();
        made.seasons = std::move(seasons);

        return made;
    };
    const twa::Recognized first = series("Nazwa (2016)", 2016, {1, 2});
    const twa::Recognized third = series("Nazwa (2020)", 2020, {3, 4});
    const twa::Recognized fifth = series("Nazwa (2022)", 2022, {5});
    const twa::Recognized remake = series("Nazwa (2024)", 2024, {1});

    OUGHT(twa::same_series(first, third));
    OUGHT(twa::same_series(fifth, first));
    OUGHT(!twa::same_series(first, remake));
    OUGHT(!twa::same_series(series("Nazwa (2020)", 2020, {2, 3}), first));

    twa::Recognized numbered = third;

    numbered.known = {{"tmdb", "1"}};

    twa::Recognized other = first;

    other.known = {{"tmdb", "2"}};

    OUGHT(!twa::same_series(other, numbered));

    const std::vector<std::optional<std::size_t>> joined = twa::series_twins({third, fifth, first, remake});

    SAME(joined[0], std::optional<std::size_t>{2});
    SAME(joined[1], std::optional<std::size_t>{2});
    OUGHT(!joined[2] && !joined[3]);

    twa::Recognized coming{Standing::moving, {}, "Nazwa.2020.S03E01.mkv", "Nazwa (2020)/Season 03/Nazwa S03E01.mkv"};

    coming.name.title = "Nazwa";
    coming.name.year = 2020;
    coming.name.season = 3;
    coming.name.episode = 1;

    const std::vector<twa::Recognized> there{remake, first};

    SAME(twa::series_home(coming, there), std::optional<std::size_t>{1});

    coming.name.season = 1;

    SAME(twa::series_home(coming, there), std::nullopt);
}

// A library sorts by what its columns show: by the year as the recognition goes on (the rows
// sorted anew as it tells more), those without one last either way and by name among themselves;
// the heading has the arrow and the path bar says the order is this card's; the length puts the
// clocks before the counts; a click on the heading of the title sorts by it.
TRIAL("Shelving: a library sorted by its columns") {
    Desk desk;
    Scene scene{{.screen = {120, 20}}};
    tal::Document document{scene.time()};

    shelve(desk);

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"});
    FolderCard& folder = *card;

    (void)viewed(document, card);
    folder.sort(twa::Sorting{twa::Order::year, false});
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(folder.names(), (std::vector<std::string>{"..", "Alien (1979)", "Poirot (1989-2013)", ".twa", "Diuna.2021.2160p.WEB-DL.mkv", "Heat [1080p].mkv", "notatki.txt", "VID_2024_wesele.mp4"}));
    OUGHT(scene.where(twa::said::shelf::year() + " ↑").has_value());
    OUGHT(scene.where(twa::said::folder::ordered(twa::said::shelf::year() + " ↑")).has_value());

    folder.sort(twa::Sorting{twa::Order::year, true});

    SAME(folder.names(), (std::vector<std::string>{"..", "Poirot (1989-2013)", "Alien (1979)", ".twa", "Diuna.2021.2160p.WEB-DL.mkv", "VID_2024_wesele.mp4", "notatki.txt", "Heat [1080p].mkv"}));

    folder.sort(twa::Sorting{twa::Order::extent, false});

    SAME(folder.names()[1], std::string{"Alien (1979)"});
    SAME(folder.names()[2], std::string{"Poirot (1989-2013)"});

    const std::optional<tal::Spot> title = scene.where(twa::said::shelf::title());

    OUGHT(title.has_value());

    if (title) scene.click(*title);

    scene.wait(0ms);

    OUGHT(folder.sorting() == (twa::Sorting{twa::Order::title, false}));
    SAME(folder.names()[4], std::string{"Diuna.2021.2160p.WEB-DL.mkv"});
    SAME(folder.names()[5], std::string{"Heat [1080p].mkv"});

    folder.sort(twa::Sorting{});
    scene.wait(0ms);

    OUGHT(!scene.where(twa::said::folder::ordered(twa::said::folder::name() + " ↑")).has_value());
}

// The recognition goes in the background: while a folder of a film is read, the entries wait (⧗)
// and the row under the counts says how far it is; Esc stops it, what waits staying so, and a new
// read starts it again, keeping what was recognized.
TRIAL("Shelving: the recognition waits on the disk and stops with Esc") {
    Desk desk;
    Scene scene{{.screen = {120, 20}}};
    tal::Document document{scene.time()};

    shelve(desk);
    desk.slow->held_folders = {Path{"/Filmy/Alien (1979)"}.text()};

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.slow}, Path{"/Filmy"});
    FolderCard& folder = *card;
    FolderView& view = viewed(document, card);

    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(folder.recognition() != nullptr && folder.recognition()->running());
    SAME(standing(folder, "Alien (1979)"), Standing::waiting);
    OUGHT(scene.where("⧗").has_value());
    OUGHT(scene.where(twa::said::shelf::recognizing(std::to_string(folder.recognition()->done()), std::to_string(folder.recognition()->total()))).has_value());

    view.focus_in();
    scene.press(tal::Key{tal::Code::escape});
    scene.wait(0ms);

    OUGHT(!folder.recognition()->running());
    OUGHT(!scene.where(twa::said::shelf::recognizing(std::to_string(folder.recognition()->done()), std::to_string(folder.recognition()->total()))).has_value());

    const std::size_t done = folder.recognition()->done();

    desk.slow->held_folders.clear();
    desk.slow->release();
    QUIETED(desk.loop);

    SAME(folder.recognition()->done(), done);
    SAME(standing(folder, "Alien (1979)"), Standing::waiting);

    folder.refresh();
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(!folder.recognition()->running());
    SAME(standing(folder, "Alien (1979)"), Standing::placed);
    SAME(folder.recognition()->counted(Standing::waiting), std::size_t{0});

    desk.slow->held_folders = {Path{"/Filmy/Alien (1979)"}.text()};
    folder.refresh();
    QUIETED(desk.loop);

    OUGHT(!folder.recognition()->running());
    SAME(standing(folder, "Alien (1979)"), Standing::placed);

    desk.slow->held_folders.clear();
    desk.slow->release();
    QUIETED(desk.loop);
}

// What a description of a film (.nfo) says besides its runtime: its year (<year>, else the year of
// <premiered>), and the numbers of its film at TMDB and IMDb, in the tags of Kodi or in the
// addresses of their pages; lengths as hours and minutes. The numbers a name gives in brackets of
// Jellyfin and Plex ("[tmdbid-949]", "{imdb-tt0113277}").
TRIAL("Shelving: the year and the numbers of a description") {
    SAME(twa::year_of("<movie><year>1995</year></movie>", 2026), std::optional<int>{1995});
    SAME(twa::year_of("<movie><premiered>1995-12-15</premiered></movie>", 2026), std::optional<int>{1995});
    SAME(twa::year_of("<movie><year>2056</year><premiered>1956-01-01</premiered></movie>", 2026), std::optional<int>{1956});
    SAME(twa::year_of("<movie><year>19955</year></movie>", 2026), std::optional<int>{});
    SAME(twa::year_of("<movie><yearly>1995</yearly></movie>", 2026), std::optional<int>{});
    SAME(twa::minutes_of("<runtime> 170 </runtime>"), std::optional<std::chrono::minutes>{170min});
    SAME(twa::minutes_of("<runtime>2h</runtime>"), std::optional<std::chrono::minutes>{});
    SAME(twa::clock_of(std::chrono::seconds{10169}), std::string{"2:49"});
    SAME(twa::clock_of(std::chrono::seconds{29}), std::string{"0:00"});

    const std::vector<twa::Identity> kodi = twa::identities_of(R"(<movie><uniqueid type="imdb" default="true">tt0113277</uniqueid><uniqueid type="tmdb">949</uniqueid><tmdbid>949</tmdbid></movie>)");

    SAME(kodi, (std::vector<twa::Identity>{{"tmdb", "949"}, {"imdb", "tt0113277"}}));
    SAME(twa::identities_of("Heat.1995.1080p\r\nhttps://www.imdb.com/title/tt0113277/\r\n"), (std::vector<twa::Identity>{{"imdb", "tt0113277"}}));
    SAME(twa::identities_of("https://www.themoviedb.org/movie/949-heat"), (std::vector<twa::Identity>{{"tmdb", "949"}}));
    SAME(twa::identities_of("<movie><id>tt12</id><title>Heat</title></movie>"), std::vector<twa::Identity>{});
    SAME(twa::identities_named("Heat (1995) [tmdbid-949]"), (std::vector<twa::Identity>{{"tmdb", "949"}}));
    SAME(twa::identities_named("Heat (1995) {tmdb-949} [imdbid-tt0113277]"), (std::vector<twa::Identity>{{"tmdb", "949"}, {"imdb", "tt0113277"}}));
    SAME(twa::identities_named("Heat (1995) {IMDB-tt0113277}.mkv"), (std::vector<twa::Identity>{{"imdb", "tt0113277"}}));
    SAME(twa::identities_named("Heat tmdb-949 [imdb-tt12]"), std::vector<twa::Identity>{});
}

// W8f: a description beside a film that cannot be of it, weighed as the sources are: another
// title and another year, another title and the length of another cut, or a length far from the
// file's, are of another film; another title alone (a Polish one), or one the original title
// matches, is of this one; what a description does not say counts for it.
TRIAL("Shelving: a description of another film beside one") {
    twa::Recognized one;

    one.name.title = "Ogniem i mieczem";
    one.name.year = 1999;
    one.duration = std::chrono::seconds{175 * 60};

    OUGHT(!twa::described_fits(one, "<movie><title>Pan Tadeusz</title><year>1999</year><runtime>147</runtime></movie>", 2026));
    OUGHT(!twa::described_fits(one, "<movie><title>Rejs</title><year>1970</year></movie>", 2026));
    OUGHT(!twa::described_fits(one, "<movie><title>Ogniem i mieczem</title><year>1999</year><runtime>600</runtime></movie>", 2026));
    OUGHT(twa::described_fits(one, "<movie><title>Ogniem i mieczem</title><year>1999</year><runtime>175</runtime></movie>", 2026));
    OUGHT(twa::described_fits(one, "<movie><title>With Fire and Sword</title><originaltitle>Ogniem i mieczem</originaltitle><year>1970</year></movie>", 2026));
    OUGHT(twa::described_fits(one, "<movie><title>With Fire and Sword</title><year>1999</year><runtime>175</runtime></movie>", 2026));
    OUGHT(twa::described_fits(one, "<movie><title>With Fire and Sword</title></movie>", 2026));
    OUGHT(twa::described_fits(one, "Ogniem.i.mieczem.1999.1080p\nhttps://www.imdb.com/title/tt0128378/", 2026));

    one.duration.reset();

    OUGHT(twa::described_fits(one, "<movie><title>Ogniem i mieczem</title><year>1999</year><runtime>600</runtime></movie>", 2026));
    OUGHT(!twa::described_fits(one, "<movie><title>Pan Tadeusz</title><year>1970</year><runtime>147</runtime></movie>", 2026));
}

namespace {

// What TMDB answers in the trials: two films named Heat, one Diuna, and Heat found by its number of
// IMDb under its Polish title.
void script_answers(Desk& desk) {
    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {
        {"query=Heat", 200, R"({"results": [{"id": 949, "title": "Heat", "original_title": "Heat", "release_date": "1995-12-15"}, {"id": 10652, "title": "Heat", "release_date": "1986-03-14"}]})"},
        {"query=Diuna", 200, R"({"results": [{"id": 438631, "title": "Diuna", "original_title": "Dune", "release_date": "2021-09-15"}]})"},
        {"query=Wszysko", 200, R"({"results": [{"id": 545611, "title": "Wszystko wszędzie naraz", "original_title": "Everything Everywhere All at Once", "release_date": "2022-03-11"}]})"},
        {"query=Rejs", 200, R"({"results": [{"id": 101, "title": "Rejs", "release_date": "1970-12-04"}, {"id": 102, "title": "Rejs", "release_date": "2010-05-05"}]})"},
        {"/movie/545611?", 200, R"({"runtime": 139})"},
        {"/movie/101?", 200, R"({"runtime": 73})"},
        {"/movie/102?", 200, R"({"runtime": 90})"},
        {"query=Ronin", 200, R"({"results": [{"id": 8195, "title": "Ronin", "release_date": "1998-09-12"}, {"id": 99999, "title": "Ronin", "release_date": "2010-01-01"}]})"},
        {"/movie/8195?", 200, R"({"runtime": 122})"},
        {"/movie/99999?", 200, R"({"runtime": 90})"},
        {"/find/tt0113277", 200, R"({"movie_results": [{"id": 949, "title": "Gorączka", "original_title": "Heat", "release_date": "1995-12-15"}]})"},
        {"/movie/949?", 200, R"({"runtime": 170, "release_dates": {"results": []}, "alternative_titles": {"titles": []}})"},
        {"/movie/10652?", 200, R"({"runtime": 101, "release_dates": {"results": []}, "alternative_titles": {"titles": []}})"},
        {"/movie/438631?", 200, R"({"runtime": 155, "release_dates": {"results": []}, "alternative_titles": {"titles": []}})"}};
}

// The headers of a film in AVI of `minutes`, at 25 frames a second: RIFF AVI with its list of
// headers and the main header (microseconds a frame, the number of frames), nothing else.
std::string avi_of(int minutes) {
    const auto le32 = [](std::uint32_t one) {
        std::string made(4, '\0');

        for (std::size_t at = 0; at < 4; ++at) made[at] = static_cast<char>((one >> (8 * at)) & 0xff);

        return made;
    };
    std::string header = le32(40000) + le32(0) + le32(0) + le32(0) + le32(static_cast<std::uint32_t>(minutes) * 60 * 25) + std::string(36, '\0');
    std::string list = "hdrl" + std::string{"avih"} + le32(static_cast<std::uint32_t>(header.size())) + header;
    std::string body = "AVI " + std::string{"LIST"} + le32(static_cast<std::uint32_t>(list.size())) + list;

    return "RIFF" + le32(static_cast<std::uint32_t>(body.size())) + body;
}

// The sources of the trials, TMDB before Wikidata, through the web and the store of keys of `desk`.
std::vector<std::shared_ptr<twa::Source>> sources_of(Desk& desk) {
    return {std::make_shared<twa::TmdbSource>(tal::Port<twa::Web>{desk.web}, tal::Port<tal::Secrets>{desk.secrets}), std::make_shared<twa::WikidataSource>(tal::Port<twa::Web>{desk.web})};
}

}

// After the disk, the sources are asked of what it does not settle: a film without a year finds two
// Heats and stays to be decided with them; one to be moved is confirmed and takes its original title; one
// whose description gives its number of IMDb is found by it and gets its year, and its length from
// the source; one of two of a name is told apart by the length of its file, and gets the source's
// year in place of one a year off; another by the year of its description; a name typed wrong
// takes the source's title. What is in place
// is not asked. Wikidata, with no network, is silent where TMDB is not certain. The answers stay in
// the library, so a recognition anew asks only the source that was silent; asked again, the sources
// are asked past them.
TRIAL("Shelving: the sources asked of what the disk does not settle") {
    Desk desk;

    shelve(desk);
    desk.write_file("/Filmy/Gorączka.mkv", "g");
    desk.write_file("/Filmy/Gorączka.nfo", "<movie><id>tt0113277</id></movie>");
    desk.write_file("/Filmy/Ronin 1999.avi", avi_of(122));
    desk.write_file("/Filmy/Wszysko.wszedzie.narazz.2022.mkv", "w");
    desk.write_file("/Filmy/Rejs.mkv", "r");
    desk.write_file("/Filmy/Rejs.nfo", "<movie><year>1970</year></movie>");
    script_answers(desk);

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"});

    card->consult(sources_of(desk));
    QUIETED(desk.loop);

    const twa::Recognition& known = *card->recognition();
    const twa::Recognized& heat = *known.of("Heat [1080p].mkv");
    const twa::Recognized& dune = *known.of("Diuna.2021.2160p.WEB-DL.mkv");
    const twa::Recognized& fever = *known.of("Gorączka.mkv");

    OUGHT(!known.asking());
    OUGHT(!known.silent());
    SAME(heat.standing, Standing::deciding);
    OUGHT(heat.consulted.has_value());
    SAME(heat.consulted->judged.verdict, twa::Verdict::close);
    SAME(heat.consulted->candidates.size(), std::size_t{2});
    SAME(heat.consulted->silent, std::vector<std::string>{"wikidata"});
    SAME(dune.standing, Standing::moving);
    SAME(dune.consulted->judged.verdict, twa::Verdict::certain);
    SAME(dune.name.title, std::string{"Dune"});
    SAME(dune.name.year, std::optional<int>{2021});
    SAME(fever.known, (std::vector<twa::Identity>{{"imdb", "tt0113277"}}));
    OUGHT(fever.consulted->identified);
    SAME(fever.standing, Standing::moving);
    SAME(fever.name.year, std::optional<int>{1995});
    SAME(fever.target, std::string{"Heat (1995)/Heat (1995).mkv"});
    SAME(fever.length, std::string{"2:50"});
    OUGHT(!known.of("Alien (1979)")->consulted.has_value());

    const twa::Recognized& ronin = *known.of("Ronin 1999.avi");
    const twa::Recognized& everything = *known.of("Wszysko.wszedzie.narazz.2022.mkv");
    const twa::Recognized& cruise = *known.of("Rejs.mkv");

    SAME(ronin.duration, std::optional<std::chrono::seconds>{122min});
    SAME(ronin.consulted->judged.verdict, twa::Verdict::certain);
    SAME(ronin.consulted->judged.weighings[ronin.consulted->judged.best].length_fit, twa::LengthFit::same);
    SAME(ronin.name.year, std::optional<int>{1998});
    SAME(ronin.length, std::string{"2:02"});
    SAME(ronin.consulted->judged.weighings[ronin.consulted->judged.best].year_fit, twa::YearFit::abroad);
    SAME(everything.consulted->judged.verdict, twa::Verdict::certain);
    SAME(everything.name.title, std::string{"Everything Everywhere All at Once"});
    SAME(everything.target, std::string{"Everything Everywhere All at Once (2022)/Everything Everywhere All at Once (2022).mkv"});
    SAME(cruise.described_year, std::optional<int>{1970});
    SAME(cruise.consulted->judged.verdict, twa::Verdict::certain);
    SAME(cruise.consulted->best()->id, std::string{"101"});
    SAME(cruise.name.year, std::optional<int>{1970});
    OUGHT(tal::wait(desk.loop, desk.memory->look(Path{"/Filmy/.twa/sources/tmdb.json"})).value().type == tal::fs::Type::file);

    const std::size_t asked = desk.web->asked.size();
    const auto again = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"});

    again->consult(sources_of(desk));
    QUIETED(desk.loop);

    SAME(again->recognition()->of("Diuna.2021.2160p.WEB-DL.mkv")->name.year, std::optional<int>{2021});
    SAME(desk.web->asked.size() - asked, std::size_t{1});
    OUGHT(desk.web->asked.back().url.host == "www.wikidata.org");

    again->ask_again();
    QUIETED(desk.loop);

    OUGHT(desk.web->asked.size() - asked > 2);
}

// A film without a description is known by the number the name of its folder or file gives:
// with a year it is not asked, and its folder keeps the number where it goes; without one it is
// found by it at the source and keeps it on its file.
TRIAL("Shelving: a film known by the number in its name, the number kept") {
    Desk desk;

    desk.make_folder("/Filmy/Upał (1995) [tmdbid-949]");
    desk.write_file("/Filmy/Upał (1995) [tmdbid-949]/Upał (1995).mkv", "u");
    desk.make_folder("/Filmy/Upal.1995 {tmdb-949}");
    desk.write_file("/Filmy/Upal.1995 {tmdb-949}/Upal.1995.1080p.mkv", "u");
    desk.write_file("/Filmy/Gorączka {imdb-tt0113277}.mkv", "g");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
    script_answers(desk);

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"});

    card->consult(sources_of(desk));
    QUIETED(desk.loop);

    const twa::Recognized& heat = *card->recognition()->of("Upał (1995) [tmdbid-949]");
    const twa::Recognized& moved = *card->recognition()->of("Upal.1995 {tmdb-949}");
    const twa::Recognized& fever = *card->recognition()->of("Gorączka {imdb-tt0113277}.mkv");

    SAME(heat.known, (std::vector<twa::Identity>{{"tmdb", "949"}}));
    SAME(heat.standing, Standing::placed);
    OUGHT(!heat.consulted.has_value());
    SAME(moved.known, (std::vector<twa::Identity>{{"tmdb", "949"}}));
    SAME(moved.standing, Standing::moving);
    SAME(moved.target, std::string{"Upal (1995) {tmdb-949}/Upal (1995).mkv"});
    SAME(fever.known, (std::vector<twa::Identity>{{"imdb", "tt0113277"}}));
    OUGHT(fever.consulted->identified);
    SAME(fever.target, std::string{"Heat (1995)/Heat (1995) {imdb-tt0113277}.mkv"});
}

// Without a network and without a key, the sources are silent: the entries stand as the disk says
// and the row under the counts says the sources are silent.
TRIAL("Shelving: the sources silent without a network") {
    Desk desk;
    Scene scene{{.screen = {120, 20}}};
    tal::Document document{scene.time()};

    shelve(desk);

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"});

    (void)viewed(document, card);
    card->consult(sources_of(desk));
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(card->recognition()->silent());
    SAME(standing(*card, "Heat [1080p].mkv"), Standing::deciding);
    SAME(card->recognition()->of("Heat [1080p].mkv")->consulted->silent, (std::vector<std::string>{"tmdb", "wikidata"}));
    OUGHT(scene.where(twa::said::shelf::silent()).has_value());
}

// One source silent beside one that answered is no silence: the row says nothing of it.
TRIAL("Shelving: a source silent beside one answering is not silence") {
    Desk desk;

    desk.make_folder("/Filmy");
    desk.write_file("/Filmy/Heat [1080p].mkv", "h");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
    script_answers(desk);

    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"});

    card->consult(sources_of(desk));
    QUIETED(desk.loop);

    const twa::Recognized& heat = *card->recognition()->of("Heat [1080p].mkv");

    SAME(heat.consulted->answered, std::vector<std::string>{"tmdb"});
    SAME(heat.consulted->silent, std::vector<std::string>{"wikidata"});
    OUGHT(!card->recognition()->silent());
}

// An item named by a source that is certain of it takes the title the library's rule gives, whatever
// the disk calls it: by default the original one when it is in the Latin script, else the one in
// twa's language; always that one, or always the original, as the library says. The main title alone
// when the disk has only that; marks the disk has and the source leaves out stay.
TRIAL("Shelving: the title the library's rule gives, whatever the disk calls it") {
    const auto named_by = [](const std::string& disk, const twa::Candidate& one, twa::Titling titling = twa::Titling::original_latin) {
        twa::Recognized known;

        known.now = disk + " (1995).mkv";
        known.name = twa::named(Path{known.now}, 2026);

        twa::Consulted said;

        said.candidates = {one};
        said.judged = twa::judged(known.clues(), said.candidates, 2026);

        return twa::settled(known, said, twa::Server::jellyfin, titling);
    };
    const twa::Candidate heat{"tmdb", "949", twa::Form::film, "Gorączka", "Heat", {"Goraczka", "Gorączka Miasta"}, {1995}};
    const twa::Candidate alien{"tmdb", "348", twa::Form::film, "Alien: Ósmy pasażer Nostromo", {}, {}, {1995}};
    const twa::Candidate french{"tmdb", "348", twa::Form::film, "Alien : le huitième passager", {}, {}, {1995}};

    SAME(named_by("heat", heat).target, std::string{"Heat (1995)/Heat (1995).mkv"});
    SAME(named_by("gorączka miasta", heat).name.title, std::string{"Heat"});
    SAME(named_by("Goraczka", heat).name.title, std::string{"Heat"});
    SAME(named_by("heat", heat, twa::Titling::own).target, std::string{"Gorączka (1995)/Gorączka (1995).mkv"});
    SAME(named_by("goraczka", heat, twa::Titling::own).name.title, std::string{"Gorączka"});
    SAME(named_by("Gorączka", heat, twa::Titling::original).name.title, std::string{"Heat"});
    SAME(named_by("alien", alien).name.title, std::string{"Alien"});
    SAME(named_by("alien", french).name.title, std::string{"Alien"});
    SAME(named_by("alien", alien, twa::Titling::original).name.title, std::string{"Alien"});

    const twa::Candidate blinded{"tmdb", "83941", twa::Form::film, "Blinded by the Lights", "Ślepnąc od świateł", {"Slepnac od swiatel"}, {1995}};

    SAME(named_by("Slepnac od swiatel", blinded).target, std::string{"Ślepnąc od świateł (1995)/Ślepnąc od świateł (1995).mkv"});
    SAME(named_by("SLEPNAC OD ŚWIATEŁ", blinded).name.title, std::string{"Ślepnąc od świateł"});
    SAME(named_by("Blinded by the Lights", blinded).name.title, std::string{"Ślepnąc od świateł"});

    const twa::Candidate seven{"tmdb", "346", twa::Form::film, "Siedmiu samurajów", "七人の侍", {"Seven Samurai"}, {1995}};

    SAME(named_by("Seven Samurai", seven).name.title, std::string{"Siedmiu samurajów"});
    SAME(named_by("Siedmiu samurajow", seven).name.title, std::string{"Siedmiu samurajów"});
    SAME(named_by("Seven Samurai", seven, twa::Titling::original).name.title, std::string{"七人の侍"});

    const twa::Candidate amelie{"tmdb", "194", twa::Form::film, "Amelia", "Le Fabuleux Destin d'Amélie Poulain", {}, {1995}};

    SAME(named_by("Le fabuleux destin d'Amelie Poulain", amelie).name.title, std::string{"Le Fabuleux Destin d'Amélie Poulain"});
    SAME(twa::ruled_title(amelie, twa::Titling::original_latin), std::string{"Le Fabuleux Destin d'Amélie Poulain"});
    SAME(twa::ruled_title(twa::Candidate{"tmdb", "1", twa::Form::film, "Ondine", {}, {}, {}}, twa::Titling::original), std::string{"Ondine"});
}

// W12c fix. A title its description spells the same but for the case of its letters and its marks
// takes that spelling, the description keeping no fewer marks: out of place where it lies under the
// other. A folder titled as its description says, but not as the library's rule gives, takes the
// title the rule gives. Another title, fewer marks, or an item with no place stay as they are.
// Folders of one series under two spellings, or known by one number, are twins: the one known by a
// number is joined, else the one whose folder keeps the most marks, else the one of the most
// episodes; never two series of different years or numbers, though one of no year joins one of a
// number. A twin goes into the folder of the one it joins, its episodes named by it.
TRIAL("Shelving: titles spelled by their descriptions, twin folders of a series joined") {
    const auto film = [](const std::string& now) {
        twa::Recognized made;

        made.now = now;
        made.name = twa::named(Path{now}, 2026);
        made.target = now;
        made.standing = twa::Standing::placed;

        return made;
    };
    const twa::Recognized life = film("Zycie jest piekne (1997)/Zycie jest piekne (1997).mkv");
    const twa::Recognized spelled = twa::nfo_spelled(life, "<movie><title>Życie jest piękne</title></movie>", twa::Server::jellyfin, twa::Titling::original_latin);

    SAME(spelled.target, std::string{"Życie jest piękne (1997)/Życie jest piękne (1997).mkv"});
    SAME(spelled.standing, twa::Standing::moving);
    SAME(twa::nfo_spelled(life, "<movie><title>Life Is Beautiful</title></movie>", twa::Server::jellyfin, twa::Titling::original_latin), life);
    SAME(twa::nfo_spelled(film("Gorączka (1995)/Gorączka (1995).mkv"), "<movie><title>Goraczka</title></movie>", twa::Server::jellyfin, twa::Titling::original_latin).name.title, std::string{"Gorączka"});
    SAME(twa::nfo_spelled(film("heat (1995)/heat (1995).mkv"), "<movie><title>Heat</title></movie>", twa::Server::jellyfin, twa::Titling::original_latin).target, std::string{"Heat (1995)/Heat (1995).mkv"});

    const twa::Recognized america = film("Dawno temu w Ameryce (1984)/Dawno temu w Ameryce (1984).mkv");
    const std::string told = "<movie><title>Dawno temu w Ameryce</title><originaltitle>Once Upon a Time in America</originaltitle></movie>";
    const twa::Recognized retitled = twa::nfo_spelled(america, told, twa::Server::jellyfin, twa::Titling::original_latin);

    SAME(retitled.target, std::string{"Once Upon a Time in America (1984)/Once Upon a Time in America (1984).mkv"});
    SAME(retitled.standing, twa::Standing::moving);
    SAME(twa::nfo_spelled(america, told, twa::Server::jellyfin, twa::Titling::own), america);
    SAME(twa::nfo_spelled(film("once upon a time in america (1984)/once upon a time in america (1984).mkv"), told, twa::Server::jellyfin, twa::Titling::own).name.title,
         std::string{"Dawno temu w Ameryce"});
    SAME(twa::nfo_spelled(film("Ameryka (1984)/Ameryka (1984).mkv"), told, twa::Server::jellyfin, twa::Titling::original_latin).name.title, std::string{"Ameryka"});
    SAME(twa::nfo_spelled(film("Siedmiu samurajow (1954)/Siedmiu samurajow (1954).mkv"), "<movie><title>Siedmiu samurajów</title><originaltitle>七人の侍</originaltitle></movie>",
                          twa::Server::jellyfin, twa::Titling::original_latin)
             .name.title,
         std::string{"Siedmiu samurajów"});

    twa::Recognized waiting = life;

    waiting.standing = twa::Standing::deciding;
    SAME(twa::nfo_spelled(waiting, "<movie><title>Życie jest piękne</title></movie>", twa::Server::jellyfin, twa::Titling::original_latin), waiting);

    const auto series = [](const std::string& folder, const std::string& title, std::optional<int> year, std::size_t episodes, std::vector<twa::Identity> known = {}) {
        twa::Recognized made;

        made.now = folder + "/Season 01/" + title + " S01E01.mkv";
        made.name = twa::named(Path{made.now}, 2026);
        made.name.title = title;
        made.name.year = year;
        made.target = made.now;
        made.standing = twa::Standing::placed;
        made.episodes = episodes;
        made.known = std::move(known);

        return made;
    };
    const std::vector<twa::Recognized> all{
        series("Slepnac od swiatel (2018)", "Slepnac od swiatel", 2018, 3),
        series("Ślepnąc od świateł (2018)", "Ślepnąc od świateł", 2018, 2),
        film("Heat (1995)/Heat (1995).mkv"),
        series("SLEPNAC OD SWIATEL", "SLEPNAC OD SWIATEL", std::nullopt, 9),
        series("Dom (1980)", "Dom", 1980, 25, {{"tmdb", "1"}}),
        series("Dom (2020)", "Dom", 2020, 8),
        series("Dom", "Dom", std::nullopt, 8, {{"tmdb", "2"}}),
        series("The Wire (2002)", "The Wire", 2002, 10),
        series("Prawo ulicy (2002)", "Prawo ulicy", 2002, 4, {{"tmdb", "1438"}}),
        series("Wire", "Wire", 2002, 4, {{"tmdb", "1438"}})};
    const std::vector<std::optional<std::size_t>> twins = twa::series_twins(all);

    SAME(twins, (std::vector<std::optional<std::size_t>>{1, std::nullopt, std::nullopt, 1, std::nullopt, 6, std::nullopt, std::nullopt, std::nullopt, 8}));

    const std::vector<std::optional<std::size_t>> numbered = twa::series_twins({series("A (2000)", "A", 2000, 9), series("Á (2000)", "Á", 2000, 1), series("a (2000)", "a", 2000, 2, {{"imdb", "tt1"}})});

    SAME(numbered, (std::vector<std::optional<std::size_t>>{2, 2, std::nullopt}));

    const twa::Recognized joined = twa::twin_joined(all[0], all[1], twa::Server::jellyfin);

    SAME(joined.target, std::string{"Ślepnąc od świateł (2018)/Season 01/Ślepnąc od świateł S01E01.mkv"});
    SAME(joined.standing, twa::Standing::moving);
    SAME(twa::twin_joined(all[1], all[1], twa::Server::jellyfin).standing, twa::Standing::placed);
}
