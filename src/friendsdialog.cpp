#include "twa/friendsdialog.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/span.hpp"
#include "talcite/table.hpp"
#include "twa/lang.hpp"
#include "twa/receiveddialog.hpp"
#include "cells.hpp"
#include "dialogs.hpp"

// The friends window: one row per friend with the name (marked "my computer" where it applies), the
// state and the last talk, and below the list the key's fingerprint for comparing aloud plus what is
// known about the way to the friend: the addresses or the last trouble. Buttons: Invite a friend (a
// code to pass on), Add with a code (from a friend), Rename, My computer, Call now, Remove, and
// Mailboxes shared with friends. The window only gives back an answer; the action belongs to the
// screen, and an event from the daemon refreshes the list with the cursor on the same friend.
namespace twa::ui {

namespace {

// The state named `name`, or nothing for a name that is not a state.
std::optional<share::Bond> bond_of(const std::string& name) {
    for (const share::Bond one : {share::Bond::asking, share::Bond::agreed, share::Bond::refused})
        if (share::named(one) == name) return one;

    return std::nullopt;
}

// The string held by `one`, or empty when it is missing or not a string.
std::string text_of(const talcite::json::Value* one) {
    return one != nullptr && one->string() != nullptr ? *one->string() : std::string{};
}

// The texts joined with commas.
std::string joined(const std::vector<std::string>& these) {
    std::string made;

    for (const std::string& one : these) made += (made.empty() ? "" : ", ") + one;

    return made;
}

}

// The friends from the daemon's list, each with its state and fingerprint. Entries that are not a
// proper friend or carry an unknown state are skipped.
std::vector<Acquainted> acquainted_of(const talcite::json::Value* list) {
    std::vector<Acquainted> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const talcite::json::Value& each : *list->array()) {
        std::optional<share::Friend> one = share::friend_of(each);
        const std::optional<share::Bond> bond = bond_of(text_of(talcite::json::member(each, "bond")));

        if (!one || !bond) continue;

        made.push_back(Acquainted{std::move(*one), *bond, text_of(talcite::json::member(each, "print"))});
    }

    return made;
}

struct FriendsDialog::Held {
    std::vector<Acquainted> friends;
    std::chrono::sys_seconds now{};

    std::shared_ptr<talcite::ui::Table> table;
    std::shared_ptr<std::vector<talcite::ui::TableRow>> rows = std::make_shared<std::vector<talcite::ui::TableRow>>();
    std::shared_ptr<talcite::ui::Span> print;
    std::shared_ptr<talcite::ui::Span> way;
    std::vector<std::pair<std::shared_ptr<talcite::ui::Button>, Answer::Act>> acts;

    std::optional<Answer> answer;

    // The index of the friend under the cursor, or nothing when the list is empty.
    [[nodiscard]] std::optional<std::size_t> current() const {
        const std::optional<std::size_t> at = table->which();

        return at && *at < friends.size() ? at : std::nullopt;
    }

    // Rebuilds the table rows from the friends.
    void listed() {
        const Lang& said = Lang::instance();

        rows->clear();

        for (const Acquainted& one : friends) {
            const std::string name = one.known.mine ? filled(said.get("friends", "mine_mark"), {one.known.name}) : one.known.name;

            rows->push_back(talcite::ui::TableRow{
                talcite::ui::TableCell{name, {}},
                talcite::ui::TableCell{said.get("friends", "bond", std::string{share::named(one.bond)}), {}},
                talcite::ui::TableCell{one.known.seen ? cells::stamped(*one.known.seen, now) : std::string{"—"}, {}}});
        }

        const std::shared_ptr<const std::vector<talcite::ui::TableRow>> all = rows;

        table->source(
            [all](std::size_t from, std::size_t most) {
                std::vector<talcite::ui::TableRow> made;

                for (std::size_t at = from; at < all->size() && made.size() < most; ++at) made.push_back((*all)[at]);

                return made;
            },
            all->size());
    }

    // Updates the two lines below the list for the friend under the cursor and enables the buttons
    // that fit it: Call now and My computer only for an agreed friendship, and Invite, Add and
    // Mailboxes always.
    void followed() {
        const Lang& said = Lang::instance();
        const std::optional<std::size_t> at = current();

        if (!at) {
            print->text(said.get("friends", "empty"));
            way->text(" ");
        } else {
            const Acquainted& one = friends[*at];

            if (one.bond == share::Bond::agreed) print->text(filled(said.get("friends", "print"), {one.print}));
            else if (one.bond == share::Bond::refused) print->text(filled(said.get("friends", "refused"), {reason_of(one.known.refusal)}));
            else print->text(filled(said.get("friends", "asking"), {one.known.code.label}));

            if (!one.known.trouble.empty()) way->text(filled(said.get("friends", "trouble"), {reason_of(one.known.trouble)}));
            else if (!one.known.reaches.empty()) way->text(filled(said.get("friends", "reaches"), {joined(one.known.reaches)}));
            else way->text(said.get("friends", "nearby"));
        }

        const share::Bond bond = at ? friends[*at].bond : share::Bond::refused;

        for (const auto& [button, act] : acts) {
            bool fits = at.has_value();

            if (act == Answer::Act::invite || act == Answer::Act::add || act == Answer::Act::boxes) fits = true;
            if (act == Answer::Act::call || act == Answer::Act::mine) fits = fits && bond == share::Bond::agreed;

            button->enabled(fits);
        }
    }
};

// Builds the window with the cursor on the friend whose id is `cursor`, when there is one.
FriendsDialog::FriendsDialog(std::vector<Acquainted> friends, std::chrono::sys_seconds now, std::optional<std::string> cursor)
    : Hooked<talcite::ui::Form>(Lang::instance().get("friends", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.friends = std::move(friends);
    kept.now = now;

    kept.table = std::make_shared<talcite::ui::Table>(talcite::ui::TableShape{true, true});
    kept.table->columns({talcite::ui::TableColumn{said.get("friends", "name"), 0, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("friends", "bond_column"), 16, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("friends", "seen_column"), 16, talcite::ui::Justify::right}});

    kept.listed();

    if (cursor) {
        const auto found = std::find_if(kept.friends.begin(), kept.friends.end(),
                                        [&cursor](const Acquainted& one) { return one.known.id == *cursor; });

        if (found != kept.friends.end()) kept.table->which(static_cast<std::size_t>(found - kept.friends.begin()));
    }

    const std::shared_ptr<const std::vector<talcite::ui::TableRow>> all = kept.rows;

    const auto box = std::make_shared<talcite::ui::Box>([all](talcite::ui::Size room) {
        return talcite::ui::Size{room.wide, std::clamp(static_cast<int>(all->size()) + 1, 4, std::max(room.high, 4))};
    });

    box->children().add(kept.table);

    kept.print = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.way = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.print->role("twa.hint");
    kept.way->role("twa.hint");

    body()->children().add(box);
    body()->children().add(kept.print);
    body()->children().add(kept.way);

    keep(helpful(*this, "sharing"));

    for (const auto& [key, act] : {std::pair{"invite", Answer::Act::invite}, std::pair{"add", Answer::Act::add},
                                   std::pair{"rename", Answer::Act::rename}, std::pair{"mine", Answer::Act::mine},
                                   std::pair{"call", Answer::Act::call}, std::pair{"remove", Answer::Act::remove},
                                   std::pair{"boxes", Answer::Act::boxes}})
        kept.acts.emplace_back(buttoned_as(*this, "friends", key), act);

    const auto shut = buttoned_as(*this, "friends", "leave");

    kept.followed();

    keep(kept.table->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->followed();

        return false;
    }));

    for (const auto& [button, act] : kept.acts) {
        keep(button->on<talcite::ui::PickEvent>([this, act = act](talcite::ui::PickEvent&) {
            const auto held = shared_from_this();
            const std::optional<std::size_t> at = kept_->current();

            kept_->answer = Answer{act, at ? kept_->friends[*at].known.id : std::string{}};
            close();

            return true;
        }));
    }

    keep(shut->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    }));

    keep(escapable(*this));
}

FriendsDialog::~FriendsDialog() = default;

// Replaces the list with a fresh one from the daemon, keeping the cursor on the same friend.
void FriendsDialog::refreshed(std::vector<Acquainted> friends, std::chrono::sys_seconds now) {
    Held& kept = *kept_;

    const std::optional<std::size_t> at = kept.current();
    const std::string id = at ? kept.friends[*at].known.id : std::string{};

    kept.friends = std::move(friends);
    kept.now = now;
    kept.listed();

    const auto found =
        std::find_if(kept.friends.begin(), kept.friends.end(), [&id](const Acquainted& one) { return one.known.id == id; });

    if (found != kept.friends.end()) kept.table->which(static_cast<std::size_t>(found - kept.friends.begin()));

    kept.followed();
}

// The button chosen and the friend it applies to, or nothing when the window was just closed.
std::optional<FriendsDialog::Answer> FriendsDialog::answer() const { return kept_->answer; }

}
