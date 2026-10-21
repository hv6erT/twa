#include "twa/librarydialog.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "twa/sizes.hpp"
#include "cells.hpp"
#include "dialogs.hpp"
#include "shelfwords.hpp"

// The Library settings window: the settings of one library that exists, and nothing for a folder
// that is not one (that is the New library window). The screen opens it for the library a panel
// stands in, from its root, wherever in the library the panel is.
//
// The head says what the library is and since when: its realm, which does not change after founding
// (the realm decides what its items are and what its memories mean), the day it was founded and
// how many entries its history has. Below it the program the library is laid out for, the tidying
// mode, the trash period with what the trash holds now, the NFO tick and the question before
// tidying up without the plan. Every value is the library's own: the options are only what new
// libraries start with. A description written before the values were copied in at founding lacks
// some; the window shows the options' values for them (`defaults`), and OK then writes them, so the
// library keeps them.
//
// The window does not write: OK gives `value()` and says `changed()` only when the value differs
// from the description, Remove... closes it and asks the screen for the removal window
// (`removing`), Cancel and Esc do nothing. A change of the program moves nothing: the lens shows
// what would move, and tidying up moves it. F1 opens the help at the libraries chapter.
namespace twa::ui {

namespace {

// The modes of tidying up, in the order of the choice.
constexpr std::array<shelf::Tidy, 2> tidies{shelf::Tidy::plan, shelf::Tidy::certain};

}

struct LibraryDialog::Held {
    shelf::Library was;
    shelf::Library start;
    bool closed = false;
    bool removing = false;

    std::vector<shelf::Layout> layouts;

    std::shared_ptr<talcite::ui::Select> layout;
    std::shared_ptr<talcite::ui::Select> tidy;
    std::shared_ptr<talcite::ui::Field> trash;
    std::shared_ptr<talcite::ui::Field> recheck;
    std::shared_ptr<talcite::ui::Tick> described;
    std::shared_ptr<talcite::ui::Tick> ask;
};

// Builds the window for `library` as its description says it, with the state of its `.twa` (`den`,
// for the day of founding) and what `.twa` keeps (`hoard`); `defaults` give the tidying mode, the
// trash period and the period of checking the sources again the description lacks.
LibraryDialog::LibraryDialog(shelf::Library library, shelf::Den den, shelf::Hoard hoard, shelf::Library defaults)
    : Hooked<talcite::ui::Form>(std::string{}), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.was = library;
    kept.start = std::move(library);

    if (!kept.start.tidy) kept.start.tidy = defaults.tidy.value_or(shelf::Tidy::plan);
    if (!kept.start.trash_days) kept.start.trash_days = defaults.trash_days.value_or(0);
    if (!kept.start.recheck_days) kept.start.recheck_days = defaults.recheck_days.value_or(0);

    for (const shelf::Convention& one : shelf::conventions()) kept.layouts.push_back(one.layout);

    const auto layout_at = static_cast<std::size_t>(std::find(kept.layouts.begin(), kept.layouts.end(), kept.start.layout) - kept.layouts.begin());

    kept.layout = std::make_shared<talcite::ui::Select>(layout_names(said), std::min(layout_at, kept.layouts.size() - 1));

    std::vector<std::string> modes;

    for (const shelf::Tidy one : tidies) modes.push_back(tidy_name(said, one));

    kept.tidy = std::make_shared<talcite::ui::Select>(std::move(modes), *kept.start.tidy == shelf::Tidy::certain ? 1 : 0);

    // The trash period: a number of days, zero for never emptied. Only digits go in.
    kept.trash = std::make_shared<talcite::ui::Field>(6, std::to_string(*kept.start.trash_days));
    kept.trash->allows([](char32_t one) { return one >= U'0' && one <= U'9'; });

    // How often tidying up asks the sources again about what is in order: a number of days, zero
    // for only on request. Only digits go in.
    kept.recheck = std::make_shared<talcite::ui::Field>(6, std::to_string(*kept.start.recheck_days));
    kept.recheck->allows([](char32_t one) { return one >= U'0' && one <= U'9'; });

    kept.described = std::make_shared<talcite::ui::Tick>(said.get("library", "described"), kept.start.described);

    // The inverse of `trusted`: this brings back the question that "Don't ask again for this
    // library" turned off.
    kept.ask = std::make_shared<talcite::ui::Tick>(said.get("library", "ask"), !kept.start.trusted);

    const std::string realm = said.get("realm", std::string{shelf::name_of(kept.start.realm)});
    const std::string entries = entries_phrase(said, hoard.entries);

    const auto head = std::make_shared<talcite::ui::Span>(
        den.created ? filled(said.get("library", "head"), {realm, cells::dated(*den.created), entries})
                    : filled(said.get("library", "headless"), {realm, entries}));

    head->role("twa.hint");

    body()->children().add(std::make_shared<talcite::ui::Span>(talcite::fs::to_string(kept.start.root)));
    body()->children().add(head);
    body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));

    const auto rows = std::make_shared<talcite::ui::Row>(2);
    const auto labels = std::make_shared<talcite::ui::Column>();
    const auto picks = std::make_shared<talcite::ui::Column>();
    const auto notes = std::make_shared<talcite::ui::Column>();

    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "layout")));
    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "tidy")));
    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "trash")));
    labels->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "recheck")));

    picks->children().add(kept.layout);
    picks->children().add(kept.tidy);

    const auto period = std::make_shared<talcite::ui::Row>(1);

    period->children().add(kept.trash);
    period->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "unit")));

    picks->children().add(period);

    const auto trashed = std::make_shared<talcite::ui::Span>(
        filled(said.get("library", "trashed"), {files_phrase(said, hoard.trashed), sized(hoard.trash_bytes)}));

    trashed->role("twa.hint");
    picks->children().add(trashed);

    const auto again = std::make_shared<talcite::ui::Row>(1);

    again->children().add(kept.recheck);
    again->children().add(std::make_shared<talcite::ui::Span>(said.get("library", "unit")));

    picks->children().add(again);

    const auto hint = std::make_shared<talcite::ui::Span>(said.get("library", "trash_hint"));

    hint->role("twa.hint");

    for (int empty = 0; empty < 2; ++empty) notes->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));

    notes->children().add(hint);
    notes->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));

    const auto asking = std::make_shared<talcite::ui::Span>(said.get("library", "recheck_hint"));

    asking->role("twa.hint");
    notes->children().add(asking);

    rows->children().add(labels);
    rows->children().add(picks);
    rows->children().add(notes);

    body()->children().add(rows);
    body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    body()->children().add(kept.described);
    body()->children().add(kept.ask);

    title(said.get("library", "title"));

    // OK, Remove..., Cancel in this order; Esc acts as Cancel.
    const auto ok = buttoned_as(*this, "dialog", "ok");
    const auto remove = buttoned_as(*this, "library", "remove");
    const auto cancel = buttoned_as(*this, "dialog", "cancel");

    ok->primary(true);

    keep(escapable(*this));
    keep(helpful(*this, "libraries"));

    keep(ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        kept_->closed = true;
        close();

        return true;
    }));

    keep(remove->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        kept_->removing = true;
        close();

        return true;
    }));

    keep(cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    }));
}

LibraryDialog::~LibraryDialog() = default;

// The library as the fields describe it: its root and realm as they were, the chosen program, the
// NFO tick, the tidying mode, trust as the inverse of the ask tick, the trash period and the period
// of checking the sources again, each at most the longest the program allows; an emptied field
// keeps the period the window opened with.
shelf::Library LibraryDialog::value() const {
    const Held& kept = *kept_;

    shelf::Library made = kept.start;

    made.layout = kept.layouts[std::min(kept.layout->which().value_or(0), kept.layouts.size() - 1)];
    made.tidy = tidies[std::min(kept.tidy->which().value_or(0), tidies.size() - 1)];
    made.described = kept.described->ticked();
    made.trusted = !kept.ask->ticked();

    if (const std::string& told = kept.trash->text(); !told.empty())
        made.trash_days = told.size() > 5 ? shelf::max_trash_days : std::min(std::stoi(told), shelf::max_trash_days);

    if (const std::string& told = kept.recheck->text(); !told.empty())
        made.recheck_days = told.size() > 5 ? shelf::max_recheck_days : std::min(std::stoi(told), shelf::max_recheck_days);

    return made;
}

// Closed with OK and with a value other than the description's: only then is there something to
// write. A description that lacked a value counts as different, so that OK settles it.
bool LibraryDialog::changed() const {
    if (!kept_->closed) return false;

    const shelf::Library now = value();
    const shelf::Library& was = kept_->was;

    return now.layout != was.layout || now.described != was.described || now.trusted != was.trusted || now.tidy != was.tidy ||
           now.trash_days != was.trash_days || now.recheck_days != was.recheck_days;
}

// Closed with Remove...: the screen opens the removal window for this library.
bool LibraryDialog::removing() const { return kept_->removing; }

}
