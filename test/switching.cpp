#include "twa/screens.hpp"

#include <cstddef>
#include <memory>

#include "talcite/loop.hpp"
#include "talcite/root.hpp"

#include "tal/testing.hpp"

using talcite::ui::Root;
using twa::ui::Screens;

namespace {

// A fresh, empty screen.
std::shared_ptr<Root> made() { return std::make_shared<Root>(); }

}

// The panels stand first and never leave; an empty first screen is the caller's mistake.
TRIAL("Screens: the first one is there and stays, an empty one is refused") {
    const auto panels = made();

    Screens screens{panels};

    SAME(screens.many(), std::size_t{1});
    OUGHT(&screens[0] == panels.get());

    THREW(screens.remove(*panels));
    SAME(screens.many(), std::size_t{1});

    THREW(Screens{nullptr});
    THREW(screens.add(nullptr));
    THREW((void)screens[1]);
}

// `add` returns what it added, for `Term::show`; adding the same screen again does not duplicate
// it, it only returns it.
TRIAL("Screens: add appends and returns the added one, the same one twice is not duplicated") {
    const auto panels = made();
    const auto one = made();
    const auto two = made();

    Screens screens{panels};

    OUGHT(&screens.add(one) == one.get());
    OUGHT(&screens.add(two) == two.get());
    OUGHT(&screens.add(one) == one.get());

    SAME(screens.many(), std::size_t{3});
    OUGHT(&screens[0] == panels.get());
    OUGHT(&screens[1] == one.get());
    OUGHT(&screens[2] == two.get());
}

// `remove` returns the previous screen on the list, not the first and not the last one.
TRIAL("Screens: remove takes one off and returns the previous one") {
    const auto panels = made();
    const auto one = made();
    const auto two = made();
    const auto three = made();

    Screens screens{panels};

    (void)screens.add(one);
    (void)screens.add(two);
    (void)screens.add(three);

    OUGHT(&screens.remove(*two) == one.get());
    SAME(screens.many(), std::size_t{3});
    OUGHT(&screens[2] == three.get());

    OUGHT(&screens.remove(*one) == panels.get());
    SAME(screens.many(), std::size_t{2});
    OUGHT(&screens[1] == three.get());

    THREW(screens.remove(*one));
    THREW(screens.remove(*made()));
}

// Round and round in both directions; with a single screen it comes back to itself.
TRIAL("Screens: next and previous go round, also with one screen") {
    const auto panels = made();
    const auto one = made();
    const auto two = made();

    Screens screens{panels};

    OUGHT(&screens.next(*panels) == panels.get());
    OUGHT(&screens.previous(*panels) == panels.get());

    (void)screens.add(one);
    (void)screens.add(two);

    OUGHT(&screens.next(*panels) == one.get());
    OUGHT(&screens.next(*one) == two.get());
    OUGHT(&screens.next(*two) == panels.get());

    OUGHT(&screens.previous(*panels) == two.get());
    OUGHT(&screens.previous(*two) == one.get());
    OUGHT(&screens.previous(*one) == panels.get());

    const auto stranger = made();

    THREW((void)screens.next(*stranger));
    THREW((void)screens.previous(*stranger));
}

// Without a loop a removed screen lives until the next `add`: `remove` is usually called from that
// screen's own handler.
TRIAL("Screens: without a loop removed ones live until the next add") {
    const auto panels = made();

    Screens screens{panels};

    std::weak_ptr<Root> first;
    std::weak_ptr<Root> second;

    {
        const auto one = made();

        first = one;
        (void)screens.add(one);
    }

    (void)screens.remove(*first.lock());

    OUGHT(!first.expired());

    {
        const auto two = made();

        second = two;
        (void)screens.add(two);
    }

    OUGHT(first.expired());

    (void)screens.remove(*second.lock());

    OUGHT(!second.expired());

    (void)screens.add(made());

    OUGHT(second.expired());

    {
        const auto three = made();
        const auto four = made();

        (void)screens.add(three);
        (void)screens.add(four);

        first = three;
        second = four;
    }

    // Two removals in a row, as in the chain of departures at exit, and both screens live.
    (void)screens.remove(*first.lock());
    (void)screens.remove(*second.lock());

    OUGHT(!first.expired());
    OUGHT(!second.expired());

    (void)screens.add(made());

    OUGHT(first.expired());
    OUGHT(second.expired());
}

// With a loop, removed screens live until its next turn, when no handler of a removed screen is
// running any more. Every removed screen is kept, so a second removal cannot release the first in
// the middle of its own handler.
TRIAL("Screens: with a loop removed ones live until the next turn, however many there are") {
    talcite::Loop loop;

    const auto panels = made();

    Screens screens{panels};

    std::weak_ptr<Root> first;
    std::weak_ptr<Root> second;

    {
        const auto one = made();
        const auto two = made();

        (void)screens.add(one);
        (void)screens.add(two);

        first = one;
        second = two;
    }

    (void)screens.remove(*second.lock());
    (void)screens.remove(*first.lock());

    OUGHT(!first.expired());
    OUGHT(!second.expired());

    // With a loop, `add` releases nothing; the turn does that.
    (void)screens.add(made());

    OUGHT(!first.expired());

    (void)loop.turn();

    OUGHT(first.expired());
    OUGHT(second.expired());
}
