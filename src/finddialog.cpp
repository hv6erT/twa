#include "twa/finddialog.hpp"

#include <memory>
#include <string>
#include <utility>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/grid.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"

namespace twa::ui {

// The search and replace window, as in mcedit: a pattern field, a second field when replacing, and
// below them the switches (case, regular expression, whole words; Backwards when searching, Replace
// all when replacing), OK and Cancel. The window does not search. It hands back what the user typed
// (`Sought`) and the screen searches the editor; the window knows the editor no more than the card
// knows the shelf. The values come from outside (`given`) because the screen remembers the last
// search: a second F7 starts from what was there, and Shift+F7 repeats without the window.
//
// Enter in a field is OK (the default button), Esc is Cancel, as in every window of ours.

struct FindDialog::Held {
    Mode mode = Mode::find;
    bool changed = false;

    std::shared_ptr<talcite::ui::Field> what;
    std::shared_ptr<talcite::ui::Field> with;
    std::shared_ptr<talcite::ui::Tick> cased;
    std::shared_ptr<talcite::ui::Tick> regex;
    std::shared_ptr<talcite::ui::Tick> whole;
    std::shared_ptr<talcite::ui::Tick> backwards;
    std::shared_ptr<talcite::ui::Tick> all;
};

namespace {

constexpr int lettering = 40;

}

// Builds the window for finding or for replacing, filled with the last search.
FindDialog::FindDialog(Mode mode, Sought given)
    : Hooked<talcite::ui::Form>(Lang::instance().get("search", mode == Mode::replace ? "replace" : "title")),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    const bool replacing = mode == Mode::replace;

    kept_->mode = mode;

    kept_->what = std::make_shared<talcite::ui::Field>(lettering, given.what);
    kept_->cased = std::make_shared<talcite::ui::Tick>(said.get("search", "cased"), given.how.cased);
    kept_->regex = std::make_shared<talcite::ui::Tick>(said.get("search", "regex"), given.how.regex);
    kept_->whole = std::make_shared<talcite::ui::Tick>(said.get("search", "whole"), given.how.whole);

    if (replacing) {
        kept_->with = std::make_shared<talcite::ui::Field>(lettering, given.with);
        kept_->all = std::make_shared<talcite::ui::Tick>(said.get("search", "all"), given.all);
    } else {
        kept_->backwards = std::make_shared<talcite::ui::Tick>(said.get("search", "backwards"), given.backwards);
    }

    // The body: label, field, [label, field], a gap, the switches. The width comes from the field and
    // the height from the body; the window is short and fixed. The frame, the buttons, Cancel and Esc
    // come from `Form` with `okayed`.
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("search", "what")));
    body()->children().add(kept_->what);

    if (replacing) {
        body()->children().add(std::make_shared<talcite::ui::Span>(said.get("search", "with")));
        body()->children().add(kept_->with);
    }

    body()->children().add(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}));
    body()->children().add(kept_->cased);
    body()->children().add(kept_->regex);
    body()->children().add(kept_->whole);
    body()->children().add(replacing ? kept_->all : kept_->backwards);

    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));
    keep(helpful(*this, "editor"));

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        kept_->changed = true;
        close();

        return true;
    }));

    // Focus lands in the pattern field by itself: the overlay gives it to the window, the window to
    // the first child that takes it, and the field comes first. The user opened the window to type,
    // not to click; Enter in either field presses OK, as in every window with a field (`okayed`).
}

FindDialog::~FindDialog() = default;

// Whether the window was opened for finding or for replacing.
FindDialog::Mode FindDialog::mode() const { return kept_->mode; }

// What the user set in the window; the fields of the other mode stay empty or false.
Sought FindDialog::value() const {
    Sought made;

    made.what = kept_->what->text();
    made.with = kept_->with ? kept_->with->text() : std::string{};
    made.how.cased = kept_->cased->ticked();
    made.how.regex = kept_->regex->ticked();
    made.how.whole = kept_->whole->ticked();
    made.backwards = kept_->backwards && kept_->backwards->ticked();
    made.all = kept_->all && kept_->all->ticked();

    return made;
}

// Whether the window was closed with OK.
bool FindDialog::changed() const { return kept_->changed; }

}
