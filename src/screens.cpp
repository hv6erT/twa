#include "twa/screens.hpp"

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <utility>

#include "talcite/loop.hpp"

namespace twa::ui {

// The list of screens, like the screen list of MC: panels, editors, the viewer, each its own root.
// The list does not know which screen is shown. Only `Term` knows that (`Term::shown`), and it is
// the single source of truth; a list keeping its own "shown" would be a copy that someone would
// have to keep in sync. So every method after which something should be shown returns the root
// to show, a value rather than a command, and whoever assembles the program passes it to
// `Term::show`.
//
// The first screen is the panels: they stand at the start and cannot be removed. That is a rule
// of twa, not of talcite. The constructor throws std::invalid_argument without a first screen.
Screens::Screens(std::shared_ptr<talcite::ui::Root> first) {
    if (!first) throw std::invalid_argument{"Screens: no first screen"};

    held_.push_back(std::move(first));
}

// Adds a screen and returns the root to show. Adding the same root a second time does not
// duplicate the entry: F4 on a file that already has its screen goes back to that screen instead
// of opening another one. Also releases screens removed while no loop was running.
talcite::ui::Root& Screens::add(std::shared_ptr<talcite::ui::Root> given) {
    if (!given) throw std::invalid_argument{"Screens: no screen to add"};

    gone_.clear();

    for (const std::shared_ptr<talcite::ui::Root>& one : held_)
        if (one == given) return *one;

    held_.push_back(std::move(given));

    return *held_.back();
}

// Removes a screen and returns the previous one on the list, like closing an editor in MC. The
// removed root lives until the next turn of the loop, because `remove` is usually called from its
// own handler (F10 in the editor): if the list dropped the last copy, the root would die in the
// middle of its own `dispatch`. Removals also come in chains (quitting the program removes the
// editor and, in the same handler, the viewer), so several removed screens may wait at once, each
// for its turn in the loop. Without a loop (the list's own trials) they wait until the next `add`.
// The first screen cannot be removed (std::logic_error).
talcite::ui::Root& Screens::remove(const talcite::ui::Root& which) {
    const std::size_t at = found(which);

    if (at == 0) throw std::logic_error{"Screens: the first screen stays"};

    std::shared_ptr<talcite::ui::Root> taken = std::move(held_[at]);

    held_.erase(held_.begin() + static_cast<std::ptrdiff_t>(at));

    if (talcite::Loop* loop = talcite::Loop::current()) loop->post([taken = std::move(taken)] {});
    else gone_.push_back(std::move(taken));

    return *held_[at - 1];
}

// The screen after `from`, wrapping around from the last to the first.
talcite::ui::Root& Screens::next(const talcite::ui::Root& from) const {
    return *held_[(found(from) + 1) % held_.size()];
}

// The screen before `from`, wrapping around from the first to the last.
talcite::ui::Root& Screens::previous(const talcite::ui::Root& from) const {
    return *held_[(found(from) + held_.size() - 1) % held_.size()];
}

// The number of screens on the list, the panels included.
std::size_t Screens::many() const { return held_.size(); }

// The screen at a position on the list; out of range throws std::out_of_range.
talcite::ui::Root& Screens::operator[](std::size_t at) const { return *held_.at(at); }

// The position of a screen on the list; a screen that is not on it throws
// std::invalid_argument.
std::size_t Screens::found(const talcite::ui::Root& which) const {
    for (std::size_t at = 0; at < held_.size(); ++at)
        if (held_[at].get() == &which) return at;

    throw std::invalid_argument{"Screens: not on the list"};
}

}
