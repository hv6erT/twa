#include "dock.hpp"

#include <algorithm>

#include "talcite/root.hpp"

// The place of the terminal under the panels and the hint line, right above the command line: as
// many rows as the settings ask for (`terminal.lines`), at least three, at most half the screen,
// and none when the terminal is not to be shown (`terminal.shown`), when it is not there (no
// pseudoterminal on this system, or no session started), or when half the screen holds fewer than
// three rows. The rows are counted at every frame, not when the setting is written, so a screen
// made larger gives the terminal back the rows it was set to have.
namespace twa::ui {

// The rows the terminal takes on a screen of `screen` rows, by the settings.
int docked(const Store& settings, int screen) {
    if (!settings.get<bool>("terminal", "shown")) return 0;

    const int half = screen / 2;

    if (half < 3) return 0;

    return std::min(std::clamp(settings.get<int>("terminal", "lines"), 3, 1000), half);
}

// An empty place; the terminal comes into it as its child once its session starts.
Dock::Dock(const Store& settings) : settings_(settings) {}

// The terminal, one.
int Dock::capacity() const { return 1; }

// The whole width and the rows by the settings, counted from the height of the whole screen; nothing
// without a terminal in it.
talcite::ui::Size Dock::wants(talcite::ui::Size room) const {
    const talcite::ui::Root* const top = root();

    if (children().empty() || top == nullptr) return {};

    return {room.wide, std::min(docked(settings_, top->area().size.high), room.high)};
}

// Draws the terminal over the whole place.
talcite::View Dock::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    if (children().empty()) return made;

    const talcite::ui::Area where{{0, 0}, given};
    const talcite::ui::Area part = talcite::ui::Area::crossed(seen, where);

    made.draw(children()[0]->render(where, part - where.at), part.at - seen.at);

    return made;
}

}
