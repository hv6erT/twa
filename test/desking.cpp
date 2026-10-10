#include "twa/layout.hpp"

#include <memory>
#include <string>
#include <utility>

#include "talcite/root.hpp"
#include "talcite/span.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

using talcite::View;
using talcite::ui::Size;

// A node that wants a fixed three rows, however much it is given. Without one there is no way to
// check that `BottomColumn` clips a wish to what is still left: `Strip` clips itself, so under it
// removing the clipping in `BottomColumn` would change nothing and go unnoticed.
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

    const auto desk = std::make_shared<twa::ui::BottomColumn>();

    const auto above = row("góra");
    const auto middle = row("stan");
    const auto below = row("klawisze");

    desk->children().add(above);
    desk->children().add(middle);
    desk->children().add(below);

    top.children().add(desk);

    const View made = top.render({{0, 0}, {40, 10}});

    // The two bottom bars take one row each, counting from the bottom; the top one gets eight
    // although it wants one, because the rest belongs to it by right: it is the content. The
    // rectangles are compared number by number, not whole, so that a mismatch can be read from
    // the message.
    same(above->area().at.y, 0);
    same(above->area().size.high, 8);
    same(middle->area().at.y, 8);
    same(middle->area().size.high, 1);
    same(below->area().at.y, 9);
    same(below->area().size.high, 1);

    same(read(made, 0), std::string{"góra"});
    same(read(made, 8), std::string{"stan"});
    same(read(made, 9), std::string{"klawisze"});
}

// A terminal squeezed to two rows: the bottom wishes are larger than the whole room. Without
// clipping the top child would get a negative height, and the bottom one would stand higher than
// the desk begins, that is, outside its own rectangle.
TRIAL("Desk: the bottom children take no more than there is, the top one gets zero rather than less") {
    talcite::ui::Root top;

    const auto desk = std::make_shared<twa::ui::BottomColumn>();

    const auto above = row("góra");
    const auto tall = std::make_shared<Tall>();

    tall->children().add(std::make_shared<talcite::ui::Span>("nisko"));

    desk->children().add(above);
    desk->children().add(tall);

    top.children().add(desk);

    const View made = top.render({{0, 0}, {40, 2}});

    same(tall->area().at.y, 0);
    same(tall->area().size.high, 2);
    same(above->area().size.high, 0);

    same(read(made, 0), std::string{"nisko"});
    same(read(made, 1), std::string{""});
}

TRIAL("Bar: always one row, also under an empty text") {
    const auto empty = row("");
    const auto full = row("coś");

    same(empty->wants({40, 5}), (Size{40, 1}));
    same(full->wants({40, 5}), (Size{40, 1}));

    // In a room without rows there is nothing to take.
    same(empty->wants({40, 0}), (Size{40, 0}));
}

TRIAL("Desk takes any number of children, a bar only one") {
    const auto desk = std::make_shared<twa::ui::BottomColumn>();

    for (int which = 0; which < 5; ++which) desk->children().add(row("wiersz"));

    same(desk->children().many(), std::size_t{5});

    const auto one = std::make_shared<twa::ui::Strip>();

    one->children().add(std::make_shared<talcite::ui::Span>("pierwszy"));

    threw(one->children().add(std::make_shared<talcite::ui::Span>("drugi")));
}
