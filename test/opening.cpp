#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/pixels.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "arrangement.hpp"
#include "desk.hpp"
#include "info.hpp"
#include "properties.hpp"
#include "preview.hpp"
#include "said.hpp"
#include "screen.hpp"

// Previews and Info of entries, following a folder card's cursor and coming back with the layout;
// "Open in…" choosing a pane; the menu of the right button; the history of a folder card.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Document;
using tal::Key;
using tal::Mods;
using tal::MouseButton;
using tal::Path;
using tal::Press;
using tal::Spot;
using tal::testing::Scene;
using twa::FolderCard;
using twa::FolderView;
using twa::PropertiesCard;
using twa::PropertiesView;
using twa::Pane;
using twa::PreviewCard;
using twa::PreviewView;
using twa::Screen;
using twa::Showing;
using twa::trial::Desk;

// A desk with a home of a folder, a text, an empty file, a file of other bytes and a PNG image.
void furnished(Desk& desk) {
    desk.folder("/home/A");
    desk.folder("/home/A/inner");
    desk.file("/home/b.txt", "first line\nsecond line\n");
    desk.file("/home/c.empty", "");
    desk.file("/home/d.bin", std::string{"\x01\x00\x02", 3});

    const tal::media::Pixels dot{tal::media::Size{2, 2}, {tal::media::Still{tal::Bytes(16, std::byte{0x80}), {}}}};

    tal::wait(desk.loop, desk.memory->write(Path{"/home/e.png"}, tal::media::encoded(dot)));
}

// The entry at `where` on the disk of `desk`.
tal::fs::Entry entry_of(Desk& desk, const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})); }

// A screen over the disk of `desk`, home at /home, shown on `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::optional<std::string> layout = std::nullopt) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes}, tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::move(layout));
        (void)layers->open(screen);
        scene.show(document);
        screen->begun();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card shown in the pane numbered `number`.
    [[nodiscard]] FolderCard& folder(std::size_t number) const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[number - 1]->card()); }

    // The titles of the cards the panes show, in order.
    [[nodiscard]] std::vector<std::string> titles() const {
        std::vector<std::string> made;

        for (const Pane* one : screen->workspace().panes()) made.push_back(one->card()->title());

        return made;
    }

    // The titles of the cards of the pane numbered `number` (from 1), in order.
    [[nodiscard]] std::vector<std::string> pile(std::size_t number) const {
        std::vector<std::string> made;

        for (const std::shared_ptr<twa::Card>& one : screen->workspace().panes()[number - 1]->cards()) made.push_back(one->title());

        return made;
    }

    Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;
};

// The row of `scene` (of `high` rows) holding `text` first, or -1.
int row_of(Scene& scene, const std::string& text, int high) {
    for (int y = 0; y < high; ++y)
        if (scene.row(y).find(text) != std::string::npos) return y;

    return -1;
}

// The column of the first `text` in the row `y` of `scene`; every character of the row takes a
// cell. -1 when the row has no `text`.
int column_of(Scene& scene, int y, std::string_view text) {
    const std::string row = scene.row(y);
    const std::size_t at = row.find(text);

    if (at == std::string::npos) return -1;

    int column = 0;

    for (std::size_t one = 0; one < at; ++one)
        if ((static_cast<unsigned char>(row[one]) & 0xC0) != 0x80) ++column;

    return column;
}

}

// A preview shows a text through a pager, an image, and for the rest says why there is nothing: no
// entry, a folder, an empty file, other bytes than text, an image too large, a file that cannot be
// read. Its title is the file's name while it follows nothing; then it is a card of a file, not of
// the program.
TRIAL("Preview: a text, an image, and notes for the rest") {
    Desk desk;
    Scene scene{{.screen = {60, 10}}};
    Document document{scene.time()};

    furnished(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    const auto card = std::make_shared<PreviewCard>(files, entry_of(desk, "/home/b.txt"));
    PreviewView& text = static_cast<PreviewView&>(document.children().add(card->viewed()));

    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(text.showing() == Showing::text);
    OUGHT(scene.row(0).find("first line") != std::string::npos);
    OUGHT(scene.row(1).find("second line") != std::string::npos);
    SAME(card->title(), std::string{"b.txt"});
    OUGHT(!card->programmed());

    const auto shown = [&](std::optional<tal::fs::Entry> entry) {
        PreviewView& one = static_cast<PreviewView&>(document.children().add(std::make_shared<PreviewCard>(files, std::move(entry))->viewed()));

        QUIETED(desk.loop);

        return one.showing();
    };

    OUGHT(shown(entry_of(desk, "/home/e.png")) == Showing::image);
    OUGHT(shown(std::nullopt) == Showing::nothing);
    OUGHT(shown(entry_of(desk, "/home/A")) == Showing::folder);
    OUGHT(shown(entry_of(desk, "/home/c.empty")) == Showing::empty);
    OUGHT(shown(entry_of(desk, "/home/d.bin")) == Showing::binary);

    tal::fs::Entry huge = entry_of(desk, "/home/e.png");

    huge.size = std::uint64_t{1} << 30;

    OUGHT(shown(huge) == Showing::large);

    tal::fs::Entry gone = entry_of(desk, "/home/b.txt");

    gone.where = Path{"/home/gone.txt"};

    OUGHT(shown(gone) == Showing::trouble);

    gone.where = Path{"/home/gone.png"};

    OUGHT(shown(gone) == Showing::trouble);
}

// The card of properties lists the name, folder, kind, size (not of a folder) and date of an entry
// under the group of the file, and what follows "nothing" when there is none; its view shows the
// same rows. The switch "editable" is off: every row is in sight.
TRIAL("Properties: the properties of an entry") {
    Desk desk;
    Document document;

    furnished(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    const auto file = std::make_shared<PropertiesCard>(files, entry_of(desk, "/home/b.txt"));

    file->sieving(twa::Sieving{});

    QUIETED(desk.loop);

    const std::vector<std::string> lines = file->lines();

    OUGHT(lines.size() >= 5);
    SAME(lines[0], twa::said::sheet::groups::file());
    SAME(lines[1], twa::said::info::names::name() + ": b.txt");
    SAME(lines[2], twa::said::info::names::where() + ": /home");
    SAME(lines[3], twa::said::info::names::kind() + ": " + twa::said::info::file());
    SAME(lines[4], twa::said::info::names::size() + ": " + tal::text::size(23));
    SAME(file->title(), twa::said::sheet::title() + ": b.txt");

    PropertiesView& view = static_cast<PropertiesView&>(document.children().add(file->viewed()));

    SAME(view.lines()[1], twa::said::info::names::name() + " | b.txt ✎");

    const auto folder = std::make_shared<PropertiesCard>(files, entry_of(desk, "/home/A"));

    folder->sieving(twa::Sieving{});
    QUIETED(desk.loop);
    SAME(folder->lines()[3], twa::said::info::names::kind() + ": " + twa::said::info::folder());
    OUGHT(folder->lines()[4].rfind(twa::said::info::names::size() + ": ", 0) != 0);

    SAME(std::make_shared<PropertiesCard>(files)->lines(), std::vector<std::string>{twa::said::preview::nothing()});
}

// Alt+V with one pane lays out two and shows a preview following the active folder card in the
// other (new, so it holds nothing else), the focus staying in the folder; the cursor moving shows
// what it stands on; Alt+V again makes no second one. Alt+I shows the properties so in the pane
// used before, the preview waiting there under them; Alt+V and Alt+I show each again there. Their
// titles point at the pane followed, and mark them as cards of the program. Stopping following
// keeps what is shown; the layout keeps the links, which come back with it.
TRIAL("Following: a preview and the properties follow the cursor, and come back with the layout") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnished(desk);

    std::optional<std::string> kept;

    {
        Shown shown{desk, scene};
        twa::Workspace& space = shown.screen->workspace();

        shown.folder(1).point("b.txt");
        scene.press(Key{U'v', Mods{.alt = true}});
        QUIETED(desk.loop);
        scene.wait(0ms);

        SAME(space.panes().size(), std::size_t{2});
        SAME(space.active(), space.panes()[0]);

        auto& preview = dynamic_cast<PreviewCard&>(*space.panes()[1]->card());

        OUGHT(dynamic_cast<PreviewView&>(*space.panes()[1]->view()).showing() == Showing::text);
        SAME(preview.title(), twa::said::preview::title() + " → 1");
        OUGHT(preview.programmed());
        OUGHT(scene.row(2).find("first line") != std::string::npos);
        OUGHT(scene.row(1).find("◆ " + twa::said::preview::title()) != std::string::npos);

        scene.press(Key{Code::down});
        QUIETED(desk.loop);

        SAME(std::string{preview.entry()->where.name()}, std::string{"c.empty"});
        OUGHT(dynamic_cast<PreviewView&>(*space.panes()[1]->view()).showing() == Showing::empty);

        scene.press(Key{U'v', Mods{.alt = true}});

        SAME(space.cards().size(), std::size_t{2});

        scene.press(Key{U'i', Mods{.alt = true}});
        QUIETED(desk.loop);

        SAME(space.panes().size(), std::size_t{2});
        SAME(space.cards().size(), std::size_t{3});

        auto& info = dynamic_cast<PropertiesCard&>(*space.panes()[1]->card());

        SAME(info.lines()[1], twa::said::info::names::name() + ": c.empty");

        scene.press(Key{Code::up});
        QUIETED(desk.loop);

        SAME(info.lines()[1], twa::said::info::names::name() + ": b.txt");

        scene.press(Key{U'v', Mods{.alt = true}});

        SAME(space.panes()[1]->card(), static_cast<twa::Card*>(&preview));
        SAME(space.active(), space.panes()[0]);

        scene.press(Key{U'i', Mods{.alt = true}});

        SAME(space.panes()[1]->card(), static_cast<twa::Card*>(&info));
        SAME(std::string{preview.entry()->where.name()}, std::string{"b.txt"});
        SAME(preview.arrow(), std::optional<std::size_t>{1});

        kept = shown.screen->layout();

        space.activate(*space.panes()[1]);
        shown.screen->commands().find("menu")->run();
        scene.press(Key{Code::escape});
        shown.screen->commands().find("unfollow")->run();
        space.activate(*space.panes()[0]);
        scene.press(Key{Code::down});
        QUIETED(desk.loop);

        SAME(info.lines()[1], twa::said::info::names::name() + ": b.txt");
        OUGHT(!info.programmed());
        SAME(std::string{preview.entry()->where.name()}, std::string{"c.empty"});
    }

    Shown again{desk, scene, kept};
    twa::Workspace& space = again.screen->workspace();

    QUIETED(desk.loop);

    SAME(space.cards().size(), std::size_t{3});

    auto& preview = dynamic_cast<PreviewCard&>(*space.cards()[1]);

    SAME(preview.title(), twa::said::preview::title() + " → 1");
    SAME(std::string{preview.entry()->where.name()}, std::string{"b.txt"});

    again.folder(1).point("e.png");
    QUIETED(desk.loop);

    SAME(std::string{preview.entry()->where.name()}, std::string{"e.png"});
}

// "Open in…" on a folder chooses a pane: the active one keeps it here, in its card (Enter, its
// number, a click), another takes a new card of it, the letter of a new card (or "+" on the active
// pane's strip) a new card in the active pane. On a file the active pane takes a new card of a
// preview. Esc gives up. Nothing on the way up. The hint at the foot says what is opened.
TRIAL("Open in: here, in another pane, in a new card here") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnished(desk);

    Shown shown{desk, scene};
    twa::Workspace& space = shown.screen->workspace();

    space.lay("cols2");
    (void)space.add(std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"}), *space.panes()[1]);
    space.activate(*space.panes()[0]);
    QUIETED(desk.loop);
    scene.wait(0ms);
    shown.folder(1).point("A");
    scene.press(Key{U'o', Mods{.alt = true}});
    scene.wait(0ms);

    OUGHT(space.chosen_kind() == twa::Choice::Kind::open);
    OUGHT(scene.row(29).find(twa::said::choose::open("A")) != std::string::npos);
    OUGHT(row_of(scene, twa::said::choose::here(), 30) >= 0);

    scene.press(Key{Code::enter});
    QUIETED(desk.loop);

    SAME(shown.titles(), (std::vector<std::string>{"A", "home"}));
    SAME(shown.pile(1), std::vector<std::string>{"A"});

    scene.press(Key{Code::backspace});
    QUIETED(desk.loop);
    shown.folder(1).point("A");
    scene.press(Key{U'o', Mods{.alt = true}});
    scene.press(Key{U'2'});
    QUIETED(desk.loop);

    SAME(shown.pile(2), (std::vector<std::string>{"home", "A"}));
    SAME(shown.titles(), (std::vector<std::string>{"home", "A"}));
    SAME(space.active(), space.panes()[1]);

    space.activate(*space.panes()[0]);
    shown.folder(1).point("A");
    scene.press(Key{U'o', Mods{.alt = true}});
    scene.press(Key{twa::said::choose::key().front() == 'K' ? U'k' : U'n'});
    QUIETED(desk.loop);

    SAME(shown.pile(1), (std::vector<std::string>{"home", "A"}));
    SAME(shown.titles(), (std::vector<std::string>{"A", "A"}));

    scene.press(Key{Code::pageup, Mods{.ctrl = true}});
    shown.folder(1).point("A");
    scene.press(Key{U'o', Mods{.alt = true}});
    scene.wait(0ms);
    scene.click({column_of(scene, 1, " + ") + 1, 1});
    QUIETED(desk.loop);

    SAME(shown.pile(1), (std::vector<std::string>{"home", "A", "A"}));

    scene.press(Key{Code::pageup, Mods{.ctrl = true}});
    scene.press(Key{Code::pageup, Mods{.ctrl = true}});
    shown.folder(1).point("b.txt");
    scene.press(Key{U'o', Mods{.alt = true}});
    scene.wait(0ms);

    OUGHT(row_of(scene, twa::said::choose::new_card(), 30) >= 0);

    scene.click({20, 15});
    QUIETED(desk.loop);

    SAME(shown.titles(), (std::vector<std::string>{"b.txt", "A"}));
    SAME(shown.pile(1).size(), std::size_t{4});

    scene.press(Key{Code::pageup, Mods{.ctrl = true}});
    scene.press(Key{Code::pageup, Mods{.ctrl = true}});
    scene.press(Key{Code::pageup, Mods{.ctrl = true}});
    shown.folder(1).point("A");
    scene.press(Key{U'o', Mods{.alt = true}});
    scene.press(Key{Code::escape});
    QUIETED(desk.loop);

    OUGHT(!space.choosing());
    SAME(shown.pile(1).size(), std::size_t{4});

    shown.folder(1).point("..");
    scene.press(Key{U'o', Mods{.alt = true}});

    OUGHT(!space.choosing());
}

// The right button on an entry makes it current and opens its menu there: Open, Open in…, Preview,
// Info; a letter picks; a press outside closes the menu with nothing done.
TRIAL("Menu: the right button on an entry") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnished(desk);

    Shown shown{desk, scene};
    twa::Workspace& space = shown.screen->workspace();
    const int b = row_of(scene, "b.txt", 30);

    scene.click({4, b}, MouseButton::right);
    scene.wait(0ms);

    OUGHT(shown.layers->top() != shown.screen.get());
    SAME(std::string{shown.folder(1).current()->where.name()}, std::string{"b.txt"});

    scene.press(Key{static_cast<char32_t>(twa::said::menu::preview::key())});
    QUIETED(desk.loop);

    SAME(space.panes().size(), std::size_t{2});
    OUGHT(shown.layers->top() == shown.screen.get());

    scene.wait(1s);
    scene.click({4, row_of(scene, "A", 30)}, MouseButton::right);
    scene.wait(0ms);

    OUGHT(shown.layers->top() != shown.screen.get());

    scene.press(Key{static_cast<char32_t>(twa::said::menu::open_in::key())});

    OUGHT(space.chosen_kind() == twa::Choice::Kind::open);

    scene.press(Key{Code::escape});
    scene.click({4, row_of(scene, "A", 30)}, MouseButton::right);
    scene.wait(0ms);
    scene.click({90, 25});
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(shown.folder(1).folder().text(), std::string{"/home"});
}

// Alt+H lists the folders behind (the nearest first) and ahead; a choice goes there in one step,
// those passed over staying on the other side.
TRIAL("History: the menu of the folders behind and ahead") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnished(desk);

    Shown shown{desk, scene};
    FolderCard& view = shown.folder(1);

    view.go(Path{"/home/A"});
    QUIETED(desk.loop);
    view.go(Path{"/home/A/inner"});
    QUIETED(desk.loop);
    scene.press(Key{U'h', Mods{.alt = true}});
    scene.wait(0ms);

    OUGHT(row_of(scene, "← /home/A", 30) >= 0);
    OUGHT(row_of(scene, "← /home ", 30) > row_of(scene, "← /home/A", 30));

    scene.press(Key{Code::down});
    scene.press(Key{Code::enter});
    QUIETED(desk.loop);

    SAME(view.folder().text(), std::string{"/home"});
    SAME(view.ahead().size(), std::size_t{2});
    SAME(view.ahead()[0].text(), std::string{"/home/A"});

    view.went(2);
    QUIETED(desk.loop);

    SAME(view.folder().text(), std::string{"/home/A/inner"});
    SAME(view.behind().size(), std::size_t{2});
}

// Previews and cards of properties are kept by the layout with their ids, files and links, and read
// back (one of the Info there was, "info", as a card of properties); a link to a card that is not
// there is dropped. Ids given out later come after those read.
TRIAL("Layout: previews and properties read back") {
    Desk desk;

    furnished(desk);

    const tal::json::Value record = tal::json::parsed(R"({"cards": [
        {"kind": "folder", "id": "v900", "path": "/home"},
        {"kind": "preview", "id": "v901", "path": "/home/b.txt", "follows": "v900"},
        {"kind": "info", "id": "v902", "path": "/home/A"},
        {"kind": "preview", "id": "v903", "follows": "v77"}], "layout": "grid4", "panes": [0, 1, 2, 3]})");
    twa::Workspace space;
    twa::Arrangement made = twa::arranged(record, tal::Port<tal::fs::Files>{desk.memory}, std::make_shared<twa::Options>());

    space.hold(std::move(made.decks), made.layout, std::move(made.parts));
    QUIETED(desk.loop);

    const std::vector<twa::Card*> cards = space.cards();

    SAME(cards.size(), std::size_t{4});
    SAME(cards[1]->id(), std::string{"v901"});
    SAME(dynamic_cast<twa::Following&>(*cards[1]).source_id(), std::string{"v900"});
    OUGHT(dynamic_cast<PreviewView&>(*space.panes()[1]->view()).showing() == Showing::text);
    SAME(dynamic_cast<PropertiesCard&>(*cards[2]).kind(), std::string{"properties"});
    SAME(dynamic_cast<PropertiesCard&>(*cards[2]).lines()[1], twa::said::info::names::name() + ": A");

    const auto fresh = std::make_shared<FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"});

    OUGHT(std::stoi(fresh->id().substr(1)) > 903);

    Scene scene{{.screen = {100, 30}}};

    Shown shown{desk, scene, tal::json::written(record, false)};
    const std::vector<twa::Card*> read = shown.screen->workspace().cards();

    SAME(read.size(), std::size_t{4});
    SAME(dynamic_cast<twa::Following&>(*read[1]).source_id(), std::string{"v900"});
    SAME(dynamic_cast<twa::Following&>(*read[3]).source_id(), std::string{});
}
