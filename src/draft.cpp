#include "twa/draft.hpp"

#include <cstddef>
#include <string>
#include <utility>

#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

// The editor, like F4 in Midnight Commander: it has the same shape as the preview, hence the shared
// `Slate`. The content takes the role `twa.editor` and the selection `twa.editor.select`, both
// carried over into the skins from Midnight Commander. The status line takes `twa.status`.
Draft::Draft(talcite::Seam<talcite::Clipboard> clipboard)
    : Draft(std::make_shared<talcite::ui::Editor>(std::move(clipboard))) {}

// Builds the editor sheet around a given editor: sets the roles of the status line and the content
// and lets Esc clear a block.
Draft::Draft(std::shared_ptr<talcite::ui::Editor> editor) : Slate(editor), editor_(std::move(editor)) {
    status()->role("twa.status");
    editor_->role("twa.editor");

    // Esc with a block clears the block, and only then; without a block Esc goes on as usual. That
    // is the behavior of the content itself. The action keys (Ctrl+U undoes and Alt+R redoes, as in
    // mcedit, Ctrl+Ins copies, Shift+Del cuts and Shift+Ins pastes; talcite has these actions but
    // binds no key to them, because that is the application's choice) are bound by the editor
    // screen from one table (`strokes.cpp`).
    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (what.key().code() == talcite::ui::Code::escape && !editor_->block().empty()) {
            editor_->block().clear();

            return true;
        }

        return false;
    }));
}

// The fulfillment after an announcement: the whole document, because the editor holds it all in
// memory. The pool reads the file, and the finished bytes come in here. For another path, or without
// an announcement, it does nothing (`expects`), as in the preview. `hold` starts the undo log afresh
// by itself, so `dirty()` is false after loading and needs no reset.
void Draft::show(std::filesystem::path where, talcite::Bytes what) {
    if (!expects(where)) return;

    editor_->hold(std::move(what));

    content(editor_);
}

// Releases the document when the sheet lets go of its content.
void Draft::emptied() { editor_->hold(talcite::Bytes{}); }

// Gives the focus to the editor once its content is in place.
void Draft::entered() { editor_->focus(); }

// The status line: the name on the left (with an asterisk when there are changes), the position on
// the right, and between them as much room as the given width leaves; the sheet passes the width
// from `paint`. The column counts in cells, not bytes, so after a tab it jumps by eight, exactly as
// it looks on screen.
//
// This state is computed, not stored: the line and column change with every key pressed, and typing
// does not scroll, so refreshing on the scroll event would miss it.
std::string Draft::says(int wide) const {
    std::string left = title();

    if (awaiting()) return left + "   " + Lang::instance().get("preview", "loading");

    if (editor_->dirty()) left += " *";

    if (editor_->busy()) left += "   " + Lang::instance().get("edit", "saving");

    // A block is being stretched: a word in the status line shows that the arrows now select.
    if (editor_->block().pending()) left += "   " + Lang::instance().get("edit", "marking");

    // The tip after an action stands between what is said of the file and the position.
    if (tipped().has_value()) left += "   " + *tipped();

    const std::string right =
        std::to_string(editor_->line() + 1) + ":" + std::to_string(editor_->column() + 1);

    const int room = wide - talcite::measured(left).wide - talcite::measured(right).wide;

    return left + std::string(room > 1 ? static_cast<std::size_t>(room) : 1, ' ') + right;
}

}
