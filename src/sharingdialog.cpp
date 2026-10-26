#include "twa/sharingdialog.hpp"

#include <array>
#include <cstddef>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/float.hpp"
#include "talcite/row.hpp"
#include "talcite/tab.hpp"
#include "talcite/tabs.hpp"
#include "twa/lang.hpp"
#include "twa/layout.hpp"
#include "dialogs.hpp"
#include "hotkey.hpp"

// The sharing window, one for everything that crosses to other computers: the invitations given,
// what was received, the friends, each on its own tab (`talcite::ui::Tabs`). Every page has the
// same build: the list, two lines about the row under the cursor, a switch for its state, the deeds
// on the row. The last row of the window holds what makes a new record on the page shown (Share…,
// Accept invitation…, Invite a friend… and Add with a key…), what the last deed did, and Close.
// The window stays open after a deed: the pages and the new buttons only say what was chosen
// (`InvitationEvent`, `FetchEvent`, `FriendEvent`), the screen asks the daemon, and the window is
// refreshed with the answer (`refreshed`) and says what happened (`told`). The Received tab counts
// the downloads that are done and wait to go into a library.
namespace twa::ui {

namespace {

// The keys of the tabs in `Lang`, in the order of `Page`.
constexpr std::array<const char*, 3> named{"invitations", "received", "friends"};

// The downloads done and not yet put away: what the Received tab counts.
std::size_t waiting_of(const Seen& seen) {
    std::size_t made = 0;

    for (const share::Glance& one : seen.received)
        if (share::stage(one.fetch) == share::Stage::done) ++made;

    return made;
}

}

struct SharingDialog::Held {
    std::shared_ptr<talcite::ui::Tabs> tabs;
    std::array<std::shared_ptr<talcite::ui::Tab>, 3> tab;
    std::shared_ptr<InvitationsPage> invitations;
    std::shared_ptr<ReceivedPage> received;
    std::shared_ptr<FriendsPage> friends;
    std::array<std::vector<std::shared_ptr<talcite::ui::Button>>, 3> news;
    std::shared_ptr<talcite::ui::Row> newer;
    std::shared_ptr<talcite::ui::Span> status;

    // The names of the tabs, Received with the count of what waits.
    void named_tabs(const Seen& seen) {
        const Lang& said = Lang::instance();
        const std::size_t waiting = waiting_of(seen);

        for (std::size_t at = 0; at < tab.size(); ++at) {
            const std::string& name = said.get("hub", named[at], "text");

            tab[at]->text(at == 1 && waiting > 0 ? filled(said.get("hub", "counted"), {name, std::to_string(waiting)}) : name);
        }
    }

    // Only the new buttons of the page shown stand in the last row, so the others' letters do
    // nothing.
    void renewed() {
        newer->children().clear();

        for (const std::shared_ptr<talcite::ui::Button>& one : news[tabs->which()]) newer->children().add(one);
    }
};

// Builds the window over what was seen, with the page `shown` up. `pointed` names what the panel
// points at, for the Share button; empty when nothing is.
SharingDialog::SharingDialog(const Seen& seen, Page shown, std::string pointed)
    : Hooked<talcite::ui::Form>(Lang::instance().get("hub", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.invitations = std::make_shared<InvitationsPage>(seen);
    kept.received = std::make_shared<ReceivedPage>(seen);
    kept.friends = std::make_shared<FriendsPage>(seen);
    kept.tabs = std::make_shared<talcite::ui::Tabs>();

    const std::array<std::shared_ptr<talcite::ui::Node>, 3> pages{kept.invitations, kept.received, kept.friends};

    for (std::size_t at = 0; at < pages.size(); ++at) {
        kept.tab[at] = std::make_shared<talcite::ui::Tab>(said.get("hub", named[at], "text"));

        hotkeyed(kept.tab[at]->keys(), said.get("hub", named[at], "key"));

        // An empty row between the strip and the list.
        const auto page = std::make_shared<talcite::ui::Column>();

        page->children().add({std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}), pages[at]});
        kept.tab[at]->children().add(page);
    }

    kept.tabs->children().add({kept.tab[0], kept.tab[1], kept.tab[2]});
    kept.tabs->which(static_cast<std::size_t>(shown));
    kept.named_tabs(seen);

    body()->children().add(padded(kept.tabs, 1));

    // The new buttons: Share names what the panel points at.
    const auto share = keyed(said, "invitations", "share");

    if (!pointed.empty()) share->text(filled(said.get("invitations", "share_named"), {pointed}));

    kept.news[0] = {share};
    kept.news[1] = {keyed(said, "received", "accept")};
    kept.news[2] = {keyed(said, "friends", "invite"), keyed(said, "friends", "add")};

    kept.newer = std::make_shared<talcite::ui::Row>(1);
    kept.status = std::make_shared<HintStatus>();

    const auto close = keyed(said, "hub", "close");
    const auto right = std::make_shared<talcite::ui::Right>();

    right->children().add(close);

    const auto last = std::make_shared<talcite::ui::Row>(2);

    last->children().add({kept.newer, kept.status, right});
    footer()->children().add(padded(last, 0));

    kept.renewed();

    keep(helpful(*this, "sharing"));
    keep(escapable(*this));

    closes(*close);

    for (const std::shared_ptr<talcite::ui::Tab>& one : kept.tab)
        keep(one->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            kept_->renewed();

            return false;
        }));

    keep(share->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        (void)trigger(InvitationEvent{InvitationsPage::Answer{InvitationsPage::Answer::Act::share, {}, {}, std::nullopt}});

        return true;
    }));

    keep(kept.news[1].front()->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        (void)trigger(FetchEvent{ReceivedPage::Answer{ReceivedPage::Answer::Act::accept, {}}});

        return true;
    }));

    keep(kept.news[2][0]->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        (void)trigger(FriendEvent{FriendsPage::Answer{FriendsPage::Answer::Act::invite, {}, {}, false}});

        return true;
    }));

    keep(kept.news[2][1]->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        (void)trigger(FriendEvent{FriendsPage::Answer{FriendsPage::Answer::Act::add, {}, {}, false}});

        return true;
    }));
}

SharingDialog::~SharingDialog() = default;

// A fresh picture from the daemon on every page; the cursors stay on their records.
void SharingDialog::refreshed(const Seen& seen) {
    kept_->invitations->refreshed(seen);
    kept_->received->refreshed(seen);
    kept_->friends->refreshed(seen);
    kept_->named_tabs(seen);
}

// What the last deed did, in the last row.
void SharingDialog::told(const std::string& text) { kept_->status->text(text); }

// Shows the page `one`.
void SharingDialog::shown(Page one) {
    kept_->tabs->which(static_cast<std::size_t>(one));
}

// Shows the page `one` with the cursor on the record `id` (a download just accepted).
void SharingDialog::sought(Page one, const std::string& id) {
    shown(one);

    if (one == Page::invitations) kept_->invitations->seek(id);
    if (one == Page::received) kept_->received->seek(id);
    if (one == Page::friends) kept_->friends->seek(id);
}

// The page shown.
SharingDialog::Page SharingDialog::shown() const { return static_cast<Page>(kept_->tabs->which()); }

}
