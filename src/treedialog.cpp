#include "twa/treedialog.hpp"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <utility>

#include "talcite/button.hpp"
#include "talcite/event.hpp"
#include "talcite/inset.hpp"
#include "talcite/row.hpp"
#include "twa/lang.hpp"

#include "dialogs.hpp"

// Command > Directory tree, as in Midnight Commander: the directory tree in a window of its own
// over the panels. Enter on a folder sends the active panel there and closes the window (the screen
// does that, `FolderEvent`); Esc, F10 and the Close button at the right end of the status line
// close it without going anywhere. The button has no letter: a letter typed in the tree must never
// close the window, whether it goes to the search or not. The tree's other keys work as in the tree
// beside a panel.
//
// The same window chooses a place for the Browse... button of F5, F6 and Go to (`choosing`): Enter,
// a double click or Choose takes the folder under the cursor (`chosen`) and closes the window,
// Back, Esc and F10 close it with nothing chosen; the caller learns the answer from the closing.
// The tree there only chooses: its copying, moving and deleting do nothing, while a new folder, a
// rescan and the search work as anywhere. With a tree that chooses a program (`TreeView::filing`,
// for Browse... beside the field of a program) the answer is a program: Enter, a double click or
// Choose on a folder goes into it, on a program takes it (`FileEvent`).
namespace twa::ui {

namespace {

// Buttons for the right end of the tree's status line, one cell from the frame, without letters.
std::shared_ptr<talcite::ui::Node> spaced(const std::shared_ptr<talcite::ui::Node>& buttons) {
    const auto made = std::make_shared<talcite::ui::Inset>(1);

    made->children().add(buttons);

    return made;
}

}

// A window around the tree, with its Close button in the tree's status line.
TreeDialog::TreeDialog(std::shared_ptr<TreeView> view) : view_(std::move(view)) {
    keep(helpful(*this, "tree"));
    const auto closing = std::make_shared<talcite::ui::Button>(Lang::instance().get("tree", "close"));

    keep(closing->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        close();

        return true;
    }));

    // One cell from the frame, as the folder's path keeps one from the left side.
    view_->aside(spaced(closing));

    children().add(view_);
}

// A window choosing a place for what keeps `rest` after it: Choose and Back in the status line, the
// tree saying where the place leads. Choose is the primary button, though Enter in the tree chooses
// by itself (`FolderEvent`). For a tree choosing a program, Choose is Enter in the tree, and the
// program it announces is the answer.
TreeDialog::TreeDialog(std::shared_ptr<TreeView> view, std::filesystem::path rest) : view_(std::move(view)), choosing_(true) {
    keep(helpful(*this, "tree"));
    const Lang& said = Lang::instance();

    const auto pick = std::make_shared<talcite::ui::Button>(said.get("tree", "pick"));
    const auto back = std::make_shared<talcite::ui::Button>(said.get("tree", "back"));

    pick->primary(true);

    keep(pick->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        if (view_->filing()) view_->open();
        else choose(view_->selected());

        return true;
    }));

    keep(back->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        close();

        return true;
    }));

    keep(view_->on<FolderEvent>([this](FolderEvent& what) {
        choose(what.folder());

        return true;
    }));

    keep(view_->on<FileEvent>([this](FileEvent& what) {
        choose(what.file());

        return true;
    }));

    // Copying, moving and deleting from here would start a deed in the middle of choosing a place.
    keep(view_->on<TreeEvent>([](TreeEvent& what) {
        return what.act() == Twig::copy || what.act() == Twig::move || what.act() == Twig::erase;
    }));

    const auto both = std::make_shared<talcite::ui::Row>(1);

    both->children().add(pick);
    both->children().add(back);

    if (!view_->filing()) view_->aimed(std::move(rest));

    view_->aside(spaced(both));

    children().add(view_);
}

// The folder (or the program) is the answer, and the window closes.
void TreeDialog::choose(std::filesystem::path folder) {
    if (folder.empty()) return;

    const auto kept = shared_from_this();

    chosen_ = std::move(folder);

    close();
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
