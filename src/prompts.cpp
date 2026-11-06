#include "prompts.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <string_view>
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
#include "talcite/tick.hpp"
#include "twa/layout.hpp"
#include "talcite/skin.hpp"
#include "talcite/span.hpp"
#include "twa/lang.hpp"
#include "cells.hpp"
#include "dialogs.hpp"
#include "hotkey.hpp"
#include "text.hpp"

// The small windows that ask for one thing: a text (`Prompt`), where an archive goes
// (`UnpackPrompt`), a place with a history (`Destination`), a pattern with its switches
// (`Pattern`), consent to tidy without the plan (`Unshown`), and a field with a word inside it
// while it is empty (`Prompted`).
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

// The cursor of the field at the character `at`: the rename puts it before the extension.
void Prompt::cursor_at(std::size_t at) { field_->cursor(at); }

// File > Unpack...: where the archive goes, with Browse... beside the field, and whether into a
// folder of its own under the archive's name (`apart`, ticked when `split`: the archive's root
// holds more than a single folder, which would otherwise scatter over the target). The question
// names the archive and how many files it holds. OK with an empty field answers nothing.
UnpackPrompt::UnpackPrompt(const std::string& archive, std::size_t files, const std::string& apart, const std::string& given, bool split)
    : Hooked<talcite::ui::Form>(Lang::instance().get("unpack", "title")), field_(std::make_shared<talcite::ui::Field>(50, given)) {
    const Lang& said = Lang::instance();
    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    apart_ = std::make_shared<talcite::ui::Tick>(filled(said.get("unpack", "apart", "text"), {apart}), split);

    hotkeyed(apart_->keys(), said.get("unpack", "apart", "key"));

    const std::shared_ptr<talcite::ui::Button> browse = keyed(said, "dialog", "browse");

    body()->children().add(std::make_shared<talcite::ui::Span>(filled(said.counted(files, "unpack", "archive"), {archive, std::to_string(files)})));
    body()->children().add(beside(field_, browse));
    body()->children().add(apart_);

    keep(browse->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        (void)trigger(BrowseEvent{field_->text()});

        return true;
    }));

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        if (!field_->text().empty()) answer_ = Unpacked{field_->text(), apart_->ticked()};

        close();

        return true;
    }));
}

// Back from the tree, as in `Prompt::browsed`.
void UnpackPrompt::browsed(const std::optional<std::string>& place) {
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

// The time of a file, from Info: the field with the moment on this computer's clock as Info writes
// it (`cells::instant`), Now beside it, which writes the present moment, and under it what the
// clock is, or what is wrong with the text. OK takes only a moment that the clock has, and keeps
// the window open with the word of the right shape otherwise; Esc and Cancel leave nothing.
Stamp::Stamp(std::string title, const std::string& prompt, std::chrono::sys_seconds given)
    : Hooked<talcite::ui::Form>(std::move(title)), field_(std::make_shared<talcite::ui::Field>(30, cells::instant(given))),
      hint_(std::make_shared<talcite::ui::Span>(Lang::instance().get("stamp", "hint"))) {
    const Lang& said = Lang::instance();
    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    const std::shared_ptr<talcite::ui::Button> now = keyed(said, "stamp", "now");

    field_->wide(19 + 1);

    const auto row = std::make_shared<talcite::ui::Row>(1);

    row->children().add(field_);
    row->children().add(now);

    hint_->role("twa.hint");
    hint_->wrapped(true);

    body()->children().add(std::make_shared<talcite::ui::Span>(prompt));
    body()->children().add(row);
    body()->children().add(hint_);

    keep(now->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        field_->text(cells::instant(std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now())));
        field_->focus();

        return true;
    }));

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const std::optional<std::chrono::sys_seconds> read = cells::instant_of(field_->text());

        if (!read) {
            hint_->text(Lang::instance().get("stamp", "bad"));
            field_->focus();

            return true;
        }

        const auto kept = shared_from_this();

        value_ = read;

        close();

        return true;
    }));
}

namespace {

// The nine bits of reading, writing and running for the owner, the group and the others, in the
// order of ls -l.
constexpr std::array<unsigned, 9> bits_of{0400, 0200, 0100, 040, 020, 010, 04, 02, 01};

// Octal digits, one to four of them; anything else gives nothing.
std::optional<unsigned> octal_of(std::string_view written) {
    while (!written.empty() && written.front() == ' ') written.remove_prefix(1);
    while (!written.empty() && written.back() == ' ') written.remove_suffix(1);

    if (written.empty() || written.size() > 4) return std::nullopt;

    unsigned made = 0;

    for (const char one : written) {
        if (one < '0' || one > '7') return std::nullopt;

        made = made * 8 + static_cast<unsigned>(one - '0');
    }

    return made;
}

}

// The permissions of a file, from Info: a grid of switches, reading, writing and running across,
// the owner, the group and the others down, and the same as four octal digits under it. A switch
// writes the digits anew; OK takes the digits, so digits typed by hand count as typed, and a text
// that is not one to four octal digits keeps the window open with the word of the right shape. The
// special bits (setuid, setgid, sticky) come with the digits, as they were unless typed otherwise.
Rights::Rights(std::string title, const std::string& prompt, std::filesystem::perms given)
    : Hooked<talcite::ui::Form>(std::move(title)), field_(std::make_shared<talcite::ui::Field>(6)),
      hint_(std::make_shared<talcite::ui::Span>(std::string{})), given_(given) {
    const Lang& said = Lang::instance();
    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    const unsigned had = static_cast<unsigned>(given) & 07777u;

    for (std::size_t at = 0; at < ticks_.size(); ++at) {
        ticks_[at] = std::make_shared<talcite::ui::Tick>(std::string{}, (had & bits_of[at]) != 0);

        keep(ticks_[at]->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            octal();

            return false;
        }));
    }

    const auto span = [&said](const char* key) { return std::make_shared<talcite::ui::Span>(said.get("rights", key)); };

    const auto grid = std::make_shared<talcite::ui::Grid>(2);

    grid->children().add(ranked({std::make_shared<talcite::ui::Blank>(), span("read"), span("write"), span("execute")}));

    const std::array<const char*, 3> whose{"owner", "group", "others"};

    for (std::size_t row = 0; row < whose.size(); ++row)
        grid->children().add(ranked({span(whose[row]), ticks_[row * 3], ticks_[row * 3 + 1], ticks_[row * 3 + 2]}));

    const auto digits = std::make_shared<talcite::ui::Row>(1);

    digits->children().add(span("octal"));
    digits->children().add(field_);

    hint_->role("twa.hint");
    hint_->wrapped(true);

    body()->children().add(std::make_shared<talcite::ui::Span>(prompt));
    body()->children().add(grid);
    body()->children().add(digits);
    body()->children().add(hint_);

    octal();

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const std::optional<unsigned> read = octal_of(field_->text());

        if (!read) {
            hint_->text(Lang::instance().get("rights", "bad"));
            field_->focus();

            return true;
        }

        const auto kept = shared_from_this();

        value_ = static_cast<std::filesystem::perms>(*read);

        close();

        return true;
    }));
}

// The four octal digits of the switches, with the special bits as they were.
void Rights::octal() {
    unsigned made = static_cast<unsigned>(given_) & 07000u;

    for (std::size_t at = 0; at < ticks_.size(); ++at)
        if (ticks_[at]->ticked()) made |= bits_of[at];

    char written[8] = {};

    (void)std::snprintf(written, sizeof written, "%04o", made);

    field_->text(written);
}

// The attributes of a file where the system keeps no permissions (Windows), from Info: read-only
// and hidden as switches; the system attribute stays as it was.
Flags::Flags(std::string title, const std::string& prompt, talcite::fs::Attributes given)
    : Hooked<talcite::ui::Form>(std::move(title)), given_(given) {
    const Lang& said = Lang::instance();
    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    readonly_ = ticked(said, "flags", "readonly", given.readonly);
    hidden_ = ticked(said, "flags", "hidden", given.hidden);

    body()->children().add(std::make_shared<talcite::ui::Span>(prompt));
    body()->children().add(readonly_);
    body()->children().add(hidden_);

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        talcite::fs::Attributes made = given_;

        made.readonly = readonly_->ticked();
        made.hidden = hidden_->ticked();

        value_ = made;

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
void Prompted::paint(talcite::Canvas& onto) const {
    talcite::ui::Node::paint(onto);

    const int wide = onto.size().wide;

    if (!prompting() || wide <= 1) return;

    const talcite::ui::Skin& how = skin();
    const talcite::Style look = talcite::Style::merge(how.style(field_->role()), how.style(field_->role() + ".guess"));

    onto.put({1, 0}, cut_to(word_, wide - 1, how.glyph("talcite.elide")), look);
}

}
