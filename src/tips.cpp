#include "tips.hpp"

#include <optional>
#include <string>
#include <string_view>

#include "twa/lang.hpp"
#include "sights.hpp"
#include "strokes.hpp"

// The tip after an action, the same on every screen: what was done, in the words of the Shortcuts
// page (settings.shortcuts.<screen>.<action>), and the first key it lies under in the settings, as
// the key bar and the menus show it: "Copy · F5". A switch says how it left things
// (tips.<screen>.<action>.on and .off: "Hidden files: shown · Alt+."), since its name alone does
// not tell on from off; an action without a key says only what was done. Each screen puts the tip
// where it speaks: the panels in the hint line, the editor and the viewer in the status line, for
// the same while on every screen (`tip_lasting`, five seconds).
namespace twa::ui {

// Whether the tips are wanted (`appearance.tips`); a screen without settings shows them, as the
// default does.
bool tipping(const Store* settings) { return settings == nullptr || settings->get<bool>("appearance", "tips"); }

// The tip after an action of a screen, with the state a switch left behind (`on`) when it is one.
template <typename Action>
std::string tip_of(const Keys<Action>& keys, Action act, std::optional<bool> on) {
    const Lang& said = Lang::instance();
    const std::string_view screen = Keys<Action>::branch();
    const std::string_view name = Keys<Action>::name(act);

    std::string made = said.get("settings", "shortcuts", screen, name);

    if (on.has_value()) made = filled(said.get("tips", "state"), {made, said.get("tips", screen, name, *on ? "on" : "off")});

    if (const std::string key = keys.shown(act); !key.empty()) made = filled(said.get("tips", "taught"), {made, key});

    return made;
}

template std::string tip_of(const Keys<Act>& keys, Act act, std::optional<bool> on);
template std::string tip_of(const Keys<Deed>& keys, Deed act, std::optional<bool> on);
template std::string tip_of(const Keys<Sight>& keys, Sight act, std::optional<bool> on);

}
