#include "twa/receivedpage.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "talcite/grid.hpp"
#include "talcite/row.hpp"
#include "talcite/skin.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "twa/records.hpp"
#include "twa/sizes.hpp"
#include "dialogs.hpp"
#include "messages.hpp"

// The Received page of the sharing window: one row per fetch (what it brings, its stage and a
// progress bar), under the list where it goes and where from, then how far it got
// or why it stopped; the Paused switch, and the deeds: Into the library (the default once it is
// done), Stop… (which asks first) and Remove from list (for one that ended). The page only says
// what the user chose (`FetchEvent`); the screen asks the daemon and refreshes the page.
namespace twa::ui {

namespace {

// The columns' widths: the stage and the progress; what it brings gets the rest.
constexpr int stage_wide = 12;
constexpr int progress_wide = 20;

// The cells of the bar in the progress column, before the percentage.
constexpr int bar_wide = 15;

// The stage column of a fetch: "fetching" while it runs, otherwise the name of its stage.
std::string staged(const share::Glance& one) {
    const Lang& said = Lang::instance();

    if (one.running) return said.get("received", "stage", "running");

    return said.get("received", "stage", std::string{share::named(share::stage(one.fetch))});
}

// What a fetch brings: before the giver listed the files, the label of its key; then the first
// thing at the top of what is shared, and how many more there are.
std::string brought(const share::Glance& one) {
    if (!one.fetch.listed) return filled(Lang::instance().get("received", "key_label"), {one.fetch.key.label});

    if (one.tops == 0 || one.top.empty()) return {};

    return one.tops == 1 ? one.top : one.top + " +" + std::to_string(one.tops - 1);
}

// The progress column: a bar of the skin's gauge glyphs and the percentage, or nothing while the
// files are not known.
std::string progress_of(const share::Glance& one, std::pair<char32_t, char32_t> glyphs) {
    if (!one.fetch.listed) return {};

    const std::uint64_t part = one.wanted == 0 ? 100 : one.fetched * 100 / one.wanted;
    const int full = static_cast<int>(part * bar_wide / 100);

    std::string made;

    for (int at = 0; at < bar_wide; ++at) talcite::utf8::encode(at < full ? glyphs.first : glyphs.second, made);

    const std::string percent = std::to_string(part) + "%";

    return made + std::string(5 - percent.size(), ' ') + percent;
}

// Whether a fetch ended: done, cancelled or refused for good.
bool ended(const share::Fetch& one) {
    const share::Stage stage = share::stage(one);

    return stage == share::Stage::done || stage == share::Stage::cancelled || (stage == share::Stage::failed && share::lasting(one.refusal));
}

}

struct ReceivedPage::Held {
    Seen seen;
    std::pair<char32_t, char32_t> glyphs{U'#', U'-'};

    std::shared_ptr<Records> records;
    std::shared_ptr<talcite::ui::Tick> paused;
    std::shared_ptr<talcite::ui::Button> place;
    std::shared_ptr<talcite::ui::Button> cancel;
    std::shared_ptr<talcite::ui::Button> forget;

    // The fetch under the cursor, or nothing in an empty list.
    [[nodiscard]] const share::Glance* current() const {
        const std::optional<std::size_t> at = records->which();

        return at ? &seen.received[*at] : nullptr;
    }

    // Lists the fetches, one row each, keeping the cursor on the same fetch.
    void listed() {
        std::vector<Record> made;

        for (const share::Glance& one : seen.received) {
            made.push_back({one.fetch.id,
                            talcite::ui::TableRow{talcite::ui::TableCell{brought(one), {}}, talcite::ui::TableCell{staged(one), {}},
                                                  talcite::ui::TableCell{progress_of(one, glyphs), {}}}});
        }

        records->listed(std::move(made));
    }

    // Follows the cursor: where the current fetch goes and where from, how far it got or why it
    // stopped, the switch as its stage is, and only the deeds that fit.
    void followed() {
        const Lang& said = Lang::instance();
        const share::Glance* glanced = current();
        const share::Fetch* one = glanced != nullptr ? &glanced->fetch : nullptr;

        if (one == nullptr) {
            records->line(0, said.get("received", "empty"));
            records->line(1, said.get("received", "empty_more"));
        } else {
            const std::string from = one->reaches.empty() ? said.get("received", "nearby") : filled(said.get("received", "from"), {one->reaches.front()});

            records->line(0, filled(said.get("received", "into"), {talcite::fs::to_string(one->library)}) + " · " + from);

            const std::string why = !one->refusal.empty() ? one->refusal : one->trouble;

            if (!why.empty()) {
                records->line(1, reason_of(why));
            } else if (one->listed) {
                records->line(1, filled(said.get("received", "files_line"), {std::to_string(glanced->got), std::to_string(glanced->files),
                                                                            spoken(glanced->fetched), spoken(glanced->wanted)}));
            } else {
                records->line(1, {});
            }
        }

        const share::Stage stage = one != nullptr ? share::stage(*one) : share::Stage::cancelled;
        const bool stopped = one != nullptr && stage == share::Stage::failed && !share::lasting(one->refusal);
        const bool going = one != nullptr && (stage == share::Stage::waiting || stage == share::Stage::paused || stopped);

        paused->ticked(one != nullptr && (stage == share::Stage::paused || stopped));
        paused->enabled(going);
        place->enabled(one != nullptr && stage == share::Stage::done);
        cancel->enabled(going);
        forget->enabled(one != nullptr && ended(*one));
    }
};

// Builds the page over what was seen, with the cursor on the first fetch.
ReceivedPage::ReceivedPage(const Seen& seen) : kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.seen = seen;

    kept.records = std::make_shared<Records>(
        std::vector<talcite::ui::TableColumn>{
            talcite::ui::TableColumn{said.get("received", "what_column"), 0, talcite::ui::Justify::left},
            talcite::ui::TableColumn{said.get("received", "stage_column"), stage_wide, talcite::ui::Justify::left},
            talcite::ui::TableColumn{said.get("received", "progress"), progress_wide, talcite::ui::Justify::right}},
        2);

    kept.paused = ticked(said, "received", "paused", false);
    kept.place = keyed(said, "received", "place");
    kept.cancel = keyed(said, "received", "cancel");
    kept.forget = keyed(said, "received", "forget");

    kept.place->primary(true);

    const auto deeds = std::make_shared<talcite::ui::Row>(1);

    deeds->children().add({kept.place, kept.cancel, kept.forget});

    children().add({kept.records, kept.paused, std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}), deeds});

    kept.listed();

    kept.followed();

    keep(kept.records->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->followed();

        return false;
    }));

    // A double click on a row does the default deed, as Enter does.
    keep(kept.records->on<talcite::ui::DoubleClickEvent>([this](talcite::ui::DoubleClickEvent&) {
        if (kept_->place->enabled()) kept_->place->pick();

        return true;
    }));

    // The deed on the current fetch, said to whoever listens above.
    const auto said_to = [this](Answer::Act act) {
        const share::Glance* one = kept_->current();

        if (one == nullptr) return;

        (void)trigger(FetchEvent{Answer{act, one->fetch.id}});
    };

    keep(kept.place->on<talcite::ui::PickEvent>([said_to](talcite::ui::PickEvent&) {
        said_to(Answer::Act::place);

        return true;
    }));

    keep(kept.forget->on<talcite::ui::PickEvent>([said_to](talcite::ui::PickEvent&) {
        said_to(Answer::Act::forget);

        return true;
    }));

    // The switch says what it now shows: ticked pauses, unticked goes on (after a refusal that
    // may pass, at once).
    keep(kept.paused->on<talcite::ui::PickEvent>([this, said_to](talcite::ui::PickEvent&) {
        said_to(kept_->paused->ticked() ? Answer::Act::pause : Answer::Act::resume);

        return true;
    }));

    // Stopping cannot be undone, so it asks first, with Cancel as the answer of Enter.
    keep(kept.cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const share::Glance* one = kept_->current();
        talcite::ui::Modals* modals = layered(*this);

        if (one == nullptr || modals == nullptr) return true;

        const Lang& words = Lang::instance();
        const Answer wanted{Answer::Act::cancel, one->fetch.id};
        const auto asking = confirmed(*modals, words.get("stopping", "title"), filled(words.get("stopping", "asked"), {brought(*one)}), "stopping",
                                      "stop");
        const std::weak_ptr<Confirm> weak = asking;

        asking->keep(asking->on<talcite::ui::CloseEvent>([this, weak, wanted](talcite::ui::CloseEvent&) {
            const auto kept = weak.lock();

            if (kept && kept->agreed()) (void)trigger(FetchEvent{wanted});

            return false;
        }));

        return true;
    }));
}

ReceivedPage::~ReceivedPage() = default;

// Shows a fresh picture from the daemon; the cursor stays on the same fetch when it is still
// listed.
void ReceivedPage::refreshed(const Seen& seen) {
    kept_->seen = seen;
    kept_->listed();
    kept_->followed();
}

// Puts the cursor on the fetch with the id `id`, when it is listed.
void ReceivedPage::seek(const std::string& id) {
    kept_->records->seek(id);
    kept_->followed();
}

// The bars are drawn with the glyphs of the skin in effect, which is known only in the tree: when
// they differ from those the rows were made with, the rows are made again first.
talcite::View ReceivedPage::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    const talcite::ui::Skin& how = skin();
    const std::pair<char32_t, char32_t> glyphs{how.glyph("talcite.gauge.done"), how.glyph("talcite.gauge.rest")};

    if (glyphs != kept_->glyphs) {
        kept_->glyphs = glyphs;
        kept_->listed();
    }

    return talcite::ui::Column::paint(given, seen);
}

}
