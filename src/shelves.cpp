#include "shelves.hpp"

#include <string>

#include "talcite/button.hpp"
#include "talcite/fs.hpp"
#include "talcite/row.hpp"
#include "talcite/span.hpp"
#include "twa/lang.hpp"
#include "libraries.hpp"

// The Libraries page of the options window: a list, not fields. Each library takes two rows: the
// root on its own row, because paths are long, and below it Edit..., Forget and the realm with the
// layout, since a button cut off by the path would be unusable. Add... comes last. Forget removes
// the entry from the draft, which OK saves and Cancel discards, like any other setting: the page is
// a `Knob`, and the window walks it with the same loop as the fields.
//
// Add... and Edit... go through the Library settings window, which only the screen has. So the page
// raises a `ShelfEvent` with the root (empty means the directory of the active panel), and the
// options window, which listens for it, remembers the root and closes as after OK; the screen
// applies the draft and only then opens the library window. Like every `Knob`, the page holds no
// store; it is handed one for the duration of each call.
namespace twa::ui {

// The page starts with the libraries currently in the settings.
Shelves::Shelves(const Settings& from) : draft_(libraries(from)), rows_(std::make_shared<talcite::ui::Column>()) {
    children().add(rows_);

    listed();
}

// Writes the draft list of libraries into the settings.
void Shelves::apply(Settings& into) const { set_libraries(into, draft_); }

// Throws the draft away and lists the libraries from the settings again.
void Shelves::revert(const Settings& from) {
    draft_ = libraries(from);

    listed();
}

// Rebuilds the rows from the draft. The page keeps the hooks of their buttons until the next build.
void Shelves::listed() {
    const Lang& said = Lang::instance();

    rows_->children().clear();
    row_hooks_.clear();

    for (const shelf::Library& one : draft_) {
        const auto row = std::make_shared<talcite::ui::Row>(2);
        const auto edit = std::make_shared<talcite::ui::Button>(said.get("settings", "libraries", "edit"));
        const auto forget = std::make_shared<talcite::ui::Button>(said.get("settings", "libraries", "forget"));

        row->children().add(edit);
        row->children().add(forget);
        row->children().add(std::make_shared<talcite::ui::Span>(
            said.get("realm", std::string{shelf::name_of(one.realm)}) + " · " +
            said.get("layout", std::string{shelf::convention(one.layout).name})));

        rows_->children().add(std::make_shared<talcite::ui::Span>(talcite::fs::to_string(one.root)));
        rows_->children().add(row);

        row_hooks_.push_back(edit->on<talcite::ui::PickEvent>([this, root = one.root](talcite::ui::PickEvent&) {
            ShelfEvent asked{root};

            (void)trigger(asked);

            return true;
        }));

        row_hooks_.push_back(forget->on<talcite::ui::PickEvent>([this, root = one.root](talcite::ui::PickEvent&) {
            std::erase_if(draft_, [&root](const shelf::Library& mine) { return mine.root == root; });

            listed();

            return true;
        }));
    }

    if (draft_.empty()) rows_->children().add(std::make_shared<talcite::ui::Span>(said.get("settings", "none")));

    const auto add = std::make_shared<talcite::ui::Button>(said.get("settings", "libraries", "add"));

    row_hooks_.push_back(add->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        ShelfEvent asked{{}};

        (void)trigger(asked);

        return true;
    }));

    // The button sits in a row, like the buttons of the entries: a column would give it the full
    // width of the page, while a button should be as wide as its label.
    const auto adding = std::make_shared<talcite::ui::Row>();

    adding->children().add(add);

    rows_->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    rows_->children().add(adding);
}

}
