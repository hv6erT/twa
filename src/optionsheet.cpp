#include "optionsheet.hpp"

#include <algorithm>
#include <charconv>
#include <utility>

#include "tal/key.hpp"
#include "tal/text.hpp"

namespace twa {

namespace {

// The most digits a number of a sheet takes while it is typed.
constexpr std::size_t digits_most = 9;

// How far from the end of the room a click on the value of a line still steps it.
constexpr int arrow_wide = 2;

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

    hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) { take_key(what); }));

    // The glyphs change with the skin and with letters only: the lines are written again.
    hooks_.add(on<tal::Arranged>([this](tal::Arranged&) {
        if (glyphs_ != glyph("options.on")) show();
    }));

    hooks_.add(on<tal::Changed>([this](tal::Changed& what) {
        if (!what.of(current) || typed_.empty()) return;

        typed_.clear();
        show();
    }));
}

// Holds `made` in place of the lines there were; the current line stays where it stood, and so do
// the digits typed on it while it is still a number.
void OptionSheet::set_lines(std::vector<OptionLine> made) {
    const bool sized = made.size() != lines_.size();

    lines_ = std::move(made);

    if (*current >= lines_.size() || lines_[*current].kind != OptionLine::Kind::number) typed_.clear();

    show();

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
void OptionSheet::show() {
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
void OptionSheet::take_key(tal::KeyEvent& what) {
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

        show();

        return;
    }

    if (!typed_.empty() && (code == tal::Code::backspace || code == tal::Code::escape)) {
        what.take();

        if (code == tal::Code::backspace) typed_.pop_back();
        else typed_.clear();

        show();

        return;
    }

    if (code == tal::Code::enter && one.kind == OptionLine::Kind::number && !typed_.empty()) {
        long long value = 0;

        (void)std::from_chars(typed_.data(), typed_.data() + typed_.size(), value);
        typed_.clear();
        show();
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
