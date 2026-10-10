#include "twa/screens.hpp"

#include <cstddef>
#include <memory>

#include "talcite/loop.hpp"
#include "talcite/root.hpp"

#include "proving.hpp"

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

    same(screens.many(), std::size_t{1});
    ought(&screens[0] == panels.get());

    threw(screens.remove(*panels));
    same(screens.many(), std::size_t{1});

    threw(Screens{nullptr});
    threw(screens.add(nullptr));
    threw((void)screens[1]);
}

// `add` returns what it added, for `Term::show`; adding the same screen again does not duplicate
// it, it only returns it.
TRIAL("Screens: add appends and returns the added one, the same one twice is not duplicated") {
    const auto panels = made();
    const auto one = made();
    const auto two = made();

    Screens screens{panels};

    ought(&screens.add(one) == one.get());
    ought(&screens.add(two) == two.get());
    ought(&screens.add(one) == one.get());

    same(screens.many(), std::size_t{3});
    ought(&screens[0] == panels.get());
    ought(&screens[1] == one.get());
    ought(&screens[2] == two.get());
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

    ought(&screens.remove(*two) == one.get());
    same(screens.many(), std::size_t{3});
    ought(&screens[2] == three.get());

    ought(&screens.remove(*one) == panels.get());
    same(screens.many(), std::size_t{2});
    ought(&screens[1] == three.get());

    threw(screens.remove(*one));
    threw(screens.remove(*made()));
}

// Round and round in both directions; with a single screen it comes back to itself.
TRIAL("Screens: next and previous go round, also with one screen") {
    const auto panels = made();
    const auto one = made();
    const auto two = made();

    Screens screens{panels};

    ought(&screens.next(*panels) == panels.get());
    ought(&screens.previous(*panels) == panels.get());

    (void)screens.add(one);
    (void)screens.add(two);

    ought(&screens.next(*panels) == one.get());
    ought(&screens.next(*one) == two.get());
    ought(&screens.next(*two) == panels.get());

    ought(&screens.previous(*panels) == two.get());
    ought(&screens.previous(*two) == one.get());
    ought(&screens.previous(*one) == panels.get());

    const auto stranger = made();

    threw((void)screens.next(*stranger));
    threw((void)screens.previous(*stranger));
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

    ought(!first.expired());

    {
        const auto two = made();

        second = two;
        (void)screens.add(two);
    }

    ought(first.expired());

    (void)screens.remove(*second.lock());

    ought(!second.expired());

    (void)screens.add(made());

    ought(second.expired());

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

    ought(!first.expired());
    ought(!second.expired());

    (void)screens.add(made());

    ought(first.expired());
    ought(second.expired());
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

    ought(!first.expired());
    ought(!second.expired());

    // With a loop, `add` releases nothing; the turn does that.
    (void)screens.add(made());

    ought(!first.expired());

    (void)loop.turn();

    ought(first.expired());
    ought(second.expired());
}
