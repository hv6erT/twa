#include "twa/screens.hpp"

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <utility>

#include "talcite/loop.hpp"

namespace twa::ui {

// Lista ekranów, jak lista ekranów MC: panele, edytory, podgląd — każdy to osobny korzeń.
// **Lista nie wie, który ekran jest pokazany.** Wie to tylko `Term` (`term.shown()`), i to jest
// jedyne źródło prawdy; lista trzymająca własne „pokazany” byłaby kopią, którą ktoś musiałby
// uzgadniać. Dlatego każda metoda, po której coś ma się pokazać, **oddaje korzeń do pokazania**
// — wartość, nie polecenie — a przekłada go do `term.show` ten, kto składa program.
//
// Pierwszy ekran to panele: stoją na początku i nie da się ich zdjąć. To zasada twa, nie talcite.

Screens::Screens(std::shared_ptr<talcite::ui::Root> first) {
    if (!first) throw std::invalid_argument{"Screens: no first screen"};

    held_.push_back(std::move(first));
}

// Ten sam korzeń drugi raz nie dubluje wpisu: F4 na pliku, który już ma swój ekran, ma wrócić
// do tamtego ekranu, a nie otworzyć drugi.
talcite::ui::Root& Screens::add(std::shared_ptr<talcite::ui::Root> given) {
    if (!given) throw std::invalid_argument{"Screens: no screen to add"};

    gone_.clear();

    for (const std::shared_ptr<talcite::ui::Root>& one : held_)
        if (one == given) return *one;

    held_.push_back(std::move(given));

    return *held_.back();
}

// Zdjęcie oddaje poprzedni na liście — jak zamknięcie edytora w MC. **Zdjęty żyje do najbliższego
// obrotu pętli**, bo `remove` woła zwykle jego własny uchwyt (F10 w edytorze): gdyby lista oddała
// ostatnią kopię, korzeń zginąłby w środku własnego `dispatch`. Odejścia idą przy tym łańcuchem —
// wyjście z programu zdejmuje edytor, a w tym samym uchwycie podgląd — więc zdjętych bywa kilka
// naraz i każdy czeka na swoją kolej w pętli. Bez pętli (same próby listy) zdjęte czekają do
// najbliższego `add`.
talcite::ui::Root& Screens::remove(const talcite::ui::Root& which) {
    const std::size_t at = found(which);

    if (at == 0) throw std::logic_error{"Screens: the first screen stays"};

    std::shared_ptr<talcite::ui::Root> taken = std::move(held_[at]);

    held_.erase(held_.begin() + static_cast<std::ptrdiff_t>(at));

    if (talcite::Loop* loop = talcite::Loop::current()) loop->post([taken = std::move(taken)] {});
    else gone_.push_back(std::move(taken));

    return *held_[at - 1];
}

talcite::ui::Root& Screens::next(const talcite::ui::Root& from) const {
    return *held_[(found(from) + 1) % held_.size()];
}

talcite::ui::Root& Screens::previous(const talcite::ui::Root& from) const {
    return *held_[(found(from) + held_.size() - 1) % held_.size()];
}

std::size_t Screens::many() const { return held_.size(); }

talcite::ui::Root& Screens::operator[](std::size_t at) const { return *held_.at(at); }

std::size_t Screens::found(const talcite::ui::Root& which) const {
    for (std::size_t at = 0; at < held_.size(); ++at)
        if (held_[at].get() == &which) return at;

    throw std::invalid_argument{"Screens: not on the list"};
}

}
