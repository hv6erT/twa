#include "batch.hpp"
#include "mailroom.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <string>
#include <utility>

#include "talcite/event.hpp"
#include "talcite/gauge.hpp"
#include "talcite/promise.hpp"
#include "talcite/root.hpp"
#include "talcite/span.hpp"
#include "talcite/view.hpp"
#include "twa/lang.hpp"
#include "twa/sizes.hpp"
#include "cells.hpp"
#include "dialogs.hpp"

// Operations on files. Like Midnight Commander, a job does not do everything at once and does not
// give up at the first obstacle: it asks and waits for the answer. The answer comes from the
// drawing loop, so a chain glued together up front (`then` after `then`) is not enough here; the
// job goes step by step, and the next step starts only when the previous one ends or a button is
// pressed.
//
// The jobs stand in one queue (`Queue`): copying, moving and deleting go one after another, never
// side by side. A disk with platters serves one stream faster than two that make its heads jump,
// and "copy, then delete the source" queued in that order happens in that order, not in a race.
// While they run, the panels stay free: the progress stands in the hint line (`Underway`), not in a
// window, and only a question that needs an answer (the target exists, the operation failed)
// opens one. Such a question comes by itself, in the middle of whatever the user is typing, so it
// listens only after a moment (`Panels::unbidden`).
//
// A job keeps itself alive: the continuations of promises and the handlers of windows carry a
// `shared_ptr` to it, and the queue holds the one that runs and those that wait. It does not keep
// the promise of a step; `Panels::tend` does that, which is also why the panel is refreshed after
// every file. The bar reads the running operation through the meter, which lets go of it as soon
// as the operation settles, so the job and the operation never hold each other past a step. The
// screen outlives the queue and its jobs, so the screen is held by reference.
//
// The loop thread does not touch the disk. Whether the target is a folder, whether the target file
// already exists, whether it is the same file as the source, what sizes both have and how much the
// entries weigh: the pool answers all of that, and the job gets the answer through `here()`, so
// the loop never stands waiting for the disk.
namespace twa::ui {

namespace {

using Paths = std::vector<std::filesystem::path>;
using Weights = std::vector<Weight>;

// The width of the bar in the hint line, with its percentage: a nine-cell bar between brackets and
// " 45%" beside it.
constexpr int barred = 16;

// The weights of the entries from number `at` on, appended to `made`. An entry weighs what talcite
// counts while it carries the entry: a file its bytes, a folder the bytes of its files plus one step
// for every entry inside and one for itself, so the share an operation reports lands on its own
// slice of the whole. A link, a device or a vanished entry is one step without bytes. Deleting
// reads only the steps, since removing a large film takes no longer than removing a small one.
[[nodiscard]] talcite::Promise<Weights> weighed(std::shared_ptr<const Paths> these, std::size_t at, Weights made) {
    if (at == these->size()) return talcite::ready(std::move(made));

    const std::filesystem::path root = (*these)[at];

    return talcite::fs::entry(root).then(
        [these, at, made = std::move(made), root](const talcite::fs::Entry& one) mutable -> talcite::Promise<Weights> {
            if (one.kind != talcite::fs::Kind::folder) {
                made.push_back(Weight{one.kind == talcite::fs::Kind::file ? one.size : 0, 1});

                return weighed(these, at + 1, std::move(made));
            }

            return talcite::fs::walk(root).then(
                [these, at, made = std::move(made)](const std::vector<talcite::fs::Entry>& inside) mutable {
                    Weight sum;

                    for (const talcite::fs::Entry& each : inside) {
                        ++sum.steps;

                        if (each.kind == talcite::fs::Kind::file) sum.bytes += each.size;
                    }

                    made.push_back(sum);

                    return weighed(these, at + 1, std::move(made));
                });
        });
}

// The running sums of the weights: before every entry, and of all of them at the end, one more
// than the entries. The bar asks for the share on every frame, and the sums answer it in two looks
// however many entries the job has; they are made once, when the pool has weighed the entries.
[[nodiscard]] Weights summed(const Weights& each) {
    Weights made(each.size() + 1, Weight{0, 0});

    for (std::size_t at = 0; at < each.size(); ++at)
        made[at + 1] = Weight{made[at].bytes + each[at].bytes, made[at].steps + each[at].steps};

    return made;
}

// What a weight counts for the share: bytes and steps for carrying, steps alone for deleting. A sum
// of weights counts as the sum of what they count.
[[nodiscard]] double counted(const Weight& one, Operation doing) {
    if (doing == Operation::erase) return static_cast<double>(one.steps);

    return static_cast<double>(one.bytes) + static_cast<double>(one.steps);
}

// The share of the running job that is done: the entries behind it plus the share of the current
// one, which the operation itself reports. With the weights known, every entry counts with its
// weight, so one large film moves the bar as much as it takes time; until the pool has weighed
// them, every entry counts as one.
[[nodiscard]] double share(const Meter& meter) {
    if (meter.many == 0 || !meter.doing.has_value()) return 0.0;

    const double now = meter.now ? meter.now->progress().fraction() : 0.0;

    if (meter.sums.size() != meter.many + 1)
        return std::min(1.0, (static_cast<double>(meter.at) + now) / static_cast<double>(meter.many));

    const std::size_t at = std::min(meter.at, meter.many);
    const double whole = counted(meter.sums.back(), *meter.doing);

    double done = counted(meter.sums[at], *meter.doing);

    if (at < meter.many) done += (counted(meter.sums[at + 1], *meter.doing) - counted(meter.sums[at], *meter.doing)) * now;

    return whole <= 0.0 ? 0.0 : std::min(1.0, done / whole);
}

// The bytes behind the running job and the bytes of the whole job, once the pool has weighed it;
// the current entry adds its share of its own bytes.
[[nodiscard]] std::optional<std::pair<std::uintmax_t, std::uintmax_t>> borne(const Meter& meter) {
    if (meter.sums.size() != meter.many + 1 || meter.many == 0) return std::nullopt;

    const double now = meter.now ? meter.now->progress().fraction() : 0.0;

    const std::size_t at = std::min(meter.at, meter.many);
    const std::uintmax_t whole = meter.sums.back().bytes;

    std::uintmax_t done = meter.sums[at].bytes;

    if (at < meter.many) done += static_cast<std::uintmax_t>(static_cast<double>(meter.sums[at + 1].bytes - meter.sums[at].bytes) * now);

    return std::pair{std::min(done, whole), whole};
}

// The word of an operation in `Lang`: the titles of questions, descriptions, errors and the hint
// line's progress all stand under the same key.
[[nodiscard]] const char* worded(Operation one) {
    switch (one) {
        case Operation::copy: return "copy";
        case Operation::move: return "move";
        case Operation::erase: return "erase";
    }

    return "copy";
}

// One line describing a file in the overwrite window: the name and the size, both from the entry
// the pool brought. Midnight Commander also shows the modification time there; the entry has it, so
// it can follow together with the panel's date format.
[[nodiscard]] std::string sided(const std::string& label, const talcite::fs::Entry& one) {
    return label + " " + talcite::fs::to_string(one.where.filename()) + "   " + cells::grouped(one.size);
}

}

// The word of the operation in `Lang`, for the menus and the drop that build their questions.
const char* Panels::Batch::key(Action one) { return worded(one); }

// A job over `these`, run from the given panel or else the active one. Erasing has no target, so the
// source folder stands in for it.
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

// Puts a job into the queue; it starts when the jobs before it have ended. The caller names the
// panel the job starts from when the start came from the pool (`delivered`), since the active panel
// may have changed in the meantime.
void Panels::Batch::start(Panels& panels, Action action, std::vector<std::filesystem::path> these,
                          std::filesystem::path to, std::shared_ptr<Panel> from) {
    if (these.empty()) return;

    panels.queue_->add(std::make_shared<Batch>(panels, action, std::move(these), std::move(to), std::move(from)));
}

// The job's turn has come. The meter is the queue's, the one the hint line reads; the job writes
// its count into it and sends the pool to weigh the entries. A target that is a folder means "under
// its own name", and with several entries it must be one; otherwise it is the new path of a single
// entry. The pool tells whether it is a folder, following links: a link to a folder is a folder, a
// dangling one is not.
void Panels::Batch::begin(std::shared_ptr<Meter> meter) {
    meter_ = std::move(meter);

    meter_->doing = action_;
    meter_->now.reset();
    meter_->at = 0;
    meter_->many = these_.size();
    meter_->sums.clear();

    weigh();

    if (action_ == Action::erase) {
        step();

        return;
    }

    const auto self = shared_from_this();
    const std::filesystem::path target = to_;

    panels_.tend(talcite::fs::kind(target)
                     .then([target](talcite::fs::Kind kind) -> talcite::Promise<talcite::fs::Kind> {
                         if (kind != talcite::fs::Kind::link) return talcite::ready(kind);

                         return talcite::fs::canonical(target).then(
                             [](std::filesystem::path real) { return talcite::fs::kind(real); });
                     })
                     .here()
                     .then([self](talcite::fs::Kind kind) {
                         if (self->over_) return;

                         self->into_ = kind == talcite::fs::Kind::folder || self->these_.size() > 1;

                         self->step();
                     })
                     .recover([self](const std::exception&) {
                         if (self->over_) return;

                         self->into_ = self->these_.size() > 1;

                         self->step();
                     }),
                 {});
}

// Sends the pool to weigh the entries while the job already runs: the walk reads only the folders'
// listings, so it is short beside the copying, and the bar counts entries until it answers. A walk
// that fails leaves the count by entries; the job does not depend on it.
void Panels::Batch::weigh() {
    const std::weak_ptr<Batch> weak = weak_from_this();

    // Weakly, because the job holds this promise: a strong hold would tie the two together.
    weighing_ = weighed(std::make_shared<const Paths>(these_), 0, {})
                    .then([](Weights got) { return summed(got); })
                    .here()
                    .then([weak](Weights got) {
                        const std::shared_ptr<Batch> self = weak.lock();

                        if (!self || self->over_ || got.size() != self->these_.size() + 1) return;

                        self->meter_->sums = std::move(got);
                    })
                    .recover([](const std::exception&) {});
}

// Stops the job: it ends as after the last entry, and letting go of the running operation there
// cancels it (talcite removes a half-copied file). Once the job is over, this does nothing.
void Panels::Batch::aborted() { finish(); }

// One step of the job: the next file, or the end. The job checks whether the target exists itself
// before it starts, because telling "the target already exists" from other failures by the text of
// `what()` would be guesswork. Someone may plant a file between the check and the copy; then
// `fs::Conflict::fail` refuses, the error window comes up, and Retry asks the right question.
// Midnight Commander has the same race and the same way out.
//
// Skipping all is not a loop: every skipped file is one turn of the drawing loop, because the
// answer about the target comes from the pool. That builds no deep stack, since each step returns
// through `here()`.
void Panels::Batch::step() {
    if (over_) return;

    if (at_ >= these_.size()) {
        finish();

        return;
    }

    const std::filesystem::path from = these_[at_];

    meter_->at = at_;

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
                return talcite::ready();

            return talcite::fs::equivalent(from, to).then([looked, from](bool same) {
                looked->same = same;

                return talcite::fs::entry(from).then([looked](talcite::fs::Entry mine) { looked->mine = std::move(mine); });
            });
        });

    panels_.tend(std::move(asked)
                     .here()
                     .then([self, looked, from, to] {
                         if (self->over_) return;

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
                     .recover([self, from](const std::exception& why) {
                         if (self->over_) return;

                         self->troubled(from, why.what());
                     }),
                 {});
}

// Runs one operation as a single promise together with its continuation, which the meter holds. In
// talcite, cancelling the tail reaches the source, so the operation need not be held separately,
// and a cancelled one runs none of the continuation. A job that is over touches the meter no more:
// by then it may belong to the next job in the queue. Whatever the ending, the folder the step wrote
// to is read again once the operation has really stopped (`Revisit`).
void Panels::Batch::act(std::filesystem::path from, std::filesystem::path to, talcite::fs::Conflict how) {
    const auto self = shared_from_this();

    talcite::Promise<void> what = action_ == Action::erase ? talcite::fs::erase(from)
                                  : action_ == Action::move ? talcite::fs::move(from, to, how)
                                                            : talcite::fs::copy(from, to, how);

    const std::filesystem::path touched = action_ == Action::erase ? from.parent_path() : to.parent_path();

    // The meter reads the progress of the chain, which follows the operation's own. It lets go of the
    // chain when the operation settles: an ended chain would count as a whole entry on top of the
    // ones behind it, and the job and the chain would hold each other.
    meter_->now = std::move(what)
                      .here()
                      .then([self] {
                          if (self->over_) return;

                          self->meter_->now.reset();

                          ++self->at_;

                          self->step();
                      })
                      .recover([self, from](const std::exception& why) {
                          if (self->over_) return;

                          self->meter_->now.reset();

                          self->troubled(from, why.what());
                      })
                      .finally(Revisit{panels_.life_, &panels_, touched});
}

// The target already exists. The choices are the ones Midnight Commander offers: what to do with
// this one and with all of them, or stop. The buttons say what they do (Skip, Overwrite, Skip all,
// Overwrite all, Abort) and the window states one fact instead of asking two questions, so nobody
// has to work out that None means skipping the rest. Skip comes first and is the default: unlike in
// Midnight Commander, Enter pressed out of habit loses nothing. Append, Reget and the choices by date or size
// are left out: nothing could handle them, and a button that lies is worse than none.
// Abort ends this job; the jobs waiting behind it go on, and stopping them all is the separate
// action of the screen (`Panels::halt`).
void Panels::Batch::clashed(const Looked& looked) {
    const Lang& said = Lang::instance();

    const std::string text = sided(said.get("clash", "new"), looked.mine) + "\n" +
                             sided(said.get("clash", "existing"), looked.theirs) + "\n\n" +
                             said.get("clash", "exists");

    const auto self = shared_from_this();
    const auto asked = std::make_shared<Question>(said.get(key(action_), "title"), text, true,
                                                  std::vector<const char*>{"skip", "overwrite", "skipall", "overwriteall", "abort"});
    const std::weak_ptr<Question> weak = asked;

    asked->keep(asked->on<talcite::ui::CloseEvent>([self, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        // Esc closes the question without an answer, and that is Abort, as in Midnight Commander;
        // otherwise the job would wait forever and hold up the queue behind it.
        if (!one || !one->changed()) {
            self->finish();

            return false;
        }

        const std::string told = one->value();

        if (told == "overwrite") self->once_ = true;
        if (told == "skip" || told == "skipall") ++self->at_;
        if (told == "overwriteall") self->clash_ = Told::always;
        if (told == "skipall") self->clash_ = Told::never;

        if (told == "abort") self->finish();
        else self->step();

        return false;
    }));

    panels_.unbidden(asked);
}

// The operation failed. As in Midnight Commander, the window offers Ignore, Ignore all, Retry and
// Abort, and this is the only place where an error halfway does not end the whole job.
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

    asked->keep(asked->on<talcite::ui::CloseEvent>([self, weak](talcite::ui::CloseEvent&) {
        const auto one = weak.lock();

        // Esc closes the question without an answer, and that is Abort, as in Midnight Commander;
        // otherwise the job would wait forever and hold up the queue behind it.
        if (!one || !one->changed()) {
            self->finish();

            return false;
        }

        const std::string told = one->value();

        if (told == "ignoreall") self->failing_ = Told::always;
        if (told == "ignore" || told == "ignoreall") ++self->at_;

        if (told == "abort") self->finish();
        else self->step();

        return false;
    }));

    panels_.unbidden(asked);
}

// The end of the job, also of an aborted one. The marks stay: an entry that was moved or deleted
// leaves the panel by itself, and one that was skipped or failed stays marked, so the panel shows
// what was not done. The source folder is read again: a move changes it, while a step refreshes
// only the folder it wrote to (`Revisit` with `touched`), so the target already has its refresh and a
// second one would repeat the same read. The queue hears last, because it may hand the meter to the
// next job at once.
void Panels::Batch::finish() {
    if (over_) return;

    over_ = true;

    weighing_.reset();

    if (meter_) meter_->now.reset();

    panels_.revisit(from_);

    // Tells the mailroom about both folders: a mailbox that twa dropped files into or took them out
    // of asks for consent to the sync.
    panels_.mailroom_->looked(from_, Mailroom::Why::written);

    if (action_ != Action::erase) panels_.mailroom_->looked(into_ ? to_ : to_.parent_path(), Mailroom::Why::written);

    panels_.queue_->ended();
}

// An empty queue over the screen's jobs.
Panels::Queue::Queue(Panels& panels) : panels_(panels) {}

// A job joins the queue and starts at once when nothing runs.
void Panels::Queue::add(std::shared_ptr<Batch> one) {
    waiting_.push_back(std::move(one));

    if (running_ == nullptr) next();
    else meter_->waiting = waiting_.size();

    panels_.hauled();
}

// The running job has ended; the next one in line takes its place. The job calls this as the last
// thing it does, and it is still held by the continuation that called it.
void Panels::Queue::ended() {
    running_.reset();

    next();

    panels_.hauled();
}

// Stops everything: the waiting jobs are dropped and the running one is aborted. The local copy
// keeps the running job alive while it ends, because its end takes it out of the queue.
void Panels::Queue::halt() {
    waiting_.clear();

    meter_->waiting = 0;

    if (const std::shared_ptr<Batch> one = running_) one->aborted();

    panels_.hauled();
}

// Starts the first waiting job, or leaves the meter idle when none waits, so the hint line has
// nothing to show.
void Panels::Queue::next() {
    if (waiting_.empty()) {
        running_.reset();

        meter_->doing.reset();
        meter_->now.reset();
        meter_->sums.clear();
        meter_->waiting = 0;

        return;
    }

    running_ = std::move(waiting_.front());

    waiting_.pop_front();

    meter_->waiting = waiting_.size();

    const std::shared_ptr<Batch> one = running_;

    one->begin(meter_);
}

// The progress of the queue at the right end of the hint line: what runs, which entry of how many,
// the bytes carried for copying and moving, the bar with its percentage, and how many jobs wait.
// The text and the bar are its children, so they take their colors from the skin like any other
// node: the text those of the hint line it stands in, the bar its own.
Underway::Underway(std::shared_ptr<const Meter> meter)
    : meter_(std::move(meter)), text_(std::make_shared<talcite::ui::Span>(std::string{})),
      bar_(std::make_shared<talcite::ui::Gauge>(barred)) {
    text_->role("twa.hint");

    children().add(text_);
    children().add(bar_);
}

// The text and the bar.
int Underway::capacity() const { return 2; }

// Nothing while the queue is idle, so the hint line's sentence has the whole row; otherwise the text,
// a space and the bar.
talcite::ui::Size Underway::wants(talcite::ui::Size room) const {
    if (!meter_->doing.has_value() || room.high <= 0) return {};

    return {std::min(room.wide, talcite::measured(said()).wide + 1 + barred), 1};
}

// A beat of the screen's schedule every 100 ms while something runs, so the bar moves while the pool
// copies. An idle row takes no room and is not drawn, so the beat ends itself once the queue is idle.
void Underway::beating() {
    if (!meter_->doing.has_value()) {
        beat_.stop();

        return;
    }

    if (beat_.active()) return;

    if (talcite::ui::Root* const top = root())
        beat_ = top->schedule().every(std::chrono::milliseconds{100}, [this] {
            if (!meter_->doing.has_value()) beat_.stop();
        });
}

// Reads the meter on every frame. When the row is too narrow for both, the bar keeps its place at the
// right and the text gives way on the left.
talcite::View Underway::paint(talcite::ui::Size given, talcite::ui::Area seen) {
    beating();

    talcite::View made{seen.size};

    made.clear({{0, 0}, seen.size});

    if (!meter_->doing.has_value() || given.wide <= 0 || given.high <= 0) return made;

    text_->text(said());
    bar_->part(share(*meter_));

    const int bar = std::min(barred, given.wide);
    const int text = std::max(0, given.wide - bar - 1);

    const std::array<talcite::ui::Area, 2> put{{{{0, 0}, {text, 1}}, {{given.wide - bar, 0}, {bar, 1}}}};
    const std::array<std::shared_ptr<talcite::ui::Node>, 2> parts{text_, bar_};

    for (std::size_t which = 0; which < 2; ++which) {
        const talcite::ui::Area part = talcite::ui::Area::crossed(seen, put[which]);

        made.draw(parts[which]->render(put[which], part - put[which].at), part.at - seen.at);
    }

    return made;
}

// The text before the bar: "Copying 3/12 · 12.4 GiB of 41.0 GiB · +1 waiting". The bytes come once
// the pool has weighed the entries, and only for carrying; deleting counts entries.
std::string Underway::said() const {
    const Meter& meter = *meter_;

    if (!meter.doing.has_value()) return {};

    const Lang& words = Lang::instance();

    const std::size_t shown = std::min(meter.at + 1, meter.many);

    std::string made = filled(words.get("queue", worded(*meter.doing)),
                              {std::to_string(shown), std::to_string(meter.many)});

    if (*meter.doing != Operation::erase)
        if (const auto bytes = borne(meter))
            made += " · " + filled(words.get("queue", "bytes"), {spoken(bytes->first), spoken(bytes->second)});

    if (meter.waiting > 0) made += " · " + filled(words.get("queue", "waiting"), {std::to_string(meter.waiting)});

    return made;
}

}
