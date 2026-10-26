#include "twa/friendspage.hpp"

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/grid.hpp"
#include "talcite/row.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "twa/records.hpp"
#include "cells.hpp"
#include "dialogs.hpp"
#include "messages.hpp"
#include "prompts.hpp"

// The Friends page of the sharing window: one row per friend (the name, marked where it is the
// user's own computer, the state and when it last talked), under the list the fingerprint of the
// shared secret to compare aloud, or why it is not there yet, and the way to the friend; the This
// is my computer switch, and the deeds: Call now, Mailboxes… (the default), Rename… and Remove…
// (which asks first). The page only says what the user chose (`FriendEvent`); the screen asks the
// daemon and refreshes the page.
namespace twa::ui {

namespace {

// The columns' widths: the state and the last talk; the name gets the rest.
constexpr int bond_wide = 20;
constexpr int seen_wide = 18;

// The strings joined with ", ".
std::string joined(const std::vector<std::string>& these) {
    std::string made;

    for (const std::string& one : these) made += (made.empty() ? "" : ", ") + one;

    return made;
}

}

struct FriendsPage::Held {
    Seen seen;

    std::shared_ptr<Records> records;
    std::shared_ptr<talcite::ui::Tick> mine;
    std::shared_ptr<talcite::ui::Button> call;
    std::shared_ptr<talcite::ui::Button> boxes;
    std::shared_ptr<talcite::ui::Button> rename;
    std::shared_ptr<talcite::ui::Button> remove;

    // The friend under the cursor, or nothing in an empty list.
    [[nodiscard]] const Acquainted* current() const {
        const std::optional<std::size_t> at = records->which();

        return at ? &seen.friends[*at] : nullptr;
    }

    // Lists the friends, one row each, keeping the cursor on the same friend.
    void listed() {
        const Lang& said = Lang::instance();

        std::vector<Record> made;

        for (const Acquainted& one : seen.friends) {
            const std::string name = one.known.mine ? filled(said.get("friends", "mine_mark"), {one.known.name}) : one.known.name;

            made.push_back({one.known.id,
                            talcite::ui::TableRow{talcite::ui::TableCell{name, {}},
                                                  talcite::ui::TableCell{said.get("friends", "bond", std::string{share::named(one.bond)}), {}},
                                                  talcite::ui::TableCell{one.known.seen ? cells::ago(*one.known.seen, seen.now) : std::string{"—"}, {}}}});
        }

        records->listed(std::move(made));
    }

    // Follows the cursor: the fingerprint or why there is none, the way to the friend, the switch,
    // and Call now only for an agreed friendship.
    void followed() {
        const Lang& said = Lang::instance();
        const Acquainted* one = current();

        if (one == nullptr) {
            records->line(0, said.get("friends", "empty"));
            records->line(1, said.get("friends", "empty_more"));
        } else {
            if (one->bond == share::Bond::agreed) records->line(0, filled(said.get("friends", "print"), {one->print}));
            else if (one->bond == share::Bond::refused) records->line(0, filled(said.get("friends", "refused"), {reason_of(one->known.refusal)}));
            else records->line(0, filled(said.get("friends", "asking"), {one->known.key.label}));

            if (!one->known.trouble.empty()) records->line(1, filled(said.get("friends", "trouble"), {reason_of(one->known.trouble)}));
            else if (!one->known.reaches.empty()) records->line(1, filled(said.get("friends", "reaches"), {joined(one->known.reaches)}));
            else records->line(1, said.get("friends", "nearby"));
        }

        const bool agreed = one != nullptr && one->bond == share::Bond::agreed;

        mine->ticked(one != nullptr && one->known.mine);
        mine->enabled(agreed);
        call->enabled(agreed);
        rename->enabled(one != nullptr);
        remove->enabled(one != nullptr);
    }
};

// Builds the page over what was seen, with the cursor on the first friend.
FriendsPage::FriendsPage(const Seen& seen) : kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.seen = seen;

    kept.records = std::make_shared<Records>(
        std::vector<talcite::ui::TableColumn>{talcite::ui::TableColumn{said.get("friends", "name"), 0, talcite::ui::Justify::left},
                                              talcite::ui::TableColumn{said.get("friends", "bond_column"), bond_wide, talcite::ui::Justify::left},
                                              talcite::ui::TableColumn{said.get("friends", "seen_column"), seen_wide, talcite::ui::Justify::right}},
        2);

    kept.mine = ticked(said, "friends", "mine", false);
    kept.call = keyed(said, "friends", "call");
    kept.boxes = keyed(said, "friends", "boxes");
    kept.rename = keyed(said, "friends", "rename");
    kept.remove = keyed(said, "friends", "remove");

    kept.boxes->primary(true);

    const auto deeds = std::make_shared<talcite::ui::Row>(1);

    deeds->children().add({kept.call, kept.boxes, kept.rename, kept.remove});

    children().add({kept.records, kept.mine, std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}), deeds});

    kept.listed();

    kept.followed();

    keep(kept.records->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->followed();

        return false;
    }));

    // A double click on a row does the default deed, as Enter does.
    keep(kept.records->on<talcite::ui::DoubleClickEvent>([this](talcite::ui::DoubleClickEvent&) {
        kept_->boxes->pick();

        return true;
    }));

    // The deed on the current friend, said to whoever listens above; Mailboxes needs no friend.
    const auto said_to = [this](Answer::Act act) {
        const Acquainted* one = kept_->current();

        if (one == nullptr && act != Answer::Act::boxes) return;

        (void)trigger(FriendEvent{Answer{act, one != nullptr ? one->known.id : std::string{}, one != nullptr ? one->known.name : std::string{},
                                         kept_->mine->ticked()}});
    };

    keep(kept.call->on<talcite::ui::PickEvent>([said_to](talcite::ui::PickEvent&) {
        said_to(Answer::Act::call);

        return true;
    }));

    keep(kept.boxes->on<talcite::ui::PickEvent>([said_to](talcite::ui::PickEvent&) {
        said_to(Answer::Act::boxes);

        return true;
    }));

    // The switch says what it now shows.
    keep(kept.mine->on<talcite::ui::PickEvent>([said_to](talcite::ui::PickEvent&) {
        said_to(Answer::Act::mine);

        return true;
    }));

    // A new name in a window with one field; an empty one or none changes nothing.
    keep(kept.rename->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const Acquainted* one = kept_->current();
        talcite::ui::Modals* modals = layered(*this);

        if (one == nullptr || modals == nullptr) return true;

        const Lang& words = Lang::instance();
        const auto asking = std::make_shared<Prompt>(words.get("friends", "rename_title"), words.get("befriend", "name"), one->known.name);
        const std::weak_ptr<Prompt> weak = asking;
        const std::string id = one->known.id;

        asking->keep(asking->on<talcite::ui::CloseEvent>([this, weak, id](talcite::ui::CloseEvent&) {
            const auto kept = weak.lock();

            if (kept && kept->changed()) (void)trigger(FriendEvent{Answer{Answer::Act::rename, id, kept->value(), false}});

            return false;
        }));

        modals->open(asking);

        return true;
    }));

    // Removing erases the shared secret and tells the other side, so it asks first, with Cancel as
    // the answer of Enter.
    keep(kept.remove->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const Acquainted* one = kept_->current();
        talcite::ui::Modals* modals = layered(*this);

        if (one == nullptr || modals == nullptr) return true;

        const Lang& words = Lang::instance();
        const Answer wanted{Answer::Act::remove, one->known.id, one->known.name, false};
        const auto asking = confirmed(*modals, words.get("unfriending", "title"), filled(words.get("unfriending", "asked"), {one->known.name}),
                                      "unfriending", "remove");
        const std::weak_ptr<Confirm> weak = asking;

        asking->keep(asking->on<talcite::ui::CloseEvent>([this, weak, wanted](talcite::ui::CloseEvent&) {
            const auto kept = weak.lock();

            if (kept && kept->agreed()) (void)trigger(FriendEvent{wanted});

            return false;
        }));

        return true;
    }));
}

FriendsPage::~FriendsPage() = default;

// Shows a fresh picture from the daemon; the cursor stays on the same friend when it is still
// listed.
void FriendsPage::refreshed(const Seen& seen) {
    kept_->seen = seen;
    kept_->listed();
    kept_->followed();
}

// Puts the cursor on the friend with the id `id`, when it is listed.
void FriendsPage::seek(const std::string& id) {
    kept_->records->seek(id);
    kept_->followed();
}

}
