#include "twa/layout.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace twa::ui {

using talcite::ui::Area;
using talcite::ui::Size;

// A column of children stacked top to bottom, where the bottom children get their height first,
// counting from the bottom up, and the top one gets whatever is left. Talcite's `Column` hands
// out height from the top, so panels that want everything would leave nothing for the hint line
// and the command line, which in MC always keep their place. The same layout keeps the rule and
// the status line under the table inside a panel. The column takes any number of children.
int BottomColumn::capacity() const { return talcite::ui::plenty; }

// The column takes all the room it is offered.
Size BottomColumn::wants(Size room) const { return room; }

// Gives each child from the bottom up the height it asks for (at most what is left), gives the
// first child the rest, and draws the visible part of each.
talcite::View BottomColumn::paint(Size given, Area seen) {
    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    if (children().empty()) return made;

    const std::size_t many = children().many();

    std::vector<int> highs(many, 0);

    int left = given.high;

    for (std::size_t which = many - 1; which > 0; --which) {
        highs[which] = std::min(children()[which]->wants({given.wide, left}).high, left);

        left -= highs[which];
    }

    highs[0] = left;

    int y = 0;

    for (std::size_t which = 0; which < many; ++which) {
        const Area where{{0, y}, {given.wide, highs[which]}};
        const Area part = Area::crossed(seen, where);

        made.draw(children()[which]->render(where, part - where.at), part.at - seen.at);

        y += highs[which];
    }

    return made;
}

// One full-width row, even when the child has nothing to say: an empty text wants zero rows, but
// the hint line and the status line in MC are always there, empty or not.
Size Strip::wants(Size room) const { return {room.wide, std::min(1, room.high)}; }

}
