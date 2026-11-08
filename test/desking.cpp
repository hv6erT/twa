#include "twa/layout.hpp"

#include <memory>
#include <string>
#include <utility>

#include "talcite/footed.hpp"
#include "talcite/root.hpp"
#include "talcite/span.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

namespace {

using talcite::Snapshot;
using talcite::ui::Size;

// A node that wants a fixed three rows, however much it is given. Without one there is no way to
// check that the desk (talcite's `Footed`, once twa's BottomColumn) clips a wish to what is still
// left: `Strip` clips itself, so under it removing the clipping would change nothing and go
// unnoticed.
class Tall : public talcite::ui::Node {
public:
    // Always three rows, at the full width offered.
    [[nodiscard]] Size wants(Size room) const override { return {room.wide, 3}; }
};

// A strip holding one line of text.
std::shared_ptr<twa::ui::Strip> row(std::string what) {
    const auto made = std::make_shared<twa::ui::Strip>();

    made->children().add(std::make_shared<talcite::ui::Span>(std::move(what)));

    return made;
}

}

TRIAL("Desk: the bottom children take their height first, the top one gets the rest") {
    talcite::ui::Root top;

    const auto desk = std::make_shared<talcite::ui::Footed>();

    const auto above = row("góra");
    const auto middle = row("stan");
    const auto below = row("klawisze");

    desk->children().add(above);
    desk->children().add(middle);
    desk->children().add(below);

    top.children().add(desk);

    const Snapshot made = top.render({{0, 0}, {40, 10}});

    // The two bottom bars take one row each, counting from the bottom; the top one gets eight
    // although it wants one, because the rest belongs to it by right: it is the content. The
    // rectangles are compared number by number, not whole, so that a mismatch can be read from
    // the message.
    SAME(above->area().at.y, 0);
    SAME(above->area().size.high, 8);
    SAME(middle->area().at.y, 8);
    SAME(middle->area().size.high, 1);
    SAME(below->area().at.y, 9);
    SAME(below->area().size.high, 1);

    SAME(read(made, 0), std::string{"góra"});
    SAME(read(made, 8), std::string{"stan"});
    SAME(read(made, 9), std::string{"klawisze"});
}

// A terminal squeezed to two rows: the bottom wishes are larger than the whole room. Without
// clipping the top child would get a negative height, and the bottom one would stand higher than
// the desk begins, that is, outside its own rectangle.
TRIAL("Desk: the bottom children take no more than there is, the top one gets zero rather than less") {
    talcite::ui::Root top;

    const auto desk = std::make_shared<talcite::ui::Footed>();

    const auto above = row("góra");
    const auto tall = std::make_shared<Tall>();

    tall->children().add(std::make_shared<talcite::ui::Span>("nisko"));

    desk->children().add(above);
    desk->children().add(tall);

    top.children().add(desk);

    const Snapshot made = top.render({{0, 0}, {40, 2}});

    SAME(tall->area().at.y, 0);
    SAME(tall->area().size.high, 2);
    SAME(above->area().size.high, 0);

    SAME(read(made, 0), std::string{"nisko"});
    SAME(read(made, 1), std::string{""});
}

TRIAL("Bar: always one row, also under an empty text") {
    const auto empty = row("");
    const auto full = row("coś");

    SAME(empty->wants({40, 5}), (Size{40, 1}));
    SAME(full->wants({40, 5}), (Size{40, 1}));

    // In a room without rows there is nothing to take.
    SAME(empty->wants({40, 0}), (Size{40, 0}));
}

// A bar with a role is one band across its row: the background of the role lies under the text and
// beside it too, so the hint line does not look like a patch under its letters with the terminal's
// own background around it. A bar without a role stays transparent beside its text.
TRIAL("Bar: with a role it fills the whole row, without one it stays transparent") {
    talcite::Style navy;

    navy.background.transparent = false;
    navy.background.blue = 128;

    talcite::ui::Root top;

    top.skin(talcite::ui::Skin{{{"twa.hint", navy}}});

    const auto band = row("ab");

    band->role("twa.hint");
    band->children()[0]->role("twa.hint");

    top.children().add(band);

    const Snapshot painted = top.render({{0, 0}, {10, 1}});

    SAME(read(painted, 0), std::string{"ab"});
    SAME(painted.at({0, 0}).style.background, navy.background);
    SAME(painted.at({5, 0}).style.background, navy.background);
    SAME(painted.at({9, 0}).style.background, navy.background);

    talcite::ui::Root other;

    other.skin(talcite::ui::Skin{{{"twa.hint", navy}}});

    const auto plain = row("ab");

    other.children().add(plain);

    const Snapshot bare = other.render({{0, 0}, {10, 1}});

    OUGHT(bare.at({5, 0}).style.background != navy.background);
}

TRIAL("Desk takes any number of children, a bar two") {
    const auto desk = std::make_shared<talcite::ui::Footed>();

    for (int which = 0; which < 5; ++which) desk->children().add(row("wiersz"));

    SAME(desk->children().many(), std::size_t{5});

    const auto one = std::make_shared<twa::ui::Strip>();

    one->children().add(std::make_shared<talcite::ui::Span>("pierwszy"));
    one->children().add(std::make_shared<talcite::ui::Span>("drugi"));

    THREW(one->children().add(std::make_shared<talcite::ui::Span>("trzeci")));
}
