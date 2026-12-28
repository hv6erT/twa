#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/menu.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/settings.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "about.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "mainmenu.hpp"
#include "said.hpp"
#include "screen.hpp"

// The main menu on the top bar, the keys of the settings given out to the commands and the
// switches of the filter, and the files a newer twa wrote, read but left as they are.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Screen;
using twa::trial::Desk;

// A screen over the disk of `desk`, home at /home, of `layout` and `settings` (none for the
// first time), shown on `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::optional<std::string> layout = std::nullopt, std::shared_ptr<tal::Settings> settings = nullptr) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                          tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::move(layout), std::move(settings));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card of the first pane.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[0]->card()); }

    // The position of the main menu for the command `id`.
    [[nodiscard]] tal::Action& at(std::string_view id) const { return *screen->menu().position(id); }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;
};

// Settles the loop of `desk` and then the scene.
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
}

// Opens the main menu with F10 and closes it with Esc, so that its positions show things as they
// stand.
void refresh_menu(Desk& desk, Scene& scene) {
    scene.press(Key{Code::f10});
    settle(desk, scene);
    scene.press(Key{Code::escape});
    settle(desk, scene);
}

// Whether the letter of `one` stands in its text, in either case.
bool lettered(const tal::Action& one) {
    if (!one.letter()) return false;

    const std::string text = tal::text::lowered(one.text());
    std::string letter;

    tal::text::append_utf8(letter, tal::text::lowered(*one.letter()));

    return text.find(letter) != std::string::npos;
}

}

// The bar on top: F10, then the titles File, Edit, View, Library, Tools and Help in order (Go and
// Window are submenus of View), with "⊞ Layout" still at the right end. F10 opens the first menu
// and Esc closes it. Every position has a letter of its text no other position of its menu has, and
// the key of its command, which no other command has built in; a letter runs its command. File has
// one position of the properties, the rest of them being in the card. Positions follow things as
// they stand each time the menu opens: "Open" only on an entry, "Open with" only on a file, Back
// only with a way back (its command, and so the palette and its key, too), Paste on any folder, as
// another program may have handed files; Help waits for twa to have it, the list of keys is there;
// the sorting of the card is checked with its way, the columns of a library and those not shown do
// not sort, Ctrl+F3 goes to the next column and Ctrl+F4 the other way; the active pane among the
// panes there are. A
// press on a title opens its menu as things stand too. About opens the card of the program, which
// tells twa's version. View holds Go and Window, Window holds the panes. A key the command takes
// later shows on its position.
TRIAL("Main menu: F10 opens it, letters and keys of the commands, positions as things stand") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.make_folder("/home/B");
    desk.write_file("/home/a.txt", "a");
    desk.write_file("/home/c.txt", "cc");

    Shown shown{desk, scene};
    const std::string top = scene.row(0);
    std::size_t last = 0;

    OUGHT(top.starts_with(" F10 "));

    for (const std::string& title : {twa::said::mainmenu::file(), twa::said::mainmenu::edit(), twa::said::mainmenu::view(), twa::said::mainmenu::library(),
                                     twa::said::mainmenu::tools(), twa::said::mainmenu::help()}) {
        const std::size_t at = top.find(" " + title + " ");

        OUGHT(at != std::string::npos && at > last);
        last = at;
    }

    OUGHT(top.find(twa::said::top::layout()) > last);
    OUGHT(top.find(" " + twa::said::mainmenu::go() + " ") == std::string::npos);
    OUGHT(top.find(" " + twa::said::mainmenu::window() + " ") == std::string::npos);

    scene.press(Key{Code::f10});
    settle(desk, scene);

    OUGHT(shown.screen->menubar().opened());

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(!shown.screen->menubar().opened());

    const std::vector<std::string> file{"open", "open-in", "open-with", "preview", "properties", "folder-new", "rename", "copy-to", "move-to", "trash", "erase", "quit"};
    std::set<std::u32string> letters;

    for (const std::string& id : file) {
        const tal::Action& one = shown.at(id);

        OUGHT(lettered(one));
        letters.insert(std::u32string(1, tal::text::lowered(one.letter().value_or(0))));
        SAME(one.key(), shown.screen->commands().find(id)->key());
        SAME(one.text(), shown.screen->commands().find(id)->text());
    }

    SAME(letters.size(), file.size());

    for (const std::string_view id : {"properties-check", "properties-musicbrainz", "properties-report", "properties-compare"}) OUGHT(shown.screen->menu().position(id) == nullptr);

    OUGHT(shown.screen->menu().position("queue") != nullptr);
    OUGHT(shown.screen->menu().position("queue-clear") == nullptr);

    const std::vector<std::shared_ptr<tal::Action>> all = shown.screen->commands().all();

    for (std::size_t one = 0; one < all.size(); ++one)
        for (std::size_t other = one + 1; other < all.size(); ++other) OUGHT(!all[one]->key() || !all[other]->key() || !tal::alike(*all[one]->key(), *all[other]->key()));


    shown.folder().set_cursor(0);
    refresh_menu(desk, scene);

    OUGHT(!shown.at("open").enabled());

    shown.folder().point("B");
    refresh_menu(desk, scene);

    OUGHT(!shown.at("open-with").enabled());
    OUGHT(shown.at("open").enabled());
    OUGHT(!shown.at("folder-back").enabled());
    OUGHT(!shown.screen->commands().find("folder-back")->enabled());
    OUGHT(shown.at("paste").enabled());
    OUGHT(!shown.at("help").enabled());
    OUGHT(shown.at("keys").enabled());
    SAME(shown.at("sort-name").checked(), std::optional<bool>{true});
    SAME(shown.at("sort-size").checked(), std::optional<bool>{false});
    OUGHT(shown.at("sort-name").text().ends_with(" ↑"));
    SAME(shown.at("pane-1").checked(), std::optional<bool>{true});
    OUGHT(!shown.at("pane-2").enabled());

    shown.folder().point("a.txt");
    refresh_menu(desk, scene);

    OUGHT(shown.at("open-with").enabled());

    shown.at("sort-size").run();
    settle(desk, scene);
    refresh_menu(desk, scene);

    OUGHT(shown.folder().sorting().by == twa::Order::size);
    SAME(shown.at("sort-name").checked(), std::optional<bool>{false});
    SAME(shown.at("sort-size").checked(), std::optional<bool>{true});
    SAME(shown.at("sort-name").text(), shown.screen->commands().find("sort-name")->text());

    shown.at("sort-size").run();
    settle(desk, scene);
    refresh_menu(desk, scene);

    OUGHT(shown.at("sort-size").text().ends_with(" ↓"));
    OUGHT(!shown.at("sort-title").enabled());
    OUGHT(!shown.at("sort-created").enabled());
    OUGHT(shown.at("sort-next").enabled());

    shown.at("sort-next").run();
    settle(desk, scene);

    OUGHT(shown.folder().sorting() == (twa::Sorting{twa::Order::modified, false}));

    shown.at("sort-reverse").run();
    settle(desk, scene);

    OUGHT(shown.folder().sorting() == (twa::Sorting{twa::Order::modified, true}));
    OUGHT(shown.screen->commands().find("sort-next")->key() == (tal::Key{tal::Code::f3, tal::Mods{.ctrl = true}}));

    shown.folder().point("B");
    scene.click(scene.where(twa::said::mainmenu::view()).value_or(tal::Spot{}));
    settle(desk, scene);

    OUGHT(shown.screen->menubar().opened());
    OUGHT(!shown.at("open-with").enabled());

    scene.click(scene.where(twa::said::mainmenu::window()).value_or(tal::Spot{}));
    settle(desk, scene);

    OUGHT(scene.where(shown.screen->commands().find("card-new")->text()).has_value());

    scene.click(scene.where(twa::said::mainmenu::pane()).value_or(tal::Spot{}));
    settle(desk, scene);

    OUGHT(scene.where(shown.screen->commands().find("pane-2")->text()).has_value());

    scene.press(Key{Code::escape});
    scene.press(Key{Code::escape});
    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(!shown.screen->menubar().opened());
    scene.press(Key{Code::enter});
    settle(desk, scene);
    refresh_menu(desk, scene);

    OUGHT(shown.at("folder-back").enabled());

    scene.press(Key{Code::f10});
    settle(desk, scene);
    scene.press(Key{*shown.at("folder-new").letter()});
    settle(desk, scene);

    OUGHT(!shown.screen->menubar().opened());
    OUGHT(dynamic_cast<tal::Field*>(shown.screen->document()->focused()) != nullptr && shown.screen->document()->focused()->has_class("editor"));

    scene.press(Key{Code::escape});
    settle(desk, scene);
    shown.at("about").run();
    settle(desk, scene);

    OUGHT(dynamic_cast<twa::AboutCard*>(shown.screen->workspace().active()->card()) != nullptr);
    OUGHT(scene.where(TWA_VERSION).has_value());

    shown.screen->commands().find("card-close")->run();
    settle(desk, scene);
    shown.screen->commands().find("copy-to")->set_key(Key::from_string("Ctrl+K"));

    SAME(shown.at("copy-to").key(), Key::from_string("Ctrl+K"));

    shown.screen->workspace().lay("cols2");
    settle(desk, scene);
    OUGHT(shown.screen->workspace().focus(2));
    refresh_menu(desk, scene);

    OUGHT(shown.at("pane-2").enabled());
    SAME(shown.at("pane-1").checked(), std::optional<bool>{false});
    SAME(shown.at("pane-2").checked(), std::optional<bool>{true});
}

// The menu by itself: a position for what twa does not have yet stays disabled and takes no check;
// one for a command is enabled while its command is, and takes a check.
TRIAL("Main menu: a coming position stays disabled") {
    Scene scene{{.screen = {80, 20}}};
    tal::MenuBar bar;
    twa::Commands commands;

    const std::shared_ptr<tal::Action> open = commands.add("open", "Open");

    twa::MainMenu menu{bar, commands};

    menu.check("help", true);

    OUGHT(!menu.position("help")->enabled());
    OUGHT(!menu.position("help")->checked().has_value());
    OUGHT(menu.position("open")->enabled());

    open->enable(false);
    menu.check("open", true, "*");

    OUGHT(!menu.position("open")->enabled());
    SAME(menu.position("open")->checked(), std::optional<bool>{true});
    SAME(menu.position("open")->text(), std::string{"Open *"});
    OUGHT(menu.position("nothing") == nullptr);
}

// Keys of the settings go to their commands, the main menu showing them; none leaves a command
// without a key; one that does not read as a key, and one another command has, give way to the
// built-in key, and the start says which. The switches of the filter take theirs among themselves,
// apart from the commands' keys; the pointer over a switch switches nothing.
TRIAL("Main menu: the keys of the settings, given out and checked") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.write_file("/home/raport.txt", "r");
    desk.write_file("/home/Rachunek.pdf", "r");

    const std::shared_ptr<tal::Settings> settings = twa::trial::settings_of(desk, R"({"keys": {"copy-to": "Ctrl+K", "undo": "Alt+C", "rename": "zz",
        "move-to": "Alt+T", "menu": "", "filter-cased": "Alt+K", "filter-mask": "Alt+R", "filter-folders": "qq"}})");
    Shown shown{desk, scene, std::nullopt, settings};
    const twa::Commands& commands = shown.screen->commands();

    SAME(commands.find("copy-to")->key(), Key::from_string("Ctrl+K"));
    SAME(shown.at("copy-to").key(), Key::from_string("Ctrl+K"));
    SAME(commands.find("undo")->key(), Key::from_string("Alt+C"));
    SAME(commands.find("rename")->key(), std::optional<Key>{Key{Code::f2}});
    SAME(commands.find("move-to")->key(), Key::from_string("Alt+M"));
    OUGHT(!commands.find("menu")->key().has_value());
    OUGHT(!scene.row(0).starts_with(" F10"));
    OUGHT(dynamic_cast<tal::Message*>(shown.layers->top()) != nullptr);
    SAME(shown.screen->notices(),
         std::vector<std::string>{twa::said::settings::keys(twa::said::settings::flawed("rename", "zz") + ", " + twa::said::settings::flawed("filter-folders", "qq") + ", " +
                                                             twa::said::settings::taken("move-to", "card-new", "Alt+T") + ", " +
                                                             twa::said::settings::taken("filter-mask", "filter-pattern", "Alt+R"))});

    scene.press(Key{Code::enter});
    settle(desk, scene);
    scene.press(Key{Code::f10});
    settle(desk, scene);

    OUGHT(!shown.screen->menubar().opened());
    OUGHT(twa::trial::keep_settings(desk, *settings).find("zz") == std::string::npos);

    shown.screen->options().set_filtering(twa::Filtering{twa::Matching::pattern});

    SAME(commands.find("move-to")->key(), Key::from_string("Alt+M"));

    scene.press(Key{U'f', Mods{.ctrl = true}});
    scene.type("r");
    settle(desk, scene);

    twa::FolderView& view = dynamic_cast<twa::FolderView&>(*shown.screen->workspace().panes()[0]->view());

    scene.press(Key{U'k', Mods{.alt = true}});
    settle(desk, scene);

    OUGHT(view.switches()[2]->has_class("on"));

    scene.press(Key{U'c', Mods{.alt = true}});
    scene.press(Key{U'm', Mods{.alt = true}});
    settle(desk, scene);

    OUGHT(view.switches()[2]->has_class("on"));
    OUGHT(view.switches()[0]->has_class("on"));
    SAME(shown.folder().names(), (std::vector<std::string>{".."}));

    scene.press(Key{U'f', Mods{.alt = true}});
    scene.point(scene.where("▤").value_or(tal::Spot{}));
    settle(desk, scene);

    OUGHT(view.switches()[5]->has_class("on"));
}

// Files a newer twa wrote: settings of a higher version are read, said at the start and not
// written over; a layout of a higher version is shown, said and not kept; one of this version is
// kept with its version; a journal of a higher version is said at the start too.
TRIAL("Main menu: settings and a layout of a newer twa are read and left as they are") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.make_folder("/home/A");

    const std::string newer = R"({"version": 9, "layouts": {"hidden": ["one"]}, "later": {"x": "y"}})";
    const std::shared_ptr<tal::Settings> settings = twa::trial::settings_of(desk, newer);

    {
        Shown shown{desk, scene, std::string{R"({"version": 9, "layout": "one", "panes": [{"cards": [{"kind": "folder", "path": "/home/A"}], "shown": 0}], "x": 1})"}, settings};

        OUGHT(settings->newer());
        SAME(shown.screen->options().offered().front(), std::string{"cols2"});
        SAME(shown.folder().folder(), Path{"/home/A"});
        OUGHT(!shown.screen->layout().has_value());
        SAME(shown.screen->notices(), (std::vector<std::string>{twa::said::settings::newer(), twa::said::layout::newer()}));
        OUGHT(dynamic_cast<tal::Message*>(shown.layers->top()) != nullptr);

        bool refused = false;

        try {
            (void)twa::trial::keep_settings(desk, *settings);
        } catch (const tal::Trouble&) {
            refused = true;
        }

        OUGHT(refused);
    }

    {
        Shown shown{desk, scene, std::string{R"({"version": 1, "layout": "one", "panes": [{"cards": [{"kind": "folder", "path": "/home/A"}], "shown": 0}]})"}};

        OUGHT(shown.layers->top() == shown.screen.get());
        OUGHT(shown.screen->layout().has_value() && shown.screen->layout()->find(R"("version": 2)") != std::string::npos);
    }

    tal::Document document{scene.time()};
    tal::Layers& layers = document.children().add<tal::Layers>();
    auto screen = std::make_shared<Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                           tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});

    OUGHT(screen->journal().read(R"({"version": 2, "records": []})"));

    (void)layers.open(screen);
    scene.show(document);
    screen->begin();
    settle(desk, scene);

    OUGHT(screen->notices().empty());
    OUGHT(dynamic_cast<tal::Message*>(layers.top()) != nullptr);
    OUGHT(scene.where(twa::said::journal_newer().substr(0, 40)).has_value());
}

// The letters of a menu: each position the first letter of its text free above it; a position
// whose letters are all taken gets one by the positions above giving theirs up for others of their
// own, the lowest first; none when no chain frees one.
TRIAL("Letters: the first free one, a chain giving one up, none without such a chain") {
    using Letters = std::vector<std::optional<char32_t>>;

    SAME(twa::lettered({"Open", "Open in", "Erase"}), (Letters{U'O', U'p', U'E'}));
    SAME(twa::lettered({"ab", "bc", "a"}), (Letters{U'b', U'c', U'a'}));
    SAME(twa::lettered({"a", "A", "b"}), (Letters{U'a', std::nullopt, U'b'}));
}
