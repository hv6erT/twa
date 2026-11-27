#include "queue.hpp"

#include <utility>

#include "tal/key.hpp"
#include "tal/layout.hpp"

#include "said.hpp"

namespace twa {

// The card of the queue of operations, `queue` when it is given at once; a card read from a layout
// is given the screen's queue later (`show`). It tells `Restated` when it is given the queue and
// `Moved` when its cursor moves.
QueueCard::QueueCard(std::shared_ptr<Operations> queue) : queue_(std::move(queue)) {}

// A card of the queue from the record of a layout; the screen gives it the queue.
std::shared_ptr<QueueCard> QueueCard::restored(const tal::json::Value& record) {
    auto made = std::make_shared<QueueCard>();

    made->named_from(record);

    return made;
}

// "Operations", whatever the queue holds.
std::string QueueCard::title() const { return said::operations::title(); }

// The card as the layout keeps it: its kind and id.
tal::json::Value QueueCard::saved() const { return recorded(); }

// A view of the card for a pane.
std::shared_ptr<View> QueueCard::viewed() { return std::make_shared<QueueView>(std::static_pointer_cast<QueueCard>(shared_from_this())); }

// Shows `queue`, once; a card showing a queue keeps it.
void QueueCard::show(std::shared_ptr<Operations> queue) {
    if (queue_ != nullptr || queue == nullptr) return;

    queue_ = std::move(queue);

    Restated made;

    told(made);
}

// Puts the cursor on `row` (a view's table moved it), telling `Moved`.
void QueueCard::cursor(std::size_t row) {
    if (row == cursor_) return;

    cursor_ = row;

    Moved made;

    told(made);
}

// The operation under the cursor, or none.
std::shared_ptr<Operation> QueueCard::current() const {
    if (queue_ == nullptr || cursor_ >= queue_->all().size()) return nullptr;

    return queue_->all()[cursor_];
}

// A view of the queue, in the class "queue": a row each, with its stage, what it does and how far
// it is, over a line of its keys; the cursor is the card's. Del stops the operation under the
// cursor (Enter on one that asks is left to the screen, which shows its question again). Until the
// card has the queue it shows nothing.
QueueView::QueueView(std::shared_ptr<QueueCard> card) : View(card) {
    add_class("queue");
    hooks_.add(card->on<Restated>([this](Restated&) { built(); }));
    hooks_.add(card->on<Moved>([this](Moved&) {
        if (table_ != nullptr && *table_->current != queue().cursor()) table_->current = queue().cursor();
    }));
    built();
}

// The card shown.
QueueCard& QueueView::queue() const { return static_cast<QueueCard&>(card()); }

// The focus goes to the table.
void QueueView::focus_in() {
    if (table_ != nullptr) table_->focus();
}

// The table of the queue over the line of its keys, in a column, once the card has the queue.
void QueueView::built() {
    if (table_ != nullptr || queue().queue() == nullptr) return;

    tal::Column& column = children().add<tal::Column>();

    table_ = &column.children().add<tal::Table>(queue().queue(), std::vector<tal::Heading>{{said::operations::stage(), tal::Share{0, 8}}, {said::operations::what(), tal::Share{3, 20}}, {said::operations::progress(), tal::Share{2, 12}}, {std::string{}, tal::Share{0, 10}}});
    table_->share(tal::Share{1, 0});
    table_->current = queue().cursor();

    tal::Label& keys = column.children().add<tal::Label>(said::operations::keys());

    keys.add_class("status");

    hooks_.add(table_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(table_->current)) queue().cursor(*table_->current);
    }));

    hooks_.add(table_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const std::shared_ptr<Operation> under = queue().current();

        if (under == nullptr || what.key.mods() != tal::Mods{}) return;

        if (what.key.code() == tal::Code::remove) {
            what.take();
            under->cancel();
        }
    }));
}

}
