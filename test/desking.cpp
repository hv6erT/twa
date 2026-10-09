#include "twa/layout.hpp"

#include <memory>
#include <string>
#include <utility>

#include "talcite/root.hpp"
#include "talcite/span.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

using talcite::View;
using talcite::ui::Size;

// Węzeł chcący **stałych trzech wierszy**, ile by mu nie dano. Bez takiego nie da się sprawdzić,
// czy `BottomColumn` przycina życzenie do tego, co jeszcze zostało: `Strip` przycina się sam, więc pod nim
// zdjęcie przycięcia w `BottomColumn` niczego nie zmienia i przechodzi niezauważone.
class Tall : public talcite::ui::Node {
public:
    [[nodiscard]] Size wants(Size room) const override { return {room.wide, 3}; }
};

std::shared_ptr<twa::ui::Strip> row(std::string what) {
    const auto made = std::make_shared<twa::ui::Strip>();

    made->children().add(std::make_shared<talcite::ui::Span>(std::move(what)));

    return made;
}

}

TRIAL("Biurko: dolne dzieci biorą swoją wysokość pierwsze, górne dostaje resztę") {
    talcite::ui::Root top;

    const auto desk = std::make_shared<twa::ui::BottomColumn>();

    const auto above = row("góra");
    const auto middle = row("stan");
    const auto below = row("klawisze");

    desk->children().add(above);
    desk->children().add(middle);
    desk->children().add(below);

    top.children().add(desk);

    const View made = top.render({{0, 0}, {40, 10}});

    // Dwa dolne paski biorą po wierszu, licząc od dołu; górny dostaje osiem, choć chce jednego —
    // reszta należy do niego z urzędu, bo to on jest treścią. Prostokąty porównujemy po liczbach,
    // a nie w całości, żeby niezgodność dało się przeczytać z komunikatu.
    same(above->area().at.y, 0);
    same(above->area().size.high, 8);
    same(middle->area().at.y, 8);
    same(middle->area().size.high, 1);
    same(below->area().at.y, 9);
    same(below->area().size.high, 1);

    same(read(made, 0), std::string{"góra"});
    same(read(made, 8), std::string{"stan"});
    same(read(made, 9), std::string{"klawisze"});
}

// Terminal ściśnięty do dwóch wierszy: dolne życzenia są większe niż cały pokój. Bez przycięcia
// górny potomek dostałby **ujemną** wysokość, a dolny stanąłby wyżej, niż zaczyna się biurko —
// czyli poza swoim prostokątem.
TRIAL("Biurko: dolne nie zjadają więcej, niż jest, a górne dostaje zero zamiast ujemności") {
    talcite::ui::Root top;

    const auto desk = std::make_shared<twa::ui::BottomColumn>();

    const auto above = row("góra");
    const auto tall = std::make_shared<Tall>();

    tall->children().add(std::make_shared<talcite::ui::Span>("nisko"));

    desk->children().add(above);
    desk->children().add(tall);

    top.children().add(desk);

    const View made = top.render({{0, 0}, {40, 2}});

    same(tall->area().at.y, 0);
    same(tall->area().size.high, 2);
    same(above->area().size.high, 0);

    same(read(made, 0), std::string{"nisko"});
    same(read(made, 1), std::string{""});
}

TRIAL("Pasek: zawsze jeden wiersz, także pod pustym napisem") {
    const auto empty = row("");
    const auto full = row("coś");

    same(empty->wants({40, 5}), (Size{40, 1}));
    same(full->wants({40, 5}), (Size{40, 1}));

    // W pokoju bez wierszy nie ma czego brać.
    same(empty->wants({40, 0}), (Size{40, 0}));
}

TRIAL("Biurko bierze dowolną liczbę dzieci, pasek jedno") {
    const auto desk = std::make_shared<twa::ui::BottomColumn>();

    for (int which = 0; which < 5; ++which) desk->children().add(row("wiersz"));

    same(desk->children().many(), std::size_t{5});

    const auto one = std::make_shared<twa::ui::Strip>();

    one->children().add(std::make_shared<talcite::ui::Span>("pierwszy"));

    threw(one->children().add(std::make_shared<talcite::ui::Span>("drugi")));
}
