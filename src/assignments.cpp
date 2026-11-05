#include "assignments.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/grid.hpp"
#include "talcite/modals.hpp"
#include "talcite/snapshot.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"
#include "prompts.hpp"

// The Programs page of the options: the programs twa opens files of a kind with (`programs`), one
// row for every extension, with the program's name, Change... and Remove; under them Add..., and
// on an empty list a sentence that there is none yet. Like every page, the rows are a draft until
// OK. Choosing a program needs the system's list, which is the screen's, so Change... raises a
// `ProgramEvent` for the extension, and the screen opens "Program for files" and hands the choice
// back (`chosen`). Add... first asks for the extension in a small window of its own (`adding`),
// again with the word typed when it is no extension. Ctrl+D on a row removes it, as Remove does.
//
// The rows are kept in a pool and only refilled: a row removed by its own button must not die
// under the button's hand, so the list shows the first rows of the pool and keeps the rest.
namespace twa::ui {

namespace {

// The name a row shows for a program: the system's own for one it lists, else the program as the
// person named it.
std::string shown(const Program& one) { return one.id.empty() ? one.program : one.name.empty() ? one.id : one.name; }

}

// The list from the settings, Add... under it and the sentence for an empty list.
Assignments::Assignments(const Settings& settings)
    : draft_(programs(settings)), rows_(std::make_shared<talcite::ui::Column>()),
      none_(std::make_shared<talcite::ui::Span>(Lang::instance().get("settings", "programs", "none"))),
      adds_(std::make_shared<talcite::ui::Row>()), add_(std::make_shared<talcite::ui::Button>(Lang::instance().get("settings", "programs", "add"))) {
    none_->role("twa.hint");
    none_->wrapped(true);

    adds_->children().add(std::make_shared<talcite::ui::Box>(talcite::ui::Size{1, 1}));
    adds_->children().add(add_);

    children().add(rows_);

    // A button of a row, or Add...: the row is found by its button, as the pool may hold rows that
    // are not shown.
    keep(on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent& what) {
        const talcite::ui::Handler* picked = what.target();

        if (picked == add_.get()) {
            adding({}, false);

            return true;
        }

        for (std::size_t at = 0; at < draft_.size() && at < lines_.size(); ++at) {
            if (picked == lines_[at].change.get()) {
                ProgramEvent asked{draft_[at].extension};

                (void)trigger(asked);

                return true;
            }

            if (picked == lines_[at].remove.get()) {
                removed(at);

                return true;
            }
        }

        return false;
    }));

    // Ctrl+D on a row's button removes the row.
    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        if (!what.mods().ctrl || what.mods().alt || what.key().letter() != U'd') return false;

        for (std::size_t at = 0; at < draft_.size() && at < lines_.size(); ++at)
            if (lines_[at].change->focused() || lines_[at].remove->focused()) {
                removed(at);

                return true;
            }

        return false;
    }));

    refreshed();
}

// The draft into the store.
void Assignments::apply(Settings& into) const { set_programs(into, draft_); }

// The list as the settings have it, dropping the draft.
void Assignments::revert(const Settings& from) {
    draft_ = programs(from);

    refreshed();
}

// What the hint line says on this part of the page.
std::string Assignments::hint() const { return Lang::instance().get("settings", "programs", "hint"); }

// The program chosen for its extension, in place of the one before or as a new last row, which
// then takes the focus on its Change....
void Assignments::chosen(Program one) {
    const std::string extension = extension_of(talcite::fs::from_string("x" + one.extension));

    placed(draft_, std::move(one));
    refreshed();

    for (std::size_t at = 0; at < draft_.size(); ++at)
        if (draft_[at].extension == extension && root() != nullptr) lines_[at].change->focus();
}

// Fills the rows from the draft, growing the pool as needed: the extension and the program in
// columns as wide as the widest of them (the program at most as wide as a control of the page),
// then the two buttons.
void Assignments::refreshed() {
    const Lang& said = Lang::instance();

    extensions_wide_ = 0;
    programs_wide_ = 0;

    for (const Program& one : draft_) {
        extensions_wide_ = std::max(extensions_wide_, talcite::measured(one.extension).wide);
        programs_wide_ = std::max(programs_wide_, talcite::measured(shown(one)).wide);
    }

    programs_wide_ = std::min(programs_wide_, controls_wide);

    while (lines_.size() < draft_.size()) {
        Line made{std::make_shared<talcite::ui::Row>(), std::make_shared<talcite::ui::Span>(std::string{}),
                  std::make_shared<talcite::ui::Span>(std::string{}),
                  std::make_shared<talcite::ui::Button>(said.get("settings", "programs", "change")),
                  std::make_shared<talcite::ui::Button>(said.get("settings", "programs", "remove"))};

        const auto extension = std::make_shared<talcite::ui::Box>([this](talcite::ui::Size room) {
            return talcite::ui::Size{std::min(room.wide, extensions_wide_), std::min(room.high, 1)};
        });
        const auto program = std::make_shared<talcite::ui::Box>([this](talcite::ui::Size room) {
            return talcite::ui::Size{std::min(room.wide, programs_wide_), std::min(room.high, 1)};
        });

        extension->children().add(made.extension);
        program->children().add(made.program);

        made.row->children().add(std::make_shared<talcite::ui::Box>(talcite::ui::Size{1, 1}));
        made.row->children().add(extension);
        made.row->children().add(std::make_shared<talcite::ui::Box>(talcite::ui::Size{2, 1}));
        made.row->children().add(program);
        made.row->children().add(std::make_shared<talcite::ui::Box>(talcite::ui::Size{2, 1}));
        made.row->children().add(made.change);
        made.row->children().add(std::make_shared<talcite::ui::Box>(talcite::ui::Size{1, 1}));
        made.row->children().add(made.remove);

        lines_.push_back(std::move(made));
    }

    rows_->children().clear();

    for (std::size_t at = 0; at < draft_.size(); ++at) {
        lines_[at].extension->text(draft_[at].extension);
        lines_[at].program->text(shown(draft_[at]));

        rows_->children().add(lines_[at].row);
    }

    if (draft_.empty()) rows_->children().add(none_);

    rows_->children().add(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}));
    rows_->children().add(adds_);
}

// Removes the row and moves the focus to the row that takes its place, or to the one above when it
// was the last, or to Add... when none is left.
void Assignments::removed(std::size_t at) {
    draft_.erase(draft_.begin() + static_cast<std::ptrdiff_t>(at));

    refreshed();

    if (root() == nullptr) return;

    if (draft_.empty()) add_->focus();
    else lines_[std::min(at, draft_.size() - 1)].remove->focus();
}

// Asks for the extension of a new row, with `typed` in the field; `wrong` says that it was no
// extension. A good one goes to the screen as Change... does.
void Assignments::adding(const std::string& typed, bool wrong) {
    talcite::ui::Modals* modals = layered(*this);

    if (modals == nullptr) return;

    const Lang& said = Lang::instance();
    const auto asked = std::make_shared<Prompt>(said.get("settings", "programs", "adding"), said.get("settings", "programs", "extension"), typed);
    const std::weak_ptr<Prompt> weak = asked;

    if (wrong) asked->hinted(filled(said.get("settings", "programs", "wrong"), {typed}));

    asked->keep(asked->on<talcite::ui::CloseEvent>([this, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (!one || !one->changed()) return false;

        const std::string written = one->value();

        if (const std::string extension = extension_typed(written); !extension.empty()) {
            ProgramEvent asked{extension};

            (void)trigger(asked);
        } else {
            adding(written, true);
        }

        return false;
    }));

    modals->open(asked);
}

}
