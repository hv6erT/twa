#include "twa/librarydialog.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"

namespace twa::ui {

// The Library settings dialog: the moment a directory stops being a directory and becomes a
// library. The root is shown and cannot be changed, since the root is where the user stands. The
// realm and the layout are chosen, preset from the inspection (`shelf::inspected`), which the caller
// runs on the pool and passes in finished: the dialog must not read the disk when it opens. Next to
// each choice stands a word on where it came from ("guessed from content", "found in 12 NFO
// files", "no NFO files found"), because the user should see a guess and be able to correct it,
// rather than wonder whether the program knows anything.
//
// OK gives the library from the fields (`value`), Forget removes the entry (`forgotten`; the button
// exists only when the root is already a library), Cancel does nothing. The dialog does not write:
// like every dialog it returns a value, and the screen that holds `Settings&` updates the list in
// the settings, adding or replacing the entry of this root or removing it. The screen passes an
// existing entry in when it opens the dialog (`known`). The dialog never touches files: a
// declaration is an entry in the settings, which is why Forget is safe. NFO files are not written
// here at all; that is a separate, explicit command. A directory deep inside another library gets
// its own: nested roots are allowed, and the lookup takes the deeper one.

namespace {

// A choice from a list of names under one branch of `Lang` (`layout.jellyfin`, `realm.film`), set to
// the current one. The value comes back by its label (`unpicked`), because `Select` knows only
// strings.
std::shared_ptr<talcite::ui::Select> picked(const Lang& said, const char* branch,
                                            const std::vector<std::string>& names, const std::string& now) {
    std::vector<std::string> options;

    for (const std::string& one : names) options.push_back(said.get(branch, one));

    const auto made = std::make_shared<talcite::ui::Select>(std::move(options));

    for (const std::string& one : names)
        if (one == now) made->value(said.get(branch, one));

    return made;
}

// The name behind the chosen label; the first name if no label matches.
std::string unpicked(const Lang& said, const char* branch, const std::vector<std::string>& names,
                     const talcite::ui::Select& one) {
    for (const std::string& name : names)
        if (one.value() == said.get(branch, name)) return name;

    return names.front();
}

}

struct LibraryDialog::Held {
    std::filesystem::path root;
    bool known = false;
    bool changed = false;
    bool forgotten = false;

    std::vector<std::string> layouts;
    std::vector<std::string> realms;
    std::vector<std::string> tidies{"settings", "plan", "certain"};

    std::shared_ptr<talcite::ui::Select> realm;
    std::shared_ptr<talcite::ui::Select> layout;
    std::shared_ptr<talcite::ui::Select> tidy;
    std::shared_ptr<talcite::ui::Field> trash;
    std::shared_ptr<talcite::ui::Tick> described;
    std::shared_ptr<talcite::ui::Tick> ask;
};

// Builds the dialog for one root, from the inspection `guess` and the existing entry `known`, if
// there is one.
LibraryDialog::LibraryDialog(std::filesystem::path root, shelf::Inspection guess, std::optional<shelf::Library> known)
    : Hooked<talcite::ui::Form>(std::string{}), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();

    kept_->root = std::move(root);

    for (const shelf::Convention& one : shelf::conventions()) kept_->layouts.emplace_back(one.name);
    for (const shelf::Realm one : shelf::realms()) kept_->realms.emplace_back(shelf::name_of(one));

    // An existing entry wins over the inspection: the dialog on a library shows what the user
    // chose, not what the program would guess a second time. Without an entry the inspection
    // decides, and without an inspection it is films and `neutral`, because there is nothing to
    // guess the layout from.
    kept_->known = known.has_value();

    const shelf::Realm realm = known ? known->realm : guess.realm.value_or(shelf::Realm::film);
    const shelf::Layout layout = known ? known->layout : guess.layout.value_or(shelf::Layout::neutral);

    kept_->realm = picked(said, "realm", kept_->realms, std::string{shelf::name_of(realm)});
    kept_->layout = picked(said, "layout", kept_->layouts, std::string{shelf::convention(layout).name});
    // Tidying up: an exception to `shelf.tidy`, or "As in the options", which means no exception.
    kept_->tidy = picked(said, "tidy", kept_->tidies,
                         known && known->tidy ? std::string{shelf::name_of(*known->tidy)} : std::string{"settings"});

    body()->children().add(std::make_shared<talcite::ui::Span>(talcite::fs::to_string(kept_->root)));
    body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));

    const auto rows = std::make_shared<talcite::ui::Row>(2);
    const auto labels = std::make_shared<talcite::ui::Column>();
    const auto picks = std::make_shared<talcite::ui::Column>();
    const auto notes = std::make_shared<talcite::ui::Column>();

    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "realm")));
    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "layout")));
    // The trash period: a number of days, or nothing for "as in the options". Only digits go in.
    kept_->trash = std::make_shared<talcite::ui::Field>(6, known && known->trash_days ? std::to_string(*known->trash_days) : std::string{});
    kept_->trash->allows([](char32_t one) { return one >= U'0' && one <= U'9'; });

    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "tidy")));
    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "trash")));
    picks->children().add(kept_->realm);
    picks->children().add(kept_->layout);
    picks->children().add(kept_->tidy);
    picks->children().add(kept_->trash);

    const auto realmed = std::make_shared<talcite::ui::Span>(
        kept_->known ? std::string{" "} : guess.realm ? said.get("library", "guessed") : std::string{" "});
    const auto layouted = std::make_shared<talcite::ui::Span>(
        kept_->known ? std::string{" "}
        : guess.layout ? filled(said.counted(guess.described, "library", "found"), {std::to_string(guess.described)})
                       : said.get("library", "none"));

    const auto trashed = std::make_shared<talcite::ui::Span>(said.get("library", "trash_hint"));

    realmed->role("twa.hint");
    layouted->role("twa.hint");
    trashed->role("twa.hint");

    notes->children().add(realmed);
    notes->children().add(layouted);
    notes->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    notes->children().add(trashed);

    rows->children().add(labels);
    rows->children().add(picks);
    rows->children().add(notes);

    body()->children().add(rows);

    // NFO files from the match: a library for Plex may not want them, since Plex does not read NFO.
    kept_->described = std::make_shared<talcite::ui::Tick>(said.get("library", "described"), !known || known->described);

    // The inverse of `trusted`: this brings back the question that "Don't ask again for this
    // library" turned off.
    kept_->ask = std::make_shared<talcite::ui::Tick>(said.get("library", "ask"), !known || !known->trusted);

    body()->children().add(kept_->described);
    body()->children().add(kept_->ask);
    body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    body()->children().add(std::make_shared<talcite::ui::Span>(filled(
        said.get("library", "stats"), {std::to_string(guess.folders), std::to_string(guess.described)})));

    // The frame is a `Form`: a border with a title and the buttons in the middle. The buttons are
    // OK, [Forget], Cancel in this order, so they are added here rather than through `okayed`, which
    // adds two. Esc acts as Cancel.
    title(said.get("library", kept_->known ? "existing" : "title"));

    const auto ok = buttons().add(said.get("dialog", "ok", "text"));

    std::vector<std::pair<std::shared_ptr<talcite::ui::Button>, std::string>> keyed{
        {ok, said.get("dialog", "ok", "key")}};

    if (kept_->known) {
        const auto forgetting = buttons().add(said.get("library", "forget", "text"));

        keyed.emplace_back(forgetting, said.get("library", "forget", "key"));

        keep(forgetting->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            const auto kept = shared_from_this();

            kept_->forgotten = true;
            kept_->changed = true;
            close();

            return true;
        }));
    }

    const auto cancel = buttons().add(said.get("dialog", "cancel", "text"));

    keyed.emplace_back(cancel, said.get("dialog", "cancel", "key"));

    ok->primary(true);

    for (const auto& [button, letter] : keyed) {
        std::size_t at = 0;

        if (!letter.empty()) button->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});
    }

    keep(escapable(*this));

    keep(ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        kept_->changed = true;
        close();

        return true;
    }));

    keep(cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        close();

        return true;
    }));
}

LibraryDialog::~LibraryDialog() = default;

// The library as the fields describe it: the root, the chosen layout and realm, the NFO tick, the
// tidying exception, trust as the inverse of the ask tick, and the trash period, none when the field
// is empty and at most the longest period the program keeps.
shelf::Library LibraryDialog::value() const {
    const Lang& said = Lang::instance();

    std::optional<int> days;

    if (const std::string& told = kept_->trash->text(); !told.empty())
        days = told.size() > 5 ? shelf::max_trash_days : std::min(std::stoi(told), shelf::max_trash_days);

    return shelf::Library{kept_->root,
                          *shelf::layout(unpicked(said, "layout", kept_->layouts, *kept_->layout)),
                          *shelf::realm(unpicked(said, "realm", kept_->realms, *kept_->realm)),
                          kept_->described->ticked(),
                          shelf::tidy(unpicked(said, "tidy", kept_->tidies, *kept_->tidy)),
                          !kept_->ask->ticked(),
                          days};
}

// Forget instead of OK: the screen removes the entry of this root and puts nothing in its place.
bool LibraryDialog::forgotten() const { return kept_->forgotten; }

// Closed with OK or Forget; only then does the screen have something to change.
bool LibraryDialog::changed() const { return kept_->changed; }

}
