#include "view.hpp"

#include <utility>

namespace twa {

// A view of `card` for one pane, in the class "view"; the card lives at least as long as the view.
View::View(std::shared_ptr<Card> card) : card_(std::move(card)) { add_class("view"); }

}
