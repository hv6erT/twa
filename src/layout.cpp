#include "twa/layout.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace twa::ui {

using talcite::ui::Area;
using talcite::ui::Size;

// Dzieci jedno nad drugim, przy czym **dolne dostają swoją wysokość pierwsze**, od dołu, a górne
// resztę. `Column` talcite daje od góry i panelom, które chcą wszystkiego, nie zostałoby nic dla
// wiersza podpowiedzi i wiersza polecenia — a te dwa są w MC zawsze na swoim miejscu. Ten sam
// układ trzyma w panelu kreskę i wiersz stanu pod tabelą.
int BottomColumn::capacity() const { return talcite::ui::plenty; }

Size BottomColumn::wants(Size room) const { return room; }

talcite::View BottomColumn::paint(Size given, Area seen) {
    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    if (children().empty()) return made;

    const std::size_t many = children().many();

    std::vector<int> highs(many, 0);

    int left = given.high;

    for (std::size_t which = many - 1; which > 0; --which) {
        highs[which] = std::min(children()[which]->wants({given.wide, left}).high, left);

        left -= highs[which];
    }

    highs[0] = left;

    int y = 0;

    for (std::size_t which = 0; which < many; ++which) {
        const Area where{{0, y}, {given.wide, highs[which]}};
        const Area part = Area::crossed(seen, where);

        made.draw(children()[which]->render(where, part - where.at), part.at - seen.at);

        y += highs[which];
    }

    return made;
}

// Jeden wiersz na całą szerokość, także gdy dziecko nie ma nic do powiedzenia: pusty napis chce
// zera wierszy, a wiersz podpowiedzi i wiersz stanu w MC stoją zawsze, także puste.
Size Strip::wants(Size room) const { return {room.wide, std::min(1, room.high)}; }

}
