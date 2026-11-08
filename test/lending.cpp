#include "twa/invitedialog.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/clipboard.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/select.hpp"
#include "talcite/tick.hpp"
#include "talcite/loop.hpp"
#include "twa/acceptdialog.hpp"
#include "twa/befrienddialog.hpp"
#include "twa/boxesdialog.hpp"
#include "twa/fetch.hpp"
#include "twa/offerdialog.hpp"
#include "twa/lang.hpp"
#include "twa/keydialog.hpp"
#include "twa/sharingdialog.hpp"

#include "cells.hpp"
#include "tal/testing.hpp"
#include "stage.hpp"

// The sharing windows without the daemon: what a window shows, which buttons may be pressed in a
// given state, and what it hands back. The screen's exchange with the daemon is tested in
// `offering.cpp`.

namespace {

namespace stdfs = std::filesystem;

using namespace std::chrono_literals;

using twa::filled;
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

}

TRIAL("Sharing windows: accepting without a film library says how to create one") {
    Desk desk;
    const auto window = std::make_shared<twa::ui::AcceptDialog>(std::vector<stdfs::path>{});

    desk.opened(window);

    OUGHT(desk.says("Make a film library first"));
    OUGHT(desk.says("(no film library)"));

    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*window);

    SAME(typed.size(), std::size_t{2});

    if (typed.size() != 2) return;

    // A key pasted in is recognized, but the last row keeps saying what is missing.
    typed[0]->focus();

    talcite::ui::PasteEvent pasted{twa::share::spelled(twa::share::coined(twa::share::Alphabet::mixed, {}))};

    (void)desk.dispatch(pasted);

    OUGHT(desk.says("Make a film library first"));
    OUGHT(!desk.says("Key recognized."));

    picked(*window, "Accept");

    OUGHT(!window->accepted().has_value());
    OUGHT(desk.modals->current() == window.get());
}

TRIAL("Sharing windows: accepting hands back the key, the addresses and the chosen library") {
    Desk desk;
    const auto window = std::make_shared<twa::ui::AcceptDialog>(std::vector<stdfs::path>{"/filmy", "/seriale"});

    desk.opened(window);

    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*window);
    const std::vector<talcite::ui::Select*> chosen = all<talcite::ui::Select>(*window);

    SAME(typed.size(), std::size_t{2});
    SAME(chosen.size(), std::size_t{1});

    if (typed.size() != 2 || chosen.size() != 1) return;

    const twa::share::Key key = twa::share::coined(twa::share::Alphabet::mixed, {});

    typed[0]->text(twa::share::spelled(key));
    typed[1]->text("203.0.113.7:50000, [2001:db8::7]:50000");
    chosen[0]->which(1);

    // Enter in a field does the window's deed.
    typed[1]->focus();

    talcite::ui::KeyEvent enter{talcite::ui::Key{talcite::ui::Code::enter}};

    (void)desk.dispatch(enter);

    OUGHT(window->accepted().has_value());

    if (window->accepted()) {
        OUGHT(window->accepted()->key == key);
        SAME(window->accepted()->reaches, std::string{"203.0.113.7:50000, [2001:db8::7]:50000"});
        SAME(window->accepted()->library, stdfs::path{"/seriale"});
    }
}

TRIAL("Sharing windows: an invitation has default limits and is named after the first item") {
    Desk desk;
    const auto window = std::make_shared<twa::ui::InviteDialog>(
        std::vector<stdfs::path>{stdfs::path{"/filmy"} / "Heat (1995)", stdfs::path{"/filmy"} / "Ronin (1998)"}, noon);

    desk.opened(window);

    OUGHT(desk.says("Heat (1995), Ronin (1998)"));

    // The last row sums the invitation up before anything is pressed, and the validity says when it
    // ends.
    OUGHT(desk.says("1 computer, for a week"));
    OUGHT(desk.says("until " + twa::ui::cells::moment(noon + 24h * 7)));

    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*window);

    SAME(typed.size(), std::size_t{5});

    if (typed.size() != 5) return;

    SAME(typed[0]->text(), std::string{"Heat (1995) +1"});
    typed[0]->text("");

    picked(*window, "Share");

    OUGHT(window->proposal().has_value());

    if (!window->proposal()) return;

    const twa::share::Proposal made = *window->proposal();

    SAME(made.name, std::string{"Heat (1995) +1"});
    SAME(made.media, twa::share::usual_media());
    OUGHT(made.limits.until == std::optional<std::chrono::sys_seconds>{noon + 24h * 7});
    OUGHT(!made.limits.files.has_value());
    OUGHT(!made.limits.bytes.has_value());
    OUGHT(made.limits.persons == std::optional<std::uint32_t>{1});
    OUGHT(!made.limits.speed.has_value());
    OUGHT(made.alphabet == twa::share::Alphabet::mixed);
}

TRIAL("Sharing windows: an invitation takes the chosen kinds, validity and alphabet") {
    Desk desk;
    const auto window = std::make_shared<twa::ui::InviteDialog>(std::vector<stdfs::path>{stdfs::path{"/filmy"} / "Heat (1995)"}, noon);

    desk.opened(window);

    OUGHT(desk.says("Heat (1995)"));

    const std::vector<talcite::ui::Tick*> ticks = all<talcite::ui::Tick>(*window);
    const std::vector<talcite::ui::Select*> chosen = all<talcite::ui::Select>(*window);
    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*window);

    SAME(ticks.size(), std::size_t{6});
    SAME(chosen.size(), std::size_t{2});

    if (ticks.size() != 6 || chosen.size() != 2 || typed.size() != 5) return;

    for (std::size_t at = 0; at < 5; ++at) ticks[at]->ticked(false);

    picked(*window, "Share");

    OUGHT(!window->proposal().has_value());
    OUGHT(desk.says("Tick at least one kind of files."));

    ticks[1]->ticked(true);
    ticks[4]->ticked(true);
    chosen[0]->which(0);
    chosen[1]->which(2);
    typed[0]->text("Dla Ani");
    typed[1]->text("1001");

    picked(*window, "Share");

    OUGHT(!window->proposal().has_value());
    OUGHT(desk.says("Limits take whole numbers above zero."));

    typed[1]->text("1000");
    typed[3]->text("dużo");

    picked(*window, "Share");

    OUGHT(!window->proposal().has_value());

    typed[3]->text("");
    typed[2]->text("1000000");

    picked(*window, "Share");

    OUGHT(window->proposal().has_value());

    if (!window->proposal()) return;

    const twa::share::Proposal made = *window->proposal();

    SAME(made.name, std::string{"Dla Ani"});
    SAME(made.media, (std::vector{twa::shelf::Media::subtitle, twa::shelf::Media::other}));
    OUGHT(made.limits.until == std::optional<std::chrono::sys_seconds>{noon + 1h});
    OUGHT(made.limits.files == std::optional<std::uint64_t>{1'000'000});
    OUGHT(made.limits.persons == std::optional<std::uint32_t>{1000});
    OUGHT(made.alphabet == twa::share::Alphabet::digits);

    Desk other;
    const auto forever = std::make_shared<twa::ui::InviteDialog>(std::vector<stdfs::path>{"/filmy/Heat (1995)"}, noon);

    other.opened(forever);

    all<talcite::ui::Select>(*forever)[0]->which(4);
    all<talcite::ui::Field>(*forever)[2]->text("1000001");

    picked(*forever, "Share");

    OUGHT(!forever->proposal().has_value());

    // 2⁶⁴ + 1: without a limit on the length, the multiplication would wrap around to one.
    all<talcite::ui::Field>(*forever)[2]->text("18446744073709551617");

    picked(*forever, "Share");

    OUGHT(!forever->proposal().has_value());

    all<talcite::ui::Field>(*forever)[2]->text("");

    picked(*forever, "Share");

    OUGHT(forever->proposal().has_value());

    if (forever->proposal()) OUGHT(!forever->proposal()->limits.until.has_value());
}

// The key window keeps the key covered until Show, and Show turns into Hide. Copy puts a ready
// message on the clipboard: with the address from the world when the router opened the port or the
// port from the options is held, with the key alone otherwise; the last row says it was copied, or
// what to do without a clipboard.
TRIAL("Sharing windows: the key window covers the key and copies a ready message") {
    twa::ui::Invited invited;

    invited.key = "k7m2-a8x3q-7hp2k";
    invited.scope = {stdfs::path{"/filmy"} / "Heat (1995)", stdfs::path{"/filmy"} / "Ronin (1998)"};
    invited.limits.until = noon + 24h * 7;

    const auto pocket = std::make_shared<Pocket>();

    Desk desk;
    const auto window = std::make_shared<twa::ui::KeyDialog>(
        invited, twa::ui::Reach{{"192.168.1.20:50000"}, {"203.0.113.7:50000"}, true, false, true}, talcite::Seam<talcite::Clipboard>{pocket});

    desk.opened(window);

    OUGHT(!desk.says(invited.key));
    OUGHT(desk.says("Heat (1995), Ronin (1998)"));
    OUGHT(desk.says("until " + twa::ui::cells::moment(noon + 24h * 7) + " · 1 computer"));
    OUGHT(desk.says("192.168.1.20:50000"));
    OUGHT(!desk.says("The router did not open a port"));

    picked(*window, "Show");

    OUGHT(desk.says(invited.key));
    OUGHT(desk.says("Hide"));

    picked(*window, "Hide");

    OUGHT(!desk.says(invited.key));

    picked(*window, "Copy");

    SAME(pocket->kept, std::optional<std::string>{"Invitation to twa: key k7m2-a8x3q-7hp2k, address 203.0.113.7:50000"});
    OUGHT(desk.says("Copied to the clipboard."));
    OUGHT(desk.modals->current() == window.get());

    // What was copied is what Accept invitation reads back.
    const twa::share::Handed read = twa::share::handed(*pocket->kept);

    OUGHT(read.key == twa::share::heard(invited.key));
    SAME(read.reaches, std::vector<std::string>{"203.0.113.7:50000"});

    // A closed port: the key alone, and the warning; no clipboard: what to do instead.
    Desk other;
    const auto closed = std::make_shared<twa::ui::KeyDialog>(invited, twa::ui::Reach{{}, {"203.0.113.7:50000"}, true, false, false},
                                                             talcite::Seam<talcite::Clipboard>{});

    other.opened(closed);

    OUGHT(other.says("The router did not open a port"));
    SAME(closed->message(), std::string{"Invitation to twa: key k7m2-a8x3q-7hp2k"});

    picked(*closed, "Copy");

    OUGHT(other.says("Could not copy"));

    // A port from the options held by another program: a forwarding on the router for it reaches
    // nothing, and the window says so.
    Desk busy;
    const auto moved = std::make_shared<twa::ui::KeyDialog>(
        invited, twa::ui::Reach{{}, {"203.0.113.7:50000"}, true, false, true, std::uint16_t{4000}}, talcite::Seam<talcite::Clipboard>{});

    busy.opened(moved);

    OUGHT(busy.says("Port 4000 from the options is taken"));
    OUGHT(!busy.says("The router did not open a port"));

    // The port from the options held, an address from the world and no port from the router: the
    // window says the address works once that port is forwarded by hand, and Copy gives it. Without
    // an address from the world, or behind CGNAT, it stays as before.
    Desk forwarded;
    const auto handmade = std::make_shared<twa::ui::KeyDialog>(
        invited, twa::ui::Reach{{}, {"203.0.113.9:9418"}, true, false, false, std::nullopt, std::uint16_t{9418}},
        talcite::Seam<talcite::Clipboard>{});

    forwarded.opened(handmade);

    OUGHT(forwarded.says("The address works if port 9418"));
    OUGHT(!forwarded.says("may not work"));
    SAME(handmade->message(), std::string{"Invitation to twa: key k7m2-a8x3q-7hp2k, address 203.0.113.9:9418"});

    Desk nowhere;
    const auto unseen = std::make_shared<twa::ui::KeyDialog>(
        invited, twa::ui::Reach{{}, {}, true, false, false, std::nullopt, std::uint16_t{9418}}, talcite::Seam<talcite::Clipboard>{});

    nowhere.opened(unseen);

    OUGHT(nowhere.says("may not work"));
    OUGHT(!nowhere.says("The address works"));
    SAME(unseen->message(), std::string{"Invitation to twa: key k7m2-a8x3q-7hp2k"});

    Desk carried;
    const auto behind = std::make_shared<twa::ui::KeyDialog>(
        invited, twa::ui::Reach{{}, {"203.0.113.9:9418"}, true, true, false, std::nullopt, std::uint16_t{9418}},
        talcite::Seam<talcite::Clipboard>{});

    carried.opened(behind);

    OUGHT(carried.says("nobody gets here"));
    OUGHT(!carried.says("The address works"));
    SAME(behind->message(), std::string{"Invitation to twa: key k7m2-a8x3q-7hp2k"});

    // An invitation without a scope only makes friends; no answer from the daemon, no addresses.
    invited.scope.clear();

    Desk third;
    const auto friendly = std::make_shared<twa::ui::KeyDialog>(invited, twa::ui::Reach{}, talcite::Seam<talcite::Clipboard>{});

    third.opened(friendly);

    OUGHT(third.says("a friendship, no files"));
    OUGHT(third.says("The sharing service gave no addresses."));
}

// A message pasted from anywhere: the words of the sentence do not matter, punctuation around the
// key and the addresses goes, an IPv6 host keeps its brackets, repeats count once, and a text
// without a key gives none.
TRIAL("Sharing windows: the key and the addresses are read out of a message") {
    const twa::share::Key key = twa::share::coined(twa::share::Alphabet::letters, {});
    const std::string spelled = twa::share::spelled(key);

    const twa::share::Handed polish = twa::share::handed("Zaproszenie do twa: klucz „" + spelled + "”, adres 203.0.113.7:50000, [2001:db8::7]:50000; 203.0.113.7:50000.");

    OUGHT(polish.key == std::optional<twa::share::Key>{key});
    SAME(polish.reaches, (std::vector<std::string>{"203.0.113.7:50000", "[2001:db8::7]:50000"}));

    const twa::share::Handed japanese = twa::share::handed("twa への招待: キー " + spelled + " アドレス nas.local:50000");

    OUGHT(japanese.key == std::optional<twa::share::Key>{key});
    SAME(japanese.reaches, std::vector<std::string>{"nas.local:50000"});

    const twa::share::Handed none = twa::share::handed("twa: key nie-klucz, address 203.0.113.7");

    OUGHT(!none.key.has_value());
    OUGHT(none.reaches.empty());

    // The first key counts.
    const twa::share::Key other = twa::share::coined(twa::share::Alphabet::digits, {});

    OUGHT(twa::share::handed(spelled + " " + twa::share::spelled(other)).key == std::optional<twa::share::Key>{key});

    // Brackets around an address go, those of an IPv6 host stay.
    SAME(twa::share::handed("(nas.local:50000) <[2001:db8::7]:50000>").reaches,
         (std::vector<std::string>{"nas.local:50000", "[2001:db8::7]:50000"}));

    // More than two shared items: the first two and how many more.
    SAME(twa::ui::cells::items({"/filmy/Heat (1995)", "/filmy/Ronin (1998)", "/filmy/Seriale", "/filmy/Inne"}),
         std::string{"Heat (1995), Ronin (1998) +2"});
}

// The last row follows every key: the number of computers as typed (none is any number), a wrong
// number or no kind of files says so at once, and the validity's hint follows the list. The
// alphabet list shows an example key of its own.
TRIAL("Sharing windows: the invitation sums itself up while it is filled in") {
    Desk desk;
    const auto window = std::make_shared<twa::ui::InviteDialog>(std::vector<stdfs::path>{stdfs::path{"/filmy"} / "Heat (1995)"}, noon);

    desk.opened(window);

    const std::vector<talcite::ui::Field*> typed = all<talcite::ui::Field>(*window);
    const std::vector<talcite::ui::Select*> chosen = all<talcite::ui::Select>(*window);
    const std::vector<talcite::ui::Tick*> ticks = all<talcite::ui::Tick>(*window);

    if (typed.size() != 5 || chosen.size() != 2 || ticks.size() != 6) return ::tal::testing::fell(__FILE__, __LINE__, "unexpected window");

    // A key goes to the field with the focus, and the window hears it after the field.
    const auto pressed = [&desk](talcite::ui::Key one) {
        talcite::ui::KeyEvent what{one};

        (void)desk.dispatch(what);
    };

    OUGHT(desk.says("e.g. k7m2-a8x3q-7hp2k"));

    typed[1]->focus();
    pressed(talcite::ui::Key{talcite::ui::Code::backspace});

    OUGHT(desk.says("any number of computers, for a week"));

    pressed(talcite::ui::Key{U'3'});

    OUGHT(desk.says("3 computers, for a week"));

    pressed(talcite::ui::Key{talcite::ui::Code::backspace});
    pressed(talcite::ui::Key{U'0'});

    OUGHT(desk.says("Limits take whole numbers above zero."));

    pressed(talcite::ui::Key{talcite::ui::Code::backspace});
    pressed(talcite::ui::Key{U'3'});
    chosen[0]->which(4);
    chosen[1]->which(2);
    pressed(talcite::ui::Key{talcite::ui::Code::end});

    OUGHT(desk.says("3 computers, with no end"));
    OUGHT(desk.says("never ends"));
    OUGHT(desk.says("e.g. 4821-30957-11846-27305"));

    for (std::size_t at = 0; at < 5; ++at) ticks[at]->ticked(false);

    ticks[0]->pick();

    OUGHT(desk.says("3 computers, with no end"));

    ticks[0]->pick();

    OUGHT(desk.says("Tick at least one kind of files."));
}

// In every language the sharing windows fit in 80 columns: every button and switch in full (the row
// of buttons wraps to a second line) and every sentence about an empty list. With seven buttons the
// last ones can slip past the edge, and German and French sentences are the longest. The key
// window's warnings wrap, so only that they are there counts.
TRIAL("Sharing windows: they fit in 80 columns in every language") {
    talcite::Loop loop;

    // English comes back however the trial ends, so that a window that does not fit does not leave
    // its language to the trials after it.
    struct English {
        talcite::Loop& loop;

        // Reads English back.
        ~English() { (void)outcome(loop, twa::Lang::instance().read("en-US")); }
    } english{loop};

    std::vector<std::string> tongues;
    std::error_code why;

    for (const auto& file : stdfs::directory_iterator{stdfs::path{__FILE__}.parent_path().parent_path() / "lang", why})
        if (file.path().extension() == ".json") tongues.push_back(talcite::fs::to_string(file.path().stem()));

    OUGHT(tongues.size() >= 14);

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

    twa::ui::Invited invited;

    invited.key = "k7m2-a8x3q-7hp2k";
    invited.limits.until = noon + 24h * 7;

    twa::share::Invitation busy;

    busy.id = "czynne";
    busy.name = "Dla Ani";
    busy.scope = {"/filmy/Heat (1995)"};
    busy.limits.until = noon + 24h * 6;
    busy.key = twa::share::Key{"ka12", "slowo"};

    for (const std::string& key : tongues) {
        std::optional<Bundled> tongue;

        if (key != "en-US") tongue.emplace(key);

        SAME(outcome(loop, twa::Lang::instance().read(key)), std::string{});

        const twa::Lang& said = twa::Lang::instance();

        const std::vector<std::pair<std::shared_ptr<talcite::ui::Form>, std::vector<std::string>>> windows{
            {std::make_shared<SharingDialog>(twa::ui::Seen{{}, {}, {}, noon}, SharingDialog::Page::invitations, "Heat (1995)"),
             {said.get("invitations", "empty"), said.get("invitations", "empty_more"), said.get("hub", "friends", "text")}},
            {std::make_shared<SharingDialog>(twa::ui::Seen{{busy}, {}, {}, noon}, SharingDialog::Page::invitations, ""),
             {said.get("invitations", "paused", "text"), said.get("invitations", "state", "active")}},
            {std::make_shared<SharingDialog>(twa::ui::Seen{{}, {}, {}, noon}, SharingDialog::Page::received, ""),
             {said.get("received", "empty"), said.get("received", "empty_more")}},
            {std::make_shared<SharingDialog>(twa::ui::Seen{{}, {}, {known}, noon}, SharingDialog::Page::friends, ""),
             {filled(said.get("friends", "print"), {known.print}), said.get("friends", "bond", "agreed")}},
            {std::make_shared<SharingDialog>(twa::ui::Seen{{}, {}, {}, noon}, SharingDialog::Page::friends, ""),
             {said.get("friends", "empty"), said.get("friends", "empty_more")}},
            {std::make_shared<twa::ui::InviteDialog>(std::vector<stdfs::path>{"/filmy/Heat (1995)"}, noon),
             {said.get("invite", "friendship", "text"), said.get("invite", "limits"), said.get("invite", "name_hint")}},
            {std::make_shared<twa::ui::KeyDialog>(invited, twa::ui::Reach{{"192.168.1.20:50000"}, {"203.0.113.7:50000"}, true, false, false},
                                                  talcite::Seam<talcite::Clipboard>{}),
             {said.get("sharing", "hint"), said.get("sharing", "friendship_only"), "203.0.113.7:50000"}},
            {std::make_shared<twa::ui::KeyDialog>(invited, twa::ui::Reach{{}, {"203.0.113.7:50000"}, true, true, false},
                                                  talcite::Seam<talcite::Clipboard>{}),
             {"CGNAT"}},
            {std::make_shared<twa::ui::AcceptDialog>(std::vector<stdfs::path>{"/filmy"}),
             {said.get("accept", "befriend", "text"), said.get("accept", "show", "text"), said.get("accept", "key_hint")}},
            {std::make_shared<twa::ui::BefriendDialog>(), {said.get("befriend", "name"), said.get("befriend", "key_hint")}},
            {std::make_shared<twa::ui::BoxesDialog>(std::vector<twa::ui::FriendBox>{boxed}, std::string{boxed.box.id}),
             {said.get("boxes", "way", "both"), said.get("boxes", "course", "proposed"), said.get("boxes", "nowhere")}},
            {std::make_shared<twa::ui::BoxesDialog>(std::vector<twa::ui::FriendBox>{}), {said.get("boxes", "empty")}},
            {std::make_shared<twa::ui::OfferDialog>(stdfs::path{"/filmy"},
                                                     std::vector<std::pair<std::string, std::string>>{{"nas", "NAS"}}),
             {said.get("boxes", "way", "sending"), said.get("boxes", "friend_label")}}};

        for (const auto& [window, texts] : windows) {
            Desk desk;

            desk.modals->open(window);

            const talcite::Snapshot shown = desk.render({{0, 0}, {80, 25}});

            std::vector<std::string> wanted = texts;

            for (talcite::ui::Button* one : all<talcite::ui::Button>(*window)) wanted.push_back(one->text());
            for (talcite::ui::Tick* one : all<talcite::ui::Tick>(*window)) wanted.push_back(one->text());

            for (const std::string& each : wanted)
                if (!anywhere(shown, each)) ::tal::testing::fell(__FILE__, __LINE__, key + ": does not fit: " + each);
        }
    }

    SAME(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
}
