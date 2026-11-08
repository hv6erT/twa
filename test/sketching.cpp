#include "sketch.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <memory>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/clipboard.hpp"
#include "talcite/column.hpp"
#include "talcite/field.hpp"
#include "talcite/frame.hpp"
#include "talcite/fs.hpp"
#include "talcite/row.hpp"
#include "talcite/span.hpp"
#include "twa/acceptdialog.hpp"
#include "twa/befrienddialog.hpp"
#include "twa/boxesdialog.hpp"
#include "twa/card.hpp"
#include "twa/carddialog.hpp"
#include "twa/codecs.hpp"
#include "twa/extenddialog.hpp"
#include "twa/foundingdialog.hpp"
#include "twa/history.hpp"
#include "twa/historydialog.hpp"
#include "twa/identitydialog.hpp"
#include "twa/invitedialog.hpp"
#include "twa/keydialog.hpp"
#include "twa/librarydialog.hpp"
#include "twa/mailboxdialog.hpp"
#include "twa/mailboxesdialog.hpp"
#include "twa/offerdialog.hpp"
#include "twa/outcomedialog.hpp"
#include "twa/removaldialog.hpp"
#include "twa/roster.hpp"
#include "twa/finddialog.hpp"
#include "twa/settings.hpp"
#include "twa/sharingdialog.hpp"
#include "twa/sharelogin.hpp"
#include "twa/syncdialog.hpp"
#include "filterdialog.hpp"
#include "xml.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// The sketches in docs/ui (`*.ui.xml`) against the interfaces the code builds: every file has an
// interface that builds it here, every interface here has its file, and the two say the same. A
// change in an interface without a change in its file stops the trials, and the other way round.

namespace {

namespace stdfs = std::filesystem;

// The whole content of a file, or empty when it cannot be read.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// The filter window as the screen opens it: in a library root with the card part, the genres and
// age ratings of the cards, the glyphs of the marks and a tally; or in an ordinary folder.
std::shared_ptr<talcite::ui::Node> filter_window(bool shelved) {
    twa::ui::Sieving given;

    given.shelved = shelved;
    given.given.pattern = "*.mkv";
    given.given.only = true;
    given.genres = {"Crime", "Drama"};
    given.ratings = {"PG", "R"};
    given.signs = {"=", "+", "*", "?", "!", "."};
    given.tally = twa::ui::Tally{2, 4};

    return std::make_shared<twa::ui::FilterDialog>(std::move(given));
}

// The filter window in a library root.
std::shared_ptr<talcite::ui::Node> filter_window_library() { return filter_window(true); }

// The filter window in an ordinary folder.
std::shared_ptr<talcite::ui::Node> filter_window_folder() { return filter_window(false); }

// Noon of a fixed day, for windows that count time.
std::chrono::sys_seconds noon() { return std::chrono::sys_days{std::chrono::year{2026} / 10 / 7} + std::chrono::hours{12}; }

// The "Mailbox with a friend" window for a folder of films, with one friend.
std::shared_ptr<talcite::ui::Node> offer_window() {
    return std::make_shared<twa::ui::OfferDialog>(stdfs::path{"/filmy"}, std::vector<std::pair<std::string, std::string>>{{"nas", "NAS"}});
}

// The invitation window for one film, at noon of a fixed day.
std::shared_ptr<talcite::ui::Node> invite_window() {
    const Utc utc;

    return std::make_shared<twa::ui::InviteDialog>(std::vector<stdfs::path>{"/filmy/Heat (1995)"}, noon());
}

// The key window of an invitation for one film, a week from noon, with a closed port.
std::shared_ptr<talcite::ui::Node> key_window() {
    const Utc utc;

    twa::ui::Invited invited;

    invited.key = "k7m2-a8x3q-7hp2k";
    invited.scope = {"/filmy/Heat (1995)"};
    invited.limits.until = noon() + std::chrono::hours{24 * 7};

    return std::make_shared<twa::ui::KeyDialog>(std::move(invited), twa::ui::Reach{{"192.168.1.20:50000"}, {"203.0.113.7:50000"}, true, false, false},
                                                talcite::Seam<talcite::Clipboard>{});
}

// A new mailbox from a folder of films to a folder on the server.
std::shared_ptr<talcite::ui::Node> mailbox_window() {
    twa::mail::Mailbox box;

    box.here = "/filmy";
    box.there = "/srv/filmy";

    return std::make_shared<twa::ui::MailboxDialog>(std::move(box), false);
}

// The settings of a known library of films, without a history of its own.
std::shared_ptr<talcite::ui::Node> library_window() {
    twa::shelf::Library defaults{"/filmy"};

    defaults.tidy = twa::shelf::Tidy::plan;
    defaults.trash_days = 30;

    return std::make_shared<twa::ui::LibraryDialog>(twa::shelf::Library{"/filmy"}, twa::shelf::Den{}, twa::shelf::Hoard{}, defaults);
}

// A new library in a folder nothing is known about.
std::shared_ptr<talcite::ui::Node> founding_window() {
    return std::make_shared<twa::ui::FoundingDialog>(twa::shelf::Inspection{}, twa::shelf::Den{}, twa::shelf::Hoard{},
                                                     twa::shelf::Library{"/filmy"});
}

// The window to take a share, with one library of films to take it into.
std::shared_ptr<talcite::ui::Node> accept_window() { return std::make_shared<twa::ui::AcceptDialog>(std::vector<stdfs::path>{"/filmy"}); }

// The window to befriend a computer by its code.
std::shared_ptr<talcite::ui::Node> befriend_window() { return std::make_shared<twa::ui::BefriendDialog>(); }

// The window to correct what a film is, for a film with a title and a year.
std::shared_ptr<talcite::ui::Node> identity_window() {
    twa::shelf::Identity given;

    given.title = "Heat";
    given.years.from = 1995;

    return std::make_shared<twa::ui::IdentityDialog>("Heat (1995)", twa::shelf::Realm::film, given);
}

// The window to remove a library that has something in its trash.
std::shared_ptr<talcite::ui::Node> removal_window() {
    twa::shelf::Hoard hoard;

    hoard.entries = 12;
    hoard.trashed = 3;
    hoard.trash_bytes = 2048;
    hoard.kept = 2;

    return std::make_shared<twa::ui::RemovalDialog>(twa::shelf::Library{"/filmy"}, hoard);
}

// The editor's Find window.
std::shared_ptr<talcite::ui::Node> find_window() { return std::make_shared<twa::ui::FindDialog>(twa::ui::FindDialog::Mode::find); }

// The editor's Replace window.
std::shared_ptr<talcite::ui::Node> replace_window() {
    return std::make_shared<twa::ui::FindDialog>(twa::ui::FindDialog::Mode::replace);
}

// The list of mailboxes with friends, empty.
std::shared_ptr<talcite::ui::Node> boxes_window() { return std::make_shared<twa::ui::BoxesDialog>(std::vector<twa::ui::FriendBox>{}); }

// The sharing window with nothing in it yet, on the given page, with a film pointed at in the
// panel.
std::shared_ptr<talcite::ui::Node> sharing_window(twa::ui::SharingDialog::Page page) {
    return std::make_shared<twa::ui::SharingDialog>(twa::ui::Seen{{}, {}, {}, noon()}, page, "Heat (1995)");
}

// The sharing window on its Invitations page.
std::shared_ptr<talcite::ui::Node> invitations_window() { return sharing_window(twa::ui::SharingDialog::Page::invitations); }

// The sharing window on its Received page.
std::shared_ptr<talcite::ui::Node> received_window() { return sharing_window(twa::ui::SharingDialog::Page::received); }

// The sharing window on its Friends page.
std::shared_ptr<talcite::ui::Node> friends_window() { return sharing_window(twa::ui::SharingDialog::Page::friends); }

// Extending an invitation that expired an hour before noon in UTC.
std::shared_ptr<talcite::ui::Node> extend_window() {
    const Utc utc;

    return std::make_shared<twa::ui::ExtendDialog>("Weekend", noon() - std::chrono::hours{1}, noon());
}

// The list of mailboxes, empty.
std::shared_ptr<talcite::ui::Node> mailboxes_window() {
    return std::make_shared<twa::ui::MailboxesDialog>(std::vector<twa::mail::Mailbox>{}, std::map<std::string, std::size_t>{});
}


// The history of a library without entries.
std::shared_ptr<talcite::ui::Node> history_window() {
    return std::make_shared<twa::ui::HistoryDialog>(std::vector<twa::shelf::Entry>{}, stdfs::path{"/filmy"});
}

// The result of one drop-in into a library of films at noon in UTC: one film came, one was left
// unticked.
std::shared_ptr<talcite::ui::Node> outcome_window() {
    const Utc utc;
    const auto made = std::make_shared<twa::ui::OutcomeDialog>(stdfs::path{"/filmy"}, std::chrono::days{30});

    twa::ui::Dropping one;

    one.entry = 1;
    one.when = noon();
    one.into = "/filmy";
    one.arrivals.push_back(twa::ui::Arrival{"Heat (1995)", "Heat (1995)/", "/pobrane/Heat (1995).mkv", "Heat (1995)"});
    one.arrivals.back().part = 0;
    one.arrivals.push_back(twa::ui::Arrival{"film.mkv", {}, "/pobrane/film.mkv", {}, twa::ui::Fate::outside});

    made->gathered(std::move(one));

    return made;
}

// The synchronization window of a mailbox with nothing to do.
std::shared_ptr<talcite::ui::Node> sync_window() {
    twa::mail::Survey survey;

    survey.box.here = "/filmy";
    survey.box.there = "/srv/filmy";

    return std::make_shared<twa::ui::SyncDialog>(std::move(survey));
}

// The card of a film with a title and a year, in a library of films.
std::shared_ptr<talcite::ui::Node> card_window() {
    twa::shelf::Item item;

    item.card.identity.title = "Heat";
    item.card.identity.years = {1995, std::nullopt};
    item.path = stdfs::path{"/filmy"} / "Heat (1995)";
    item.content = item.path / "Heat (1995).mkv";
    item.nfo = item.path / "movie.nfo";

    return std::make_shared<twa::ui::CardDialog>(twa::Settings{}, item,
                                                 twa::shelf::Library{"/filmy", twa::shelf::Layout::jellyfin, twa::shelf::Realm::film},
                                                 twa::codecs::Xml{talcite::adapters::pugixml::codec()});
}

// The list of the open screens, two of them, the second one shown.
std::shared_ptr<talcite::ui::Node> roster_window() {
    return std::make_shared<twa::ui::Roster>(std::vector<std::string>{"Panels", "Editor: notes.txt"}, 1);
}

// The login to a network share that refused a password before, on a system that cannot keep it.
std::shared_ptr<talcite::ui::Node> login_window() {
    return std::make_shared<twa::ui::ShareLogin>("//nas/filmy", "guest", false, "Access denied.");
}

// Every interface that has a sketch, by the name of its file.
const std::map<std::string, std::shared_ptr<talcite::ui::Node> (*)()>& drawn() {
    static const std::map<std::string, std::shared_ptr<talcite::ui::Node> (*)()> made{
        {"FilterDialog.library.ui.xml", filter_window_library},
        {"AcceptDialog.ui.xml", accept_window},
        {"BefriendDialog.ui.xml", befriend_window},
        {"BoxesDialog.ui.xml", boxes_window},
        {"CardDialog.ui.xml", card_window},
        {"FilterDialog.folder.ui.xml", filter_window_folder},
        {"FoundingDialog.ui.xml", founding_window},
        {"ExtendDialog.ui.xml", extend_window},
        {"HistoryDialog.ui.xml", history_window},
        {"IdentityDialog.ui.xml", identity_window},
        {"InviteDialog.ui.xml", invite_window},
        {"KeyDialog.ui.xml", key_window},
        {"LibraryDialog.ui.xml", library_window},
        {"MailboxDialog.ui.xml", mailbox_window},
        {"MailboxesDialog.ui.xml", mailboxes_window},
        {"OfferDialog.ui.xml", offer_window},
        {"OutcomeDialog.ui.xml", outcome_window},
        {"RemovalDialog.ui.xml", removal_window},
        {"Roster.ui.xml", roster_window},
        {"FindDialog.find.ui.xml", find_window},
        {"FindDialog.replace.ui.xml", replace_window},
        {"ShareLogin.ui.xml", login_window},
        {"SharingDialog.friends.ui.xml", friends_window},
        {"SharingDialog.invitations.ui.xml", invitations_window},
        {"SharingDialog.received.ui.xml", received_window},
        {"SyncDialog.ui.xml", sync_window},
    };

    return made;
}

}

// The notation: an element per node named after its class, two spaces deeper per level, the text
// a node shows as its content, a frame's title as an attribute, the signs of markup as entities,
// and a node without children and text closed at once.
TRIAL("Sketch: a tree is written as elements named after its classes") {
    talcite::ui::Frame framed{"Okno <1>"};

    const auto column = std::make_shared<talcite::ui::Column>();
    const auto row = std::make_shared<talcite::ui::Row>();

    row->children().add(std::make_shared<talcite::ui::Span>("Matches 4 of 4"));
    row->children().add(std::make_shared<talcite::ui::Button>("OK & Go"));

    column->children().add(row);
    column->children().add(std::make_shared<talcite::ui::Field>(10, ""));

    framed.children().add(column);

    SAME(sketched(framed), std::string{"<Frame title=\"Okno &lt;1&gt;\">\n"
                                       "  <Column>\n"
                                       "    <Row>\n"
                                       "      <Span>Matches 4 of 4</Span>\n"
                                       "      <Button>OK &amp; Go</Button>\n"
                                       "    </Row>\n"
                                       "    <Field/>\n"
                                       "  </Column>\n"
                                       "</Frame>\n"});
}

// A file is compared without its comments, the blanks at the ends of lines and empty lines; the
// first line that differs is named with both versions.
TRIAL("Sketch: comments and blank lines do not count, a difference names its line") {
    const std::string file = "<!-- The window of the filter. -->\n"
                             "<Row>   \n"
                             "\n"
                             "  <Span>a</Span> <!-- the count -->\n"
                             "</Row>\n";

    OUGHT(!unlike(file, "<Row>\n  <Span>a</Span>\n</Row>\n").has_value());

    const std::optional<std::string> told = unlike(file, "<Row>\n  <Span>b</Span>\n</Row>\n");

    OUGHT(told.has_value());

    if (told) OUGHT(told->find("line 2") != std::string::npos && told->find("<Span>b</Span>") != std::string::npos);

    OUGHT(unlike(file, "<Row>\n  <Span>a</Span>\n</Row>\n<Span/>\n").has_value());
}

namespace {

// What the code builds, as the sketches write it on every system: a window shows paths with the
// system's own separator (Founding shows "Heat (1995)\\Heat (1995).mkv" on Windows), and a sketch
// is one file for all systems, written with "/".
std::string portable(std::string made) {
    if constexpr (stdfs::path::preferred_separator != '/') std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

}

// Every sketch in docs/ui has its interface here and says what the code builds; every interface
// here has its sketch. When they differ, or the file is missing, what the code builds now goes to a
// file in the temporary folder, to compare and to take over once the change is meant.
TRIAL("Sketch: the files in docs/ui say what the interfaces build") {
    std::set<std::string> files;
    std::error_code why;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{sketches(), why}) {
        const std::string name = talcite::fs::to_string(one.path().filename());

        if (name.ends_with(".ui.xml")) files.insert(name);
    }

    // Every difference is told and written aside before the trial fails, so one run shows them all.
    std::size_t differing = 0;

    for (const auto& [name, made] : drawn()) {
        const std::string actual = portable(sketched(*made()));
        const std::optional<std::string> told =
            files.contains(name) ? unlike(inside(sketches() / name), actual) : std::optional<std::string>{"there is no such file"};

        if (!told) continue;

        const stdfs::path aside = stdfs::temp_directory_path() / "twa-sketches" / name;

        stdfs::create_directories(aside.parent_path(), why);
        std::ofstream{aside, std::ios::binary} << actual;

        std::printf("        %s: %s\n        the code builds: %s\n", name.c_str(), told->c_str(), talcite::fs::to_string(aside).c_str());

        ++differing;
    }

    SAME(differing, std::size_t{0});

    for (const std::string& name : files) OUGHT(drawn().contains(name));
}
