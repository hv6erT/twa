#include "twa/friendsdialog.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/tick.hpp"
#include "twa/acceptdialog.hpp"
#include "twa/befrienddialog.hpp"
#include "twa/friend.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/invitedialog.hpp"
#include "twa/keydialog.hpp"
#include "twa/panels.hpp"
#include "twa/receiveddialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include "cells.hpp"
#include "dialogs.hpp"
#include "giving.hpp"
#include "prompts.hpp"
#include "proving.hpp"
#include "stage.hpp"
#include "xml.hpp"

// Friends on screen: the friends window on its own and with real daemons on the loopback (inviting
// a friend, adding with a key, renaming, "My computer", removing), and the request for friendship
// when accepting an invitation.

namespace {

namespace stdfs = std::filesystem;

using namespace sharing;
using namespace std::chrono_literals;

using twa::ui::Acquainted;
using twa::ui::FriendsDialog;

const std::chrono::sys_seconds noon{std::chrono::sys_days{std::chrono::year{2026} / 10 / 8} + 12h};

// Collects every node of type `T` in the tree under `under`, the node itself included.
template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* mine = dynamic_cast<T*>(&under)) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered(*under.children()[at], into);
}

// Every node of type `T` in the tree under `under`.
template <typename T>
std::vector<T*> all(talcite::ui::Node& under) {
    std::vector<T*> made;

    gathered(under, made);

    return made;
}

// The button with the given caption under `under`, or null.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    for (talcite::ui::Button* one : all<talcite::ui::Button>(under))
        if (one->text() == text) return one;

    return nullptr;
}

// Whether the button with the given caption is there and enabled.
bool on(talcite::ui::Node& under, const std::string& text) {
    const talcite::ui::Button* one = button(under, text);

    return one != nullptr && one->enabled();
}

// Picks the button with the given caption, keeping the window alive while it closes itself.
void picked(talcite::ui::Node& window, const std::string& text) {
    const auto kept = window.shared_from_this();

    if (talcite::ui::Button* one = button(window, text)) one->pick();
}

struct Desk : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();

    // A 120×34 screen for a window on its own.
    Desk() {
        children().add(modals);
        (void)render({{0, 0}, {120, 34}});
    }

    // Opens a window on the desk and draws it.
    void opened(const std::shared_ptr<talcite::ui::Form>& one) {
        modals->open(one);
        (void)render({{0, 0}, {120, 34}});
    }

    // Whether the text appears anywhere on the desk.
    [[nodiscard]] bool says(const std::string& what) { return anywhere(render({{0, 0}, {120, 34}}), what); }
};

// A friend as the window shows it; an agreed friend gets a fingerprint.
Acquainted acquainted(std::string id, std::string name, twa::share::Bond bond) {
    Acquainted made;

    made.known.id = std::move(id);
    made.known.name = std::move(name);
    made.bond = bond;

    if (bond == twa::share::Bond::agreed) made.print = "ABCD-EFGH-JKLM-NPQR";

    return made;
}

// The XML codec the panels need for the router.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// A test screen with its own settings.
struct Screen {
    stdfs::path root;
    twa::Settings settings;
    twa::ui::Panels panels;

    // Panels over settings in a fresh folder of the given name.
    explicit Screen(const std::string& name)
        : root(nooked(name)), settings(root / "ustawienia" / "settings.json"), panels(settings, coded()) {}

    // The whole screen as text, one row per line.
    [[nodiscard]] std::string seen() {
        const talcite::View made = panels.render({{0, 0}, {120, 34}});

        std::string text;

        for (int y = 0; y < 34; ++y) text += read(made, y) + "\n";

        return text;
    }

    // Whether the text appears anywhere on the screen.
    [[nodiscard]] bool says(const std::string& what) { return seen().find(what) != std::string::npos; }

    // Picks an item of the Command menu by its letter: F9, C, then the letter.
    void commanded(char32_t letter) {
        (void)panels.render({{0, 0}, {120, 34}});
        ought(pressed(panels, talcite::ui::Code::f9));
        ought(pressed(panels, U'C'));
        ought(pressed(panels, letter));
    }

    // The window on top of the panels, or null.
    [[nodiscard]] talcite::ui::Node* top() { return panels.modals()->current(); }
};

// A daemon that both shares and fetches.
Giving both(const stdfs::path& root) { return Giving{root, Arranged{0, std::nullopt, nullptr, 300ms, true}}; }

// The daemon's list of friends; empty when the request fails.
std::vector<talcite::json::Value> friends_of(const Giving& one) {
    const twa::share::Answer listed = one.asked("friends");
    const talcite::json::Value* list = listed.ok ? talcite::json::member(*listed.ok, "friends") : nullptr;

    if (list == nullptr || list->array() == nullptr) return {};

    return *list->array();
}

// The bond of the daemon's only friend; empty unless there is exactly one.
std::string bond_of(const Giving& one) {
    const std::vector<talcite::json::Value> all = friends_of(one);

    return all.size() == 1 ? text_of(talcite::json::member(all.front(), "bond")) : std::string{};
}

}

TRIAL("Friends on screen: the window offers actions that fit the bond and tells what is known") {
    Acquainted nas = acquainted("nas", "NAS", twa::share::Bond::agreed);
    Acquainted asking = acquainted("prosba", "Ania", twa::share::Bond::asking);
    Acquainted refused = acquainted("odmowa", "Obcy", twa::share::Bond::refused);

    nas.known.mine = true;
    nas.known.seen = noon - 1h;
    nas.known.reaches = {"192.168.1.20:50000", "203.0.113.7:50000"};
    asking.known.key.label = "ab12";
    asking.known.trouble = "unreachable";
    refused.known.refusal = "no-friendship";

    const std::vector three{nas, asking, refused};

    {
        Desk desk;
        const auto window = std::make_shared<FriendsDialog>(three, noon, std::string{"nas"});

        desk.opened(window);

        ought(desk.says("NAS · my computer"));
        ought(desk.says(twa::ui::cells::stamped(noon - 1h, noon)));
        ought(desk.says("Fingerprint: ABCD-EFGH-JKLM-NPQR"));
        ought(desk.says("Addresses: 192.168.1.20:50000, 203.0.113.7:50000"));
        ought(desk.says("asking"));
        ought(desk.says("refused"));
        ought(on(*window, "Call now"));
        ought(on(*window, "My computer"));
        ought(on(*window, "Rename..."));
        ought(on(*window, "Remove"));

        picked(*window, "Call now");

        ought(window->answer() && window->answer()->act == FriendsDialog::Answer::Act::call && window->answer()->id == "nas");
    }

    {
        Desk desk;
        const auto window = std::make_shared<FriendsDialog>(three, noon, std::string{"prosba"});

        desk.opened(window);

        ought(desk.says("Asking with the key ab12"));
        ought(desk.says("Last trouble: cannot connect"));
        ought(!on(*window, "Call now"));
        ought(!on(*window, "My computer"));
        ought(on(*window, "Remove"));

        // A refresh in a different order: the cursor stays on the same person.
        window->refreshed({refused, asking}, noon);

        ought(desk.says("Asking with the key ab12"));

        picked(*window, "Remove");

        ought(window->answer() && window->answer()->act == FriendsDialog::Answer::Act::remove && window->answer()->id == "prosba");
    }

    {
        Desk desk;
        const auto window = std::make_shared<FriendsDialog>(three, noon, std::string{"odmowa"});

        desk.opened(window);

        ought(desk.says("Refused: the invitation does not offer friendship"));
        ought(desk.says("Looked for in this network"));
    }

    {
        Desk desk;
        const auto window = std::make_shared<FriendsDialog>(std::vector<Acquainted>{}, noon);

        desk.opened(window);

        ought(desk.says("No friends yet"));
        ought(on(*window, "Invite a friend..."));
        ought(on(*window, "Add with a key..."));

        for (const char* each : {"Rename...", "My computer", "Call now", "Remove"}) ought(!on(*window, each));

        picked(*window, "Add with a key...");

        ought(window->answer() && window->answer()->act == FriendsDialog::Answer::Act::add && window->answer()->id.empty());
    }
}

TRIAL("Friends on screen: the list from the daemon drops an entry without a known bond") {
    twa::share::Friend one;

    one.id = twa::share::friend_id();
    one.name = "NAS";
    one.made = noon;

    const auto bonded = [&one](const char* bond) {
        talcite::json::Value made = twa::share::described(one);

        if (bond != nullptr) made.object()->push_back(talcite::json::Member{"bond", talcite::json::Value{bond}});

        return made;
    };

    const talcite::json::Value list{talcite::json::Array{bonded("agreed"), bonded("przyjaźń"), bonded(nullptr), talcite::json::Value{"śmieć"}}};
    const std::vector<Acquainted> got = twa::ui::acquainted_of(&list);

    same(got.size(), std::size_t{1});
    ought(!got.empty() && got.front().bond == twa::share::Bond::agreed && got.front().known.name == "NAS");
    ought(twa::ui::acquainted_of(nullptr).empty());
}

TRIAL("Friends on screen: the add window checks the key, the address and the name") {
    Desk desk;
    const auto window = std::make_shared<twa::ui::BefriendDialog>();

    desk.opened(window);

    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*window);

    same(typed.size(), std::size_t{3});

    if (typed.size() != 3) return;

    const twa::share::Key key = twa::share::coined(twa::share::Alphabet::mixed, {});

    typed[0]->text("nie-kod!");
    picked(*window, "Add");

    ought(desk.says("This is not a key from an invitation"));

    typed[0]->text(twa::share::spelled(key));
    typed[1]->text("203.0.113.7");
    picked(*window, "Add");

    ought(desk.says("An address goes with its port"));

    typed[1]->text("");
    picked(*window, "Add");

    ought(desk.says("Give the friend a name."));
    ought(!window->asked().has_value());

    typed[2]->text("Laptop Ani");
    picked(*window, "Add");

    ought(window->asked().has_value());

    if (window->asked()) {
        ought(window->asked()->key == key);
        same(window->asked()->reaches, std::string{});
        same(window->asked()->name, std::string{"Laptop Ani"});
    }
}

// The whole message from the giver's key window pasted into the key field: the key stays alone in
// it, the address goes into the empty address field, a name comes from the key's label, and the
// last row says what was recognized before anything is pressed. The key is covered until Show the
// key.
TRIAL("Friends on screen: a pasted message gives the key, the address and a name") {
    Desk desk;
    const auto window = std::make_shared<twa::ui::BefriendDialog>();

    desk.opened(window);

    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*window);
    const std::vector<talcite::ui::Tick*> ticks = all<talcite::ui::Tick>(*window);

    same(typed.size(), std::size_t{3});
    same(ticks.size(), std::size_t{1});

    if (typed.size() != 3 || ticks.size() != 1) return;

    ought(typed[0]->concealed());

    const twa::share::Key key = twa::share::coined(twa::share::Alphabet::mixed, {});
    const std::string spelled = twa::share::spelled(key);

    typed[0]->focus();

    talcite::ui::PasteEvent pasted{"Invitation to twa: key " + spelled + ", address 203.0.113.7:50000."};

    (void)desk.dispatch(pasted);

    same(typed[0]->text(), spelled);
    same(typed[1]->text(), std::string{"203.0.113.7:50000"});
    same(typed[2]->text(), "Friend " + key.label);
    ought(desk.says("Key and address recognized."));
    ought(!desk.says(spelled));

    ticks[0]->pick();

    ought(!typed[0]->concealed());
    ought(desk.says(spelled));

    picked(*window, "Add");

    ought(window->asked().has_value());

    if (window->asked()) {
        ought(window->asked()->key == key);
        same(window->asked()->reaches, std::string{"203.0.113.7:50000"});
        same(window->asked()->name, "Friend " + key.label);
    }

    // What the user typed stays: an address and a name before the paste.
    Desk other;
    const auto again = std::make_shared<twa::ui::BefriendDialog>();

    other.opened(again);

    const std::vector<talcite::ui::Field*> fields = all<talcite::ui::Field>(*again);

    if (fields.size() != 3) return;

    fields[1]->text("nas.local:50000");
    fields[2]->text("NAS");
    fields[0]->focus();

    talcite::ui::PasteEvent message{"Invitation to twa: key " + spelled + ", address 203.0.113.7:50000"};

    (void)other.dispatch(message);

    same(fields[0]->text(), spelled);
    same(fields[1]->text(), std::string{"nas.local:50000"});
    same(fields[2]->text(), std::string{"NAS"});
    ought(other.says("Key recognized."));
}

TRIAL("Friends on screen: friend invitation, the key on the other side, name, my computer, removal") {
    talcite::Loop loop;

    const Giving giver = both(nooked("twa-znajomi-ekran-daje"));
    const Giving asker = both(nooked("twa-znajomi-ekran-prosi"));

    Screen giving{"twa-znajomi-ekran-daje-biurko"};

    giving.panels.sharing_at(giver.runtime(), std::nullopt);
    giving.commanded(U'F');

    ought(awaited(loop, [&giving] { return dynamic_cast<FriendsDialog*>(giving.top()) != nullptr; }));
    ought(giving.says("No friends yet"));

    picked(*giving.top(), "Invite a friend...");

    ought(awaited(loop, [&giving] { return dynamic_cast<twa::ui::KeyDialog*>(giving.top()) != nullptr; }));

    // The key of the friend invitation the daemon just made: no scope, friendship only.
    const twa::share::Answer listed = giver.asked("list");
    const talcite::json::Value* list = listed.ok ? talcite::json::member(*listed.ok, "invitations") : nullptr;

    ought(list != nullptr && list->array() != nullptr && list->array()->size() == 1);

    if (list == nullptr || list->array() == nullptr || list->array()->size() != 1) return;

    const std::optional<twa::share::Invitation> made = twa::share::understood(list->array()->front());

    ought(made && made->friendship && made->scope.empty());

    if (!made) return;

    const twa::share::Answer key = giver.asked("key", talcite::json::Object{{"invitation", talcite::json::Value{made->id}}});
    const std::string spelled = key.ok ? text_of(talcite::json::member(*key.ok, "key")) : std::string{};

    // Covered until Show.
    ought(!spelled.empty() && !giving.says(spelled));

    picked(*giving.top(), "Show");

    ought(giving.says(spelled));

    giving.panels.modals()->close();

    // The other side adds the friend with the key, through the window.
    Screen asking{"twa-znajomi-ekran-prosi-biurko"};

    asking.panels.sharing_at(asker.runtime(), std::nullopt);
    asking.commanded(U'F');

    ought(awaited(loop, [&asking] { return dynamic_cast<FriendsDialog*>(asking.top()) != nullptr; }));

    // Cancelled adding goes back to the list.
    picked(*asking.top(), "Add with a key...");

    ought(awaited(loop, [&asking] { return dynamic_cast<twa::ui::BefriendDialog*>(asking.top()) != nullptr; }));

    picked(*asking.top(), "Cancel");

    ought(awaited(loop, [&asking] { return dynamic_cast<FriendsDialog*>(asking.top()) != nullptr; }));

    picked(*asking.top(), "Add with a key...");

    ought(awaited(loop, [&asking] { return dynamic_cast<twa::ui::BefriendDialog*>(asking.top()) != nullptr; }));

    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*asking.top());

    same(typed.size(), std::size_t{3});

    if (typed.size() != 3) return;

    typed[0]->text(spelled);
    typed[1]->text(giver.address().spelled());
    typed[2]->text("Kitchen computer");
    picked(*asking.top(), "Add");

    ought(awaited(loop, [&asking] { return dynamic_cast<FriendsDialog*>(asking.top()) != nullptr; }));
    ought(awaited(loop, [&asking] { return asking.says("Fingerprint: "); }));
    ought(asking.says("Kitchen computer"));
    ought(bond_of(giver) == "agreed");

    // The same fingerprint on both sides.
    const std::vector<talcite::json::Value> theirs = friends_of(giver);
    const std::string print = theirs.empty() ? std::string{} : text_of(talcite::json::member(theirs.front(), "print"));

    ought(!print.empty() && asking.says("Fingerprint: " + print));

    // An empty name changes nothing and draws no refusal from the daemon.
    picked(*asking.top(), "Rename...");

    ought(awaited(loop, [&asking] { return dynamic_cast<twa::ui::Prompt*>(asking.top()) != nullptr; }));

    for (talcite::ui::Field* one : all<talcite::ui::Field>(*asking.top())) one->text("");

    picked(*asking.top(), "OK");
    settled(loop);

    ought(awaited(loop, [&asking] { return dynamic_cast<FriendsDialog*>(asking.top()) != nullptr; }));
    ought(asking.says("Kitchen computer"));

    // A new name through the window with one field.
    picked(*asking.top(), "Rename...");

    ought(awaited(loop, [&asking] { return dynamic_cast<twa::ui::Prompt*>(asking.top()) != nullptr; }));

    const std::vector<talcite::ui::Field*> named = all<talcite::ui::Field>(*asking.top());

    ought(named.size() == 1);

    if (named.size() == 1) {
        named[0]->text("Mój NAS");
        picked(*asking.top(), "OK");
    }

    ought(awaited(loop, [&asking] { return dynamic_cast<FriendsDialog*>(asking.top()) != nullptr && asking.says("Mój NAS"); }));

    picked(*asking.top(), "My computer");

    ought(awaited(loop, [&asking] { return asking.says("Mój NAS · my computer"); }));

    picked(*asking.top(), "My computer");

    ought(awaited(loop, [&asking] { return asking.says("Mój NAS") && !asking.says("my computer"); }));

    // Removing asks first: "No" keeps the friend, "Yes" removes it on both sides.
    picked(*asking.top(), "Remove");

    ought(awaited(loop, [&asking] { return asking.says("Remove Mój NAS?"); }));

    picked(*asking.top(), "No");
    settled(loop);

    ought(awaited(loop, [&asking] { return dynamic_cast<FriendsDialog*>(asking.top()) != nullptr && asking.says("Mój NAS"); }));
    same(friends_of(giver).size(), std::size_t{1});

    picked(*asking.top(), "Remove");

    ought(awaited(loop, [&asking] { return asking.says("Remove Mój NAS?"); }));

    picked(*asking.top(), "Yes");

    ought(awaited(loop, [&asking] { return asking.says("No friends yet"); }));
    ought(awaited(loop, [&giver] { return friends_of(giver).empty(); }));
}

TRIAL("Friends on screen: accepting an invitation with a friendship request gives both a fetch and a friend") {
    talcite::Loop loop;

    const Film film = filmed("twa-znajomi-ekran-przyjecie");
    const Giving giver = both(nooked("twa-znajomi-ekran-przyjecie-daje"));
    twa::share::Proposal friendly = proposed_for(film);

    friendly.friendship = true;

    const auto [id, key] = giver.invited(friendly);
    const Giving asker = both(nooked("twa-znajomi-ekran-przyjecie-prosi"));

    Screen asking{"twa-znajomi-ekran-przyjecie-biurko"};

    const stdfs::path library = asking.root / "Filmy";

    std::error_code why;

    stdfs::create_directories(library, why);
    twa::shelf::founded(twa::shelf::Library{library}, twa::codecs::json()).get();
    asking.panels.libraries({library});
    asking.panels.sharing_at(asker.runtime(), std::nullopt);
    asking.commanded(U'e');

    ought(awaited(loop, [&asking] { return dynamic_cast<twa::ui::ReceivedDialog*>(asking.top()) != nullptr; }));

    picked(*asking.top(), "Accept invitation...");

    ought(awaited(loop, [&asking] { return dynamic_cast<twa::ui::AcceptDialog*>(asking.top()) != nullptr; }));

    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*asking.top());
    const std::vector<talcite::ui::Tick*> ticks = all<talcite::ui::Tick>(*asking.top());

    same(ticks.size(), std::size_t{2});

    if (typed.size() != 2 || ticks.size() != 2) return;

    typed[0]->text(twa::share::spelled(key));
    typed[1]->text(giver.address().spelled());
    ticks[1]->ticked(true);
    picked(*asking.top(), "Accept");

    ought(awaited(loop, [&asking] { return asking.says("done"); }));
    ought(awaited(loop, [&asker] { return bond_of(asker) == "agreed"; }));
    ought(bond_of(giver) == "agreed");

    const std::vector<talcite::json::Value> mine = friends_of(asker);

    ought(!mine.empty() && text_of(talcite::json::member(mine.front(), "name")) == "Friend " + key.label);
}

TRIAL("Friends on screen: the invitation window marks friendship when the user wants it") {
    Desk desk;
    const auto window = std::make_shared<twa::ui::InviteDialog>(std::vector<stdfs::path>{"/filmy/Heat (1995)"}, noon);

    desk.opened(window);

    const std::vector<talcite::ui::Tick*> ticks = all<talcite::ui::Tick>(*window);

    same(ticks.size(), std::size_t{6});

    if (ticks.size() != 6) return;

    ought(!ticks[5]->ticked());

    picked(*window, "Share");

    ought(window->proposal() && !window->proposal()->friendship);

    Desk other;
    const auto again = std::make_shared<twa::ui::InviteDialog>(std::vector<stdfs::path>{"/filmy/Heat (1995)"}, noon);

    other.opened(again);
    all<talcite::ui::Tick>(*again)[5]->ticked(true);
    picked(*again, "Share");

    ought(again->proposal() && again->proposal()->friendship);
}
