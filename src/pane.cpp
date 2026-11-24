#include "pane.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

#include "tal/layout.hpp"

namespace twa {

// A pane, in the class "pane": tabs framed, their names in the top edge after the pane's number,
// each showing one view. The middle button on a name closes its tab, as `close` does; the last tab
// closed tells `Emptied`, for the workspace to take the pane away.
Pane::Pane() {
    add_class("pane");
    share(tal::Share{1, 0});
    framed = true;

    hooks_.add(on<tal::Closing>([this](tal::Closing& what) {
        what.take();
        close(what.which);
    }));
}

// Puts `view` in a new tab after the shown one (at `at`, when given), shows it and gives it. The
// tab takes the view's title, and a new title later.
View& Pane::open(std::shared_ptr<View> view, std::optional<std::size_t> at) {
    const std::size_t place = at ? std::min(*at, count()) : count() == 0 ? 0 : std::min(*current, count() - 1) + 1;
    tal::Column& page = insert(place, view->title());
    View& made = static_cast<View&>(page.children().add(view));

    made.share(tal::Share{1, 0});
    titles_[&made] = made.on<Retitled>([this, &made](Retitled&) {
        for (std::size_t which = 0; which < count(); ++which)
            if (this->view(which) == &made) title(which, made.title());
    });

    current = place;

    return made;
}

// Takes away the tab `which` with its view; the last one gone tells `Emptied`. A tab that does not
// stand does nothing, and so does the last tab of a pane `kept` (the only pane of the workspace).
// The pane lives to the end of the call even when the workspace takes it away on `Emptied`.
void Pane::close(std::size_t which) {
    if (which >= count() || (count() == 1 && *kept)) return;

    const std::shared_ptr<tal::Node> alive = shared_from_this();

    titles_.erase(view(which));
    remove(which);

    if (count() != 0) return;

    Emptied told;

    notified(told);
}

// The view of the tab `which`, or none for a tab that does not stand.
View* Pane::view(std::size_t which) const {
    if (which >= count()) return nullptr;

    tal::Column& one = page(which);

    return one.children().empty() ? nullptr : dynamic_cast<View*>(&*one.children().begin());
}

// The view of the tab shown, or none in a pane without tabs.
View* Pane::shown_view() const { return count() == 0 ? nullptr : view(std::min(*current, count() - 1)); }

// Writes the pane's number `one` in its top edge.
void Pane::number(std::size_t one) { heading = std::to_string(one); }

// Marks the pane as the one the commands act on (the state `current`, which the skin shows), or
// not.
void Pane::active(bool on) { state(tal::State::current, on); }

// The pane as the layout keeps it: its tabs, each the view's own record, and which one is shown.
tal::json::Value Pane::saved() const {
    tal::json::Value made = tal::json::Value::object();
    tal::json::Value tabs = tal::json::Value::array();

    for (std::size_t which = 0; which < count(); ++which)
        if (const View* one = view(which)) tabs.push(one->saved());

    made.put("tabs", std::move(tabs));
    made.put("shown", static_cast<std::int64_t>(count() == 0 ? 0 : std::min(*current, count() - 1)));

    return made;
}

}
