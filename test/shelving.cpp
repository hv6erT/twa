#include <chrono>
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

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "library.hpp"
#include "said.hpp"
#include "shelving.hpp"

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
void shelved(Desk& desk) {
    desk.folder("/Filmy/Alien (1979)");
    desk.file("/Filmy/Alien (1979)/Alien (1979).mkv", std::string(50, 'a'));
    desk.file("/Filmy/Alien (1979)/Alien (1979).nfo", "<movie><title>Alien</title><runtime>117</runtime></movie>");
    desk.file("/Filmy/Alien (1979)/0-zwiastun.mkv", "z");
    desk.file("/Filmy/Diuna.2021.2160p.WEB-DL.mkv", "d");
    desk.file("/Filmy/Heat [1080p].mkv", "h");
    desk.file("/Filmy/VID_2024_wesele.mp4", "v");
    desk.folder("/Filmy/Poirot (1989-2013)/Season 01");
    desk.file("/Filmy/Poirot (1989-2013)/Season 01/Poirot S01E01 - The Adventure of the Clapham Cook.mkv", "1");
    desk.file("/Filmy/Poirot (1989-2013)/Season 01/Poirot S01E02 - Murder in the Mews.mkv", "2");
    desk.file("/Filmy/notatki.txt", "n");
    desk.folder("/Inne");
    desk.file("/Inne/Heat [1080p].mkv", "h");
    tal::wait(desk.loop, twa::founded(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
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

    shelved(desk);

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

// The recognition goes in the background: while a folder of a film is read, the entries wait (⧗)
// and the row under the counts says how far it is; Esc stops it, what waits staying so, and a new
// read starts it again, keeping what was recognized.
TRIAL("Shelving: the recognition waits on the disk and stops with Esc") {
    Desk desk;
    Scene scene{{.screen = {120, 20}}};
    tal::Document document{scene.time()};

    shelved(desk);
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
