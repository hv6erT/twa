#include "twa/boxesdialog.hpp"

#include <cstddef>
#include <string>
#include <utility>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "twa/lang.hpp"
#include "twa/receiveddialog.hpp"
#include "twa/records.hpp"
#include "dialogs.hpp"

// Mailboxes with friends: each in one row with its name, the friend, the direction from our side
// and the state (waiting for friend, proposed to you, ready, or "new files" when the friend has
// reported news), and below the list our end, or a sentence saying where it will be. Buttons: New...
// (our end is the folder in the active panel), Accept here (likewise), Sync now, Close mailbox. The
// dialog only returns the answer; the action belongs to the screen.
namespace twa::ui {

// The boxes in a JSON array from the daemon; entries that are not valid boxes are skipped, and
// anything other than an array gives none.
std::vector<share::Box> boxes_of(const talcite::json::Value* list) {
    std::vector<share::Box> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const talcite::json::Value& each : *list->array())
        if (std::optional<share::Box> one = share::box_of(each)) made.push_back(std::move(*one));

    return made;
}

struct BoxesDialog::Held {
    std::vector<FriendBox> boxes;

    std::shared_ptr<Records> records;
    std::vector<std::pair<std::shared_ptr<talcite::ui::Button>, Answer::Act>> acts;

    std::optional<Answer> answer;

    // Lists the boxes, one row each, keeping the cursor on the same box.
    void listed() {
        const Lang& said = Lang::instance();

        std::vector<Record> made;

        for (const FriendBox& one : boxes) {
            std::string state = said.get("boxes", "course", std::string{share::named(one.box.course)});

            if (one.box.news) state = said.get("boxes", "news");

            made.push_back({one.box.id,
                            talcite::ui::TableRow{talcite::ui::TableCell{one.box.name, {}}, talcite::ui::TableCell{one.friend_name, {}},
                                                  talcite::ui::TableCell{said.get("boxes", "way", std::string{mail::word(one.box.kind)}), {}},
                                                  talcite::ui::TableCell{state, {}}}});
        }

        records->listed(std::move(made));
    }

    // Follows the cursor: shows the current box's end and trouble below the list, and enables only
    // the buttons that fit its state. New... is always enabled; Accept here only for a proposed box;
    // Sync now only for a ready box that flows to us.
    void followed() {
        const Lang& said = Lang::instance();
        const std::optional<std::size_t> at = records->which();

        if (!at) {
            records->line(0, said.get("boxes", "empty"));
            records->line(1, {});
        } else {
            const share::Box& one = boxes[*at].box;

            records->line(0, one.here.empty() ? said.get("boxes", "nowhere") : filled(said.get("boxes", "here"), {talcite::fs::to_string(one.here)}));
            records->line(1, one.trouble.empty() ? std::string{} : filled(said.get("friends", "trouble"), {reason_of(one.trouble)}));
        }

        const std::optional<share::Course> course = at ? std::optional{boxes[*at].box.course} : std::nullopt;

        for (const auto& [button, act] : acts) {
            bool fits = at.has_value();

            if (act == Answer::Act::offer) fits = true;
            if (act == Answer::Act::accept) fits = course == share::Course::proposed;
            if (act == Answer::Act::sync) fits = course == share::Course::agreed && mail::flows(boxes[*at].box.kind, mail::Side::there);

            button->enabled(fits);
        }
    }
};

// Builds the dialog with the cursor on the box with the given id, when it is listed.
BoxesDialog::BoxesDialog(std::vector<FriendBox> boxes, std::optional<std::string> cursor)
    : Hooked<talcite::ui::Form>(Lang::instance().get("boxes", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.boxes = std::move(boxes);

    kept.records = std::make_shared<Records>(
        std::vector<talcite::ui::TableColumn>{talcite::ui::TableColumn{said.get("boxes", "name"), 0, talcite::ui::Justify::left},
                                              talcite::ui::TableColumn{said.get("boxes", "friend"), 16, talcite::ui::Justify::left},
                                              talcite::ui::TableColumn{said.get("boxes", "way_column"), 19, talcite::ui::Justify::left},
                                              talcite::ui::TableColumn{said.get("boxes", "state_column"), 20, talcite::ui::Justify::left}},
        2);

    kept.listed();

    if (cursor) kept.records->seek(*cursor);

    body()->children().add(kept.records);

    keep(helpful(*this, "sharing"));

    for (const auto& [key, act] : {std::pair{"offer", Answer::Act::offer}, std::pair{"accept", Answer::Act::accept},
                                   std::pair{"sync", Answer::Act::sync}, std::pair{"close", Answer::Act::close}})
        kept.acts.emplace_back(buttoned_as(*this, "boxes", key), act);

    const auto shut = buttoned_as(*this, "boxes", "leave");

    kept.followed();

    keep(kept.records->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->followed();

        return false;
    }));

    for (const auto& [button, act] : kept.acts) {
        keep(button->on<talcite::ui::PickEvent>([this, act = act](talcite::ui::PickEvent&) {
            const auto held = shared_from_this();
            const std::optional<std::size_t> at = kept_->records->which();

            kept_->answer = Answer{act, at ? kept_->boxes[*at].box.id : std::string{}};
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

BoxesDialog::~BoxesDialog() = default;

// Replaces the list with a new one from the daemon, keeping the cursor on the same box when it is
// still there.
void BoxesDialog::refreshed(std::vector<FriendBox> boxes) {
    kept_->boxes = std::move(boxes);
    kept_->listed();
    kept_->followed();
}

// What the dialog was closed with, or nothing when it was closed without an action.
std::optional<BoxesDialog::Answer> BoxesDialog::answer() const { return kept_->answer; }

}
