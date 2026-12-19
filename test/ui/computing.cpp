#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/task.hpp"
#include "tal/trouble.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "options.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "visits.hpp"
#include "workspace.hpp"

// This computer above its drives: the folders the system knows with its trash, the favourites and
// the folders visited most, each under its heading; the visits counted, their scores fading by the
// week, kept with the layout; a frequent folder forgotten, and the options of the group.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Path;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Visits;
using twa::trial::Desk;

// A screen over the disk of `desk`, home at /home, with the settings `settings`, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::optional<std::string_view> settings = std::nullopt, std::optional<std::string> layout = std::nullopt) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::move(layout), twa::trial::settings_of(desk, settings));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card of the active pane.
    [[nodiscard]] FolderCard& card() const { return dynamic_cast<FolderCard&>(*screen->workspace().active()->card()); }

    // The visits of the workspace.
    [[nodiscard]] Visits& visits() const { return screen->workspace().visits(); }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
};

// Settles the loop of `desk` and then the scene.
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
}

// The home of the trials: the desktop and the downloads the system knows (no documents), and the
// folders Filmy, Projekty and Stare.
void furnish(Desk& desk) {
    desk.make_folder("/home/Desktop");
    desk.make_folder("/home/Downloads");
    desk.make_folder("/home/Filmy");
    desk.make_folder("/home/Projekty");
    desk.make_folder("/home/Stare");
}

// `folder` visited `many` times now in `visits`.
void visit(Visits& visits, std::string_view folder, int many) {
    for (int one = 0; one < many; ++one) visits.visit(Path{folder}, std::chrono::system_clock::now());
}

// Whether something stands at `where` on the disk of `desk`.
bool there(Desk& desk, std::string_view where) {
    return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value();
}

// What this computer shows of the drives and the network, after its folders.
std::vector<std::string> drives() { return {twa::said::folder::drives(), "/", twa::said::folder::network(), twa::said::folder::place_add()}; }

// `first` followed by the drives and the network.
std::vector<std::string> then_drives(std::vector<std::string> first) {
    for (std::string& one : drives()) first.push_back(std::move(one));

    return first;
}

}

// W8q. A visit counts one, its score halving every week after: a folder visited three times a
// week ago stands below one visited twice now, and above one visited once. The most visited come
// first, as many as asked, but those set apart. Two hundred at most are kept, the one with the
// lowest score now going; one forgotten scores nothing. The visits are written and read back the
// same (to the millisecond, so two in one second keep their order; older settings by the second),
// those that cannot be read left out.
TRIAL("Visits: a score halved each week, the most visited first, two hundred at most, kept") {
    const Visits::Time now{std::chrono::seconds{1'800'000'000}};
    Visits visits;

    for (int one = 0; one < 3; ++one) visits.visit(Path{"/a"}, now - Visits::half);

    visits.visit(Path{"/b"}, now);
    visits.visit(Path{"/b"}, now);
    visits.visit(Path{"/c"}, now);

    SAME(visits.score(Path{"/a"}, now - Visits::half), 3.0);
    SAME(visits.score(Path{"/a"}, now), 1.5);
    SAME(visits.score(Path{"/a"}, now + Visits::half), 0.75);
    SAME(visits.score(Path{"/a"}, now - 2 * Visits::half), 3.0);
    SAME(visits.score(Path{"/b"}, now), 2.0);
    SAME(visits.score(Path{"/x"}, now), 0.0);
    SAME(visits.top(6, now, {}), (std::vector<Path>{Path{"/b"}, Path{"/a"}, Path{"/c"}}));
    SAME(visits.top(2, now, {}), (std::vector<Path>{Path{"/b"}, Path{"/a"}}));
    SAME(visits.top(6, now, {Path{"/b"}}), (std::vector<Path>{Path{"/a"}, Path{"/c"}}));

    visits.visit(Path{"/a"}, now);

    SAME(visits.score(Path{"/a"}, now), 2.5);
    SAME(visits.top(1, now, {}), (std::vector<Path>{Path{"/a"}}));

    Visits again;

    again.read(visits.saved());

    SAME(again.count(), std::size_t{3});
    SAME(again.top(6, now, {}), visits.top(6, now, {}));
    SAME(again.score(Path{"/a"}, now), 2.5);

    again.read(tal::json::parsed(R"([{"path": "/d", "score": 2, "at": 1800000000}, {"path": "/e", "score": -1, "at": 1800000000},
                                     {"path": "/f", "score": 1}, {"score": 1, "at": 1800000000}, 7])"));

    SAME(again.top(6, now, {}), (std::vector<Path>{Path{"/d"}}));

    Visits quick;

    quick.visit(Path{"/p"}, now + std::chrono::milliseconds{100});
    quick.visit(Path{"/q"}, now + std::chrono::milliseconds{700});
    again.read(quick.saved());

    SAME(again.top(6, now + std::chrono::seconds{1}, {}), (std::vector<Path>{Path{"/q"}, Path{"/p"}}));

    visits.forget(Path{"/a"});

    SAME(visits.score(Path{"/a"}, now), 0.0);
    SAME(visits.count(), std::size_t{2});

    Visits many;

    many.visit(Path{"/f0"}, now);
    many.visit(Path{"/f0"}, now);

    for (int one = 1; one <= 200; ++one) many.visit(Path{"/f" + std::to_string(one)}, now + std::chrono::minutes{one});

    SAME(many.count(), Visits::most);
    SAME(many.score(Path{"/f1"}, now), 0.0);
    OUGHT(many.score(Path{"/f0"}, now) > 1.9);
    OUGHT(many.score(Path{"/f200"}, now + 200min) == 1.0);

    many.clear();

    SAME(many.count(), std::size_t{0});
}

// W8q. This computer shows first the folders the system knows that are there (the documents are
// not), the favourites, the folders visited most (none of those above, nor a drive), each under
// its heading, then the drives and the network; the cursor starts on the first folder. The rows
// carry their signs; the foot counts the favourites, the frequent folders and the drives. Enter
// goes into a folder, counting a visit; the folder read again does not count, nor does this
// computer or the root of a drive, but a folder gone up into does. The visits are kept with the
// layout to the millisecond, and a screen begun on it shows them: of two visited once, the one
// visited last first.
TRIAL("This computer: the system's folders, the favourites and the frequent ones, visits counted") {
    std::optional<std::string> layout;

    {
        Desk desk;
        Scene scene{{.screen = {120, 30}}};

        furnish(desk);

        Shown shown{desk, scene};
        FolderCard& card = shown.card();

        shown.screen->options().set_favourites({Path{"/home/Filmy"}});
        shown.visits().clear();
        visit(shown.visits(), "/home/Projekty", 3);
        visit(shown.visits(), "/home/Stare", 1);
        visit(shown.visits(), "/home/Downloads", 5);
        visit(shown.visits(), "/home/Filmy", 2);
        visit(shown.visits(), "/", 2);
        card.go(Path{});
        settle(desk, scene);

        OUGHT(card.computer());
        SAME(card.names(), then_drives({twa::said::computer::folders(), "/home/Desktop", "/home/Downloads", twa::trash_place().text(), twa::said::computer::favourites(), "/home/Filmy",
                                        twa::said::computer::frequent(), "/home/Projekty", "/home/Stare"}));
        SAME(card.cursor(), std::size_t{1});
        SAME(card.sign_at(0), std::optional<std::string>{});
        SAME(card.sign_at(1), std::optional<std::string>{"desktop"});
        SAME(card.sign_at(2), std::optional<std::string>{"downloads"});
        SAME(card.sign_at(3), std::optional<std::string>{"trash"});
        SAME(card.sign_at(5), std::optional<std::string>{"folder"});
        SAME(card.sign_at(7), std::optional<std::string>{"folder"});
        SAME(card.sign_at(10), std::optional<std::string>{"drive"});
        SAME(card.sign_at(12), std::optional<std::string>{"add"});
        SAME(card.placed(twa::Place::Kind::frequent), std::size_t{2});
        OUGHT(card.current().has_value() && card.current()->where.same(Path{"/home/Desktop"}));

        const std::optional<tal::Spot> desktop = scene.where(twa::said::computer::desktop());

        OUGHT(desktop.has_value() && scene.row(desktop->y).find("/home/Desktop") != std::string::npos);
        OUGHT(scene.where(twa::said::computer::favourites_count(1, "1") + " · " + twa::said::computer::frequent_count(2, "2") + " · " + twa::said::folder::volumes(1, "1")).has_value());

        card.point("/home/Projekty");
        scene.press(Key{Code::enter});
        settle(desk, scene);

        OUGHT(card.folder().same(Path{"/home/Projekty"}));
        OUGHT(shown.visits().score(Path{"/home/Projekty"}, std::chrono::system_clock::now()) > 3.9);

        const double before = shown.visits().score(Path{"/home/Projekty"}, std::chrono::system_clock::now());

        card.refresh();
        settle(desk, scene);

        OUGHT(shown.visits().score(Path{"/home/Projekty"}, std::chrono::system_clock::now()) <= before);
        SAME(shown.visits().score(Path{"/home"}, std::chrono::system_clock::now()), 0.0);

        card.up();
        settle(desk, scene);

        OUGHT(card.folder().same(Path{"/home"}));
        OUGHT(shown.visits().score(Path{"/home"}, std::chrono::system_clock::now()) > 0.9);

        card.up();
        settle(desk, scene);
        card.up();
        settle(desk, scene);

        OUGHT(card.computer());
        OUGHT(shown.visits().score(Path{"/"}, std::chrono::system_clock::now()) < 2.01);
        SAME(shown.visits().count(), std::size_t{6});

        layout = shown.screen->layout();
    }

    Desk other;
    Scene again{{.screen = {120, 30}}};

    furnish(other);

    Shown later{other, again, std::nullopt, std::move(layout)};

    settle(other, again);

    OUGHT(later.card().computer());

    SAME(later.visits().count(), std::size_t{6});
    SAME(later.card().names(), then_drives({twa::said::computer::folders(), "/home/Desktop", "/home/Downloads", twa::trash_place().text(), twa::said::computer::frequent(), "/home/Projekty",
                                            "/home/Filmy", "/home", "/home/Stare"}));
}

// W8q. The options leave the system's folders out, give fewer frequent folders, and none: a group
// with nothing shows no heading. "Clear the frequent folders" forgets every visit.
TRIAL("This computer: its options, the system's folders and the frequent ones, cleared") {
    Desk desk;
    Scene scene{{.screen = {120, 50}}};

    furnish(desk);

    Shown shown{desk, scene, R"({"cards": {"system_folders": false, "frequent_count": 1}})"};
    FolderCard& card = shown.card();
    twa::Options& options = shown.screen->options();

    shown.visits().clear();
    visit(shown.visits(), "/home/Projekty", 3);
    visit(shown.visits(), "/home/Stare", 1);
    card.go(Path{});
    settle(desk, scene);

    SAME(card.names(), then_drives({twa::said::computer::frequent(), "/home/Projekty"}));
    SAME(card.cursor(), std::size_t{1});

    twa::Listing how = options.listing();

    how.system_folders = true;
    how.frequent_count = 6;
    options.set_listing(how);
    settle(desk, scene);

    SAME(card.names(), then_drives({twa::said::computer::folders(), "/home/Desktop", "/home/Downloads", twa::trash_place().text(), twa::said::computer::frequent(), "/home/Projekty", "/home/Stare"}));

    how.frequent = false;
    options.set_listing(how);
    settle(desk, scene);

    SAME(card.names(), then_drives({twa::said::computer::folders(), "/home/Desktop", "/home/Downloads", twa::trash_place().text()}));

    card.go(Path{"/home/Filmy"});
    settle(desk, scene);

    SAME(shown.visits().score(Path{"/home/Filmy"}, std::chrono::system_clock::now()), 0.0);

    how.frequent = true;
    options.set_listing(how);
    shown.screen->show_options(twa::OptionsPart::panes);
    settle(desk, scene);

    const std::optional<tal::Spot> clear = scene.where(twa::said::options::choices::frequent_clear());

    OUGHT(clear.has_value());
    OUGHT(shown.visits().count() > 0);

    if (clear) scene.click(*clear);

    settle(desk, scene);

    SAME(shown.visits().count(), std::size_t{0});

    const std::optional<tal::Spot> frequent = scene.where(twa::said::options::choices::frequent());

    OUGHT(frequent.has_value());

    if (frequent) scene.click(*frequent);

    settle(desk, scene);

    OUGHT(!options.listing().frequent);
}

// W8q. A frequent folder is forgotten from its menu (Forget) or with Del, staying on the disk and
// asking nothing; the menu of a place of this computer opens, opens in a pane or shows the
// properties, and copies. Del on a favourite or a folder of the system does nothing to the disk.
TRIAL("This computer: a frequent folder forgotten from its menu and with Del") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.card();

    shown.screen->options().set_favourites({Path{"/home/Filmy"}});
    shown.visits().clear();
    visit(shown.visits(), "/home/Projekty", 3);
    visit(shown.visits(), "/home/Stare", 1);
    card.go(Path{});
    settle(desk, scene);

    const std::optional<tal::Spot> projekty = scene.where("/home/Projekty");

    OUGHT(projekty.has_value());

    if (projekty) scene.click(*projekty, tal::MouseButton::right);

    settle(desk, scene);

    OUGHT(scene.where(twa::said::commands::open_in()).has_value());
    OUGHT(scene.where(twa::said::commands::properties()).has_value());

    const std::optional<tal::Spot> forget = scene.where(twa::said::computer::forget());

    OUGHT(forget.has_value());

    if (forget) scene.click(*forget);

    settle(desk, scene);

    SAME(card.names(), then_drives({twa::said::computer::folders(), "/home/Desktop", "/home/Downloads", twa::trash_place().text(), twa::said::computer::favourites(), "/home/Filmy",
                                    twa::said::computer::frequent(), "/home/Stare"}));
    SAME(shown.visits().score(Path{"/home/Projekty"}, std::chrono::system_clock::now()), 0.0);

    card.point("/home/Stare");
    scene.press(Key{Code::remove});
    settle(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(card.names(), then_drives({twa::said::computer::folders(), "/home/Desktop", "/home/Downloads", twa::trash_place().text(), twa::said::computer::favourites(), "/home/Filmy"}));

    card.point("/home/Filmy");
    scene.press(Key{Code::remove});
    settle(desk, scene);
    card.point("/home/Desktop");
    scene.press(Key{Code::remove});
    settle(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());

    for (std::string_view one : {"/home/Projekty", "/home/Stare", "/home/Filmy", "/home/Desktop"}) OUGHT(there(desk, one));

    SAME(card.names(), then_drives({twa::said::computer::folders(), "/home/Desktop", "/home/Downloads", twa::trash_place().text(), twa::said::computer::favourites(), "/home/Filmy"}));

    const std::optional<tal::Spot> desktop = scene.where("/home/Desktop");

    if (desktop) scene.click(*desktop, tal::MouseButton::right);

    settle(desk, scene);

    OUGHT(scene.where(twa::said::commands::open_in()).has_value());
    OUGHT(!scene.where(twa::said::computer::forget()).has_value());
}
