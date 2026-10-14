#include "planlines.hpp"

#include <algorithm>
#include <bit>
#include <stdexcept>

// The shape of a list of plan items, in the plan window and in the history window: which line
// stands in which row. The list is never held as a vector of lines. It is a fixed sequence of
// blocks, laid when the list is made: the new library (when there is one), then for every group
// that has items its heading (in a headed list) and its items. Each block has a height: the library
// one row and its layouts while they are open; a heading one row; an item in an open group one row,
// its choices while they are open and its files while they are unfolded, and in a folded group none;
// the in-order group never opens, so it is only its heading. The heights stand in a Fenwick tree of prefix sums, so the row of a line,
// the line of a row, and every change of shape cost O(log n) in the number of items, however long
// the plan; folding a group changes each of its items once.
//
// Every change of shape tells which rows it replaced (`Change`), for the table to follow
// (`Table::changed`), so the table keeps its place, its cursor and its selection.
namespace twa::ui {

namespace {

// The index of a group in the per-group arrays.
std::size_t slot(Group group) { return static_cast<std::size_t>(group); }

}

// The resting shape of a plan's list: no choices open, no files unfolded. What waits for a
// decision is open; what is ready is open only when nothing waits, since then it is all there is to
// look at. What is unknown opens only when dropping, where it lands as it is; the clashes and the
// copies the library already holds stand open, since they are few and say why something does not
// happen. The in-order group is only a heading with a count.
Lines::Shape Lines::resting(const Decisions& decisions, bool library) {
    Shape made;

    for (const Group group : groups) made.items[slot(group)] = decisions.items(group);

    made.open[slot(Group::decide)] = true;
    made.open[slot(Group::ready)] = decisions.items(Group::decide).empty();
    made.open[slot(Group::clashing)] = true;
    made.open[slot(Group::unknown)] = decisions.plan().cause == shelf::Cause::drop;
    made.open[slot(Group::present)] = true;
    made.open[slot(Group::tidy)] = false;
    made.library = library;

    return made;
}

// The list of a plan in its resting shape.
Lines::Lines(const Decisions& decisions, bool library) : Lines(resting(decisions, library)) {}

// The blocks of a list of the given shape, every item in its rest: no choices open, no files
// unfolded.
Lines::Lines(Shape shape) : open_(shape.open), library_(shape.library) {
    std::size_t many = 0;

    for (const std::vector<std::size_t>& items : shape.items)
        for (const std::size_t item : items) many = std::max(many, item + 1);

    block_of_.assign(many, SIZE_MAX);

    if (shape.library) blocks_.push_back(Block{Kind::library});

    for (const Group group : groups) {
        const std::vector<std::size_t>& items = shape.items[slot(group)];

        if (items.empty()) continue;

        if (shape.headed) {
            heading_of_[slot(group)] = blocks_.size();
            blocks_.push_back(Block{Kind::group, group});
        }

        begin_of_[slot(group)] = blocks_.size();

        for (const std::size_t item : items) {
            block_of_[item] = blocks_.size();
            blocks_.push_back(Block{Kind::item, group, item});
        }

        end_of_[slot(group)] = blocks_.size();
    }

    // The tree is laid in one pass: every node takes its own height and hands its sum to its parent.
    heights_.resize(blocks_.size());
    sums_.assign(blocks_.size() + 1, 0);

    for (std::size_t at = 0; at < blocks_.size(); ++at) {
        heights_[at] = height(at);
        sums_[at + 1] += heights_[at];

        if (const std::size_t parent = (at + 1) + ((at + 1) & (~(at + 1) + 1)); parent < sums_.size()) sums_[parent] += sums_[at + 1];
    }
}

// The number of rows of the list.
std::size_t Lines::rows() const { return before(blocks_.size()); }

// The line in a row of the list; the row must be below `rows()`.
Line Lines::at(std::size_t row) const {
    const std::size_t block = block_at(row);
    const Block& one = blocks_[block];
    const std::size_t inside = row - before(block);

    switch (one.kind) {
        case Kind::library: return inside == 0 ? Line{Kind::library} : Line{Kind::layout, Group::decide, 0, inside - 1};
        case Kind::group: return Line{Kind::group, one.group};
        default: break;
    }

    if (inside == 0) return Line{Kind::item, one.group, one.item};

    const std::size_t choices = opened_ == one.item ? choices_ : 0;

    if (inside - 1 < choices) return Line{Kind::choice, one.group, one.item, inside - 1};

    return Line{Kind::file, one.group, one.item, inside - 1 - choices};
}

// The row of a line, or nothing when the line is not in the list: a folded group, choices that are
// not open, files that are not unfolded.
std::optional<std::size_t> Lines::row(const Line& line) const {
    switch (line.kind) {
        case Kind::library: return library_ ? std::optional<std::size_t>{0} : std::nullopt;
        case Kind::layout:
            return library_ && laying_ && line.index < layouts.size() ? std::optional<std::size_t>{1 + line.index} : std::nullopt;
        case Kind::group:
            if (const std::optional<std::size_t> heading = heading_of_[slot(line.group)]) return before(*heading);

            return std::nullopt;
        default: break;
    }

    const std::optional<std::size_t> block = visible(line.item);

    if (!block) return std::nullopt;

    const std::size_t top = before(*block);
    const std::size_t choices = opened_ == line.item ? choices_ : 0;

    if (line.kind == Kind::item) return top;

    if (line.kind == Kind::choice) return line.index < choices ? std::optional<std::size_t>{top + 1 + line.index} : std::nullopt;

    return line.index < unfolded(line.item) ? std::optional<std::size_t>{top + 1 + choices + line.index} : std::nullopt;
}

// The row for `aim`: that line, else (for a layout) the library, else its item, else its group,
// else the first item in view, else the top.
std::size_t Lines::nearest(const Line& aim) const {
    if (const std::optional<std::size_t> at = row(aim)) return *at;

    if ((aim.kind == Kind::library || aim.kind == Kind::layout) && library_) return 0;

    if (aim.kind == Kind::item || aim.kind == Kind::choice || aim.kind == Kind::file)
        if (const std::optional<std::size_t> at = row(Line{Kind::item, aim.group, aim.item})) return *at;

    if (aim.kind != Kind::library && aim.kind != Kind::layout)
        if (const std::optional<std::size_t> at = row(Line{Kind::group, aim.group})) return *at;

    return first();
}

// The row of the first item in view, in what waits for a decision when anything does; without
// one, the top.
std::size_t Lines::first() const {
    for (const Group group : groups) {
        const std::size_t begin = begin_of_[slot(group)];

        if (begin < end_of_[slot(group)] && heights_[begin] > 0) return before(begin);
    }

    return 0;
}

// The row of the first group heading below `row`.
std::optional<std::size_t> Lines::heading_after(std::size_t row) const {
    for (const Group group : groups)
        if (const std::optional<std::size_t> heading = heading_of_[slot(group)])
            if (const std::size_t at = before(*heading); at > row) return at;

    return std::nullopt;
}

// The row of the last group heading above `row`: from inside a group, its own heading.
std::optional<std::size_t> Lines::heading_before(std::size_t row) const {
    std::optional<std::size_t> made;

    for (const Group group : groups)
        if (const std::optional<std::size_t> heading = heading_of_[slot(group)])
            if (const std::size_t at = before(*heading); at < row) made = at;

    return made;
}

// Whether a group stands open.
bool Lines::open(Group group) const { return open_[slot(group)]; }

// How many file rows of the item are unfolded.
std::size_t Lines::unfolded(std::size_t item) const {
    const auto at = unfolded_.find(item);

    return at == unfolded_.end() ? 0 : at->second;
}

// The rows of the list without the open choices and layouts: what the window counts on, together
// with the most choices an item has, so that its height does not follow the cursor.
std::size_t Lines::steady() const {
    std::size_t made = rows();

    if (opened_ && visible(*opened_)) made -= choices_;

    if (laying_) made -= layouts.size();

    return made;
}

// Opens `choices` rows of choices under the item. Only one item has its choices open, so those of
// another must have been closed first.
Lines::Change Lines::opening(std::size_t item, std::size_t choices) {
    if (opened_) throw std::logic_error{"The choices of another item are still open."};

    opened_ = item;
    choices_ = choices;

    const std::optional<std::size_t> block = visible(item);

    if (!block) return {};

    grown(*block);

    return Change{before(*block) + 1, 0, choices};
}

// Closes the open choices, if any.
Lines::Change Lines::closing() {
    if (!opened_) return {};

    const std::optional<std::size_t> block = visible(*opened_);
    const std::size_t gone = choices_;

    opened_.reset();
    choices_ = 0;

    if (!block) return {};

    grown(*block);

    return Change{before(*block) + 1, gone, 0};
}

// Opens or closes the layouts under the new library.
Lines::Change Lines::laid(bool open) {
    if (!library_ || laying_ == open) return {};

    laying_ = open;
    grown(0);

    return open ? Change{1, 0, layouts.size()} : Change{1, layouts.size(), 0};
}

// Unfolds `files` rows of the item's files, or folds them with none. They stand under its choices.
Lines::Change Lines::unfolding(std::size_t item, std::size_t files) {
    const std::size_t was = unfolded(item);

    if (was == files) return {};

    if (files == 0) unfolded_.erase(item);
    else unfolded_[item] = files;

    const std::optional<std::size_t> block = visible(item);

    if (!block) return {};

    const std::size_t at = before(*block) + 1 + (opened_ == item ? choices_ : 0);

    grown(*block);

    return Change{at, was, files};
}

// Opens or folds a group. Folding takes the open choices of an item in it along: they belong to a
// row that is no longer there.
Lines::Change Lines::folding(Group group, bool open) {
    const std::optional<std::size_t> heading = heading_of_[slot(group)];

    if (group == Group::tidy || !heading || open_[slot(group)] == open) return {};

    const std::size_t at = before(begin_of_[slot(group)]);
    const std::size_t end = end_of_[slot(group)];
    const std::size_t was = before(end) - at;

    if (!open && opened_ && blocks_[block_of_[*opened_]].group == group) {
        opened_.reset();
        choices_ = 0;
    }

    open_[slot(group)] = open;

    for (std::size_t block = begin_of_[slot(group)]; block < end; ++block) grown(block);

    return Change{at, was, before(end) - at};
}

// The height a block has in the present shape of the list.
std::size_t Lines::height(std::size_t block) const {
    const Block& one = blocks_[block];

    switch (one.kind) {
        case Kind::library: return 1 + (laying_ ? layouts.size() : 0);
        case Kind::group: return 1;
        default: break;
    }

    if (!open_[slot(one.group)]) return 0;

    return 1 + (opened_ == one.item ? choices_ : 0) + unfolded(one.item);
}

// The number of rows before a block: the sum of the heights of the blocks before it.
std::size_t Lines::before(std::size_t block) const {
    std::size_t made = 0;

    for (std::size_t at = block; at > 0; at &= at - 1) made += sums_[at];

    return made;
}

// The block a row falls into: the first block whose rows reach past it. The descent goes down the
// tree from its widest node, so blocks without rows (items of a folded group) are passed over.
std::size_t Lines::block_at(std::size_t row) const {
    std::size_t at = 0;
    std::size_t rest = row;

    for (std::size_t step = std::bit_floor(blocks_.size()); step > 0; step >>= 1)
        if (at + step <= blocks_.size() && sums_[at + step] <= rest) {
            at += step;
            rest -= sums_[at];
        }

    return at;
}

// The block of an item when it has rows in the list.
std::optional<std::size_t> Lines::visible(std::size_t item) const {
    if (item >= block_of_.size() || block_of_[item] == SIZE_MAX) return std::nullopt;

    const std::size_t block = block_of_[item];

    return heights_[block] > 0 ? std::optional<std::size_t>{block} : std::nullopt;
}

// Brings a block to its height in the present shape, and the tree with it.
void Lines::grown(std::size_t block) {
    const std::size_t now = height(block);
    const std::size_t was = heights_[block];

    if (now == was) return;

    heights_[block] = now;

    // The difference is added modulo the word: a smaller height wraps around and still leaves every
    // node at its true sum.
    const std::size_t by = now - was;

    for (std::size_t at = block + 1; at < sums_.size(); at += at & (~at + 1)) sums_[at] += by;
}

}
