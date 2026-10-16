#include "shelves.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/fs.hpp"
#include "talcite/listitem.hpp"
#include "talcite/row.hpp"
#include "talcite/skin.hpp"
#include "talcite/span.hpp"
#include "twa/lang.hpp"
#include "libraries.hpp"
#include "text.hpp"

// The Libraries page of the options window: a table, not fields. Each library is a row of a list,
// in the grid of the settings: its realm and layout, then its root cut from the start, so the end
// of the path, the part that tells libraries apart, stays in view. One row of buttons stands under
// the table: Add..., and Edit... and Forget for the row at the cursor; Enter on a row is Edit...
// too. Forget removes the entry from the draft, which OK saves and Cancel discards, like any other
// setting: the page is a `Knob`, and the window walks it with the same loop as the fields.
//
// Add... and Edit... go through the Library settings window, which only the screen has. So the page
// raises a `ShelfEvent` with the root (empty means the directory of the active panel), and the
// options window, which listens for it, remembers the root and closes as after OK; the screen
// applies the draft and only then opens the library window. Like every `Knob`, the page holds no
// store; it is handed one for the duration of each call.
namespace twa::ui {

namespace {

// A library in the table: what it holds and how it is laid out, then its root, cut from the start
// to the room the row has.
class ShelfRow final : public talcite::ui::ListItem {
public:
    // The row of a library: its realm and layout in words (`kind`) and its root.
    ShelfRow(std::string kind, std::string root) : talcite::ui::ListItem(std::string{}), kind_(std::move(kind)), root_(std::move(root)) {}

protected:
    // The words of the row for the width it got, then the row as any row of a list.
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override {
        const int room = given.wide - talcite::measured(kind_).wide - 2;

        text(kind_ + "  " + cut_before(root_, room, skin().glyph("talcite.elide")));

        return talcite::ui::ListItem::paint(given, seen);
    }

private:
    std::string kind_;
    std::string root_;
};

}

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

// The library at the cursor of the table, if there is one.
std::optional<std::size_t> Shelves::current() const {
    if (!table_ || draft_.empty()) return std::nullopt;

    const std::optional<std::size_t> at = table_->which();

    return at.has_value() && *at < draft_.size() ? at : std::nullopt;
}

// Asks the screen for the library window on the library at the cursor.
void Shelves::edited() {
    const std::optional<std::size_t> at = current();

    if (!at.has_value()) return;

    ShelfEvent asked{draft_[*at].root};

    (void)trigger(asked);
}

// Rebuilds the table and the buttons from the draft, the cursor near where it stood. The page keeps
// the hooks of the table and the buttons until the next build.
void Shelves::listed() {
    const Lang& said = Lang::instance();

    // The cursor stays at its row, or at the last one when that row was the last and is gone.
    const std::optional<std::size_t> was = table_ ? table_->which() : std::nullopt;

    rows_->children().clear();
    row_hooks_.clear();
    table_.reset();

    // The table stands where the labels of the settings begin, past their margin.
    const auto margined = std::make_shared<talcite::ui::Row>();

    margined->children().add(std::make_shared<talcite::ui::Box>(talcite::ui::Size{1, 1}));

    if (draft_.empty()) {
        const auto none = std::make_shared<talcite::ui::Span>(said.get("settings", "none"));

        none->role("twa.hint");
        margined->children().add(none);
    } else {
        table_ = std::make_shared<talcite::ui::List>(settings_wide - 1, static_cast<int>(draft_.size()));

        // The kinds are padded to the widest of them, so the roots stand in one column.
        std::vector<std::string> kinds;
        int widest = 0;

        for (const shelf::Library& one : draft_) {
            kinds.push_back(said.get("realm", std::string{shelf::name_of(one.realm)}) + " · " +
                            said.get("layout", std::string{shelf::convention(one.layout).name}));
            widest = std::max(widest, talcite::measured(kinds.back()).wide);
        }

        for (std::size_t at = 0; at < draft_.size(); ++at) {
            std::string kind = kinds[at];

            for (int wide = talcite::measured(kind).wide; wide < widest; ++wide) kind += ' ';

            table_->children().add(std::make_shared<ShelfRow>(std::move(kind), talcite::fs::to_string(draft_[at].root)));
        }

        table_->which(std::min(was.value_or(0), draft_.size() - 1));

        row_hooks_.push_back(table_->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            edited();

            return true;
        }));

        margined->children().add(table_);
    }

    rows_->children().add(margined);

    const auto add = std::make_shared<talcite::ui::Button>(said.get("settings", "libraries", "add"));
    const auto edit = std::make_shared<talcite::ui::Button>(said.get("settings", "libraries", "edit"));
    const auto forget = std::make_shared<talcite::ui::Button>(said.get("settings", "libraries", "forget"));

    edit->enabled(!draft_.empty());
    forget->enabled(!draft_.empty());

    row_hooks_.push_back(add->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        ShelfEvent asked{{}};

        (void)trigger(asked);

        return true;
    }));

    row_hooks_.push_back(edit->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        edited();

        return true;
    }));

    row_hooks_.push_back(forget->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        if (const std::optional<std::size_t> at = current())
            draft_.erase(draft_.begin() + static_cast<std::ptrdiff_t>(*at));

        listed();

        return true;
    }));

    // The buttons sit in a row past the margin, a cell apart: a column would give each the full
    // width of the page, while a button should be as wide as its label.
    const auto buttons = std::make_shared<talcite::ui::Row>();

    for (const auto& one : {add, edit, forget}) {
        buttons->children().add(std::make_shared<talcite::ui::Box>(talcite::ui::Size{1, 1}));
        buttons->children().add(one);
    }

    rows_->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    rows_->children().add(buttons);
}

}
