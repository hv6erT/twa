#include "view.hpp"

#include <array>
#include <utility>

namespace twa {

// A view of `card` for one pane, in the class "view"; the card lives at least as long as the view.
View::View(std::shared_ptr<Card> card) : card_(std::move(card)) { add_class("view"); }

// The list the view scrolls, whose bar the pane draws on its edge; none by default.
tal::List* View::scroller() const { return nullptr; }

// Where the rows of the list the view scrolls stand on the screen, along which the pane draws its
// bar; none by default.
std::optional<tal::Area> View::scrolled_rows() const { return std::nullopt; }

// The frame `tick` of the spinner of work under way, the frames turning one every tenth of a
// second as the views that show it step `tick`.
std::string_view spinner_frame(std::size_t tick) {
    static constexpr std::array<std::string_view, 10> frames{"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};

    return frames[tick % frames.size()];
}

}
