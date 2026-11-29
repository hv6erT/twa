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
#include "journal.hpp"
#include "said.hpp"
#include "screen.hpp"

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

// A screen over the slow disk of `desk`, home at /home, out of the state `layout` and the settings
// `settings`, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene, std::optional<std::string> layout = std::nullopt, std::optional<std::string_view> settings = std::nullopt) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.slow}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::move(layout), twa::trial::settings_of(desk, settings));
        (void)layers->open(screen);
        scene.show(document);
        screen->begun();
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
bool answered(const twa::FolderView& view, const std::string& text) {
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
void settled(Desk& desk, Scene& scene) {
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
void networked(Desk& desk) {
    desk.folder("/home/A");
    desk.folder("/net/teka/Biblioteka/Filmy");
    desk.folder("/net/teka/Oczekujace");
    desk.file("/net/teka/Oczekujace/nowy.mkv", "n");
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

    networked(desk);

    Shown shown{desk, scene, std::nullopt, R"({"network": {"login": "system"}})"};
    FolderCard& card = shown.card();
    const std::string library = tal::fs::written(Share{"teka", "Biblioteka", "", ""});
    const std::string waiting = tal::fs::written(Share{"teka", "Oczekujace", "", ""});

    card.go(Path{});
    settled(desk, scene);

    const std::vector<std::string> names = card.names();

    SAME(names.front(), twa::said::folder::drives());
    OUGHT(row_of(card, twa::said::folder::network()) < names.size());
    SAME(names.back(), twa::said::folder::place_add());
    OUGHT(row_of(card, library) + 1 == row_of(card, waiting));
    OUGHT(scene.where(twa::said::folder::connected()).has_value());
    OUGHT(scene.where(twa::said::folder::remembered()).has_value());
    OUGHT(scene.where(twa::said::folder::connects()).has_value());
    OUGHT(!card.marked(row_of(card, library)));

    card.picked(row_of(card, twa::said::folder::network()));
    settled(desk, scene);

    OUGHT(card.computer());

    card.picked(row_of(card, library));
    settled(desk, scene);

    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka"}));
    SAME(desk.slow->prompted, 0);

    card.go(Path{});
    settled(desk, scene);
    card.picked(row_of(card, waiting));
    settled(desk, scene);

    OUGHT(card.folder().same(Path{"/net/teka/Oczekujace"}));
    SAME(desk.slow->prompted, 1);
    SAME(card.names(), (std::vector<std::string>{"..", "nowy.mkv"}));

    const tal::json::Value record = tal::json::parsed(*shown.screen->layout());

    OUGHT(record.find("places") != nullptr && record.find("places")->size() == 2);

    card.go(Path{});
    settled(desk, scene);

    const std::vector<std::string> listed = card.names();

    SAME(std::count(listed.begin(), listed.end(), waiting), std::ptrdiff_t{1});

    desk.slow->locked = {"teka/biblioteka"};
    desk.slow->admits = false;
    card.go(Path{});
    settled(desk, scene);
    card.picked(row_of(card, library));
    settled(desk, scene);

    OUGHT(card.computer());
    OUGHT(card.reaching().stage == Reaching::Stage::failed && card.reaching().kind == tal::Kind::denied);
    OUGHT(scene.where(twa::said::network::unconnected(library)).has_value());
    OUGHT(scene.where(twa::said::network::denied()).has_value());

    auto& view = dynamic_cast<twa::FolderView&>(*shown.screen->workspace().active()->view());

    OUGHT(view.notice() != nullptr);
    SAME(shown.document.focused()->parent()->parent(), static_cast<tal::Node*>(view.notice()));

    OUGHT(answered(view, twa::said::network::relogin()));
    settled(desk, scene);

    SAME(desk.slow->prompted_again, 1);
    OUGHT(card.reaching().stage == Reaching::Stage::failed);

    desk.slow->admits = true;
    card.retry();
    settled(desk, scene);

    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka"}));
    OUGHT(view.notice() == nullptr);
    SAME(shown.document.focused(), static_cast<tal::Node*>(&view.table()));

    desk.slow->shared.erase("teka/oczekujace");
    card.reach(Share{"teka", "Oczekujace", "", ""});
    settled(desk, scene);

    OUGHT(card.reaching().stage == Reaching::Stage::failed && card.reaching().kind == tal::Kind::missing);
    OUGHT(scene.where(twa::said::network::missing()).has_value());

    OUGHT(answered(view, twa::said::network::back()));
    settled(desk, scene);

    OUGHT(card.reaching().stage == Reaching::Stage::none);
    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka"}));
}

// A folder whose server does not answer, at the start or later, shows unavailable in the card,
// the rest of twa going on; it is read again every 10 s while shown and comes back by itself once
// the server answers. "This computer" goes there.
TRIAL("Networking: a share that does not answer waits in its card and comes back by itself") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    networked(desk);
    desk.slow->offline = {"/net/teka/Biblioteka"};

    const std::string state = R"({"version": 1, "layout": "one", "active": 1, "panes": [{"cards": [{"kind": "folder", "path": "/net/teka/Biblioteka"}], "shown": 0}]})";
    Shown shown{desk, scene, state};
    FolderCard& card = shown.card();

    OUGHT(card.reaching().stage == Reaching::Stage::offline);
    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka"}));
    OUGHT(scene.where(twa::said::network::unavailable(Path{"/net/teka/Biblioteka"}.text())).has_value());
    OUGHT(scene.where(twa::said::network::reconnect()).has_value());

    scene.wait(10s);
    settled(desk, scene);

    OUGHT(card.reaching().stage == Reaching::Stage::offline);

    desk.slow->offline.clear();
    scene.wait(10s);
    settled(desk, scene);

    OUGHT(card.reaching().stage == Reaching::Stage::none);
    SAME(card.names(), (std::vector<std::string>{"..", "Filmy"}));

    desk.slow->offline = {"/net/teka/Biblioteka"};
    card.go(Path{"/net/teka/Biblioteka/Filmy"});
    settled(desk, scene);

    OUGHT(card.reaching().stage == Reaching::Stage::offline);
    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka/Filmy"}));

    auto& view = dynamic_cast<twa::FolderView&>(*shown.screen->workspace().active()->view());

    OUGHT(view.notice() != nullptr);

    OUGHT(answered(view, twa::said::folder::computer()));
    settled(desk, scene);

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

    networked(desk);
    desk.folder("/home/Archiwum");
    desk.folder("/home/Ania");

    Shown shown{desk, scene};
    FolderCard& card = shown.card();

    scene.press(*Key::from_string("Ctrl+L"));
    settled(desk, scene);

    twa::GoForm* form = shown.going();

    OUGHT(form != nullptr && !form->adding());
    SAME(*form->field().text, Path{"/home"}.text());

    form->field().text = "/home/A";
    settled(desk, scene);

    SAME(form->suggestions().size(), std::size_t{3});
    SAME(form->suggestions().at(0).text, std::string{"/home/A"});

    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    scene.press(Key{Code::up});
    scene.press(Key{Code::tab});
    settled(desk, scene);

    SAME(*form->field().text, std::string{"/home/Ania/"});

    form->field().text = "smb://nas";
    scene.press(Key{Code::enter});
    settled(desk, scene);

    OUGHT(shown.going() == form);
    OUGHT(scene.where(twa::said::network::not_share("smb://nas")).has_value());

    form->field().text = "/home/Nie";
    scene.press(Key{Code::enter});
    settled(desk, scene);

    OUGHT(shown.going() == form);
    OUGHT(scene.where(twa::said::network::no_such("/home/Nie")).has_value());

    form->field().text = "/home/A";
    scene.press(Key{Code::enter});
    settled(desk, scene);

    OUGHT(shown.going() == nullptr);
    OUGHT(card.folder().same(Path{"/home/A"}));

    scene.press(*Key::from_string("Ctrl+L"));
    settled(desk, scene);
    form = shown.going();
    form->field().text = "\\\\teka\\";
    settled(desk, scene);

    SAME(form->suggestions().size(), std::size_t{2});
    SAME(form->suggestions().at(0).note, twa::said::network::share_on());
    SAME(form->suggestions().at(1).note, twa::said::network::share_off());

    form->field().text = "\\\\teka\\Biblioteka\\Filmy";
    scene.press(Key{Code::enter});
    settled(desk, scene);

    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka/Filmy"}));

    card.go(Path{});
    settled(desk, scene);
    card.picked(row_of(card, twa::said::folder::place_add()));
    settled(desk, scene);
    form = shown.going();

    OUGHT(form != nullptr && form->adding());

    form->field().text = "/home";
    scene.press(Key{Code::enter});
    settled(desk, scene);

    OUGHT(shown.going() == form);

    form->field().text = "smb://nas";
    scene.press(Key{Code::enter});
    settled(desk, scene);

    OUGHT(shown.going() == nullptr);
    OUGHT(card.computer());
    OUGHT(row_of(card, "nas") < card.names().size());
    OUGHT(scene.where(twa::said::folder::server()).has_value());

    card.picked(row_of(card, "nas"));
    settled(desk, scene);
    form = shown.going();

    OUGHT(form != nullptr && !form->adding());
    SAME(*form->field().text, tal::fs::written(Share{"nas", "", "", ""}) + (tal::fs::written(Share{"nas", "", "", ""}).starts_with("\\\\") ? "\\" : "/"));

    form->close();
    scene.wait(0ms);
    card.go(Path{"/net/teka/Biblioteka/Filmy"});
    settled(desk, scene);

    const std::optional<tal::Spot> root = scene.where(" › Filmy");

    OUGHT(root.has_value());

    const std::string up = std::string{Path{"/net/teka/Biblioteka"}.name()};
    const std::optional<tal::Spot> piece = scene.where(up + " › Filmy");

    OUGHT(piece.has_value());
    scene.click(*piece);
    settled(desk, scene);

    OUGHT(card.folder().same(Path{"/net/teka/Biblioteka"}));

    scene.wait(1s);
    scene.click(tal::Spot{piece->x + 40, piece->y});
    settled(desk, scene);

    OUGHT(shown.going() == nullptr);

    const std::optional<tal::Spot> foot = scene.where(twa::said::commands::folder_go());

    OUGHT(foot.has_value() && foot->y == 33);
    scene.click(*foot);
    settled(desk, scene);

    OUGHT(shown.going() != nullptr && !shown.going()->adding());
    OUGHT(shown.going()->field().area().size.high == 1);
}

// Del in this computer on a place kept asks first, then forgets it: only the entry goes, and the
// journal notes it; Ctrl+Z keeps it again and Ctrl+Y forgets it again. A share the system lists by
// itself is not kept, so Del on it asks nothing.
TRIAL("Networking: a place kept forgotten with Del, kept again with Ctrl+Z") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};

    networked(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.card();
    const Share nas{"nas", "Filmy", "", ""};
    const std::string address = tal::fs::written(nas);

    (void)shown.screen->workspace().places().add(nas);
    card.go(Path{});
    settled(desk, scene);

    const auto row_at = [&card](const Share& one) {
        std::size_t row = 0;

        while (row < card.names().size() && !(card.place(row) && card.place(row)->kind == twa::Place::Kind::share && tal::fs::written(card.place(row)->share) == tal::fs::written(one))) ++row;

        return row;
    };

    OUGHT(card.computer());
    OUGHT(row_at(nas) < card.names().size());

    card.cursor(row_at(Share{"teka", "Biblioteka", "", ""}));
    scene.press(Key{Code::remove});
    settled(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());

    card.cursor(row_at(nas));
    scene.press(Key{Code::remove});
    settled(desk, scene);

    OUGHT(scene.where(twa::said::network::forget_title(address)).has_value());

    scene.press(Key{Code::escape});
    settled(desk, scene);

    OUGHT(shown.screen->workspace().places().holds(nas));

    scene.press(Key{Code::remove});
    settled(desk, scene);
    scene.press(Key{Code::enter});
    settled(desk, scene);

    OUGHT(!shown.screen->workspace().places().holds(nas));
    SAME(row_at(nas), card.names().size());
    SAME(shown.screen->journal().records().back().act, twa::Journal::Act::place);
    SAME(twa::described(shown.screen->journal().records().back()), twa::said::journal::place(address));

    scene.press(*Key::from_string("Ctrl+Z"));
    settled(desk, scene);

    OUGHT(shown.screen->workspace().places().holds(nas));
    OUGHT(row_at(nas) < card.names().size());
    OUGHT(shown.screen->journal().records().back().restored);

    const twa::Journal::Record kept = shown.screen->journal().records().back();
    twa::Journal again;

    OUGHT(again.read(shown.screen->journal().written()));
    SAME(again.records().back().place, kept.place);
    OUGHT(again.records().back().restored);

    scene.press(*Key::from_string("Ctrl+Y"));
    settled(desk, scene);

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

    networked(desk);
    desk.slow->login = "WORKGROUP\\hubert:dobre";

    Shown shown{desk, scene};
    FolderCard& card = shown.card();
    const std::string waiting = tal::fs::written(Share{"teka", "Oczekujace", "", ""});

    card.go(Path{});
    settled(desk, scene);
    card.picked(row_of(card, waiting));
    settled(desk, scene);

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
    settled(desk, scene);

    SAME(login_of(*shown.layers), form);
    SAME(desk.slow->logged, 1);
    SAME(card.reaching().stage, Reaching::Stage::asking);
    OUGHT(scene.where(twa::said::network::denied()).has_value());
    OUGHT(form->password().text->empty());
    SAME(shown.document.focused(), static_cast<tal::Node*>(&form->password()));

    form->password().text = "dobre";
    scene.press(Key{Code::enter});
    settled(desk, scene);

    OUGHT(login_of(*shown.layers) == nullptr);
    OUGHT(card.folder().same(Path{"/net/teka/Oczekujace"}));
    OUGHT(!desk.slow->remembered);
    OUGHT(shown.screen->workspace().places().holds(Share{"teka", "Oczekujace", "", ""}));
    OUGHT(shown.screen->layout()->find("dobre") == std::string::npos);
    OUGHT(twa::trial::kept(desk, shown.screen->options().settings()).find("dobre") == std::string::npos);

    desk.slow->locked = {"teka/biblioteka"};
    card.go(Path{});
    settled(desk, scene);
    card.picked(row_of(card, tal::fs::written(Share{"teka", "Biblioteka", "", ""})));
    settled(desk, scene);

    OUGHT(login_of(*shown.layers) != nullptr);

    scene.press(Key{Code::escape});
    settled(desk, scene);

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

    networked(desk);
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
    settled(desk, scene);
    card.picked(row_of(card, waiting));
    settled(desk, scene);

    SAME(card.reaching().stage, Reaching::Stage::failed);

    auto& view = dynamic_cast<twa::FolderView&>(*shown.screen->workspace().active()->view());

    OUGHT(answered(view, twa::said::network::relogin()));
    UNTIL(desk.loop, card.folder().same(Path{"/net/teka/Oczekujace"}));
    settled(desk, scene);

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

    networked(desk);

    Shown shown{desk, scene};
    const Share nas{"nas", "Filmy", "", ""};

    (void)shown.screen->workspace().places().add(nas);
    scene.press(Key{Code::f9});
    settled(desk, scene);

    auto* options = dynamic_cast<twa::OptionsCard*>(shown.screen->workspace().active()->card());

    OUGHT(options != nullptr);
    options->part(twa::OptionsPart::network);
    settled(desk, scene);

    auto& view = dynamic_cast<twa::OptionsView&>(*shown.screen->workspace().active()->view());

    OUGHT(scene.where("(•) " + twa::said::options::network_twa()).has_value());
    OUGHT(scene.where(tal::fs::written(nas)).has_value());
    OUGHT(view.list() != nullptr);

    view.list()->focus();
    view.list()->current = 2;
    scene.press(*Key::from_string("Space"));
    settled(desk, scene);

    SAME(shown.screen->options().login(), twa::Login::system);
    OUGHT(scene.where("(•) " + twa::said::options::network_system()).has_value());
    OUGHT(twa::trial::kept(desk, shown.screen->options().settings()).find("\"system\"") != std::string::npos);

    for (twa::Card* one : shown.screen->workspace().cards())
        if (auto* folder = dynamic_cast<FolderCard*>(one)) SAME(folder->login(), twa::Login::system);

    view.list()->current = 4;
    scene.press(Key{Code::remove});
    settled(desk, scene);

    OUGHT(scene.where(twa::said::network::forget_title(tal::fs::written(nas))).has_value());

    scene.press(Key{Code::enter});
    settled(desk, scene);

    OUGHT(!shown.screen->workspace().places().holds(nas));
    OUGHT(scene.where(twa::said::options::network_none()).has_value());
}
