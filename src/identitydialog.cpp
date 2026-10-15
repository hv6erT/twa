#include "twa/identitydialog.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"

namespace twa::ui {

// What an item of a library is, entered by hand: the window behind Command → Recognize as... in
// the panels. It asks only for the identity, which the whole card of Describe it by hand… in the
// plan window (`CardDialog`) holds too: the title, the kind (a film or a series) in a film library
// or the artist in a music one, where the item is an album, and the year. The window does not plan.
// It hands back what was entered (`value`) and the screen makes of it a candidate by hand and plans
// the item with it, as the plan window does with the card.
//
// OK takes the entry only with a title and with a year that is a number or nothing; otherwise a
// sentence under the fields says what is wrong and the window stays. Enter in a field is OK, Esc is
// Cancel, as in every window of ours.

struct IdentityDialog::Held {
    shelf::Realm realm = shelf::Realm::film;
    bool changed = false;

    std::shared_ptr<talcite::ui::Field> title;
    std::shared_ptr<talcite::ui::Field> artist;
    std::shared_ptr<talcite::ui::Select> kind;
    std::shared_ptr<talcite::ui::Field> year;
    std::shared_ptr<talcite::ui::Span> warning;
};

namespace {

constexpr int lettering = 40;
constexpr int yearly = 6;

}

// Builds the window for the item named `name`, filled with what the item is known as.
IdentityDialog::IdentityDialog(const std::string& name, shelf::Realm realm, const shelf::Identity& given)
    : Hooked<talcite::ui::Form>(Lang::instance().get("identity", "window")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();

    kept_->realm = realm;

    // The place of the item in the library (its path from the root) in the hint color, so it is
    // clear which item the window is about.
    const auto named = std::make_shared<talcite::ui::Span>(name);

    named->role("twa.hint");

    kept_->title = std::make_shared<talcite::ui::Field>(lettering, given.title);
    kept_->year = std::make_shared<talcite::ui::Field>(yearly, given.years.from ? std::to_string(*given.years.from) : std::string{});

    body()->children().add(named);
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("identity", "title")));
    body()->children().add(kept_->title);

    if (realm == shelf::Realm::music) {
        kept_->artist = std::make_shared<talcite::ui::Field>(lettering, given.by);

        body()->children().add(std::make_shared<talcite::ui::Span>(said.get("identity", "artist")));
        body()->children().add(kept_->artist);
    } else {
        kept_->kind = std::make_shared<talcite::ui::Select>(std::vector<std::string>{said.get("kind", "movie"), said.get("kind", "series")},
                                                            given.kind == shelf::Kind::series ? 1 : 0);

        body()->children().add(std::make_shared<talcite::ui::Span>(said.get("identity", "kind")));
        body()->children().add(kept_->kind);
    }

    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("identity", "year")));
    body()->children().add(kept_->year);

    kept_->warning = std::make_shared<talcite::ui::Span>(std::string{});
    kept_->warning->role("twa.hint");
    kept_->warning->wrapped(true);

    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();
        const Lang& said = Lang::instance();

        std::string wrong;

        if (kept_->title->text().empty()) wrong = said.get("plan", "entering", "untitled");
        else if (!years_in(kept_->year->text())) wrong = said.get("candidates", "badyear");

        if (!wrong.empty()) {
            kept_->warning->text(wrong);

            if (!body()->children().contains(kept_->warning.get())) body()->children().add(kept_->warning);

            return true;
        }

        kept_->changed = true;
        close();

        return true;
    }));

    // Focus lands in the title field by itself: the window gives it to the first child that takes
    // it, and the name above is only text.
}

IdentityDialog::~IdentityDialog() = default;

// What was entered: the kind from the realm and the choice, the title, the artist of an album, and
// the year. Meaningful after OK (`changed`), which has checked the year.
shelf::Identity IdentityDialog::value() const {
    shelf::Identity made;

    made.title = kept_->title->text();

    if (kept_->realm == shelf::Realm::music) {
        made.kind = shelf::Kind::album;
        made.by = kept_->artist->text();
    } else {
        made.kind = kept_->kind->which() == std::optional<std::size_t>{1} ? shelf::Kind::series : shelf::Kind::movie;
    }

    if (const std::optional<shelf::Years> years = years_in(kept_->year->text())) made.years = *years;

    return made;
}

// Whether the window was closed with OK.
bool IdentityDialog::changed() const { return kept_->changed; }

}
