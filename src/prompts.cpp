#include "prompts.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/grid.hpp"
#include "talcite/row.hpp"
#include "talcite/skin.hpp"
#include "talcite/span.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"
#include "text.hpp"

// The small windows that ask for one thing: a text (`Prompt`), a place with a history
// (`Destination`), a pattern with its switches (`Pattern`), consent to tidy without the plan
// (`Unshown`), and a field with a word inside it while it is empty (`Prompted`).
namespace twa::ui {

namespace {

// A field that holds a place, with the Browse... button beside it in one row: the field gives up
// the width of the button and the gap, so the window keeps its width.
std::shared_ptr<talcite::ui::Row> beside(const std::shared_ptr<talcite::ui::Field>& field, const std::shared_ptr<talcite::ui::Button>& browse) {
    const auto made = std::make_shared<talcite::ui::Row>(1);

    field->wide(std::max(field->wide() - browse->wants({field->wide(), 1}).wide - 1, 10));

    made->children().add(field);
    made->children().add(browse);

    return made;
}

}

// A window with a single field: F7 (directory name), F5 and F6 (destination), go to line, open a
// file, questions of the user menu. Enter in the field means OK. As in Midnight Commander, an empty
// text is no answer: the window closes and `changed()` stays false. A window `browsing` a place
// (F5 and F6) has the Browse... button beside the field, which announces `BrowseEvent` with what
// the field holds; the screen chooses the place in the tree and answers with `browsed`. Under the
// field stands the hint, empty until the screen has something to say (`hinted`).
Prompt::Prompt(std::string title, const std::string& prompt, const std::string& given, bool browsing)
    : Hooked<talcite::ui::Form>(std::move(title)), field_(std::make_shared<talcite::ui::Field>(50, given)),
      hint_(std::make_shared<talcite::ui::Span>(std::string{})) {
    const Lang& said = Lang::instance();
    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    body()->children().add(std::make_shared<talcite::ui::Span>(prompt));

    if (browsing) {
        const std::shared_ptr<talcite::ui::Button> browse = keyed(said, "dialog", "browse");

        body()->children().add(beside(field_, browse));

        keep(browse->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            (void)trigger(BrowseEvent{field_->text()});

            return true;
        }));
    } else {
        body()->children().add(field_);
    }

    hint_->role("twa.hint");
    hint_->wrapped(true);
    body()->children().add(hint_);

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        value_ = field_->text();
        changed_ = !value_.empty();

        close();

        return true;
    }));
}

// The sentence under the field, in the hint color and wrapped to the window: what the answer will
// lead to. An empty one takes no room.
void Prompt::hinted(const std::string& text) { hint_->text(text); }

// Back from the tree: the place chosen goes into the field, the cursor at its end, and the field
// takes the focus back from the button also when nothing was chosen, so that Enter after Esc in the
// tree is OK, not Browse... again.
void Prompt::browsed(const std::optional<std::string>& place) {
    if (place) field_->text(*place);

    field_->focus();
}

// The "go to" window: one field with a history, the places typed most recently under the arrow,
// newest on top, like the field histories of Midnight Commander. The field starts with the active
// panel's directory so it can be corrected instead of typed anew. The answer is text; the screen
// turns it into a path, because only the screen knows what a relative path is relative to.
// Browsing, the window has the Browse... button beside the field, as F5 and F6 have (`Prompt`).
Destination::Destination(std::string title, const std::string& prompt, const std::string& given,
                         const std::vector<std::filesystem::path>& history, bool browsing)
    : Hooked<talcite::ui::Form>(std::move(title)), field_(std::make_shared<talcite::ui::HistoryField>(50, given)) {
    for (const std::filesystem::path& one : history) field_->options().add(talcite::fs::to_string(one));

    const Lang& said = Lang::instance();
    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    body()->children().add(std::make_shared<talcite::ui::Span>(prompt));

    if (browsing) {
        const std::shared_ptr<talcite::ui::Button> browse = keyed(said, "dialog", "browse");

        body()->children().add(beside(field_, browse));

        keep(browse->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            (void)trigger(BrowseEvent{field_->text()});

            return true;
        }));
    } else {
        body()->children().add(field_);
    }

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        value_ = field_->text();
        changed_ = !value_.empty();

        close();

        return true;
    }));
}

// Back from the tree: the place chosen goes into the field, and the field takes the focus back, as
// in `Prompt::browsed`.
void Destination::browsed(const std::optional<std::string>& place) {
    if (place) field_->text(*place);

    field_->focus();
}

// The pattern window. Filter, Select and Unselect in Midnight Commander are this same window: a
// field for the pattern (`*`, `?`, `[…]`) under its label, as in F5 and F7, the switches Files only
// and Case sensitive, OK and Cancel. Enter in the field means OK.
Pattern::Pattern(std::string title, const Filter& given)
    : Hooked<talcite::ui::Form>(std::move(title)), field_(std::make_shared<talcite::ui::Field>(40, given.pattern)) {
    const Lang& said = Lang::instance();
    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    only_ = ticked(said, "filter", "only", given.only);
    exact_ = ticked(said, "filter", "exact", given.exact);

    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("filter", "pattern")));
    body()->children().add(field_);
    body()->children().add(only_);
    body()->children().add(exact_);

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        value_.pattern = field_->text();
        value_.only = only_->ticked();
        value_.exact = exact_->ticked();
        changed_ = true;

        close();

        return true;
    }));
}

// The question asked before tidying up without the plan window: how many certain items will be
// carried out, the Don't ask again for this library switch, and three answers: Carry out (`true`),
// Show the plan (`false`), Cancel and Esc (empty). The window only asks; storing the consent in
// library.json and carrying the plan out belong to the screen.
Unshown::Unshown(std::string title, std::size_t many) : Hooked<talcite::ui::Form>(std::move(title)) {
    const Lang& said = Lang::instance();

    never_ = ticked(said, "alone", "never", false);

    body()->children().add(std::make_shared<talcite::ui::Span>(filled(said.get("alone", "ask"), {std::to_string(many)})));
    body()->children().add(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}));
    body()->children().add(never_);

    // Labels and hot keys come from the alone section; Cancel comes from the shared dialog
    // section. Carry out is the primary button, so Enter presses it.
    const auto run = buttoned_as(*this, "alone", "run");
    const auto show = buttoned_as(*this, "alone", "show");
    const auto cancel = buttoned_as(*this, "dialog", "cancel");

    run->primary(true);

    for (const auto& [one, given] : {std::pair{run, std::optional<bool>{true}}, std::pair{show, std::optional<bool>{false}},
                                     std::pair{cancel, std::optional<bool>{}}}) {
        keep(one->on<talcite::ui::PickEvent>([this, given](talcite::ui::PickEvent&) {
            const auto kept = shared_from_this();

            answer_ = given;

            close();

            return true;
        }));
    }

    keep(escapable(*this));
}

// Whether the user ticked Don't ask again for this library.
bool Unshown::never() const { return never_->ticked(); }

// A field with a word inside it while it is empty, such as "Find…": the word says what the field is
// for, where a label beside it would take a column. It stays while the field has the focus, past
// the cursor, which waits at the field's first cell, and goes with the first letter typed.
Prompted::Prompted(std::shared_ptr<talcite::ui::Field> field, std::string word) : field_(std::move(field)), word_(std::move(word)) {
    children().add(field_);
}

// Whether the word stands in the field: it is empty.
bool Prompted::prompting() const { return field_->text().empty(); }

// The field, and the word over it in the style of the field's suggestion while it is empty, a cell
// from its left edge, past the cursor.
talcite::View Prompted::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    talcite::View made = talcite::ui::Node::paint(given, seen);

    if (!prompting() || given.wide <= 1) return made;

    const talcite::ui::Skin& how = skin();
    const talcite::Style look = talcite::Style::merge(how.style(field_->role()), how.style(field_->role() + ".guess"));

    made.put({1 - seen.at.x, -seen.at.y}, cut_to(word_, given.wide - 1, how.glyph("talcite.elide")), look);

    return made;
}

}
