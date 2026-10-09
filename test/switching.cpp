#include "twa/screens.hpp"

#include <cstddef>
#include <memory>

#include "talcite/loop.hpp"
#include "talcite/root.hpp"

#include "proving.hpp"

using talcite::ui::Root;
using twa::ui::Screens;

namespace {

std::shared_ptr<Root> made() { return std::make_shared<Root>(); }

}

// Panele stoją pierwsze i nie schodzą; pusty pierwszy to pomyłka wołającego.
TRIAL("Ekrany: pierwszy jest i zostaje, pusty nie wchodzi") {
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

// add oddaje to, co dodał — do term.show; ten sam drugi raz nie dubluje, tylko oddaje.
TRIAL("Ekrany: add dopisuje na koniec i oddaje dodany, ten sam drugi raz nie dubluje") {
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

// remove oddaje poprzedni na liście — nie pierwszy i nie ostatni.
TRIAL("Ekrany: remove zdejmuje i oddaje poprzedni") {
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

// W kółko w obie strony; przy jednym ekranie wraca na siebie.
TRIAL("Ekrany: next i previous chodzą w kółko, także przy jednym") {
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

// Bez pętli zdjęty żyje do najbliższego `add`: remove woła zwykle jego własny uchwyt.
TRIAL("Ekrany: bez pętli zdjęte żyją do następnego add") {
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

    // Dwa zdjęcia z rzędu — łańcuch odejść przy wyjściu — i oba żyją.
    (void)screens.remove(*first.lock());
    (void)screens.remove(*second.lock());

    ought(!first.expired());
    ought(!second.expired());

    (void)screens.add(made());

    ought(first.expired());
    ought(second.expired());
}

// Z pętlą zdjęte żyją do jej najbliższego obrotu — wtedy żaden uchwyt zdjętego już nie biegnie.
// Dawniej było jedno miejsce na zdjęty ekran i drugie zdjęcie wypychało pierwsze w środku jego
// własnego uchwytu.
TRIAL("Ekrany: z pętlą zdjęte żyją do najbliższego obrotu, choćby było ich kilka") {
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

    // `add` przy pętli niczego nie zwalnia — to robi obrót.
    (void)screens.add(made());

    ought(!first.expired());

    (void)loop.turn();

    ought(first.expired());
    ought(second.expired());
}
