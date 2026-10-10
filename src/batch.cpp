#include "batch.hpp"
#include "mailroom.hpp"

#include <exception>
#include <utility>

#include "talcite/event.hpp"
#include "talcite/promise.hpp"
#include "twa/lang.hpp"
#include "cells.hpp"
#include "dialogs.hpp"
#include "promises.hpp"

// A queue of operations on files. Like Midnight Commander, it does not do everything at once and
// does not give up at the first obstacle: it asks and waits for the answer. The answer comes from
// the drawing loop, so a chain glued together up front (`then` after `then`) is not enough here;
// the queue goes step by step, and the next step starts only when the previous one ends or a
// button is pressed.
//
// The queue keeps itself alive: the continuations of promises and the handlers of windows carry a
// `shared_ptr` to it, so it lives exactly as long as it has work and needs no place in the screen.
// It does not hold the promise of a step; `Panels::tend` does that, which is also why the panel is
// refreshed after every file: progress is visible, and there is no cycle in which the queue holds
// the promise and the promise holds the queue. The screen outlives the queue, which lives only in
// its modals and promises, so the screen is held by reference.
//
// The loop thread does not touch the disk. Whether the target is a folder, whether the target file
// already exists, whether it is the same file as the source and what sizes both have: the pool
// answers all of that, and the queue gets the answer through `here()`, so the loop never stands
// waiting for the disk.
namespace twa::ui {

namespace {

// A promise already fulfilled with the given value.
template <typename Value>
[[nodiscard]] talcite::Promise<Value> ready(Value given) {
    return talcite::Promise<Value>{[given](auto resolve, auto) { resolve(given); }};
}

// One line describing a file in the overwrite window: the name and the size, both from the entry
// the pool brought. Midnight Commander also shows the modification time there; the entry has it, so
// it can follow together with the panel's date format.
[[nodiscard]] std::string sided(const std::string& label, const talcite::fs::Entry& one) {
    return label + " " + talcite::fs::to_string(one.where.filename()) + "   " + cells::grouped(one.size);
}

}

// The word of the operation in `Lang`: the titles of questions, descriptions and errors all stand
// under the same key.
const char* Panels::Batch::key(Action one) {
    switch (one) {
        case Action::copy: return "copy";
        case Action::move: return "move";
        case Action::erase: return "erase";
    }

    return "copy";
}

// A queue over `these`, run from the given panel or else the active one. Erasing has no target, so
// the source folder stands in for it.
Panels::Batch::Batch(Panels& panels, Action action, std::vector<std::filesystem::path> these,
                     std::filesystem::path to, std::shared_ptr<Panel> from)
    : panels_(panels), panel_(from ? std::move(from) : panels.active()), action_(action), these_(std::move(these)),
      to_(std::move(to)) {
    if (!these_.empty()) from_ = these_.front().parent_path();

    if (action_ == Action::erase) {
        to_ = from_;
        into_ = true;
    }
}

// Starts a queue. A target that is a folder means "under its own name", and with several entries it
// must be one; otherwise it is the new path of a single entry. The pool tells whether it is a
// folder, following links: a link to a folder is a folder, a dangling one is not. The caller names
// the panel the queue starts from when the start came from the pool (`delivered`), since the
// active panel may have changed in the meantime.
void Panels::Batch::start(Panels& panels, Action action, std::vector<std::filesystem::path> these,
                          std::filesystem::path to, std::shared_ptr<Panel> from) {
    if (these.empty()) return;

    const auto made = std::make_shared<Batch>(panels, action, std::move(these), std::move(to), std::move(from));

    if (action == Action::erase) {
        made->step();

        return;
    }

    const std::filesystem::path target = made->to_;

    panels.tend(talcite::fs::kind(target)
                    .then([target](talcite::fs::Kind kind) -> talcite::Promise<talcite::fs::Kind> {
                        if (kind != talcite::fs::Kind::link) return ready(kind);

                        return talcite::fs::canonical(target).then(
                            [](std::filesystem::path real) { return talcite::fs::kind(real); });
                    })
                    .here()
                    .then([made](talcite::fs::Kind kind) {
                        made->into_ = kind == talcite::fs::Kind::folder || made->these_.size() > 1;

                        made->step();
                    })
                    .fail([made](const std::exception& why) {
                        if (cancelled(why)) return;

                        made->into_ = made->these_.size() > 1;

                        made->step();
                    }),
                {});
}

// One step of the queue: the next file, or the end. The queue checks whether the target exists
// itself before it starts, because telling "the target already exists" from other failures by the
// text of `what()` would be guesswork. Someone may plant a file between the check and the copy;
// then `fs::Conflict::fail` refuses, the error window comes up, and Retry asks the right question.
// Midnight Commander has the same race and the same way out.
//
// Skipping all is not a loop: every skipped file is one turn of the drawing loop, because the
// answer about the target comes from the pool. That builds no deep stack, since each step returns
// through `here()`.
void Panels::Batch::step() {
    if (at_ >= these_.size()) {
        finish();

        return;
    }

    const std::filesystem::path from = these_[at_];

    if (action_ == Action::erase) {
        act(from, {}, talcite::fs::Conflict::fail);

        return;
    }

    const std::filesystem::path to = into_ ? to_ / from.filename() : to_;

    if (once_ || clash_ == Told::always) {
        once_ = false;

        act(from, to, talcite::fs::Conflict::overwrite);

        return;
    }

    const auto self = shared_from_this();
    const auto looked = std::make_shared<Looked>();

    // The entry of the target; when the target exists, also whether it is the same file as the
    // source, and the entry of the source for the question.
    talcite::Promise<void> asked =
        talcite::fs::entry(to).then([looked, from, to](talcite::fs::Entry theirs) -> talcite::Promise<void> {
            looked->theirs = std::move(theirs);

            if (looked->theirs.kind == talcite::fs::Kind::none)
                return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};

            return talcite::fs::equivalent(from, to).then([looked, from](bool same) {
                looked->same = same;

                return talcite::fs::entry(from).then([looked](talcite::fs::Entry mine) { looked->mine = std::move(mine); });
            });
        });

    panels_.tend(asked.here()
                     .then([self, looked, from, to] {
                         // A target that is the source itself: asking "overwrite this file?" about
                         // the same file makes no sense. The step goes on, and talcite refuses and
                         // says why, so such a copy cannot truncate the file to zero.
                         if (looked->theirs.kind == talcite::fs::Kind::none || looked->same) {
                             self->act(from, to, talcite::fs::Conflict::fail);

                             return;
                         }

                         if (self->clash_ == Told::never) {
                             ++self->at_;

                             self->step();

                             return;
                         }

                         self->clashed(*looked);
                     })
                     .fail([self, from](const std::exception& why) {
                         if (cancelled(why)) return;

                         self->troubled(from, why.what());
                     }),
                 {});
}

// Runs one operation as a single promise together with its continuation. In talcite, cancelling
// the tail reaches the source, so the operation need not be held separately. An interrupted
// operation is not a failure (`cancelled`).
void Panels::Batch::act(std::filesystem::path from, std::filesystem::path to, talcite::fs::Conflict how) {
    const auto self = shared_from_this();

    talcite::Promise<void> what = action_ == Action::erase ? talcite::fs::erase(from)
                                  : action_ == Action::move ? talcite::fs::move(from, to, how)
                                                            : talcite::fs::copy(from, to, how);

    const std::filesystem::path touched = action_ == Action::erase ? from.parent_path() : to.parent_path();

    panels_.tend(what.here()
                     .then([self] {
                         ++self->at_;

                         self->step();
                     })
                     .fail([self, from](const std::exception& why) {
                         if (cancelled(why)) return;

                         self->troubled(from, why.what());
                     }),
                 touched);
}

// The target already exists. The question is the one Midnight Commander asks: what to do with this
// one (Yes, No) and with all of them (All, None), or stop (Abort). Append, Reget and the choices by
// date or size are left out: nothing could handle them, and a button that lies is worse than none.
void Panels::Batch::clashed(const Looked& looked) {
    const Lang& said = Lang::instance();

    const std::string text = sided(said.get("clash", "new"), looked.mine) + "\n" +
                             sided(said.get("clash", "existing"), looked.theirs) + "\n\n" +
                             said.get("clash", "one") + "   " + said.get("clash", "many");

    const auto self = shared_from_this();
    const auto asked = std::make_shared<Question>(said.get(key(action_), "title"), text, true,
                                                  std::vector<const char*>{"yes", "no", "all", "none", "abort"});
    const std::weak_ptr<Question> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([self, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (!one || !one->changed()) return false;

        const std::string told = one->value();

        if (told == "yes") self->once_ = true;
        if (told == "no" || told == "none") ++self->at_;
        if (told == "all") self->clash_ = Told::always;
        if (told == "none") self->clash_ = Told::never;

        if (told == "abort") self->finish();
        else self->step();

        return false;
    });

    panels_.modals()->open(asked);
}

// The operation failed. As in Midnight Commander, the window offers Ignore, Ignore all, Retry and
// Abort, and this is the only place where an error halfway does not end the whole queue.
void Panels::Batch::troubled(const std::filesystem::path& where, const std::string& why) {
    if (failing_ == Told::always) {
        ++at_;

        step();

        return;
    }

    const Lang& said = Lang::instance();

    const std::string text = filled(said.get("error", key(action_)), {talcite::fs::to_string(where)}) + "\n" + why;

    const auto self = shared_from_this();
    const auto asked = std::make_shared<Question>(said.get("error", "title"), text, true,
                                                  std::vector<const char*>{"ignore", "ignoreall", "retry", "abort"});
    const std::weak_ptr<Question> weak = asked;

    (void)asked->on<talcite::ui::CloseEvent>([self, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        if (!one || !one->changed()) return false;

        const std::string told = one->value();

        if (told == "ignoreall") self->failing_ = Told::always;
        if (told == "ignore" || told == "ignoreall") ++self->at_;

        if (told == "abort") self->finish();
        else self->step();

        return false;
    });

    panels_.modals()->open(asked);
}

// The end of the queue, also of an aborted one. The selection is cleared, because done means dealt
// with (Midnight Commander ends every operation this way), and the source folder is read again: a
// move changes it, while a step refreshes only the folder it wrote to (`tend` with `touched`), so
// the target already has its refresh and a second one would repeat the same read. The selection is
// cleared in the panel the queue started from, not the active one: copying takes time, and the
// user may press Tab to the other panel meanwhile.
void Panels::Batch::finish() {
    Filter whole;

    whole.pattern = "*";
    whole.only = false;

    panel_->mark(whole, false);

    panels_.revisit(from_);

    // Tells the mailroom about both folders: a mailbox that twa dropped files into or took them out
    // of asks for consent to the sync.
    panels_.mailroom_->looked(from_, Mailroom::Why::written);

    if (action_ != Action::erase) panels_.mailroom_->looked(into_ ? to_ : to_.parent_path(), Mailroom::Why::written);
}

}
