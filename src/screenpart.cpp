#include "screenpart.hpp"

namespace twa {

// The name of `one` as the screen says it: the last part, or the whole path for a root.
std::string shown_name(const tal::Path& one) { return one.name().empty() ? one.text() : std::string{one.name()}; }

// Opens `window` over the screen (`WindowWanted`, which the screen hears); whether it opened, which
// it does not when the screen lies in no layers.
bool ScreenPart::open_window(std::shared_ptr<tal::Window> window) const {
    WindowWanted wanted{std::move(window)};

    bell_.ring(wanted);

    return wanted.opened;
}

// The folder card shown in the active pane, or none.
FolderCard* ScreenPart::folder_card() const {
    Pane* pane = workspace_.active();

    return pane == nullptr ? nullptr : dynamic_cast<FolderCard*>(pane->card());
}

// The tree shown in the active pane, or none.
TreeCard* ScreenPart::tree_card() const {
    Pane* pane = workspace_.active();

    return pane == nullptr ? nullptr : dynamic_cast<TreeCard*>(pane->card());
}

}
