#include "twa/roster.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/list.hpp"
#include "talcite/root.hpp"
#include "talcite/modals.hpp"
#include "talcite/view.hpp"

#include "proving.hpp"
#include "stage.hpp"

using talcite::View;
using twa::ui::Roster;

namespace {

// Okno żyje w zasłonach nad korzeniem, jak w programie — inaczej nie ma ogniska ani klawiszy.
struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<Roster> window;

    Stage(std::vector<std::string> titles, std::size_t shown)
        : window(std::make_shared<Roster>(std::move(titles), shown)) {
        children().add(modals);
        (void)render({{0, 0}, {80, 24}});
        modals->open(window);
        (void)render({{0, 0}, {80, 24}});
    }
};

talcite::ui::List* listed(talcite::ui::Node& under) {
    if (auto* one = dynamic_cast<talcite::ui::List*>(&under)) return one;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::List* found = listed(*under.children()[at])) return found;

    return nullptr;
}

}

// Okno dostaje same napisy i numer pokazanego; kursor stoi na nim, więc Enter bez ruchu niczego
// nie zmienia. Wybór to numer wiersza — okno nie zna ekranów.
TRIAL("Lista ekranów: napisy, kursor na pokazanym, Enter oddaje numer") {
    Stage stage{{"Panels", "Edit: /tmp/plik.txt", "View: /tmp/obraz.png"}, 1};

    const View made = stage.render({{0, 0}, {80, 24}});

    ought(anywhere(made, "Screens"));
    ought(anywhere(made, "Panels"));
    ought(anywhere(made, "Edit: /tmp/plik.txt"));
    ought(anywhere(made, "View: /tmp/obraz.png"));
    ought(!stage.window->which().has_value());

    ought(pressed(stage, talcite::ui::Code::enter));

    ought(stage.window->which().has_value());
    same(*stage.window->which(), std::size_t{1});
    ought(stage.modals->current() == nullptr);
}

// Kursor chodzi po liście, a Enter oddaje ten wiersz, na którym stanął.
TRIAL("Lista ekranów: strzałka przestawia wybór") {
    Stage stage{{"Panels", "Edit: a", "View: b"}, 0};

    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::down));
    ought(pressed(stage, talcite::ui::Code::enter));

    same(*stage.window->which(), std::size_t{2});
}

// Esc zamyka i nie wybiera niczego.
TRIAL("Lista ekranów: Esc nie wybiera") {
    Stage stage{{"Panels", "Edit: a"}, 0};

    ought(pressed(stage, talcite::ui::Code::escape));

    ought(!stage.window->which().has_value());
    ought(stage.modals->current() == nullptr);
}

// Jeden ekran to też lista: pokazuje jeden wiersz i daje się wybrać.
TRIAL("Lista ekranów: same panele to jeden wiersz") {
    Stage stage{{"Panels"}, 0};

    ought(anywhere(stage.render({{0, 0}, {80, 24}}), "Panels"));
    ought(listed(*stage.window) != nullptr);
    same(listed(*stage.window)->children().many(), std::size_t{1});

    ought(pressed(stage, talcite::ui::Code::enter));

    same(*stage.window->which(), std::size_t{0});
}
