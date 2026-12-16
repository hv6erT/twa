#include "viewport.hpp"

#include <algorithm>
#include <limits>

namespace twa {

namespace {

// How many rows a step of the wheel moves the view, as a list moves.
constexpr std::size_t wheeled = 3;

}

// A view of one child taller than the room, in the class "viewport": the child stands as high as
// it wants and the view shows the rows from `top` on; it tells `Scrolled`, so a `tal::Scroll`
// beside it draws its bar, and the wheel moves it. A node `watch`ed inside it stays in sight when
// it takes the focus, and a watched list keeps its current row in sight.
Viewport::Viewport() {
    set_classes({"viewport"});

    hooks_.add(otherwise<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::wheel || what.axis != tal::Axis::vertical) return;

        const std::size_t was = top_;
        const long long made = static_cast<long long>(top_) - static_cast<long long>(wheeled) * what.steps;

        set_top(made < 0 ? 0 : static_cast<std::size_t>(made));

        if (top_ != was) what.take();
    }));
}

// Shows the rows from `row` on, as far as the last row lets the view stay full.
void Viewport::set_top(std::size_t row) {
    const std::size_t made = std::min(row, extent_ > window_ ? extent_ - window_ : 0);

    if (made == top_) return;

    top_ = made;

    relayout();
    tell_scrolled();
}

// Keeps `one` in sight when it takes the focus and, for a list, its current row when it moves.
void Viewport::watch(tal::Node& one) {
    hooks_.add(one.on<tal::Focused>([this, &one](tal::Focused&) {
        if (const auto* list = dynamic_cast<const tal::List*>(&one)) reveal(one, static_cast<int>(*list->current));
        else reveal(one);
    }));

    if (auto* list = dynamic_cast<tal::List*>(&one))
        hooks_.add(list->on<tal::Changed>([this, list](tal::Changed& what) {
            if (what.of(list->current)) reveal(*list, static_cast<int>(*list->current));
        }));
}

// Moves the view the least that shows `one`, or only its row `row` (of a list, under its titles).
// A node not inside the view, or not placed yet, moves nothing.
void Viewport::reveal(const tal::Node& one, std::optional<int> row) {
    const std::optional<int> from = depth(one);

    if (!from) return;

    int high = one.area().size.high;
    int at = *from;

    if (row) {
        const auto* list = dynamic_cast<const tal::List*>(&one);
        const int above = list != nullptr && dynamic_cast<const tal::Table*>(list) != nullptr && *static_cast<const tal::Table*>(list)->heading ? 1 : 0;

        at += above + *row - (list != nullptr ? static_cast<int>(list->top()) : 0);
        high = 1;
    }

    if (at < 0 || window_ == 0) return;

    const auto start = static_cast<std::size_t>(at);
    const std::size_t end = start + static_cast<std::size_t>(std::max(high, 1));

    if (start < top_ || end - start > window_) set_top(start);
    else if (end > top_ + window_) set_top(end - window_);
}

// The least room: the layout gives the view its size.
tal::Size Viewport::measure(tal::Limits room) const { return room.least; }

// Places the child as high as it wants in the width of the view, moved up by `top`, keeps the view
// inside it and tells `Scrolled` when the window, the extent or the view moved.
void Viewport::arrange(tal::Area inside) {
    tal::Node* child = content();
    const std::size_t was_extent = extent_;
    const std::size_t was_window = window_;
    const std::size_t was_top = top_;
    const int wide = inside.size.wide;

    window_ = static_cast<std::size_t>(std::max(inside.size.high, 0));
    extent_ = 0;

    if (child != nullptr) {
        const tal::Size wanted = child->measured(tal::Limits{{wide, inside.size.high}, {wide, std::numeric_limits<int>::max() / 4}});

        extent_ = static_cast<std::size_t>(std::max(wanted.high, 0));
        top_ = std::min(top_, extent_ > window_ ? extent_ - window_ : 0);
        child->place(tal::Area{{inside.at.x, inside.at.y - static_cast<int>(top_)}, {wide, wanted.high}});
    } else {
        top_ = 0;
    }

    if (extent_ != was_extent || window_ != was_window || top_ != was_top) tell_scrolled();
}

// The child the view shows, if it has one.
tal::Node* Viewport::content() const {
    for (const tal::Node& one : children()) return const_cast<tal::Node*>(&one);

    return nullptr;
}

// How far down the child `one` stands from the top of the child of the view, or nothing for a
// node outside it.
std::optional<int> Viewport::depth(const tal::Node& one) const {
    const tal::Node* child = content();
    int down = 0;

    for (const tal::Node* at = &one; at != nullptr; at = at->parent()) {
        if (at == child) return down;

        down += at->area().at.y;
    }

    return std::nullopt;
}

// Tells the bar that the view moved.
void Viewport::tell_scrolled() {
    tal::Scrolled one;

    notify(one);
}

}
