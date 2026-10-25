#include "twa/receiveddialog.hpp"

#include <cstddef>
#include <set>
#include <string_view>
#include <string>
#include <utility>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "twa/lang.hpp"
#include "twa/records.hpp"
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

    std::shared_ptr<Records> records;
    std::vector<std::pair<std::shared_ptr<talcite::ui::Button>, Answer::Act>> acts;

    std::optional<Answer> answer;

    // Lists the fetches, one row each, keeping the cursor on the same fetch.
    void listed() {
        std::vector<Record> made;

        for (const Received& one : received) {
            const std::string why = !one.fetch.refusal.empty() ? one.fetch.refusal : one.fetch.trouble;

            made.push_back({one.fetch.id,
                            talcite::ui::TableRow{talcite::ui::TableCell{one.fetch.code.label, {}},
                                                  talcite::ui::TableCell{staged(one), {}},
                                                  talcite::ui::TableCell{progress_of(one.fetch), {}},
                                                  talcite::ui::TableCell{reason_of(why), {}}}});
        }

        records->listed(std::move(made));
    }

    // Brings the lines under the table and the buttons up to date with the current row: where the
    // fetch goes, where it comes from, and which actions its stage allows.
    void followed() {
        const Lang& said = Lang::instance();
        const std::optional<std::size_t> at = records->which();

        records->line(0, at ? filled(said.get("received", "into"), {talcite::fs::to_string(received[*at].fetch.library)})
                            : said.get("received", "empty"));

        const std::string reaches = at && !received[*at].fetch.reaches.empty() ? received[*at].fetch.reaches.front() : std::string{};

        records->line(1, at ? (reaches.empty() ? said.get("received", "nearby") : filled(said.get("received", "from"), {reaches}))
                            : std::string{});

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

    kept.records = std::make_shared<Records>(
        std::vector<talcite::ui::TableColumn>{talcite::ui::TableColumn{said.get("received", "label"), 6, talcite::ui::Justify::left},
                                              talcite::ui::TableColumn{said.get("received", "stage_column"), 14, talcite::ui::Justify::left},
                                              talcite::ui::TableColumn{said.get("received", "progress"), 16, talcite::ui::Justify::right},
                                              talcite::ui::TableColumn{said.get("received", "why"), 0, talcite::ui::Justify::left}},
        2);

    kept.listed();

    if (cursor) kept.records->seek(*cursor);

    body()->children().add(kept.records);

    keep(helpful(*this, "sharing"));

    for (const auto& [key, act] : {std::pair{"accept", Answer::Act::accept}, std::pair{"pause", Answer::Act::pause},
                                   std::pair{"resume", Answer::Act::resume}, std::pair{"cancel", Answer::Act::cancel},
                                   std::pair{"forget", Answer::Act::forget}, std::pair{"place", Answer::Act::place}})
        kept.acts.emplace_back(buttoned_as(*this, "received", key), act);

    const auto shut = buttoned_as(*this, "received", "leave");

    kept.followed();

    keep(kept.records->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->followed();

        return false;
    }));

    for (const auto& [button, act] : kept.acts) {
        keep(button->on<talcite::ui::PickEvent>([this, act = act](talcite::ui::PickEvent&) {
            const auto held = shared_from_this();
            const std::optional<std::size_t> at = kept_->records->which();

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
    kept_->received = std::move(received);
    kept_->listed();
    kept_->followed();
}

// The button chosen and the fetch it applies to; empty when the dialog was closed without one.
std::optional<ReceivedDialog::Answer> ReceivedDialog::answer() const { return kept_->answer; }

}
