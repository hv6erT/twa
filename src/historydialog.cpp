#include "twa/historydialog.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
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
#include "den.hpp"
#include "dialogs.hpp"
#include "planrows.hpp"

// The library history window: entries at the top, newest first; below them, the steps of the entry
// under the cursor, in a diff view of the same rows as the files of an item in the plan window (one
// hunk per item, a film together with its subtitles). The window only chooses: "Undo entry" and "Return to this state" hand back
// the entry number (`reverting`, `returning`), and the screen does the undoing, through the plan
// window and execution.
namespace twa::ui {

namespace {

// The path as the system spells it: with backslashes on Windows, even when it arrived written with
// forward slashes (from a history entry file or from a portable name).
std::string spelled(const std::filesystem::path& one) {
    std::filesystem::path made = one;

    made.make_preferred();

    return talcite::fs::to_string(made);
}

// One side of a diff row that shows just the path, spelled the system's way.
talcite::ui::DiffSide side(const std::filesystem::path& one) { return talcite::ui::DiffSide{spelled(one), {}, {}}; }

// The indices of the steps where each item of the entry starts; an entry written without item
// bounds counts every step as its own item. A bound equal to the number of steps is an item that an
// interrupted program opened but did nothing in, so it is dropped.
std::vector<std::size_t> bounds(const shelf::Entry& one) {
    std::vector<std::size_t> made = one.starts;

    if (made.empty())
        for (std::size_t at = 0; at < one.steps.size(); ++at) made.push_back(at);

    while (!made.empty() && made.back() >= one.steps.size()) made.pop_back();

    return made;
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

// The steps of an entry as diff hunks, one per item. Changes made outside twa give one hunk per
// thing: something that appeared has only a right side, something that vanished only a left side,
// something that changed both. Everything else goes by item, and an item is shown as in the plan
// window: its place is the move of the item itself (in an undo entry the last of its moves, in
// other entries the first; moves into or out of twa's own folder, where the trash lives, do not
// count).
std::vector<talcite::ui::DiffHunk> hunked(const shelf::Entry& one) {
    std::vector<talcite::ui::DiffHunk> made;

    if (one.cause == shelf::Cause::outside) {
        for (const shelf::Step& step : one.steps) {
            const auto* seen = std::get_if<shelf::Seen>(&step);

            if (seen == nullptr) continue;

            talcite::ui::DiffRow row;

            if (seen->how != shelf::Noticed::appeared) row.left = side(seen->at);
            if (seen->how != shelf::Noticed::vanished) row.right = side(seen->at);

            made.push_back(talcite::ui::DiffHunk{{}, {std::move(row)}, false, {}});
        }

        return made;
    }

    const std::vector<std::size_t> starts = bounds(one);

    for (std::size_t group = 0; group < starts.size(); ++group) {
        const std::size_t from = starts[group];
        const std::size_t upto = group + 1 < starts.size() ? starts[group + 1] : one.steps.size();

        shelf::Placement placement;

        for (std::size_t at = from; at < upto; ++at) {
            placement.steps.push_back(one.steps[at]);

            if (const auto* moved = std::get_if<shelf::Moved>(&one.steps[at]);
                moved != nullptr && !shelf::inside_den(moved->from) && !shelf::inside_den(moved->to) &&
                (placement.from.empty() || one.cause == shelf::Cause::undo)) {
                placement.from = moved->from;
                placement.to = moved->to;
            }
        }

        // A drop in shows the brought files as rows, as in the plan window, but without the folder
        // they came from: history does not know it, so the left side is just the name. A mailbox
        // sync is shown the same way: the brought files and what went to the trash.
        if (one.cause == shelf::Cause::drop || one.cause == shelf::Cause::sync) {
            if (const auto* built = std::get_if<shelf::Made>(&one.steps[from])) placement.to = built->at;

            made.push_back(talcite::ui::DiffHunk{{}, rowed(placement, shelf::Cause::drop), false, {}});

            continue;
        }

        // An item without moves (only created folders, or only the trash): its first step says where.
        if (placement.from.empty()) {
            if (const auto* built = std::get_if<shelf::Made>(&one.steps[from])) {
                made.push_back(
                    talcite::ui::DiffHunk{{}, {talcite::ui::DiffRow{std::nullopt, side(built->at / "")}}, false, {}});

                continue;
            }
        }

        // Here the item's place is already a move, so the rows are worked out as in the undo
        // window: a folder is recognized by the steps under it, not by the cause of the entry.
        made.push_back(talcite::ui::DiffHunk{{}, rowed(placement, shelf::Cause::undo), false, {}});
    }

    return made;
}

struct HistoryDialog::Held {
    std::vector<shelf::Entry> entries;

    std::shared_ptr<talcite::ui::Table> table;
    std::shared_ptr<talcite::ui::DiffViewer> viewer;
    std::shared_ptr<talcite::ui::Button> revert;
    std::shared_ptr<talcite::ui::Button> back;

    std::optional<std::uint64_t> reverting;
    std::optional<std::uint64_t> returning;

    // The entry under the cursor, or null when there is none; the rows run from the newest.
    [[nodiscard]] const shelf::Entry* current() const {
        const std::optional<std::size_t> at = table->which();

        if (!at.has_value() || *at >= entries.size()) return nullptr;

        return &entries[entries.size() - 1 - *at];
    }

    // Makes the preview and the buttons follow the cursor. An entry from outside twa cannot be
    // undone (it has no inverse), and there is no point returning to the state after the newest.
    void followed() {
        const shelf::Entry* one = current();

        const auto hunks = std::make_shared<const std::vector<talcite::ui::DiffHunk>>(
            one != nullptr ? hunked(*one) : std::vector<talcite::ui::DiffHunk>{});

        viewer->source(
            [hunks](std::size_t from, std::size_t most) {
                std::vector<talcite::ui::DiffHunk> made;

                for (std::size_t at = from; at < hunks->size() && made.size() < most; ++at) made.push_back((*hunks)[at]);

                return std::optional{made};
            },
            hunks->size());

        revert->enabled(one != nullptr && one->cause != shelf::Cause::outside);
        back->enabled(one != nullptr && table->which().value_or(0) > 0);
    }
};

// Builds the history window for the library at `root`: the table of entries, the diff view of the
// selected entry and the "Undo entry", "Return to this state" and "Close" buttons.
HistoryDialog::HistoryDialog(std::vector<shelf::Entry> entries, std::filesystem::path root)
    : talcite::ui::Form(filled(Lang::instance().get("history", "title"), {spelled(root.filename())})),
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

    kept.viewer = std::make_shared<talcite::ui::DiffViewer>();
    kept.viewer->role("twa.plan");
    kept.viewer->titles(said.get("history", "before"), said.get("history", "after"));

    // The entries take the top third of the window, the steps the rest. Both requests are computed
    // from the room of the whole column, so asking again while painting gives the same answers.
    const auto upper = std::make_shared<talcite::ui::Box>([](talcite::ui::Size room) {
        return talcite::ui::Size{room.wide, std::max(room.high / 3, 3)};
    });

    upper->children().add(kept.table);

    const auto lower = std::make_shared<talcite::ui::Box>(
        [](talcite::ui::Size room) { return talcite::ui::Size{room.wide, room.high}; });

    lower->children().add(kept.viewer);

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

    (void)kept.table->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->followed();

        return false;
    });

    (void)kept.revert->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        if (const shelf::Entry* one = kept_->current()) kept_->reverting = one->number;

        close();

        return true;
    });

    (void)kept.back->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        if (const shelf::Entry* one = kept_->current()) kept_->returning = one->number;

        close();

        return true;
    });

    (void)close_button->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    });

    (void)on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::escape) return false;

        const auto held = shared_from_this();

        close();

        return true;
    });
}

HistoryDialog::~HistoryDialog() = default;

// The number of the entry to undo, if the window was closed with "Undo entry".
std::optional<std::uint64_t> HistoryDialog::reverting() const { return kept_->reverting; }

// The number of the entry whose state to return to, if the window was closed with "Return to this
// state".
std::optional<std::uint64_t> HistoryDialog::returning() const { return kept_->returning; }

}
