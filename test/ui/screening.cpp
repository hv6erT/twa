#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/layouts.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "panewords.hpp"
#include "options.hpp"
#include "journal.hpp"
#include "queue.hpp"
#include "browse.hpp"
#include "following.hpp"
#include "forms.hpp"
#include "said.hpp"
#include "screen.hpp"

// The screen: the commands on their keys (panes, cards, the folder, the palette, the options,
// quitting), a pane chosen by keys and the mouse, the strips of cards and the foot of the screen
// with the mouse, the bar over the panes closing a card dropped on it, an empty pane opening a card
// through its window and the window of the folders (its tree under this computer), the window of
// layouts (its gallery, the layouts the options offer, a click outside it), the palette keeping
// what was typed, and the layout and the settings kept and read back, a broken layout kept until
// something changes.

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
using twa::Screen;
using twa::trial::Desk;

// A screen of `layout` and `settings` (none for the first time) over the disk of `desk`, home at
// /home, shown on `scene` with the focus in its active pane.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::optional<std::string> layout = std::nullopt, std::shared_ptr<tal::Settings> settings = nullptr) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes}, tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::move(layout), std::move(settings));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;
};

// The titles of the cards the panes show, in order.
std::vector<std::string> titles(const Screen& screen) {
    std::vector<std::string> made;

    for (const twa::Pane* one : screen.workspace().panes()) made.push_back(one->card() != nullptr ? one->card()->title() : std::string{});

    return made;
}

// The titles of the cards of the pane numbered `number` (from 1), in order.
std::vector<std::string> pile(const Screen& screen, std::size_t number) {
    std::vector<std::string> made;

    for (const std::shared_ptr<twa::Card>& one : screen.workspace().panes()[number - 1]->cards()) made.push_back(one->title());

    return made;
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

// The first row of `scene` holding `text`, from the top; -1 when none does.
int row_with(Scene& scene, std::string_view text) {
    for (int y = 0; y < scene.screen().size().high; ++y)
        if (scene.row(y).find(text) != std::string::npos) return y;

    return -1;
}

// Lays the panes of `space` out as `layout` says, each new (empty) one given a card of /home on the
// disk of `desk`; the active pane stays active.
void lay_panes(twa::Workspace& space, std::string_view layout, Desk& desk) {
    space.lay(layout);

    twa::Pane* was = space.active();

    for (twa::Pane* one : space.panes())
        if (one->cards().empty()) (void)space.add(std::make_shared<twa::FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home"}), *one);

    if (was != nullptr) space.activate(*was);
}

}

// F9 opens the window of layouts, a digit lays the panes out so; the new pane is empty, and
// Alt+T there adds a card of the home folder. Tab and Shift+Tab go round the panes, Alt with a
// number to that pane. Alt+T adds a card of the active pane's folder there; Backspace goes up in
// the active pane; Ctrl+PgDn and Ctrl+PgUp turn its card; Alt+W closes it, the pane's only card
// too. F8 shows the card of the options in the active pane, and later goes to it. Ctrl+P opens the
// palette, which runs a command; Ctrl+Q tells `Quit`.
TRIAL("Screen: the commands on their keys") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    desk.make_folder("/home/A");

    Shown shown{desk, scene};
    Screen& screen = *shown.screen;
    twa::Workspace& space = screen.workspace();
    int quits = 0;
    const tal::Hook quitting = screen.on<twa::Quit>([&quits](twa::Quit&) { ++quits; });

    SAME(titles(screen), (std::vector<std::string>{"home"}));
    OUGHT(scene.row(1).find(" home ") != std::string::npos);

    scene.press(Key{Code::f9});
    scene.wait(0ms);

    OUGHT(shown.layers->top() != shown.screen.get());

    scene.press(Key{U'2'});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(space.layout(), std::string{"cols2"});
    SAME(titles(screen), (std::vector<std::string>{"home", ""}));

    scene.press(Key{U'2', Mods{.alt = true}});
    scene.press(Key{U't', Mods{.alt = true}});
    QUIETED(desk.loop);

    SAME(titles(screen), (std::vector<std::string>{"home", "home"}));
    OUGHT(space.panes()[0]->card() != space.panes()[1]->card());

    scene.press(Key{U'1', Mods{.alt = true}});

    scene.press(Key{Code::tab});

    SAME(space.active(), space.panes()[1]);

    scene.press(Key{Code::tab, Mods{.shift = true}});

    SAME(space.active(), space.panes()[0]);

    scene.press(Key{U'2', Mods{.alt = true}});

    SAME(space.active(), space.panes()[1]);

    scene.type("a");
    scene.press(Key{Code::enter});
    QUIETED(desk.loop);

    SAME(titles(screen), (std::vector<std::string>{"home", "A"}));

    scene.press(Key{U't', Mods{.alt = true}});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(!space.choosing());
    SAME(pile(screen, 2), (std::vector<std::string>{"A", "A"}));
    SAME(space.active(), space.panes()[1]);

    scene.press(Key{Code::backspace});
    QUIETED(desk.loop);

    SAME(pile(screen, 2), (std::vector<std::string>{"A", "home"}));

    scene.press(Key{Code::pagedown, Mods{.ctrl = true}});

    SAME(titles(screen), (std::vector<std::string>{"home", "A"}));

    scene.press(Key{Code::pageup, Mods{.ctrl = true}});

    SAME(titles(screen), (std::vector<std::string>{"home", "home"}));

    scene.press(Key{U'w', Mods{.alt = true}});

    SAME(pile(screen, 2), std::vector<std::string>{"A"});

    scene.press(Key{U'w', Mods{.alt = true}});

    SAME(space.panes().size(), std::size_t{1});

    space.lay("cols2");
    (void)space.focus(2);
    scene.wait(0ms);
    scene.press(Key{Code::f8});
    scene.wait(0ms);

    SAME(pile(screen, 2), (std::vector<std::string>{twa::said::options::title()}));
    OUGHT(dynamic_cast<twa::OptionsCard*>(space.panes()[1]->card()) != nullptr);

    scene.press(Key{U'1', Mods{.alt = true}});
    scene.press(Key{Code::f8});

    SAME(space.active(), space.panes()[1]);
    SAME(pile(screen, 1), std::vector<std::string>{"home"});

    scene.press(Key{U'p', Mods{.ctrl = true}});
    scene.wait(0ms);

    OUGHT(shown.layers->top() != shown.screen.get());

    scene.type(twa::said::commands::layout(twa::named_layout("rows2")));
    scene.press(Key{Code::enter});
    QUIETED(desk.loop);

    SAME(space.layout(), std::string{"rows2"});
    OUGHT(shown.layers->top() == shown.screen.get());

    scene.press(Key{U'q', Mods{.ctrl = true}});

    SAME(quits, 1);
}

// Open in: while a pane is chosen, the hint says what for; a press outside the workspace gives up,
// and so does Esc; the letter of a new card puts the entry in a new card of the active pane, Enter
// into the active pane's own card (a folder), a digit into a new card of that pane.
TRIAL("Screen: a pane chosen by keys and the mouse") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.make_folder("/home/A");

    Shown shown{desk, scene};
    Screen& screen = *shown.screen;
    twa::Workspace& space = screen.workspace();

    lay_panes(space, "cols2", desk);
    (void)space.focus(1);
    QUIETED(desk.loop);
    scene.wait(0ms);
    scene.press(Key{U'a'});
    screen.open_in();
    scene.wait(0ms);

    OUGHT(space.choosing());
    OUGHT(scene.row(29).find(twa::said::choose::open("A")) != std::string::npos);

    scene.click({50, 29});

    OUGHT(!space.choosing());
    OUGHT(scene.row(29).find(twa::said::choose::open("A")) == std::string::npos);

    screen.open_in();
    scene.press(Key{Code::escape});

    OUGHT(!space.choosing());

    screen.open_in();
    scene.press(Key{twa::said::choose::key().front() == 'K' ? U'k' : U'n'});
    QUIETED(desk.loop);

    SAME(pile(screen, 1), (std::vector<std::string>{"home", "A"}));
    SAME(titles(screen), (std::vector<std::string>{"A", "home"}));

    scene.press(Key{Code::pageup, Mods{.ctrl = true}});
    screen.open_in();
    scene.press(Key{U'2'});
    QUIETED(desk.loop);

    SAME(pile(screen, 2), (std::vector<std::string>{"home", "A"}));
    SAME(space.active(), space.panes()[1]);

    (void)space.focus(1);
    screen.open_in();
    scene.press(Key{Code::enter});
    QUIETED(desk.loop);

    SAME(pile(screen, 1), (std::vector<std::string>{"A", "A"}));
}

// "+" on a pane's strip adds a card of that pane's folder there. F7 shows the card of the queue (◆
// on its strip) and later goes to it from another pane. The foot of the screen holds the commonest
// commands two cells apart, and the queue and Options at its right end, no trash, nothing to open
// in another pane nor Del: a click on Options shows the card of the options. The bar over the panes
// holds "⊞ Layout" near its right end, which a click opens the window of layouts with.
TRIAL("Screen: the strips of cards and the foot of the screen with the mouse") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.make_folder("/home/A");

    Shown shown{desk, scene};
    Screen& screen = *shown.screen;
    twa::Workspace& space = screen.workspace();

    lay_panes(space, "cols2", desk);
    QUIETED(desk.loop);
    scene.wait(0ms);
    scene.click({column_of(scene, 1, " + ") + 1, 1});
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(pile(screen, 1), (std::vector<std::string>{"home", "home"}));
    SAME(space.active(), space.panes()[0]);

    screen.show_queue();
    scene.wait(0ms);

    OUGHT(scene.row(1).find("◆ " + twa::said::operations::title()) != std::string::npos);

    twa::Card* queue = space.active()->card();

    SAME(space.panes()[0]->card(), queue);

    (void)space.focus(2);
    scene.press(Key{Code::f7});

    SAME(space.active(), space.panes()[0]);
    SAME(space.panes()[0]->card(), queue);

    const std::string foot = scene.row(29);
    const int options = column_of(scene, 29, "F8");
    const int jobs = column_of(scene, 29, "F7");

    OUGHT(foot.find(twa::said::commands::palette() + "    ") != std::string::npos || foot.find(twa::said::commands::palette() + "   ") != std::string::npos);

    OUGHT(options > 95);
    OUGHT(jobs > 80 && jobs < options);
    OUGHT(foot.find(twa::said::commands::trash_go()) == std::string::npos);
    OUGHT(foot.find(twa::said::commands::layouts()) == std::string::npos);
    OUGHT(foot.find("Alt+O") == std::string::npos);
    OUGHT(foot.find("Del") == std::string::npos);

    scene.click({options + 4, 29});
    scene.wait(0ms);

    OUGHT(dynamic_cast<twa::OptionsCard*>(space.active()->card()) != nullptr);

    const int layout = column_of(scene, 0, "⊞ " + twa::said::top::layout());

    OUGHT(layout > 105);

    scene.click({layout + 1, 0});
    scene.wait(0ms);

    OUGHT(dynamic_cast<twa::LayoutsForm*>(shown.layers->top()) != nullptr);
}

// The right button on the titles of the columns of a folder opens the menu of its columns: a
// column chosen there shows in that folder alone, the folder's own columns come back with it, and
// "As in the options" gives it the options' columns again. This computer has no such menu.
TRIAL("Screen: the columns of a folder chosen on the titles of its columns") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.make_folder("/home/A");

    Shown shown{desk, scene};
    auto& card = dynamic_cast<twa::FolderCard&>(*shown.screen->workspace().active()->card());
    const auto calm = [&desk, &scene] {
        QUIETED(desk.loop);
        scene.wait(0ms);
        scene.wait(1s);
    };
    const auto titles = [&scene] { return scene.row(2); };
    const auto menu = [&scene, &calm] {
        scene.click(*scene.where(twa::said::folder::name()), tal::MouseButton::right);
        calm();
    };

    OUGHT(titles().find(twa::said::folder::created()) == std::string::npos);

    menu();

    OUGHT(scene.where(twa::said::folder::columns_options()).has_value());

    scene.click(*scene.where(twa::said::folder::created()));
    calm();

    OUGHT(titles().find(twa::said::folder::created()) != std::string::npos);
    OUGHT(card.columned());

    card.go(Path{"/home/A"});
    calm();

    OUGHT(titles().find(twa::said::folder::created()) == std::string::npos);

    card.go(Path{"/home"});
    calm();

    OUGHT(titles().find(twa::said::folder::created()) != std::string::npos);

    menu();
    scene.click(*scene.where(twa::said::folder::columns_options()));
    calm();

    OUGHT(titles().find(twa::said::folder::created()) == std::string::npos);
    OUGHT(!card.columned());

    card.go(Path{});
    calm();
    scene.click(*scene.where(twa::said::folder::where()), tal::MouseButton::right);
    calm();

    OUGHT(!scene.where(twa::said::folder::columns_options()).has_value());
}

// The right button on a card of a pane's strip opens the menu of that card, shown or not: Close
// the others leaves it alone in its pane; Move to a pane… moves it after the cards of
// the pane chosen (by its digit), Esc giving the choice up; Close closes it. A card alone in its
// pane has no Close the others, one that follows nothing no Stop following (one that follows has
// it, and stops), and with one pane none moves.
TRIAL("Screen: the menu of a card on the strip of its pane") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.make_folder("/home/A");
    desk.make_folder("/home/B");

    Shown shown{desk, scene};
    Screen& screen = *shown.screen;
    twa::Workspace& space = screen.workspace();
    const auto calm = [&desk, &scene] {
        QUIETED(desk.loop);
        scene.wait(0ms);
        scene.wait(1s);
    };
    const auto menu_of = [&scene, &calm](std::string_view title) {
        scene.click({column_of(scene, 1, " " + std::string{title} + " ") + 1, 1}, tal::MouseButton::right);
        calm();
    };
    const auto chose = [&scene, &calm](auto key) {
        scene.press(Key{static_cast<char32_t>(key)});
        calm();
    };

    (void)space.add(std::make_shared<twa::FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home/A"}), *space.panes()[0]);
    calm();
    menu_of("A");

    OUGHT(scene.where(twa::said::menu::card_others::text()).has_value());
    OUGHT(!scene.where(twa::said::menu::card_move::text()).has_value());
    OUGHT(!scene.where(twa::said::menu::card_unfollow::text()).has_value());

    scene.press(Key{Code::escape});
    lay_panes(space, "cols2", desk);
    calm();
    (void)space.add(std::make_shared<twa::FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/home/B"}), *space.panes()[0]);
    space.activate(*space.panes()[1]);
    calm();

    SAME(pile(screen, 1), (std::vector<std::string>{"home", "A", "B"}));

    menu_of("A");

    SAME(space.panes()[0]->card()->title(), std::string{"B"});
    OUGHT(scene.where(twa::said::menu::card_move::text()).has_value());

    chose(twa::said::menu::card_others::key());

    SAME(pile(screen, 1), std::vector<std::string>{"A"});

    menu_of("A");

    OUGHT(!scene.where(twa::said::menu::card_others::text()).has_value());

    chose(twa::said::menu::card_move::key());

    OUGHT(scene.where(twa::said::choose::move("A")).has_value());

    scene.press(Key{Code::escape});
    calm();

    SAME(pile(screen, 1), std::vector<std::string>{"A"});

    menu_of("A");
    chose(twa::said::menu::card_move::key());
    scene.press(Key{U'2'});
    calm();

    SAME(space.panes().size(), std::size_t{1});
    SAME(pile(screen, 1), (std::vector<std::string>{"home", "A"}));

    menu_of("A");
    chose(twa::said::menu::card_close::key());

    SAME(pile(screen, 1), std::vector<std::string>{"home"});

    lay_panes(space, "cols2", desk);
    calm();
    space.activate(*space.panes()[1]);
    scene.press(Key{U'i', tal::Mods{.alt = true}});
    calm();

    const auto* info = dynamic_cast<const twa::Following*>(space.panes()[0]->card());

    OUGHT(info != nullptr && !info->source_id().empty());

    if (info == nullptr) return;

    menu_of(info->title());
    chose(twa::said::menu::card_unfollow::key());

    OUGHT(info->source_id().empty());
}

// The card shown moved to a new pane by a command, on each side of its pane, the pane divided in
// half; not a pane's only card, and in a pane too small for two a window says so. The state keeps
// the panes divided so.
TRIAL("Screen: a card to a new pane by a command") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.make_folder("/home/A");

    std::optional<std::string> kept;

    {
        Shown shown{desk, scene};
        twa::Workspace& space = shown.screen->workspace();
        const twa::Commands& commands = shown.screen->commands();
        const auto run = [&](const char* id) {
            // The palette opened and closed looks again at which commands may run now.
            scene.press(Key{U'p', Mods{.ctrl = true}});
            scene.press(Key{Code::escape});
            commands.find(id)->run();
            QUIETED(desk.loop);
            scene.wait(0ms);
        };
        const auto open = [&](const char* folder) {
            (void)space.add(std::make_shared<twa::FolderCard>(tal::Port<tal::fs::Files>{desk.memory}, Path{folder}), *space.active());
            QUIETED(desk.loop);
            scene.wait(0ms);
        };

        run("card-beside-right");
        OUGHT(!commands.find("card-beside-right")->enabled());
        SAME(space.panes().size(), std::size_t{1});

        open("/home/A");
        run("card-beside-left");
        SAME(titles(*shown.screen), (std::vector<std::string>{"A", "home"}));
        SAME(space.active(), space.panes()[0]);
        SAME(space.layout(), std::string{"cols2"});

        open("/home");
        run("card-beside-down");
        SAME(titles(*shown.screen), (std::vector<std::string>{"A", "home", "home"}));
        SAME(space.active(), space.panes()[1]);
        SAME(space.panes()[1]->area().size.wide, 60);
        SAME(space.layout(), std::string{});

        open("/home/A");
        run("card-beside-up");
        SAME(space.panes().size(), std::size_t{4});
        SAME(space.active()->number(), std::size_t{2});

        open("/home");
        run("card-beside-up");
        SAME(space.panes().size(), std::size_t{4});
        OUGHT(dynamic_cast<tal::Message*>(shown.layers->top()) != nullptr);
        OUGHT(scene.where(twa::said::panes::too_small()).has_value());
        scene.press(Key{Code::escape});

        scene.press(Key{Code::f9});
        scene.wait(0ms);

        const auto* form = dynamic_cast<twa::LayoutsForm*>(shown.layers->top());

        OUGHT(form != nullptr && form->gallery().current().empty());
        OUGHT(!scene.where(" ● ").has_value());
        scene.press(Key{Code::escape});
        kept = shown.screen->layout();
    }

    Shown again{desk, scene, kept};

    SAME(titles(*again.screen), (std::vector<std::string>{"A", "home", "home", "home"}));
    SAME(again.screen->layout(), kept);
}

// The window of layouts: the cursor on the current layout, the arrows moving it, Enter laying the
// panes out so; a click on a cell of a tile does too, the new empty pane there and the panes there
// were in the other cells. The tile under the mouse (else the cursor's) shows where the panes go,
// the cell under the mouse (else the one Tab moved to) chosen: a new one "+ empty", the one taking
// in the cards of the panes that go "1 ← 2 3 4", shorter where the cell is narrow; moving the
// cursor forgets the cell Tab chose. It offers the layouts the options offer, in their order, a
// digit counting among those. A click outside it closes it and goes on to the pane under it, which
// becomes active. The card of the options turns layouts off and on by Space or a click and moves
// them by Alt with an arrow (the cursor going with the layout, the ends staying); the last one
// offered stays.
TRIAL("Screen: the window of layouts, and the options of its layouts") {
    Desk desk;
    Scene scene{{.screen = {110, 36}}};

    Shown shown{desk, scene};
    Screen& screen = *shown.screen;
    twa::Workspace& space = screen.workspace();
    const auto gallery = [&shown]() -> twa::Gallery& { return dynamic_cast<twa::LayoutsForm&>(*shown.layers->top()).gallery(); };

    screen.show_layouts();
    scene.wait(0ms);

    SAME(*gallery().at, std::size_t{0});
    SAME(gallery().offered().size(), std::size_t{8});

    scene.press(Key{Code::right});
    scene.press(Key{Code::down});

    SAME(*gallery().at, std::size_t{5});

    scene.press(Key{Code::up});
    scene.press(Key{Code::up});
    scene.press(Key{Code::left});
    scene.press(Key{Code::left});

    SAME(*gallery().at, std::size_t{0});

    scene.press(Key{Code::right});
    scene.press(Key{Code::right});
    scene.press(Key{Code::right});
    scene.wait(0ms);

    OUGHT(row_with(scene, twa::said::layouts::empty()) > 0);

    scene.press(Key{Code::right});
    scene.press(Key{Code::right});
    scene.wait(0ms);

    SAME(gallery().offered()[*gallery().at], std::string{"cols3"});
    OUGHT(row_with(scene, twa::said::layouts::empty()) < 0);
    OUGHT(row_with(scene, twa::said::layouts::empty().substr(0, 3)) < 0);

    scene.press(Key{Code::left});
    scene.press(Key{Code::left});
    scene.press(Key{Code::enter});
    QUIETED(desk.loop);

    SAME(space.layout(), std::string{"left1"});
    SAME(pile(screen, 1), std::vector<std::string>{"home"});
    OUGHT(pile(screen, 2).empty() && pile(screen, 3).empty());

    screen.show_layouts();
    scene.wait(0ms);

    SAME(*gallery().at, std::size_t{3});

    Spot seven{-1, -1};

    for (int y = 0; y < 32 && seven.x < 0; ++y)
        if (const int x = column_of(scene, y, " 7 "); x >= 0) seven = Spot{x + 2, y + 3};

    OUGHT(seven.x >= 0);

    scene.click(seven);
    QUIETED(desk.loop);

    SAME(space.layout(), std::string{"grid4"});
    SAME(space.active(), space.panes()[1]);
    SAME(pile(screen, 2), std::vector<std::string>{"home"});
    OUGHT(pile(screen, 1).empty());

    screen.show_layouts();
    scene.wait(0ms);

    Spot one{-1, -1};

    for (int y = 0; y < 32 && one.x < 0; ++y)
        if (const int x = column_of(scene, y, " 1 "); x >= 0) one = Spot{x + 2, y + 3};

    scene.point(one);
    scene.wait(0ms);

    SAME(gallery().lit(), std::size_t{0});
    SAME(gallery().chosen(), std::optional<std::size_t>{0});
    OUGHT(row_with(scene, "1 ← 2 3 4") > 0);

    scene.press(Key{Code::tab});
    scene.wait(0ms);

    SAME(gallery().lit(), std::size_t{6});
    SAME(gallery().chosen(), std::optional<std::size_t>{0});
    OUGHT(row_with(scene, "1 ← 2 3 4") < 0);

    scene.press(Key{Code::left});

    SAME(gallery().chosen(), std::nullopt);

    scene.press(Key{Code::tab});
    scene.press(Key{Code::tab});

    SAME(gallery().chosen(), std::optional<std::size_t>{1});

    scene.press(Key{Code::enter});
    QUIETED(desk.loop);

    SAME(space.layout(), std::string{"cols3"});
    SAME(pile(screen, 2), std::vector<std::string>{"home"});

    space.lay("grid4");

    screen.show_layouts();
    scene.wait(0ms);
    scene.click({108, 29});
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(space.active(), space.panes()[3]);

    screen.show_options(twa::OptionsPart::layouts);
    scene.wait(0ms);

    twa::Options& options = screen.options();

    scene.press(*Key::from_string("Space"));
    scene.press(Key{Code::right});
    scene.press(Key{Code::right});
    scene.press(Key{Code::down, Mods{.alt = true}});
    scene.wait(0ms);

    SAME(options.offered().front(), std::string{"cols2"});
    SAME(options.offered()[1], std::string{"left1"});
    SAME(options.offered()[2], std::string{"rows2"});

    scene.press(*Key::from_string("Space"));

    SAME(options.offered()[2], std::string{"top1"});

    scene.press(*Key::from_string("Space"));
    scene.press(Key{Code::up, Mods{.alt = true}});
    scene.press(Key{Code::up, Mods{.alt = true}});
    scene.press(Key{Code::up, Mods{.alt = true}});
    scene.press(Key{Code::up, Mods{.alt = true}});

    SAME(options.layouts().front().id, std::string{"rows2"});

    scene.press(Key{Code::down, Mods{.alt = true}});
    scene.press(Key{Code::down, Mods{.alt = true}});

    SAME(options.offered()[1], std::string{"rows2"});

    for (std::size_t at = 2; at < options.layouts().size(); ++at) (void)options.toggle(at);

    SAME(options.offered(), std::vector<std::string>{"cols2"});
    OUGHT(!options.toggle(1));

    scene.press(Key{Code::up});
    scene.press(Key{Code::up});
    scene.wait(0ms);

    Spot first{-1, -1};

    for (int y = 0; y < 36 && first.x < 0; ++y)
        if (const int x = column_of(scene, y, "□ " + twa::named_layout("one")); x >= 0) first = Spot{x + 1, y};

    OUGHT(first.x >= 0);

    scene.click(first);

    SAME(options.offered(), (std::vector<std::string>{"one", "cols2"}));

    screen.show_layouts();
    scene.wait(0ms);

    SAME(gallery().offered(), (std::vector<std::string>{"one", "cols2"}));

    scene.press(Key{U'2'});
    QUIETED(desk.loop);

    SAME(space.layout(), std::string{"cols2"});
}

// The palette closes on Esc and on a click outside it (which goes on to the pane under it) and
// keeps what was typed for the next time; a command run empties it.
TRIAL("Screen: the palette keeps what was typed until a command runs") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    Shown shown{desk, scene};
    Screen& screen = *shown.screen;
    twa::Workspace& space = screen.workspace();
    const std::string rows = twa::said::commands::layout(twa::named_layout("rows2"));
    const auto shows = [&scene](const std::string& text) {
        bool made = false;

        for (int y = 0; y < 30; ++y) made = made || scene.row(y).find(text) != std::string::npos;

        return made;
    };

    lay_panes(space, "cols2", desk);
    (void)space.focus(1);
    QUIETED(desk.loop);
    scene.wait(0ms);
    scene.press(Key{U'p', Mods{.ctrl = true}});
    scene.type(rows);
    scene.press(Key{Code::escape});
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());

    scene.press(Key{U'p', Mods{.ctrl = true}});
    scene.wait(0ms);

    OUGHT(shows(rows));
    OUGHT(!shows(twa::said::commands::quit()));

    scene.click({95, 20});
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(space.active(), space.panes()[1]);

    scene.press(Key{U'p', Mods{.ctrl = true}});
    scene.press(Key{Code::enter});
    QUIETED(desk.loop);

    SAME(space.layout(), std::string{"rows2"});

    scene.press(Key{U'p', Mods{.ctrl = true}});
    scene.wait(0ms);

    OUGHT(shows(twa::said::commands::quit()));
}

// The layout of a screen read into another gives the same workspace, the card of the journal of
// changes showing the screen's journal again; the layouts of the times before read too. A layout
// that does not read is passed over in silence, the screen starts with one pane on the home folder,
// and the broken text stays unwritten until the layout changes. The settings kept read back into
// the same options.
TRIAL("Screen: the layout and the settings kept and read back, a broken layout kept until it changes") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    desk.make_folder("/home/A");

    std::optional<std::string> kept;
    std::string settings;

    {
        Shown shown{desk, scene, std::nullopt, twa::trial::settings_of(desk)};

        lay_panes(shown.screen->workspace(), "cols2", desk);
        scene.wait(0ms);
        scene.press(Key{U't', Mods{.alt = true}});
        QUIETED(desk.loop);
        scene.press(Key{U'z', Mods{.alt = true}});
        QUIETED(desk.loop);
        (void)shown.screen->options().toggle(2);
        (void)shown.screen->options().shift(0, false);
        kept = shown.screen->layout();
        settings = twa::trial::keep_settings(desk, shown.screen->options().settings());
    }

    OUGHT(kept.has_value());
    OUGHT(kept->find(R"("version": 2)") != std::string::npos);

    {
        Shown shown{desk, scene, kept, twa::trial::settings_of(desk)};

        OUGHT(shown.screen->broken().empty());
        SAME(shown.screen->layout(), kept);
        SAME(shown.screen->workspace().cards().size(), std::size_t{4});
        const std::vector<twa::Card*> cards = shown.screen->workspace().cards();
        const auto journal = std::find_if(cards.begin(), cards.end(), [](twa::Card* one) { return dynamic_cast<twa::JournalCard*>(one) != nullptr; });

        OUGHT(journal != cards.end() && dynamic_cast<twa::JournalCard&>(**journal).journal().get() == &shown.screen->journal());
        SAME(twa::trial::keep_settings(desk, shown.screen->options().settings()), settings);
        SAME(shown.screen->options().offered().front(), std::string{"cols2"});
        SAME(shown.screen->options().offered().size(), std::size_t{7});
        OUGHT(shown.layers->top() == shown.screen.get());
    }

    {
        Shown shown{desk, scene, std::string{R"({"root": {"pane": {"tabs": [{"kind": "folder", "path": "/home/A"}]}}, "active": 1})"}, twa::trial::settings_of(desk, "{")};

        OUGHT(shown.screen->broken().empty());
        SAME(titles(*shown.screen), std::vector<std::string>{"A"});
        SAME(shown.screen->options().offered().size(), std::size_t{8});
    }

    {
        Shown shown{desk, scene, std::string{R"({"cards": [{"kind": "folder", "path": "/home"}], "layout": "one", "saved": [{"name": "Mine", "layout": "cols3"}], "click": "go"})"}};

        OUGHT(shown.screen->broken().empty());
        SAME(titles(*shown.screen), std::vector<std::string>{"home"});
        OUGHT(shown.screen->layout()->find("click") == std::string::npos);
    }

    for (const char* broken : {"{", R"({"root": 3})", R"({"active": 1})", R"([1, 2])"}) {
        Shown shown{desk, scene, std::string{broken}};

        OUGHT(!shown.screen->broken().empty());
        SAME(titles(*shown.screen), (std::vector<std::string>{"home"}));
        OUGHT(shown.layers->top() == shown.screen.get());
        OUGHT(!shown.screen->layout().has_value());

        lay_panes(shown.screen->workspace(), "cols2", desk);
        scene.wait(0ms);
        QUIETED(desk.loop);

        OUGHT(shown.screen->layout().has_value());
    }
}

// The layouts as the settings give them: in the order kept, offered unless hidden; those twa does
// not know and a layout twice passed over, the layouts left out added after, offered; none offered
// offers the first. Settings that are not such give the built-in order, all offered. A change
// tells `OptionsAltered`, and a change back leaves nothing of the layouts in the file.
TRIAL("Options: the layouts read back") {
    Desk desk;
    const twa::Options options{twa::trial::settings_of(desk, R"({"layouts": {"order": ["grid4", "nine", "grid4", "one"], "hidden": ["grid4", "nine"]}})")};

    SAME(options.layouts().size(), std::size_t{8});
    SAME(options.layouts()[0].id, std::string{"grid4"});
    OUGHT(!options.layouts()[0].shown);
    SAME(options.layouts()[1].id, std::string{"one"});
    OUGHT(options.layouts()[1].shown);
    SAME(options.layouts()[2].id, std::string{"cols2"});
    SAME(options.offered().size(), std::size_t{7});

    std::string none = R"({"layouts": {"hidden": [)";

    for (const tal::workspace::Layout& one : tal::workspace::layouts()) none += (none.back() == '[' ? "\"" : ", \"") + one.id + "\"";

    const twa::Options hidden{twa::trial::settings_of(desk, none + "]}}")};

    SAME(hidden.offered(), std::vector<std::string>{"one"});
    OUGHT(!hidden.layouts()[1].shown);

    twa::Options again{twa::trial::settings_of(desk, R"({"layouts": {"order": [1], "hidden": "x"}})")};
    int altered = 0;
    const tal::Hook hook = again.on<twa::OptionsAltered>([&altered](twa::OptionsAltered&) { ++altered; });

    SAME(again.offered().size(), std::size_t{8});
    SAME(again.layouts()[0].id, std::string{"one"});
    OUGHT(!again.shift(0, true));
    OUGHT(!again.shift(7, false));
    OUGHT(!again.toggle(8));
    SAME(altered, 0);
    OUGHT(again.toggle(2));
    OUGHT(again.shift(0, false));
    SAME(altered, 2);
    OUGHT(twa::trial::keep_settings(desk, again.settings()).find(R"("hidden": [)") != std::string::npos);
    OUGHT(again.toggle(2));
    OUGHT(again.shift(0, false));
    SAME(tal::json::written(tal::json::parsed(twa::trial::keep_settings(desk, again.settings()))), std::string{R"({"version":1})"});
}

// The bar over the panes: "⊞ Layout" alone a cell from the right end, after its key F9 (a click on
// either opens the window of layouts, elsewhere on the bar nothing). While a card is carried, with
// its title by the pointer, the foot of the screen is the place that closes it ("Close the card"),
// the words by the pointer saying so in the tone "remove" over it (no pane aiming meanwhile), and
// the foot stays so once it moves away, the foot coming back with Esc; dropped there, the card
// closes, the pane's last one too, which leaves the pane empty with "Open a card" and under it how
// to fill it: the keys of a new card and of the layouts, and that a card may be carried there.
// Enter in the empty pane opens the window of a new card's folder, the folder the pane showed last
// in its field; a folder not there keeps it open, saying so until something is typed, as does a
// file, and an empty field does nothing. "Browse…" opens the window of the folders, open down to
// the folder typed (as far as it goes; "This computer", its root above the volumes, for none), the
// folder of a pane marked with its number; the arrows close and open folders, read as they open,
// one without folders holding none, one closed before it is read staying closed, a double click
// opening and closing them as well (the window staying); Enter there puts the folder in the field,
// and Enter in the field opens a card of it in the pane, which becomes active. "+" of an empty pane
// adds a card of the folder it showed last. "This computer" chosen there goes into the field by
// that name, and opens a card of this computer, where a new folder and the trash do nothing, and
// which the pane does not keep as the folder it showed last. A card carried over "⊞ Layout" is
// taken there, the words by the pointer saying the layouts; held there 800 ms (⧗ meanwhile) it
// opens the window of the layouts, which asks where it should go and says how; carried over a cell
// of a layout, the cell shows it, the words naming the layout and the cell, and dropped there the
// panes are laid out so and the card goes into the pane of that cell, which becomes active.
TRIAL("Screen: a card carried onto the layout goes into the pane of the cell picked") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    desk.make_folder("/home/A");

    Shown shown{desk, scene};
    twa::Workspace& space = shown.screen->workspace();

    lay_panes(space, "cols2", desk);
    QUIETED(desk.loop);
    scene.wait(0ms);

    twa::Card* carried = space.panes()[1]->card();
    const Spot card{column_of(scene, 1, "┌2") + 5, 1};
    const std::string layout = "⊞ " + twa::said::top::layout();

    shown.document.mouse(Press::down, MouseButton::left, card);
    shown.document.mouse(Press::move, MouseButton::left, Spot{card.x, 6});
    scene.wait(0ms);
    shown.document.mouse(Press::move, MouseButton::left, Spot{column_of(scene, 0, layout) + 1, 0});
    scene.wait(0ms);

    SAME(shown.document.carried()->said(), twa::trial::toward(carried->title(), twa::said::drag::layouts()));
    SAME(shown.document.carried()->tone(), std::string{"target"});
    OUGHT(dynamic_cast<twa::LayoutsForm*>(shown.layers->top()) == nullptr);

    for (int step = 0; step < 3; ++step) scene.wait(100ms);

    SAME(shown.document.carried()->said(), twa::trial::held(twa::trial::toward(carried->title(), twa::said::drag::layouts())));
    OUGHT(dynamic_cast<twa::LayoutsForm*>(shown.layers->top()) == nullptr);

    for (int step = 0; step < 5; ++step) scene.wait(100ms);

    auto* form = dynamic_cast<twa::LayoutsForm*>(shown.layers->top());

    OUGHT(form != nullptr);
    OUGHT(scene.where(twa::said::layouts::placing(carried->title())).has_value());
    OUGHT(scene.where(twa::said::layouts::place_hint().substr(0, 20)).has_value());

    const std::vector<std::string>& offered = form->gallery().offered();
    const auto three = static_cast<int>(std::find(offered.begin(), offered.end(), "cols3") - offered.begin());
    const Spot corner = *form->gallery().local(Spot{0, 0});
    const Spot cell{(three % 4) * 24 + 17 - corner.x, (three / 4) * 10 + 4 - corner.y};

    shown.document.mouse(Press::move, MouseButton::left, cell);
    scene.wait(0ms);

    OUGHT(scene.where("◆ " + carried->title()).has_value());
    SAME(shown.document.carried()->tone(), std::string{"target"});
    OUGHT(shown.document.carried()->said().starts_with(twa::trial::toward(carried->title(), twa::said::drag::seat(std::to_string(three + 1), ""))));

    shown.document.mouse(Press::move, MouseButton::left, Spot{column_of(scene, 0, layout) + 2, 0});
    scene.wait(0ms);

    std::size_t forms = 0;

    for (tal::Node& one : shown.layers->children()) forms += dynamic_cast<twa::LayoutsForm*>(&one) != nullptr ? 1 : 0;

    SAME(forms, std::size_t{1});

    shown.document.mouse(Press::move, MouseButton::left, cell);
    scene.wait(0ms);

    shown.document.mouse(Press::up, MouseButton::left, cell);
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(space.layout(), std::string{"cols3"});
    SAME(space.panes().size(), std::size_t{3});
    SAME(space.panes()[2]->card(), carried);
    SAME(space.active(), space.panes()[2]);
}

TRIAL("Screen: the bar over the panes, an empty pane and the window that opens a card") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    desk.make_folder("/home/A");
    desk.make_folder("/home/B");
    desk.write_file("/home/f.txt", "f");

    Shown shown{desk, scene};
    Screen& screen = *shown.screen;
    twa::Workspace& space = screen.workspace();
    const std::string close = twa::said::bin::close();

    lay_panes(space, "cols2", desk);
    QUIETED(desk.loop);
    scene.wait(0ms);

    const std::string layout = "⊞ " + twa::said::top::layout();
    const std::string title = space.panes()[1]->card()->title();

    SAME(column_of(scene, 0, layout) + 2 + static_cast<int>(twa::said::top::layout().size()) + 2, 100);
    OUGHT(scene.row(29).find(close) == std::string::npos);

    scene.click({2, 0});
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());
    OUGHT(scene.row(0).find("F9 " + layout) != std::string::npos);

    scene.click({column_of(scene, 0, "F9 " + layout), 0});
    scene.wait(0ms);

    OUGHT(dynamic_cast<twa::LayoutsForm*>(shown.layers->top()) != nullptr);

    scene.press(Key{Code::escape});
    scene.wait(0ms);

    const Spot card{column_of(scene, 1, "┌2") + 5, 1};
    const std::string bar = scene.row(29);

    shown.document.mouse(Press::down, MouseButton::left, card);
    shown.document.mouse(Press::move, MouseButton::left, Spot{card.x, 6});
    scene.wait(0ms);

    OUGHT(scene.row(29).find(close) != std::string::npos);
    OUGHT(scene.row(29).find("F8") == std::string::npos);
    OUGHT(scene.row(0).find("✕") == std::string::npos);
    OUGHT(scene.row(6).find(" " + title + " ") != std::string::npos);

    shown.document.mouse(Press::move, MouseButton::left, Spot{10, 1});
    scene.wait(0ms);

    OUGHT(space.panes()[0]->aimed().has_value());

    shown.document.mouse(Press::move, MouseButton::left, Spot{5, 29});
    scene.wait(0ms);

    OUGHT(scene.row(29).find(close) != std::string::npos);
    SAME(shown.document.carried()->said(), twa::trial::toward(title, twa::said::drag::closing()));
    SAME(shown.document.carried()->tone(), std::string{"remove"});
    OUGHT(!space.panes()[0]->aimed());

    shown.document.mouse(Press::move, MouseButton::left, Spot{30, 8});
    scene.wait(0ms);

    OUGHT(scene.row(29).find(close) != std::string::npos);

    scene.press(Key{Code::escape});
    scene.wait(0ms);

    SAME(scene.row(29), bar);

    shown.document.mouse(Press::down, MouseButton::left, card);
    shown.document.mouse(Press::move, MouseButton::left, Spot{card.x, 6});
    scene.wait(0ms);
    shown.document.mouse(Press::move, MouseButton::left, Spot{30, 29});
    shown.document.mouse(Press::up, MouseButton::left, Spot{30, 29});
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(space.panes().size(), std::size_t{1});
    SAME(pile(screen, 1), std::vector<std::string>{"home"});
    SAME(scene.row(29), bar);

    space.lay("cols2");
    scene.wait(0ms);

    OUGHT(pile(screen, 2).empty());
    OUGHT(row_with(scene, twa::said::panes::open()) > 0);
    SAME(row_with(scene, twa::said::panes::new_card("Alt+T")), row_with(scene, twa::said::panes::open()) + 2);
    SAME(row_with(scene, twa::said::panes::carry()), row_with(scene, twa::said::panes::open()) + 3);
    SAME(row_with(scene, twa::said::panes::layout("F9")), row_with(scene, twa::said::panes::open()) + 4);

    (void)space.focus(2);
    scene.wait(0ms);
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    auto* form = dynamic_cast<twa::OpenForm*>(shown.layers->top());

    OUGHT(form != nullptr);
    SAME(*form->field().text, std::string{"/home"});

    form->field().text = std::string{};
    scene.press(Key{Code::enter});
    QUIETED(desk.loop);

    SAME(*form->note().text, std::string{});

    form->field().text = std::string{"/nowhere"};
    scene.press(Key{Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(shown.layers->top(), static_cast<tal::Window*>(form));
    SAME(*form->note().text, twa::said::forms::no_folder("/nowhere"));

    scene.type("x");

    SAME(*form->note().text, std::string{});

    form->field().text = std::string{"/home/B"};
    scene.wait(0ms);

    const int browse = row_with(scene, twa::said::forms::browse());

    scene.click({column_of(scene, browse, twa::said::forms::browse()) + 1, browse});
    QUIETED(desk.loop);
    scene.wait(0ms);

    auto* folders = dynamic_cast<twa::BrowseForm*>(shown.layers->top());

    OUGHT(folders != nullptr);
    SAME(folders->folders().line(*folders->tree().current).where, Path{"/home/B"});
    SAME(folders->folders().panes_at(*folders->tree().current - 2), std::vector<std::size_t>{1});
    OUGHT(folders->folders().panes_at(*folders->tree().current).empty());
    OUGHT(row_with(scene, "/home/B") > 0);

    SAME(folders->folders().entry(0, 0).text, twa::said::folder::computer());
    SAME(folders->folders().depth(1), 1);
    OUGHT(folders->folders().line(1).where == Path{"/"});

    scene.press(Key{Code::left});
    scene.press(Key{Code::left});
    scene.wait(0ms);

    SAME(folders->folders().rows(), std::size_t{4});

    scene.press(Key{Code::right});
    scene.press(Key{Code::left});
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(folders->folders().rows(), std::size_t{4});

    scene.press(Key{Code::right});
    QUIETED(desk.loop);
    scene.press(Key{Code::down});
    scene.press(Key{Code::right});
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(folders->folders().rows(), std::size_t{6});
    SAME(folders->folders().line(*folders->tree().current).where, Path{"/home/A"});
    OUGHT(folders->folders().branch(*folders->tree().current) == tal::Branch::leaf);

    const int home = row_with(scene, "▾ home");
    const Spot named{column_of(scene, home, "home") + 1, home};

    scene.press(Key{Code::home});
    scene.wait(1s);
    scene.click(named);
    scene.click(named);
    scene.wait(0ms);

    SAME(shown.layers->top(), static_cast<tal::Window*>(folders));
    SAME(folders->folders().rows(), std::size_t{4});
    SAME(folders->folders().line(*folders->tree().current).where, Path{"/home"});

    scene.wait(1s);
    scene.click(named);
    scene.click(named);
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(folders->folders().rows(), std::size_t{6});

    scene.press(Key{Code::down});
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    SAME(shown.layers->top(), static_cast<tal::Window*>(form));
    SAME(*form->field().text, std::string{"/home/A"});

    scene.press(Key{Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(pile(screen, 2), std::vector<std::string>{"A"});
    SAME(space.active(), space.panes()[1]);

    const auto close_and_part = [&scene, &space] {
        scene.press(Key{U'w', Mods{.alt = true}});
        scene.wait(0ms);
        SAME(space.panes().size(), std::size_t{1});
        space.lay("cols2");
        (void)space.focus(2);
        scene.wait(0ms);
    };

    close_and_part();
    scene.click({column_of(scene, 1, "2═ + ") + 3, 1});
    QUIETED(desk.loop);

    SAME(pile(screen, 2), std::vector<std::string>{"home"});

    close_and_part();
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    form = dynamic_cast<twa::OpenForm*>(shown.layers->top());

    OUGHT(form != nullptr);
    SAME(*form->field().text, std::string{"/home"});

    for (const auto& [typed, found] : {std::pair<const char*, const char*>{"", ""}, {"/home/Z", "/home"}}) {
        form->field().text = std::string{typed};
        form->field().focus();
        scene.press(Key{Code::enter});
        QUIETED(desk.loop);
        scene.wait(1s);

        const int button = row_with(scene, twa::said::forms::browse());

        scene.click({column_of(scene, button, twa::said::forms::browse()) + 1, button});
        QUIETED(desk.loop);
        scene.wait(0ms);
        folders = dynamic_cast<twa::BrowseForm*>(shown.layers->top());

        OUGHT(folders != nullptr);
        SAME(folders->folders().line(*folders->tree().current).where, Path{found});

        scene.press(Key{Code::escape});
        scene.wait(0ms);

        SAME(shown.layers->top(), static_cast<tal::Window*>(form));
    }

    form->field().text = std::string{"/home/f.txt"};
    form->field().focus();
    scene.press(Key{Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(*form->note().text, twa::said::forms::no_folder("/home/f.txt"));
    OUGHT(pile(screen, 2).empty());

    const int button = row_with(scene, twa::said::forms::browse());

    scene.wait(1s);
    scene.click({column_of(scene, button, twa::said::forms::browse()) + 1, button});
    QUIETED(desk.loop);
    scene.press(Key{Code::home});
    scene.wait(0ms);

    int computers = 0;

    for (int y = 0; y < 30; ++y) computers += scene.row(y).find(twa::said::folder::computer()) != std::string::npos ? 1 : 0;

    SAME(computers, 2);

    scene.press(Key{Code::enter});
    scene.wait(0ms);

    SAME(*form->field().text, twa::said::folder::computer());

    form->field().focus();
    scene.press(Key{Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(pile(screen, 2), std::vector<std::string>{twa::said::folder::computer()});
    OUGHT(dynamic_cast<twa::FolderCard&>(*space.panes()[1]->card()).computer());

    scene.press(Key{U'n', Mods{.ctrl = true}});
    scene.press(Key{Code::remove});
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());
    OUGHT(screen.operations().all().empty());

    scene.press(Key{U'w', Mods{.alt = true}});
    scene.wait(0ms);

    SAME(space.panes().size(), std::size_t{1});

    // The only pane stays, empty, and remembers its folder.
    scene.press(Key{U'w', Mods{.alt = true}});
    scene.wait(0ms);

    OUGHT(pile(screen, 1).empty());
    SAME(space.last_folder(*space.panes()[0]), std::optional<Path>{Path{"/home"}});
}

// The tree of the folders stands under this computer, which marks the pane that shows it; a folder
// inside a volume that lies inside another one opens through the inner volume.
TRIAL("FolderTree: this computer over the volumes, the inner volume leading") {
    Desk desk;

    desk.make_folder("/media/stick/in");
    desk.slow->added.push_back(tal::fs::Volume{Path{"/media/stick"}, "", "Stick", "fat", false, true, 1000, 250});

    auto tree = std::make_shared<twa::FolderTree>(tal::Port<tal::fs::Files>{desk.slow}, std::vector<twa::PaneFolder>{twa::PaneFolder{Path{}, 2}});

    tal::wait(desk.loop, tree->rebuild());

    SAME(tree->rows(), std::size_t{4});
    OUGHT(tree->line(1).where == Path{"/media/stick"});
    OUGHT(tree->line(3).place.has_value() && tree->line(3).place->kind == twa::Place::Kind::heading);
    SAME(tree->entry(3, 0).text, twa::said::folder::network());
    OUGHT(tree->panes_at(3).empty());
    SAME(tree->panes_at(0), std::vector<std::size_t>{2});
    OUGHT(tree->panes_at(1).empty());

    const std::optional<std::size_t> row = tal::wait(desk.loop, tree->reveal(Path{"/media/stick/in"}));

    OUGHT(row.has_value());
    OUGHT(tree->line(*row).where == Path{"/media/stick/in"});
    SAME(tree->depth(*row), 2);
    SAME(tal::wait(desk.loop, tree->reveal(Path{})), std::optional<std::size_t>{0});
}
