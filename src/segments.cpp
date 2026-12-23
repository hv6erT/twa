#include "segments.hpp"

#include <algorithm>
#include <utility>

#include "tal/key.hpp"
#include "tal/text.hpp"

namespace twa {

// One option of a few chosen in a single row, in the class "segments": each between two spaces, a
// cell apart, the one chosen in the look of the part "lit" (the node focused shows it there). ← and
// →, Home and End choose, and a click on an option; the first of `options` when `which` is past
// them. Fewer than two options leave nothing to choose, and take no focus.
Segments::Segments(std::vector<std::string> options, std::size_t which) : chosen(*this, tal::Effect::paint, which < options.size() ? which : 0), options_(std::move(options)) {
    add_class("segments");
    set_focusable(options_.size() > 1);

    heard_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (options_.size() < 2 || what.key.mods() != tal::Mods{}) return;

        const std::size_t last = options_.size() - 1;

        switch (what.key.code()) {
            case tal::Code::left: chosen = *chosen == 0 ? 0 : *chosen - 1; break;
            case tal::Code::right: chosen = std::min(*chosen + 1, last); break;
            case tal::Code::home: chosen = 0; break;
            case tal::Code::end: chosen = last; break;
            default: return;
        }

        what.take();
    }));
    heard_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

        int x = 0;

        for (std::size_t at = 0; at < options_.size(); ++at) {
            const int wide = tal::text::width(options_[at], rendering()) + 2;

            if (what.at.x >= x && what.at.x < x + wide) {
                what.take();
                chosen = at;

                return;
            }

            x += wide + 1;
        }
    }));
}

// All the options in one row, with their spaces and the cells between them.
tal::Size Segments::measure(tal::Limits room) const {
    (void)room;

    int wide = options_.empty() ? 0 : static_cast<int>(options_.size()) - 1;

    for (const std::string& one : options_) wide += tal::text::width(one, rendering()) + 2;

    return tal::Size{wide, 1};
}

// The options side by side, the one chosen lit.
void Segments::paint(tal::Canvas& onto) const {
    int x = 0;

    for (std::size_t at = 0; at < options_.size(); ++at) x += onto.put({x, 0}, " " + options_[at] + " ", at == *chosen ? look("lit") : look("rest")) + 1;
}

}
