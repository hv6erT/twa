#include "twa/receiveddialog.hpp"

#include <algorithm>
#include <cstddef>
#include <set>
#include <string_view>
#include <string>
#include <utility>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/span.hpp"
#include "talcite/table.hpp"
#include "twa/lang.hpp"
#include "twa/sizes.hpp"
#include "dialogs.hpp"

// Accepted invitations: the daemon's fetches, each with the label of its code, its stage ("fetching"
// while that very fetch is running), its progress and the reason when something is stuck. Buttons:
// accept a new invitation, pause, resume (also after a refusal, which retries at once), stop,
// forget (together with what has arrived) and "Into the library", which drops a finished fetch in
// through the plan. Progress arrives with the daemon's events (`refreshed`). The dialog only
// returns the answer; acting on it belongs to the screen.
namespace twa::ui {

namespace {

// The stage column of a fetch: "fetching" while it runs, otherwise the name of its stage.
std::string staged(const Received& one) {
    const Lang& said = Lang::instance();

    if (one.running) return said.get("received", "stage", "running");

    return said.get("received", "stage", std::string{share::named(share::stage(one.fetch))});
}

// The progress column: the percentage of bytes fetched and the total size, or a dash while the
// list of files is not known yet.
std::string progress_of(const share::Fetch& one) {
    if (!one.listed) return "—";

    const std::uint64_t wanted = share::wanted_bytes(one);

    if (wanted == 0) return "100%";

    return std::to_string(share::fetched_bytes(one) * 100 / wanted) + "% · " + spoken(wanted);
}

}

// The reason for a refusal or a trouble in words for a person; an unknown code (a system message,
// a network trouble) and an empty one are returned as they came.
std::string reason_of(const std::string& code) {
    static const std::set<std::string_view> known{
        "bad",     "unknown",  "revoked",   "expired",   "exhausted", "denied",      "version",   "forgotten",
        "paused",  "stalled",  "crowded",   "changed",   "nowhere",   "no-space",    "unreachable", "not-serving",
        "not-taking", "unknown-ask", "done", "cancelled", "empty", "no-library", "no-friendship", "unknown-friend",
        "wrong-key"};

    if (!known.contains(code)) return code;

    return Lang::instance().get("reason", code);
}

struct ReceivedDialog::Held {
    std::vector<Received> received;

    std::shared_ptr<talcite::ui::Table> table;
    std::shared_ptr<std::vector<talcite::ui::TableRow>> rows = std::make_shared<std::vector<talcite::ui::TableRow>>();
    std::shared_ptr<talcite::ui::Span> where;
    std::shared_ptr<talcite::ui::Span> note;
    std::vector<std::pair<std::shared_ptr<talcite::ui::Button>, Answer::Act>> acts;

    std::optional<Answer> answer;

    // The row under the cursor, if it stands on a received fetch.
    [[nodiscard]] std::optional<std::size_t> current() const {
        const std::optional<std::size_t> at = table->which();

        return at && *at < received.size() ? at : std::nullopt;
    }

    // Rebuilds the table rows from `received`.
    void listed() {
        rows->clear();

        for (const Received& one : received) {
            const std::string why = !one.fetch.refusal.empty() ? one.fetch.refusal : one.fetch.trouble;

            rows->push_back(talcite::ui::TableRow{talcite::ui::TableCell{one.fetch.code.label, {}},
                                                  talcite::ui::TableCell{staged(one), {}},
                                                  talcite::ui::TableCell{progress_of(one.fetch), {}},
                                                  talcite::ui::TableCell{reason_of(why), {}}});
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

    // Brings the lines under the table and the buttons up to date with the current row: where the
    // fetch goes, where it comes from, and which actions its stage allows.
    void followed() {
        const Lang& said = Lang::instance();
        const std::optional<std::size_t> at = current();

        where->text(at ? filled(said.get("received", "into"), {talcite::fs::to_string(received[*at].fetch.library)})
                       : said.get("received", "empty"));

        const std::string reaches = at && !received[*at].fetch.reaches.empty() ? received[*at].fetch.reaches.front() : std::string{};

        note->text(at ? (reaches.empty() ? said.get("received", "nearby") : filled(said.get("received", "from"), {reaches}))
                      : std::string{" "});

        const share::Stage stage = at ? share::stage(received[*at].fetch) : share::Stage::cancelled;

        for (const auto& [button, act] : acts) {
            bool fits = at.has_value();

            if (act == Answer::Act::accept) fits = true;
            if (act == Answer::Act::pause) fits = fits && stage == share::Stage::waiting;
            if (act == Answer::Act::resume) fits = fits && (stage == share::Stage::paused || stage == share::Stage::failed || stage == share::Stage::waiting);
            if (act == Answer::Act::cancel) fits = fits && stage != share::Stage::done && stage != share::Stage::cancelled;
            if (act == Answer::Act::place) fits = fits && stage == share::Stage::done;

            button->enabled(fits);
        }
    }
};

// Builds the dialog over the given fetches, with the cursor on the fetch whose id is `cursor`, if
// there is one.
ReceivedDialog::ReceivedDialog(std::vector<Received> received, std::optional<std::string> cursor)
    : Hooked<talcite::ui::Form>(Lang::instance().get("received", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.received = std::move(received);

    kept.table = std::make_shared<talcite::ui::Table>(talcite::ui::TableShape{true, true});
    kept.table->columns({talcite::ui::TableColumn{said.get("received", "label"), 6, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("received", "stage_column"), 14, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("received", "progress"), 16, talcite::ui::Justify::right},
                         talcite::ui::TableColumn{said.get("received", "why"), 0, talcite::ui::Justify::left}});

    kept.listed();

    if (cursor) {
        const auto found = std::find_if(kept.received.begin(), kept.received.end(),
                                        [&cursor](const Received& one) { return one.fetch.id == *cursor; });

        if (found != kept.received.end()) kept.table->which(static_cast<std::size_t>(found - kept.received.begin()));
    }

    const std::shared_ptr<const std::vector<talcite::ui::TableRow>> all = kept.rows;

    const auto box = std::make_shared<talcite::ui::Box>([all](talcite::ui::Size room) {
        return talcite::ui::Size{room.wide, std::clamp(static_cast<int>(all->size()) + 1, 4, std::max(room.high, 4))};
    });

    box->children().add(kept.table);

    kept.where = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.note = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.where->role("twa.hint");
    kept.note->role("twa.hint");

    body()->children().add(box);
    body()->children().add(kept.where);
    body()->children().add(kept.note);

    keep(helpful(*this, "sharing"));

    for (const auto& [key, act] : {std::pair{"accept", Answer::Act::accept}, std::pair{"pause", Answer::Act::pause},
                                   std::pair{"resume", Answer::Act::resume}, std::pair{"cancel", Answer::Act::cancel},
                                   std::pair{"forget", Answer::Act::forget}, std::pair{"place", Answer::Act::place}})
        kept.acts.emplace_back(buttoned_as(*this, "received", key), act);

    const auto shut = buttoned_as(*this, "received", "leave");

    kept.followed();

    keep(kept.table->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->followed();

        return false;
    }));

    for (const auto& [button, act] : kept.acts) {
        keep(button->on<talcite::ui::PickEvent>([this, act = act](talcite::ui::PickEvent&) {
            const auto held = shared_from_this();
            const std::optional<std::size_t> at = kept_->current();

            kept_->answer = Answer{act, at ? kept_->received[*at].fetch.id : std::string{}};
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

ReceivedDialog::~ReceivedDialog() = default;

// Replaces the list with fresh fetches from the daemon, keeping the cursor on the same fetch.
void ReceivedDialog::refreshed(std::vector<Received> received) {
    Held& kept = *kept_;

    const std::optional<std::size_t> at = kept.current();
    const std::string id = at ? kept.received[*at].fetch.id : std::string{};

    kept.received = std::move(received);
    kept.listed();

    const auto found =
        std::find_if(kept.received.begin(), kept.received.end(), [&id](const Received& one) { return one.fetch.id == id; });

    if (found != kept.received.end()) kept.table->which(static_cast<std::size_t>(found - kept.received.begin()));

    kept.followed();
}

// The button chosen and the fetch it applies to; empty when the dialog was closed without one.
std::optional<ReceivedDialog::Answer> ReceivedDialog::answer() const { return kept_->answer; }

}
