#include "twa/treedialog.hpp"

#include <algorithm>
#include <memory>
#include <utility>

// Command > Directory tree, as in Midnight Commander: the directory tree in a window of its own
// over the panels. Enter on a folder sends the active panel there and closes the window (the
// screen does that, `FolderEvent`); Esc and F10 close it without going anywhere. The tree's other
// keys work as in the tree beside a panel.
namespace twa::ui {

// A window around the tree.
TreeDialog::TreeDialog(std::shared_ptr<TreeView> view) : view_(std::move(view)) { children().add(view_); }

// Three quarters of the screen each way, in the middle, at least the whole screen when that is
// smaller than ten lines by thirty columns.
talcite::ui::Area TreeDialog::seat(talcite::ui::Size given) const {
    const int wide = std::min(given.wide, std::max(given.wide * 3 / 4, 30));
    const int high = std::min(given.high, std::max(given.high * 3 / 4, 10));

    return {{(given.wide - wide) / 2, (given.high - high) / 2}, {wide, high}};
}

// F10 closes the window, as Esc does.
bool TreeDialog::handle(talcite::ui::KeyEvent& what) {
    if (what.key().code() == talcite::ui::Code::f10 && !what.mods().ctrl && !what.mods().alt && !what.mods().shift) {
        close();

        return true;
    }

    return Dialog::handle(what);
}

}
