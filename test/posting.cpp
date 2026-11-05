#include "twa/mailbox.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/message.hpp"
#include "talcite/modals.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/mailboxdialog.hpp"
#include "twa/mailboxesdialog.hpp"
#include "twa/panels.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/syncdialog.hpp"

#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// Mailboxes on screen: when a mailbox asks, what the consent window shows, what the modes do, "Not
// now" and "Sync now", a new mailbox from the list, and a mailbox into a library through the drop-in
// plan. The settings lie in the trial's folder, and the mailbox ledgers beside them.

using namespace twa::mail;

namespace {

namespace stdfs = std::filesystem;

// Writes a file under `root`, creating its folders, and gives its path.
stdfs::path put(const stdfs::path& root, const std::string& relative, const std::string& content = "x") {
    const stdfs::path where = root / talcite::fs::from_string(relative);

    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << content;

    return where;
}

// The whole contents of a file; empty when it cannot be read.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// Whether anything, a dangling link included, stands at the path.
bool there(const stdfs::path& where) {
    std::error_code why;

    return stdfs::exists(stdfs::symlink_status(where, why));
}

// The XML codec over pugixml, for NFO files.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// A trial folder with settings and the two ends of a mailbox: "tu" (here) and "tam" (there).
struct Office {
    stdfs::path root;
    stdfs::path here;
    stdfs::path there;
    twa::Settings settings;

    // Makes the folders of both ends and of the settings.
    explicit Office(const std::string& name)
        : root(nooked(name)), here(root / "tu"), there(root / "tam"), settings(root / "ustawienia" / "settings.json") {
        std::error_code why;

        stdfs::create_directories(here, why);
        stdfs::create_directories(there, why);
        stdfs::create_directories(root / "ustawienia", why);

        // The consent windows answer at once here; the pause of sudden windows has its own trials.
        settings.set("panel", "guard", 0);
    }

    // A new mailbox between the two ends, saved as the only one in the settings.
    Mailbox opened(Kind kind, Mode mode) {
        Mailbox made = fresh(here, there, kind);

        made.mode = mode;

        set_mailboxes(settings, {made});

        return made;
    }
};

// Waits until the topmost window over the panels is a `T`.
template <typename T>
bool showing(talcite::Loop& loop, const twa::ui::Panels& one) {
    return awaited(loop, [&one] { return dynamic_cast<T*>(one.modals()->current()) != nullptr; });
}

// Waits until the panel shows `until` with its entries read, and in a library its shelf items.
bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty() && !one.shelving(); });
}

// The first button with this text under the node, or null.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// The first field under the node, or null.
talcite::ui::Field* field(talcite::ui::Node& under) {
    if (auto* mine = dynamic_cast<talcite::ui::Field*>(&under); mine != nullptr) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Field* found = field(*under.children()[at]); found != nullptr) return found;

    return nullptr;
}

// Presses a button of the topmost window directly. The window is held for the press, as the key and
// mouse paths hold it: otherwise a button that closes the window would die with it in the middle of
// its own event.
void picked(twa::ui::Panels& one, const std::string& text) {
    const std::shared_ptr<talcite::ui::Node> window = one.modals()->current()->shared_from_this();

    if (talcite::ui::Button* found = button(*window, text); found != nullptr) found->pick();
}

// The panels rendered at 120x34, as text with one line per row.
std::string screen(twa::ui::Panels& one) {
    const talcite::Snapshot made = one.render({{0, 0}, {120, 34}});

    std::string all;

    for (int y = 0; y < 34; ++y) all += read(made, y) + "\n";

    return all;
}

// Whether the rendered screen contains the text.
bool says(twa::ui::Panels& one, const std::string& what) { return screen(one).find(what) != std::string::npos; }

}

// Entering an outgoing mailbox with a new file: the panel title says how many wait, the consent
// window shows the file ticked in the new section, and Sync copies it to the other end. Afterwards
// nothing waits.
TRIAL("Mailbox on screen: entering asks, Sync copies, the title clears") {
    talcite::Loop loop;

    Office office{"twa-poczta-wejscie"};

    put(office.here, "film.mkv", "wideo");

    (void)office.opened(Kind::sending, Mode::asking);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(turned(loop, *one.left(), office.here));
    ought(showing<twa::ui::SyncDialog>(loop, one));
    same(one.left()->waiting(), std::size_t{1});

    ought(says(one, "Mailbox: tu → tam"));
    ought(says(one, "New (1)"));
    ought(says(one, "[x] film.mkv"));
    ought(says(one, "Mailbox: 1 waiting ·"));
    ought(button(*one.modals()->current(), "Sync 1") != nullptr);

    ought(pressed(one, U's'));
    ought(showing<talcite::ui::Message>(loop, one));
    ought(says(one, "Synced 1 of 1."));
    same(inside(office.there / "film.mkv"), std::string{"wideo"});
    same(inside(office.here / "film.mkv"), std::string{"wideo"});

    one.modals()->close();

    ought(awaited(loop, [&one] { return one.left()->waiting() == 0; }));
    ought(!says(one, "waiting"));

    settled(loop);
}

// While a sync runs, the quit question names it by the mailbox, as its window does ("tu → tam"),
// not by the record's name, which for a mailbox on this computer is a random id.
TRIAL("Mailbox on screen: the quit question names a running sync by its mailbox") {
    talcite::Loop loop;

    Office office{"twa-poczta-wyjscie"};

    put(office.here, "film.mkv", "wideo");

    const Mailbox box = office.opened(Kind::sending, Mode::asking);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(turned(loop, *one.left(), office.here));
    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(pressed(one, U's'));
    ought(pressed(one, talcite::ui::Code::f10));
    ought(says(one, "syncing “tu → tam”"));
    ought(!says(one, box.name));
    ought(!says(one, "“mailboxes”"));

    ought(pressed(one, talcite::ui::Code::escape));
    ought(awaited(loop, [&one] { return !one.hauling(); }));

    settled(loop);
}

// "Not now" remembers what was waiting: leaving and coming back do not ask a second time, and the
// title still says how many wait. The mailbox list (F9, Command, Mailboxes) shows the mailbox with
// the count, and Sync now asks again. A new file in the mailbox is a new state, so it asks again by
// itself.
TRIAL("Mailbox on screen: Not now remembers, Sync now asks again") {
    talcite::Loop loop;

    Office office{"twa-poczta-pozniej"};

    put(office.here, "film.mkv");

    (void)office.opened(Kind::sending, Mode::asking);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);
    one.visit(one.right(), office.root);

    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(pressed(one, U'n'));
    ought(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));
    same(one.left()->waiting(), std::size_t{1});

    one.visit(one.left(), office.root);
    ought(turned(loop, *one.left(), office.root));
    // Outside the mailbox the title says nothing about it.
    same(one.left()->waiting(), std::size_t{0});
    one.visit(one.left(), office.here);
    ought(turned(loop, *one.left(), office.here));
    ought(awaited(loop, [&one] { return one.left()->waiting() == 1; }));
    settled(loop);
    ought(one.modals()->current() == nullptr);
    ought(!there(office.there / "film.mkv"));

    (void)one.render({{0, 0}, {120, 34}});
    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'C'));
    ought(pressed(one, U'M'));
    ought(showing<twa::ui::MailboxesDialog>(loop, one));
    ought(says(one, "tu → tam"));
    ought(says(one, "outgoing"));
    ought(says(one, "Here:"));

    ought(pressed(one, U's'));
    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(pressed(one, U'n'));
    ought(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));

    // A new file: a state other than the one "Not now" was said about.
    put(office.here, "drugi.mkv");

    one.visit(one.left(), office.root);
    ought(turned(loop, *one.left(), office.root));
    one.visit(one.left(), office.here);
    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(says(one, "New (2)"));

    one.modals()->close();
    settled(loop);
}

// The mode "by itself": a safe file goes through without a window, while a runnable file waits for
// consent in its own section, unticked. The hint line says how many went by themselves.
TRIAL("Mailbox on screen: by itself moves safe files and asks about a runnable one") {
    talcite::Loop loop;

    Office office{"twa-poczta-sama"};

    put(office.here, "film.mkv", "wideo");
    put(office.here, "setup.exe", "program");

    (void)office.opened(Kind::sending, Mode::own);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(showing<twa::ui::SyncDialog>(loop, one));
    same(inside(office.there / "film.mkv"), std::string{"wideo"});
    ought(!there(office.there / "setup.exe"));
    ought(says(one, "Runnable files (1)"));
    ought(says(one, "[ ] setup.exe"));
    ought(!says(one, "New ("));
    ought(says(one, "files that went by themselves: 1"));

    // An empty choice disables the button: zero ticked is not consent.
    auto* sync = button(*one.modals()->current(), "Sync 0");

    ought(sync != nullptr && !sync->enabled());

    ought(pressed(one, U' '));
    ought(button(*one.modals()->current(), "Sync 1") != nullptr);
    ought(pressed(one, U's'));
    ought(showing<talcite::ui::Message>(loop, one));
    same(inside(office.there / "setup.exe"), std::string{"program"});

    one.modals()->close();
    settled(loop);
}

// The mode "manually": entering only counts; the title says how many wait, and no window shows.
TRIAL("Mailbox on screen: manually only counts") {
    talcite::Loop loop;

    Office office{"twa-poczta-recznie"};

    put(office.there, "a.mkv");
    put(office.there, "b.mkv");

    (void)office.opened(Kind::receiving, Mode::manual);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);
    one.visit(one.right(), office.there);

    ought(awaited(loop, [&one] { return one.left()->waiting() == 2 && one.right()->waiting() == 2; }));
    settled(loop);
    ought(one.modals()->current() == nullptr);
    ought(says(one, "Mailbox: 2 waiting ·"));
}

// F5 into a mailbox: after copying, the mailbox asks about the new files by itself; the user need
// not enter it.
TRIAL("Mailbox on screen: F5 into a mailbox asks after copying") {
    talcite::Loop loop;

    Office office{"twa-poczta-f5"};

    const stdfs::path outside = office.root / "obok";

    put(outside, "nowy.mkv", "wideo");

    (void)office.opened(Kind::sending, Mode::asking);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), outside);
    one.visit(one.right(), office.root);

    ought(turned(loop, *one.left(), outside));
    ought(turned(loop, *one.right(), office.root));
    settled(loop);
    ought(one.modals()->current() == nullptr);

    (void)one.render({{0, 0}, {120, 34}});

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::f5));
    ought(field(*one.modals()->current()) != nullptr);

    field(*one.modals()->current())->text(talcite::fs::to_string(office.here));

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&office] { return there(office.here / "nowy.mkv"); }));
    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(says(one, "[x] nowy.mkv"));

    one.modals()->close();
    settled(loop);
}

// A conflict in a two-way mailbox: two items (here wins, there wins), and ticking the second unticks
// the first. The chosen side goes through, and the old version of the other goes to the trash.
TRIAL("Mailbox on screen: a conflict is one of two sides") {
    talcite::Loop loop;

    Office office{"twa-poczta-konflikt"};

    put(office.here, "spor.txt", "pierwsza");
    put(office.there, "spor.txt", "pierwsza");

    const Mailbox box = office.opened(Kind::both, Mode::asking);

    // A ledger from the moment both ends were the same.
    const Post post{office.settings.where().parent_path() / "mailboxes", {}, twa::codecs::json()};
    const Survey first = surveyed(post, box).get();

    kept(post, box, advanced(first, {}, first.here, first.there)).get();

    put(office.here, "spor.txt", "tu dłużej");
    put(office.there, "spor.txt", "tam");

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(says(one, "Conflicts (1)"));
    ought(says(one, "× spor.txt"));

    ought(button(*one.modals()->current(), "Sync 0") != nullptr);

    ought(pressed(one, U'+'));
    ought(button(*one.modals()->current(), "Sync 1") != nullptr);

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, U' '));
    ought(button(*one.modals()->current(), "Sync 1") != nullptr);

    ought(pressed(one, U's'));
    ought(showing<talcite::ui::Message>(loop, one));

    const std::string here_now = inside(office.here / "spor.txt");
    const std::string there_now = inside(office.there / "spor.txt");

    // The second one ticked, "there wins", unticked the first.
    same(here_now, std::string{"tam"});
    same(there_now, std::string{"tam"});
    ought(there(office.here / ".twa") || there(office.there / ".twa"));

    one.modals()->close();
    settled(loop);
}

// A new mailbox from the list: the here end is the active panel's folder, the there end the other
// panel's. OK rejects an end inside the other one with a sentence; once corrected, it is saved in the
// settings, and the mailbox says at once what waits.
TRIAL("Mailbox on screen: a new mailbox from the list") {
    talcite::Loop loop;

    Office office{"twa-poczta-nowa"};

    put(office.here, "film.mkv");

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);
    one.visit(one.right(), office.there);

    ought(turned(loop, *one.left(), office.here));
    ought(awaited(loop, [&one, &office] { return one.right()->where() == office.there; }));

    (void)one.render({{0, 0}, {120, 34}});
    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'C'));
    ought(pressed(one, U'M'));
    ought(showing<twa::ui::MailboxesDialog>(loop, one));
    ought(says(one, "No mailboxes yet"));

    ought(pressed(one, U'n'));
    ought(showing<twa::ui::MailboxDialog>(loop, one));
    ought(says(one, "New mailbox"));

    talcite::ui::Field* far = field(*one.modals()->current());

    ought(far != nullptr);

    if (far == nullptr) return;

    same(far->text(), talcite::fs::to_string(office.there));

    far->text(talcite::fs::to_string(office.here / "w-srodku"));
    picked(one, "OK");

    ought(dynamic_cast<twa::ui::MailboxDialog*>(one.modals()->current()) != nullptr);
    ought(says(one, "cannot lie one inside the other"));
    ought(mailboxes(office.settings).empty());

    far->text("tam-wzglednie");
    picked(one, "OK");

    ought(says(one, "full path"));

    far->text(talcite::fs::to_string(office.there));
    picked(one, "OK");

    ought(showing<twa::ui::SyncDialog>(loop, one));

    const std::vector<Mailbox> made = mailboxes(office.settings);

    same(made.size(), std::size_t{1});
    ought(!made.empty() && made.front().here == office.here && made.front().there == office.there &&
          made.front().kind == Kind::sending && made.front().mode == Mode::asking);

    one.modals()->close();
    settled(loop);
}

// An outgoing mailbox into a film library: one sentence instead of the consent window, and consent
// opens the usual drop-in plan window, where an item nobody has said anything about waits unticked
// and comes in as it is only when the decision window says so. The library is not in the settings
// list; the mailbox recognizes it from the disk. After the drop in the ledger knows what went
// through, so the next entry does not ask.
TRIAL("Mailbox on screen: into a library through the drop-in plan") {
    talcite::Loop loop;

    Office office{"twa-poczta-biblioteka"};

    const twa::shelf::Library on{office.there, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film, true};

    twa::shelf::founded(on, twa::codecs::json()).get();

    put(office.here, "Heat (1995).mkv", "wideo");

    (void)office.opened(Kind::sending, Mode::asking);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(showing<talcite::ui::Message>(loop, one));
    ought(says(one, "Items waiting: 1 — for the library"));
    ought(button(*one.modals()->current(), "Drop in…") != nullptr);

    ought(pressed(one, U'd'));
    ought(showing<twa::ui::ReviewDialog>(loop, one));
    ought(says(one, "Heat (1995).mkv"));
    ought(says(one, "Drop in 0 · 1 waiting >"));

    // Enter, then Bring it in as it is: the film comes in under its own name, unapproved.
    ought(pressed(one, talcite::ui::Code::enter));
    ought(says(one, "Bring it in as it is"));
    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(showing<twa::ui::ReviewDialog>(loop, one));
    ought(awaited(loop, [&one] { return says(one, "Drop in 1 >") && says(one, "lands as it is"); }));

    // The plan window itself tells the result once the work is done.
    ought(pressed(one, U'd'));
    ought(awaited(loop, [&one] { return says(one, "Dropped in 1 of 1 item."); }));
    same(inside(office.there / "Heat (1995).mkv"), std::string{"wideo"});

    one.modals()->close();

    ought(awaited(loop, [&office] {
        std::error_code why;

        return stdfs::is_directory(office.settings.where().parent_path() / "mailboxes", why) &&
               !stdfs::is_empty(office.settings.where().parent_path() / "mailboxes", why);
    }));
    ought(awaited(loop, [&one] { return one.left()->waiting() == 0; }));

    one.visit(one.left(), office.root);
    ought(turned(loop, *one.left(), office.root));
    one.visit(one.left(), office.here);
    ought(turned(loop, *one.left(), office.here));
    settled(loop);
    ought(one.modals()->current() == nullptr);
    same(one.left()->waiting(), std::size_t{0});
}

// One window at a time: the second mailbox waits in the queue until the first is done. A panel
// refresh in the second meanwhile does not weaken its entry: after "Not now" in the first, the second
// asks.
TRIAL("Mailbox on screen: a queue of one window at a time, a refresh does not weaken an entry") {
    talcite::Loop loop;

    Office office{"twa-poczta-kolejka"};

    const stdfs::path second = office.root / "drugie-tu";
    const stdfs::path far = office.root / "drugie-tam";

    put(office.here, "pierwszy.mkv");
    put(second, "drugi.mkv");

    std::error_code why;

    stdfs::create_directories(far, why);

    Mailbox first = fresh(office.here, office.there, Kind::sending);
    Mailbox other = fresh(second, far, Kind::sending);

    set_mailboxes(office.settings, {first, other});

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(showing<twa::ui::SyncDialog>(loop, one));

    one.visit(one.right(), second);

    ought(turned(loop, *one.right(), second));
    settled(loop, 40);

    const auto* shown = dynamic_cast<twa::ui::SyncDialog*>(one.modals()->current());

    ought(shown != nullptr && shown->survey().box.name == first.name);

    one.revisit(second);
    settled(loop, 40);

    ought(pressed(one, U'n'));
    ought(awaited(loop, [&one, &other] {
        const auto* now = dynamic_cast<twa::ui::SyncDialog*>(one.modals()->current());

        return now != nullptr && now->survey().box.name == other.name;
    }));

    one.modals()->close();
    settled(loop);
}

// A panel refresh (here after a file added by another program) only counts: the title says how many
// wait, and no window shows.
TRIAL("Mailbox on screen: a refresh only counts") {
    talcite::Loop loop;

    Office office{"twa-poczta-odswiezenie"};

    put(office.here, "stary.mkv");
    put(office.there, "stary.mkv");

    const Mailbox box = office.opened(Kind::sending, Mode::asking);
    const Post post{office.settings.where().parent_path() / "mailboxes", {}, twa::codecs::json()};
    const Survey first = surveyed(post, box).get();

    kept(post, box, advanced(first, {}, first.here, first.there)).get();

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(turned(loop, *one.left(), office.here));
    settled(loop, 40);
    ought(one.modals()->current() == nullptr);
    same(one.left()->waiting(), std::size_t{0});

    put(office.here, "nowy.mkv");

    one.revisit(office.here);

    ought(awaited(loop, [&one] { return one.left()->waiting() == 1; }));
    settled(loop, 40);
    ought(one.modals()->current() == nullptr);
}

// The mode "by itself" with "Sync now": forcing always shows the window, also with what the mode
// would move by itself, since the user asked to consent, not for background work.
TRIAL("Mailbox on screen: Sync now in the by itself mode shows the window") {
    talcite::Loop loop;

    Office office{"twa-poczta-sama-teraz"};

    put(office.here, "pierwszy.mkv", "jeden");

    (void)office.opened(Kind::sending, Mode::own);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(awaited(loop, [&office] { return there(office.there / "pierwszy.mkv"); }));
    ought(awaited(loop, [&one] { return one.left()->waiting() == 0; }));
    settled(loop, 40);

    put(office.here, "drugi.mkv", "dwa");

    (void)one.render({{0, 0}, {120, 34}});
    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'C'));
    ought(pressed(one, U'M'));
    ought(showing<twa::ui::MailboxesDialog>(loop, one));
    ought(pressed(one, U's'));
    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(says(one, "[x] drugi.mkv"));
    ought(!there(office.there / "drugi.mkv"));

    one.modals()->close();
    settled(loop);
}

// An incoming mailbox into a library: the library lies at the here end, and the items come from the
// other; approved with Space, the film goes to its place from the layout.
TRIAL("Mailbox on screen: an incoming one into a library at the here end") {
    talcite::Loop loop;

    Office office{"twa-poczta-biblioteka-tu"};

    const twa::shelf::Library on{office.here, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film, true};

    twa::shelf::founded(on, twa::codecs::json()).get();

    put(office.there, "Heat (1995).mkv", "wideo");

    (void)office.opened(Kind::receiving, Mode::asking);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.there);

    ought(showing<talcite::ui::Message>(loop, one));
    ought(says(one, "Items waiting: 1 — for the library"));

    ought(pressed(one, U'd'));
    ought(showing<twa::ui::ReviewDialog>(loop, one));
    ought(pressed(one, U' '));
    ought(awaited(loop, [&one] { return says(one, "Drop in 1 >") && !says(one, "computing"); }));
    ought(pressed(one, U'd'));
    ought(awaited(loop, [&one] { return says(one, "Dropped in 1 of 1 item."); }));
    same(inside(office.here / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});

    one.modals()->close();
    settled(loop);
}

// A drop-in plan into another library, even with files from the mailbox (here a plain F5 after the
// mailbox window was abandoned), is no answer to the mailbox: its library still waits.
TRIAL("Mailbox on screen: a drop in into another library does not settle the mailbox") {
    talcite::Loop loop;

    Office office{"twa-poczta-inna-biblioteka"};

    const stdfs::path elsewhere = office.root / "inna";

    for (const stdfs::path& root : {office.there, elsewhere})
        twa::shelf::founded(twa::shelf::Library{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film, true},
                            twa::codecs::json())
            .get();

    put(office.here, "Heat (1995).mkv", "wideo");

    (void)office.opened(Kind::sending, Mode::asking);

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(showing<talcite::ui::Message>(loop, one));
    ought(pressed(one, U'd'));
    ought(showing<twa::ui::ReviewDialog>(loop, one));
    ought(pressed(one, talcite::ui::Code::escape));
    ought(awaited(loop, [&one] { return one.modals()->current() == nullptr; }));

    one.visit(one.right(), elsewhere);

    ought(awaited(loop, [&one, &elsewhere] { return one.right()->where() == elsewhere; }));
    settled(loop, 40);

    (void)one.render({{0, 0}, {120, 34}});

    ought(pressed(one, talcite::ui::Code::down));
    ought(pressed(one, talcite::ui::Code::f5));
    ought(pressed(one, talcite::ui::Code::enter));
    ought(showing<twa::ui::ReviewDialog>(loop, one));
    ought(pressed(one, U' '));
    ought(awaited(loop, [&one] { return says(one, "Drop in 1 >") && !says(one, "computing"); }));
    ought(pressed(one, U'd'));
    ought(awaited(loop, [&one] { return says(one, "Dropped in 1 of 1 item."); }));
    same(inside(elsewhere / "Heat (1995)" / "Heat (1995).mkv"), std::string{"wideo"});

    one.modals()->close();

    one.revisit(office.here);
    settled(loop, 60);

    same(one.left()->waiting(), std::size_t{1});
}

// Closing a mailbox from its window: the record leaves the settings, the ledger leaves the disk, the
// panel title clears, and the files stay as they were.
TRIAL("Mailbox on screen: closing a mailbox") {
    talcite::Loop loop;

    Office office{"twa-poczta-zamkniecie"};

    put(office.here, "film.mkv", "wideo");

    const Mailbox box = office.opened(Kind::sending, Mode::manual);
    const Post post{office.settings.where().parent_path() / "mailboxes", {}, twa::codecs::json()};

    kept(post, box, Ledger{box.here, box.there, {}}).get();

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(awaited(loop, [&one] { return one.left()->waiting() == 1; }));

    (void)one.render({{0, 0}, {120, 34}});
    ought(pressed(one, talcite::ui::Code::f9));
    ought(pressed(one, U'C'));
    ought(pressed(one, U'M'));
    ought(showing<twa::ui::MailboxesDialog>(loop, one));
    ought(pressed(one, U'c'));
    ought(showing<twa::ui::MailboxDialog>(loop, one));
    ought(says(one, "Close mailbox"));

    picked(one, "Close mailbox");

    ought(awaited(loop, [&office] { return mailboxes(office.settings).empty(); }));
    ought(awaited(loop, [&post, &box] { return !there(post.folder / (box.name + ".json")); }));
    ought(awaited(loop, [&one] { return one.left()->waiting() == 0; }));
    same(inside(office.here / "film.mkv"), std::string{"wideo"});
}

// A conflict in an outgoing mailbox: one item, here wins; an outgoing mailbox does not overwrite
// itself with the version from the other end.
TRIAL("Mailbox on screen: a conflict in an outgoing one has one side") {
    talcite::Loop loop;

    Office office{"twa-poczta-konflikt-nadawcza"};

    put(office.here, "spor.txt", "pierwsza");
    put(office.there, "spor.txt", "pierwsza");

    const Mailbox box = office.opened(Kind::sending, Mode::asking);
    const Post post{office.settings.where().parent_path() / "mailboxes", {}, twa::codecs::json()};
    const Survey first = surveyed(post, box).get();

    kept(post, box, advanced(first, {}, first.here, first.there)).get();

    put(office.here, "spor.txt", "tu dłużej");
    put(office.there, "spor.txt", "tam");

    twa::ui::Panels one{office.settings, coded()};

    one.visit(one.left(), office.here);

    ought(showing<twa::ui::SyncDialog>(loop, one));
    ought(says(one, "Conflicts (1)"));

    const std::string seen = screen(one);
    std::size_t rows = 0;

    for (std::size_t at = seen.find("[ ] "); at != std::string::npos; at = seen.find("[ ] ", at + 1)) ++rows;

    same(rows, std::size_t{1});

    ought(pressed(one, U' '));
    ought(pressed(one, U's'));
    ought(showing<talcite::ui::Message>(loop, one));
    same(inside(office.there / "spor.txt"), std::string{"tu dłużej"});

    one.modals()->close();
    settled(loop);
}
