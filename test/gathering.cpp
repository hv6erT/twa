#include "twa/sharingdialog.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/select.hpp"
#include "talcite/tab.hpp"
#include "talcite/tick.hpp"
#include "twa/extenddialog.hpp"
#include "twa/lang.hpp"
#include "twa/records.hpp"
#include "cells.hpp"
#include "messages.hpp"
#include "prompts.hpp"
#include "proving.hpp"
#include "stage.hpp"

// The sharing window without the daemon: one window with the invitations, what was received and
// the friends on tabs; what each page shows, which deeds fit the record under the cursor, what the
// pages and the new buttons say upwards (the events the screen acts on), the questions before what
// cannot be undone, and the window refreshed in place. The exchange with the daemon is tested in
// `offering.cpp` and `friending.cpp`.

namespace {

namespace stdfs = std::filesystem;

using namespace std::chrono_literals;

using twa::ui::FriendsPage;
using twa::ui::InvitationsPage;
using twa::ui::ReceivedPage;
using twa::ui::SharingDialog;

const std::chrono::sys_seconds noon{std::chrono::sys_days{std::chrono::year{2026} / 10 / 7} + 12h};

struct Desk : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();

    // A root with a modal stack, rendered once at 120 by 34.
    Desk() {
        children().add(modals);
        (void)render({{0, 0}, {120, 34}});
    }

    // Opens the window on the stack and renders it.
    void opened(const std::shared_ptr<talcite::ui::Form>& one) {
        modals->open(one);
        (void)render({{0, 0}, {120, 34}});
    }

    // Whether the text appears anywhere on the rendered screen.
    [[nodiscard]] bool says(const std::string& what) { return anywhere(render({{0, 0}, {120, 34}}), what); }

    // The first rendered row that holds the text.
    [[nodiscard]] std::string line(const std::string& what) { return row(render({{0, 0}, {120, 34}}), what); }
};

// Collects every node of type T in the subtree, in tree order.
template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* mine = dynamic_cast<T*>(&under)) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered(*under.children()[at], into);
}

// Every node of type T in the subtree, in tree order.
template <typename T>
std::vector<T*> all(talcite::ui::Node& under) {
    std::vector<T*> made;

    gathered(under, made);

    return made;
}

// The button with the given label in the tree; throws when there is none.
talcite::ui::Button& button(talcite::ui::Node& under, const std::string& text) {
    for (talcite::ui::Button* one : all<talcite::ui::Button>(under))
        if (one->text() == text) return *one;

    throw std::runtime_error{"no button " + text};
}

// The switch with the given label in the tree; throws when there is none.
talcite::ui::Tick& tick(talcite::ui::Node& under, const std::string& text) {
    for (talcite::ui::Tick* one : all<talcite::ui::Tick>(under))
        if (one->text() == text) return *one;

    throw std::runtime_error{"no switch " + text};
}

// Whether the button with the given label is enabled.
bool on(talcite::ui::Node& under, const std::string& text) { return button(under, text).enabled(); }

// Whether a button with the given label stands in the tree.
bool has(talcite::ui::Node& under, const std::string& text) {
    for (talcite::ui::Button* one : all<talcite::ui::Button>(under))
        if (one->text() == text) return true;

    return false;
}

// Presses a button that may close the window; the window is held meanwhile.
void picked(talcite::ui::Node& window, const std::string& text) {
    const auto kept = window.shared_from_this();

    button(window, text).pick();
}

// An invitation for one film, made a day before noon, valid for a week from then.
twa::share::Invitation invitation(std::string id) {
    twa::share::Invitation made;

    made.id = std::move(id);
    made.name = "Dla " + made.id;
    made.scope = {stdfs::path{"/filmy"} / "Heat (1995)"};
    made.media = twa::share::usual_media();
    made.made = noon - 24h;
    made.limits.until = noon + 24h * 6;
    made.key = twa::share::Key{"k" + made.id.substr(0, 3), "slowo"};

    return made;
}

// A download into /filmy, made at noon, with the given id.
twa::share::Glance received(std::string id) {
    twa::share::Glance made;

    made.fetch.id = std::move(id);
    made.fetch.key = twa::share::Key{"ka12", "slowo"};
    made.fetch.library = "/filmy";
    made.fetch.made = noon;

    return made;
}

// A friend of the given state.
twa::ui::Acquainted acquainted(std::string id, std::string name, twa::share::Bond bond) {
    twa::ui::Acquainted made;

    made.known.id = std::move(id);
    made.known.name = std::move(name);
    made.known.person = "osoba-" + made.known.id;
    made.known.key = twa::share::Key{"kf12", "slowo"};
    made.bond = bond;

    if (bond == twa::share::Bond::agreed) made.print = "ABCD-EFGH-JKLM-NPQR";

    return made;
}

// The picture at noon.
twa::ui::Seen seen(std::vector<twa::share::Invitation> invitations, std::vector<twa::share::Glance> fetches = {},
                   std::vector<twa::ui::Acquainted> friends = {}) {
    return twa::ui::Seen{std::move(invitations), std::move(fetches), std::move(friends), noon};
}

// What the window said upwards, in order: the events the screen would act on.
struct Heard {
    std::vector<InvitationsPage::Answer> invitations;
    std::vector<ReceivedPage::Answer> fetches;
    std::vector<FriendsPage::Answer> friends;
    twa::ui::Hooks hooks;

    // Listens on the window.
    explicit Heard(SharingDialog& window) {
        hooks.push_back(window.on<twa::ui::InvitationEvent>([this](twa::ui::InvitationEvent& what) {
            invitations.push_back(what.answer());

            return true;
        }));

        hooks.push_back(window.on<twa::ui::FetchEvent>([this](twa::ui::FetchEvent& what) {
            fetches.push_back(what.answer());

            return true;
        }));

        hooks.push_back(window.on<twa::ui::FriendEvent>([this](twa::ui::FriendEvent& what) {
            friends.push_back(what.answer());

            return true;
        }));
    }
};

}

// Each state of an invitation allows its own deeds: an active one can be paused, a paused one goes
// on by the same switch, as does one held back after failed attempts; an ended one (expired, used
// up) only leaves the list and says no time is left, and a revoked one has no key any more.
TRIAL("Sharing window: an invitation offers only the deeds that fit its state") {
    twa::share::Invitation active = invitation("czynne");
    twa::share::Invitation paused = invitation("wstrzymane");
    twa::share::Invitation revoked = invitation("odwolane");
    twa::share::Invitation expired = invitation("wygasle");
    twa::share::Invitation used = invitation("zuzyte");
    twa::share::Invitation stalled = invitation("zatrzymane");

    paused.paused = true;
    revoked.revoked = true;
    expired.limits.until = noon - 1h;
    used.limits.files = 2;
    used.use.files = 2;
    stalled.use.failures = 5;
    stalled.use.failed = noon - 1min;

    struct Expected {
        std::string id;
        bool switchable, switched, key, extend, revoke, forget;
        std::string state;
        bool lasting;
    };

    for (const Expected& one : {Expected{"czynne", true, false, true, true, true, false, "active", true},
                                Expected{"wstrzymane", true, true, true, true, true, false, "paused", true},
                                Expected{"odwolane", false, false, false, false, false, true, "revoked", false},
                                Expected{"wygasle", false, false, true, true, true, true, "expired", false},
                                Expected{"zuzyte", false, false, true, true, true, true, "used up", false},
                                Expected{"zatrzymane", true, true, true, true, true, false, "paused after attempts", true}}) {
        Desk desk;
        const auto window = std::make_shared<SharingDialog>(seen({active, paused, revoked, expired, used, stalled}),
                                                            SharingDialog::Page::invitations, "");

        desk.opened(window);
        window->sought(SharingDialog::Page::invitations, one.id);

        same(tick(*window, "Paused").enabled(), one.switchable);
        same(tick(*window, "Paused").ticked(), one.switched);
        same(on(*window, "Show key"), one.key);
        same(on(*window, "Extend..."), one.extend);
        same(on(*window, "Revoke..."), one.revoke);
        same(on(*window, "Remove from list"), one.forget);
        ought(desk.says(one.state));

        // How long it still works: the days left, or a dash for one that ended.
        const std::string listed = desk.line("Dla " + one.id);

        same(listed.find("6 more days") != std::string::npos, one.lasting);
        same(listed.find("—") != std::string::npos, !one.lasting);
    }
}

// The row says how long an invitation still works and what was taken; the lines under the list
// say what it shares, its label and who took it, and the last entry of its log.
TRIAL("Sharing window: an invitation's row and lines say what it is and who took it") {
    twa::share::Invitation one = invitation("drugie");

    one.use.files = 2;
    one.use.persons = {"osoba-nas"};
    one.log.push_back(twa::share::Note{noon - 2h, "osoba-nas", "Heat (1995).mkv"});

    Desk desk;
    const auto window = std::make_shared<SharingDialog>(seen({one}, {}, {acquainted("nas", "NAS", twa::share::Bond::agreed)}),
                                                        SharingDialog::Page::invitations, "");

    desk.opened(window);

    ought(desk.says("6 more days"));
    ought(desk.says("2 files"));
    ought(desk.says("Heat (1995) · key kdru · computers: 1 of 1 (NAS)"));
    ought(desk.says("Last: NAS — Heat (1995).mkv — 2 hours ago"));

    // Without a limit on computers only the count; a friend who is not yet a person (asking, with
    // no person's id) is not named for an entry that names nobody.
    one.limits.persons.reset();
    one.use.persons = {"osoba-obca"};
    one.log.back().who.clear();

    twa::ui::Acquainted asking = acquainted("prosba", "Ania", twa::share::Bond::asking);

    asking.known.person.clear();
    window->refreshed(seen({one}, {}, {asking}));

    ought(desk.says("Heat (1995) · key kdru · computers: 1"));
    ought(!desk.says("computers: 1 of"));
    ought(!desk.says("(Ania)"));
    ought(desk.says("Last:  — Heat (1995).mkv"));
}

// An empty list says how to start; there is nothing to do on a row, and Close leaves without a
// word upwards.
TRIAL("Sharing window: an empty invitation list says how to start") {
    Desk desk;
    const auto window = std::make_shared<SharingDialog>(seen({}), SharingDialog::Page::invitations, "Heat (1995)");
    Heard heard{*window};

    desk.opened(window);

    ought(desk.says("Nothing shared yet"));
    ought(!tick(*window, "Paused").enabled());

    for (const char* each : {"Show key", "Extend...", "Revoke...", "Remove from list"}) ought(!on(*window, each));

    // Share names what the panel points at, and says it upwards.
    picked(*window, "Share „Heat (1995)”...");

    same(heard.invitations.size(), std::size_t{1});
    ought(!heard.invitations.empty() && heard.invitations.front().act == InvitationsPage::Answer::Act::share);

    picked(*window, "Close");

    ought(desk.modals->current() == nullptr);
}

// A refresh keeps the cursor on the same invitation, the switch says what it shows when picked,
// and the cursor moved by a key takes the lines and the deeds with it.
TRIAL("Sharing window: a refreshed invitation list keeps the cursor, and the switch pauses and resumes") {
    twa::share::Invitation first = invitation("pierwsze");
    twa::share::Invitation second = invitation("drugie");

    second.log.push_back(twa::share::Note{noon - 1h, "Ania", "Heat (1995).mkv"});

    Desk desk;
    const auto window = std::make_shared<SharingDialog>(seen({first, second}), SharingDialog::Page::invitations, "");
    Heard heard{*window};

    desk.opened(window);
    window->sought(SharingDialog::Page::invitations, "drugie");

    ought(desk.says("Last: Ania"));

    second.paused = true;
    window->refreshed(seen({invitation("trzecie"), second, first}));

    ought(tick(*window, "Paused").ticked());

    tick(*window, "Paused").pick();

    same(heard.invitations.size(), std::size_t{1});

    if (!heard.invitations.empty()) {
        ought(heard.invitations.front().act == InvitationsPage::Answer::Act::resume);
        same(heard.invitations.front().id, std::string{"drugie"});
    }

    // The window stays open after a deed, and says what happened when the screen tells it.
    ought(desk.modals->current() == window.get());

    window->told("Resumed „Dla drugie”.");

    ought(desk.says("Resumed „Dla drugie”."));

    ought(pressed(desk, talcite::ui::Code::down));
    ought(!tick(*window, "Paused").ticked());
    ought(!desk.says("Last: Ania"));

    tick(*window, "Paused").pick();

    ought(heard.invitations.size() == 2 && heard.invitations.back().act == InvitationsPage::Answer::Act::pause &&
          heard.invitations.back().id == "pierwsze");

    // A list that became empty under the open window.
    window->refreshed(seen({}));

    ought(desk.says("Nothing shared yet"));
    ought(!on(*window, "Show key"));
}

// Revoking cannot be undone: it asks first, Enter answers Cancel, and only the deed's button says
// it upwards. Extending asks for how long, a week from now unless chosen otherwise.
TRIAL("Sharing window: Revoke asks first and Extend asks for how long") {
    Desk desk;
    const auto window = std::make_shared<SharingDialog>(seen({invitation("czynne")}), SharingDialog::Page::invitations, "");
    Heard heard{*window};

    desk.opened(window);

    picked(*window, "Revoke...");

    auto* asking = dynamic_cast<twa::ui::Confirm*>(desk.modals->current());

    ought(asking != nullptr);
    ought(desk.says("Revoke the invitation?"));
    ought(pressed(desk, talcite::ui::Code::enter));
    ought(desk.modals->current() == window.get());
    ought(heard.invitations.empty());

    picked(*window, "Revoke...");
    picked(*desk.modals->current(), "Revoke");

    ought(heard.invitations.size() == 1 && heard.invitations.back().act == InvitationsPage::Answer::Act::revoke &&
          heard.invitations.back().id == "czynne");

    picked(*window, "Extend...");

    ought(dynamic_cast<twa::ui::ExtendDialog*>(desk.modals->current()) != nullptr);
    ought(desk.says("„Dla czynne” works 6 more days."));
    ought(desk.says("until " + twa::ui::cells::moment(noon + 24h * 7)));
    ought(pressed(desk, talcite::ui::Code::enter));

    ought(heard.invitations.size() == 2 && heard.invitations.back().act == InvitationsPage::Answer::Act::extend &&
          heard.invitations.back().until == std::optional<std::chrono::sys_seconds>{noon + 24h * 7});

    // No end at all.
    picked(*window, "Extend...");

    all<talcite::ui::Select>(*desk.modals->current()).front()->which(4);
    picked(*desk.modals->current(), "Extend");

    ought(heard.invitations.size() == 3 && !heard.invitations.back().until.has_value());

    // A day, from now; Cancel says nothing.
    picked(*window, "Extend...");

    all<talcite::ui::Select>(*desk.modals->current()).front()->which(1);
    picked(*desk.modals->current(), "Extend");

    ought(heard.invitations.size() == 4 && heard.invitations.back().until == std::optional<std::chrono::sys_seconds>{noon + 24h});

    picked(*window, "Extend...");
    picked(*desk.modals->current(), "Cancel");

    same(heard.invitations.size(), std::size_t{4});

    // An invitation that ended says when.
    twa::share::Invitation ended = invitation("czynne");

    ended.limits.until = noon - 24h;
    window->refreshed(seen({ended}));

    {
        const Utc utc;

        picked(*window, "Extend...");

        ought(desk.says("„Dla czynne” expired yesterday 12:00."));
    }

    picked(*desk.modals->current(), "Cancel");
}

// A download shows its stage, a bar with the percentage, where it goes and from where, and how far
// it got or why it stopped in words for a person.
TRIAL("Sharing window: a download shows its stage, its progress and a readable reason") {
    twa::share::Glance waiting = received("czeka");
    twa::share::Glance refused = received("odmowa");
    twa::share::Glance odd = received("dziwne");
    twa::share::Glance nothing = received("puste");

    // The daemon's glance of a fetch halfway through one of its two files.
    twa::share::Fetch halfway = received("pol").fetch;

    halfway.listed = true;
    halfway.files = {twa::share::Wanted{twa::share::Shared{0, "Heat (1995)/Heat (1995).mkv", 1000, noon, twa::shelf::Media::video}, 500},
                     twa::share::Wanted{twa::share::Shared{1, "Ronin (1998).mkv", 1000, noon, twa::shelf::Media::video}, 0}};
    halfway.reaches = {"203.0.113.7:50000"};

    const twa::share::Glance half = twa::share::glance(halfway, true);
    refused.fetch.refusal = "revoked";
    odd.fetch.listed = true;
    odd.fetch.trouble = "Connection reset by peer";
    nothing.fetch.listed = true;

    Desk desk;
    const auto window = std::make_shared<SharingDialog>(seen({}, {waiting, half, refused, odd, nothing}), SharingDialog::Page::received, "");

    desk.opened(window);
    window->sought(SharingDialog::Page::received, "pol");

    ought(desk.says("key ka12"));
    ought(desk.says("Heat (1995) +1"));
    ought(desk.says("waiting"));
    ought(desk.says("fetching"));
    ought(desk.says("refused"));
    ought(desk.says("███░░░░░░░░░░░░  25%"));
    ought(desk.says("███████████████ 100%"));
    ought(desk.says("Into the library /filmy · from 203.0.113.7:50000"));
    ought(desk.says("0 of 2 files · "));

    window->sought(SharingDialog::Page::received, "odmowa");

    ought(desk.says("the invitation was revoked"));
    ought(desk.says("looked for in this network"));

    window->sought(SharingDialog::Page::received, "dziwne");

    ought(desk.says("Connection reset by peer"));

    same(twa::ui::reason_of("no-space"), std::string{"not enough disk space"});
    same(twa::ui::reason_of("coś innego"), std::string{"coś innego"});
    same(twa::ui::reason_of(""), std::string{});
}

// Each stage of a download allows its own deeds: one under way can be paused and stopped, a paused
// one goes on by the same switch, as does one refused for a reason that may pass; a done one goes
// into the library, and what ended leaves the list.
TRIAL("Sharing window: a download offers only the deeds that fit its stage") {
    twa::share::Glance waiting = received("czeka");
    twa::share::Glance paused = received("wstrzymane");
    twa::share::Glance done = received("gotowe");
    twa::share::Glance refused = received("odmowa");
    twa::share::Glance passing = received("chwilowa");
    twa::share::Glance cancelled = received("odwolane");

    paused.fetch.paused = true;
    done.fetch.done = true;
    refused.fetch.refusal = "denied";
    passing.fetch.refusal = "unreachable";
    cancelled.fetch.cancelled = true;

    struct Expected {
        std::string id;
        bool switchable, switched, cancel, place, forget;
    };

    for (const Expected& one : {Expected{"czeka", true, false, true, false, false}, Expected{"wstrzymane", true, true, true, false, false},
                                Expected{"gotowe", false, false, false, true, true}, Expected{"odmowa", false, false, false, false, true},
                                Expected{"chwilowa", true, true, true, false, false}, Expected{"odwolane", false, false, false, false, true}}) {
        Desk desk;
        const auto window = std::make_shared<SharingDialog>(seen({}, {waiting, paused, done, refused, passing, cancelled}),
                                                            SharingDialog::Page::received, "");

        desk.opened(window);
        window->sought(SharingDialog::Page::received, one.id);

        ought(on(*window, "Accept invitation..."));
        same(tick(*window, "Paused").enabled(), one.switchable);
        same(tick(*window, "Paused").ticked(), one.switched);
        same(on(*window, "Stop..."), one.cancel);
        same(on(*window, "Into the library"), one.place);
        same(on(*window, "Remove from list"), one.forget);
    }
}

// The deeds on a download said upwards: the switch, Stop after its question, Remove from list,
// Into the library, and Accept invitation from the last row. The Received tab counts what is done.
TRIAL("Sharing window: the deeds on a download are said upwards, and the tab counts what is done") {
    twa::share::Glance waiting = received("czeka");
    twa::share::Glance done = received("gotowe");

    done.fetch.done = true;

    Desk desk;
    const auto window = std::make_shared<SharingDialog>(seen({}, {waiting, done}), SharingDialog::Page::received, "");
    Heard heard{*window};

    desk.opened(window);

    ought(desk.says("Received (1)"));

    tick(*window, "Paused").pick();
    picked(*window, "Stop...");
    picked(*desk.modals->current(), "Cancel");
    picked(*window, "Stop...");
    picked(*desk.modals->current(), "Stop");

    window->sought(SharingDialog::Page::received, "gotowe");

    picked(*window, "Into the library");
    picked(*window, "Remove from list");
    picked(*window, "Accept invitation...");

    using Act = ReceivedPage::Answer::Act;

    same(heard.fetches.size(), std::size_t{5});

    if (heard.fetches.size() == 5) {
        ought(heard.fetches[0].act == Act::pause && heard.fetches[0].id == "czeka");
        ought(heard.fetches[1].act == Act::cancel && heard.fetches[1].id == "czeka");
        ought(heard.fetches[2].act == Act::place && heard.fetches[2].id == "gotowe");
        ought(heard.fetches[3].act == Act::forget && heard.fetches[3].id == "gotowe");
        ought(heard.fetches[4].act == Act::accept);
    }

    // Done and put away: the count goes.
    window->refreshed(seen({}, {waiting}));

    ought(!desk.says("Received (1)"));
    ought(!desk.says("Received (0)"));
    ought(desk.says("Received"));
}

// Only the page shown has its buttons in the tree, its new buttons in the last row included: on
// Received the invitations' Show key is not there to answer its letter, and Friends brings Invite a
// friend and Add with a key. A click on a tab's name, its letter or Ctrl+PgDn change the page.
TRIAL("Sharing window: the tabs bring their own page and their own new buttons") {
    Desk desk;
    const auto window = std::make_shared<SharingDialog>(seen({invitation("czynne")}), SharingDialog::Page::invitations, "");

    desk.opened(window);

    ought(has(*window, "Show key"));
    ought(has(*window, "Share..."));
    ought(!has(*window, "Accept invitation..."));
    same(window->shown(), SharingDialog::Page::invitations);

    window->shown(SharingDialog::Page::received);

    (void)desk.render({{0, 0}, {120, 34}});

    ought(!has(*window, "Show key"));
    ought(!has(*window, "Share..."));
    ought(has(*window, "Accept invitation..."));

    ought(pressed(desk, talcite::ui::Code::pagedown, talcite::ui::Mods{.ctrl = true}));

    (void)desk.render({{0, 0}, {120, 34}});

    same(window->shown(), SharingDialog::Page::friends);
    ought(has(*window, "Invite a friend..."));
    ought(has(*window, "Add with a key..."));
    ought(!has(*window, "Accept invitation..."));

    ought(pressed(desk, U'i'));

    same(window->shown(), SharingDialog::Page::invitations);
}

// A friend's state decides the deeds: an agreed friendship can be called and marked as one's own
// computer; any friend can be renamed and removed, the removal after a question; Mailboxes needs
// no friend at all.
TRIAL("Sharing window: a friend offers the deeds that fit, and says them upwards") {
    const std::vector three{acquainted("nas", "NAS", twa::share::Bond::agreed), acquainted("prosba", "Ania", twa::share::Bond::asking),
                            acquainted("odmowa", "Obcy", twa::share::Bond::refused)};

    Desk desk;
    const auto window = std::make_shared<SharingDialog>(seen({}, {}, three), SharingDialog::Page::friends, "");
    Heard heard{*window};

    desk.opened(window);

    ought(desk.says("ABCD-EFGH-JKLM-NPQR"));
    ought(tick(*window, "This is my computer").enabled());
    ought(on(*window, "Call now"));

    tick(*window, "This is my computer").pick();
    picked(*window, "Call now");

    window->sought(SharingDialog::Page::friends, "prosba");

    ought(desk.says("waiting for consent"));
    ought(desk.says("Asking with the key kf12"));
    ought(!tick(*window, "This is my computer").enabled());
    ought(!on(*window, "Call now"));
    ought(on(*window, "Rename..."));

    // A name emptied says nothing; a new one is said upwards.
    picked(*window, "Rename...");

    for (talcite::ui::Field* one : all<talcite::ui::Field>(*desk.modals->current())) one->text("");

    picked(*desk.modals->current(), "OK");
    picked(*window, "Rename...");

    ought(dynamic_cast<twa::ui::Prompt*>(desk.modals->current()) != nullptr);

    for (talcite::ui::Field* one : all<talcite::ui::Field>(*desk.modals->current())) one->text("Laptop Ani");

    picked(*desk.modals->current(), "OK");

    // Removal asks first; Cancel says nothing.
    picked(*window, "Remove...");
    picked(*desk.modals->current(), "Cancel");
    picked(*window, "Remove...");
    picked(*desk.modals->current(), "Remove");

    picked(*window, "Mailboxes...");
    picked(*window, "Invite a friend...");
    picked(*window, "Add with a key...");

    using Act = FriendsPage::Answer::Act;

    same(heard.friends.size(), std::size_t{7});

    if (heard.friends.size() == 7) {
        ought(heard.friends[0].act == Act::mine && heard.friends[0].mine && heard.friends[0].id == "nas");
        ought(heard.friends[1].act == Act::call && heard.friends[1].id == "nas");
        ought(heard.friends[2].act == Act::rename && heard.friends[2].id == "prosba" && heard.friends[2].name == "Laptop Ani");
        ought(heard.friends[3].act == Act::remove && heard.friends[3].id == "prosba");
        ought(heard.friends[4].act == Act::boxes);
        ought(heard.friends[5].act == Act::invite);
        ought(heard.friends[6].act == Act::add);
    }

    // One's own computer is marked in the list.
    std::vector marked = three;

    marked.front().known.mine = true;
    window->refreshed(seen({}, {}, marked));

    ought(desk.says("NAS · my computer"));

    // No friends: what to do, and only the deeds that need nobody.
    Desk other;
    const auto empty = std::make_shared<SharingDialog>(seen({}), SharingDialog::Page::friends, "");

    other.opened(empty);

    ought(other.says("No friends yet"));
    ought(!on(*empty, "Rename..."));
    ought(!on(*empty, "Remove..."));
    ought(on(*empty, "Mailboxes..."));

    Heard nobody{*empty};

    picked(*empty, "Mailboxes...");

    ought(nobody.friends.size() == 1 && nobody.friends.front().act == FriendsPage::Answer::Act::boxes);
}

// When something happened: just now, minutes, hours, today or yesterday with the hour, then days;
// how long something still lasts: minutes, hours up to two days, then days.
TRIAL("Sharing window: times are said as a person says them") {
    const std::chrono::sys_seconds at = noon;

    same(twa::ui::cells::ago(at - 10s, at), std::string{"just now"});
    same(twa::ui::cells::ago(at - 1min, at), std::string{"1 minute ago"});
    same(twa::ui::cells::ago(at - 25min, at), std::string{"25 minutes ago"});
    same(twa::ui::cells::ago(at - 2h, at), std::string{"2 hours ago"});
    same(twa::ui::cells::ago(at + 5min, at), std::string{"just now"});
    same(twa::ui::cells::ago(at - 24h * 5, at), std::string{"5 days ago"});

    {
        const Utc utc;

        same(twa::ui::cells::ago(at - 7h, at), std::string{"today 05:00"});
        same(twa::ui::cells::ago(at - 20h, at), std::string{"yesterday 16:00"});
        same(twa::ui::cells::ago(at - 37h, at), std::string{"2 days ago"});
    }

    same(twa::ui::cells::left(at + 30s, at), std::string{"1 more minute"});
    same(twa::ui::cells::left(at + 59min, at), std::string{"59 more minutes"});
    same(twa::ui::cells::left(at + 30h, at), std::string{"30 more hours"});
    same(twa::ui::cells::left(at + 24h * 7 - 1s, at), std::string{"6 more days"});
}

// The width given to a column is its least: a longer heading or cell widens it, so a word of
// another language is not cut, and the column without a width takes what is left.
TRIAL("Sharing window: a list's columns widen to what they hold") {
    Desk desk;
    const auto list = std::make_shared<twa::ui::Records>(
        std::vector<talcite::ui::TableColumn>{talcite::ui::TableColumn{"Name", 0, talcite::ui::Justify::left},
                                              talcite::ui::TableColumn{"A heading wider than four", 4, talcite::ui::Justify::left},
                                              talcite::ui::TableColumn{"Then", 4, talcite::ui::Justify::left}},
        0);

    list->listed({twa::ui::Record{"a", talcite::ui::TableRow{talcite::ui::TableCell{"Heat", {}}, talcite::ui::TableCell{"y", {}},
                                                            talcite::ui::TableCell{"a cell wider than four", {}}}}});
    desk.modals->content(list);

    ought(desk.says("A heading wider than four"));
    ought(desk.says("a cell wider than four"));
    ought(desk.says("Heat"));
}
