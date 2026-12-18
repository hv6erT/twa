#include "queue.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "tal/key.hpp"
#include "tal/text.hpp"

#include "said.hpp"

namespace twa {

namespace {

// The cells of the bar of a row.
constexpr int row_bar = 13;

// The name of `stage` in the glyphs of the signs (`queue.<name>`) and in the parts of the rows.
std::string_view stage_name(Stage stage) {
    switch (stage) {
        case Stage::waiting: return "waiting";
        case Stage::counting: return "counting";
        case Stage::running: return "running";
        case Stage::asking: return "asking";
        case Stage::paused: return "paused";
        case Stage::done: return "done";
        case Stage::failed: return "failed";
        case Stage::cancelled: return "cancelled";
    }

    return {};
}

// Gives `node` the class of `stage` alone among the classes of the stages (none for none), keeping
// its other classes.
void restage(tal::Node& node, std::optional<Stage> stage) {
    for (const Stage one : {Stage::waiting, Stage::counting, Stage::running, Stage::asking, Stage::paused, Stage::done, Stage::failed, Stage::cancelled}) node.drop_class(std::string{stage_name(one)});

    if (stage) node.add_class(std::string{stage_name(*stage)});
}

// Whole percents of `part`, rounded down, so that 100% means done; in four cells, the number on
// the right ("  9%", " 10%", "100%"), so that what stands beside it keeps its place.
std::string percent_of(double part) {
    std::string made = std::to_string(static_cast<int>(std::floor(std::clamp(part, 0.0, 1.0) * 100.0 + 1e-9))) + "%";

    return std::string(4 - made.size(), ' ') + made;
}

// Whether `one` is under way: counting, running or asking.
bool going(const Operation& one) { return one.stage() == Stage::counting || one.stage() == Stage::running || one.stage() == Stage::asking; }

// The lines of `parts` that say something, parted by " · ".
std::string joined(const std::vector<std::string>& parts) {
    std::string made;

    for (const std::string& one : parts) {
        if (one.empty()) continue;

        if (!made.empty()) made += " · ";

        made += one;
    }

    return made;
}

}

// The card of the queue of operations, `queue` when it is given at once; a card read from a layout
// is given the screen's queue later (`show`). It tells `Restated` when it is given the queue and
// `Moved` when its cursor moves to another operation.
QueueCard::QueueCard(std::shared_ptr<Operations> queue) : queue_(std::move(queue)) {}

// A card of the queue from the record of a layout; the screen gives it the queue.
std::shared_ptr<QueueCard> QueueCard::restored(const tal::json::Value& record) {
    auto made = std::make_shared<QueueCard>();

    made->take_id(record);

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

    tell(made);
}

// Puts the cursor on `one` (a view moved it there), telling `Moved`.
void QueueCard::point(const std::shared_ptr<Operation>& one) {
    if (one == cursor_.lock()) return;

    cursor_ = one;

    Moved made;

    tell(made);
}

// Asks the screen about the operation `one` (`TaskAsked`): to stop it, for its menu `at` a place,
// or for its target in a pane.
void QueueCard::ask(TaskAsked::What what, std::shared_ptr<Operation> one, std::optional<tal::Spot> at) const {
    TaskAsked made{what, std::move(one), at};

    tell(made);
}

// The operation the queue is about now: the first under way (counting or running), else the first
// that asks, else the first paused, else the first waiting; none in a queue that came to its end.
std::shared_ptr<Operation> featured(const Operations& queue) {
    for (const Stage stage : {Stage::running, Stage::asking, Stage::paused, Stage::waiting})
        for (const std::shared_ptr<Operation>& one : queue.all())
            if (one->stage() == stage || (stage == Stage::running && one->stage() == Stage::counting)) return one;

    return nullptr;
}

// The operation the bar at the foot of the screen shows: the first that asks (it waits for a
// person), else the one the queue is about (`featured`).
std::shared_ptr<Operation> barred(const Operations& queue) {
    for (const std::shared_ptr<Operation>& one : queue.all())
        if (one->stage() == Stage::asking) return one;

    return featured(queue);
}

// The bar of the queue at the foot of the screen, in the class "tasks": nothing while no operation
// is unfinished; else the sign of the one it shows (`barred`), what it does, its bar and percent
// (the gauge in the class of its stage when paused), and how many more are unfinished ("+N"). One
// that asks says what it asks and that a click answers, without a bar.
TaskBar::TaskBar() : tal::Row(1) {
    add_class("tasks");
    what_->elide = tal::Elide::middle;
    what_->set_share(tal::Share{1, 0});
    gauge_->percent = false;
    gauge_->set_share(tal::Share{0, row_bar});
    more_->add_class("hint");
}

// Shows the state of `queue`.
void TaskBar::show(const Operations& queue) {
    shown_ = barred(queue);

    if (shown_ == nullptr) {
        hold(false);

        return;
    }

    const Stage stage = shown_->stage();
    const auto unfinished = static_cast<std::size_t>(std::count_if(queue.all().begin(), queue.all().end(), [](const std::shared_ptr<Operation>& one) { return !one->finished(); }));
    const bool asks = stage == Stage::asking;

    hold(true);

    if (gauged_ == asks) {
        if (asks) {
            (void)children().remove(*gauge_);
            (void)children().remove(*percent_);
        } else {
            (void)children().insert(2, gauge_);
            (void)children().insert(3, percent_);
        }

        gauged_ = !asks;
    }

    sign_->text = sign(stage);
    restage(*sign_, stage);

    what_->elide = asks ? tal::Elide::end : tal::Elide::middle;

    if (asks) {
        what_->text = said::operations::bar_asks(twa::described(*shown_), questioned(*shown_));
        restage(*what_, stage);
    } else {
        what_->text = twa::described(*shown_);
        restage(*what_, std::nullopt);
    }

    gauge_->busy = stage == Stage::counting;
    gauge_->done = fraction(*shown_);
    restage(*gauge_, stage == Stage::paused ? std::optional<Stage>{stage} : std::nullopt);
    percent_->text = stage == Stage::counting ? staged(stage) : percent_of(fraction(*shown_));
    more_->text = joined({stage == Stage::paused ? staged(stage) : std::string{}, unfinished > 1 ? said::operations::more(std::to_string(unfinished - 1)) : std::string{}});

    if (!more_->text->empty()) more_->text = "· " + *more_->text;
}

// The sign of `stage`: the glyph `queue.<stage>` of the sheet.
std::string TaskBar::sign(Stage stage) const { return std::string{glyph("queue." + std::string{stage_name(stage)})}; }

// What the bar says, its parts in a line; nothing while it shows nothing.
std::string TaskBar::line() const {
    if (!on_) return {};

    return joined({*sign_->text, *what_->text, gauged_ ? *percent_->text : std::string{}, *more_->text});
}

// Puts the parts of the bar in (`on`) or takes them out.
void TaskBar::hold(bool on) {
    if (on == on_) return;

    on_ = on;
    set_share(on ? tal::Share{1, 0} : tal::Share{0, 0});

    if (!on) {
        children().clear();
        gauged_ = false;

        return;
    }

    (void)children().add(sign_);
    (void)children().add(what_);
    (void)children().add(gauge_);
    (void)children().add(percent_);
    (void)children().add(more_);
    gauged_ = true;
}

// How long `left` lasts, as the head of the queue says it: seconds under a minute, minutes and
// seconds under an hour, else hours and minutes.
std::string lasting(std::chrono::seconds left) {
    const auto all = left.count();

    if (all < 60) return said::operations::seconds(std::to_string(all));

    if (all < 3600) return said::operations::minutes(std::to_string(all / 60), std::to_string(all % 60));

    return said::operations::hours(std::to_string(all / 3600), std::to_string(all % 3600 / 60));
}

// The lines of the list: a group, an operation (its number in the queue, its sign, what it does,
// how far it is, its bar) or why it stands.
class QueueView::Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const std::vector<tal::Entry>& one = rows_.at(row);

        return column < one.size() ? one[column] : tal::Entry{};
    }

    // Holds `made` in place of the lines there were.
    void set(std::vector<std::vector<tal::Entry>> made) {
        if (made == rows_) return;

        rows_ = std::move(made);
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// A view of the queue, in the class "queue". At the top the operation it is about now (`featured`):
// its sign and what it does, "Pause" (or "Resume") and "Stop", where it comes from and what it does
// now, its bar and percent, and how much of how much, at what pace, how long is left, and which
// entry of how many; with nothing to be about the top is empty. Under it the operations in groups:
// under way (also those going side by side on other volumes), paused, in the queue (numbered in the
// order they go) and finished, each with its sign (a glyph of the sheet, `queue.<stage>`), what it
// does, how far it is and its bar, and a faint line under it of why it stands (`reasoned`), a
// finished one saying what it did in the past (`ended_said`). Then the line of its keys and a foot
// of how many are in each group, with "Clear finished" while some are. Space pauses or resumes the
// operation under the cursor, Ctrl+Space all of them; Del asks to stop it (`TaskAsked`), Ctrl+Del
// clears the finished; Alt+↑ ↓, Alt+Home and dragging move one waiting in the queue, never past one
// it depends on (the line of the keys says so); Ctrl+Enter asks for its target in a pane and the
// right button for its menu; Enter on a review asks for its window, on a tidying finished for the
// history of its library (Enter on one that asks is left to the screen, which shows its question
// again). Until the card has the queue it shows nothing.
QueueView::QueueView(std::shared_ptr<QueueCard> card) : View(card), rows_(std::make_shared<Rows>()) {
    add_class("queue");
    hooks_.add(card->on<Restated>([this](Restated&) { build(); }));
    // The signs and the bars are the glyphs of the sheet: laid out under another sheet (or first
    // in a document at all), the list is made anew.
    hooks_.add(on<tal::Arranged>([this](tal::Arranged&) {
        std::string now = bar(0.5, 2);

        for (const Stage one : {Stage::waiting, Stage::counting, Stage::running, Stage::asking, Stage::paused, Stage::done, Stage::failed, Stage::cancelled}) now += sign(one);

        if (now == glyphs_) return;

        glyphs_ = std::move(now);
        refresh();
    }));
    hooks_.add(card->on<Moved>([this](Moved&) {
        const std::shared_ptr<Operation> one = queue().current();

        if (table_ == nullptr || one == nullptr) return;

        const std::size_t row = line_of(*one);

        if (row < lines_.size() && *table_->current != row) table_->current = row;
    }));
    build();
}

// The card shown.
QueueCard& QueueView::queue() const { return static_cast<QueueCard&>(card()); }

// The focus goes to the table.
void QueueView::focus_in() {
    if (table_ != nullptr) table_->focus();
}

// The line of `one` in the list; past the last when it is not there.
std::size_t QueueView::line_of(const Operation& one) const {
    for (std::size_t at = 0; at < lines_.size(); ++at)
        if (lines_[at].get() == &one) return at;

    return lines_.size();
}

// A bar of `part` on `cells` cells in the glyphs of the sheet, as `tal::Gauge` draws it: whole
// cells, the cell under way by eighths, the rest.
std::string QueueView::bar(double part, int cells) const {
    const int eighths = static_cast<int>(std::floor(std::clamp(part, 0.0, 1.0) * cells * 8 + 1e-9));
    const int full = eighths / 8;
    const std::string done{glyph("gauge.done")};
    const std::string rest{glyph("gauge.rest")};
    std::string made;

    for (int cell = 0; cell < cells; ++cell) {
        if (cell < full) {
            made += done;

            continue;
        }

        const std::string_view eighth = cell == full && eighths % 8 > 0 ? glyph("gauge.eighth." + std::to_string(eighths % 8)) : std::string_view{};

        made += eighth.empty() ? rest : std::string{eighth};
    }

    return made;
}

// The sign of `stage`: the glyph `queue.<stage>` of the sheet.
std::string QueueView::sign(Stage stage) const { return std::string{glyph("queue." + std::string{stage_name(stage)})}; }

// The top, the list over the line of its keys and the foot, in a column, once the card has the
// queue.
void QueueView::build() {
    if (table_ != nullptr || queue().queue() == nullptr) return;

    column_ = &children().add<tal::Column>();
    head_ = &column_->children().add<tal::Column>();
    head_body_ = std::make_shared<tal::Column>();
    head_body_->add_class("now");

    tal::Row& top = head_body_->children().add<tal::Row>(1);

    title_ = &top.children().add<tal::Label>();
    title_->add_class("title");
    title_->elide = tal::Elide::middle;
    title_->set_share(tal::Share{1, 0});
    pause_ = std::make_shared<tal::Action>(said::operations::pause());
    stop_ = std::make_shared<tal::Action>(said::operations::stop());
    (void)top.children().add<tal::Button>(pause_);
    top.children().add<tal::Button>(stop_).add_class("error");
    from_ = &head_body_->children().add<tal::Label>();
    from_->elide = tal::Elide::middle;
    from_->add_class("hint");

    tal::Row& gauged = head_body_->children().add<tal::Row>(1);

    gauge_ = &gauged.children().add<tal::Gauge>();
    gauge_->percent = false;
    gauge_->set_share(tal::Share{1, 0});
    percent_ = &gauged.children().add<tal::Label>();
    amount_ = &head_body_->children().add<tal::Label>();
    amount_->elide = tal::Elide::end;
    amount_->add_class("hint");
    (void)head_body_->children().add<tal::Rule>();

    table_ = &column_->children().add<tal::Table>(rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{0, 2}},
                                                                                  {std::string{}, tal::Share{0, 1}},
                                                                                  {std::string{}, tal::Share{1, 20}},
                                                                                  {std::string{}, tal::Share{0, 10}, tal::Edge::end},
                                                                                  {std::string{}, tal::Share{0, row_bar}}});
    table_->heading = false;
    table_->reorderable = true;
    table_->set_share(tal::Share{1, 0});
    keys_ = &column_->children().add<tal::Label>(said::operations::keys());
    keys_->add_class("status");
    keys_->elide = tal::Elide::end;

    tal::Row& foot = column_->children().add<tal::Row>(2);

    counts_ = &foot.children().add<tal::Label>();
    counts_->set_share(tal::Share{1, 0});
    counts_->add_class("hint");
    ended_ = &foot.children().add<tal::Label>();
    ended_->add_class("hint");
    clearing_ = &foot.children().add<Alternate>();
    clear_ = std::make_shared<tal::Action>(said::operations::menu::clear::text(), said::operations::menu::clear::key());
    clear_button_ = &clearing_->children().add<tal::Button>(clear_);
    nothing_ = &clearing_->children().add<tal::Label>();
    clearing_->choose(*nothing_);

    hooks_.add(pause_->on<tal::Run>([this](tal::Run&) {
        if (shown_ == nullptr) return;

        if (shown_->stage() == Stage::paused) shown_->resume();
        else shown_->pause();
    }));
    hooks_.add(stop_->on<tal::Run>([this](tal::Run&) {
        if (shown_ != nullptr) queue().ask(TaskAsked::What::stop, shown_);
    }));
    hooks_.add(clear_->on<tal::Run>([this](tal::Run&) { queue().queue()->clear_finished(); }));
    hooks_.add(table_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(table_->current)) step_to(*table_->current);
    }));
    hooks_.add(table_->on<tal::Reordered>([this](tal::Reordered& what) { reorder(what.from, what.to); }));
    hooks_.add(table_->on<tal::KeyEvent>([this](tal::KeyEvent& what) { answer_key(what); }));
    hooks_.add(table_->on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::right) return;

        // The list has no heading, so its first line is the line of the top row.
        const long long row = static_cast<long long>(table_->top()) + what.at.y;

        if (row < 0 || static_cast<std::size_t>(row) >= lines_.size() || lines_[static_cast<std::size_t>(row)] == nullptr) return;

        what.take();
        table_->current = static_cast<std::size_t>(row);
        queue().ask(TaskAsked::What::menu, lines_[static_cast<std::size_t>(row)], what.screen);
    }));
    hooks_.add(queue().queue()->on<tal::Changes>([this](tal::Changes&) { refresh(); }));
    refresh();
}

// The list, the top and the foot as the queue stands: the groups in their order, the cursor kept
// on the operation it was on (else the first).
void QueueView::refresh() {
    if (table_ == nullptr) return;

    const Operations& all = *queue().queue();
    std::vector<std::vector<tal::Entry>> made;
    std::vector<std::shared_ptr<Operation>> lines;
    std::size_t running = 0;
    std::size_t asking = 0;
    std::size_t paused = 0;
    std::size_t queued = 0;
    std::size_t ended = 0;

    const auto grouped = [&](const std::string& name, auto belongs) {
        bool headed = false;
        std::size_t number = 0;

        for (const std::shared_ptr<Operation>& one : all.all()) {
            if (!belongs(*one)) continue;

            if (!headed) {
                made.push_back({tal::Entry{"── " + name + " ──", "group", {}, tal::Elide::end, true}});
                lines.push_back(nullptr);
                headed = true;
            }

            const Stage stage = one->stage();
            const std::string part{stage_name(stage)};
            const bool shows_bar = stage == Stage::running || stage == Stage::paused || stage == Stage::asking;
            std::string progress;

            if (stage == Stage::running || stage == Stage::paused) progress = percent_of(fraction(*one));
            else if (stage != Stage::waiting && stage != Stage::counting) progress = staged(stage);

            std::string numbered = stage == Stage::waiting ? std::to_string(++number) : std::string{};

            // Numbers stand to the right of their column; it is laid to the left for the lines of
            // the groups and of the reasons, which span the row from it.
            if (numbered.size() < 2) numbered.insert(0, 2 - numbered.size(), ' ');

            made.push_back({tal::Entry{numbered, "number", {}, tal::Elide::none, false},
                            tal::Entry{sign(stage), part, {}, tal::Elide::none, false},
                            tal::Entry{stage == Stage::done ? ended_said(*one) : twa::described(*one), one->finished() ? "ended" : "", {}, tal::Elide::middle, false},
                            tal::Entry{progress, one->finished() ? "ended" : "", {}, tal::Elide::none, false},
                            tal::Entry{shows_bar ? bar(fraction(*one), row_bar) : std::string{}, stage == Stage::running ? "gauge" : "gauge-" + part, {}, tal::Elide::none, false}});
            lines.push_back(one);

            if (const std::string why = reasoned(*one, all); !why.empty()) {
                made.push_back({tal::Entry{"     " + why, "reason", {}, tal::Elide::end, true}});
                lines.push_back(nullptr);
            }
        }
    };

    for (const std::shared_ptr<Operation>& one : all.all()) {
        const Stage stage = one->stage();

        if (stage == Stage::counting || stage == Stage::running) ++running;
        else if (stage == Stage::asking) ++asking;
        else if (stage == Stage::paused) ++paused;
        else if (stage == Stage::waiting) ++queued;
        else ++ended;
    }

    grouped(said::operations::group_running(), [](const Operation& one) { return going(one); });
    grouped(said::operations::group_paused(), [](const Operation& one) { return one.stage() == Stage::paused; });
    grouped(said::operations::group_queued(), [](const Operation& one) { return one.stage() == Stage::waiting; });
    grouped(said::operations::group_ended(), [](const Operation& one) { return one.finished(); });

    if (made.empty()) {
        made.push_back({tal::Entry{said::operations::empty(), "reason", {}, tal::Elide::end, true}});
        lines.push_back(nullptr);
    }

    lines_ = std::move(lines);
    rows_->set(std::move(made));

    std::shared_ptr<Operation> pointed = queue().current();
    std::size_t row = pointed != nullptr ? line_of(*pointed) : lines_.size();

    if (row >= lines_.size()) {
        const auto first = std::find_if(lines_.begin(), lines_.end(), [](const std::shared_ptr<Operation>& one) { return one != nullptr; });

        row = first != lines_.end() ? static_cast<std::size_t>(first - lines_.begin()) : 0;
        pointed = first != lines_.end() ? *first : nullptr;
        queue().point(pointed);
    }

    last_row_ = row;

    if (*table_->current != row) table_->current = row;

    show_head(featured(all));

    counts_->text = joined({running > 0 ? said::operations::count_running(running, std::to_string(running)) : std::string{},
                            asking > 0 ? said::operations::count_asking(asking, std::to_string(asking)) : std::string{},
                            paused > 0 ? said::operations::count_paused(paused, std::to_string(paused)) : std::string{},
                            queued > 0 ? said::operations::count_queued(std::to_string(queued)) : std::string{}});
    ended_->text = ended > 0 ? said::operations::count_ended(ended, std::to_string(ended)) : std::string{};
    clearing_->choose(ended > 0 ? static_cast<tal::Node&>(*clear_button_) : static_cast<tal::Node&>(*nothing_));
}

// The top about `one`, or an empty top for none.
void QueueView::show_head(const std::shared_ptr<Operation>& one) {
    shown_ = one;

    if (one == nullptr) {
        if (head_body_->parent() != nullptr) (void)head_->children().remove(*head_body_);

        return;
    }

    if (head_body_->parent() == nullptr) (void)head_->children().add(head_body_);

    const Stage stage = one->stage();
    const double part = fraction(*one);
    std::string from;

    if (!one->sources().empty()) from = said::operations::from(one->sources().front().where.parent().text());
    else if (one->fetching() != nullptr) from = said::operations::from(one->fetching()->origin());
    else if (one->reading() != nullptr) from = said::operations::from(one->reading()->origin());

    title_->text = sign(stage) + " " + twa::described(*one);
    restage(*title_, stage);
    from_->text = joined({from, one->current().empty() ? std::string{} : said::operations::now(one->current())});
    gauge_->busy = stage == Stage::counting;
    gauge_->done = part;
    restage(*gauge_, stage == Stage::running || stage == Stage::counting ? std::nullopt : std::optional<Stage>{stage});
    percent_->text = stage == Stage::counting ? staged(stage) : percent_of(part);
    pause_->set_text(stage == Stage::paused ? said::operations::resume() : said::operations::pause());
    pause_->enable(one->pausable() && !(stage == Stage::paused && one->resuming()));
    stop_->enable(!one->finished());

    std::vector<std::string> said;

    if (stage == Stage::asking || (stage == Stage::paused && one->resuming()) || stage == Stage::waiting) said.push_back(reasoned(*one, *queue().queue()));

    if (one->size() > 0) said.push_back(said::operations::amount(tal::text::size(one->bytes()), tal::text::size(one->size())));

    if (stage == Stage::running) {
        if (const std::optional<double> pace = one->rate()) said.push_back(said::operations::pace(tal::text::size(static_cast<std::uint64_t>(*pace))));

        if (const std::optional<std::chrono::seconds> left = one->remaining()) said.push_back(said::operations::left(lasting(*left)));
    }

    if (const Fetching* fetching = one->fetching()) {
        std::size_t files = 0;

        for (std::size_t at = 0; at < one->total(); ++at)
            if (fetching->cut(at)) ++files;

        if (one->done() < one->total() && fetching->cut(one->done())) said.push_back(said::operations::fetch_file(std::to_string(one->done() + 1), std::to_string(files)));
        else if (one->done() < one->total()) said.push_back(said::operations::fetch_index());
    } else if (one->reading() != nullptr && one->total() > 0) {
        said.push_back(said::operations::items(std::to_string(std::min(one->done(), one->total())), std::to_string(one->total())));
    } else if (one->total() > 1) {
        const std::string at = std::to_string(std::min(one->done() + 1, one->total()));
        const std::string of = std::to_string(one->total());

        said.push_back(one->replaying() || one->finishing() ? said::operations::step(at, of) : said::operations::element(at, of));
    }

    amount_->text = joined(said);
}

// The cursor came to the line `row`: past a group or a reason, to the operation after it (before
// it, when it came up); the card's cursor follows, and a word of the line of the keys goes.
void QueueView::step_to(std::size_t row) {
    const bool up = row < last_row_;

    last_row_ = row;

    if (row < lines_.size() && lines_[row] == nullptr) {
        // The line of the nearest operation from `from` on, upward or downward.
        const auto nearest = [this](std::size_t from, bool upward) -> std::optional<std::size_t> {
            if (upward) {
                for (std::size_t at = from; at > 0; --at)
                    if (lines_[at - 1] != nullptr) return at - 1;
            } else {
                for (std::size_t at = from + 1; at < lines_.size(); ++at)
                    if (lines_[at] != nullptr) return at;
            }

            return std::nullopt;
        };
        std::optional<std::size_t> to = nearest(row, up);

        if (!to) to = nearest(row, !up);

        if (to) table_->current = *to;

        return;
    }

    if (warned_) say(said::operations::keys(), false);

    if (row < lines_.size()) queue().point(lines_[row]);
}

// The keys of the list: Space, Ctrl+Space, Del, Ctrl+Del, Alt+Home and Ctrl+Enter.
void QueueView::answer_key(tal::KeyEvent& what) {
    const std::shared_ptr<Operation> under = queue().current();
    const tal::Mods mods = what.key.mods();
    const tal::Code code = what.key.code();
    const bool space = what.key == *tal::Key::from_string("Space");
    const bool all_space = what.key == *tal::Key::from_string("Ctrl+Space");

    if (all_space) {
        what.take();

        const auto& all = queue().queue()->all();
        const bool any = std::any_of(all.begin(), all.end(), [](const std::shared_ptr<Operation>& one) { return one->pausable() && one->stage() != Stage::paused; });

        if (any) queue().queue()->pause_all();
        else queue().queue()->resume_all();

        return;
    }

    if (code == tal::Code::remove && mods == tal::Mods{.ctrl = true}) {
        what.take();
        queue().queue()->clear_finished();

        return;
    }

    if (under == nullptr) return;

    if (space) {
        what.take();

        if (under->stage() == Stage::paused) under->resume();
        else under->pause();

        return;
    }

    if (code == tal::Code::remove && mods == tal::Mods{}) {
        what.take();
        queue().ask(TaskAsked::What::stop, under);

        return;
    }

    if (code == tal::Code::home && mods == tal::Mods{.alt = true}) {
        what.take();
        move_to(under, 0);

        return;
    }

    if (code == tal::Code::enter && mods == tal::Mods{.ctrl = true}) {
        what.take();
        queue().ask(TaskAsked::What::target, under);

        return;
    }

    const bool review = under->kind() == Operation::Kind::review && under->stage() != Stage::cancelled && under->reading() != nullptr;
    const bool tidied = under->tidying() && under->stage() == Stage::done;

    if (code == tal::Code::enter && mods == tal::Mods{} && (review || tidied)) {
        what.take();
        queue().ask(TaskAsked::What::open, under);
    }
}

// A line carried from the line `from` to `to` (Alt+↑ ↓ or dragged): a waiting operation goes to
// the place among the waiting that the line `to` is at; any other stays.
void QueueView::reorder(std::size_t from, std::size_t to) {
    if (from >= lines_.size() || lines_[from] == nullptr || lines_[from]->stage() != Stage::waiting) {
        refresh();

        return;
    }

    const std::shared_ptr<Operation> moving = lines_[from];
    const std::vector<std::shared_ptr<Operation>> queued = queue().queue()->waiting();
    const auto here = std::find(queued.begin(), queued.end(), moving);
    const std::size_t at = static_cast<std::size_t>(here - queued.begin());
    std::size_t place = at;

    if (to < from) {
        std::size_t passed = 0;

        for (std::size_t row = to; row < from; ++row)
            if (lines_[row] != nullptr && lines_[row]->stage() == Stage::waiting) ++passed;

        place = at - std::min(at, std::max<std::size_t>(passed, 1));
    } else {
        std::size_t passed = 0;

        for (std::size_t row = from + 1; row <= to && row < lines_.size(); ++row)
            if (lines_[row] != nullptr && lines_[row]->stage() == Stage::waiting) ++passed;

        place = at + std::max<std::size_t>(passed, 1);
    }

    move_to(moving, place);
}

// Puts the waiting operation `one` at `place` among the waiting; when it depends on one it would
// pass, it stays, and the line of the keys says on which (by its number).
void QueueView::move_to(const std::shared_ptr<Operation>& one, std::size_t place) {
    Operations& all = *queue().queue();
    const std::vector<std::shared_ptr<Operation>> queued = all.waiting();
    const auto here = std::find(queued.begin(), queued.end(), one);

    if (here == queued.end() || place >= queued.size() + 1) {
        refresh();

        return;
    }

    if (const std::shared_ptr<Operation> blocker = all.depended(*one, place)) {
        const auto blocking = std::find(queued.begin(), queued.end(), blocker);
        const std::string number = std::to_string(static_cast<std::size_t>(blocking - queued.begin()) + 1);

        refresh();
        say(blocking < here ? said::operations::depends_before(number) : said::operations::depends_after(number), true);

        return;
    }

    if (!all.reorder(*one, place)) refresh();
}

// Says `text` in the line of the keys, as a warning (class "warn") when `warning`.
void QueueView::say(std::string text, bool warning) {
    warned_ = warning;
    keys_->text = std::move(text);

    if (warning) keys_->add_class("warn");
    else keys_->drop_class("warn");
}

}
