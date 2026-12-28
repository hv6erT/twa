#include "historycard.hpp"

#include <algorithm>
#include <utility>

#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"

#include "said.hpp"

namespace twa {

// The history of the library at `root` of `files`, read in the background at once.
HistoryCard::HistoryCard(tal::Port<tal::fs::Files> files, tal::Path root) : files_(std::move(files)), root_(std::move(root)) { relook(); }

// Stops the reading before the rest goes.
HistoryCard::~HistoryCard() { reads_.cancel(); }

// A history out of its record in a layout: its id and the root of its library; none without one.
std::shared_ptr<HistoryCard> HistoryCard::restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record) {
    const tal::json::Value* root = record.kind() == tal::json::Kind::object ? record.find("root") : nullptr;
    const tal::Path where = root != nullptr && root->kind() == tal::json::Kind::string ? tal::Path::restored(root->string()) : tal::Path{};
    auto made = std::make_shared<HistoryCard>(std::move(files), where);

    made->take_id(record);

    return made;
}

// "Library history: " and the name of the library.
std::string HistoryCard::title() const { return said::chronicle::card_title(std::string{root_.name()}); }

// The card as the layout keeps it: its kind and id and the root of its library.
tal::json::Value HistoryCard::saved() const {
    tal::json::Value made = recorded();

    made.put("root", std::string{root_.stored()});

    return made;
}

// A view of the card for a pane.
std::shared_ptr<View> HistoryCard::viewed() { return std::make_shared<HistoryView>(std::static_pointer_cast<HistoryCard>(shared_from_this())); }

// The entry `number`, or none.
const HistoryEntry* HistoryCard::entry(std::uint64_t number) const {
    const auto found = std::find_if(entries_.begin(), entries_.end(), [number](const HistoryEntry& one) { return one.number == number; });

    return found == entries_.end() ? nullptr : &*found;
}

// Shows the steps of the entry `number`, or hides them again.
void HistoryCard::toggle(std::uint64_t number) {
    if (entry(number) == nullptr) return;

    if (!open_.erase(number)) open_.insert(number);

    tell_restated();
}

// Asks for the entry `number` to be taken back (`RevertAsked`); nothing for one undone already, one
// that reverts another, or while something is taken back.
void HistoryCard::revert(std::uint64_t number) {
    const HistoryEntry* one = entry(number);

    if (one == nullptr || reverting_ || undone_.contains(number) || one->reverts) return;

    ask_reverted({number});
}

// Asks for every entry newer than `number` that is not undone and reverts nothing to be taken back,
// the newest first (`RevertAsked`); nothing when there is none.
void HistoryCard::return_to(std::uint64_t number) {
    if (reverting_ || entry(number) == nullptr) return;

    std::vector<std::uint64_t> newer;

    for (auto one = entries_.rbegin(); one != entries_.rend() && one->number > number; ++one)
        if (!undone_.contains(one->number) && !one->reverts) newer.push_back(one->number);

    if (newer.empty()) return;

    ask_reverted(std::move(newer));
}

// Asks for the entries `numbers` to be taken back (`RevertAsked`), the card saying so meanwhile.
void HistoryCard::ask_reverted(std::vector<std::uint64_t> numbers) {
    reverting_ = true;
    note_ = said::chronicle::reverting();
    tell_restated();

    RevertAsked asked{*this, std::move(numbers)};

    tell(asked);
    reverts_.run(take_reverted(asked.outcome));
}

// Waits for the outcome of the taking back asked for: why it stopped, or nothing when all of it
// came back; the history is read again.
tal::Task<void> HistoryCard::take_reverted(tal::Pending<std::string> outcome) {
    tal::Task<std::string> answered = outcome.task();
    const std::string why = co_await std::move(answered);

    reverting_ = false;
    note_ = why.empty() ? std::string{} : said::chronicle::refused(why);
    relook();
}

// Reads the history again, in the background (`read`).
void HistoryCard::relook() {
    ++generation_;
    reading_ = true;
    tell_restated();
    reads_.run(read(generation_));
}

// Tells the views to show the card anew.
void HistoryCard::tell_restated() {
    Restated made;

    tell(made);
}

// The entries of the history (`chronicle_of`) and which are undone (`undone_in`); nothing once it
// was asked again (`generation`).
tal::Task<void> HistoryCard::read(std::uint64_t generation) {
    std::vector<HistoryEntry> got = co_await chronicle_of(files_, root_);

    if (generation != generation_) co_return;

    undone_ = undone_in(got);
    entries_ = std::move(got);
    reading_ = false;
    tell_restated();
}

// The lines of the card, given whole.
class HistoryView::Lines : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override { return column == 0 ? rows_.at(row) : tal::Entry{}; }

    // Holds `made` in place of the lines there were.
    void set(std::vector<tal::Entry> made) {
        rows_ = std::move(made);
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

    // The text of the line `row`.
    [[nodiscard]] const std::string& text(std::size_t row) const { return rows_.at(row).text; }

private:
    std::vector<tal::Entry> rows_;
};

// The view of the card, in the class "history": the entries from the newest, each with its
// number, its time and what it did (an undone one marked, one that reverts another saying which),
// its steps under it when open; the note of the last taking back; the hint and the answers ("Undo
// the entry", "Return to this state"). Enter opens and closes an entry, Ctrl+Z takes it back.
HistoryView::HistoryView(std::shared_ptr<HistoryCard> card) : View(card), lines_(std::make_shared<Lines>()) {
    add_class("history");

    tal::Column& column = children().add<tal::Column>();

    table_ = &column.children().add<tal::Table>(lines_, std::vector<tal::Heading>{{std::string{}, tal::Share{1, 30}, tal::Edge::start}});
    table_->heading = false;
    table_->set_share(tal::Share{1, 0});
    hint_ = &column.children().add<tal::Label>(said::chronicle::hint());
    hint_->add_class("hint");
    hint_->wrap = true;
    answers_ = &column.children().add<tal::Row>(2);
    revert_ = std::make_shared<tal::Action>(said::chronicle::revert());
    back_ = std::make_shared<tal::Action>(said::chronicle::return_to());

    hooks_.add(revert_->on<tal::Run>([this](tal::Run&) {
        if (const std::optional<std::uint64_t> number = current()) history().revert(*number);
    }));
    hooks_.add(back_->on<tal::Run>([this](tal::Run&) {
        if (const std::optional<std::uint64_t> number = current()) history().return_to(*number);
    }));
    hooks_.add(card->on<Restated>([this](Restated&) { show(); }));
    hooks_.add(on<tal::Arranged>([this](tal::Arranged&) { retired_.clear(); }));
    hooks_.add(table_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        if (what.row < numbers_.size() && numbers_[what.row]) history().toggle(*numbers_[what.row]);
    }));
    hooks_.add(table_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != *tal::Key::from_string("Ctrl+Z")) return;

        what.take();

        if (const std::optional<std::uint64_t> number = current()) history().revert(*number);
    }));
    show();
}

// The focus goes to the lines.
void HistoryView::focus_in() { table_->focus(); }

// The card shown.
HistoryCard& HistoryView::history() const { return static_cast<HistoryCard&>(card()); }

// The texts of the lines, in order.
std::vector<std::string> HistoryView::lines() const {
    std::vector<std::string> made;

    for (std::size_t at = 0; at < lines_->rows(); ++at) made.push_back(lines_->text(at));

    return made;
}

// The entry of the line under the cursor, or none.
std::optional<std::uint64_t> HistoryView::current() const {
    const std::optional<std::size_t> row = *table_->current;

    return row && *row < numbers_.size() ? numbers_[*row] : std::nullopt;
}

// Shows the lines, the note and the answers as the card stands.
void HistoryView::show() {
    const HistoryCard& card = history();
    std::vector<tal::Entry> made;
    std::vector<std::optional<std::uint64_t>> numbers;
    const auto line = [&made, &numbers](std::string text, std::string part, std::optional<std::uint64_t> number) {
        made.push_back(tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false});
        numbers.push_back(number);
    };

    while (!answers_->children().empty()) retired_.push_back(answers_->children().remove(*answers_->children().begin()));

    if (!card.note().empty()) line(card.note(), "group", std::nullopt);

    if (card.entries().empty()) line(card.reading() ? said::chronicle::reading() : said::chronicle::none(), "hint", std::nullopt);

    for (auto one = card.entries().rbegin(); one != card.entries().rend(); ++one) {
        Journal::Record record;

        record.act = one->act;

        for (const Operation::Trace& step : one->steps) record.steps.push_back(Journal::Step{step, false});

        std::string text = said::chronicle::line(std::to_string(one->number), tal::text::date(one->when, tal::text::Style::time), twa::described(record));

        if (one->reverts) text += " · " + said::chronicle::reverts(std::to_string(*one->reverts));

        if (card.undone().contains(one->number)) text += " · " + said::chronicle::undone();

        line(std::move(text), card.undone().contains(one->number) ? "hint" : std::string{}, one->number);

        if (!card.open().contains(one->number)) continue;

        for (const Operation::Trace& step : one->steps) {
            const std::string from = step.from.empty() ? std::string{} : step.from.text();
            const std::string to = step.to.empty() ? std::string{} : step.to.text();

            line("      " + std::string{deed_name(step.deed)} + "  " + from + (from.empty() || to.empty() ? "" : "  → ") + to, "hint", one->number);
        }
    }

    lines_->set(std::move(made));
    numbers_ = std::move(numbers);

    if (!card.reverting() && !card.entries().empty()) {
        (void)answers_->children().add<tal::Button>(revert_);
        (void)answers_->children().add<tal::Button>(back_);
    }
}

}
