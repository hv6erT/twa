#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/fs.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/share.hpp"
#include "tal/task.hpp"
#include "tal/trouble.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "folderreach.hpp"
#include "foldershelf.hpp"
#include "library.hpp"
#include "said.hpp"
#include "stepping.hpp"

// The parts of a folder card on their own: the library of the folder shown (`FolderShelf`), what it
// tells and in which order, the rows sifted, a tidying that stopped finished, taken back or left;
// the shares of the network (`FolderReach`), reached with the login held, through twa's window or
// the system's, given up, and what each step tells.

namespace {

using tal::Path;
using tal::fs::Share;
using twa::FolderReach;
using twa::FolderShelf;
using twa::Reaching;
using twa::Standing;
using twa::trial::Desk;

// The library of films /Filmy of the disk of `desk`: a film to be moved, one in a folder of another
// name, one without a year, one in place; and /Inne, no library.
void shelved(Desk& desk) {
    desk.folder("/Filmy/Alien (1979)");
    desk.file("/Filmy/Alien (1979)/Alien (1979).mkv", "a");
    desk.file("/Filmy/Diuna.2021.2160p.WEB-DL.mkv", "d");
    desk.folder("/Filmy/Solaris.1972.DVD");
    desk.file("/Filmy/Solaris.1972.DVD/Solaris.1972.DVD.mkv", "s");
    desk.file("/Filmy/Heat [1080p].mkv", "h");
    desk.folder("/Inne");
    tal::wait(desk.loop, twa::founded(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
}

// A tidying of /Filmy of `desk` stopped after its first steps: Diuna moved, Heat refused by a film
// of that name where it goes.
void stopped(Desk& desk) {
    const tal::Port<tal::fs::Files> files{desk.memory};
    const Path root{"/Filmy"};
    auto log = std::make_shared<twa::TidyLog>();

    desk.folder("/Filmy/Heat (1995)");
    desk.file("/Filmy/Heat (1995)/Heat (1995).mkv", "taken");
    log->steps = twa::planned(root, root / "Diuna.2021.2160p.WEB-DL.mkv", false, twa::Recognized{Standing::moving, {}, "Diuna.2021.2160p.WEB-DL.mkv", "Diuna (2021)/Diuna (2021).mkv"});

    for (twa::TidyStep& one : twa::planned(root, root / "Heat [1080p].mkv", false, twa::Recognized{Standing::moving, {}, "Heat [1080p].mkv", "Heat (1995)/Heat (1995).mkv"}))
        log->steps.push_back(one);

    try {
        (void)tal::wait(desk.loop, twa::carried_out(files, root, log));
    } catch (const tal::Trouble&) {
    }
}

// What `shelf` tells, written into `heard` as it comes, the hooks kept in `hooks`: "rows",
// "retold" and "folder" (`Reshelved`), "restated", "tallied", "tidied".
void listened(FolderShelf& shelf, std::vector<std::string>& heard, tal::Hooks& hooks) {
    hooks.add(shelf.on<twa::Reshelved>([&heard](twa::Reshelved& one) {
        switch (one.what) {
            case twa::Reshelved::What::rows: heard.emplace_back("rows"); break;
            case twa::Reshelved::What::retold: heard.emplace_back("retold"); break;
            case twa::Reshelved::What::folder: heard.emplace_back("folder"); break;
        }
    }));
    hooks.add(shelf.on<twa::Restated>([&heard](twa::Restated&) { heard.emplace_back("restated"); }));
    hooks.add(shelf.on<twa::Tallied>([&heard](twa::Tallied&) { heard.emplace_back("tallied"); }));
    hooks.add(shelf.on<twa::Tidied>([&heard](twa::Tidied& one) { heard.emplace_back(one.traces.empty() ? "tidied empty" : "tidied"); }));
}

// What `reach` tells, written into `heard` as it comes, the hooks kept in `hooks`: "restated",
// "wanted NAME" (" system" after it for the system's one), "answered WHY", "reached PATH".
void listened(FolderReach& reach, std::vector<std::string>& heard, tal::Hooks& hooks) {
    hooks.add(reach.on<twa::Restated>([&heard](twa::Restated&) { heard.emplace_back("restated"); }));
    hooks.add(reach.on<twa::LoginWanted>([&heard](twa::LoginWanted& one) { heard.push_back("wanted " + one.share.name + (one.system ? " system" : "")); }));
    hooks.add(reach.on<twa::LoginAnswered>([&heard](twa::LoginAnswered& one) { heard.push_back("answered " + one.refused); }));
    hooks.add(reach.on<twa::Reached>([&heard](twa::Reached& one) { heard.push_back("reached " + one.path.text()); }));
}

// The disk of `desk` with the server "teka": its shares Biblioteka (connected) and Oczekujace
// (remembered, wanting a login), each a folder of the memory.
void networked(Desk& desk) {
    desk.folder("/net/teka/Biblioteka/Filmy");
    desk.folder("/net/teka/Oczekujace");
    desk.slow->shared = {{"teka/biblioteka", "/net/teka/Biblioteka"}, {"teka/oczekujace", "/net/teka/Oczekujace"}};
    desk.slow->connected = {tal::fs::Connection{Share{"teka", "Biblioteka", "", ""}, true}, tal::fs::Connection{Share{"teka", "Oczekujace", "", ""}, false}};
    desk.slow->locked = {"teka/oczekujace"};
}

// How many of `entries` `shelf` admits.
std::size_t admitted(const FolderShelf& shelf, const std::vector<tal::fs::Entry>& entries) {
    return static_cast<std::size_t>(std::count_if(entries.begin(), entries.end(), [&shelf](const tal::fs::Entry& one) { return shelf.admits(one); }));
}

}

// A folder found in a library has its rows shown in the columns of a library ("rows"), then the
// card says so ("restated"); every step of the recognition retells the rows and the counts. A
// folder left before it was found is not found at all. Sifted by a state, the rows show anew with
// those entries alone, and the recognition shows them anew rather than retelling them; sifted by it
// once more, all again. A folder outside a library after one shows plain entries again and says so,
// the counts with it; another one outside tells nothing.
TRIAL("Folder parts: the library of a folder told in order, sifted, given up for plain entries") {
    Desk desk;

    shelved(desk);

    const std::vector<tal::fs::Entry> entries = tal::wait(desk.loop, desk.memory->list(Path{"/Filmy"}));
    FolderShelf shelf{tal::Port<tal::fs::Files>{desk.memory}, entries};
    std::vector<std::string> heard;
    tal::Hooks hooks;

    listened(shelf, heard, hooks);
    shelf.shelve(Path{"/Filmy"});
    shelf.left();
    QUIETED(desk.loop);

    OUGHT(heard.empty());
    OUGHT(shelf.recognition() == nullptr);
    OUGHT(shelf.found() == twa::Found::none);

    shelf.shelve(Path{"/Filmy"});
    QUIETED(desk.loop);

    OUGHT(shelf.found() == twa::Found::library);
    OUGHT(shelf.recognition() != nullptr && shelf.recognition()->root().same(Path{"/Filmy"}));
    OUGHT(shelf.shared().get() == shelf.recognition());
    SAME(shelf.recognition()->done(), shelf.recognition()->total());

    const auto shown = std::find(heard.begin(), heard.end(), "rows");

    OUGHT(shown != heard.end() && shown + 1 != heard.end() && *(shown + 1) == "restated");
    OUGHT(std::find(heard.begin(), heard.end(), "retold") != heard.end());
    SAME(std::count(heard.begin(), heard.end(), "retold"), std::count(heard.begin(), heard.end(), "tallied"));
    SAME(admitted(shelf, entries), entries.size());

    const std::size_t moving = shelf.recognition()->counted(Standing::moving);

    OUGHT(moving > 0 && moving < entries.size());

    heard.clear();
    shelf.sift(Standing::moving);

    SAME(heard, (std::vector<std::string>{"rows", "tallied"}));
    OUGHT(shelf.sifted() == Standing::moving);
    SAME(admitted(shelf, entries), moving);

    heard.clear();
    shelf.again();
    shelf.shelve(Path{"/Filmy"});
    QUIETED(desk.loop);

    OUGHT(shelf.sifted() == Standing::moving);
    OUGHT(std::find(heard.begin(), heard.end(), "retold") == heard.end());
    OUGHT(std::count(heard.begin(), heard.end(), "rows") > 1);

    heard.clear();
    shelf.sift(Standing::moving);

    SAME(heard, (std::vector<std::string>{"rows", "tallied"}));
    OUGHT(!shelf.sifted().has_value());
    SAME(admitted(shelf, entries), entries.size());

    heard.clear();
    shelf.sift(Standing::placed);
    shelf.shelve(Path{"/Inne"});
    QUIETED(desk.loop);

    SAME(heard, (std::vector<std::string>{"rows", "tallied", "rows", "restated", "tallied"}));
    OUGHT(shelf.recognition() == nullptr);
    OUGHT(shelf.found() == twa::Found::none);
    OUGHT(!shelf.sifted().has_value());

    heard.clear();
    shelf.sift(Standing::moving);
    shelf.shelve(Path{"/Inne"});
    QUIETED(desk.loop);

    OUGHT(heard.empty());
}

// A folder card of a library tells every row changed as the recognition goes on, so that every
// view shows the states anew; sifted by a state, it shows the rows anew instead (the entries that
// stand so may change), telling none of them changed.
TRIAL("Folder parts: the rows of a card retold as the library is recognized") {
    Desk desk;

    shelved(desk);

    auto card = std::make_shared<twa::FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"});
    std::size_t whole = 0;
    std::size_t reset = 0;
    const tal::Hook heard = card->rows()->on<tal::Changes>([&](tal::Changes& one) {
        if (one.kind == tal::Changes::Kind::changed && one.from == 0 && one.count == card->rows()->rows()) ++whole;

        if (one.kind == tal::Changes::Kind::reset) ++reset;
    });

    QUIETED(desk.loop);

    OUGHT(card->recognition() != nullptr && card->recognition()->done() == card->recognition()->total());
    OUGHT(whole > 0);

    card->sift(Standing::moving);
    whole = 0;
    reset = 0;
    card->reread();
    QUIETED(desk.loop);

    OUGHT(card->sifted() == Standing::moving);
    SAME(whole, std::size_t{0});
    OUGHT(reset > 1);
    SAME(card->count(), card->recognition()->counted(Standing::moving));
}

// A library whose tidying stopped says so once found. Finished, the shelf says it is at work, then
// tells the tidying to the journal ("tidied", with what it did), says it is done and has the folder
// read again; taken back, the same without the tidying; left for later, it only says so, asks
// nothing when finished or taken back after, and says nothing of it when found again.
TRIAL("Folder parts: a tidying that stopped finished, taken back or left for later") {
    for (int way = 0; way < 3; ++way) {
        Desk desk;

        shelved(desk);
        stopped(desk);

        const std::vector<tal::fs::Entry> entries = tal::wait(desk.loop, desk.memory->list(Path{"/Filmy"}));
        FolderShelf shelf{tal::Port<tal::fs::Files>{desk.memory}, entries};
        std::vector<std::string> heard;
        tal::Hooks hooks;

        listened(shelf, heard, hooks);
        shelf.shelve(Path{"/Filmy"});
        QUIETED(desk.loop);

        OUGHT(shelf.interrupted() != nullptr);
        OUGHT(!shelf.resuming());

        heard.clear();

        if (way == 0) {
            desk.gone("/Filmy/Heat (1995)/Heat (1995).mkv");
            shelf.resume();

            OUGHT(shelf.resuming());
            SAME(heard, (std::vector<std::string>{"restated"}));

            QUIETED(desk.loop);

            SAME(heard, (std::vector<std::string>{"restated", "tidied", "restated", "folder"}));
            OUGHT(shelf.interrupted() == nullptr);
            OUGHT(!shelf.resuming());
        } else if (way == 1) {
            shelf.take_back();

            OUGHT(shelf.resuming());

            QUIETED(desk.loop);

            SAME(heard, (std::vector<std::string>{"restated", "restated", "folder"}));
            OUGHT(shelf.interrupted() == nullptr);
            OUGHT(!shelf.resuming());
        } else {
            shelf.postpone();

            SAME(heard, (std::vector<std::string>{"restated"}));
            OUGHT(shelf.interrupted() == nullptr);

            shelf.resume();
            shelf.take_back();
            shelf.postpone();

            SAME(heard, (std::vector<std::string>{"restated"}));

            shelf.shelve(Path{"/Filmy"});
            QUIETED(desk.loop);

            OUGHT(shelf.interrupted() == nullptr);
            OUGHT(tal::wait(desk.loop, twa::pending_tidy(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"})).has_value());
        }
    }
}

// A folder card that goes elsewhere while it still finds whether its folder lies in a library gives
// that up: gone to a folder whose server does not answer, it shows that folder unavailable and
// recognizes nothing of the library it left.
TRIAL("Folder parts: a library found too late for a card gone elsewhere") {
    using namespace std::chrono_literals;

    Desk desk;

    shelved(desk);
    desk.slow->offline = {"/Inne"};
    desk.slow->late = 100ms;

    auto card = std::make_shared<twa::FolderCard>(tal::Port<tal::fs::Files>{desk.slow}, Path{"/Filmy"});

    UNTIL(desk.loop, !card->reading());

    OUGHT(card->folder().same(Path{"/Filmy"}));
    OUGHT(card->recognition() == nullptr);

    card->go(Path{"/Inne"});
    QUIETED(desk.loop);
    tal::wait(desk.loop, []() -> tal::Task<void> { co_await tal::after(300ms); }());
    QUIETED(desk.loop);

    OUGHT(card->reaching().stage == Reaching::Stage::offline);
    OUGHT(card->recognition() == nullptr);
    OUGHT(card->shelf() == twa::Found::none);
}

// A folder card that goes to a folder after a share failed says no more of the share, from the
// moment it begins to read; a share reached from this computer is gone into.
TRIAL("Folder parts: a share that failed forgotten when the card goes elsewhere") {
    Desk desk;

    networked(desk);

    auto card = std::make_shared<twa::FolderCard>(tal::Port<tal::fs::Files>{desk.slow}, Path{});

    QUIETED(desk.loop);
    card->reach(Share{"teka", "Brak", "", ""});
    QUIETED(desk.loop);

    OUGHT(card->reaching().stage == Reaching::Stage::failed);
    OUGHT(card->computer());

    desk.slow->hold();
    card->go(Path{"/net/teka/Biblioteka"});
    UNTIL(desk.loop, desk.slow->waiting() > 0);

    OUGHT(card->reading());
    OUGHT(card->reaching().stage == Reaching::Stage::none);

    desk.slow->release();
    QUIETED(desk.loop);

    OUGHT(card->reaching().stage == Reaching::Stage::none);
    OUGHT(card->folder().same(Path{"/net/teka/Biblioteka"}));

    card->up();
    QUIETED(desk.loop);
    card->reach(Share{"teka", "Biblioteka", "", ""});
    QUIETED(desk.loop);

    OUGHT(card->folder().same(Path{"/net/teka/Biblioteka"}));
}

// A folder card whose library's tidying stopped reads its folder again once it is taken back, as
// on a disk it does not watch, and shows what came back.
TRIAL("Folder parts: a card reads its folder again after a tidying taken back") {
    Desk desk;

    shelved(desk);
    stopped(desk);
    desk.slow->unwatched = true;

    auto card = std::make_shared<twa::FolderCard>(tal::Port<tal::fs::Files>{desk.slow}, Path{"/Filmy"});

    QUIETED(desk.loop);

    const auto named = [&card](const std::string& name) {
        const std::vector<std::string> names = card->names();

        return std::find(names.begin(), names.end(), name) != names.end();
    };

    OUGHT(card->interrupted() != nullptr);
    OUGHT(named("Diuna (2021)"));
    OUGHT(!named("Diuna.2021.2160p.WEB-DL.mkv"));

    card->take_back();
    QUIETED(desk.loop);

    OUGHT(card->interrupted() == nullptr);
    OUGHT(named("Diuna.2021.2160p.WEB-DL.mkv"));
    OUGHT(!named("Diuna (2021)"));
}

// A share reached with the login the system holds tells the folder to go into and is kept among
// the places; one given up before it answered tells nothing. One that wants a login asks for twa's
// window ("wanted"), saying so first; a login refused says why ("answered" with it), asking still,
// and the right one, remembered by the system, says it went and tells the folder. A login typed
// while none is asked for is wiped and given to no one.
TRIAL("Folder parts: a share reached with the login held, or with one typed in twa's window") {
    Desk desk;

    networked(desk);

    FolderReach reach{tal::Port<tal::fs::Files>{desk.slow}};
    auto places = std::make_shared<twa::Places>();
    std::vector<std::string> heard;
    tal::Hooks hooks;

    reach.places(places);
    listened(reach, heard, hooks);
    reach.reach(Share{"teka", "Biblioteka", "", ""});
    reach.left();
    QUIETED(desk.loop);

    OUGHT(heard.empty());
    OUGHT(reach.reaching().stage == Reaching::Stage::none);
    OUGHT(places->all().empty());

    reach.reach(Share{"teka", "Biblioteka", "", ""});
    QUIETED(desk.loop);

    SAME(heard, (std::vector<std::string>{"reached /net/teka/Biblioteka"}));
    OUGHT(reach.reaching().stage == Reaching::Stage::none);
    OUGHT(places->holds(Share{"TEKA", "biblioteka", "", ""}));

    heard.clear();
    reach.reach(Share{"teka", "Oczekujace", "", ""});
    QUIETED(desk.loop);

    SAME(heard, (std::vector<std::string>{"restated", "wanted Oczekujace"}));
    OUGHT(reach.reaching().stage == Reaching::Stage::asking);
    SAME(reach.reaching().address, tal::fs::written(Share{"teka", "Oczekujace", "", ""}));

    desk.slow->login = "hubert:tajne";
    heard.clear();
    reach.log_in("hubert", "zle", false);

    OUGHT(reach.reaching().stage == Reaching::Stage::connecting);

    QUIETED(desk.loop);

    SAME(heard, (std::vector<std::string>{"restated", "restated", "answered " + twa::said::network::denied()}));
    OUGHT(reach.reaching().stage == Reaching::Stage::asking);
    SAME(desk.slow->logged, 1);

    heard.clear();
    reach.log_in("hubert", "tajne", true);
    QUIETED(desk.loop);

    SAME(heard, (std::vector<std::string>{"restated", "answered ", "reached /net/teka/Oczekujace"}));
    OUGHT(reach.reaching().stage == Reaching::Stage::none);
    OUGHT(desk.slow->remembered);
    OUGHT(places->holds(Share{"teka", "Oczekujace", "", ""}));

    heard.clear();
    reach.log_in("hubert", "tajne", false);
    QUIETED(desk.loop);

    OUGHT(heard.empty());
    SAME(desk.slow->logged, 2);
}

// With the system's login a share that wants one goes through the system's window, the stage said
// as it connects and as it fails; another login asks the system's window anew, and where the
// system has none, asks for a console ("wanted", of the system). Given up, the share is left and
// said so; given up again, nothing. A share not there fails without asking for a login. A folder
// said unavailable stays so when the card reads elsewhere; any other stage goes.
TRIAL("Folder parts: a share through the system's window, failed, asked again, given up") {
    Desk desk;

    networked(desk);
    desk.slow->admits = false;

    FolderReach reach{tal::Port<tal::fs::Files>{desk.slow}};
    std::vector<std::string> heard;
    tal::Hooks hooks;

    listened(reach, heard, hooks);
    reach.login(twa::Login::system);
    reach.reach(Share{"teka", "Oczekujace", "", ""});
    QUIETED(desk.loop);

    SAME(heard, (std::vector<std::string>{"restated", "restated"}));
    OUGHT(reach.reaching().stage == Reaching::Stage::failed);
    OUGHT(reach.reaching().kind == tal::Kind::denied && !reach.reaching().why.empty());
    SAME(desk.slow->prompted, 1);
    SAME(desk.slow->prompted_again, 0);

    heard.clear();
    reach.relogin();
    QUIETED(desk.loop);

    SAME(heard, (std::vector<std::string>{"restated", "restated", "restated"}));
    OUGHT(reach.reaching().stage == Reaching::Stage::failed);
    SAME(desk.slow->prompted_again, 1);

    desk.slow->windowless = true;
    heard.clear();
    reach.relogin();
    QUIETED(desk.loop);

    SAME(heard, (std::vector<std::string>{"restated", "restated", "restated", "wanted Oczekujace system"}));
    OUGHT(reach.reaching().stage == Reaching::Stage::asking);

    heard.clear();
    reach.relogin();
    reach.unreached();

    SAME(heard, (std::vector<std::string>{"restated"}));
    OUGHT(reach.reaching().stage == Reaching::Stage::none);

    reach.unreached();
    reach.relogin();
    QUIETED(desk.loop);

    SAME(heard, (std::vector<std::string>{"restated"}));

    heard.clear();
    reach.reach(Share{"teka", "Brak", "", ""});
    QUIETED(desk.loop);

    SAME(heard, (std::vector<std::string>{"restated"}));
    OUGHT(reach.reaching().stage == Reaching::Stage::failed);
    OUGHT(reach.reaching().kind == tal::Kind::missing);
    SAME(desk.slow->prompted, 3);

    reach.left();

    OUGHT(reach.reaching().stage == Reaching::Stage::none);

    reach.stand(Reaching{Reaching::Stage::offline, "/net/teka/Biblioteka"});
    reach.left();

    OUGHT(reach.reaching().stage == Reaching::Stage::offline);
}
