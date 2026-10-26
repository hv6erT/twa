#include "twa/invitationspage.hpp"

#include <cstddef>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/grid.hpp"
#include "talcite/row.hpp"
#include "talcite/tick.hpp"
#include "twa/extenddialog.hpp"
#include "twa/lang.hpp"
#include "twa/records.hpp"
#include "twa/sizes.hpp"
#include "cells.hpp"
#include "dialogs.hpp"
#include "messages.hpp"

// The Invitations page of the sharing window: one row per invitation (name, state, how long it
// still works, what was taken), under the list two lines about the one under the cursor (what it
// shares, its key's label and the computers that took it; the last entry of its log), the Paused
// switch, and the deeds on the row: Show key (the default: Enter or a double click), Extend…,
// Revoke… (which asks first) and Remove from list (only for an invitation that ended). The page
// only says what the user chose (`InvitationEvent`); the screen asks the daemon, and the page is
// refreshed from the daemon's answer with the cursor on the same invitation (`refreshed`).
namespace twa::ui {

namespace {

// The columns' widths: the state, how long it works, what was taken; the name gets the rest.
constexpr int state_wide = 12;
constexpr int valid_wide = 16;
constexpr int taken_wide = 18;

// Whether the invitation ended for good: revoked, expired or used up. Only such a one leaves the
// list.
bool ended(share::State one) {
    return one == share::State::revoked || one == share::State::expired || one == share::State::exhausted;
}

// The strings joined with ", ".
std::string joined(const std::vector<std::string>& these) {
    std::string made;

    for (const std::string& one : these) made += (made.empty() ? "" : ", ") + one;

    return made;
}

}

struct InvitationsPage::Held {
    Seen seen;

    std::shared_ptr<Records> records;
    std::shared_ptr<talcite::ui::Tick> paused;
    std::shared_ptr<talcite::ui::Button> key;
    std::shared_ptr<talcite::ui::Button> extend;
    std::shared_ptr<talcite::ui::Button> revoke;
    std::shared_ptr<talcite::ui::Button> forget;

    // The invitation under the cursor, or nothing in an empty list.
    [[nodiscard]] const share::Invitation* current() const {
        const std::optional<std::size_t> at = records->which();

        return at ? &seen.invitations[*at] : nullptr;
    }

    // Lists the invitations, one row each with its state as of the moment seen, keeping the cursor
    // on the same invitation.
    void listed() {
        const Lang& said = Lang::instance();

        std::vector<Record> made;

        for (const share::Invitation& one : seen.invitations) {
            const share::State state = share::state(one, seen.now);
            const std::string used = filled(said.counted(one.use.files, "invitations", "used"),
                                            {std::to_string(one.use.files), spoken(one.use.bytes)});
            const std::string valid = ended(state) ? std::string{"—"}
                                      : one.limits.until ? cells::left(*one.limits.until, seen.now)
                                                         : said.get("invite", "endless");

            made.push_back({one.id,
                            talcite::ui::TableRow{talcite::ui::TableCell{one.name, {}},
                                                  talcite::ui::TableCell{said.get("invitations", "state", std::string{share::named(state)}), {}},
                                                  talcite::ui::TableCell{valid, {}}, talcite::ui::TableCell{used, {}}}});
        }

        records->listed(std::move(made));
    }

    // Follows the cursor: the two lines about the current invitation, the switch as its state is,
    // and only the deeds that fit it.
    void followed() {
        const Lang& said = Lang::instance();
        const share::Invitation* one = current();

        if (one == nullptr) {
            records->line(0, said.get("invitations", "empty"));
            records->line(1, said.get("invitations", "empty_more"));
        } else {
            std::vector<std::string> names;

            for (const std::string& person : one->use.persons)
                if (const std::string name = person_named(seen, person); !name.empty()) names.push_back(name);

            const std::string used = std::to_string(one->use.persons.size());
            std::string computers = one->limits.persons ? filled(said.get("invitations", "computers_of"), {used, std::to_string(*one->limits.persons)})
                                                        : filled(said.get("invitations", "computers"), {used});

            if (!names.empty()) computers += " (" + joined(names) + ")";

            const std::string shared = one->scope.empty() ? said.get("sharing", "friendship_only") : cells::items(one->scope);

            records->line(0, shared + " · " + filled(said.get("invitations", "key_label"), {one->key.label}) + " · " + computers);

            if (one->log.empty()) {
                records->line(1, {});
            } else {
                const share::Note& last = one->log.back();
                const std::string who = person_named(seen, last.who);

                records->line(1, filled(said.get("invitations", "last"), {who.empty() ? last.who : who, last.what, cells::ago(last.when, seen.now)}));
            }
        }

        const share::State state = one != nullptr ? share::state(*one, seen.now) : share::State::revoked;
        const bool there = one != nullptr;

        paused->ticked(there && (state == share::State::paused || state == share::State::stalled));
        paused->enabled(there && (state == share::State::active || state == share::State::paused || state == share::State::stalled));
        key->enabled(there && state != share::State::revoked);
        extend->enabled(there && state != share::State::revoked);
        revoke->enabled(there && state != share::State::revoked);
        forget->enabled(there && ended(state));
    }
};

// Builds the page over what was seen, with the cursor on the first invitation.
InvitationsPage::InvitationsPage(const Seen& seen) : kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.seen = seen;

    kept.records = std::make_shared<Records>(
        std::vector<talcite::ui::TableColumn>{
            talcite::ui::TableColumn{said.get("invitations", "name"), 0, talcite::ui::Justify::left},
            talcite::ui::TableColumn{said.get("invitations", "state_column"), state_wide, talcite::ui::Justify::left},
            talcite::ui::TableColumn{said.get("invitations", "valid_column"), valid_wide, talcite::ui::Justify::left},
            talcite::ui::TableColumn{said.get("invitations", "used_column"), taken_wide, talcite::ui::Justify::right}},
        2);

    kept.paused = ticked(said, "invitations", "paused", false);
    kept.key = keyed(said, "invitations", "key");
    kept.extend = keyed(said, "invitations", "extend");
    kept.revoke = keyed(said, "invitations", "revoke");
    kept.forget = keyed(said, "invitations", "forget");

    kept.key->primary(true);

    const auto deeds = std::make_shared<talcite::ui::Row>(1);

    deeds->children().add({kept.key, kept.extend, kept.revoke, kept.forget});

    children().add({kept.records, kept.paused, std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}), deeds});

    kept.listed();

    kept.followed();

    keep(kept.records->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->followed();

        return false;
    }));

    // A double click on a row does the default deed, as Enter does.
    keep(kept.records->on<talcite::ui::DoubleClickEvent>([this](talcite::ui::DoubleClickEvent&) {
        if (kept_->key->enabled()) kept_->key->pick();

        return true;
    }));

    // The deed on the current invitation, said to whoever listens above.
    const auto said_to = [this](Answer::Act act) {
        const share::Invitation* one = kept_->current();

        if (one == nullptr) return;

        (void)trigger(InvitationEvent{Answer{act, one->id, one->name, std::nullopt}});
    };

    keep(kept.key->on<talcite::ui::PickEvent>([said_to](talcite::ui::PickEvent&) {
        said_to(Answer::Act::key);

        return true;
    }));

    keep(kept.forget->on<talcite::ui::PickEvent>([said_to](talcite::ui::PickEvent&) {
        said_to(Answer::Act::forget);

        return true;
    }));

    // The switch says what it now shows: ticked pauses, unticked resumes.
    keep(kept.paused->on<talcite::ui::PickEvent>([this, said_to](talcite::ui::PickEvent&) {
        said_to(kept_->paused->ticked() ? Answer::Act::pause : Answer::Act::resume);

        return true;
    }));

    // Revoking cannot be undone, so it asks first, with Cancel as the answer of Enter.
    keep(kept.revoke->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const share::Invitation* one = kept_->current();
        talcite::ui::Modals* modals = layered(*this);

        if (one == nullptr || modals == nullptr) return true;

        const Lang& words = Lang::instance();
        const Answer wanted{Answer::Act::revoke, one->id, one->name, std::nullopt};
        const auto asking = confirmed(*modals, words.get("revoking", "title"), filled(words.get("revoking", "asked"), {one->name}), "revoking",
                                      "revoke");
        const std::weak_ptr<Confirm> weak = asking;

        asking->keep(asking->on<talcite::ui::CloseEvent>([this, weak, wanted](talcite::ui::CloseEvent&) {
            const auto kept = weak.lock();

            if (kept && kept->agreed()) (void)trigger(InvitationEvent{wanted});

            return false;
        }));

        return true;
    }));

    // Extending asks for how long, counted from now.
    keep(kept.extend->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const share::Invitation* one = kept_->current();
        talcite::ui::Modals* modals = layered(*this);

        if (one == nullptr || modals == nullptr) return true;

        const auto asking = std::make_shared<ExtendDialog>(one->name, one->limits.until, kept_->seen.now);
        const std::weak_ptr<ExtendDialog> weak = asking;
        const std::string id = one->id;
        const std::string name = one->name;

        asking->keep(asking->on<talcite::ui::CloseEvent>([this, weak, id, name](talcite::ui::CloseEvent&) {
            const auto kept = weak.lock();

            if (kept && kept->until()) (void)trigger(InvitationEvent{Answer{Answer::Act::extend, id, name, *kept->until()}});

            return false;
        }));

        modals->open(asking);
        asking->ready();

        return true;
    }));
}

InvitationsPage::~InvitationsPage() = default;

// Shows a fresh picture from the daemon; the cursor stays on the same invitation when it is still
// listed.
void InvitationsPage::refreshed(const Seen& seen) {
    kept_->seen = seen;
    kept_->listed();
    kept_->followed();
}

// Puts the cursor on the invitation with the id `id`, when it is listed.
void InvitationsPage::seek(const std::string& id) {
    kept_->records->seek(id);
    kept_->followed();
}

}
