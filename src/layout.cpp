#include "twa/layout.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "talcite/encoding.hpp"
#include "talcite/skin.hpp"

namespace twa::ui {

using talcite::ui::Area;
using talcite::ui::Size;

// A sentence in the hint color: what a window says about its fields. Its own class rather than a
// span with a role set after it, so a window's sketch (`docs/ui`) says what the line is: `<Hint>`.
Hint::Hint(std::string text) : talcite::ui::Span(std::move(text)) { role("twa.hint"); }

// A status line in the hint color: where a window says what is missing or what the row under the
// cursor holds. It keeps its row while it says nothing (`talcite::ui::Status`), so the window does
// not jump when the text comes and goes; windows used to hold the row with a space.
HintStatus::HintStatus(std::string text) : talcite::ui::Status(std::move(text)) { role("twa.hint"); }

// A key in a window, covered until the user asks to see it (the key window's Show): someone looking
// over the shoulder must not read it off the screen. Covered, each character but the hyphens is the
// skin's glyph of a concealed field (talcite.input.conceal), so the key keeps its shape and
// length and nothing jumps when it shows.
Secret::Secret(std::string text) : talcite::ui::Span(std::move(text)) {}

// The text as a span draws it when shown; otherwise one line of covered characters.
talcite::View Secret::paint(Size given, Area seen) {
    if (shown_) return talcite::ui::Span::paint(given, seen);

    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    const std::string dot = talcite::utf8::encode(skin().glyph("talcite.input.conceal"));

    std::string covered;

    for (const char one : text()) covered += one == '-' ? std::string{"-"} : dot;

    made.put({-seen.at.x, -seen.at.y}, covered, skin().style(role()));

    return made;
}

// A row of a grid with the given cells, in the order of the columns.
std::shared_ptr<talcite::ui::GridRow> ranked(std::vector<std::shared_ptr<talcite::ui::Node>> cells) {
    auto made = std::make_shared<talcite::ui::GridRow>();

    for (std::shared_ptr<talcite::ui::Node>& one : cells) made->children().add(std::move(one));

    return made;
}

// A cell of a grid over the rest of its row, holding `inside`.
std::shared_ptr<talcite::ui::Across> spanning(std::shared_ptr<talcite::ui::Node> inside) {
    auto made = std::make_shared<talcite::ui::Across>();

    made->children().add(std::move(inside));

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
// to the sentence. The last `spare_` cells stay clear (`spare`): the status line of a panel whose
// table lies over the frame's side keeps off that side.
talcite::View Strip::paint(Size given, Area seen) {
    talcite::View made{seen.size};

    if (role().empty()) made.clear({{0, 0}, seen.size});
    else made.fill({{-seen.at.x, -seen.at.y}, given}, skin().style(role()));

    if (children().empty()) return made;

    const int wide = std::max(0, given.wide - spare_);
    const int right = children().many() > 1 ? std::clamp(children()[1]->wants({wide, given.high}).wide, 0, wide) : 0;
    const int left = right > 0 ? std::max(0, wide - right - 2) : wide;

    const auto drawn = [&made, seen](talcite::ui::Node& one, Area where) {
        const Area part = Area::crossed(seen, where);

        made.draw(one.render(where, part - where.at), part.at - seen.at);
    };

    drawn(*children()[0], {{0, 0}, {left, given.high}});

    if (right > 0) drawn(*children()[1], {{wide - right, 0}, {right, given.high}});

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
