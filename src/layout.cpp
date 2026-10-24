#include "twa/layout.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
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

// One child with room around it: `sides` cells on the left and on the right, `top` rows above. A
// window's content keeps off its frame so, as the windows of Midnight Commander do; the frame of
// talcite has no room of its own inside.
Inset::Inset(int sides, int top) : sides_(std::max(sides, 0)), top_(std::max(top, 0)) {}

// One child.
int Inset::capacity() const { return 1; }

// What the child wants in the room left inside, with the room around it added, within the room.
Size Inset::wants(Size room) const {
    if (children().empty()) return {std::min(2 * sides_, room.wide), std::min(top_, room.high)};

    const Size inner = children()[0]->wants({std::max(room.wide - 2 * sides_, 0), std::max(room.high - top_, 0)});

    return {std::min(inner.wide + 2 * sides_, room.wide), std::min(inner.high + top_, room.high)};
}

// Draws the child inside the room around it; the room itself stays transparent.
talcite::View Inset::paint(Size given, Area seen) {
    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    if (children().empty()) return made;

    const Area where{{sides_, top_}, {std::max(given.wide - 2 * sides_, 0), std::max(given.high - top_, 0)}};
    const Area part = Area::crossed(seen, where);

    made.draw(children()[0]->render(where, part - where.at), part.at - seen.at);

    return made;
}

// The sentence on the left and, optionally, something at the right end: the hint line keeps the
// progress of file operations there (`Underway`).
int Strip::capacity() const { return 2; }

// One full-width row, even when the child has nothing to say: an empty text wants zero rows, but
// the hint line and the status line in MC are always there, empty or not.
Size Strip::wants(Size room) const { return {room.wide, std::min(1, room.high)}; }

// With a role, the strip fills its whole row in it and draws the child over that, so the hint line
// is one band across the screen, not a colored patch under its letters with the terminal's own
// background beside it. Without a role (the status line inside a panel) it stays transparent and
// shows what lies behind it.
//
// A second child stands at the right end with the width it asks for, and the first gets the rest,
// two cells short of it, so the two never touch. The right one goes first: when the row is narrow,
// the sentence gives way, not the progress. A right child that asks for nothing leaves the whole row
// to the sentence.
talcite::View Strip::paint(Size given, Area seen) {
    talcite::View made{seen.size};

    if (role().empty()) made.clear({{0, 0}, seen.size});
    else made.fill({{-seen.at.x, -seen.at.y}, given}, skin().style(role()));

    if (children().empty()) return made;

    const int right = children().many() > 1 ? std::clamp(children()[1]->wants(given).wide, 0, given.wide) : 0;
    const int left = right > 0 ? std::max(0, given.wide - right - 2) : given.wide;

    const auto drawn = [&made, seen](talcite::ui::Node& one, Area where) {
        const Area part = Area::crossed(seen, where);

        made.draw(one.render(where, part - where.at), part.at - seen.at);
    };

    drawn(*children()[0], {{0, 0}, {left, given.high}});

    if (right > 0) drawn(*children()[1], {{given.wide - right, 0}, {right, given.high}});

    return made;
}


// The right end of the hint line when more than one kind of work reports its progress there (file
// operations, the build of a local base): the parts stand side by side, two cells apart, each as
// wide as it asks; a part with nothing to say takes no room and no gap. When the row is narrow, the
// rightmost parts keep their room and the leftmost give way.
int Tray::capacity() const { return 4; }

// As wide as the parts that have something to say, with their gaps; one row.
Size Tray::wants(Size room) const {
    int wide = 0;

    for (const std::shared_ptr<talcite::ui::Node>& one : children()) {
        const int asked = one->wants(room).wide;

        if (asked <= 0) continue;

        wide += (wide > 0 ? 2 : 0) + asked;
    }

    return {std::min(wide, room.wide), wide > 0 ? std::min(1, room.high) : 0};
}

// Lays the parts out from the right end.
talcite::View Tray::paint(Size given, Area seen) {
    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    int right = given.wide;

    for (std::size_t which = children().many(); which-- > 0 && right > 0;) {
        talcite::ui::Node& one = *children()[which];

        const int asked = std::min(one.wants(given).wide, right);

        if (asked <= 0) continue;

        const Area where{{right - asked, 0}, {asked, given.high}};
        const Area part = Area::crossed(seen, where);

        made.draw(one.render(where, part - where.at), part.at - seen.at);

        right -= asked + 2;
    }

    return made;
}

}
