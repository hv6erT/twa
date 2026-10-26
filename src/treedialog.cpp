#include "twa/treedialog.hpp"

#include <algorithm>
#include <memory>
#include <utility>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/inset.hpp"
#include "twa/lang.hpp"

// Command > Directory tree, as in Midnight Commander: the directory tree in a window of its own
// over the panels. Enter on a folder sends the active panel there and closes the window (the screen
// does that, `FolderEvent`); Esc, F10 and the Close button at the right end of the status line
// close it without going anywhere. The button has no letter: a letter typed in the tree must never
// close the window, whether it goes to the search or not. The tree's other keys work as in the tree
// beside a panel.
namespace twa::ui {

// A window around the tree, with its Close button in the tree's status line.
TreeDialog::TreeDialog(std::shared_ptr<TreeView> view) : view_(std::move(view)) {
    const auto closing = std::make_shared<talcite::ui::Button>(Lang::instance().get("tree", "close"));

    keep(closing->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        close();

        return true;
    }));

    // One cell from the frame, as the folder's path keeps one from the left side.
    const auto spaced = std::make_shared<talcite::ui::Inset>(1);

    spaced->children().add(closing);

    view_->aside(spaced);

    children().add(view_);
}

// Three quarters of the screen each way, in the middle, at least the whole screen when that is
// smaller than ten lines by thirty columns.
talcite::ui::Area TreeDialog::seat(talcite::ui::Size given) const {
    const int wide = std::min(given.wide, std::max(given.wide * 3 / 4, 30));
    const int high = std::min(given.high, std::max(given.high * 3 / 4, 10));

    return {{(given.wide - wide) / 2, (given.high - high) / 2}, {wide, high}};
}

// F10 and Esc close the window. Both come here only when the tree did not take them, so Esc during
// a search ends the search first (the tree takes it), as in Midnight Commander, and the next one
// closes the window.
bool TreeDialog::handle(talcite::ui::KeyEvent& what) {
    const talcite::ui::Code code = what.key().code();

    if ((code == talcite::ui::Code::f10 || code == talcite::ui::Code::escape) && !what.mods().ctrl && !what.mods().alt && !what.mods().shift) {
        close();

        return true;
    }

    return Dialog::handle(what);
}

}
