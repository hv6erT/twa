#include "twa/roster.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/list.hpp"
#include "talcite/root.hpp"
#include "talcite/modals.hpp"
#include "talcite/snapshot.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

using talcite::Snapshot;
using twa::ui::Roster;

namespace {

// The dialog lives in the modal layer above the root, as in the program; otherwise it has no focus
// and no keys.
struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<Roster> window;

    // Opens a screen list with the titles and the shown screen, rendering once before and once after.
    Stage(std::vector<std::string> titles, std::size_t shown)
        : window(std::make_shared<Roster>(std::move(titles), shown)) {
        children().add(modals);
        (void)render({{0, 0}, {80, 24}});
        modals->open(window);
        (void)render({{0, 0}, {80, 24}});
    }
};

// The first list found under the node, depth first, or null when there is none.
talcite::ui::List* listed(talcite::ui::Node& under) {
    if (auto* one = dynamic_cast<talcite::ui::List*>(&under)) return one;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::List* found = listed(*under.children()[at])) return found;

    return nullptr;
}

}

// The dialog gets only the titles and the number of the shown screen; the cursor stands on it, so
// Enter without moving changes nothing. The choice is a row number: the dialog knows no screens.
TRIAL("Screen list: titles, cursor on the shown screen, Enter returns its number") {
    Stage stage{{"Panels", "Edit: /tmp/plik.txt", "View: /tmp/obraz.png"}, 1};

    const Snapshot made = stage.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(made, "Screens"));
    OUGHT(anywhere(made, "Panels"));
    OUGHT(anywhere(made, "Edit: /tmp/plik.txt"));
    OUGHT(anywhere(made, "View: /tmp/obraz.png"));
    OUGHT(!stage.window->which().has_value());

    OUGHT(pressed(stage, talcite::ui::Code::enter));

    OUGHT(stage.window->which().has_value());
    SAME(*stage.window->which(), std::size_t{1});
    OUGHT(stage.modals->current() == nullptr);
}

// The cursor moves along the list, and Enter returns the row it stopped on.
TRIAL("Screen list: an arrow moves the choice") {
    Stage stage{{"Panels", "Edit: a", "View: b"}, 0};

    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(pressed(stage, talcite::ui::Code::down));
    OUGHT(pressed(stage, talcite::ui::Code::enter));

    SAME(*stage.window->which(), std::size_t{2});
}

// Esc closes the dialog and chooses nothing.
TRIAL("Screen list: Esc chooses nothing") {
    Stage stage{{"Panels", "Edit: a"}, 0};

    OUGHT(pressed(stage, talcite::ui::Code::escape));

    OUGHT(!stage.window->which().has_value());
    OUGHT(stage.modals->current() == nullptr);
}

// A single screen is still a list: it shows one row, and the row can be chosen.
TRIAL("Screen list: panels alone make one row") {
    Stage stage{{"Panels"}, 0};

    OUGHT(anywhere(stage.render({{0, 0}, {80, 24}}), "Panels"));
    OUGHT(listed(*stage.window) != nullptr);
    SAME(listed(*stage.window)->children().many(), std::size_t{1});

    OUGHT(pressed(stage, talcite::ui::Code::enter));

    SAME(*stage.window->which(), std::size_t{0});
}
