#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "screen.hpp"

// What twa brings back at the start, as the options say: the layout with all its cards, with its
// folder cards only, or one pane with the home folder; and the orders and columns chosen by hand
// in folders, kept with the state and taken on by the cards that show those folders again.

namespace {

using namespace std::chrono_literals;
using tal::Path;
using tal::testing::Scene;
using twa::Columns;
using twa::FolderCard;
using twa::Order;
using twa::Sorting;
using twa::trial::Desk;

// A screen over the disk of `desk`, home at /home, out of the state `layout` with the settings
// `settings`, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::optional<std::string> layout, std::string_view settings) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::move(layout), twa::trial::settings_of(desk, settings));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The kinds of the cards of the pane `pane`, in order.
    [[nodiscard]] std::vector<std::string> kinds(std::size_t pane) const {
        std::vector<std::string> made;

        for (const std::shared_ptr<twa::Card>& one : screen->workspace().panes().at(pane)->cards()) made.push_back(one->kind());

        return made;
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
};

// A state of two panes: the first with folder /home/A and the options, the second with the queue
// alone.
constexpr std::string_view kept_state = R"({"version": 1, "layout": "cols2", "active": 1,
    "panes": [{"cards": [{"kind": "folder", "path": "/home/A"}, {"kind": "options", "part": "keys"}], "shown": 1}, {"cards": [{"kind": "queue"}], "shown": 0}]})";

}

// All the cards come back by default; with "folders" only the folder cards do, a pane left with
// none showing the home folder; with "none" one pane shows the home folder.
TRIAL("Restoring: the layout with its cards, with its folders only, or nothing") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    desk.make_folder("/home/A");

    {
        Shown shown{desk, scene, std::string{kept_state}, "{}"};

        SAME(shown.kinds(0), (std::vector<std::string>{"folder", "options"}));
        SAME(shown.kinds(1), (std::vector<std::string>{"queue"}));
    }

    {
        Shown shown{desk, scene, std::string{kept_state}, R"({"cards": {"restored": "folders"}})"};

        SAME(shown.screen->workspace().panes().size(), std::size_t{2});
        SAME(shown.kinds(0), (std::vector<std::string>{"folder"}));
        SAME(shown.kinds(1), (std::vector<std::string>{"folder"}));
        OUGHT(dynamic_cast<FolderCard&>(*shown.screen->workspace().panes()[0]->card()).folder().same(Path{"/home/A"}));
        OUGHT(dynamic_cast<FolderCard&>(*shown.screen->workspace().panes()[1]->card()).folder().same(Path{"/home"}));
    }

    Shown shown{desk, scene, std::string{kept_state}, R"({"cards": {"restored": "none"}})"};

    SAME(shown.screen->workspace().panes().size(), std::size_t{1});
    SAME(shown.kinds(0), (std::vector<std::string>{"folder"}));
    OUGHT(dynamic_cast<FolderCard&>(*shown.screen->workspace().active()->card()).folder().same(Path{"/home"}));
}

// An order chosen by hand in a folder is kept for it: the card takes it on whenever it shows that
// folder again, another card too, and so does a card of the next start out of the state, where the
// folders and their orders are kept; a folder without one keeps the order the card has. Columns
// chosen for a folder are kept the same way, the other folders keeping the options' columns; given
// back to the options, a folder with no order of its own is forgotten.
TRIAL("Restoring: the orders and columns chosen in folders, kept with the state") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    desk.make_folder("/home/A");
    desk.make_folder("/home/B");
    desk.write_file("/home/A/small.txt", "s");
    desk.write_file("/home/A/large.txt", std::string(100, 'l'));

    std::optional<std::string> state;

    {
        Shown shown{desk, scene, std::nullopt, "{}"};
        auto& card = dynamic_cast<FolderCard&>(*shown.screen->workspace().active()->card());

        card.go(Path{"/home/A"});
        QUIETED(desk.loop);
        card.sort(Sorting{Order::size, true});
        card.go(Path{"/home/B"});
        QUIETED(desk.loop);

        OUGHT(card.sorting() == (Sorting{Order::size, true}));

        card.sort(Sorting{Order::name, false});
        card.go(Path{"/home/A"});
        QUIETED(desk.loop);

        OUGHT(card.sorting() == (Sorting{Order::size, true}));
        SAME(card.names(), (std::vector<std::string>{"..", "large.txt", "small.txt"}));

        card.set_columns(Columns{true, false, true, false});

        OUGHT(card.columned());
        OUGHT(card.columns() == (Columns{true, false, true, false}));

        shown.screen->commands().find("card-new")->run();
        QUIETED(desk.loop);

        auto& other = dynamic_cast<FolderCard&>(*shown.screen->workspace().active()->card());

        OUGHT(&other != &card && other.folder().same(Path{"/home/A"}));
        OUGHT(other.sorting() == (Sorting{Order::size, true}));

        state = shown.screen->layout();
    }

    OUGHT(state.has_value());

    const tal::json::Value record = tal::json::parsed(*state);
    const tal::json::Value* folders = record.find("folders");

    OUGHT(folders != nullptr && folders->size() == 2);
    SAME(folders->at(0).find("path")->string(), std::string{"/home/A"});
    SAME(folders->at(0).find("sort")->string(), std::string{"size"});
    SAME(tal::json::written(*folders->at(0).find("columns")), std::string{R"(["size","created"])"});
    OUGHT(folders->at(1).find("columns") == nullptr);

    Shown again{desk, scene, state, "{}"};
    auto& card = dynamic_cast<FolderCard&>(*again.screen->workspace().active()->card());

    card.go(Path{"/home/B"});
    QUIETED(desk.loop);

    OUGHT(card.sorting() == (Sorting{Order::name, false}));
    OUGHT(!card.columned());
    OUGHT(card.columns() == Columns{});

    card.go(Path{"/home/A"});
    QUIETED(desk.loop);

    OUGHT(card.sorting() == (Sorting{Order::size, true}));
    OUGHT(card.columns() == (Columns{true, false, true, false}));

    card.set_columns(std::nullopt);

    OUGHT(!card.columned());
    OUGHT(card.sorting() == (Sorting{Order::size, true}));

    twa::Habits many;

    for (int at = 0; at < 205; ++at) many.keep(Path{"/f" + std::to_string(at)}, Sorting{Order::size, false});

    SAME(many.count(), twa::Habits::most);
    OUGHT(many.sorting(Path{"/f204"}).has_value());
    OUGHT(!many.sorting(Path{"/f0"}).has_value());

    many.keep(Path{"/c"}, Columns{false, false, false, true});

    OUGHT(many.columns(Path{"/c"}) == (Columns{false, false, false, true}));
    OUGHT(!many.sorting(Path{"/c"}).has_value());
    OUGHT(!many.sorting(Path{"/f5"}).has_value());

    many.keep(Path{"/c"}, std::nullopt);

    OUGHT(!many.columns(Path{"/c"}).has_value());
    SAME(many.count(), twa::Habits::most - 1);

    twa::Habits read;

    read.read(tal::json::parsed(R"([{"path": "/x", "sort": "modified", "down": true}, {"sort": "size"}, 3, {"path": "/y", "columns": ["attributes", "colour", 4]}, {"path": "/z"}])"));

    SAME(read.count(), std::size_t{2});
    OUGHT(read.sorting(Path{"/x"}) == (Sorting{Order::modified, true}));
    OUGHT(!read.columns(Path{"/x"}).has_value());
    OUGHT(read.columns(Path{"/y"}) == (Columns{false, false, false, true}));
    OUGHT(!read.sorting(Path{"/y"}).has_value());
}
