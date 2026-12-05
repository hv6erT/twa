#include "optionsheet.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <utility>

#include "tal/key.hpp"
#include "tal/text.hpp"

namespace twa {

namespace {

// How many rows a step of the wheel moves the view, as a list moves.
constexpr std::size_t wheeled = 3;

// The most digits a number of a sheet takes while it is typed.
constexpr std::size_t digits_most = 9;

// How far from the end of the room a click on the value of a line still steps it.
constexpr int arrow_wide = 2;

}

// A view of one child taller than the room, in the class "viewport": the child stands as high as
// it wants and the view shows the rows from `top` on; it tells `Scrolled`, so a `tal::Scroll`
// beside it draws its bar, and the wheel moves it. A node `watch`ed inside it stays in sight when
// it takes the focus, and a watched list keeps its current row in sight.
Viewport::Viewport() {
    classes({"viewport"});

    hooks_.add(otherwise<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::wheel || what.axis != tal::Axis::vertical) return;

        const std::size_t was = top_;
        const long long made = static_cast<long long>(top_) - static_cast<long long>(wheeled) * what.steps;

        top(made < 0 ? 0 : static_cast<std::size_t>(made));

        if (top_ != was) what.take();
    }));
}

// Shows the rows from `row` on, as far as the last row lets the view stay full.
void Viewport::top(std::size_t row) {
    const std::size_t made = std::min(row, extent_ > window_ ? extent_ - window_ : 0);

    if (made == top_) return;

    top_ = made;

    relayout();
    scrolled();
}

// Keeps `one` in sight when it takes the focus and, for a list, its current row when it moves.
void Viewport::watch(tal::Node& one) {
    hooks_.add(one.on<tal::Focused>([this, &one](tal::Focused&) {
        if (const auto* list = dynamic_cast<const tal::List*>(&one)) reveal(one, static_cast<int>(*list->current));
        else reveal(one);
    }));

    if (auto* list = dynamic_cast<tal::List*>(&one))
        hooks_.add(list->on<tal::Changed>([this, list](tal::Changed& what) {
            if (what.of(list->current)) reveal(*list, static_cast<int>(*list->current));
        }));
}

// Moves the view the least that shows `one`, or only its row `row` (of a list, under its titles).
// A node not inside the view, or not placed yet, moves nothing.
void Viewport::reveal(const tal::Node& one, std::optional<int> row) {
    const std::optional<int> from = depth(one);

    if (!from) return;

    int high = one.area().size.high;
    int at = *from;

    if (row) {
        const auto* list = dynamic_cast<const tal::List*>(&one);
        const int above = list != nullptr && dynamic_cast<const tal::Table*>(list) != nullptr && *static_cast<const tal::Table*>(list)->heading ? 1 : 0;

        at += above + *row - (list != nullptr ? static_cast<int>(list->top()) : 0);
        high = 1;
    }

    if (at < 0 || window_ == 0) return;

    const auto start = static_cast<std::size_t>(at);
    const std::size_t end = start + static_cast<std::size_t>(std::max(high, 1));

    if (start < top_ || end - start > window_) top(start);
    else if (end > top_ + window_) top(end - window_);
}

// The least room: the layout gives the view its size.
tal::Size Viewport::measure(tal::Limits room) const { return room.least; }

// Places the child as high as it wants in the width of the view, moved up by `top`, keeps the view
// inside it and tells `Scrolled` when the window, the extent or the view moved.
void Viewport::arrange(tal::Area inside) {
    tal::Node* child = content();
    const std::size_t was_extent = extent_;
    const std::size_t was_window = window_;
    const std::size_t was_top = top_;
    const int wide = inside.size.wide;

    window_ = static_cast<std::size_t>(std::max(inside.size.high, 0));
    extent_ = 0;

    if (child != nullptr) {
        const tal::Size wanted = child->measured(tal::Limits{{wide, inside.size.high}, {wide, std::numeric_limits<int>::max() / 4}});

        extent_ = static_cast<std::size_t>(std::max(wanted.high, 0));
        top_ = std::min(top_, extent_ > window_ ? extent_ - window_ : 0);
        child->placed(tal::Area{{inside.at.x, inside.at.y - static_cast<int>(top_)}, {wide, wanted.high}});
    } else {
        top_ = 0;
    }

    if (extent_ != was_extent || window_ != was_window || top_ != was_top) scrolled();
}

// The child the view shows, if it has one.
tal::Node* Viewport::content() const {
    for (const tal::Node& one : children()) return const_cast<tal::Node*>(&one);

    return nullptr;
}

// How far down the child `one` stands from the top of the child of the view, or nothing for a
// node outside it.
std::optional<int> Viewport::depth(const tal::Node& one) const {
    const tal::Node* child = content();
    int down = 0;

    for (const tal::Node* at = &one; at != nullptr; at = at->parent()) {
        if (at == child) return down;

        down += at->area().at.y;
    }

    return std::nullopt;
}

// Tells the bar that the view moved.
void Viewport::scrolled() {
    tal::Scrolled one;

    notified(one);
}

// A column in a frame, in the class "group", its title on the top edge.
OptionGroup::OptionGroup(std::string said) : title(*this, tal::Effect::paint, std::move(said)) { classes({"group"}); }

// The title on the top edge, a column in, between spaces.
void OptionGroup::outline(tal::Canvas& box) const {
    if (title->empty() || box.size().wide < 4) return;

    (void)box.put({1, 0}, " " + *title + " ", look("title"));
}

// The cells of a sheet: the name and the value of each line.
class OptionSheet::Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const std::vector<tal::Entry>& one = rows_.at(row);

        return column < one.size() ? one[column] : tal::Entry{};
    }

    void set(std::vector<std::vector<tal::Entry>> made) {
        rows_ = std::move(made);
        told(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// A sheet of settings, in the class "sheet" too: a line to a row, its name on the left and its
// value on the right. Space, Enter and a click tell `LineChosen` on a toggle, a pick, a choice and
// an action; ← and → tell `LineStepped` on a choice and a number, as does a click on the arrows of
// its value; digits typed on a number show in place of it and Enter tells `LineTyped`, Esc drops
// them. ↑ on the first line and ↓ on the last tell `SheetLeft`, for the part to move on.
OptionSheet::OptionSheet() : OptionSheet(std::make_shared<Rows>()) {}

OptionSheet::OptionSheet(std::shared_ptr<Rows> rows)
    : tal::Table(rows, {tal::Heading{{}, tal::Share{1, 0, 0}, tal::Edge::start}, tal::Heading{{}, tal::Share{0, 0, 0}, tal::Edge::end}}), rows_(std::move(rows)) {
    add_class("sheet");
    heading = false;

    hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) { keyed(what); }));

    // The glyphs change with the skin and with letters only: the lines are written again.
    hooks_.add(on<tal::Arranged>([this](tal::Arranged&) {
        if (glyphs_ != glyph("options.on")) shown();
    }));

    hooks_.add(on<tal::Changed>([this](tal::Changed& what) {
        if (!what.of(current) || typed_.empty()) return;

        typed_.clear();
        shown();
    }));
}

// Holds `made` in place of the lines there were; the current line stays where it stood, and so do
// the digits typed on it while it is still a number.
void OptionSheet::lines(std::vector<OptionLine> made) {
    const bool sized = made.size() != lines_.size();

    lines_ = std::move(made);

    if (*current >= lines_.size() || lines_[*current].kind != OptionLine::Kind::number) typed_.clear();

    shown();

    if (!lines_.empty() && *current >= lines_.size()) current = lines_.size() - 1;

    if (sized) relayout();
}

// As high as it has lines.
tal::Size OptionSheet::measure(tal::Limits room) const {
    const int high = static_cast<int>(lines_.size());

    return tal::Size{room.least.wide, std::clamp(high, room.least.high, std::max(room.most.high, room.least.high))};
}

// A click on a line: on the arrows of a choice or a number it steps the value, elsewhere on a line
// that can be chosen it chooses it.
void OptionSheet::clicked(std::size_t row, int x) {
    tal::Table::clicked(row, x);

    if (row >= lines_.size()) return;

    const OptionLine& one = lines_[row];
    const tal::Sides in = inset();
    const int wide = area().size.wide - in.left - in.right;

    if (one.kind == OptionLine::Kind::choice || one.kind == OptionLine::Kind::number) {
        const int value = tal::text::width(valued(one, row == *current), rendering());
        const int from = wide - value;

        if (x >= from && x < from + arrow_wide) {
            LineStepped made{row, -1};

            notified(made);
        } else if (x >= wide - arrow_wide && x < wide) {
            LineStepped made{row, 1};

            notified(made);
        } else if (one.kind == OptionLine::Kind::choice) {
            LineChosen made{row};

            notified(made);
        }

        return;
    }

    if (one.kind == OptionLine::Kind::text) return;

    LineChosen made{row};

    notified(made);
}

// The value of `one` as the sheet shows it; `here` for the current line, whose number shows the
// digits typed.
std::string OptionSheet::valued(const OptionLine& one, bool here) const {
    const auto stepped = [this](const std::string& value) { return std::string{glyph("options.before")} + " " + value + " " + std::string{glyph("options.after")}; };

    switch (one.kind) {
        case OptionLine::Kind::toggle: return std::string{glyph(one.on ? "options.on" : "options.off")};
        case OptionLine::Kind::pick: return std::string{glyph(one.on ? "options.picked" : "options.unpicked")};
        case OptionLine::Kind::choice: return stepped(one.value);
        case OptionLine::Kind::number: return here && !typed_.empty() ? stepped(typed_ + "_") : stepped(one.value);
        case OptionLine::Kind::action: return one.value.empty() ? std::string{glyph("options.open")} : one.value + " " + std::string{glyph("options.open")};
        case OptionLine::Kind::text: break;
    }

    return one.value;
}

// Writes the cells of the lines and fits the column of the values to the widest.
void OptionSheet::shown() {
    std::vector<std::vector<tal::Entry>> made;
    int widest = 0;

    glyphs_ = std::string{glyph("options.on")};

    for (std::size_t row = 0; row < lines_.size(); ++row) {
        const OptionLine& one = lines_[row];
        std::string value = valued(one, row == *current);

        widest = std::max(widest, tal::text::width(value, rendering()));
        made.push_back({tal::Entry{one.name, one.tone, {}, tal::Elide::end, false}, tal::Entry{std::move(value), one.tone, {}, tal::Elide::end, false}});
    }

    std::vector<tal::Heading> wanted = *columns;

    wanted[1].share = tal::Share{0, widest, 0};

    if (wanted != *columns) columns = std::move(wanted);

    rows_->set(std::move(made));
}

// The keys of a sheet, before those of the table.
void OptionSheet::keyed(tal::KeyEvent& what) {
    if (lines_.empty() || what.key.mods().ctrl || what.key.mods().alt) return;

    const std::size_t here = std::min<std::size_t>(*current, lines_.size() - 1);
    const OptionLine& one = lines_[here];
    const tal::Code code = what.key.code();
    const char32_t letter = what.key.letter();

    const auto told = [this, &what](auto made) {
        what.take();
        notified(made);
    };

    if (one.kind == OptionLine::Kind::number && letter >= U'0' && letter <= U'9' && !what.key.mods().shift) {
        what.take();

        if (typed_.size() < digits_most) typed_.push_back(static_cast<char>(letter));

        shown();

        return;
    }

    if (!typed_.empty() && (code == tal::Code::backspace || code == tal::Code::escape)) {
        what.take();

        if (code == tal::Code::backspace) typed_.pop_back();
        else typed_.clear();

        shown();

        return;
    }

    if (code == tal::Code::enter && one.kind == OptionLine::Kind::number && !typed_.empty()) {
        long long value = 0;

        (void)std::from_chars(typed_.data(), typed_.data() + typed_.size(), value);
        typed_.clear();
        shown();
        told(LineTyped{here, value});

        return;
    }

    if (what.key.mods().shift) return;

    if (code == tal::Code::up && here == 0) {
        told(SheetLeft{true});

        return;
    }

    if (code == tal::Code::down && here + 1 >= lines_.size()) {
        told(SheetLeft{false});

        return;
    }

    if ((code == tal::Code::left || code == tal::Code::right) && (one.kind == OptionLine::Kind::choice || one.kind == OptionLine::Kind::number)) {
        told(LineStepped{here, code == tal::Code::left ? -1 : 1});

        return;
    }

    const bool chosen = code == tal::Code::enter || letter == U' ';

    if (chosen && one.kind != OptionLine::Kind::text && one.kind != OptionLine::Kind::number) told(LineChosen{here});
}

}
