#include "tallies.hpp"

#include <memory>
#include <string>

#include "talcite/root.hpp"
#include "talcite/view.hpp"
#include "twa/plan.hpp"

#include "proving.hpp"
#include "stage.hpp"

// The caption of a progress bar: its closing dots pulse, and it stands beside the bar when the room
// holds both.

namespace {

// A tally of `whole` things, `done` of them done.
std::shared_ptr<twa::shelf::Tally> counted(std::size_t done, std::size_t whole) {
    const auto made = std::make_shared<twa::shelf::Tally>();

    made->done = done;
    made->whole = whole;

    return made;
}

// The caption "Syncing 2 of 4..." with its bar, drawn `wide` cells wide.
talcite::View drawn(int wide) {
    const auto tally = counted(2, 4);

    talcite::ui::Root top;

    top.children().add(std::make_shared<twa::ui::CaptionedBar>(std::make_shared<twa::ui::Counted>(tally, "carrying", nullptr, std::string{}, "mail"), tally));

    return top.render({{0, 0}, {wide, 3}});
}

}

// The closing "..." of a caption pulses one dot, two, three, padded to the width of three, so that
// a bar beside it stays where it is; a caption without them stays as it is.
TRIAL("Progress: the closing dots pulse one, two, three, and keep their width") {
    same(twa::ui::dotted("Dropping in...", 0), std::string{"Dropping in.  "});
    same(twa::ui::dotted("Dropping in...", 1), std::string{"Dropping in.. "});
    same(twa::ui::dotted("Dropping in...", 2), std::string{"Dropping in..."});
    same(twa::ui::dotted("Dropping in...", 5), std::string{"Dropping in..."});
    same(twa::ui::dotted("Matching 3 of 8...", 0), std::string{"Matching 3 of 8.  "});
    same(twa::ui::dotted("Done", 1), std::string{"Done"});
}

// With room for the caption, a cell and at least thirty cells of bar, both stand on one line, the
// bar in the rest of it; without it, the bar goes under the caption, as wide as the row.
TRIAL("Progress: the caption stands beside the bar when the room holds both, above it otherwise") {
    const talcite::View wide = drawn(80);

    // The dots pulse with the clock, but always take three cells: the bar starts after them and a
    // cell.
    ought(read(wide, 0).starts_with("Syncing 2 of 4."));
    same(read(wide, 0).substr(17, 2), std::string{" ["});
    ought(read(wide, 0).find('%') != std::string::npos);
    same(read(wide, 1), std::string{});

    const talcite::View narrow = drawn(40);

    ought(read(narrow, 0).starts_with("Syncing 2 of 4."));
    ought(read(narrow, 0).find('%') == std::string::npos);
    ought(read(narrow, 1).starts_with("["));
    ought(read(narrow, 1).ends_with("%"));
}
