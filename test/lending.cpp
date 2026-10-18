#include "twa/invitedialog.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/select.hpp"
#include "talcite/tick.hpp"
#include "talcite/loop.hpp"
#include "twa/acceptdialog.hpp"
#include "twa/befrienddialog.hpp"
#include "twa/boxesdialog.hpp"
#include "twa/offerdialog.hpp"
#include "twa/friendsdialog.hpp"
#include "twa/lang.hpp"
#include "twa/invitationsdialog.hpp"
#include "twa/receiveddialog.hpp"

#include "proving.hpp"
#include "stage.hpp"

// The sharing windows without the daemon: what a window shows, which buttons may be pressed in a
// given state, and what it hands back. The screen's exchange with the daemon is tested in
// `offering.cpp`.

namespace {

namespace stdfs = std::filesystem;

using namespace std::chrono_literals;

using twa::ui::InvitationsDialog;
using twa::ui::ReceivedDialog;
using twa::filled;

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

// The button with the given label; throws when there is none.
talcite::ui::Button& button(talcite::ui::Node& under, const std::string& text) {
    for (talcite::ui::Button* one : all<talcite::ui::Button>(under))
        if (one->text() == text) return *one;

    throw std::runtime_error{"no button " + text};
}

// Whether the button with the given label is enabled.
bool on(talcite::ui::Node& under, const std::string& text) { return button(under, text).enabled(); }

// Presses a button that may close the window; the window is held meanwhile, as the root holds it
// in the program.
void picked(talcite::ui::Node& window, const std::string& text) {
    const auto kept = window.shared_from_this();

    button(window, text).pick();
}

// An invitation for one film, made a day before noon, with the given id and code label.
twa::share::Invitation invitation(std::string id, std::string label) {
    twa::share::Invitation made;

    made.id = std::move(id);
    made.name = "Dla " + made.id;
    made.scope = {stdfs::path{"/filmy"} / "Heat (1995)"};
    made.media = twa::share::usual_media();
    made.made = noon - 24h;
    made.code = twa::share::Code{std::move(label), "slowo"};

    return made;
}

// A received invitation into /filmy, made at noon, with the given id and code label.
twa::ui::Received received(std::string id, std::string label) {
    twa::ui::Received made;

    made.fetch.id = std::move(id);
    made.fetch.code = twa::share::Code{std::move(label), "slowo"};
    made.fetch.library = "/filmy";
    made.fetch.made = noon;

    return made;
}

}

TRIAL("Sharing windows: the invitation list offers only the actions that fit the state") {
    twa::share::Invitation active = invitation("czynne", "ka");
    twa::share::Invitation paused = invitation("wstrzymane", "kb");
    twa::share::Invitation revoked = invitation("odwolane", "kc");
    twa::share::Invitation expired = invitation("wygasle", "kd");

    paused.paused = true;
    revoked.revoked = true;
    expired.limits.until = noon - 1h;

    const std::vector<twa::share::Invitation> four{active, paused, revoked, expired};

    struct Expected {
        std::string id;
        bool pause, resume, extend, revoke, code;
        std::string state;
    };

    for (const Expected& one : {Expected{"czynne", true, false, true, true, true, "active"},
                                Expected{"wstrzymane", false, true, true, true, true, "paused"},
                                Expected{"odwolane", false, false, false, false, false, "revoked"},
                                Expected{"wygasle", false, false, true, true, true, "expired"}}) {
        Desk desk;
        const auto window = std::make_shared<InvitationsDialog>(four, noon, one.id);

        desk.opened(window);

        same(on(*window, "Pause"), one.pause);
        same(on(*window, "Resume"), one.resume);
        same(on(*window, "Extend by a week"), one.extend);
        same(on(*window, "Revoke"), one.revoke);
        same(on(*window, "Show code"), one.code);
        ought(on(*window, "Forget"));
        ought(desk.says(one.state));
    }
}

TRIAL("Sharing windows: an empty invitation list says how to start and hands back nothing") {
    Desk desk;
    const auto window = std::make_shared<InvitationsDialog>(std::vector<twa::share::Invitation>{}, noon);

    desk.opened(window);

    ought(desk.says("No invitations yet"));

    for (const char* each : {"Pause", "Resume", "Extend by a week", "Revoke", "Show code", "Forget"}) ought(!on(*window, each));

    picked(*window, "Close");

    ought(!window->answer().has_value());
}

TRIAL("Sharing windows: a refreshed invitation list keeps the cursor on the same item") {
    twa::share::Invitation first = invitation("pierwsze", "ka");
    twa::share::Invitation second = invitation("drugie", "kb");

    second.log.push_back(twa::share::Note{noon - 1h, "Ania", "Heat (1995).mkv"});
    second.use.files = 2;

    Desk desk;
    const auto window = std::make_shared<InvitationsDialog>(std::vector{first, second}, noon, std::string{"drugie"});

    desk.opened(window);

    ought(desk.says("Shares: Heat (1995)"));
    ought(desk.says("Last: Ania — Heat (1995).mkv"));
    ought(desk.says("2 files"));

    second.paused = true;
    window->refreshed({invitation("trzecie", "kc"), second, first}, noon);

    ought(desk.says("paused"));
    ought(!on(*window, "Pause"));

    picked(*window, "Resume");

    ought(window->answer().has_value());

    if (window->answer()) {
        ought(window->answer()->act == InvitationsDialog::Answer::Act::resume);
        same(window->answer()->id, std::string{"drugie"});
    }

    // When the cursor is moved by an arrow key, the buttons and the description follow it.
    Desk moving;
    const auto moved = std::make_shared<InvitationsDialog>(std::vector{first, second}, noon);

    moving.opened(moved);

    ought(on(*moved, "Pause"));
    ought(pressed(moving, talcite::ui::Code::down));
    ought(!on(*moved, "Pause"));
    ought(on(*moved, "Resume"));
    ought(moving.says("Last: Ania"));

    // A list that became empty under an open window: nothing under the cursor, nothing to press.
    Desk other;
    const auto emptied = std::make_shared<InvitationsDialog>(std::vector{first, second}, noon, std::string{"drugie"});

    other.opened(emptied);
    emptied->refreshed({}, noon);

    ought(other.says("No invitations yet"));
    ought(!on(*emptied, "Forget"));
}

TRIAL("Sharing windows: received shows the stage, the progress and a readable reason") {
    twa::ui::Received waiting = received("czeka", "ka");
    twa::ui::Received half = received("pol", "kb");
    twa::ui::Received refused = received("odmowa", "kc");
    twa::ui::Received odd = received("dziwne", "kd");

    half.running = true;
    half.fetch.listed = true;
    half.fetch.files = {twa::share::Wanted{twa::share::Shared{0, "Heat (1995).mkv", 1000, noon, twa::shelf::Media::video}, 500}};
    half.fetch.reaches = {"203.0.113.7:50000"};
    refused.fetch.refusal = "revoked";
    odd.fetch.listed = true;
    odd.fetch.trouble = "Connection reset by peer";

    Desk desk;
    const auto window = std::make_shared<ReceivedDialog>(std::vector{waiting, half, refused, odd}, std::string{"pol"});

    desk.opened(window);

    ought(desk.says("waiting"));
    ought(desk.says("fetching"));
    ought(desk.says("refused"));
    ought(desk.says("—"));
    ought(desk.says("50% · "));
    ought(desk.says("100%"));
    ought(desk.says("the invitation was revoked"));
    ought(desk.says("Connection reset by peer"));
    ought(desk.says("Into: /filmy"));
    ought(desk.says("From: 203.0.113.7:50000"));

    same(twa::ui::reason_of("no-space"), std::string{"not enough disk space"});
    same(twa::ui::reason_of("coś innego"), std::string{"coś innego"});
    same(twa::ui::reason_of(""), std::string{});
}

TRIAL("Sharing windows: received offers only the actions that fit the stage") {
    twa::ui::Received waiting = received("czeka", "ka");
    twa::ui::Received paused = received("wstrzymane", "kb");
    twa::ui::Received done = received("gotowe", "kc");
    twa::ui::Received refused = received("odmowa", "kd");
    twa::ui::Received cancelled = received("odwolane", "ke");

    paused.fetch.paused = true;
    done.fetch.done = true;
    refused.fetch.refusal = "denied";
    cancelled.fetch.cancelled = true;

    const std::vector five{waiting, paused, done, refused, cancelled};

    struct Expected {
        std::string id;
        bool pause, resume, cancel, place;
    };

    for (const Expected& one : {Expected{"czeka", true, true, true, false}, Expected{"wstrzymane", false, true, true, false},
                                Expected{"gotowe", false, false, false, true}, Expected{"odmowa", false, true, true, false},
                                Expected{"odwolane", false, false, false, false}}) {
        Desk desk;
        const auto window = std::make_shared<ReceivedDialog>(five, one.id);

        desk.opened(window);

        ought(on(*window, "Accept invitation..."));
        same(on(*window, "Pause"), one.pause);
        same(on(*window, "Resume"), one.resume);
        same(on(*window, "Stop"), one.cancel);
        same(on(*window, "Into the library"), one.place);
        ought(on(*window, "Forget"));
    }

    Desk desk;
    const auto window = std::make_shared<ReceivedDialog>(five, std::string{"odwolane"});

    desk.opened(window);

    paused.fetch.paused = false;
    window->refreshed({paused, cancelled});

    ought(on(*window, "Forget"));
    ought(!on(*window, "Stop"));

    picked(*window, "Forget");

    ought(window->answer().has_value());

    if (window->answer()) {
        ought(window->answer()->act == ReceivedDialog::Answer::Act::forget);
        same(window->answer()->id, std::string{"odwolane"});
    }
}

TRIAL("Sharing windows: an empty received list offers only accepting a new one") {
    Desk desk;
    const auto window = std::make_shared<ReceivedDialog>(std::vector<twa::ui::Received>{});

    desk.opened(window);

    ought(desk.says("Nothing received yet"));

    for (const char* each : {"Pause", "Resume", "Stop", "Forget", "Into the library"}) ought(!on(*window, each));

    picked(*window, "Accept invitation...");

    ought(window->answer().has_value());

    if (window->answer()) {
        ought(window->answer()->act == ReceivedDialog::Answer::Act::accept);
        ought(window->answer()->id.empty());
    }
}

TRIAL("Sharing windows: accepting without a film library says how to create one") {
    Desk desk;
    const auto window = std::make_shared<twa::ui::AcceptDialog>(std::vector<stdfs::path>{});

    desk.opened(window);

    ought(desk.says("Make a film library first"));
    ought(desk.says("(no film library)"));

    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*window);

    same(typed.size(), std::size_t{2});

    if (typed.size() != 2) return;

    typed[0]->text(twa::share::spelled(twa::share::coined(twa::share::Alphabet::mixed, {})));
    picked(*window, "OK");

    ought(!window->accepted().has_value());
    ought(desk.modals->current() == window.get());
}

TRIAL("Sharing windows: accepting hands back the code, the addresses and the chosen library") {
    Desk desk;
    const auto window = std::make_shared<twa::ui::AcceptDialog>(std::vector<stdfs::path>{"/filmy", "/seriale"});

    desk.opened(window);

    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*window);
    const std::vector<talcite::ui::Select*> chosen = all<talcite::ui::Select>(*window);

    same(typed.size(), std::size_t{2});
    same(chosen.size(), std::size_t{1});

    if (typed.size() != 2 || chosen.size() != 1) return;

    const twa::share::Code code = twa::share::coined(twa::share::Alphabet::mixed, {});

    typed[0]->text(twa::share::spelled(code));
    typed[1]->text("203.0.113.7:50000, [2001:db8::7]:50000");
    chosen[0]->which(1);
    picked(*window, "OK");

    ought(window->accepted().has_value());

    if (window->accepted()) {
        ought(window->accepted()->code == code);
        same(window->accepted()->reaches, std::string{"203.0.113.7:50000, [2001:db8::7]:50000"});
        same(window->accepted()->library, stdfs::path{"/seriale"});
    }
}

TRIAL("Sharing windows: an invitation has default limits and is named after the first item") {
    Desk desk;
    const auto window = std::make_shared<twa::ui::InviteDialog>(
        std::vector<stdfs::path>{stdfs::path{"/filmy"} / "Heat (1995)", stdfs::path{"/filmy"} / "Ronin (1998)"}, noon);

    desk.opened(window);

    ought(desk.says("What: 2 items"));

    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*window);

    same(typed.size(), std::size_t{5});

    if (typed.size() != 5) return;

    same(typed[0]->text(), std::string{"Heat (1995) +1"});
    typed[0]->text("");

    picked(*window, "OK");

    ought(window->proposal().has_value());

    if (!window->proposal()) return;

    const twa::share::Proposal made = *window->proposal();

    same(made.name, std::string{"Heat (1995) +1"});
    same(made.media, twa::share::usual_media());
    ought(made.limits.until == std::optional<std::chrono::sys_seconds>{noon + 24h * 7});
    ought(!made.limits.files.has_value());
    ought(!made.limits.bytes.has_value());
    ought(made.limits.persons == std::optional<std::uint32_t>{1});
    ought(!made.limits.speed.has_value());
    ought(made.alphabet == twa::share::Alphabet::mixed);
}

TRIAL("Sharing windows: an invitation takes the chosen kinds, validity and alphabet") {
    Desk desk;
    const auto window = std::make_shared<twa::ui::InviteDialog>(std::vector<stdfs::path>{stdfs::path{"/filmy"} / "Heat (1995)"}, noon);

    desk.opened(window);

    ought(desk.says("What: " + talcite::fs::to_string(stdfs::path{"/filmy"} / "Heat (1995)")));

    const std::vector<talcite::ui::Tick*> ticks = all<talcite::ui::Tick>(*window);
    const std::vector<talcite::ui::Select*> chosen = all<talcite::ui::Select>(*window);
    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*window);

    same(ticks.size(), std::size_t{6});
    same(chosen.size(), std::size_t{2});

    if (ticks.size() != 6 || chosen.size() != 2 || typed.size() != 5) return;

    for (std::size_t at = 0; at < 5; ++at) ticks[at]->ticked(false);

    picked(*window, "OK");

    ought(!window->proposal().has_value());
    ought(desk.says("Tick at least one kind of files."));

    ticks[1]->ticked(true);
    ticks[4]->ticked(true);
    chosen[0]->which(0);
    chosen[1]->which(2);
    typed[0]->text("Dla Ani");
    typed[3]->text("1001");

    picked(*window, "OK");

    ought(!window->proposal().has_value());
    ought(desk.says("Limits take whole numbers above zero."));

    typed[3]->text("1000");
    typed[2]->text("dużo");

    picked(*window, "OK");

    ought(!window->proposal().has_value());

    typed[2]->text("");
    typed[1]->text("1000000");

    picked(*window, "OK");

    ought(window->proposal().has_value());

    if (!window->proposal()) return;

    const twa::share::Proposal made = *window->proposal();

    same(made.name, std::string{"Dla Ani"});
    same(made.media, (std::vector{twa::shelf::Media::subtitle, twa::shelf::Media::other}));
    ought(made.limits.until == std::optional<std::chrono::sys_seconds>{noon + 1h});
    ought(made.limits.files == std::optional<std::uint64_t>{1'000'000});
    ought(made.limits.persons == std::optional<std::uint32_t>{1000});
    ought(made.alphabet == twa::share::Alphabet::digits);

    Desk other;
    const auto forever = std::make_shared<twa::ui::InviteDialog>(std::vector<stdfs::path>{"/filmy/Heat (1995)"}, noon);

    other.opened(forever);

    all<talcite::ui::Select>(*forever)[0]->which(4);
    all<talcite::ui::Field>(*forever)[1]->text("1000001");

    picked(*forever, "OK");

    ought(!forever->proposal().has_value());

    // 2⁶⁴ + 1: without a limit on the length, the multiplication would wrap around to one.
    all<talcite::ui::Field>(*forever)[1]->text("18446744073709551617");

    picked(*forever, "OK");

    ought(!forever->proposal().has_value());

    all<talcite::ui::Field>(*forever)[1]->text("");

    picked(*forever, "OK");

    ought(forever->proposal().has_value());

    if (forever->proposal()) ought(!forever->proposal()->limits.until.has_value());
}

// In every language the sharing windows fit in 80 columns: every button in full (the row wraps to a
// second line) and every sentence about an empty list. With seven buttons the last ones can slip
// past the edge, and German and French sentences are the longest.
TRIAL("Sharing windows: they fit in 80 columns in every language") {
    talcite::Loop loop;

    std::vector<std::string> tongues;
    std::error_code why;

    for (const auto& file : stdfs::directory_iterator{stdfs::path{__FILE__}.parent_path().parent_path() / "lang", why})
        if (file.path().extension() == ".json") tongues.push_back(talcite::fs::to_string(file.path().stem()));

    ought(tongues.size() >= 14);

    twa::ui::Acquainted known;

    known.known.id = "nas";
    known.known.name = "NAS";
    known.bond = twa::share::Bond::agreed;
    known.print = "ABCD-EFGH-JKLM-NPQR";

    twa::ui::FriendBox boxed;

    boxed.box.id = "skrzynka";
    boxed.box.name = "Dla NAS-a";
    boxed.box.kind = twa::mail::Kind::both;
    boxed.box.course = twa::share::Course::proposed;
    boxed.friend_name = "NAS";

    for (const std::string& code : tongues) {
        std::optional<Bundled> tongue;

        if (code != "en-US") tongue.emplace(code);

        same(outcome(loop, twa::Lang::instance().read(code)), std::string{});

        const twa::Lang& said = twa::Lang::instance();

        const std::vector<std::pair<std::shared_ptr<talcite::ui::Form>, std::vector<std::string>>> windows{
            {std::make_shared<InvitationsDialog>(std::vector<twa::share::Invitation>{}, noon), {said.get("invitations", "empty")}},
            {std::make_shared<ReceivedDialog>(std::vector<twa::ui::Received>{}), {said.get("received", "empty")}},
            {std::make_shared<twa::ui::FriendsDialog>(std::vector<twa::ui::Acquainted>{known}, noon, std::string{"nas"}),
             {filled(said.get("friends", "print"), {known.print}), said.get("friends", "bond", "agreed")}},
            {std::make_shared<twa::ui::FriendsDialog>(std::vector<twa::ui::Acquainted>{}, noon), {said.get("friends", "empty")}},
            {std::make_shared<twa::ui::InviteDialog>(std::vector<stdfs::path>{"/filmy/Heat (1995)"}, noon),
             {said.get("invite", "friendship", "text"), said.get("invite", "empty_is_none")}},
            {std::make_shared<twa::ui::AcceptDialog>(std::vector<stdfs::path>{"/filmy"}), {said.get("accept", "befriend", "text")}},
            {std::make_shared<twa::ui::BefriendDialog>(), {said.get("befriend", "name")}},
            {std::make_shared<twa::ui::BoxesDialog>(std::vector<twa::ui::FriendBox>{boxed}, std::string{boxed.box.id}),
             {said.get("boxes", "way", "both"), said.get("boxes", "course", "proposed"), said.get("boxes", "nowhere")}},
            {std::make_shared<twa::ui::BoxesDialog>(std::vector<twa::ui::FriendBox>{}), {said.get("boxes", "empty")}},
            {std::make_shared<twa::ui::OfferDialog>(stdfs::path{"/filmy"},
                                                     std::vector<std::pair<std::string, std::string>>{{"nas", "NAS"}}),
             {said.get("boxes", "way", "sending"), said.get("boxes", "friend_label")}}};

        for (const auto& [window, texts] : windows) {
            Desk desk;

            desk.modals->open(window);

            const talcite::View shown = desk.render({{0, 0}, {80, 25}});

            std::vector<std::string> wanted = texts;

            for (talcite::ui::Button* one : all<talcite::ui::Button>(*window)) wanted.push_back(one->text());

            for (const std::string& each : wanted)
                if (!anywhere(shown, each)) ::proving::fell(__FILE__, __LINE__, code + ": does not fit: " + each);
        }
    }

    same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}
