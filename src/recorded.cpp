#include "recorded.hpp"

#include <filesystem>
#include <string>
#include <variant>

#include "talcite/fs.hpp"

#include "den.hpp"
#include "planrows.hpp"

// An entry of the library history read as the items it moved, for the history window: the bounds
// of its items are found once, and an item is put together from its steps only when its row is
// shown. A change made outside twa is one item per thing that appeared, vanished or changed.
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

}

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

// The entry's items: for a change from outside the things it saw, otherwise its item bounds. The
// entry must outlive this reading.
Recorded::Recorded(const shelf::Entry& entry) : entry_(&entry) {
    if (entry.cause != shelf::Cause::outside) {
        starts_ = bounds(entry);

        return;
    }

    for (std::size_t at = 0; at < entry.steps.size(); ++at)
        if (std::holds_alternative<shelf::Seen>(entry.steps[at])) starts_.push_back(at);
}

// The number of items.
std::size_t Recorded::size() const { return starts_.size(); }

// What a change from outside saw, for one of its items; nothing in any other entry.
const shelf::Seen* Recorded::seen(std::size_t item) const {
    if (entry_->cause != shelf::Cause::outside) return nullptr;

    return std::get_if<shelf::Seen>(&entry_->steps[starts_[item]]);
}

// An item put together from its steps, as the plan window would show it: its place is the move of
// the item itself (in an undo entry the last of its moves, in other entries the first; moves into
// or out of twa's own folder, where the trash lives, do not count). A drop in and a mailbox sync
// take the folder they made as the item's place; an item that was only approved, the place where it
// was approved.
shelf::Placement Recorded::placement(std::size_t item) const {
    const shelf::Entry& one = *entry_;
    const std::size_t from = starts_[item];
    const std::size_t upto = item + 1 < starts_.size() ? starts_[item + 1] : one.steps.size();

    shelf::Placement made;

    for (std::size_t at = from; at < upto; ++at) {
        made.steps.push_back(one.steps[at]);

        if (const auto* moved = std::get_if<shelf::Moved>(&one.steps[at]);
            moved != nullptr && !shelf::inside_den(moved->from) && !shelf::inside_den(moved->to) &&
            (made.from.empty() || one.cause == shelf::Cause::undo)) {
            made.from = moved->from;
            made.to = moved->to;
        }
    }

    if (one.cause == shelf::Cause::drop || one.cause == shelf::Cause::sync)
        if (const auto* built = std::get_if<shelf::Made>(&one.steps[from])) made.to = built->at;

    // An item that was only approved stays where it was approved.
    for (std::size_t at = from; at < upto && made.from.empty() && made.to.empty(); ++at)
        if (const auto* approved = std::get_if<shelf::Approved>(&one.steps[at])) {
            made.from = approved->at;
            made.to = approved->at;
        }

    return made;
}

// The file rows of an item. A drop in shows the brought files, as in the plan window, but without
// the folder they came from: history does not know it, so the left side is just the name; a mailbox
// sync the same way, with what went to the trash. An item without moves (only created folders, or
// only the trash) is its first created folder. Any other item's place is already a move, so its
// rows are worked out as in the undo window: a folder is recognized by the steps under it. A change
// from outside is one row: what appeared has only a right side, what vanished only a left side.
std::vector<talcite::ui::DiffRow> Recorded::files(std::size_t item) const {
    const shelf::Entry& one = *entry_;

    if (const shelf::Seen* what = seen(item)) {
        talcite::ui::DiffRow row;

        if (what->how != shelf::Noticed::appeared) row.left = side(what->at);
        if (what->how != shelf::Noticed::vanished) row.right = side(what->at);

        return {std::move(row)};
    }

    const shelf::Placement made = placement(item);

    if (one.cause == shelf::Cause::drop || one.cause == shelf::Cause::sync) return rowed(made, shelf::Cause::drop, true);

    if (made.from.empty())
        if (const auto* built = std::get_if<shelf::Made>(&one.steps[starts_[item]]))
            return {talcite::ui::DiffRow{std::nullopt, side(built->at / "")}};

    return rowed(made, shelf::Cause::undo, true);
}

}
