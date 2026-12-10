#include "chips.hpp"

#include <algorithm>

#include "tal/controls.hpp"

namespace twa {

// A row of chips, in the class "chips": each chip a label of the class "chip" ("chip lit" for one
// that stands out, "chip bad" for one that says what is wrong, "chip good" for one that says what
// was settled without asking; of the class "busy" instead for what
// is under way), with a space on both sides and its lead, if any, before its text in the part
// "faint" (the text then in the part "strong"); they go on side by side a cell apart, and one that
// does not fit goes whole to the next line.
ChipFlow::ChipFlow() { add_class("chips"); }

// Shows `chips` in place of those there were.
void ChipFlow::set(const std::vector<SheetChip>& chips) {
    gone_.clear();

    while (!children().empty()) gone_.push_back(children().remove(*children().begin()));

    for (const SheetChip& one : chips) {
        const std::string lead = one.lead.empty() ? std::string{} : one.lead + " ";
        tal::Label& made = children().add<tal::Label>(" " + lead + one.text + " ");

        made.add_class(one.busy ? "busy" : "chip");

        if (!lead.empty()) made.marks = std::vector<tal::Mark>{tal::Mark{1, lead.size(), "faint", {}}, tal::Mark{1 + lead.size(), 1 + lead.size() + one.text.size(), "strong", {}}};

        if (one.lit) made.add_class("lit");

        if (one.bad) made.add_class("bad");

        if (one.good) made.add_class("good");
    }
}

// The texts of the chips, with their leads but without their spaces.
std::vector<std::string> ChipFlow::texts() const {
    std::vector<std::string> made;

    for (const tal::Node& one : children()) {
        const std::string& text = *static_cast<const tal::Label&>(one).text;

        made.push_back(text.size() >= 2 ? text.substr(1, text.size() - 2) : text);
    }

    return made;
}

// Which chips stand out, in their order.
std::vector<bool> ChipFlow::lit() const {
    std::vector<bool> made;

    for (const tal::Node& one : children()) made.push_back(one.has_class("lit"));

    return made;
}

// As wide as the room allows and as high as the lines of chips that takes.
tal::Size ChipFlow::measure(tal::Limits room) const {
    const std::vector<tal::Area> places = spread(room.most.wide);
    int high = 0;
    int wide = 0;

    for (const tal::Area& one : places) {
        high = std::max(high, one.at.y + one.size.high);
        wide = std::max(wide, one.at.x + one.size.wide);
    }

    return tal::Size{wide, high};
}

// Each chip in its place (`spread`).
void ChipFlow::arrange(tal::Area inside) {
    const std::vector<tal::Area> places = spread(inside.size.wide);
    std::size_t at = 0;

    for (tal::Node& one : children()) {
        const tal::Area& place = places[at++];

        one.placed(tal::Area{{inside.at.x + place.at.x, inside.at.y + place.at.y}, place.size});
    }
}

// Where the chips go in a line `wide` cells wide: one after another a cell apart, a chip that
// does not fit after the one before it at the start of the next line; one wider than the line
// cut to it.
std::vector<tal::Area> ChipFlow::spread(int wide) const {
    std::vector<tal::Area> made;
    int x = 0;
    int y = 0;

    for (tal::Node& one : children()) {
        const int length = std::min(one.measured(tal::Limits{{0, 0}, {std::max(wide, 1), 1}}).wide, std::max(wide, 1));

        if (x > 0 && x + length > wide) {
            x = 0;
            ++y;
        }

        made.push_back(tal::Area{{x, y}, {length, 1}});
        x += length + 1;
    }

    return made;
}

}
