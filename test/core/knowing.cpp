#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/fs.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "facts.hpp"
#include "media.hpp"
#include "renaming.hpp"
#include "said.hpp"

// What a file is known by when it is renamed: the tags of a sound, the moment and the camera of a
// photo, the description beside a film or an episode and what their names say; and the fields of a
// mask that ask for it, lacking or not, in both languages.

namespace {

using tal::Path;
using twa::Fact;
using twa::Facts;
using twa::NewName;
using twa::Renaming;
using twa::trial::Desk;
using twa::trial::mp3;

namespace said = twa::said::renaming;

// What is known of the entry `where` on the disk of `desk`, with the picture of a film read too
// when `pictures`; of one that is not there as of a file.
Facts known(Desk& desk, const char* where, bool pictures = false) {
    const tal::Port<tal::fs::Files> files{desk.memory};
    const std::optional<tal::fs::Entry> found = tal::wait(desk.loop, files->look(Path{where}));
    tal::fs::Entry missing;

    missing.where = Path{where};

    return tal::wait(desk.loop, twa::facts_of(files, found.value_or(missing), pictures, 2026, std::make_shared<twa::SeriesRead>()));
}

// What `facts` say of `one`, or "none".
std::string value(const Facts& facts, Fact one) {
    const auto found = facts.values.find(one);

    return found == facts.values.end() ? std::string{"none"} : found->second;
}

// The name `mask` gives to the file "a.mp3" of which `facts` are known, with "!" and why when it is
// wrong.
std::string named(const std::string& mask, const Facts& facts) {
    Renaming one;
    tal::fs::Entry entry;

    entry.where = Path{"/h/a.mp3"};
    one.entries.push_back(entry);
    one.facts.emplace_back(facts);
    one.rules.mask = mask;

    const NewName made = twa::new_names(one, false).front();

    return made.flaw.empty() ? made.name : made.name + "!" + made.flaw;
}

}

// A sound is known by its tags, a photo by its EXIF; a file without them by nothing, and one that
// cannot be read has its trouble.
TRIAL("Knowing: a sound by its tags, a photo by its moment") {
    Desk desk;

    desk.make_folder("/m");
    desk.write_file("/m/a.mp3", mp3({{"TPE1", "Kult"}, {"TPE2", "Kult i goście"}, {"TALB", "Tata 2"}, {"TIT2", "Arahja"}, {"TRCK", "3/12"}, {"TPOS", "2/2"}, {"TDRC", "1996-05-01"}, {"TCON", "Rock"}}));
    desk.write_file("/m/b.mp3", "szum");
    desk.write_file("/m/c.txt", "c");
    desk.write_file("/m/p.jpg", std::string{twa::media::jpeg});

    tal::meta::Edit edit;

    edit.taken = "2024-07-14T18:32:05";
    tal::wait(desk.loop, tal::meta::write_edit(Path{"/m/p.jpg"}, edit, {{tal::meta::Scheme::xmp, "Xmp.tiff.Model", {std::string{"ILCE-6000"}}}}, tal::Port<tal::fs::Files>{desk.memory}));

    const std::map<Fact, std::string> tags{{Fact::title, "Arahja"},     {Fact::artist, "Kult"}, {Fact::album, "Tata 2"}, {Fact::album_artist, "Kult i goście"},
                                           {Fact::genre, "Rock"}, {Fact::year, "1996"},   {Fact::track, "3"},      {Fact::disc, "2"}};

    OUGHT(known(desk, "/m/a.mp3").values == tags);
    OUGHT(known(desk, "/m/b.mp3").values.empty());
    OUGHT(known(desk, "/m/c.txt") == Facts{});
    OUGHT(!known(desk, "/m/gone.mp3").trouble.empty());

    const Facts photo = known(desk, "/m/p.jpg");

    SAME(value(photo, Fact::taken).substr(0, 19), std::string{"2024-07-14T18:32:05"});
    SAME(value(photo, Fact::camera), std::string{"ILCE-6000"});
}

// A film is known by the description beside it, of its name or "movie.nfo", and by its name for
// what that does not say; an episode by its own and that of its series, in its folder or above that
// of the season; their subtitles as they are; a folder by its name. The picture is read only when
// it is asked for.
TRIAL("Knowing: films, episodes and their subtitles") {
    Desk desk;

    desk.make_folder("/f/Heat (1995)");
    desk.write_file("/f/Heat (1995)/Heat (1995).mkv", std::string{twa::media::matroska});
    desk.write_file("/f/Heat (1995)/Heat (1995).pl.srt", "s");
    desk.write_file("/f/Heat (1995)/movie.nfo", R"(<?xml version="1.0"?><movie><title>Gorączka</title></movie>)");
    desk.write_file("/f/The.Thing.1982.1080p.mkv", "x");
    desk.write_file("/f/Rejs.mkv", "x");
    desk.write_file("/f/Rejs.nfo", R"(<?xml version="1.0"?><movie><title>Rejs</title><year>1970</year></movie>)");
    desk.make_folder("/s/Dark (2017)/Sezon 01");
    desk.write_file("/s/Dark (2017)/tvshow.nfo", R"(<?xml version="1.0"?><tvshow><title>Dark</title><premiered>2017-12-01</premiered></tvshow>)");
    desk.write_file("/s/Dark (2017)/Sezon 01/dark.s01e02.mkv", "x");
    desk.write_file("/s/Dark (2017)/Sezon 01/dark.s01e02.nfo", R"(<?xml version="1.0"?><episodedetails><title>Kłamstwa</title><season>1</season><episode>2</episode></episodedetails>)");
    desk.write_file("/s/Dark (2017)/Sezon 01/dark.s01e02.pl.srt", "s");
    desk.write_file("/s/Dark (2017)/Sezon 01/Dark S01E05-E06 - Prawdy.mkv", "x");

    const Facts heat = known(desk, "/f/Heat (1995)/Heat (1995).mkv", true);

    SAME(value(heat, Fact::title), std::string{"Gorączka"});
    SAME(value(heat, Fact::year), std::string{"1995"});
    OUGHT(value(heat, Fact::resolution) != "none");
    SAME(value(known(desk, "/f/Heat (1995)/Heat (1995).mkv"), Fact::resolution), std::string{"none"});
    SAME(value(known(desk, "/f/Heat (1995)/Heat (1995).pl.srt"), Fact::title), std::string{"Gorączka"});
    SAME(value(known(desk, "/f/Heat (1995)"), Fact::title), std::string{"Heat"});
    SAME(value(known(desk, "/f/Heat (1995)"), Fact::year), std::string{"1995"});
    SAME(value(known(desk, "/f/The.Thing.1982.1080p.mkv"), Fact::title), std::string{"The Thing"});
    SAME(value(known(desk, "/f/Rejs.mkv"), Fact::year), std::string{"1970"});

    for (const char* one : {"/s/Dark (2017)/Sezon 01/dark.s01e02.mkv", "/s/Dark (2017)/Sezon 01/dark.s01e02.pl.srt"}) {
        const Facts episode = known(desk, one);

        SAME(value(episode, Fact::title), std::string{"Dark"});
        SAME(value(episode, Fact::year), std::string{"2017"});
        SAME(value(episode, Fact::season), std::string{"1"});
        SAME(value(episode, Fact::episode), std::string{"2"});
        SAME(value(episode, Fact::episode_title), std::string{"Kłamstwa"});
    }

    SAME(value(known(desk, "/s/Dark (2017)/Sezon 01/Dark S01E05-E06 - Prawdy.mkv"), Fact::episode), std::string{"05-06"});
    SAME(value(known(desk, "/s/Dark (2017)/Sezon 01/Dark S01E05-E06 - Prawdy.mkv"), Fact::episode_title), std::string{"Prawdy"});
}

// The words of the fields go in Polish and in English, with marks or without, and in the language
// of the program, which the lists offer; a number has the digits asked for, a moment its form.
// What is lacking makes the name wrong, unless the mask says what stands in its place; what no file
// may be called goes as in a library.
TRIAL("Knowing: the fields of a mask that ask for it") {
    const Facts song{{{Fact::title, "Who/What?"}, {Fact::track, "7"}, {Fact::disc, "1"}, {Fact::episode, "05-06"}, {Fact::taken, "2024-07-14T18:32:05+02:00"}}, {}};

    SAME(named("[numer] [tytuł][E]", song), std::string{"07 Who-What.mp3"});
    SAME(named("[TRACK:1] [Tytul][E]", song), std::string{"7 Who-What.mp3"});
    SAME(named("[płyta]-[disc:3] [track:3][E]", song), std::string{"1-001 007.mp3"});
    SAME(named("e[odcinek][E]", song), std::string{"e05-06.mp3"});
    SAME(named("[wykonano] [taken:hhmm][E]", song), std::string{"2024-07-14 1832.mp3"});
    SAME(named("[wykonawca|Nieznany][rok|] [title][E]", song), std::string{"Nieznany Who-What.mp3"});
    SAME(named("[artist] [rok] [title][E]", song), "  Who-What.mp3!" + said::missing(said::facts::artist() + ", " + said::facts::year()));
    SAME(named("[artist][E]", Facts{{}, "Zepsuty."}), std::string{".mp3!Zepsuty."});

    for (const char* wrong : {"[tytuł:3]", "[numer:0]", "[numer:x]", "[taken:]", "[tytul x]"}) {
        twa::RenameRules rules;

        rules.mask = wrong;

        OUGHT(!twa::rules_fault(rules).empty());
    }

    for (const twa::MaskGroup& group : twa::mask_groups())
        for (const twa::MaskField& field : group.fields) {
            twa::RenameRules rules;

            rules.mask = field.text;

            SAME(twa::rules_fault(rules), std::string{});
            SAME(twa::facts_wanted(rules).size(), std::size_t{1});
        }

    Renaming waiting;
    tal::fs::Entry entry;

    entry.where = Path{"/h/a.mp3"};
    waiting.entries = {entry};
    waiting.facts = {std::nullopt};
    waiting.rules.mask = "[tytuł][E]";

    const std::vector<NewName> names = twa::new_names(waiting, false);

    OUGHT(names.front().awaited && !twa::renamable(waiting, names));
    SAME(twa::renaming_summed(waiting, names), said::reading("0", "1"));

    waiting.archived = true;

    SAME(twa::renaming_summed(waiting, twa::new_names(waiting, false)), said::archived());
}
