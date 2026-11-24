#include "workspace.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "tal/document.hpp"
#include "tal/layout.hpp"

namespace twa {

namespace {

// The place of `one` among the children of its parent.
std::size_t place_of(const tal::Node& one) {
    std::size_t at = 0;

    for (const tal::Node& child : one.parent()->children()) {
        if (&child == &one) break;

        ++at;
    }

    return at;
}

// The panes under `from` in the order of the tree: a split's children one after another, each
// pane once.
void gathered(tal::Node& from, std::vector<Pane*>& into) {
    if (auto* pane = dynamic_cast<Pane*>(&from)) {
        into.push_back(pane);

        return;
    }

    if (dynamic_cast<tal::Split*>(&from) == nullptr) return;

    for (tal::Node& child : from.children()) gathered(child, into);
}

// The record of `one`, a pane or a split of them, as the layout keeps it: a pane's tabs, or a
// split's axis ("across" for side by side, "down" for one over another), the parts of its children
// and their records in order.
tal::json::Value recorded(const tal::Node& one) {
    tal::json::Value made = tal::json::Value::object();

    if (const auto* pane = dynamic_cast<const Pane*>(&one)) {
        made.put("pane", pane->saved());

        return made;
    }

    const auto& split = dynamic_cast<const tal::Split&>(one);
    tal::json::Value inside = tal::json::Value::object();
    tal::json::Value parts = tal::json::Value::array();
    tal::json::Value children = tal::json::Value::array();

    for (const tal::Node& child : split.children()) {
        parts.push(split.part(child));
        children.push(recorded(child));
    }

    inside.put("axis", *split.axis == tal::Axis::horizontal ? "across" : "down");
    inside.put("parts", std::move(parts));
    inside.put("children", std::move(children));
    made.put("split", std::move(inside));

    return made;
}

}

// A workspace, in the class "workspace": the panes in splits over the whole of its room. A press
// of a mouse button in a pane makes it the active one, as a focus moved there by the mouse does.
Workspace::Workspace() {
    classes({"workspace"});
    share(tal::Share{1, 0});

    hooks_.add(on<tal::MouseEvent>(
        [this](tal::MouseEvent& what) {
            if (what.press != tal::Press::down) return;

            for (tal::Node* at = &what.target(); at != nullptr && at != this; at = at->parent())
                if (auto* pane = dynamic_cast<Pane*>(at)) {
                    active_ = pane->weak_from_this();
                    lit(pane);

                    return;
                }
        },
        tal::Phase::capture));
}

// Holds `root`, a pane or a split of panes (any depth), in place of what it held. The panes are
// numbered and the first becomes the active one; a root without a pane throws
// std::invalid_argument.
void Workspace::hold(std::shared_ptr<tal::Node> root) {
    std::vector<Pane*> found;

    if (root != nullptr) gathered(*root, found);

    if (found.empty()) throw std::invalid_argument{"twa::Workspace::hold: no pane"};

    emptied_.clear();
    children().clear();
    root->share(tal::Share{1, 0});
    (void)children().add(std::move(root));

    for (Pane* one : found) hooked(*one);

    active_ = found.front()->weak_from_this();
    renumbered();
}

// The panes in the order of the tree: what their numbers count.
std::vector<Pane*> Workspace::panes() const {
    std::vector<Pane*> made;

    for (tal::Node& child : children()) gathered(child, made);

    return made;
}

// The pane the commands act on: the one holding the focus, or else the one last made active, or
// else the first.
Pane* Workspace::active() const {
    const std::vector<Pane*> all = panes();

    if (all.empty()) return nullptr;

    if (const tal::Document* in = document(); in != nullptr && in->focused() != nullptr)
        for (const tal::Node* at = in->focused(); at != nullptr; at = at->parent())
            if (const auto* pane = dynamic_cast<const Pane*>(at)) {
                const auto found = std::find(all.begin(), all.end(), pane);

                if (found != all.end()) return *found;
            }

    const std::shared_ptr<tal::Node> held = active_.lock();
    const auto found = std::find(all.begin(), all.end(), dynamic_cast<Pane*>(held.get()));

    return found != all.end() ? *found : all.front();
}

// Makes `pane` the active one, shown so, with the focus in the view of its shown tab.
void Workspace::activate(Pane& pane) {
    active_ = pane.weak_from_this();
    lit(&pane);

    if (View* shown = pane.shown_view()) shown->focus_in();
}

// Splits `pane` with a new pane showing `view` on the side `side` of it, and makes the new one
// active. Within a split along the same axis the new pane stands beside `pane` and the two share
// the part `pane` had; otherwise a new split takes the place (and the part) of `pane`, holding it
// and the new one evenly.
Pane& Workspace::split(Pane& pane, Side side, std::shared_ptr<View> view) {
    const tal::Axis axis = side == Side::left || side == Side::right ? tal::Axis::horizontal : tal::Axis::vertical;
    const bool after = side == Side::right || side == Side::down;
    auto made = std::make_shared<Pane>();

    (void)made->open(std::move(view));

    tal::Node* parent = pane.parent();
    auto* split = dynamic_cast<tal::Split*>(parent);
    const std::size_t at = place_of(pane);

    if (split != nullptr && *split->axis == axis) {
        const double part = split->part(pane);

        (void)split->children().insert(after ? at + 1 : at, made);
        split->part(pane, part / 2);
        split->part(*made, part / 2);
    } else {
        const std::optional<double> part = split != nullptr ? std::optional<double>{split->part(pane)} : std::nullopt;
        auto holder = std::make_shared<tal::Split>(axis);
        std::shared_ptr<tal::Node> kept = parent->children().remove(pane);

        holder->share(tal::Share{1, 0});
        (void)parent->children().insert(at, holder);

        if (part) split->part(*holder, *part);

        (void)holder->children().add(after ? kept : made);
        (void)holder->children().add(after ? made : kept);
    }

    hooked(*made);
    renumbered();
    activate(*made);

    return *made;
}

// Takes `pane` away: its neighbours in the split share its room, and a split left with one child
// gives its place (and part) to that child. The pane before it in order becomes active (the next,
// for the first). The only pane, or a pane not in the workspace, stays, and false says so.
bool Workspace::close(Pane& pane) {
    const std::vector<Pane*> all = panes();
    const auto found = std::find(all.begin(), all.end(), &pane);

    if (all.size() < 2 || found == all.end()) return false;

    const auto index = static_cast<std::size_t>(found - all.begin());
    auto* split = dynamic_cast<tal::Split*>(pane.parent());

    emptied_.erase(&pane);

    const std::shared_ptr<tal::Node> gone = split->children().remove(pane);

    if (split->children().size() == 1) {
        tal::Node& only = *split->children().begin();
        tal::Node* grand = split->parent();
        auto* above = dynamic_cast<tal::Split*>(grand);
        const std::size_t at = place_of(*split);
        const std::optional<double> part = above != nullptr ? std::optional<double>{above->part(*split)} : std::nullopt;
        std::shared_ptr<tal::Node> kept = split->children().remove(only);
        const std::shared_ptr<tal::Node> holder = grand->children().remove(*split);

        kept->share(tal::Share{1, 0});
        (void)grand->children().insert(at, kept);

        if (part) above->part(*kept, *part);
    }

    renumbered();

    const std::vector<Pane*> left = panes();

    activate(*left[index == 0 ? 0 : index - 1]);

    return true;
}

// Makes the pane numbered `number` (from 1) active; false for a number no pane has.
bool Workspace::focus(std::size_t number) {
    const std::vector<Pane*> all = panes();

    if (number == 0 || number > all.size()) return false;

    activate(*all[number - 1]);

    return true;
}

// Makes active the pane next to the active one on the side `side`: of the panes wholly beyond its
// edge there and beside it along that edge, the nearest, then the one sharing more of the edge,
// then the one whose middle lies nearer. False when there is none.
bool Workspace::focus(Side side) {
    Pane* from = active();

    if (from == nullptr) return false;

    const tal::Area here = placed(*from);
    Pane* best = nullptr;
    long long best_gap = std::numeric_limits<long long>::max();
    long long best_shared = -1;
    long long best_off = std::numeric_limits<long long>::max();

    for (Pane* one : panes()) {
        if (one == from) continue;

        const tal::Area there = placed(*one);
        const bool across = side == Side::left || side == Side::right;
        long long gap = 0;

        switch (side) {
            case Side::right: gap = there.at.x - (here.at.x + here.size.wide); break;
            case Side::left: gap = here.at.x - (there.at.x + there.size.wide); break;
            case Side::down: gap = there.at.y - (here.at.y + here.size.high); break;
            case Side::up: gap = here.at.y - (there.at.y + there.size.high); break;
        }

        if (gap < 0) continue;

        const long long from_low = across ? here.at.y : here.at.x;
        const long long from_high = from_low + (across ? here.size.high : here.size.wide);
        const long long low = across ? there.at.y : there.at.x;
        const long long high = low + (across ? there.size.high : there.size.wide);
        const long long shared = std::min(from_high, high) - std::max(from_low, low);

        if (shared <= 0) continue;

        const long long off = std::llabs((low + high) - (from_low + from_high));

        if (gap < best_gap || (gap == best_gap && (shared > best_shared || (shared == best_shared && off < best_off)))) {
            best = one;
            best_gap = gap;
            best_shared = shared;
            best_off = off;
        }
    }

    if (best == nullptr) return false;

    activate(*best);

    return true;
}

// Makes active the pane after the active one in order (before it, when `back`), round the ends.
void Workspace::next(bool back) {
    const std::vector<Pane*> all = panes();
    Pane* from = active();

    if (all.empty() || from == nullptr) return;

    const auto at = static_cast<std::size_t>(std::find(all.begin(), all.end(), from) - all.begin());
    const std::size_t many = all.size();

    activate(*all[back ? (at + many - 1) % many : (at + 1) % many]);
}

// The workspace as the layout keeps it: its tree of splits and panes, and the number of the active
// pane.
tal::json::Value Workspace::saved() const {
    tal::json::Value made = tal::json::Value::object();
    const std::vector<Pane*> all = panes();
    const auto at = std::find(all.begin(), all.end(), active());

    if (!children().empty()) made.put("root", recorded(*children().begin()));

    made.put("active", static_cast<std::int64_t>(at == all.end() ? 1 : at - all.begin() + 1));

    return made;
}

// Listens to `pane` running out of tabs, which closes it.
void Workspace::hooked(Pane& pane) {
    emptied_[&pane] = pane.on<Emptied>([this, &pane](Emptied&) { (void)close(pane); });
}

// Numbers the panes in order and keeps the last tab of an only pane.
void Workspace::renumbered() {
    const std::vector<Pane*> all = panes();

    for (std::size_t at = 0; at < all.size(); ++at) {
        all[at]->number(at + 1);
        all[at]->kept = all.size() == 1;
    }
}

// Shows `pane` as the active one and every other pane as not.
void Workspace::lit(const Pane* pane) {
    for (Pane* one : panes()) one->active(one == pane);
}

// Where `one` stands, counted from the workspace's corner.
tal::Area Workspace::placed(const tal::Node& one) const {
    tal::Area made = one.area();

    for (const tal::Node* at = one.parent(); at != nullptr && at != this; at = at->parent())
        made.at = tal::Spot{made.at.x + at->area().at.x, made.at.y + at->area().at.y};

    return made;
}

}
