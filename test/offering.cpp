#include "twa/panels.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/field.hpp"
#include "talcite/listener.hpp"
#include "talcite/loop.hpp"
#include "talcite/message.hpp"
#include "talcite/select.hpp"
#include "talcite/tick.hpp"
#include "twa/acceptdialog.hpp"
#include "twa/codecs.hpp"
#include "twa/daemon.hpp"
#include "twa/extenddialog.hpp"
#include "twa/history.hpp"
#include "twa/invitedialog.hpp"
#include "twa/keydialog.hpp"
#include "twa/porter.hpp"
#include "twa/reviewdialog.hpp"
#include "twa/scout.hpp"
#include "twa/sharingdialog.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/talk.hpp"

#include "giving.hpp"
#include "messages.hpp"
#include "tal/testing.hpp"
#include "scanner.hpp"
#include "stage.hpp"
#include "xml.hpp"

// Sharing on screen: the menu Command -> Share..., Invitations..., Received..., the dialogs, and the
// screen talking to a real daemon over loopback (`Panels::sharing_at`). The trial's daemon is
// already running, so the screen does not start it.

namespace {

namespace stdfs = std::filesystem;

using namespace sharing;
using namespace std::chrono_literals;

// The XML codec the panels read NFO files with.
twa::codecs::Xml coded() { return twa::codecs::Xml{talcite::adapters::pugixml::codec()}; }

// Waits until the topmost dialog of the screen is a T.
template <typename T>
bool showing(talcite::Loop& loop, const twa::ui::Panels& one) {
    return awaited(loop, [&one] { return dynamic_cast<T*>(one.modals()->current()) != nullptr; });
}

// Waits until the panel shows the directory and has listed its entries and, in a library, its shelf
// items.
bool turned(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& until) {
    return awaited(loop, [&one, &until] { return one.where() == until && !one.entries().empty() && !one.shelving(); });
}

// The first button with the given text under the node, or null.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    if (auto* mine = dynamic_cast<talcite::ui::Button*>(&under); mine != nullptr && mine->text() == text) return mine;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Button* found = button(*under.children()[at], text); found != nullptr) return found;

    return nullptr;
}

// Collects the text fields under the node, in tree order.
void fields(talcite::ui::Node& under, std::vector<talcite::ui::Field*>& into) {
    if (auto* mine = dynamic_cast<talcite::ui::Field*>(&under)) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) fields(*under.children()[at], into);
}

// Collects the selects under the node, in tree order.
void gathered_selects(talcite::ui::Node& under, std::vector<talcite::ui::Select*>& into) {
    if (auto* mine = dynamic_cast<talcite::ui::Select*>(&under)) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered_selects(*under.children()[at], into);
}

// The text fields of the topmost dialog.
std::vector<talcite::ui::Field*> fields(twa::ui::Panels& one) {
    std::vector<talcite::ui::Field*> made;

    fields(*one.modals()->current(), made);

    return made;
}

// Presses the button with the given text in the topmost dialog, keeping the dialog alive meanwhile.
void picked(twa::ui::Panels& one, const std::string& text) {
    const std::shared_ptr<talcite::ui::Node> window = one.modals()->current()->shared_from_this();

    if (talcite::ui::Button* found = button(*window, text); found != nullptr) found->pick();
}

// The screen rendered at 120 by 34, as text, one line per row.
std::string screen(twa::ui::Panels& one) {
    const talcite::Snapshot made = one.render({{0, 0}, {120, 34}});

    std::string all;

    for (int y = 0; y < 34; ++y) all += read(made, y) + "\n";

    return all;
}

// Whether the text is anywhere on the screen now.
bool says(twa::ui::Panels& one, const std::string& what) { return screen(one).find(what) != std::string::npos; }

// Waits until the text appears on the screen.
bool soon_says(talcite::Loop& loop, twa::ui::Panels& one, const std::string& what) {
    return awaited(loop, [&one, &what] { return says(one, what); });
}

// The trial's settings in its own directory, and a film library when the trial needs one, with
// the libraries the screen knows (`known`), as the session would give them.
struct Desk {
    stdfs::path root;
    twa::Settings settings;
    std::vector<stdfs::path> known;

    // Creates the trial directory and the settings file inside it.
    explicit Desk(const std::string& name)
        : root(nooked(name)), settings(root / "ustawienia" / "settings.json") {
        std::error_code why;

        stdfs::create_directories(root / "ustawienia", why);
    }

    // Founds a film library and makes it the only one the screen knows; returns its root.
    stdfs::path library() {
        const stdfs::path made = root / "Filmy";

        std::error_code why;

        stdfs::create_directories(made, why);

        twa::shelf::founded(twa::shelf::Library{made}, twa::codecs::json()).get();

        known = {made};

        return made;
    }
};

// The invitations the daemon listed, skipping any it does not understand.
std::vector<twa::share::Invitation> invitations_of(const talcite::json::Value* list) {
    std::vector<twa::share::Invitation> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const talcite::json::Value& each : *list->array())
        if (std::optional<twa::share::Invitation> one = twa::share::understood(each)) made.push_back(*one);

    return made;
}

// A router that opens a port at the given external address, at once and always.
class Doorman : public twa::share::Porter {
public:
    explicit Doorman(talcite::net::Address outside) : outside_(std::move(outside)) {}

    // Opens the port at once over UPnP, at the external address.
    [[nodiscard]] talcite::Promise<talcite::net::Opening> opened(std::uint16_t inside, std::chrono::seconds lasting) override {
        const talcite::net::Opening made{talcite::net::Opener::upnp, talcite::net::Carrier::tcp, inside, outside_, lasting};

        return talcite::ready(talcite::net::Opening(made));
    }

    // Closing always succeeds.
    [[nodiscard]] talcite::Promise<void> closed(talcite::net::Opening) override {
        return talcite::ready();
    }

private:
    talcite::net::Address outside_;
};

// Discovery servers that see this computer at the given address, at once and always.
class Lookout : public twa::share::Scout {
public:
    explicit Lookout(talcite::net::Address told) : told_(std::move(told)) {}

    // Tells the address at once.
    [[nodiscard]] talcite::Promise<talcite::net::Address> seen() override { return talcite::ready(talcite::net::Address(told_)); }

private:
    talcite::net::Address told_;
};

// Waits, within the patience, until the daemon reports `one` among the addresses from the world.
bool told_far(const Giving& giving, const std::string& one) {
    const auto until = std::chrono::steady_clock::now() + patience;

    while (std::chrono::steady_clock::now() < until) {
        const twa::share::Answer got = giving.asked("where");
        const talcite::json::Value* where = got.ok ? talcite::json::member(*got.ok, "where") : nullptr;
        const talcite::json::Value* far = where != nullptr ? talcite::json::member(*where, "far") : nullptr;

        if (far != nullptr && far->array() != nullptr)
            for (const talcite::json::Value& each : *far->array())
                if (text_of(&each) == one) return true;

        std::this_thread::sleep_for(20ms);
    }

    return false;
}

// Waits, within the patience, until the daemon reports an open door in its whereabouts.
bool opened_door(const Giving& giving) {
    const auto until = std::chrono::steady_clock::now() + patience;

    while (std::chrono::steady_clock::now() < until) {
        const twa::share::Answer got = giving.asked("where");
        const talcite::json::Value* where = got.ok ? talcite::json::member(*got.ok, "where") : nullptr;
        const talcite::json::Value* door = where != nullptr ? talcite::json::member(*where, "door") : nullptr;

        if (door != nullptr && door->type() != talcite::json::Type::null) return true;

        std::this_thread::sleep_for(20ms);
    }

    return false;
}

// Opens the Command menu with F9 and C, then picks the item with the given letter.
void commanded(twa::ui::Panels& one, char32_t letter) {
    (void)one.render({{0, 0}, {120, 34}});
    OUGHT(pressed(one, talcite::ui::Code::f9));
    OUGHT(pressed(one, U'C'));
    OUGHT(pressed(one, letter));
}

// Opens the sharing window from the Command menu and shows the tab with the given letter.
bool shared(talcite::Loop& loop, twa::ui::Panels& one, char32_t tab) {
    commanded(one, U'h');

    if (!showing<twa::ui::SharingDialog>(loop, one)) return false;

    (void)one.render({{0, 0}, {120, 34}});

    const bool made = pressed(one, tab);

    (void)one.render({{0, 0}, {120, 34}});

    return made;
}

// Picks the switch with the given label in the topmost dialog, as a click does.
void switched(twa::ui::Panels& one, const std::string& text) {
    const std::shared_ptr<talcite::ui::Node> window = one.modals()->current()->shared_from_this();

    std::vector<talcite::ui::Node*> stack{window.get()};

    while (!stack.empty()) {
        talcite::ui::Node* at = stack.back();

        stack.pop_back();

        if (auto* tick = dynamic_cast<talcite::ui::Tick*>(at); tick != nullptr && tick->text() == text) return tick->pick();

        for (std::size_t each = 0; each < at->children().many(); ++each) stack.push_back(at->children()[each].get());
    }

    ::tal::testing::fell(__FILE__, __LINE__, "no switch " + text);
}

}

TRIAL("Sharing on screen: Share from the panel creates an invitation and shows the key with addresses") {
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-udostepnij");
    const Giving giving{film.root};
    Desk desk{"twa-ekran-udostepnij-biurko"};

    twa::ui::Panels one{desk.settings, coded()};

    one.libraries(desk.known);

    one.sharing_at(giving.runtime(), std::nullopt);
    one.visit(one.left(), film.folder.parent_path());

    OUGHT(turned(loop, *one.left(), film.folder.parent_path()));

    one.left()->mark(twa::ui::Filter{"Heat (1995)", false}, true);

    commanded(one, U'a');

    OUGHT(showing<twa::ui::InviteDialog>(loop, one));
    OUGHT(says(one, "Share"));
    OUGHT(says(one, "Heat (1995)"));

    picked(one, "Share");

    OUGHT(showing<twa::ui::KeyDialog>(loop, one));
    OUGHT(says(one, "In the same network the key alone is enough."));
    OUGHT(says(one, "The router did not open a port"));

    // The addresses in this network as the daemon knows them, or "none" when this computer has
    // none.
    const twa::share::Answer where = giving.asked("where");
    const talcite::json::Value* place = where.ok ? talcite::json::member(*where.ok, "where") : nullptr;
    const talcite::json::Value* near = place != nullptr ? talcite::json::member(*place, "near") : nullptr;
    const bool none = near == nullptr || near->array() == nullptr || near->array()->empty();

    OUGHT(says(one, "In this network:"));
    OUGHT(says(one, none ? std::string{"none"} : text_of(&near->array()->front())));

    const twa::share::Answer listed = giving.asked("list");
    const std::vector<twa::share::Invitation> all =
        invitations_of(listed.ok ? talcite::json::member(*listed.ok, "invitations") : nullptr);

    OUGHT(all.size() == 1);

    if (all.size() == 1) {
        SAME(all.front().name, std::string{"Heat (1995)"});
        SAME(all.front().scope, std::vector<stdfs::path>{film.folder});
        // Covered until Show.
        OUGHT(!says(one, all.front().key.label + "-"));

        picked(one, "Show");

        OUGHT(says(one, twa::share::spelled(all.front().key)));
    }
}

TRIAL("Sharing on screen: the invitation dialog checks numbers and kinds") {
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-liczby");
    const Giving giving{film.root};
    Desk desk{"twa-ekran-liczby-biurko"};

    twa::ui::Panels one{desk.settings, coded()};

    one.libraries(desk.known);

    one.sharing_at(giving.runtime(), std::nullopt);
    one.visit(one.left(), film.folder.parent_path());

    OUGHT(turned(loop, *one.left(), film.folder.parent_path()));

    one.left()->mark(twa::ui::Filter{"Heat (1995)", false}, true);

    commanded(one, U'a');

    OUGHT(showing<twa::ui::InviteDialog>(loop, one));

    const std::vector<talcite::ui::Field*> typed = fields(one);

    SAME(typed.size(), std::size_t{5});

    if (typed.size() != 5) return;

    typed[2]->text("dużo");
    picked(one, "Share");

    OUGHT(dynamic_cast<twa::ui::InviteDialog*>(one.modals()->current()) != nullptr);
    OUGHT(says(one, "Limits take whole numbers above zero."));

    typed[2]->text("0");
    picked(one, "Share");

    OUGHT(says(one, "Limits take whole numbers above zero."));

    typed[2]->text("3");
    typed[3]->text("2");
    typed[1]->text("");
    typed[4]->text("500");
    picked(one, "Share");

    OUGHT(showing<twa::ui::KeyDialog>(loop, one));

    const twa::share::Answer listed = giving.asked("list");
    const std::vector<twa::share::Invitation> all =
        invitations_of(listed.ok ? talcite::json::member(*listed.ok, "invitations") : nullptr);

    OUGHT(all.size() == 1);

    if (all.size() == 1) {
        OUGHT(all.front().limits.files == std::optional<std::uint64_t>{3});
        OUGHT(all.front().limits.bytes == std::optional<std::uint64_t>{2'000'000'000});
        OUGHT(!all.front().limits.persons.has_value());
        OUGHT(all.front().limits.speed == std::optional<std::uint64_t>{500 * 1024});
        OUGHT(all.front().limits.until.has_value());
    }
}

TRIAL("Sharing on screen: without a selection and without a daemon, a message instead of a dialog") {
    talcite::Loop loop;

    Desk desk{"twa-ekran-bez"};

    twa::ui::Panels one{desk.settings, coded()};

    one.libraries(desk.known);

    const stdfs::path empty = desk.root / "pusto";

    std::error_code why;

    stdfs::create_directories(empty, why);

    one.sharing_at(desk.root / "nie-ma-demona", std::nullopt);
    one.visit(one.left(), empty);

    OUGHT(awaited(loop, [&one, &empty] { return one.left()->where() == empty; }));

    commanded(one, U'a');

    OUGHT(soon_says(loop, one, "First point at something in the panel to share."));

    one.modals()->close();

    // "This computer" shows places, not things to share, so the cursor on them points at nothing
    // either.
    one.visit(one.left(), {});

    OUGHT(awaited(loop, [&one] { return one.left()->computer(); }));

    commanded(one, U'a');

    OUGHT(soon_says(loop, one, "First point at something in the panel to share."));

    one.modals()->close();

    commanded(one, U'h');

    OUGHT(soon_says(loop, one, "Sharing refused"));

    // A failed opening leaves nothing under way: the next one asks again and says so again.
    one.modals()->close();

    OUGHT(!says(one, "Sharing refused"));

    commanded(one, U'h');

    OUGHT(soon_says(loop, one, "Sharing refused"));
}

TRIAL("Sharing on screen: the invitation list pauses, resumes and revokes") {
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-wykaz");
    const Giving giving{film.root};
    const auto [id, key] = giving.invited(proposed_for(film));
    Desk desk{"twa-ekran-wykaz-biurko"};

    twa::ui::Panels one{desk.settings, coded()};

    one.libraries(desk.known);

    one.sharing_at(giving.runtime(), std::nullopt);

    // Asked twice before the picture came, the window opens once, on the page asked last.
    commanded(one, U'h');
    commanded(one, U'h');

    OUGHT(showing<twa::ui::SharingDialog>(loop, one));

    settled(loop);

    const auto* hub = dynamic_cast<twa::ui::SharingDialog*>(one.modals()->current());

    OUGHT(hub != nullptr);

    one.modals()->close();

    OUGHT(one.modals()->current() == nullptr);

    OUGHT(shared(loop, one, U'i'));
    OUGHT(says(one, "Dla Ani"));
    OUGHT(says(one, key.label));
    OUGHT(says(one, "active"));

    // A change from outside the dialog (another copy of twa, an expiry) reaches the open dialog as
    // an event.
    const auto* open = one.modals()->current();

    OUGHT(giving.asked("extend", talcite::json::Object{{"invitation", talcite::json::Value{id}}, {"until", talcite::json::Value{std::int64_t{1}}}}).ok.has_value());
    OUGHT(soon_says(loop, one, "expired"));
    OUGHT(one.modals()->current() == open);
    OUGHT(giving.asked("extend", talcite::json::Object{{"invitation", talcite::json::Value{id}}, {"until", talcite::json::Value{}}}).ok.has_value());
    OUGHT(soon_says(loop, one, "active"));

    switched(one, "Paused");

    OUGHT(awaited(loop, [&giving, id = id] { return giving.invitation(id) && giving.invitation(id)->paused; }));
    OUGHT(soon_says(loop, one, "Paused „Dla Ani”."));
    OUGHT(one.modals()->current() == open);
    OUGHT(soon_says(loop, one, "paused"));

    switched(one, "Paused");

    OUGHT(awaited(loop, [&giving, id = id] { return giving.invitation(id) && !giving.invitation(id)->paused; }));
    OUGHT(one.modals()->current() == open);

    // Extended by a day from now: the daemon gets that end.
    picked(one, "Extend…");

    OUGHT(showing<twa::ui::ExtendDialog>(loop, one));

    std::vector<talcite::ui::Select*> lasting;

    gathered_selects(*one.modals()->current(), lasting);

    OUGHT(lasting.size() == 1);

    if (lasting.size() == 1) lasting.front()->which(1);

    const auto asked_at = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());

    picked(one, "Extend");

    OUGHT(awaited(loop, [&giving, id = id, asked_at] {
        const std::optional<twa::share::Invitation> now = giving.invitation(id);

        return now && now->limits.until && *now->limits.until >= asked_at + 24h && *now->limits.until <= asked_at + 24h + 1min;
    }));
    OUGHT(soon_says(loop, one, "Extended „Dla Ani”."));
    OUGHT(one.modals()->current() == open);

    picked(one, "Show key");

    OUGHT(showing<twa::ui::KeyDialog>(loop, one));

    picked(one, "Show");

    OUGHT(says(one, twa::share::spelled(key)));

    one.modals()->close();

    OUGHT(one.modals()->current() == open);

    picked(one, "Revoke…");

    OUGHT(showing<twa::ui::Confirm>(loop, one));

    picked(one, "Revoke");

    OUGHT(awaited(loop, [&giving, id = id] { return giving.invitation(id) && giving.invitation(id)->revoked; }));
    OUGHT(soon_says(loop, one, "revoked"));

    // Another daemon (another runtime directory): from now on the screen talks to it, not to the
    // old one. The window closed is still held here, as a delivery may hold it; it is not open.
    const std::shared_ptr<talcite::ui::Node> held = one.modals()->current()->shared_from_this();

    one.modals()->close();

    const Film other = filmed("twa-ekran-wykaz-drugi");
    const Giving second{other.root};
    twa::share::Proposal named = proposed_for(other);

    named.name = "Dla Basi";
    static_cast<void>(second.invited(named));

    one.sharing_at(second.runtime(), std::nullopt);

    OUGHT(shared(loop, one, U'i'));
    OUGHT(one.modals()->current() != held.get());
    OUGHT(soon_says(loop, one, "Dla Basi"));
    OUGHT(!says(one, "Dla Ani"));
}

// A download that came back empty (the scope held nothing of the chosen kinds): "Into the library"
// says that nothing arrived instead of opening an empty plan.
TRIAL("Sharing on screen: an empty download does not go into the library") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-ekran-puste");
    const stdfs::path folder = root / "Notatki";

    written(folder / "notatka.txt", "nie do udostępnienia");

    const Giving giving{root};
    const auto [id, key] = giving.invited(twa::share::Proposal{"Puste", {folder}, twa::share::usual_media(), {}, twa::share::Alphabet::mixed});
    Desk desk{"twa-ekran-puste-biurko"};
    const stdfs::path library = desk.library();
    const Taker taker{nooked("twa-ekran-puste-biorca"), std::nullopt};
    const std::string fetch = taker.fetched(key, giving.address().spelled(), library);

    OUGHT(awaited(loop, [&taker, &fetch] { return taker.stage(fetch) == "done"; }));

    twa::ui::Panels one{desk.settings, coded()};

    one.libraries(desk.known);

    one.sharing_at(taker.runtime(), std::nullopt);

    OUGHT(shared(loop, one, U'r'));
    OUGHT(soon_says(loop, one, "done"));

    picked(one, "Into the library");

    OUGHT(soon_says(loop, one, "nothing arrived"));
    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) == nullptr);
}

// The router got an address that is not public itself (CGNAT): the key window says plainly that
// nobody gets here from outside, and the warning about a closed port is gone.
TRIAL("Sharing on screen: a key behind CGNAT warns that nobody gets in from outside") {
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-cgnat");
    const Giving giving{film.root, Arranged{0, std::nullopt, std::make_shared<Doorman>(talcite::net::Address{"100.64.0.9", 50000})}};
    const auto [id, key] = giving.invited(proposed_for(film));
    Desk desk{"twa-ekran-cgnat-biurko"};

    OUGHT(opened_door(giving));

    twa::ui::Panels one{desk.settings, coded()};

    one.libraries(desk.known);

    one.sharing_at(giving.runtime(), std::nullopt);

    OUGHT(shared(loop, one, U'i'));

    picked(one, "Show key");

    OUGHT(showing<twa::ui::KeyDialog>(loop, one));

    picked(one, "Show");

    OUGHT(says(one, twa::share::spelled(key)));
    OUGHT(says(one, "nobody gets here"));
    OUGHT(!says(one, "did not open a port"));
}

// The port from the options is held by another program: the daemon shares on another one, and the
// key window says that a forwarding on the router for the port asked for reaches nothing.
TRIAL("Sharing on screen: a key warns when the port from the options was taken") {
    talcite::Loop loop;

    talcite::net::Listener squatter{talcite::net::Address::loopback(talcite::net::Family::four, 0)};

    const std::uint16_t held = squatter.mine().port();
    const Film film = filmed("twa-ekran-port");
    const Giving giving{film.root, Arranged{held}};
    const auto [id, key] = giving.invited(proposed_for(film));
    Desk desk{"twa-ekran-port-biurko"};

    twa::ui::Panels one{desk.settings, coded()};

    one.libraries(desk.known);

    one.sharing_at(giving.runtime(), std::nullopt);

    OUGHT(shared(loop, one, U'i'));

    picked(one, "Show key");

    OUGHT(showing<twa::ui::KeyDialog>(loop, one));
    OUGHT(says(one, "Port " + std::to_string(held) + " from the options is taken"));
}

// The port from the options held and a router that opens no port: the address the discovery
// servers see shows from the world with that port, and the key window says it works once the port
// is forwarded on the router by hand.
TRIAL("Sharing on screen: a key with the port from the options tells to forward it") {
    talcite::Loop loop;

    std::uint16_t given = 0;

    {
        talcite::net::Listener probe{talcite::net::Address::loopback(talcite::net::Family::four, 0)};

        given = probe.mine().port();

        probe.close();
    }

    const std::string far = "203.0.113.9:" + std::to_string(given);
    const Film film = filmed("twa-ekran-przekierowanie");
    const Giving giving{film.root, Arranged{.fixed = given, .scout = std::make_shared<Lookout>(talcite::net::Address{"203.0.113.9", 61000})}};
    const auto [id, key] = giving.invited(proposed_for(film));
    Desk desk{"twa-ekran-przekierowanie-biurko"};

    OUGHT(told_far(giving, far));

    twa::ui::Panels one{desk.settings, coded()};

    one.libraries(desk.known);

    one.sharing_at(giving.runtime(), std::nullopt);

    OUGHT(shared(loop, one, U'i'));

    picked(one, "Show key");

    OUGHT(showing<twa::ui::KeyDialog>(loop, one));
    OUGHT(says(one, far));
    OUGHT(says(one, "The address works if port " + std::to_string(given)));
}

// A download in progress shows in the list as "fetching"; "Stop" in the dialog ends it.
TRIAL("Sharing on screen: a running download shows among the received and can be stopped") {
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-trwa");
    twa::share::Limits slow;

    slow.speed = 64 * 1024;

    const Giving giving{film.root};
    const auto [id, key] = giving.invited(proposed_for(film, slow));
    Desk desk{"twa-ekran-trwa-biurko"};
    const stdfs::path library = desk.library();
    const Taker taker{nooked("twa-ekran-trwa-biorca"), std::nullopt};
    const std::string fetch = taker.fetched(key, giving.address().spelled(), library);

    OUGHT(awaited(loop, [&taker, &fetch] {
        const std::optional<talcite::json::Value> one = taker.fetch(fetch);
        const talcite::json::Value* running = one ? talcite::json::member(*one, "running") : nullptr;

        return running != nullptr && running->boolean() != nullptr && *running->boolean();
    }));

    twa::ui::Panels one{desk.settings, coded()};

    one.libraries(desk.known);

    one.sharing_at(taker.runtime(), std::nullopt);

    OUGHT(shared(loop, one, U'r'));
    OUGHT(soon_says(loop, one, "fetching"));

    switched(one, "Paused");

    OUGHT(awaited(loop, [&taker, &fetch] { return taker.stage(fetch) == "paused"; }));
    OUGHT(soon_says(loop, one, "paused"));

    switched(one, "Paused");

    OUGHT(awaited(loop, [&taker, &fetch] { return taker.stage(fetch) == "waiting"; }));

    // Stopping asks first.
    picked(one, "Stop…");

    OUGHT(showing<twa::ui::Confirm>(loop, one));

    picked(one, "Stop");

    OUGHT(awaited(loop, [&taker, &fetch] { return taker.stage(fetch) == "cancelled"; }));
    OUGHT(soon_says(loop, one, "cancelled"));
    OUGHT(showing<twa::ui::SharingDialog>(loop, one));

    picked(one, "Remove from list");

    OUGHT(awaited(loop, [&taker, &fetch] { return !taker.fetch(fetch).has_value(); }));
    OUGHT(soon_says(loop, one, "Nothing received yet"));
}

// Progress alone comes in light events (`progress`), not the whole list, and the row follows them:
// its share grows while the download runs.
TRIAL("Sharing on screen: the row of a running download follows its progress") {
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-postep");

    written(film.folder / "Heat.mkv", ladder(32u << 20));

    twa::share::Limits steady;

    steady.speed = 8u << 20;

    const Giving giving{film.root};
    const auto [id, key] = giving.invited(proposed_for(film, steady));
    Desk desk{"twa-ekran-postep-biurko"};
    const Taker taker{nooked("twa-ekran-postep-biorca"), std::nullopt};
    const std::string fetch = taker.fetched(key, giving.address().spelled(), desk.library());

    twa::ui::Panels one{desk.settings, coded()};

    one.libraries(desk.known);

    one.sharing_at(taker.runtime(), std::nullopt);

    OUGHT(shared(loop, one, U'r'));
    OUGHT(soon_says(loop, one, "fetching"));

    const auto share_shown = [&one] {
        const std::string all = screen(one);
        const std::size_t end = all.find('%');

        if (end == std::string::npos) return -1;

        std::size_t from = end;

        while (from > 0 && all[from - 1] >= '0' && all[from - 1] <= '9') --from;

        return from < end ? std::stoi(all.substr(from, end - from)) : -1;
    };

    // A file's end is a change of state and brings the whole list; a share between them, well
    // before the video ends, comes only from progress.
    OUGHT(awaited(loop, [&share_shown] {
        const int now = share_shown();

        return now >= 1 && now <= 90;
    }));
}

// From the other side: accepting an invitation from the dialog, the progress in the list, and
// dropping the result into the library.
TRIAL("Sharing on screen: a received download arrives and goes into the library through the plan") {
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-przyjete");
    const Giving giving{film.root};
    const auto [id, key] = giving.invited(proposed_for(film));
    Desk desk{"twa-ekran-przyjete-biurko"};
    const stdfs::path first = desk.library();

    // The way into the library, not the scan: the system's own antivirus (on Windows the attachment
    // service and Defender) answers at its own pace and by its own judgement, which a trial cannot
    // set. The scan has trials of its own, with a scanner the trial controls.
    desk.settings.set("share", "scan", std::string{"off"});
    const stdfs::path library = desk.root / "Inne filmy";
    const stdfs::path series = desk.root / "Muzyka";

    // Two film libraries and one music library: the accept dialog offers only the film ones, and the
    // finished download goes to the chosen one, not to whichever comes first.
    for (const stdfs::path& each : {library, series}) {
        std::error_code why;

        stdfs::create_directories(each, why);
    }

    twa::shelf::Library music{series};

    music.realm = twa::shelf::Realm::music;

    twa::shelf::founded(music, twa::codecs::json()).get();
    twa::shelf::founded(twa::shelf::Library{library}, twa::codecs::json()).get();

    desk.known = {series, first, library};

    const Taker taker{nooked("twa-ekran-przyjete-biorca"), std::nullopt};

    twa::ui::Panels one{desk.settings, coded()};

    one.libraries(desk.known);

    one.sharing_at(taker.runtime(), std::nullopt);

    OUGHT(shared(loop, one, U'r'));
    OUGHT(says(one, "Nothing received yet"));

    picked(one, "Accept invitation…");

    OUGHT(showing<twa::ui::AcceptDialog>(loop, one));

    std::vector<talcite::ui::Field*> typed = fields(one);

    SAME(typed.size(), std::size_t{2});

    if (typed.size() != 2) return;

    typed[0]->text("to-nie-kod!");
    picked(one, "Accept");

    OUGHT(says(one, "This is not a key from an invitation"));

    typed[0]->text(twa::share::spelled(key));
    typed[1]->text("127.0.0.1");
    picked(one, "Accept");

    OUGHT(says(one, "An address goes with its port"));

    std::vector<talcite::ui::Select*> chosen;

    gathered_selects(*one.modals()->current(), chosen);

    SAME(chosen.size(), std::size_t{1});

    if (chosen.size() != 1) return;

    SAME(chosen[0]->options().many(), std::size_t{2});
    chosen[0]->which(1);

    typed[1]->text(giving.address().spelled());
    picked(one, "Accept");

    OUGHT(showing<twa::ui::SharingDialog>(loop, one));
    OUGHT(awaited(loop, [&one] { return says(one, "done"); }));
    OUGHT(says(one, "Heat (1995)"));
    OUGHT(says(one, "100%"));

    picked(one, "Into the library");

    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr; }));

    if (const auto* plan = dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current())) SAME(plan->plan().library.root, library);
}

TRIAL("Sharing on screen: a download with a file the antivirus flagged as dangerous does not go into the library") {
#ifndef _WIN32
    talcite::Loop loop;

    const Film film = filmed("twa-ekran-zaraza");

    written(film.folder / "Heat.srt", "ZARAZA");

    const Giving giving{film.root};
    const auto [id, key] = giving.invited(proposed_for(film));
    Desk desk{"twa-ekran-zaraza-biurko"};
    const Taker taker{nooked("twa-ekran-zaraza-biorca"), std::nullopt};
    const std::string fetch = taker.fetched(key, giving.address().spelled(), desk.library());

    OUGHT(taker.reached(fetch, "done"));

    const Scanner scanner{desk.root / "skaner"};

    twa::ui::Panels one{desk.settings, coded()};

    one.libraries(desk.known);

    one.sharing_at(taker.runtime(), std::nullopt);

    OUGHT(shared(loop, one, U'r'));
    OUGHT(awaited(loop, [&one] { return says(one, "done"); }));

    picked(one, "Into the library");

    OUGHT(awaited(loop, [&one] { return says(one, "flagged: Heat.srt"); }));

    // No plan waits under the message: the only root holds the dangerous file, so there is nothing
    // to drop in. A plan takes a moment to compute, so the wait is longer than a few turns.
    one.modals()->close();

    for (int turn = 0; turn < 100; ++turn) {
        static_cast<void>(loop.turn());
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
    }

    OUGHT(dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) == nullptr);

    // Scanning turned off: the same download goes straight to the plan, without a question and
    // without a scanner.
    desk.settings.set("share", "scan", std::string{"off"});

    // The sharing window is still open under the message; it opens again from the menu.
    one.modals()->close();

    OUGHT(shared(loop, one, U'r'));
    OUGHT(awaited(loop, [&one] { return says(one, "done"); }));

    picked(one, "Into the library");

    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::ReviewDialog*>(one.modals()->current()) != nullptr; }));

    // Scanning after a question: the question comes first, and its first button, the one Enter
    // takes, is Yes, which scans.
    desk.settings.set("share", "scan", std::string{"ask"});

    while (one.modals()->current() != nullptr) one.modals()->close();

    OUGHT(shared(loop, one, U'r'));
    OUGHT(awaited(loop, [&one] { return says(one, "done"); }));

    picked(one, "Into the library");

    OUGHT(awaited(loop, [&one] { return dynamic_cast<twa::ui::Question*>(one.modals()->current()) != nullptr; }));
    OUGHT(pressed(one, talcite::ui::Code::enter));
    OUGHT(awaited(loop, [&one] { return says(one, "flagged: Heat.srt"); }));
#endif
}

// The daemon of an older twa, by hand: three requests on the connection, the list and the fetches
// answered empty, anything else refused as unknown. What it was asked goes into `asked`.
void answered(talcite::Promise<talcite::net::Stream> meeting, std::vector<std::string>& asked) {
    const twa::share::Talk talk{std::move(meeting).get(), twa::codecs::json()};

    for (int each = 0; each < 3; ++each) {
        const std::optional<talcite::json::Value> question = talk.heard().timeout(patience).get();

        if (!question) return;

        const std::string ask = text_of(talcite::json::member(*question, "ask"));
        const talcite::json::Value* number = talcite::json::member(*question, "id");

        asked.push_back(ask);

        talcite::json::Object answer{{"re", number != nullptr ? *number : talcite::json::Value{}}};

        if (ask == "list") answer.push_back({"ok", talcite::json::Value{talcite::json::Object{{"invitations", talcite::json::Value{talcite::json::Array{}}}}}});
        else if (ask == "fetches") answer.push_back({"ok", talcite::json::Value{talcite::json::Object{{"fetches", talcite::json::Value{talcite::json::Array{}}}}}});
        else answer.push_back({"error", talcite::json::Value{"unknown-ask"}});

        talk.said(talcite::json::Value{std::move(answer)}).timeout(patience).get();
    }
}

// A daemon of an older twa, which does not know the part of friends and refuses it as an unknown
// request: the sharing window still comes with the rest of the picture, and its page of friends is
// empty (`Shareroom::gathered`). The daemon is stood in by the trial: a listener at the socket and
// answers by hand, on a thread of its own.
TRIAL("Sharing on screen: a daemon that does not know friends still gives the window") {
    talcite::Loop loop;

    const stdfs::path runtime = nooked("twa-ekran-bez-znajomych");

    std::error_code why;

    stdfs::create_directories(runtime, why);

    const talcite::net::Listener gate{talcite::net::Address::local(talcite::fs::to_string(twa::share::socket_in(runtime)))};

    auto meeting = gate.accept(patience);

    Desk desk{"twa-ekran-bez-znajomych-biurko"};

    twa::ui::Panels one{desk.settings, coded()};

    one.sharing_at(runtime, std::nullopt);

    std::vector<std::string> asked;

    // A trial that fails still joins the thread: an answer that does not come in time ends it.
    std::thread daemon{[&meeting, &asked] {
        try {
            answered(std::move(meeting), asked);
        } catch (const std::exception&) {
        }
    }};

    commanded(one, U'h');

    const bool shown = showing<twa::ui::SharingDialog>(loop, one);

    daemon.join();

    OUGHT(shown);

    SAME(asked, (std::vector<std::string>{"list", "fetches", "friends"}));

    (void)one.render({{0, 0}, {120, 34}});

    OUGHT(pressed(one, U'F'));
    OUGHT(soon_says(loop, one, "No friends yet"));
}

// What the stand-in daemon saw: the asks on the first connection, and whether a second came.
struct Linking {
    std::vector<std::string> asks;
    bool again = false;
};

// The stand-in daemon for requests made in one turn of the screen: it takes the first connection
// and hears up to two asks on it, answering none, then waits a moment for a second connection.
void linked_once(const talcite::net::Listener& gate, talcite::Promise<talcite::net::Stream> meeting, Linking& seen) {
    const twa::share::Talk talk{std::move(meeting).get(), twa::codecs::json()};

    for (int each = 0; each < 2; ++each) {
        try {
            const std::optional<talcite::json::Value> question = talk.heard().timeout(1s).get();

            if (!question) break;

            seen.asks.push_back(text_of(talcite::json::member(*question, "ask")));
        } catch (const std::exception&) {
            break;
        }
    }

    try {
        (void)gate.accept(300ms).get();

        seen.again = true;
    } catch (const std::exception&) {
    }
}

// Requests made while the connection to the daemon is being made wait for that one (`linking_`):
// opening the sharing window and sharing a file in one turn of the screen, before the first
// connection is made, reach the daemon once, both on one connection.
TRIAL("Sharing on screen: two requests before the connection is made share one connection") {
    talcite::Loop loop;

    const stdfs::path runtime = nooked("twa-ekran-jedno-polaczenie");
    const stdfs::path folder = nooked("twa-ekran-jedno-polaczenie-pliki");

    std::error_code why;

    stdfs::create_directories(runtime, why);

    written(folder / "Heat (1995).mkv", "wideo");

    const talcite::net::Listener gate{talcite::net::Address::local(talcite::fs::to_string(twa::share::socket_in(runtime)))};

    Desk desk{"twa-ekran-jedno-polaczenie-biurko"};

    twa::ui::Panels one{desk.settings, coded()};

    one.sharing_at(runtime, std::nullopt);
    one.visit(one.left(), folder);

    OUGHT(turned(loop, *one.left(), folder));

    one.left()->table()->which(1);

    Linking seen;

    std::thread daemon{[&gate, &seen, meeting = gate.accept(patience)]() mutable {
        try {
            linked_once(gate, std::move(meeting), seen);
        } catch (const std::exception&) {
        }
    }};

    // No turn of the loop between the two: the first connection cannot be made meanwhile.
    commanded(one, U'h');
    commanded(one, U'a');

    const bool inviting = dynamic_cast<twa::ui::InviteDialog*>(one.modals()->current()) != nullptr;

    if (inviting) picked(one, "Share");

    settled(loop, 30);

    daemon.join();

    OUGHT(inviting);
    SAME(seen.asks, (std::vector<std::string>{"list", "invite"}));
    OUGHT(!seen.again);
}
