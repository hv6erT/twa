#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/share.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "going.hpp"
#include "options.hpp"
#include "optionsheet.hpp"
#include "journal.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "tree.hpp"

// The network in this computer: the shares the system is connected to or remembers and the places
// kept, a share reached with the login held or through the system's window, why one did not go
// and what to do then, a folder of a server that does not answer coming back by itself, and the
// window "Go to", which takes paths and addresses of shares and suggests what they go on to.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Path;
using tal::fs::Share;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Reaching;
using twa::trial::Desk;
using twa::trial::button_said;
using twa::trial::spot_of;

// A screen over the slow disk of `desk`, home at /home, out of the state `layout` and the settings
// `settings`, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::optional<std::string> layout = std::nullopt, std::optional<std::string_view> settings = std::nullopt) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.slow}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::move(layout), twa::trial::settings_of(desk, settings));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card of the active pane.
    [[nodiscard]] FolderCard& card() const { return dynamic_cast<FolderCard&>(*screen->workspace().active()->card()); }

    // The window "Go to" on top, or none.
    [[nodiscard]] twa::GoForm* going() const {
        twa::GoForm* found = nullptr;

        for (tal::Node& one : layers->children())
            if (auto* form = dynamic_cast<twa::GoForm*>(&one)) found = form;

        return found;
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
};

// Runs the answer `text` of the notice of `view`; whether there is one.
bool answer(const twa::FolderView& view, const std::string& text) {
    if (view.notice() == nullptr) return false;

    std::vector<tal::Node*> waiting{view.notice()};

    while (!waiting.empty()) {
        tal::Node* one = waiting.back();

        waiting.pop_back();

        if (auto* button = dynamic_cast<tal::Button*>(one); button != nullptr && button->action().text() == text) {
            button->action().run();

            return true;
        }

        for (tal::Node& child : one->children()) waiting.push_back(&child);
    }

    return false;
}

// Settles the loop of `desk` and then the scene.
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
}

// The row of `card` whose name is `name`, or the number of its rows.
std::size_t row_of(const FolderCard& card, const std::string& name) {
    const std::vector<std::string> names = card.names();
    std::size_t row = 0;

    while (row < names.size() && names[row] != name) ++row;

    return row;
}

// The disk of `desk` with the server "teka": its shares Biblioteka (connected) and Oczekujace
// (remembered, wanting a login), each a folder of the memory.
void add_server(Desk& desk) {
    desk.make_folder("/home/A");
    desk.make_folder("/net/teka/Biblioteka/Filmy");
    desk.make_folder("/net/teka/Oczekujace");
    desk.write_file("/net/teka/Oczekujace/nowy.mkv", "n");
    desk.slow->shared = {{"teka/biblioteka", "/net/teka/Biblioteka"}, {"teka/oczekujace", "/net/teka/Oczekujace"}};
    desk.slow->connected = {tal::fs::Connection{Share{"teka", "Biblioteka", "", ""}, true}, tal::fs::Connection{Share{"teka", "Oczekujace", "", ""}, false}};
    desk.slow->locked = {"teka/oczekujace"};
}

}

// This computer shows the drives, then the network: the shares connected and remembered, said so,
// and the row that adds a place. Enter on a share connected goes into it; on one that wants a
// login, the system's window is asked (as the options choose it) (the card saying so meanwhile) and
// the share gone into, kept among the places with the state. A login the system refuses says why,
// with "Try again", "Another login" (the window asked anew) and "Back", which leaves the card where
// it was.
TRIAL("Networking: the shares of this computer, reached with the login held or asked for") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    add_server(desk);

    Shown shown{desk, scene, std::nullopt, R"({"network": {"login": "system"}})"};
    FolderCard& card = shown.card();
    const std::string library = tal::fs::written(Share{"teka", "Biblioteka", "", ""});
    const std::string waiting = tal::fs::written(Share{"teka", "Oczekujace", "", ""});

    card.go(Path{});
    settle(desk, scene);

    const std::vector<std::string> names = card.names();

    SAME(names.front(), twa::said::computer::folders());
    SAME(row_of(card, twa::trash_place().text()), std::size_t{1});
    SAME(row_of(card, twa::said::folder::drives()), std::size_t{2});
    OUGHT(row_of(card, twa::said::folder::network()) < names.size());
    SAME(names.back(), twa::said::folder::place_add());
    OUGHT(row_of(card, library) + 1 == row_of(card, waiting));
    OUGHT(scene.where(twa::said::folder::connected()).has_value());
    OUGHT(scene.where(twa::said::folder::remembered()).has_value());
    OUGHT(scene.where(twa::said::folder::connects()).has_value());
    OUGHT(!card.marked(row_of(card, library)));

    card.pick(row_of(card, twa::said::folder::network()));
    settle(desk, scene);

    OUGHT(card.computer());

    card.pick(row_of(card, library));
    settle(desk, scene);

    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka"}));
    SAME(desk.slow->prompted, 0);

    card.go(Path{});
    settle(desk, scene);
    card.pick(row_of(card, waiting));
    settle(desk, scene);

    OUGHT(card.folder().same(Path{"/net/teka/Oczekujace"}));
    SAME(desk.slow->prompted, 1);
    SAME(card.names(), (std::vector<std::string>{"..", "nowy.mkv"}));

    const tal::json::Value record = tal::json::parsed(*shown.screen->layout());

    OUGHT(record.find("places") != nullptr && record.find("places")->size() == 2);

    card.go(Path{});
    settle(desk, scene);

    const std::vector<std::string> listed = card.names();

    SAME(std::count(listed.begin(), listed.end(), waiting), std::ptrdiff_t{1});

    desk.slow->locked = {"teka/biblioteka"};
    desk.slow->admits = false;
    card.go(Path{});
    settle(desk, scene);
    card.pick(row_of(card, library));
    settle(desk, scene);

    OUGHT(card.computer());
    OUGHT(card.reaching().stage == Reaching::Stage::failed && card.reaching().kind == tal::Kind::denied);
    OUGHT(scene.where(twa::said::network::unconnected(library)).has_value());
    OUGHT(scene.where(twa::said::network::denied()).has_value());

    auto& view = dynamic_cast<twa::FolderView&>(*shown.screen->workspace().active()->view());

    OUGHT(view.notice() != nullptr);
    SAME(shown.document.focused()->parent()->parent(), static_cast<tal::Node*>(view.notice()));

    OUGHT(answer(view, twa::said::network::relogin()));
    settle(desk, scene);

    SAME(desk.slow->prompted_again, 1);
    OUGHT(card.reaching().stage == Reaching::Stage::failed);

    desk.slow->admits = true;
    card.retry();
    settle(desk, scene);

    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka"}));
    OUGHT(view.notice() == nullptr);
    SAME(shown.document.focused(), static_cast<tal::Node*>(&view.table()));

    desk.slow->shared.erase("teka/oczekujace");
    card.reach(Share{"teka", "Oczekujace", "", ""});
    settle(desk, scene);

    OUGHT(card.reaching().stage == Reaching::Stage::failed && card.reaching().kind == tal::Kind::missing);
    OUGHT(scene.where(twa::said::network::missing()).has_value());

    OUGHT(answer(view, twa::said::network::back()));
    settle(desk, scene);

    OUGHT(card.reaching().stage == Reaching::Stage::none);
    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka"}));
}

// A folder whose server does not answer, at the start or later, shows unavailable in the card,
// the rest of twa going on; it is read again every 10 s while shown and comes back by itself once
// the server answers. "This computer" goes there.
TRIAL("Networking: a share that does not answer waits in its card and comes back by itself") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    add_server(desk);
    desk.slow->offline = {"/net/teka/Biblioteka"};

    const std::string state = R"({"version": 1, "layout": "one", "active": 1, "panes": [{"cards": [{"kind": "folder", "path": "/net/teka/Biblioteka"}], "shown": 0}]})";
    Shown shown{desk, scene, state};
    FolderCard& card = shown.card();

    OUGHT(card.reaching().stage == Reaching::Stage::offline);
    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka"}));
    OUGHT(scene.where(twa::said::network::unavailable(Path{"/net/teka/Biblioteka"}.text())).has_value());
    OUGHT(scene.where(twa::said::network::reconnect()).has_value());

    scene.wait(10s);
    settle(desk, scene);

    OUGHT(card.reaching().stage == Reaching::Stage::offline);

    desk.slow->offline.clear();
    scene.wait(10s);
    settle(desk, scene);

    OUGHT(card.reaching().stage == Reaching::Stage::none);
    SAME(card.names(), (std::vector<std::string>{"..", "Filmy"}));

    desk.slow->offline = {"/net/teka/Biblioteka"};
    card.go(Path{"/net/teka/Biblioteka/Filmy"});
    settle(desk, scene);

    OUGHT(card.reaching().stage == Reaching::Stage::offline);
    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka/Filmy"}));

    auto& view = dynamic_cast<twa::FolderView&>(*shown.screen->workspace().active()->view());

    OUGHT(view.notice() != nullptr);

    OUGHT(answer(view, twa::said::folder::computer()));
    settle(desk, scene);

    OUGHT(card.computer());
    OUGHT(card.reaching().stage == Reaching::Stage::none);
}

// Ctrl+L opens "Go to" with the folder shown; a folder typed suggests the folders in it beginning
// so, ↑ and ↓ choose one, Tab completes, Enter goes there, a folder not there and a server alone
// are refused in the window. An address of a share is reached; "\\server\" suggests its shares,
// connected or not. The row that adds a place opens the window that adds, which keeps a server
// alone among the places, shown in this computer. A piece of the path under the table goes to its
// folder, a click beside the pieces nothing; "Go to" at the foot of the screen opens the window,
// its field one row high.
TRIAL("Networking: Go to takes paths and shares and suggests; places are added") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    add_server(desk);
    desk.make_folder("/home/Archiwum");
    desk.make_folder("/home/Ania");

    Shown shown{desk, scene};
    FolderCard& card = shown.card();

    scene.press(*Key::from_string("Ctrl+L"));
    settle(desk, scene);

    twa::GoForm* form = shown.going();

    OUGHT(form != nullptr && !form->adding());
    SAME(*form->field().text, Path{"/home"}.text());

    form->field().text = "/home/A";
    settle(desk, scene);

    SAME(form->suggestions().size(), std::size_t{3});
    SAME(form->suggestions().at(0).text, std::string{"/home/A"});

    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    scene.press(Key{Code::up});
    scene.press(Key{Code::tab});
    settle(desk, scene);

    SAME(*form->field().text, std::string{"/home/Ania/"});

    form->field().text = "smb://nas";
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(shown.going() == form);
    OUGHT(scene.where(twa::said::network::not_share("smb://nas")).has_value());

    form->field().text = "/home/Nie";
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(shown.going() == form);
    OUGHT(scene.where(twa::said::network::no_such("/home/Nie")).has_value());

    form->field().text = "/home/A";
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(shown.going() == nullptr);
    OUGHT(card.folder().same(Path{"/home/A"}));

    scene.press(*Key::from_string("Ctrl+L"));
    settle(desk, scene);
    form = shown.going();
    form->field().text = "\\\\teka\\";
    settle(desk, scene);

    SAME(form->suggestions().size(), std::size_t{2});
    SAME(form->suggestions().at(0).note, twa::said::network::share_on());
    SAME(form->suggestions().at(1).note, twa::said::network::share_off());

    form->field().text = "\\\\teka\\Biblioteka\\Filmy";
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka/Filmy"}));

    card.go(Path{});
    settle(desk, scene);
    card.pick(row_of(card, twa::said::folder::place_add()));
    settle(desk, scene);
    form = shown.going();

    OUGHT(form != nullptr && form->adding());

    form->field().text = "/home";
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(shown.going() == form);

    form->field().text = "smb://nas";
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(shown.going() == nullptr);
    OUGHT(card.computer());
    OUGHT(row_of(card, "nas") < card.names().size());
    OUGHT(scene.where(twa::said::folder::server()).has_value());

    card.pick(row_of(card, "nas"));
    settle(desk, scene);
    form = shown.going();

    OUGHT(form != nullptr && !form->adding());
    SAME(*form->field().text, tal::fs::written(Share{"nas", "", "", ""}) + (tal::fs::written(Share{"nas", "", "", ""}).starts_with("\\\\") ? "\\" : "/"));

    form->close();
    scene.wait(0ms);
    card.go(Path{"/net/teka/Biblioteka/Filmy"});
    settle(desk, scene);

    const std::optional<tal::Spot> root = scene.where(" › Filmy");

    OUGHT(root.has_value());

    const std::string up = std::string{Path{"/net/teka/Biblioteka"}.name()};
    const std::optional<tal::Spot> piece = scene.where(up + " › Filmy");

    OUGHT(piece.has_value());
    scene.click(*piece);
    settle(desk, scene);

    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka"}));

    scene.wait(1s);
    scene.click(tal::Spot{piece->x + 40, piece->y});
    settle(desk, scene);

    OUGHT(shown.going() == nullptr);

    const std::optional<tal::Spot> foot = scene.where(twa::said::commands::folder_go());

    OUGHT(foot.has_value() && foot->y == 33);
    scene.click(*foot);
    settle(desk, scene);

    OUGHT(shown.going() != nullptr && !shown.going()->adding());
    OUGHT(shown.going()->field().area().size.high == 1);
}

// Del in this computer on a place kept asks first, then forgets it: only the entry goes, and the
// journal notes it; Ctrl+Z keeps it again and Ctrl+Y forgets it again. A share the system lists by
// itself is not kept, so Del on it asks nothing.
TRIAL("Networking: a place kept forgotten with Del, kept again with Ctrl+Z") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    add_server(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.card();
    const Share nas{"nas", "Filmy", "", ""};
    const std::string address = tal::fs::written(nas);

    (void)shown.screen->workspace().places().add(nas);
    card.go(Path{});
    settle(desk, scene);

    const auto row_at = [&card](const Share& one) {
        std::size_t row = 0;

        while (row < card.names().size() && !(card.place(row) && card.place(row)->kind == twa::Place::Kind::share && tal::fs::written(card.place(row)->share) == tal::fs::written(one))) ++row;

        return row;
    };

    OUGHT(card.computer());
    OUGHT(row_at(nas) < card.names().size());

    card.set_cursor(row_at(Share{"teka", "Biblioteka", "", ""}));
    scene.press(Key{Code::remove});
    settle(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());

    card.set_cursor(row_at(nas));
    scene.press(Key{Code::remove});
    settle(desk, scene);

    OUGHT(scene.where(twa::said::network::forget_title(address)).has_value());

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(shown.screen->workspace().places().holds(nas));

    scene.press(Key{Code::remove});
    settle(desk, scene);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(!shown.screen->workspace().places().holds(nas));
    SAME(row_at(nas), card.names().size());
    SAME(shown.screen->journal().records().back().act, twa::Journal::Act::place);
    SAME(twa::described(shown.screen->journal().records().back()), twa::said::journal::place(address));

    scene.press(*Key::from_string("Ctrl+Z"));
    settle(desk, scene);

    OUGHT(shown.screen->workspace().places().holds(nas));
    OUGHT(row_at(nas) < card.names().size());
    OUGHT(shown.screen->journal().records().back().restored);

    const twa::Journal::Record kept = shown.screen->journal().records().back();
    twa::Journal again;

    OUGHT(again.read(shown.screen->journal().written()));
    SAME(again.records().back().place, kept.place);
    OUGHT(again.records().back().restored);

    scene.press(*Key::from_string("Ctrl+Y"));
    settle(desk, scene);

    OUGHT(!shown.screen->workspace().places().holds(nas));
}

namespace {

// The window of a login on top, or none.
twa::LoginForm* login_of(const tal::Layers& layers) { return dynamic_cast<twa::LoginForm*>(layers.top()); }

}

// A share that wants a login asks in twa's window (the options' choice at first): the card says it
// is connecting; a login the server refuses is said in the window, which stays open with the
// password emptied; the right one goes into the share and keeps the place, and the password is in
// no file of twa. The window has no "Remember" where the build cannot remember logins. Esc closes
// the window and gives the share up.
TRIAL("Networking: the login asked in twa's window, refused and given") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    add_server(desk);
    desk.slow->login = "WORKGROUP\\hubert:dobre";

    Shown shown{desk, scene};
    FolderCard& card = shown.card();
    const std::string waiting = tal::fs::written(Share{"teka", "Oczekujace", "", ""});

    card.go(Path{});
    settle(desk, scene);
    card.pick(row_of(card, waiting));
    settle(desk, scene);

    twa::LoginForm* form = login_of(*shown.layers);

    OUGHT(form != nullptr);
    SAME(card.reaching().stage, Reaching::Stage::asking);
    SAME(desk.slow->prompted, 0);
    OUGHT(scene.where(twa::said::network::login_title(waiting)).has_value());
    OUGHT(form->remember() == nullptr || tal::fs::keeps_logins());
    SAME(shown.document.focused(), static_cast<tal::Node*>(&form->user()));

    form->user().text = "hubert";
    form->domain().text = "WORKGROUP";
    form->password().text = "zle";
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(login_of(*shown.layers), form);
    SAME(desk.slow->logged, 1);
    SAME(card.reaching().stage, Reaching::Stage::asking);
    OUGHT(scene.where(twa::said::network::denied()).has_value());
    OUGHT(form->password().text->empty());
    SAME(shown.document.focused(), static_cast<tal::Node*>(&form->password()));

    form->password().text = "dobre";
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(login_of(*shown.layers) == nullptr);
    OUGHT(card.folder().same(Path{"/net/teka/Oczekujace"}));
    OUGHT(!desk.slow->remembered);
    OUGHT(shown.screen->workspace().places().holds(Share{"teka", "Oczekujace", "", ""}));
    OUGHT(shown.screen->layout()->find("dobre") == std::string::npos);
    OUGHT(twa::trial::keep_settings(desk, shown.screen->options().settings()).find("dobre") == std::string::npos);

    desk.slow->locked = {"teka/biblioteka"};
    card.go(Path{});
    settle(desk, scene);
    card.pick(row_of(card, tal::fs::written(Share{"teka", "Biblioteka", "", ""})));
    settle(desk, scene);

    OUGHT(login_of(*shown.layers) != nullptr);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(login_of(*shown.layers) == nullptr);
    SAME(card.reaching().stage, Reaching::Stage::none);
    OUGHT(card.computer());
}

// With the system's window chosen on a system that has none for another login (gio on Linux),
// "Another login" runs gio mount in a console card beside the folder card, where gio asks itself;
// once it ended well, the console goes and the card reaches the share.
TRIAL("Networking: another login through gio in a console card") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    add_server(desk);
    desk.slow->windowless = true;
    desk.slow->admits = false;
    desk.processes->add("gio", [&desk](tal::Running&) -> tal::Task<int> {
        desk.slow->locked.erase("teka/oczekujace");

        co_return 0;
    });

    Shown shown{desk, scene, std::nullopt, R"({"network": {"login": "system"}})"};
    FolderCard& card = shown.card();
    const std::string waiting = tal::fs::written(Share{"teka", "Oczekujace", "", ""});

    card.go(Path{});
    settle(desk, scene);
    card.pick(row_of(card, waiting));
    settle(desk, scene);

    SAME(card.reaching().stage, Reaching::Stage::failed);

    auto& view = dynamic_cast<twa::FolderView&>(*shown.screen->workspace().active()->view());

    OUGHT(answer(view, twa::said::network::relogin()));
    UNTIL(desk.loop, card.folder().same(Path{"/net/teka/Oczekujace"}));
    settle(desk, scene);

    const std::vector<tal::Command> ran = desk.processes->started();

    SAME(ran.size(), std::size_t{1});
    SAME(ran[0].arguments, (std::vector<std::string>{"mount", "smb://teka/Oczekujace"}));
    const std::vector<twa::Card*> cards = shown.screen->workspace().cards();

    OUGHT(std::none_of(cards.begin(), cards.end(), [](twa::Card* one) { return one->kind() == "console"; }));
}

// Options → Network: which window asks for a login, twa's chosen at first, the system's chosen
// with Space and kept in the settings, the folder cards asking in it from then on; the places kept,
// one forgotten with Del (asked first), the list then saying there are none.
TRIAL("Networking: the options of the network, the window and the places") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    add_server(desk);

    Shown shown{desk, scene};
    const Share nas{"nas", "Filmy", "", ""};

    (void)shown.screen->workspace().places().add(nas);
    scene.press(Key{Code::f8});
    settle(desk, scene);

    auto* options = dynamic_cast<twa::OptionsCard*>(shown.screen->workspace().active()->card());

    OUGHT(options != nullptr);
    options->set_part(twa::OptionsPart::network);
    settle(desk, scene);

    auto& view = dynamic_cast<twa::OptionsView&>(*shown.screen->workspace().active()->view());

    SAME(view.sheets().size(), std::size_t{2});

    if (view.sheets().size() != 2) return;

    twa::OptionSheet& windows = *view.sheets()[0];
    twa::OptionSheet& places = *view.sheets()[1];

    OUGHT(scene.where(twa::said::options::network_twa() + " · ").has_value());
    OUGHT(windows.lines().at(0).on && !windows.lines().at(1).on);
    OUGHT(scene.where(tal::fs::written(nas)).has_value());

    windows.focus();
    windows.current = 1;
    scene.press(*Key::from_string("Space"));
    settle(desk, scene);

    SAME(shown.screen->options().login(), twa::Login::system);
    OUGHT(!windows.lines().at(0).on && windows.lines().at(1).on);
    OUGHT(twa::trial::keep_settings(desk, shown.screen->options().settings()).find("\"system\"") != std::string::npos);

    for (twa::Card* one : shown.screen->workspace().cards())
        if (auto* folder = dynamic_cast<FolderCard*>(one)) SAME(folder->login(), twa::Login::system);

    places.focus();
    places.current = 0;
    scene.press(Key{Code::remove});
    settle(desk, scene);

    OUGHT(scene.where(twa::said::network::forget_title(tal::fs::written(nas))).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(!shown.screen->workspace().places().holds(nas));
    OUGHT(scene.where(twa::said::options::network_none()).has_value());
}

namespace {

// The row of `folders` whose place of the network is written `address` (the network itself for an
// empty one), or the number of its rows.
std::size_t place_row(const twa::FolderTree& folders, const std::string& address) {
    std::size_t row = 0;

    while (row < folders.rows()) {
        const std::optional<twa::Place>& one = folders.line(row).place;

        if (one && (address.empty() ? one->kind == twa::Place::Kind::heading : one->kind != twa::Place::Kind::heading && one->text == address)) break;

        ++row;
    }

    return row;
}

// A tree card over the slow disk of `desk` in the active pane of `shown`, read.
twa::TreeCard& open_tree(Desk& desk, Scene& scene, Shown& shown) {
    auto made = std::make_shared<twa::TreeCard>(tal::Port<tal::fs::Files>{desk.slow}, std::vector<Path>{});

    (void)shown.screen->workspace().add(made, *shown.screen->workspace().active());
    settle(desk, scene);

    return *made;
}

}

// The tree has the network under this computer, after the drives, holding what this computer of a
// folder card holds (the shares connected and remembered, the places kept, without the row that
// adds one). A share connected opens on its folders; a server opens on its shares; a share that
// is not there closes again, saying why in its row, and so does a server that does not answer;
// "connecting…" stands in the row of a share being reached. One that wants a login asks in twa's
// window and closes when the window is closed, or when its row is closed (the share given up), or
// when another share is opened, or opens on what it holds once the login went. The network stays
// open as the tree is read again; Enter in the tree opens it. Del on a place kept forgets it, the
// network of the tree read anew.
TRIAL("Networking: the network in the tree, as in this computer") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    add_server(desk);
    desk.slow->login = "WORKGROUP\\hubert:dobre";

    Shown shown{desk, scene};
    const Share server{"teka", "", "", ""};
    const Share gone{"teka", "Brak", "", ""};
    const Share silent{"nikt", "", "", ""};

    desk.slow->silent = {"nikt"};
    (void)shown.screen->workspace().places().add(server);
    (void)shown.screen->workspace().places().add(gone);
    (void)shown.screen->workspace().places().add(silent);

    twa::TreeCard& tree = open_tree(desk, scene, shown);
    twa::FolderTree& folders = tree.places().folders();
    const std::size_t network = place_row(folders, "");

    OUGHT(network < folders.rows());
    SAME(folders.depth(network), 1);
    SAME(folders.entry(network, 0).text, twa::said::folder::network());
    OUGHT(folders.line(network - 1).volume.has_value());

    folders.open(network, true);
    settle(desk, scene);

    const std::vector<twa::Place> card = twa::networked(desk.slow->connected, &shown.screen->workspace().places());
    std::vector<std::string> shown_texts;
    std::vector<std::string> card_texts;

    for (std::size_t row = network + 1; row < folders.rows() && folders.depth(row) > 1; ++row) shown_texts.push_back(folders.line(row).place->text);

    for (const twa::Place& one : card) card_texts.push_back(one.text);

    SAME(shown_texts, card_texts);
    SAME(shown_texts.size(), std::size_t{5});

    const std::string biblioteka = tal::fs::written(Share{"teka", "Biblioteka", "", ""});
    const std::string waiting = tal::fs::written(Share{"teka", "Oczekujace", "", ""});

    folders.open(place_row(folders, biblioteka), true);

    OUGHT(folders.entry(place_row(folders, biblioteka), 0).text.ends_with(twa::said::tree::reaching()));

    settle(desk, scene);

    OUGHT(folders.line(place_row(folders, biblioteka)).where.same(Path{"/net/teka/Biblioteka"}));
    OUGHT(folders.row_of(Path{"/net/teka/Biblioteka/Filmy"}).has_value());
    SAME(folders.entry(place_row(folders, biblioteka), 0).text, biblioteka);

    folders.open(place_row(folders, biblioteka), false);
    folders.open(place_row(folders, biblioteka), true);
    settle(desk, scene);

    OUGHT(folders.row_of(Path{"/net/teka/Biblioteka/Filmy"}).has_value());

    tree.hide(true);
    settle(desk, scene);

    SAME(folders.branch(place_row(folders, "")), tal::Branch::open);
    OUGHT(place_row(folders, biblioteka) < folders.rows());

    folders.open(place_row(folders, "nikt"), true);
    settle(desk, scene);

    SAME(folders.branch(place_row(folders, "nikt")), tal::Branch::closed);
    OUGHT(folders.entry(place_row(folders, "nikt"), 0).text.ends_with("The server does not answer."));

    folders.open(place_row(folders, tal::fs::written(gone)), true);
    settle(desk, scene);

    SAME(folders.branch(place_row(folders, tal::fs::written(gone))), tal::Branch::closed);
    OUGHT(folders.entry(place_row(folders, tal::fs::written(gone)), 0).text.ends_with(twa::said::network::missing()));

    folders.open(place_row(folders, "teka"), true);
    settle(desk, scene);

    const std::size_t at = place_row(folders, "teka");

    SAME(folders.line(at + 1).place->share.name, std::string{"biblioteka"});
    SAME(folders.line(at + 2).place->share.name, std::string{"oczekujace"});
    SAME(folders.depth(at + 1), 3);

    folders.open(place_row(folders, waiting), true);
    settle(desk, scene);

    OUGHT(login_of(*shown.layers) != nullptr);
    OUGHT(folders.entry(place_row(folders, waiting), 0).text.ends_with(twa::said::tree::reaching()));

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(login_of(*shown.layers) == nullptr);
    SAME(folders.branch(place_row(folders, waiting)), tal::Branch::closed);
    SAME(folders.entry(place_row(folders, waiting), 0).text, waiting);

    folders.open(place_row(folders, waiting), true);
    settle(desk, scene);
    folders.open(place_row(folders, waiting), false);

    SAME(folders.reach()->reaching().stage, Reaching::Stage::none);

    scene.press(Key{Code::escape});
    settle(desk, scene);
    folders.open(place_row(folders, waiting), true);
    settle(desk, scene);
    folders.open(place_row(folders, tal::fs::written(gone)), true);
    settle(desk, scene);

    SAME(folders.branch(place_row(folders, waiting)), tal::Branch::closed);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    folders.open(place_row(folders, waiting), true);
    settle(desk, scene);

    twa::LoginForm* form = login_of(*shown.layers);

    OUGHT(form != nullptr);

    form->user().text = "hubert";
    form->domain().text = "WORKGROUP";
    form->password().text = "dobre";
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(login_of(*shown.layers) == nullptr);
    OUGHT(folders.line(place_row(folders, waiting)).where.same(Path{"/net/teka/Oczekujace"}));
    SAME(folders.branch(place_row(folders, waiting)), tal::Branch::leaf);

    folders.open(place_row(folders, ""), false);
    tree.set_current(place_row(folders, "") + tree.places().first());
    tree.open();
    settle(desk, scene);

    SAME(folders.branch(place_row(folders, "")), tal::Branch::open);

    tree.set_current(place_row(folders, tal::fs::written(gone)) + tree.places().first());
    scene.press(Key{Code::remove});
    settle(desk, scene);

    OUGHT(scene.where(twa::said::network::forget_title(tal::fs::written(gone))).has_value());

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(!shown.screen->workspace().places().holds(gone));
    SAME(place_row(folders, tal::fs::written(gone)), folders.rows());
    OUGHT(place_row(folders, biblioteka) < folders.rows());
}

// The window that chooses a folder has the network too, with the places kept: "Choose" does
// nothing on a place not reached, Enter opens it, a share reached, and Enter on a folder of it
// chooses that folder (here the place to copy to); a share that wants a login asks in twa's window.
TRIAL("Networking: a folder of a share chosen in the window of the folders") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    add_server(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.card();
    const Share kept{"nas", "Filmy", "", ""};

    (void)shown.screen->workspace().places().add(kept);
    card.go(Path{"/home"});
    settle(desk, scene);
    card.set_cursor(row_of(card, "A"));
    scene.press(Key{U'c', tal::Mods{.alt = true}});
    settle(desk, scene);

    auto* copying = dynamic_cast<twa::DestinationForm*>(shown.layers->top());

    OUGHT(copying != nullptr);

    const std::optional<tal::Spot> browse = scene.where(twa::said::forms::browse());

    OUGHT(browse.has_value());

    scene.wait(1s);
    scene.click({browse->x + 1, browse->y});
    settle(desk, scene);

    auto* form = dynamic_cast<twa::BrowseForm*>(shown.layers->top());

    OUGHT(form != nullptr);

    twa::FolderTree& folders = form->folders();

    form->tree().current = place_row(folders, "");
    settle(desk, scene);

    const tal::Button* pick = button_said(*form, twa::said::browse::pick());

    OUGHT(pick != nullptr);

    scene.wait(1s);
    scene.click({spot_of(*pick).x + 1, spot_of(*pick).y});
    settle(desk, scene);

    SAME(folders.branch(place_row(folders, "")), tal::Branch::closed);

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(place_row(folders, tal::fs::written(kept)) < folders.rows());

    SAME(shown.layers->top(), static_cast<tal::Node*>(form));
    SAME(folders.branch(place_row(folders, "")), tal::Branch::open);

    form->tree().current = place_row(folders, tal::fs::written(Share{"teka", "Biblioteka", "", ""}));
    scene.press(Key{Code::enter});
    settle(desk, scene);

    const std::optional<std::size_t> filmy = folders.row_of(Path{"/net/teka/Biblioteka/Filmy"});

    OUGHT(filmy.has_value());
    SAME(shown.layers->top(), static_cast<tal::Node*>(form));

    form->tree().current = place_row(folders, tal::fs::written(Share{"teka", "Oczekujace", "", ""}));
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(login_of(*shown.layers) != nullptr);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    SAME(shown.layers->top(), static_cast<tal::Node*>(form));

    form->tree().current = *filmy;
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(shown.layers->top(), static_cast<tal::Node*>(copying));
    SAME(*copying->field().text, Path{"/net/teka/Biblioteka/Filmy"}.text());
}

// A share gone into while the card still reads another folder: the read is given up, the card
// showing the share once that read would have come, or, for a share that does not go, staying
// where it was and saying why.
TRIAL("Networking: a share reached while a folder is read, the read given up") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    add_server(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.card();

    desk.slow->held_folders = {"/home/A"};
    card.go(Path{"/home/A"});
    settle(desk, scene);
    card.reach(Share{"teka", "Biblioteka", "", ""});
    settle(desk, scene);

    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka"}));

    desk.slow->held_folders.clear();
    desk.slow->release();
    settle(desk, scene);

    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka"}));
    const std::vector<std::string> names = card.names();

    OUGHT(std::find(names.begin(), names.end(), "Filmy") != names.end());

    card.go(Path{});
    settle(desk, scene);
    desk.slow->held_folders = {"/home/A"};
    card.go(Path{"/home/A"});
    settle(desk, scene);
    card.reach(Share{"teka", "Brak", "", ""});
    settle(desk, scene);

    SAME(card.reaching().stage, Reaching::Stage::failed);

    desk.slow->held_folders.clear();
    desk.slow->release();
    settle(desk, scene);

    OUGHT(card.computer());
    SAME(card.reaching().stage, Reaching::Stage::failed);
}
