#include <chrono>
#include <cstdio>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "history.hpp"
#include "item.hpp"
#include "moments.hpp"
#include "historycard.hpp"
#include "journal.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "said.hpp"
#include "screen.hpp"

// The history of a library, kept in it for every twa that opens it: an entry a file, numbered
// without clashes by twa writing at once, its places relative to the library; what the journal
// notes in a library written there, its undo and redo as entries that revert; the card of the
// history, an entry taken back, the state of an entry returned to, a taking back refused where a
// file changed.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::HistoryEntry;
using twa::Journal;
using twa::Operation;
using twa::trial::Desk;

// The text of the file `where` on the disk of `desk`.
std::string text_at(Desk& desk, const std::string& where) { return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{where})).value()); }

// Whether `where` is on the disk of `desk`.
bool on_disk(Desk& desk, const std::string& where) {
    return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value();
}

// A move of `from` to `to`, as the journal traces it.
Operation::Trace moved(const std::string& from, const std::string& to) { return Operation::Trace{Operation::Deed::moved, Path{from}, Path{to}, {}, {}, {}}; }

// The library of films /Filmy on the disk of `desk`, a folder outside it.
void shelve(Desk& desk) {
    desk.make_folder("/Filmy/Heat (1995)");
    desk.write_file("/Filmy/Heat (1995)/Heat (1995).mkv", "h");
    desk.make_folder("/Inne");
    desk.write_file("/Inne/x.txt", "x");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
}

// Writes `entry` into the history of /Filmy, as a twa elsewhere would.
std::uint64_t written(Desk& desk, HistoryEntry entry) { return tal::wait(desk.loop, twa::chronicled(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, std::move(entry))); }

// A screen over the disk of `desk`, home at /Filmy, in two columns, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/Filmy"}, std::nullopt, twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        settle();
        screen->workspace().lay("cols2");
        settle();
    }

    // Settles the loop of the desk and then the scene, twice.
    void settle() const {
        QUIETED(desk_.loop);
        scene_.wait(0ms);
        QUIETED(desk_.loop);
        scene_.wait(0ms);
    }

    // Opens the history of the library of the folder card of the first pane with Alt+L; it becomes
    // active.
    [[nodiscard]] twa::HistoryCard* open_history() const {
        screen->workspace().activate(*screen->workspace().panes()[0]);
        settle();
        scene_.press(Key{U'l', Mods{.alt = true}});
        settle();

        twa::Card* active = screen->workspace().active()->card();

        SAME(active != nullptr ? active->kind() : std::string{"none"}, std::string{"history"});

        return dynamic_cast<twa::HistoryCard*>(active);
    }

    // The view of the active card, a history.
    [[nodiscard]] twa::HistoryView& view() const { return dynamic_cast<twa::HistoryView&>(*screen->workspace().active()->view()); }

    // Puts the cursor of the history on the line of the entry `number`.
    void point_at(std::uint64_t number) const {
        const std::vector<std::optional<std::uint64_t>>& numbers = view().numbers();

        for (std::size_t at = 0; at < numbers.size(); ++at)
            if (numbers[at] == number) {
                view().table().current = at;

                return;
            }

        OUGHT(false);
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;

private:
    Desk& desk_;
    Scene& scene_;
};

}

// An entry as its file keeps it: its places under the library relative to it, others whole, and
// back again; two twa writing at once take two numbers, as does one that could not list the
// history (finding the numbers taken, it takes the next free); a file cut short or of
// another name is passed; an entry reverted is undone, and done again when its revert is reverted.
TRIAL("History: entries kept a file each, numbered without clashes") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    shelve(desk);

    const HistoryEntry one{0, std::chrono::system_clock::time_point{std::chrono::milliseconds{1000}}, Journal::Act::move, {moved("/Inne/x.txt", "/Filmy/x.txt")}, std::nullopt};
    const tal::json::Value saved = twa::entry_saved(one, Path{"/Filmy"});

    SAME(saved.find("steps")->at(0).find("to")->string(), std::string{"x.txt"});
    SAME(saved.find("steps")->at(0).find("from")->string(), std::string{"/Inne/x.txt"});
    SAME(twa::entry_read(saved, Path{"/Filmy"}), std::optional<HistoryEntry>{one});
    SAME(twa::entry_read(saved, Path{"/Dysk/Filmy"})->steps.front().to.text(), Path{"/Dysk/Filmy/x.txt"}.text());
    SAME(twa::entry_name(42), std::string{"00000042.json"});

    tal::Scope both;
    std::vector<std::uint64_t> numbers;

    desk.slow->hold();

    for (int twa = 0; twa < 2; ++twa)
        both.run([](tal::Port<tal::fs::Files> through, HistoryEntry entry, std::vector<std::uint64_t>& into) -> tal::Task<void> {
            into.push_back(co_await twa::chronicled(through, Path{"/Filmy"}, std::move(entry)));
        }(tal::Port<tal::fs::Files>{desk.slow}, one, numbers));

    UNTIL(desk.loop, desk.slow->waiting() == 2);
    desk.slow->release();
    QUIETED(desk.loop);

    SAME(std::set<std::uint64_t>(numbers.begin(), numbers.end()), (std::set<std::uint64_t>{1, 2}));

    desk.slow->offline = {"/Filmy/.twa/history"};

    SAME(tal::wait(desk.loop, twa::chronicled(tal::Port<tal::fs::Files>{desk.slow}, Path{"/Filmy"}, one)), std::uint64_t{3});

    desk.slow->offline.clear();
    desk.remove("/Filmy/.twa/history/00000003.json");

    desk.write_file("/Filmy/.twa/history/00000003.json", "{\"number\": 3, \"wh");
    desk.write_file("/Filmy/.twa/history/notes.txt", "n");

    HistoryEntry back = one;

    back.reverts = 2;

    SAME(written(desk, back), std::uint64_t{4});

    const std::vector<HistoryEntry> all = tal::wait(desk.loop, twa::chronicle_of(files, Path{"/Filmy"}));

    SAME(all.size(), std::size_t{3});
    SAME(all.back().reverts, std::optional<std::uint64_t>{2});
    SAME(twa::undone_in(all), (std::set<std::uint64_t>{2}));

    back.reverts = 4;

    (void)written(desk, back);

    SAME(twa::undone_in(tal::wait(desk.loop, twa::chronicle_of(files, Path{"/Filmy"}))), (std::set<std::uint64_t>{4}));
}

// What the journal notes goes into the history of the library its steps lie in, and only there; its
// undo is an entry that reverts it, its redo one that reverts the undo.
TRIAL("History: the journal written into the library, undo and redo as reverts") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    shelve(desk);

    const auto queue = std::make_shared<twa::Operations>();
    const auto journal = std::make_shared<Journal>();
    twa::Chronicle chronicle{files};

    journal->follow(queue);
    chronicle.follow(journal);
    journal->note(Journal::Act::rename, {moved("/Inne/x.txt", "/Inne/y.txt")});
    tal::wait(desk.loop, desk.memory->move(Path{"/Filmy/Heat (1995)/Heat (1995).mkv"}, Path{"/Filmy/Heat (1995)/Gorączka.mkv"}));
    journal->note(Journal::Act::rename, {moved("/Filmy/Heat (1995)/Heat (1995).mkv", "/Filmy/Heat (1995)/Gorączka.mkv")});
    QUIETED(desk.loop);

    std::vector<HistoryEntry> all = tal::wait(desk.loop, twa::chronicle_of(files, Path{"/Filmy"}));

    SAME(all.size(), std::size_t{1});
    OUGHT(all.front().act == Journal::Act::rename);
    OUGHT(text_at(desk, "/Filmy/.twa/history/00000001.json").find("\"Heat (1995)/Gorączka.mkv\"") != std::string::npos);

    (void)journal->undo(files);
    QUIETED(desk.loop);

    OUGHT(on_disk(desk, "/Filmy/Heat (1995)/Heat (1995).mkv"));

    all = tal::wait(desk.loop, twa::chronicle_of(files, Path{"/Filmy"}));

    SAME(all.size(), std::size_t{2});
    SAME(all.back().reverts, std::optional<std::uint64_t>{1});
    SAME(twa::undone_in(all), (std::set<std::uint64_t>{1}));

    (void)journal->redo(files);
    QUIETED(desk.loop);

    all = tal::wait(desk.loop, twa::chronicle_of(files, Path{"/Filmy"}));

    SAME(all.size(), std::size_t{3});
    SAME(all.back().reverts, std::optional<std::uint64_t>{2});
    SAME(twa::undone_in(all), (std::set<std::uint64_t>{2}));
}

// The card of the history: the entries from the newest, one written elsewhere among them; Enter
// opens the steps; Ctrl+Z takes an entry back and notes it as reverted; "Return to this state"
// takes back the newer ones from the last, and stops where a file is no longer where its entry
// left it, saying which.
TRIAL("History: the card, an entry taken back, a state returned to") {
    Desk desk;
    Scene scene{{.screen = {140, 40}}};

    shelve(desk);
    desk.write_file("/Filmy/b.mkv", "b");
    desk.write_file("/Filmy/d.mkv", "d");
    desk.write_file("/Filmy/f.mkv", "f");
    (void)written(desk, HistoryEntry{0, std::chrono::system_clock::now(), Journal::Act::rename, {moved("/Filmy/a.mkv", "/Filmy/b.mkv")}, std::nullopt});
    (void)written(desk, HistoryEntry{0, std::chrono::system_clock::now(), Journal::Act::rename, {moved("/Filmy/c.mkv", "/Filmy/d.mkv")}, std::nullopt});
    (void)written(desk, HistoryEntry{0, std::chrono::system_clock::now(), Journal::Act::rename, {moved("/Filmy/e.mkv", "/Filmy/f.mkv")}, std::nullopt});

    Shown shown{desk, scene};
    twa::HistoryCard* card = shown.open_history();

    OUGHT(card != nullptr);

    if (card == nullptr) return;

    SAME(card->entries().size(), std::size_t{3});
    OUGHT(shown.view().lines().front().find("#3 ") == 0);

    shown.point_at(3);
    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(card->open().contains(3));
    SAME(shown.view().lines().size(), std::size_t{4});

    shown.point_at(3);
    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    OUGHT(on_disk(desk, "/Filmy/e.mkv"));
    OUGHT(!on_disk(desk, "/Filmy/f.mkv"));
    SAME(card->entries().size(), std::size_t{4});
    SAME(card->undone(), (std::set<std::uint64_t>{3}));
    OUGHT(card->note().empty());

    desk.write_file("/Filmy/c.mkv", "taken");
    shown.point_at(1);
    OUGHT(scene.where(" " + twa::said::chronicle::return_to() + " ").has_value());
    scene.click(*scene.where(" " + twa::said::chronicle::return_to() + " "));
    shown.settle();

    SAME(card->note(), twa::said::chronicle::refused(twa::said::chronicle::taken(Path{"/Filmy/c.mkv"}.text())));
    OUGHT(on_disk(desk, "/Filmy/d.mkv"));
    SAME(card->undone(), (std::set<std::uint64_t>{3}));

    desk.remove("/Filmy/c.mkv");

    OUGHT(!on_disk(desk, "/Filmy/c.mkv"));

    scene.wait(1s);
    shown.point_at(1);
    scene.click(*scene.where(" " + twa::said::chronicle::return_to() + " "));
    shown.settle();

    SAME(card->note(), std::string{});
    OUGHT(on_disk(desk, "/Filmy/c.mkv"));
    OUGHT(on_disk(desk, "/Filmy/b.mkv"));
    SAME(card->undone(), (std::set<std::uint64_t>{2, 3}));
}

// What lies in the library's trash longer than its days (a day of it put there just as many days
// ago not yet): said over the folder card with how many,
// how long and how large; "Later" spares it while this twa runs (another folder card does not ask),
// a twa started anew asks again, "Erase for good" erases what is old and leaves what is new. A
// library that never asks says nothing.
TRIAL("History: the library's trash past its days, erased only with consent") {
    Desk desk;
    Scene scene{{.screen = {140, 40}}};

    shelve(desk);
    desk.make_folder("/Filmy/.twa/trash/20200102-120000-000-was-Stary");
    desk.write_file("/Filmy/.twa/trash/20200102-120000-000-was-Stary/a.mkv", "aaaa");
    desk.write_file("/Filmy/.twa/trash/20200101-120000-000-was-old.mkv", "old!!");
    desk.write_file(twa::put_aside(Path{"/Filmy"}, "new.mkv").text(), "new");

    SAME(twa::stamped_day("20200101-120000-000-was-old.mkv"), std::optional<std::chrono::sys_days>{std::chrono::sys_days{std::chrono::year{2020} / 1 / 1}});
    SAME(twa::stamped_day("old.mkv"), std::optional<std::chrono::sys_days>{});
    SAME(twa::stamped_day("20201399-120000-000-was-old.mkv"), std::optional<std::chrono::sys_days>{});

    const auto stamp = [](int ago) {
        const std::chrono::year_month_day day{std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now()) - std::chrono::days{ago}};
        char made[16];

        (void)std::snprintf(made, sizeof made, "%04d%02u%02u", static_cast<int>(day.year()), static_cast<unsigned>(day.month()), static_cast<unsigned>(day.day()));

        return std::string{made} + "-120000-000-was-";
    };

    desk.make_folder("/Inny/.twa/trash");
    desk.write_file("/Inny/.twa/trash/" + stamp(30) + "a.mkv", "a");
    desk.write_file("/Inny/.twa/trash/" + stamp(31) + "b.mkv", "b");

    const twa::Aged edge = tal::wait(desk.loop, twa::aged_in_trash(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Inny"}, 30, {}));

    SAME(edge.entries.size(), std::size_t{1});

    const std::string said = twa::said::aged::said(twa::said::aged::count(2, "2"), "30", tal::text::size(9));

    {
        Shown shown{desk, scene};
        auto& folder = dynamic_cast<twa::FolderCard&>(*shown.screen->workspace().panes()[0]->card());

        OUGHT(folder.aged().has_value());
        SAME(folder.aged()->entries.size(), std::size_t{2});
        SAME(folder.aged()->bytes, std::uint64_t{9});
        OUGHT(scene.where(said.substr(0, 24)).has_value());

        scene.click(*scene.where(twa::said::aged::later()));
        shown.settle();

        OUGHT(!folder.aged().has_value());
        OUGHT(!scene.where(twa::said::aged::erase()).has_value());

        folder.go(Path{"/Filmy/Heat (1995)"});
        shown.settle();

        OUGHT(!folder.aged().has_value());
    }

    Shown again{desk, scene};
    auto& folder = dynamic_cast<twa::FolderCard&>(*again.screen->workspace().panes()[0]->card());

    OUGHT(folder.aged().has_value());

    scene.wait(1s);
    scene.click(*scene.where(twa::said::aged::erase()));
    again.settle();

    OUGHT(!on_disk(desk, "/Filmy/.twa/trash/20200101-120000-000-was-old.mkv"));
    OUGHT(!on_disk(desk, "/Filmy/.twa/trash/20200102-120000-000-was-Stary"));
    SAME(tal::wait(desk.loop, desk.memory->list(Path{"/Filmy/.twa/trash"})).size(), std::size_t{1});
    OUGHT(!folder.aged().has_value());

    twa::Library never;

    never.trash_days = 0;
    tal::wait(desk.loop, twa::rewrite_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, never));
    desk.write_file("/Filmy/.twa/trash/20200101-120000-000-was-old.mkv", "old!!");
    folder.refresh();
    again.settle();

    OUGHT(!folder.aged().has_value());
}

// The moments of twa's files: one from the epoch to the year 9999 read as it is; one before the
// epoch, or past that year, whose count would leave the bounds of the clock, is none.
TRIAL("History: moments read from files within the bounds of the clock") {
    using namespace std::chrono;

    SAME(twa::moment_of(milliseconds{0}), std::optional<system_clock::time_point>{system_clock::time_point{}});
    SAME(twa::moment_of(milliseconds{1764972000123}), std::optional<system_clock::time_point>{system_clock::time_point{milliseconds{1764972000123}}});
    SAME(twa::moment_of(seconds{1764972000}), std::optional<system_clock::time_point>{system_clock::time_point{seconds{1764972000}}});
    SAME(twa::moment_of(milliseconds{-1}), std::optional<system_clock::time_point>{});
    SAME(twa::moment_of(milliseconds{9000000000000000000}), std::optional<system_clock::time_point>{});
    SAME(twa::moment_of(seconds{253402300800}), std::optional<system_clock::time_point>{});
}
