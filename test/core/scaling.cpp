#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/testing.hpp"
#include "tal/trouble.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "library.hpp"
#include "measured.hpp"
#include "prints.hpp"
#include "said.hpp"
#include "seen.hpp"
#include "shelving.hpp"

// A library of films of ten thousand entries on a slow disk: its folder listed a part at a time,
// the first rows shown before the rest come; its entries recognized several at once, as many as
// the options say, more on the network; what the disk said of them kept in the library
// (`.twa/seen.json`), so that the folder opened again reads none of the entries that stayed as they
// were, one that changed read again, and "Refresh" reads them all anew.
namespace {

using namespace std::chrono_literals;
using tal::Path;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Standing;
using twa::trial::Desk;

// How many entries the large library holds.
constexpr int many = 10000;

// The library of films /Filmy of the disk of `desk`, of `count` films, each in a folder of its
// own where every tenth lies loose (to be moved), each folder with a description of its length.
void shelve(Desk& desk, int count) {
    desk.make_folder("/Filmy");

    for (int at = 0; at < count; ++at) {
        const std::string title = "Film " + std::to_string(at) + " (" + std::to_string(1950 + at % 70) + ")";

        if (at % 10 == 9) {
            desk.write_file("/Filmy/Film." + std::to_string(at) + "." + std::to_string(1950 + at % 70) + ".1080p.mkv", "f");

            continue;
        }

        desk.make_folder("/Filmy/" + title);
        desk.write_file("/Filmy/" + title + "/" + title + ".mkv", std::string(8, 'a'));
        desk.write_file("/Filmy/" + title + "/" + title + ".nfo", "<movie><runtime>" + std::to_string(90 + at % 60) + "</runtime></movie>");
    }

    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
}

// A print in the library /Filmy of `desk` of a film elsewhere, of a size no film there has: the
// films of folders are looked at for their sizes, which what is seen keeps.
void print_outside(Desk& desk) {
    twa::Prints prints{tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}};
    twa::Printed one;

    one.print = twa::Print{999, "ab", {}};
    one.place = "Inne/Ten.mkv";
    prints.keep(one);
    tal::wait(desk.loop, prints.write());
}

// Lets the loop of `desk` go until quiet and `scene` draws.
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
}

// Whether the library /Filmy of `desk` keeps what was seen of its disk.
bool kept(Desk& desk) {
    return tal::wait(desk.loop, desk.memory->look(twa::seen_file(Path{"/Filmy"}))).has_value();
}

// A card of the folder /Filmy on `files`, shown in `document` of `scene`, reading `reads` at once.
std::shared_ptr<FolderCard> open_card(Scene& scene, tal::Document& document, const std::shared_ptr<twa::Measured>& files, twa::Reads reads) {
    const auto card = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{files}, Path{"/Filmy"});

    card->set_reads(reads);
    (void)document.children().add(card->viewed());
    scene.show(document);

    return card;
}

// Waits on the loop of `desk` until `card` recognized every entry from the disk, past `patience`
// at most.
void await_recognition(Desk& desk, const FolderCard& card, std::chrono::milliseconds patience = std::chrono::minutes{5}) {
    tal::testing::wait_until(__FILE__, __LINE__, "never came: the recognition", desk.loop, [&card] { return card.recognition() != nullptr && !card.recognition()->running() && card.recognition()->done() == card.recognition()->total(); }, patience);
}

}

// Ten thousand films, a print of another beside them, listed in portions of 500 held after the
// first: the first 500 rows show and the row of state says the folder is still being read; once let
// go the rest come, and the entries are recognized; a second card reads none of them from the disk,
// only the library's own files, and recognizes them all the same; a film changed is read again (its
// new description found, not that of another beside an unchanged film); "Refresh" reads them all.
TRIAL("Scaling: ten thousand films, the first rows before the rest, seen once") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};
    tal::Document document{scene.time()};

    shelve(desk, many);
    print_outside(desk);
    desk.slow->portion = 500;
    desk.slow->rest_held = true;

    const auto files = std::make_shared<twa::Measured>(desk.slow, true);
    const auto card = open_card(scene, document, files, twa::Reads{4, 8});

    UNTIL(desk.loop, card->listing_more() && desk.slow->waiting() == 1);
    scene.wait(300ms);

    SAME(card->count(), std::size_t{500});
    OUGHT(scene.where(twa::said::folder::listing_more(500, "/Filmy", "500")).has_value());
    OUGHT(card->recognition() == nullptr);

    desk.slow->rest_held = false;
    desk.slow->release();
    UNTIL(desk.loop, !card->listing_more() && card->count() == std::size_t{many + 1});
    SAME(card->names().size(), std::size_t{many + 2});
    await_recognition(desk, *card);
    QUIETED(desk.loop);

    const twa::Recognition& first = *card->recognition();

    SAME(first.total(), std::size_t{many});
    SAME(first.counted(Standing::moving), std::size_t{many / 10});
    SAME(first.counted(Standing::placed), std::size_t{many - many / 10});
    SAME(first.of("Film 0 (1950)")->length, std::string{"1:30"});
    OUGHT(files->counts().reads >= std::size_t{many});
    OUGHT(files->counts().looks >= std::size_t{many - many / 10});

    UNTIL(desk.loop, kept(desk));

    const std::map<std::string, twa::Recognized> before = first.all();

    files->reset();

    tal::Document again{scene.time()};
    const auto second = open_card(scene, again, files, twa::Reads{4, 8});

    UNTIL(desk.loop, !second->listing_more() && second->count() == std::size_t{many + 1});
    await_recognition(desk, *second);
    QUIETED(desk.loop);

    SAME(second->recognition()->all().size(), before.size());

    for (const auto& [name, one] : before) {
        const twa::Recognized* now = second->recognition()->of(name);

        OUGHT(now != nullptr && now->standing == one.standing && now->length == one.length && now->target == one.target);
    }

    OUGHT(files->counts().reads <= std::size_t{8});
    OUGHT(files->counts().looks <= std::size_t{8});

    desk.write_file("/Filmy/Film.9.1959.1080p.nfo", "<movie><runtime>100</runtime></movie>");
    desk.write_file("/Filmy/Film.19.1969.1080p.nfo", "<movie><runtime>100</runtime></movie>");
    desk.write_file("/Filmy/Film.9.1959.1080p.mkv", "changed");
    files->reset();
    second->refresh();
    UNTIL(desk.loop, !second->reading() && !second->listing_more() && second->count() == std::size_t{many + 3});
    await_recognition(desk, *second);
    QUIETED(desk.loop);

    OUGHT(files->counts().reads >= std::size_t{1} && files->counts().reads <= std::size_t{32});
    SAME(second->recognition()->of("Film.9.1959.1080p.mkv")->standing, Standing::moving);
    SAME(second->recognition()->of("Film.9.1959.1080p.mkv")->length, std::string{"1:40"});
    SAME(second->recognition()->of("Film.19.1969.1080p.mkv")->length, std::string{});

    files->reset();
    second->reread();
    UNTIL(desk.loop, second->recognition()->running());
    await_recognition(desk, *second);
    QUIETED(desk.loop);

    OUGHT(files->counts().reads >= std::size_t{many});
    SAME(second->recognition()->of("Film.19.1969.1080p.mkv")->length, std::string{"1:40"});
}

// A folder listed in portions held after the first, stopped there: the first entries stay shown,
// the row of state says the list is short, and nothing is recognized of a list known to be short;
// nor of one the server broke off past its first portion, which says why. Portions coming faster
// than they are shown are shown at the end, all of them.
TRIAL("Scaling: a listing stopped or broken past its first portion says the list is short") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};
    tal::Document document{scene.time()};

    shelve(desk, 30);
    desk.slow->portion = 10;
    desk.slow->rest_held = true;

    const auto files = std::make_shared<twa::Measured>(desk.slow, true);
    const auto card = open_card(scene, document, files, twa::Reads{4, 8});

    UNTIL(desk.loop, card->listing_more() && desk.slow->waiting() == 1);

    card->stop();
    settle(desk, scene);

    OUGHT(!card->listing_more() && !card->reading());
    SAME(card->count(), std::size_t{10});
    SAME(card->trouble(), twa::said::folder::short_list("/Filmy"));
    OUGHT(scene.where(twa::said::folder::short_list("/Filmy")).has_value());

    desk.slow->rest_held = false;
    desk.slow->release();
    QUIETED(desk.loop);

    SAME(card->count(), std::size_t{10});
    OUGHT(card->recognition() == nullptr);

    desk.make_folder("/Inne");

    for (int at = 0; at < 30; ++at) desk.write_file("/Inne/" + std::to_string(at) + ".txt", "t");

    tal::Document whole{scene.time()};
    const auto quick = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{files}, Path{"/Inne"});

    (void)whole.children().add(quick->viewed());
    scene.show(whole);
    UNTIL(desk.loop, !quick->reading() && !quick->listing_more());
    settle(desk, scene);

    SAME(quick->names().size(), std::size_t{31});

    desk.slow->rest_broken = true;
    card->refresh();
    UNTIL(desk.loop, !card->reading() && !card->listing_more());
    settle(desk, scene);

    SAME(card->count(), std::size_t{10});
    OUGHT(card->trouble().find("/Filmy") != std::string::npos && card->trouble() != twa::said::folder::short_list("/Filmy"));
    OUGHT(card->recognition() == nullptr);
}

// Forty films on a disk that answers late: the recognition reads four at once on this computer and
// never more, eight on the network, and none twice; what it read is the same either way. The card
// looks once at the library's trash beside them, which may make one more at once.
TRIAL("Scaling: as many read at once as the options say, more on the network") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};
    tal::Document document{scene.time()};

    shelve(desk, 40);
    desk.slow->late = 5ms;

    const auto local = std::make_shared<twa::Measured>(desk.slow, true);
    const auto card = open_card(scene, document, local, twa::Reads{4, 8});

    await_recognition(desk, *card, 60s);
    QUIETED(desk.loop);
    UNTIL(desk.loop, kept(desk));

    OUGHT(local->counts().most_at_once >= std::uint64_t{4} && local->counts().most_at_once <= std::uint64_t{5});
    OUGHT(local->counts().looks <= std::size_t{4});
    SAME(card->recognition()->counted(Standing::placed), std::size_t{36});

    tal::wait(desk.loop, desk.memory->remove(twa::seen_file(Path{"/Filmy"})));
    desk.slow->remote = true;

    const auto network = std::make_shared<twa::Measured>(desk.slow, true);
    tal::Document again{scene.time()};
    const auto second = open_card(scene, again, network, twa::Reads{4, 8});

    await_recognition(desk, *second, 60s);
    QUIETED(desk.loop);

    OUGHT(network->counts().most_at_once >= std::uint64_t{8} && network->counts().most_at_once <= std::uint64_t{9});
    SAME(second->recognition()->counted(Standing::placed), std::size_t{36});
    SAME(second->recognition()->all(), card->recognition()->all());
}

// What the disk said of an entry, kept and read back whole, good only while the entry has the same
// time of change and size; seen.json of another kind of library
// or another server, or not one at all, gives nothing; two twa writing it keep each other's.
TRIAL("Scaling: what is seen is kept whole, merged, and of its own library only") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    const Path root{"/Filmy"};

    desk.make_folder("/Filmy/.twa");

    twa::Recognized known;

    known.standing = Standing::placed;
    known.name = twa::Named{"Heat", 1995, std::nullopt, std::nullopt, std::nullopt, {}, 1};
    known.now = "Heat (1995)/Heat (1995).mkv";
    known.target = "Heat (1995)/Heat (1995).mkv";
    known.length = "2:50";
    known.runtime = std::chrono::minutes{170};
    known.duration = std::chrono::seconds{10200};
    known.described_year = 1995;
    known.edition = true;
    known.known = {twa::Identity{"tmdb", "949"}};
    known.inside = {{"a", "b"}};

    twa::Glimpse glimpse{"Heat (1995)", true, 0, 42, 8, std::vector<twa::FolderStamp>{{"Heat (1995)/Subs", 41}}, known};
    twa::Glimpse other{"Alien (1979)", true, 0, 7, std::nullopt, std::nullopt, known};
    twa::Seen one{files, root, twa::Library{}};
    twa::Seen two{files, root, twa::Library{}};

    tal::wait(desk.loop, one.read());
    tal::wait(desk.loop, two.read());
    one.keep(glimpse);
    two.keep(other);
    tal::wait(desk.loop, one.write());
    tal::wait(desk.loop, two.write());

    twa::Seen three{files, root, twa::Library{}};

    tal::wait(desk.loop, three.read());

    SAME(three.size(), std::size_t{2});
    OUGHT(three.of(glimpse) != nullptr && *three.of(glimpse) == glimpse);
    OUGHT(three.of(other) != nullptr);

    twa::Glimpse later = glimpse;

    later.modified = 43;

    OUGHT(three.of(later) == nullptr);

    twa::Glimpse bigger = glimpse;

    bigger.size = 1;

    OUGHT(three.of(bigger) == nullptr);

    twa::Library plex;

    plex.server = twa::Server::plex;

    twa::Seen elsewhere{files, root, plex};

    tal::wait(desk.loop, elsewhere.read());

    SAME(elsewhere.size(), std::size_t{0});

    desk.write_file("/Filmy/.twa/seen.json", "not json");

    twa::Seen broken{files, root, twa::Library{}};

    tal::wait(desk.loop, broken.read());

    SAME(broken.size(), std::size_t{0});
}
