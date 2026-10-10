#include "twa/layout.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>

#include "talcite/skin.hpp"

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

// With a role, the strip fills its whole row in it and draws the child over that, so the hint line
// is one band across the screen, not a colored patch under its letters with the terminal's own
// background beside it. Without a role (the status line inside a panel) it stays transparent and
// shows what lies behind it.
talcite::View Strip::paint(Size given, Area seen) {
    if (role().empty()) return Node::paint(given, seen);

    talcite::View made{seen.size};

    made.fill({{-seen.at.x, -seen.at.y}, given}, skin().style(role()));

    if (children().empty()) return made;

    const Area where{{0, 0}, given};
    const Area part = Area::crossed(seen, where);

    made.draw(children()[0]->render(where, part - where.at), part.at - seen.at);

    return made;
}

}
