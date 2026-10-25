#include "prompts.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/skin.hpp"
#include "talcite/span.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"
#include "text.hpp"

// The small windows that ask for one thing: a text (`Prompt`), a place with a history
// (`Destination`), a pattern with its switches (`Pattern`), consent to tidy without the plan
// (`Unshown`), and a field with a word inside it while it is empty (`Prompted`).
namespace twa::ui {

// A window with a single field: F7 (directory name), F5 and F6 (destination), go to line, open a
// file, questions of the user menu. Enter in the field means OK. As in Midnight Commander, an empty
// text is no answer: the window closes and `changed()` stays false.
Prompt::Prompt(std::string title, const std::string& prompt, const std::string& given)
    : Hooked<talcite::ui::Form>(std::move(title)), field_(std::make_shared<talcite::ui::Field>(50, given)) {
    Okayed buttons = okayed(*this, Lang::instance());

    keep(std::move(buttons.heard));

    body()->children().add(std::make_shared<talcite::ui::Span>(prompt));
    body()->children().add(field_);

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        value_ = field_->text();
        changed_ = !value_.empty();

        close();

        return true;
    }));
}

// A sentence under the field, in the hint color and wrapped to the window: what the answer will
// lead to.
void Prompt::hinted(const std::string& text) {
    const auto hint = std::make_shared<talcite::ui::Span>(text);

    hint->role("twa.hint");
    hint->wrapped(true);
    body()->children().add(hint);
}

// The "go to" window: one field with a history, the places typed most recently under the arrow,
// newest on top, like the field histories of Midnight Commander. The field starts with the active
// panel's directory so it can be corrected instead of typed anew. The answer is text; the screen
// turns it into a path, because only the screen knows what a relative path is relative to.
Destination::Destination(std::string title, const std::string& prompt, const std::string& given,
                         const std::vector<std::filesystem::path>& history)
    : Hooked<talcite::ui::Form>(std::move(title)), field_(std::make_shared<talcite::ui::HistoryField>(50, given)) {
    for (const std::filesystem::path& one : history) field_->options().add(talcite::fs::to_string(one));

    Okayed buttons = okayed(*this, Lang::instance());

    keep(std::move(buttons.heard));

    body()->children().add(std::make_shared<talcite::ui::Span>(prompt));
    body()->children().add(field_);

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        value_ = field_->text();
        changed_ = !value_.empty();

        close();

        return true;
    }));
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
    body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    body()->children().add(never_);

    // Labels and hot keys come from the alone section; Cancel comes from the shared dialog
    // section. Carry out is the primary button, so Enter presses it.
    const auto button = [this, &said](const char* section, const char* key) {
        const auto made = buttons().add(said.get(section, key, "text"));

        std::size_t at = 0;

        if (const std::string& letter = said.get(section, key, "key"); !letter.empty())
            made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

        return made;
    };

    const auto run = button("alone", "run");
    const auto show = button("alone", "show");
    const auto cancel = button("dialog", "cancel");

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
