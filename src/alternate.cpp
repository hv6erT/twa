#include "alternate.hpp"

namespace twa {

// Children standing in one place, of which one shows at a time (`choose`), in the class
// "alternate": the foot of the screen shows its bar or, while something is carried, the bin; the
// foot of a folder view its row of state or what a drop there would do.
Alternate::Alternate() { add_class("alternate"); }

// Shows `one`, a child, in place of the one shown before; it is laid out again.
void Alternate::choose(tal::Node& one) {
    if (chosen_ == &one) return;

    chosen_ = &one;
    relayout();
}

// As large as the child shown; without one, nothing.
tal::Size Alternate::measure(tal::Limits room) const { return chosen_ != nullptr ? chosen_->measured(room) : tal::Size{0, 0}; }

// The child shown over the whole inside, the others nowhere.
void Alternate::arrange(tal::Area inside) {
    const tal::Area none{inside.at, {0, 0}};

    for (tal::Node& one : children()) one.placed(&one == chosen_ ? inside : none);
}

}
