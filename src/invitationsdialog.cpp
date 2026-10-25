#include "twa/invitationsdialog.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <utility>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "twa/lang.hpp"
#include "twa/records.hpp"
#include "twa/sizes.hpp"
#include "dialogs.hpp"

// The list of invitations: each on one line (name, code label, state, how much was taken), and under
// the list the scope and the log of the item under the cursor. The buttons act on that item: Pause,
// Resume, Extend by a week, Revoke (at once, including a download in progress), Show code, Forget.
// The dialog only returns the answer (`answer`); the action and the new list belong to the screen.
// An event from the daemon refreshes the list in an open dialog (`refreshed`), and the cursor stays
// on its item.
namespace twa::ui {

struct InvitationsDialog::Held {
    std::vector<share::Invitation> invitations;
    std::chrono::sys_seconds now{};

    std::shared_ptr<Records> records;
    std::vector<std::pair<std::shared_ptr<talcite::ui::Button>, Answer::Act>> acts;

    std::optional<Answer> answer;

    // Lists the invitations, one row each with its state as of `now`, keeping the cursor on the
    // same invitation.
    void listed() {
        const Lang& said = Lang::instance();

        std::vector<Record> made;

        for (const share::Invitation& one : invitations) {
            const std::string used = filled(said.counted(one.use.files, "invitations", "used"),
                                            {std::to_string(one.use.files), spoken(one.use.bytes)});

            made.push_back({one.id,
                            talcite::ui::TableRow{talcite::ui::TableCell{one.name, {}}, talcite::ui::TableCell{one.code.label, {}},
                                                  talcite::ui::TableCell{said.get("invitations", "state", std::string{share::named(share::state(one, now))}), {}},
                                                  talcite::ui::TableCell{used, {}}}});
        }

        records->listed(std::move(made));
    }

    // Follows the cursor: shows the scope and the last log entry of the current invitation, and
    // enables only the buttons that fit its state (Pause for an active one, Resume for a paused one,
    // nothing but Forget for a revoked one).
    void followed() {
        const Lang& said = Lang::instance();
        const std::optional<std::size_t> at = records->which();

        if (!at) {
            records->line(0, said.get("invitations", "empty"));
            records->line(1, {});
        } else {
            const share::Invitation& one = invitations[*at];

            std::string what;

            for (const std::filesystem::path& each : one.scope) what += (what.empty() ? "" : ", ") + talcite::fs::to_string(each.filename());

            records->line(0, filled(said.get("invitations", "scope"), {what}));
            records->line(1, one.log.empty() ? std::string{}
                                             : filled(said.get("invitations", "last"), {one.log.back().who, one.log.back().what}));
        }

        const share::State state = at ? share::state(invitations[*at], now) : share::State::revoked;

        for (const auto& [button, act] : acts) {
            bool fits = at.has_value();

            if (act == Answer::Act::pause) fits = fits && state == share::State::active;
            if (act == Answer::Act::resume) fits = fits && state == share::State::paused;
            if (act == Answer::Act::extend || act == Answer::Act::revoke || act == Answer::Act::code)
                fits = fits && state != share::State::revoked;

            button->enabled(fits);
        }
    }
};

// Builds the dialog over the invitations, with the cursor on the invitation whose id is `cursor`,
// if it is still there.
InvitationsDialog::InvitationsDialog(std::vector<share::Invitation> invitations, std::chrono::sys_seconds now,
                                     std::optional<std::string> cursor)
    : Hooked<talcite::ui::Form>(Lang::instance().get("invitations", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.invitations = std::move(invitations);
    kept.now = now;

    kept.records = std::make_shared<Records>(
        std::vector<talcite::ui::TableColumn>{talcite::ui::TableColumn{said.get("invitations", "name"), 0, talcite::ui::Justify::left},
                                              talcite::ui::TableColumn{said.get("invitations", "label"), 6, talcite::ui::Justify::left},
                                              talcite::ui::TableColumn{said.get("invitations", "state_column"), 12, talcite::ui::Justify::left},
                                              talcite::ui::TableColumn{said.get("invitations", "used_column"), 16, talcite::ui::Justify::right}},
        2);

    kept.listed();

    if (cursor) kept.records->seek(*cursor);

    body()->children().add(kept.records);

    keep(helpful(*this, "sharing"));

    for (const auto& [key, act] : {std::pair{"pause", Answer::Act::pause}, std::pair{"resume", Answer::Act::resume},
                                   std::pair{"extend", Answer::Act::extend}, std::pair{"revoke", Answer::Act::revoke},
                                   std::pair{"code", Answer::Act::code}, std::pair{"forget", Answer::Act::forget}})
        kept.acts.emplace_back(buttoned_as(*this, "invitations", key), act);

    const auto shut = buttoned_as(*this, "invitations", "leave");

    kept.followed();

    keep(kept.records->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->followed();

        return false;
    }));

    for (const auto& [button, act] : kept.acts) {
        keep(button->on<talcite::ui::PickEvent>([this, act = act](talcite::ui::PickEvent&) {
            const auto held = shared_from_this();
            const std::optional<std::size_t> at = kept_->records->which();

            if (!at) return true;

            kept_->answer = Answer{act, kept_->invitations[*at].id};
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

InvitationsDialog::~InvitationsDialog() = default;

// Replaces the list with a fresh one in the open dialog; the cursor stays on the same invitation
// when it is still listed.
void InvitationsDialog::refreshed(std::vector<share::Invitation> invitations, std::chrono::sys_seconds now) {
    kept_->invitations = std::move(invitations);
    kept_->now = now;
    kept_->listed();
    kept_->followed();
}

// The chosen action and the invitation it concerns; nothing when the dialog was closed without one.
std::optional<InvitationsDialog::Answer> InvitationsDialog::answer() const { return kept_->answer; }

}
