#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/clock.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/executor.hpp"
#include "tal/fs.hpp"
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
#include "recall.hpp"
#include "said.hpp"
#include "screen.hpp"

// The memory of the lists of folders on the network (`ListingRecall`): written and read back, the
// files it keeps limited; a folder card on a share that answers late shows what the memory keeps,
// faint, with nothing to act on, till the share answers, and keeps what it read.

namespace {

using namespace std::chrono_literals;
using tal::Path;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Recalled;
using twa::Screen;
using twa::trial::Desk;

// An entry of `folder` named `name`: a file of `size` bytes, or a folder.
tal::fs::Entry entry_of(const Path& folder, const std::string& name, bool file, std::uint64_t size = 0) {
    tal::fs::Entry made;

    made.where = folder / name;
    made.type = file ? tal::fs::Type::file : tal::fs::Type::folder;
    made.size = size;
    made.modified = std::chrono::system_clock::time_point{std::chrono::seconds{1'700'000'000}};

    return made;
}

// The names of the rows of `card`, the way up aside.
std::vector<std::string> names_of(const FolderCard& card) {
    std::vector<std::string> made;
    const std::shared_ptr<tal::Model> rows = card.rows();

    for (std::size_t row = 0; row < rows->rows(); ++row)
        if (const std::string name = rows->entry(row, 0).text; name != "..") made.push_back(name);

    return made;
}

// A screen over the slow disk of `desk`, home at /home, the memory of lists kept in /cfg/listings
// of the disk in memory, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.slow}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        screen->workspace().recall_in(tal::Port<tal::fs::Files>{desk.memory}, Path{"/cfg/listings"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card of the active pane.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().active()->card()); }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;
};

// What the memory of `desk` keeps of `folder`.
std::optional<Recalled> kept_of(Desk& desk, const Path& folder) {
    twa::ListingRecall recall;

    recall.keep_in(tal::Port<tal::fs::Files>{desk.memory}, Path{"/cfg/listings"});

    return tal::wait(desk.loop, recall.recalled(folder));
}

// Keeps `names` (files of one byte, "Sub" a folder) as what `folder` held, the cursor on `cursor`.
void remember(Desk& desk, const Path& folder, const std::vector<std::string>& names, std::optional<std::string> cursor) {
    twa::ListingRecall recall;
    Recalled made;

    recall.keep_in(tal::Port<tal::fs::Files>{desk.memory}, Path{"/cfg/listings"});

    for (const std::string& one : names) made.entries.push_back(entry_of(folder, one, one != "Sub", 1));

    made.taken = std::chrono::system_clock::time_point{std::chrono::seconds{1'765'000'000}};
    made.cursor = std::move(cursor);
    tal::wait(desk.loop, recall.remember(folder, std::move(made)));
}

}

// What a folder held, written and read back as it was: the kinds, a link and where it leads, the
// size, the times, the attributes, the rights, the cursor and when it was read; text of another
// version, of another folder or broken is none; past 5000 entries none are written; the name of
// the file is the SHA-256 of the path with ".json".
TRIAL("Recall: what a folder held written and read back, other versions and folders none") {
    const Path folder{"/teka/Filmy"};
    Recalled made;

    made.entries.push_back(entry_of(folder, "Heat (1995)", false));

    tal::fs::Entry file = entry_of(folder, "a.mkv", true, 1234);

    file.created = std::chrono::system_clock::time_point{std::chrono::milliseconds{1'600'000'000'123}};
    file.attributes.hidden = true;
    file.attributes.readonly = true;
    file.rights = 0644;
    made.entries.push_back(file);

    tal::fs::Entry link = entry_of(folder, "skrót", false);

    link.type = tal::fs::Type::link;
    link.reach = tal::fs::Type::folder;
    link.target = Path{"/teka/Inne"};
    made.entries.push_back(link);
    made.taken = std::chrono::system_clock::time_point{std::chrono::milliseconds{1'765'000'000'500}};
    made.cursor = "a.mkv";

    const std::string text = twa::recalled_written(folder, made);
    const std::optional<Recalled> read = twa::recalled_read(text, folder);

    OUGHT(read.has_value());

    if (!read) return;

    SAME(read->entries.size(), std::size_t{3});

    for (std::size_t at = 0; at < read->entries.size() && at < made.entries.size(); ++at) {
        const tal::fs::Entry& one = read->entries[at];
        const tal::fs::Entry& was = made.entries[at];

        OUGHT(one.where == was.where && one.type == was.type && one.reach == was.reach && one.target == was.target && one.size == was.size);
        OUGHT(one.modified == was.modified && one.created == was.created && one.attributes == was.attributes && one.rights == was.rights);
    }

    OUGHT(read->taken == made.taken);
    SAME(read->cursor, std::optional<std::string>{"a.mkv"});
    OUGHT(!twa::recalled_read(text, Path{"/teka/Inne"}).has_value());
    OUGHT(!twa::recalled_read("{\"version\": 2, \"folder\": \"/teka/Filmy\", \"taken\": 1, \"entries\": []}", folder).has_value());
    OUGHT(!twa::recalled_read("{\"version\": 1, \"folder\"", folder).has_value());

    Recalled many;

    for (std::size_t at = 0; at < twa::recalled_entries_most + 10; ++at) many.entries.push_back(entry_of(folder, "f" + std::to_string(at), true));

    SAME(twa::recalled_read(twa::recalled_written(folder, many), folder)->entries.size(), twa::recalled_entries_most);

    const std::string name = twa::recalled_name(folder);

    SAME(name.size(), std::size_t{64 + 5});
    OUGHT(name.ends_with(".json") && name == twa::recalled_name(Path{"/teka/Filmy"}) && name != twa::recalled_name(folder / "x"));
}

// The memory keeps at most 200 folders: one more written, the one written longest ago goes; one
// it does not keep is none; without a place it keeps and reads nothing.
TRIAL("Recall: at most 200 folders kept, the oldest going") {
    tal::Loop loop;
    const auto clock = std::make_shared<tal::ManualClock>();
    const tal::Port<tal::fs::Files> memory{std::make_shared<tal::fs::Memory>(tal::Port<tal::Clock>{clock})};
    twa::ListingRecall recall;

    recall.keep_in(memory, Path{"/cfg/listings"});

    for (std::size_t at = 0; at <= twa::recalled_folders_most; ++at) {
        const Path folder{"/f" + std::to_string(at)};

        tal::wait(loop, recall.remember(folder, Recalled{{entry_of(folder, "a", true)}, {}, std::nullopt}));
        clock->advance(1s);
    }

    SAME(tal::wait(loop, memory->list(Path{"/cfg/listings"})).size(), twa::recalled_folders_most);
    OUGHT(!tal::wait(loop, recall.recalled(Path{"/f0"})).has_value());
    OUGHT(tal::wait(loop, recall.recalled(Path{"/f1"})).has_value());
    OUGHT(tal::wait(loop, recall.recalled(Path{"/f200"})).has_value());

    twa::ListingRecall nowhere;

    OUGHT(!nowhere.kept() && !tal::wait(loop, nowhere.recalled(Path{"/f1"})).has_value());
}

// A share that answers late: past 150 ms the card shows what the memory keeps of the folder, the
// rows faint (the part "recalled"), the cursor where it was, the row of state saying since when;
// nothing to mark, carry or act on, the commands on files off. Once the share answers, its list
// takes over, the cursor staying on the name it was moved to, and the memory keeps what was read. A folder read at
// once shows no memory, and a folder of this computer is not kept.
TRIAL("Recall: a late share shows the memory's list, faint and inert, till it answers") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.make_folder("/home/Filmy/Sub");
    desk.write_file("/home/Filmy/a.mkv", "a");
    desk.write_file("/home/Filmy/b.mkv", "b");
    desk.write_file("/home/Filmy/c.mkv", "c");
    desk.make_folder("/home/Inne");
    remember(desk, Path{"/home/Filmy"}, {"Sub", "a.mkv", "b.mkv", "old.mkv"}, std::string{"b.mkv"});
    desk.slow->remote = true;

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    desk.slow->held_folders.insert("/home/Filmy");
    card.go(Path{"/home/Filmy"});
    scene.wait(0ms);

    OUGHT(card.reading() && !card.recalled());

    UNTIL(desk.loop, card.recalled());
    scene.wait(0ms);

    SAME(names_of(card), (std::vector<std::string>{"Sub", "a.mkv", "b.mkv", "old.mkv"}));
    SAME(card.current()->where.name(), std::string_view{"b.mkv"});
    SAME(card.rows()->entry(2, 0).part, std::string{"recalled"});
    OUGHT(card.recalled_taken().has_value());
    OUGHT(card.shown_folder().same(Path{"/home/Filmy"}));

    card.toggle();

    OUGHT(card.marks().empty());

    card.point("a.mkv");

    shown.screen->refresh_commands();

    for (const char* id : {"trash", "copy", "rename", "properties", "select-all", "folder-new"}) OUGHT(!shown.screen->commands().find(id)->enabled());

    scene.wait(1s);

    OUGHT(scene.where(twa::said::folder::recalled(tal::text::date(*card.recalled_taken(), tal::text::Style::stamp), "1")).has_value());

    desk.slow->held_folders.clear();
    desk.slow->release();
    UNTIL(desk.loop, !card.reading());
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(!card.recalled());
    SAME(names_of(card), (std::vector<std::string>{"Sub", "a.mkv", "b.mkv", "c.mkv"}));
    SAME(card.current()->where.name(), std::string_view{"a.mkv"});
    SAME(card.rows()->entry(2, 0).part, std::string{});

    UNTIL(desk.loop, kept_of(desk, Path{"/home/Filmy"}).has_value() && kept_of(desk, Path{"/home/Filmy"})->entries.size() == 4 &&
                         kept_of(desk, Path{"/home/Filmy"})->entries.back().where.name() == "c.mkv");

    card.go(Path{"/home"});
    UNTIL(desk.loop, !card.reading());
    card.go(Path{"/home/Filmy"});
    UNTIL(desk.loop, !card.reading());

    OUGHT(!card.recalled());

    desk.slow->remote = false;
    card.go(Path{"/home/Inne"});
    UNTIL(desk.loop, !card.reading());
    QUIETED(desk.loop);

    OUGHT(!kept_of(desk, Path{"/home/Inne"}).has_value());
}

// A folder shown from the memory that cannot be read (it is gone) gives the memory up: the folder
// shown before comes back, with the cursor where it was and why the read failed.
TRIAL("Recall: a folder from the memory that cannot be read gives the memory up") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.write_file("/home/x.txt", "x");
    remember(desk, Path{"/home/Gone"}, {"a.mkv"}, std::nullopt);
    desk.slow->remote = true;

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    card.point("x.txt");
    desk.slow->held_folders.insert("/home/Gone");
    card.go(Path{"/home/Gone"});
    UNTIL(desk.loop, card.recalled());

    SAME(names_of(card), std::vector<std::string>{"a.mkv"});

    desk.slow->held_folders.clear();
    desk.slow->release();
    UNTIL(desk.loop, !card.reading());
    scene.wait(0ms);

    OUGHT(!card.recalled());
    OUGHT(card.folder().same(Path{"/home"}));
    SAME(card.current()->where.name(), std::string_view{"x.txt"});
    OUGHT(!card.trouble().empty());
}

// At the start a card whose share answers late shows the memory too, though the memory is given
// to the workspace only after the card began its read (as twa does at the start).
TRIAL("Recall: the first read of a card at the start shows the memory") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.write_file("/home/x.txt", "x");
    remember(desk, Path{"/home"}, {"x.txt", "y.txt"}, std::string{"y.txt"});
    desk.slow->held_folders.insert("/home");

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    UNTIL(desk.loop, card.recalled());

    SAME(names_of(card), (std::vector<std::string>{"x.txt", "y.txt"}));

    desk.slow->held_folders.clear();
    desk.slow->release();
    UNTIL(desk.loop, !card.reading());

    OUGHT(!card.recalled());
    SAME(names_of(card), std::vector<std::string>{"x.txt"});
}
