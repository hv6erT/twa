#include "twa/mailboxesdialog.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/span.hpp"
#include "talcite/table.hpp"
#include "twa/lang.hpp"
#include "twa/syncdialog.hpp"
#include "dialogs.hpp"

// The list of mailboxes: each mailbox on one line (its ends with the direction, kind, mode and how
// much waits), and under the list both ends of the item under the cursor in full, so the user always
// sees what flows where. New... creates a mailbox from the active panel's directory, Change... opens
// the mailbox window, and Sync now looks the mailbox over at once and opens the consent window, also
// in the manually mode and after Not now. The window only hands over the answer (`answer`); acting on
// it belongs to the screen.
namespace twa::ui {

struct MailboxesDialog::Held {
    std::vector<mail::Mailbox> boxes;

    std::shared_ptr<talcite::ui::Table> table;
    std::shared_ptr<talcite::ui::Span> here;
    std::shared_ptr<talcite::ui::Span> there;
    std::shared_ptr<talcite::ui::Button> edit;
    std::shared_ptr<talcite::ui::Button> sync;

    std::optional<Answer> answer;

    // The index of the mailbox under the cursor, or nothing for an empty list.
    [[nodiscard]] std::optional<std::size_t> current() const {
        const std::optional<std::size_t> at = table->which();

        return at && *at < boxes.size() ? at : std::nullopt;
    }

    // Shows both ends of the mailbox under the cursor and enables Change... and Sync now only when
    // there is one.
    void followed() {
        const Lang& said = Lang::instance();
        const std::optional<std::size_t> at = current();

        here->text(at ? filled(said.get("mail", "here_is"), {talcite::fs::to_string(boxes[*at].here)}) : std::string{" "});
        there->text(at ? filled(said.get("mail", "there_is"), {talcite::fs::to_string(boxes[*at].there)})
                       : said.get("mail", "empty"));

        edit->enabled(at.has_value());
        sync->enabled(at.has_value());
    }
};

// Builds the list from the mailboxes, the counts of what waits in each (by name; a missing count
// shows as "?") and the row to put the cursor on.
MailboxesDialog::MailboxesDialog(std::vector<mail::Mailbox> boxes, std::map<std::string, std::size_t> waiting,
                                 std::optional<std::size_t> cursor)
    : Hooked<talcite::ui::Form>(Lang::instance().get("mail", "list")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.boxes = std::move(boxes);

    const auto rows = std::make_shared<std::vector<talcite::ui::TableRow>>();

    for (const mail::Mailbox& one : kept.boxes) {
        const auto much = waiting.find(one.name);

        rows->push_back(talcite::ui::TableRow{
            talcite::ui::TableCell{addressed(one), {}},
            talcite::ui::TableCell{said.get("mail", std::string{mail::word(one.kind)}), {}},
            talcite::ui::TableCell{said.get("mail", std::string{mail::word(one.mode)}), {}},
            talcite::ui::TableCell{much == waiting.end() ? std::string{"?"} : std::to_string(much->second), {}}});
    }

    kept.table = std::make_shared<talcite::ui::Table>(talcite::ui::TableShape{true, true});
    kept.table->columns({talcite::ui::TableColumn{said.get("mail", "box"), 0, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("mail", "kind"), 12, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("mail", "mode"), 10, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("mail", "count"), 7, talcite::ui::Justify::right}});

    const std::shared_ptr<const std::vector<talcite::ui::TableRow>> all = rows;

    kept.table->source(
        [all](std::size_t from, std::size_t most) {
            std::vector<talcite::ui::TableRow> made;

            for (std::size_t at = from; at < all->size() && made.size() < most; ++at) made.push_back((*all)[at]);

            return made;
        },
        all->size());

    if (cursor && *cursor < kept.boxes.size()) kept.table->which(*cursor);

    const auto box = std::make_shared<talcite::ui::Box>([all](talcite::ui::Size room) {
        return talcite::ui::Size{room.wide, std::clamp(static_cast<int>(all->size()) + 1, 4, std::max(room.high, 4))};
    });

    box->children().add(kept.table);

    kept.here = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.there = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.here->role("twa.hint");
    kept.there->role("twa.hint");

    body()->children().add(box);
    body()->children().add(kept.here);
    body()->children().add(kept.there);

    keep(helpful(*this, "mail"));

    const auto fresh = buttoned_as(*this, "mailboxes", "new");

    kept.edit = buttoned_as(*this, "mailboxes", "edit");
    kept.sync = buttoned_as(*this, "mailboxes", "now");

    const auto shut = buttoned_as(*this, "mailboxes", "leave");

    kept.sync->primary(true);

    kept.followed();

    keep(kept.table->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->followed();

        return false;
    }));

    for (const auto& [button, act] : {std::pair{fresh, Answer::Act::fresh}, std::pair{kept.edit, Answer::Act::edit},
                                      std::pair{kept.sync, Answer::Act::sync}}) {
        keep(button->on<talcite::ui::PickEvent>([this, act](talcite::ui::PickEvent&) {
            const auto held = shared_from_this();

            kept_->answer = Answer{act, kept_->current().value_or(0)};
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

MailboxesDialog::~MailboxesDialog() = default;

// What the user chose and for which mailbox, or nothing when the window was closed.
std::optional<MailboxesDialog::Answer> MailboxesDialog::answer() const { return kept_->answer; }

}
