#include "twa/records.hpp"

#include <algorithm>
#include <utility>

#include "talcite/box.hpp"
#include "talcite/encoding.hpp"
#include "twa/layout.hpp"

// A list of the daemon's records: friends, invitations, mailboxes with friends, mailboxes, what
// was received. Each of those windows showed its records the same way, and each built it anew: a
// table of one row per record, in a box as tall as the rows (at least four, at most the room), and
// under it the lines that tell more about the record under the cursor. After a refresh from the
// daemon the cursor stays on the same record, found by its id, not by its place, because a record
// that came or went above it would otherwise move it to another one. What the lines say and which
// buttons fit the record stays with the window: only it knows what its records are.
namespace twa::ui {

// A list with the given columns and `lines` lines under it, empty until `listed`. The width of a
// column that has one is its least: a longer heading or cell widens it (`listed`), so a word of
// another language is not cut; the columns without a width share what is left.
Records::Records(std::vector<talcite::ui::TableColumn> columns, std::size_t lines)
    : columns_(std::move(columns)), table_(std::make_shared<talcite::ui::Table>(talcite::ui::TableShape{true, true})) {
    table_->columns(columns_);

    const std::shared_ptr<const std::vector<talcite::ui::TableRow>> all = rows_;

    // The box asks for the rows and the heading, at least four; it clips the wish to the room
    // itself.
    const auto box = std::make_shared<talcite::ui::Box>([all](talcite::ui::Size room) {
        return talcite::ui::Size{room.wide, std::max(static_cast<int>(all->size()) + 1, 4)};
    });

    box->children().add(table_);
    children().add(box);

    // A line keeps its row while it says nothing (`HintStatus`), so the window does not jump when
    // the cursor moves to a record with less to say.
    for (std::size_t at = 0; at < lines; ++at) {
        lines_.push_back(std::make_shared<HintStatus>());
        children().add(lines_.back());
    }
}

// Shows the given records in their order. The cursor stays on the record with the id it stood on,
// when it is still listed; otherwise it goes to the first one, where a new source puts it.
void Records::listed(std::vector<Record> given) {
    const std::optional<std::size_t> at = which();
    const std::string id = at ? ids_[*at] : std::string{};

    rows_->clear();
    ids_.clear();

    for (Record& one : given) {
        ids_.push_back(std::move(one.id));
        rows_->push_back(std::move(one.row));
    }

    std::vector<talcite::ui::TableColumn> fitted = columns_;

    for (std::size_t column = 0; column < fitted.size(); ++column) {
        talcite::ui::TableColumn& one = fitted[column];

        if (one.wide <= 0) continue;

        one.wide = std::max(one.wide, talcite::width(one.title));

        for (const talcite::ui::TableRow& row : *rows_)
            if (column < row.size() && !row[column].spans) one.wide = std::max(one.wide, talcite::width(row[column].text));
    }

    table_->columns(std::move(fitted));

    const std::shared_ptr<const std::vector<talcite::ui::TableRow>> all = rows_;

    table_->source(
        [all](std::size_t from, std::size_t most) {
            std::vector<talcite::ui::TableRow> made;

            for (std::size_t one = from; one < all->size() && made.size() < most; ++one) made.push_back((*all)[one]);

            return made;
        },
        all->size());

    if (at) seek(id);
}

// Puts the cursor on the record with the given id; nothing changes when none has it.
void Records::seek(std::string_view id) {
    const auto found = std::find(ids_.begin(), ids_.end(), id);

    if (found != ids_.end()) table_->which(static_cast<std::size_t>(found - ids_.begin()));
}

// Puts the cursor on the record at place `at`, in the order given to `listed`; nothing changes
// for a place beyond the list.
void Records::which(std::size_t at) {
    if (at < ids_.size()) table_->which(at);
}

// The place of the record under the cursor, in the order given to `listed`, or nothing when the
// list is empty. The table holds as many rows as there are ids, and its cursor stays within them.
std::optional<std::size_t> Records::which() const { return table_->which(); }

// Sets the text of line `at` under the list; an empty one keeps its row. A line beyond those asked
// for is ignored.
void Records::line(std::size_t at, const std::string& text) {
    if (at < lines_.size()) lines_[at]->text(text);
}

}
