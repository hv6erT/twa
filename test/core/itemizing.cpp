#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/text.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "item.hpp"
#include "library.hpp"
#include "nfo.hpp"

// The items of a library: the descriptions of Kodi read and changed with every node they have
// kept, the files that go with a film, a film in its folder or loose, a series with its episodes,
// and a file replaced so that the journal can take it back.

namespace {

using tal::Path;
using twa::Belonging;
using twa::Nfo;
using twa::NfoKind;
using twa::trial::Desk;

// The kinds of the files of `item`, in order.
std::vector<Belonging> belongings(const twa::Item& item) {
    std::vector<Belonging> made;

    for (const twa::Companion& one : item.files) made.push_back(one.belonging);

    return made;
}

// The text of the file `where` of the disk of `desk`.
std::string text_at(Desk& desk, const std::string& where) { return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{where})).value()); }

}

// A description made anew: a film's root with its fields, each on a line of its own; one read keeps
// what twa does not know (a comment, other elements, attributes), a field changed in its place,
// many values for one, an empty one taken away; the numbers of the sources read and kept as
// <uniqueid>. Text that is no description of Kodi is none.
TRIAL("Itemizing: descriptions of Kodi read and changed, all else kept") {
    Nfo made{NfoKind::movie};

    made.set("title", "Heat");
    made.set("year", "1995");
    made.set("genre", std::vector<std::string>{"Kryminał", "Dramat"});

    const std::string written = made.written();

    OUGHT(written.find("<movie>") != std::string::npos);
    OUGHT(written.find("\n  <title>Heat</title>") != std::string::npos);
    SAME(Nfo::read(written)->values("genre"), (std::vector<std::string>{"Kryminał", "Dramat"}));
    SAME(Nfo::read(written)->value("year"), std::string{"1995"});

    const std::string kept = "<?xml version=\"1.0\"?>\n<movie>\n\t<!-- by hand -->\n\t<title>Heat</title>\n\t<genre>A</genre>\n\t<genre>B</genre>\n\t<rating max=\"10\">8.3</rating>\n\t<plot>Old</plot>\n</movie>\n";
    std::optional<Nfo> read = Nfo::read(kept);

    OUGHT(read.has_value());
    SAME(read->kind(), NfoKind::movie);
    SAME(read->value("title"), std::string{"Heat"});

    read->set("title", "Gorączka");
    read->set("genre", std::vector<std::string>{"Kryminał"});
    read->set("plot", "");
    read->set("director", "Michael Mann");
    read->set_identity(twa::Identity{"tmdb", "949"});

    const std::string changed = read->written();

    OUGHT(changed.find("<!-- by hand -->") != std::string::npos);
    OUGHT(changed.find("<rating max=\"10\">8.3</rating>") != std::string::npos);
    OUGHT(changed.find("<title>Gorączka</title>") != std::string::npos);
    OUGHT(changed.find("plot") == std::string::npos);
    OUGHT(changed.find("<director>Michael Mann</director>") != std::string::npos);
    SAME(Nfo::read(changed)->values("genre"), std::vector<std::string>{"Kryminał"});
    SAME(changed.find("<genre>Kryminał</genre>") < changed.find("<rating"), true);
    SAME(Nfo::read(changed)->identities(), (std::vector<twa::Identity>{{"tmdb", "949"}}));

    read->set_identity(twa::Identity{"tmdb", "950"});

    SAME(Nfo::read(read->written())->identities(), (std::vector<twa::Identity>{{"tmdb", "950"}}));
    SAME(Nfo::read("<tvshow><title>Poirot</title></tvshow>")->kind(), NfoKind::tvshow);
    OUGHT(!Nfo::read("Heat.1995.1080p\nhttps://www.imdb.com/title/tt0113277/").has_value());
    OUGHT(!Nfo::read("<root/>").has_value());
    SAME(twa::identities_of("<uniqueid type=\"wikidata\">q184843</uniqueid> https://www.wikidata.org/wiki/Q42"), (std::vector<twa::Identity>{{"wikidata", "Q184843"}, {"wikidata", "Q42"}}));
    SAME(twa::listed(" a, b ,,c "), (std::vector<std::string>{"a", "b", "c"}));
    SAME(twa::joined({"a", "b"}), std::string{"a, b"});
}

// What a file beside a film is by its name, and which files go with it: all of its own folder, its
// extras too; loose, those whose names begin with its own.
TRIAL("Itemizing: the files that go with a film") {
    SAME(twa::belonging_of("Heat (1995).pl.srt"), Belonging::subtitles);
    SAME(twa::belonging_of("movie.NFO"), Belonging::nfo);
    SAME(twa::belonging_of("poster.jpg"), Belonging::poster);
    SAME(twa::belonging_of("Heat (1995)-fanart.jpg"), Belonging::fanart);
    SAME(twa::belonging_of("sample.mkv"), Belonging::extra);
    SAME(twa::belonging_of("notes.txt"), Belonging::other);
    SAME(twa::poster_of(Path{"/Filmy/Heat (1995)/Heat (1995).mkv"}, true).text(), Path{"/Filmy/Heat (1995)/poster.jpg"}.text());
    SAME(twa::poster_of(Path{"/Filmy/Heat (1995).mkv"}, false).text(), Path{"/Filmy/Heat (1995)-poster.jpg"}.text());
}

// A film in its folder: its largest file, its own description, its files and extras, its poster
// there; a film loose, with the files of its name only; a series, its episodes from its seasons
// in order; an episode alone; the root, what lies outside a library and what is no film, none.
TRIAL("Itemizing: films, series and episodes of a library") {
    Desk desk;

    desk.make_folder("/Filmy/Blade Runner (1982)/Extras");
    desk.write_file("/Filmy/Blade Runner (1982)/Blade Runner (1982).mkv", "bbbbbbbbbb");
    desk.write_file("/Filmy/Blade Runner (1982)/Afterword sample.mkv", "s");
    desk.write_file("/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo", "<movie><title>Łowca androidów</title><uniqueid type=\"tmdb\">78</uniqueid></movie>");
    desk.write_file("/Filmy/Blade Runner (1982)/Blade Runner (1982).pl.srt", "1");
    desk.write_file("/Filmy/Blade Runner (1982)/poster.jpg", "p");
    desk.write_file("/Filmy/Blade Runner (1982)/fanart.jpg", "f");
    desk.write_file("/Filmy/Heat (1995).mkv", "h");
    desk.write_file("/Filmy/Heat (1995).pl.srt", "1");
    desk.write_file("/Filmy/Heat (1995)-poster.jpg", "p");
    desk.write_file("/Filmy/Heat 2.mkv", "h");
    desk.write_file("/Filmy/Heat (1995).nfo", "Heat.1995.1080p\nhttps://www.imdb.com/title/tt0113277/");
    desk.make_folder("/Filmy/Poirot (1989-2013)/Season 02");
    desk.make_folder("/Filmy/Poirot (1989-2013)/Season 01");
    desk.write_file("/Filmy/Poirot (1989-2013)/Season 02/Poirot S02E01 - Peril at End House.mkv", "1");
    desk.write_file("/Filmy/Poirot (1989-2013)/Season 01/Poirot S01E02 - Murder in the Mews.mkv", "2");
    desk.write_file("/Filmy/Poirot (1989-2013)/Season 01/Poirot S01E01 - The Adventure of the Clapham Cook.mkv", "1");
    desk.write_file("/Filmy/Poirot (1989-2013)/tvshow.nfo", "<tvshow><title>Poirot</title></tvshow>");
    desk.make_folder("/Inne");
    desk.write_file("/Inne/Heat (1995).mkv", "h");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));

    const tal::Port<tal::fs::Files> files{desk.memory};
    const auto item = [&desk, &files](const std::string& where) { return tal::wait(desk.loop, twa::item_of(files, tal::wait(desk.loop, desk.memory->look(Path{where})).value(), 2026)); };
    const std::optional<twa::Item> blade = item("/Filmy/Blade Runner (1982)");

    OUGHT(blade.has_value());
    SAME(blade->kind, NfoKind::movie);
    OUGHT(blade->foldered);
    SAME(blade->video.text(), Path{"/Filmy/Blade Runner (1982)/Blade Runner (1982).mkv"}.text());
    OUGHT(blade->nfo_there && blade->described.has_value());
    SAME(blade->described->value("title"), std::string{"Łowca androidów"});
    SAME(blade->known, (std::vector<twa::Identity>{{"tmdb", "78"}}));
    OUGHT(blade->poster_there);
    SAME(blade->files.size(), std::size_t{7});
    SAME(blade->files.front().belonging, Belonging::video);

    const std::vector<Belonging> kinds = belongings(*blade);

    SAME(std::count(kinds.begin(), kinds.end(), Belonging::extra), std::ptrdiff_t{2});
    SAME(std::count(kinds.begin(), kinds.end(), Belonging::fanart), std::ptrdiff_t{1});

    const std::optional<twa::Item> heat = item("/Filmy/Heat (1995).mkv");

    OUGHT(heat.has_value());
    OUGHT(!heat->foldered);
    OUGHT(heat->nfo_there && !heat->described.has_value());
    SAME(heat->known, (std::vector<twa::Identity>{{"imdb", "tt0113277"}}));
    SAME(heat->poster.text(), Path{"/Filmy/Heat (1995)-poster.jpg"}.text());
    SAME(belongings(*heat), (std::vector<Belonging>{Belonging::video, Belonging::poster, Belonging::nfo, Belonging::subtitles}));

    const std::optional<twa::Item> poirot = item("/Filmy/Poirot (1989-2013)");

    OUGHT(poirot.has_value());
    SAME(poirot->kind, NfoKind::tvshow);
    SAME(poirot->nfo.text(), Path{"/Filmy/Poirot (1989-2013)/tvshow.nfo"}.text());
    SAME(poirot->episodes.size(), std::size_t{3});
    SAME(poirot->episodes[0].number, 1);
    SAME(poirot->episodes[1].title, std::string{"Murder in the Mews"});
    SAME(poirot->episodes[2].season, 2);

    const std::optional<twa::Item> episode = item("/Filmy/Poirot (1989-2013)/Season 01/Poirot S01E02 - Murder in the Mews.mkv");

    OUGHT(episode.has_value());
    SAME(episode->kind, NfoKind::episode);
    OUGHT(episode->poster.empty());

    OUGHT(!item("/Inne/Heat (1995).mkv").has_value());
    OUGHT(!item("/Filmy").has_value());
    OUGHT(!item("/Filmy/.twa").has_value());
    OUGHT(!item("/Filmy/Heat (1995).pl.srt").has_value());
}

// A file replaced: the version there was in the library's trash, the new one in its place, the two
// moves as steps; a file not there yet has the one move.
TRIAL("Itemizing: a file replaced through the library's trash") {
    Desk desk;

    desk.make_folder("/Filmy/.twa");
    desk.write_file("/Filmy/Heat (1995).nfo", "old");

    const tal::Port<tal::fs::Files> files{desk.memory};
    const std::vector<twa::Operation::Trace> steps = tal::wait(desk.loop, twa::replaced(files, Path{"/Filmy"}, Path{"/Filmy/Heat (1995).nfo"}, tal::bytes("new")));

    SAME(text_at(desk, "/Filmy/Heat (1995).nfo"), std::string{"new"});
    SAME(steps.size(), std::size_t{2});
    SAME(steps[0].from.text(), Path{"/Filmy/Heat (1995).nfo"}.text());
    OUGHT(steps[0].to.parent().same(twa::library_trash(Path{"/Filmy"})));
    SAME(text_at(desk, steps[0].to.text()), std::string{"old"});
    SAME(steps[1].to.text(), Path{"/Filmy/Heat (1995).nfo"}.text());

    const std::vector<twa::Operation::Trace> first = tal::wait(desk.loop, twa::replaced(files, Path{"/Filmy"}, Path{"/Filmy/poster.jpg"}, tal::bytes("p")));

    SAME(first.size(), std::size_t{1});
    SAME(text_at(desk, "/Filmy/poster.jpg"), std::string{"p"});
}
