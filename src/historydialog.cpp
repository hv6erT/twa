#include "twa/historydialog.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/diff.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/table.hpp"
#include "talcite/time.hpp"
#include "twa/lang.hpp"
#include "twa/plan.hpp"

#include "cells.hpp"
#include "chronicle.hpp"
#include "dialogs.hpp"
#include "planrows.hpp"
#include "recorded.hpp"

// The library history window: entries at the top, newest first; below them, the items of the entry
// under the cursor, as the plan window lists them: one row per item, its name before and what became
// of it in words (where it went, what it carried along), and the arrow right unfolds its files, the
// arrow left folds them. A change outside twa lists what appeared, vanished or changed. The rows are
// made only when the list shows them, so walking over entries costs the number of their items, not
// their steps. The window only chooses: "Undo entry" and "Return to this state" hand back the entry
// number (`reverting`, `returning`), and the screen does the undoing, through the plan window and
// execution.
namespace twa::ui {

namespace {

// The path as the system spells it: with backslashes on Windows, even when it arrived written with
// forward slashes (from a history entry file or from a portable name).
std::string spelled(const std::filesystem::path& one) {
    std::filesystem::path made = one;

    made.make_preferred();

    return talcite::fs::to_string(made);
}

}

// The number of items in an entry: from its item bounds, or, in an entry without them, one per step.
std::size_t counted(const shelf::Entry& one) { return bounds(one).size(); }

// A sentence describing a history entry, used in the history window and in the title of the undo
// window. An unfinished entry gets the "(unfinished)" suffix, and one that ended by Abort or was cut
// off by a crash or by closing the program gets "(interrupted)", the same for both.
std::string told(const shelf::Entry& one) {
    const Lang& said = Lang::instance();

    std::string made;

    switch (one.cause) {
        case shelf::Cause::tidy:
            made = filled(said.get("history", one.starts.empty() ? "moves" : "tidy"), {std::to_string(counted(one))});
            break;
        case shelf::Cause::undo:
            made = filled(said.get("history", "undo"), {std::to_string(one.reverts.value_or(0))});
            break;
        case shelf::Cause::redo:
            made = filled(said.get("history", "redo"), {std::to_string(one.reverts.value_or(0))});
            break;
        case shelf::Cause::drop:
            made = filled(said.get("history", "drop"), {std::to_string(counted(one))});
            break;
        case shelf::Cause::outside:
            made = filled(said.get("history", "outside"), {std::to_string(one.steps.size())});
            break;
        case shelf::Cause::sync:
            made = filled(said.get("history", "sync"), {std::to_string(counted(one))});
            break;
    }

    if (!one.finished) made += said.get("history", "unfinished");
    else if (one.ended != shelf::Ended::done) made += said.get("history", "ended");

    return made;
}

struct HistoryDialog::Held {
    std::vector<shelf::Entry> entries;

    std::shared_ptr<talcite::ui::Table> table;
    std::shared_ptr<talcite::ui::Table> steps;
    std::shared_ptr<talcite::ui::Button> revert;
    std::shared_ptr<talcite::ui::Button> back;

    std::optional<std::uint64_t> reverting;
    std::optional<std::uint64_t> returning;

    // The entry whose items the lower list shows, read as items, the file rows of its unfolded items,
    // and the rows of that list: each item, and under an unfolded one its files.
    const shelf::Entry* shown = nullptr;
    std::optional<Recorded> recorded;
    std::map<std::size_t, std::vector<talcite::ui::DiffRow>> files;
    std::vector<EntryLine> lines;

    // The rows of the lower list from the items and their unfolded files.
    void laid() {
        lines.clear();

        if (!recorded) return;

        for (std::size_t item = 0; item < recorded->size(); ++item) {
            lines.push_back(EntryLine{item, std::nullopt});

            if (const auto open = files.find(item); open != files.end())
                for (std::size_t file = 0; file < open->second.size(); ++file) lines.push_back(EntryLine{item, file});
        }
    }

    // The row of an item in the lower list, if it has one.
    [[nodiscard]] std::optional<std::size_t> row_of_item(std::size_t item) const {
        for (std::size_t at = 0; at < lines.size(); ++at)
            if (lines[at].item == item && !lines[at].file) return at;

        return std::nullopt;
    }

    // The entry under the cursor, or null when there is none; the rows run from the newest.
    [[nodiscard]] const shelf::Entry* current() const {
        const std::optional<std::size_t> at = table->which();

        if (!at.has_value() || *at >= entries.size()) return nullptr;

        return &entries[entries.size() - 1 - *at];
    }

    // The line under the cursor of the lower list, if there is one.
    [[nodiscard]] std::optional<EntryLine> line() const {
        const std::optional<std::size_t> at = steps->which();

        if (!at || *at >= lines.size()) return std::nullopt;

        return lines[*at];
    }

    // Makes the lower list and the buttons follow the cursor. The list is laid anew only for another
    // entry: its items, none unfolded. An entry from outside twa cannot be undone (it has no
    // inverse), and there is no point returning to the state after the newest.
    void followed() {
        const shelf::Entry* one = current();

        if (one != shown) {
            shown = one;
            files.clear();

            if (one != nullptr) recorded.emplace(*one);
            else recorded.reset();

            laid();

            steps->source(
                [this](std::size_t from, std::size_t most) {
                    std::vector<talcite::ui::TableRow> made;

                    for (std::size_t at = from; recorded && at < lines.size() && made.size() < most; ++at)
                        made.push_back(row_of(*recorded, files, lines[at]));

                    return made;
                },
                lines.size());
        }

        revert->enabled(one != nullptr && one->cause != shelf::Cause::outside);
        back->enabled(one != nullptr && table->which().value_or(0) > 0);
    }

    // Unfolds the files of an item under it, or folds them; the cursor goes to the item first, above
    // the rows that go or come.
    void unfolded(std::size_t item, bool open) {
        if (!recorded || open == files.contains(item)) return;

        std::vector<talcite::ui::DiffRow> rows;

        if (open) {
            if (recorded->seen(item) != nullptr) return;

            rows = recorded->files(item);

            if (rows.empty()) return;
        }

        const std::optional<std::size_t> at = row_of_item(item);

        if (!at) return;

        steps->which(*at);

        const std::size_t gone = open ? 0 : files[item].size();
        const std::size_t came = rows.size();

        if (open) files[item] = std::move(rows);
        else files.erase(item);

        laid();

        steps->changed(*at + 1, gone, came);
    }

    // The arrows of the lower list: right unfolds an item's files, left folds them, from the item or
    // from any of its files, the cursor going to the item.
    bool keyed_in(const talcite::ui::KeyEvent& what) {
        const std::optional<EntryLine> at = line();

        if (!at || what.mods().ctrl || what.mods().alt) return false;

        if (what.key().code() == talcite::ui::Code::right) {
            unfolded(at->item, true);

            return true;
        }

        if (what.key().code() == talcite::ui::Code::left) {
            unfolded(at->item, false);

            return true;
        }

        return false;
    }
};

// Builds the history window for the library at `root`: the table of entries, the list of the
// selected entry's items and the "Undo entry", "Return to this state" and "Close" buttons.
HistoryDialog::HistoryDialog(std::vector<shelf::Entry> entries, std::filesystem::path root)
    : Hooked<talcite::ui::Form>(filled(Lang::instance().get("history", "title"), {spelled(root.filename())})),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.entries = std::move(entries);

    const auto rows = std::make_shared<std::vector<talcite::ui::TableRow>>();
    const std::chrono::sys_seconds now = talcite::Time::stamp();

    for (auto one = kept.entries.rbegin(); one != kept.entries.rend(); ++one)
        rows->push_back(talcite::ui::TableRow{talcite::ui::TableCell{std::to_string(one->number), {}},
                                              talcite::ui::TableCell{cells::stamped(one->when, now), {}},
                                              talcite::ui::TableCell{told(*one), {}}});

    kept.table = std::make_shared<talcite::ui::Table>(talcite::ui::TableShape{true, true});
    kept.table->columns({talcite::ui::TableColumn{"#", 6, talcite::ui::Justify::right},
                         talcite::ui::TableColumn{said.get("history", "when"), 12, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("history", "what"), 0, talcite::ui::Justify::left}});

    const std::shared_ptr<const std::vector<talcite::ui::TableRow>> all = rows;

    kept.table->source(
        [all](std::size_t from, std::size_t most) {
            std::vector<talcite::ui::TableRow> made;

            for (std::size_t at = from; at < all->size() && made.size() < most; ++at) made.push_back((*all)[at]);

            return made;
        },
        all->size());

    kept.steps = std::make_shared<talcite::ui::Table>(talcite::ui::TableShape{true, true});
    kept.steps->role("twa.table");
    kept.steps->columns({talcite::ui::TableColumn{said.get("history", "before"), 0, talcite::ui::Justify::left},
                         talcite::ui::TableColumn{said.get("history", "after"), 0, talcite::ui::Justify::left}});

    // The entries take the top third of the window, the steps the rest. Both requests are computed
    // from the room of the whole column, so asking again while painting gives the same answers.
    const auto upper = std::make_shared<talcite::ui::Box>([](talcite::ui::Size room) {
        return talcite::ui::Size{room.wide, std::max(room.high / 3, 3)};
    });

    upper->children().add(kept.table);

    const auto lower = std::make_shared<talcite::ui::Box>(
        [](talcite::ui::Size room) { return talcite::ui::Size{room.wide, room.high}; });

    lower->children().add(kept.steps);

    const auto both = std::make_shared<talcite::ui::Box>(
        [](talcite::ui::Size room) { return talcite::ui::Size{room.wide, room.high}; });

    const auto column = std::make_shared<talcite::ui::Column>();

    column->children().add(upper);
    column->children().add(lower);

    both->children().add(column);

    body()->children().add(both);

    spare(*this);

    kept.revert = buttons().add(said.get("history", "revert", "text"));
    kept.back = buttons().add(said.get("history", "return", "text"));

    const auto close_button = buttons().add(said.get("history", "close", "text"));

    for (const auto& [button, key] : {std::pair{kept.revert, "revert"}, std::pair{kept.back, "return"},
                                      std::pair{close_button, "close"}}) {
        std::size_t at = 0;

        const std::string& letter = said.get("history", key, "key");

        if (!letter.empty()) button->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});
    }

    kept.revert->primary(true);

    kept.followed();

    keep(kept.table->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->followed();

        return false;
    }));

    keep(kept.steps->on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) { return kept_->keyed_in(what); }));

    keep(kept.revert->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        if (const shelf::Entry* one = kept_->current()) kept_->reverting = one->number;

        close();

        return true;
    }));

    keep(kept.back->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        if (const shelf::Entry* one = kept_->current()) kept_->returning = one->number;

        close();

        return true;
    }));

    keep(close_button->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    }));

    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        const auto held = shared_from_this();

        close();

        return true;
    }));
}

HistoryDialog::~HistoryDialog() = default;

// The number of the entry to undo, if the window was closed with "Undo entry".
std::optional<std::uint64_t> HistoryDialog::reverting() const { return kept_->reverting; }

// The number of the entry whose state to return to, if the window was closed with "Return to this
// state".
std::optional<std::uint64_t> HistoryDialog::returning() const { return kept_->returning; }

}
