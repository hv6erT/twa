#include "batch.hpp"
#include "mailroom.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/gauge.hpp"
#include "talcite/promise.hpp"
#include "talcite/root.hpp"
#include "talcite/snapshot.hpp"
#include "talcite/span.hpp"
#include "twa/clash.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/places.hpp"
#include "twa/shelf.hpp"
#include "twa/sizes.hpp"
#include "archives.hpp"
#include "cells.hpp"
#include "journal.hpp"
#include "messages.hpp"
#include "pacing.hpp"
#include "troubles.hpp"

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
// The panels show the queue too. An entry waiting for its turn is dimmed in both panels (`queued`),
// whichever job it waits in; the entry under way looks as usual, and the bar tells about it; an
// entry done loses its mark at once, as in Midnight Commander, while one skipped or failed keeps
// it, so at the end the marks are what was not done. Insert on a waiting entry takes it out of its
// job (`withdrawn`), the bar and the count following.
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

// A step of the panels' history as it came about: a copy with the pieces it left at its place, a
// move or rename with the trace of what it left there. Read on the pool.
talcite::Promise<shelf::Step> made_of(shelf::Step intent) {
    if (const auto* one = std::get_if<shelf::Copied>(&intent)) {
        return shelf::pieces_at(one->at).then([copied = *one](shelf::Inventory pieces) mutable {
            copied.pieces = std::move(pieces);

            return shelf::Step{std::move(copied)};
        });
    }

    if (const auto* one = std::get_if<shelf::Moved>(&intent))
        return talcite::run(talcite::io(), [moved = *one] { return shelf::left(shelf::Step{moved}, moved.to); });

    return talcite::ready(std::move(intent));
}

// One operation with its place in the panels' history (`book`): the intent of the step goes there
// before `operate` starts it, what came about after it ends, and a refusal, with its reason, before
// the failure goes on to the job. The operation is what the chain follows, so the bar moves with
// its bytes. A cancelled operation writes no outcome: closing the entry settles it as not done.
template <typename Operate>
talcite::Promise<void> logged(std::shared_ptr<shelf::Logbook> book, std::size_t top, shelf::Step intent, std::filesystem::path place,
                              Operate operate) {
    const auto at = std::make_shared<std::optional<shelf::Address>>();

    return book->intended(top, intent)
        .then([at, operate = std::move(operate)](std::optional<shelf::Address> got) mutable {
            *at = got;

            return operate();
        })
        .then([book, at, intent] { return made_of(intent).then([book, at](shelf::Step made) { return book->done(*at, std::move(made)); }); })
        .recover([book, at, place](const std::exception& why) {
            const std::exception_ptr failure = std::current_exception();

            return book->missed(*at, shelf::Missed{place, shelf::Amiss::refused, why.what()}).then([failure] { std::rethrow_exception(failure); });
        });
}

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

// The weights of entries of an archive, by the rule of `weighed`, from the archive alone: a member
// file its bytes, a folder the bytes of the files under it plus a step for each member under it and
// one for itself. The entries lie in one folder of the archive, seen through `place`, so one pass
// over the members finds each member's entry by the first part of its name below that folder.
[[nodiscard]] Weights weighed_in(const talcite::archive::Archive& archive, const std::filesystem::path& place, const Paths& these) {
    Weights made(these.size(), Weight{0, 1});

    if (these.empty()) return made;

    const std::filesystem::path folder = archives::inner_of(place, these.front().parent_path());

    std::map<std::filesystem::path, std::size_t> index;

    for (std::size_t at = 0; at < these.size(); ++at) index.emplace(these[at].filename(), at);

    for (const talcite::archive::Member& each : archive.members()) {
        const std::filesystem::path below = folder.empty() ? each.name : each.name.lexically_relative(folder);

        if (below.empty() || *below.begin() == "..") continue;

        const auto found = index.find(*below.begin());

        if (found == index.end()) continue;

        Weight& sum = made[found->second];

        if (std::next(below.begin()) != below.end()) ++sum.steps;

        if (each.kind == talcite::fs::Kind::file) sum.bytes += each.size;
    }

    return made;
}

// What a weight counts for the share: bytes and steps for carrying, steps alone for deleting. A sum
// of weights counts as the sum of what they count.
[[nodiscard]] double counted(const Weight& one, Operation doing) {
    if (doing == Operation::erase) return static_cast<double>(one.steps);

    return static_cast<double>(one.bytes) + static_cast<double>(one.steps);
}

// The share of the running job that is done. A job of a plan counts by its tally: the whole plan,
// weighed by the bytes and steps of its steps (`Tally::share`), or, in a chain of plans such as a
// return in the history, the plans behind it plus the share of the current one, each plan with its
// weight when the chain knows them (`Meter::sums`). A batch counts the entries behind it plus the
// share of the current one, which the operation itself reports, unless it carries only a part of
// the entry (a task of a merged folder: `Meter::inner`). With the weights known, every entry counts
// with its weight, so one large film moves the bar as much as it takes time; until the pool has
// weighed them, every entry counts as one.
[[nodiscard]] double share(const Meter& meter) {
    if (meter.tally) {
        const double now = std::clamp(meter.tally->share(), 0.0, 1.0);

        if (meter.many == 0) return now;

        const std::size_t at = std::min(meter.at, meter.many);

        if (meter.sums.size() != meter.many + 1)
            return std::min(1.0, (static_cast<double>(at) + now) / static_cast<double>(meter.many));

        const double whole = counted(meter.sums.back(), Operation::copy);

        double done = counted(meter.sums[at], Operation::copy);

        if (at < meter.many) done += (counted(meter.sums[at + 1], Operation::copy) - counted(meter.sums[at], Operation::copy)) * now;

        return whole <= 0.0 ? 0.0 : std::min(1.0, done / whole);
    }

    if (meter.many == 0 || !meter.doing.has_value()) return 0.0;

    const double now = meter.now && !meter.inner ? meter.now->progress().fraction() : 0.0;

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

    const double now = meter.now && !meter.inner ? meter.now->progress().fraction() : 0.0;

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

// The entry of the running job the hint line counts, from one, and how many there are: a job of a
// plan counts the items of its tally, or the plans of a chain (`Meter::many`), a batch its entries.
[[nodiscard]] std::pair<std::size_t, std::size_t> reached(const Meter& meter) {
    if (meter.tally) {
        const std::size_t whole = meter.many > 0 ? meter.many : meter.tally->whole.load();
        const std::size_t done = meter.many > 0 ? meter.at : meter.tally->done.load();

        return {std::min(done + 1, std::max<std::size_t>(whole, 1)), whole};
    }

    return {std::min(meter.at + 1, meter.many), meter.many};
}

// The word of a folder in a sentence: its own name, or the whole path for the root of a drive,
// which has none.
std::string folder_named(const std::filesystem::path& folder) {
    const std::filesystem::path name = folder.filename();

    return talcite::fs::to_string(name.empty() ? folder : name);
}

}

// The running sums of the weights: before every entry, and of all of them at the end, one more
// than the entries. The bar asks for the share on every frame, and the sums answer it in two looks
// however many entries the job has; a batch makes them when the pool has weighed its entries, and
// again when an entry is taken out of it; a return in the history makes them from its entries.
std::vector<Weight> summed(const std::vector<Weight>& each) {
    std::vector<Weight> made(each.size() + 1, Weight{0, 0});

    for (std::size_t at = 0; at < each.size(); ++at)
        made[at + 1] = Weight{made[at].bytes + each[at].bytes, made[at].steps + each[at].steps};

    return made;
}

// A job of the queue: copying, moving or deleting entries (`Batch`), carrying out a plan
// (`Carriage`), going back in a library's history (`Return`), and whatever else writes to the disk
// in its turn. The queue starts it (`begin`), and the job tells the queue when it has ended
// (`Queue::ended`); Cancel beside the bar and Stop abort it (`aborted`). The entries a job names
// wait dimmed in the panels until it takes them (`entries`, `withdrawn`, `released`). A job on a
// library names its root (`library`), so the library takes no second plan meanwhile.
Panels::Job::~Job() = default;

// The entries the job names: none for a job that works on a library or a mailbox as a whole (a
// return, an undo, a delivery), which dims nothing in the panels.
const std::vector<std::filesystem::path>& Panels::Job::entries() const {
    static const std::vector<std::filesystem::path> none;

    return none;
}

// An entry the person took back out of the job before its turn; a job without entries has none to
// give up.
void Panels::Job::withdrawn(const std::filesystem::path&) {}

// The entries stop waiting dimmed; a job without entries has nothing to release.
void Panels::Job::released() {}

// Whether the job takes its entries (`entries`) away from where they lie, moving or deleting them,
// until it ends; a job that only copies does not.
bool Panels::Job::taking() const { return false; }

// Whether the job brings its entries into a library with a plan, until it ends.
bool Panels::Job::bringing() const { return false; }

// The program is to end: the job stops safely, the part it works on now finishing or taken back
// and the rest not begun. A job of a plan already stops so when aborted: its execution ends the
// item under way, takes back one that missed, and writes the end into the history.
void Panels::Job::closing() { aborted(); }

// The work of the job now, held so the queue can make it rest: the job hands what it runs through
// here and runs the view it gets. A job told to rest before its work began (`rested`) has the work
// rest from its start.
talcite::Promise<void> Panels::Job::paced(talcite::Promise<void> work) {
    running_ = std::move(work).share();
    pause_ = resting_ ? running_->pause() : talcite::Pause{};

    return running_->view();
}

// The queue yields to the person (`on`) or goes on: the job's work rests at its places of rest (a
// copy between its pieces) or goes on from there; work the job starts later follows.
void Panels::Job::rested(bool on) {
    resting_ = on;
    pause_ = on && running_ ? running_->pause() : talcite::Pause{};
}

// The job lets go of its work, so the one who runs the view is its only holder and letting go of
// the view cancels it. The queue does it as the screen goes: the work's own continuations may hold
// the job, and the job its work.
void Panels::Job::unpaced() {
    pause_ = talcite::Pause{};
    running_.reset();
}

// The meter of no job: what the last one wrote goes, so the next one starts from nothing and the
// hint line shows nothing while the queue is idle. How many jobs wait and when the running one
// began are the queue's, and stay.
void Meter::cleared() {
    doing.reset();
    tally.reset();
    prepared.reset();
    word = nullptr;
    preparing = nullptr;
    now.reset();
    inner = false;
    at = 0;
    many = 0;
    sums.clear();
}

// The word of the operation in `Lang`, for the menus and the drop that build their questions.
const char* Panels::Batch::key(Operation one) { return worded(one); }

// A job over `these`. Erasing has no target, so the source folder stands in for it. A copy out of
// an archive (`archive`) has the members' paths through `place` (the path through which the
// archive is seen: its file, or the path through an outer archive) as its entries.
Panels::Batch::Batch(Panels& panels, Operation action, std::vector<std::filesystem::path> these, std::filesystem::path to,
                     talcite::archive::Archive archive, std::filesystem::path place)
    : panels_(panels), action_(action), archive_(std::move(archive)), place_(std::move(place)), these_(std::move(these)), to_(std::move(to)) {
    if (!these_.empty()) from_ = these_.front().parent_path();

    // Several entries go into the target as a folder; this holds also when Insert has taken all but
    // one of them out before the job's turn.
    plural_ = these_.size() > 1;

    if (action_ == Operation::erase) {
        to_ = from_;
        into_ = true;
    }
}

// Puts a job into the queue; it starts when the jobs before it have ended.
void Panels::Batch::start(Panels& panels, Operation action, std::vector<std::filesystem::path> these,
                          std::filesystem::path to) {
    if (these.empty()) return;

    panels.queue_->add(std::make_shared<Batch>(panels, action, std::move(these), std::move(to)));
}

// Puts a job into the queue that extracts `these`, members of the archive by their paths through
// `place`, to `to`, as a copy carries files: the same questions about the target, the same bar.
void Panels::Batch::unpack(Panels& panels, talcite::archive::Archive archive, std::filesystem::path place,
                           std::vector<std::filesystem::path> these, std::filesystem::path to) {
    if (these.empty() || !archive.held()) return;

    panels.queue_->add(
        std::make_shared<Batch>(panels, Operation::copy, std::move(these), std::move(to), std::move(archive), std::move(place)));
}

// The word of the job in `Lang`: the operation's, or "unpack" for a copy out of an archive.
const char* Panels::Batch::word() const { return archive_.held() ? "unpack" : worded(action_); }

// The job's turn has come. The meter is the queue's, the one the hint line reads; the job writes
// its count into it and sends the pool to weigh the entries, remembering which weighed entry each
// of its entries is (`origin_`), since Insert may take entries out while the pool weighs. A target
// that is a folder means "under its own name", and with several entries it must be one; otherwise
// it is the new path of a single entry. The pool tells whether it is a folder, following links: a
// link to a folder is a folder, a dangling one is not.
void Panels::Batch::begin(std::shared_ptr<Meter> meter) {
    meter_ = std::move(meter);

    meter_->doing = action_;
    meter_->word = archive_.held() ? word() : nullptr;
    meter_->now.reset();
    meter_->at = 0;
    meter_->many = these_.size();
    meter_->sums.clear();

    origin_.resize(these_.size());
    std::iota(origin_.begin(), origin_.end(), std::size_t{0});

    weigh();

    if (action_ == Operation::erase) {
        for (std::size_t at = 0; at < these_.size(); ++at) tasks_.push_back(Task{these_[at], {}, at});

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

                         self->aimed(kind == talcite::fs::Kind::folder || self->plural_);
                     })
                     .recover([self](const std::exception&) {
                         if (self->over_) return;

                         self->aimed(self->plural_);
                     }),
                 {});
}

// Sends the pool to weigh the entries while the job already runs: the walk reads only the folders'
// listings, so it is short beside the copying, and the bar counts entries until it answers. A walk
// that fails leaves the count by entries; the job does not depend on it.
void Panels::Batch::weigh() {
    // An archive knows its members' sizes: nothing to ask the pool.
    if (archive_.held()) {
        weights_ = weighed_in(archive_, place_, these_);

        resummed();

        return;
    }

    const std::weak_ptr<Batch> weak = weak_from_this();

    // Weakly, because the job holds this promise: a strong hold would tie the two together.
    weighing_ = weighed(std::make_shared<const Paths>(these_), 0, {})
                    .here()
                    .then([weak](Weights got) {
                        const std::shared_ptr<Batch> self = weak.lock();

                        if (!self || self->over_) return;

                        self->weights_ = std::move(got);
                        self->resummed();
                    })
                    .recover([](const std::exception&) {});
}

// The running sums for the meter from the weights of the entries the job still has: an entry taken
// out leaves its weight out of the whole. Until the pool has weighed them there is nothing to sum.
void Panels::Batch::resummed() {
    if (weights_.empty() || !meter_) return;

    Weights kept;

    for (const std::size_t one : origin_) {
        if (one >= weights_.size()) {
            meter_->sums.clear();

            return;
        }

        kept.push_back(weights_[one]);
    }

    meter_->sums = summed(kept);
}

// Takes a waiting entry out of the job: one the job has not started, so its task, if the job has
// made them already, has done nothing. The tasks after it close up, and the count and the sums of
// the meter follow, when the job runs. An entry under way or done is not waiting and stays.
void Panels::Batch::withdrawn(const std::filesystem::path& one) {
    if (over_ || begun_ >= these_.size()) return;

    const auto found = std::find(these_.begin() + static_cast<std::ptrdiff_t>(begun_), these_.end(), one);

    if (found == these_.end()) return;

    const auto at = static_cast<std::size_t>(found - these_.begin());

    these_.erase(found);

    if (at < origin_.size()) origin_.erase(origin_.begin() + static_cast<std::ptrdiff_t>(at));

    std::erase_if(tasks_, [at](const Task& each) { return each.top == at; });

    for (Task& each : tasks_)
        if (each.top > at) --each.top;

    if (meter_) {
        meter_->many = these_.size();

        resummed();
    }

    panels_.queued(one, false);
}

// Moving and deleting take the job's entries away until the job ends.
bool Panels::Batch::taking() const { return action_ != Operation::copy; }

// The job in a sentence of the question before quitting: a single entry by its name, several by
// their count and the folder they go into (or are deleted from).
std::string Panels::Batch::described() const {
    const Lang& said = Lang::instance();
    const char* one = word();

    if (!plural_ && !these_.empty()) return filled(said.get("leave", one), {talcite::fs::to_string(these_.front().filename())});

    const char* many = archive_.held() ? "unpacks" : action_ == Operation::copy ? "copies" : action_ == Operation::move ? "moves" : "erases";

    return filled(said.counted(these_.size(), "leave", many), {std::to_string(these_.size()), folder_named(to_)});
}

// The program is to end: the entry under way finishes, since a half-moved folder, a merge cut in
// two or a folder half deleted cannot be taken back, and the next one does not start (`step`). A
// question the entry would still ask ends the job as Abort would (`asked`, `troubled`): it would
// stand over the window that waits for the job, and nobody would answer it. A question standing
// now cannot be: its window takes F10 and the clicks before the question of quitting comes.
void Panels::Batch::closing() {
    if (over_) return;

    closing_ = true;
}

// The entries the job has not started stop waiting: the job ended before them, or it was dropped
// from the queue before its turn.
void Panels::Batch::released() {
    for (std::size_t at = begun_; at < these_.size(); ++at) panels_.queued(these_[at], false);

    begun_ = these_.size();
}

// The entry the job worked on is done with: it is no longer under way. Its mark went when the job
// took it (`Panels::queued`).
void Panels::Batch::settled() {
    if (*settling_ < these_.size()) panels_.underway(these_[*settling_], false);

    settling_.reset();
}

// Stops the job: it ends as after the last entry, and letting go of the running operation there
// cancels it (talcite removes a half-copied file). Once the job is over, this does nothing.
void Panels::Batch::aborted() { finish(); }

// The target is known: a folder means every entry goes under its own name, otherwise the single
// entry takes the target's path. The tasks follow, one per entry, and the first step; when the
// panels keep a history, the job's entry in it is opened first (`shelf::Logbook`).
void Panels::Batch::aimed(bool into) {
    into_ = into;

    for (std::size_t at = 0; at < these_.size(); ++at) tasks_.push_back(Task{these_[at], into_ ? to_ / these_[at].filename() : to_, at});

    if (panels_.panel_history_.empty()) {
        step();

        return;
    }

    const auto self = shared_from_this();

    panels_.tend(shelf::Logbook::opened(shelf::History{panels_.panel_history_, codecs::json()},
                                        action_ == Operation::move ? shelf::Cause::move : shelf::Cause::copy, these_.size())
                     .here()
                     .then([self](std::shared_ptr<shelf::Logbook> made) {
                         if (self->over_) {
                             self->panels_.tend(made->closed(shelf::Ended::aborted), {});

                             return;
                         }

                         self->logbook_ = std::move(made);
                         self->step();
                     }),
                 {});
}

// One step of the job: the next task, or the end. A task is an entry from the job's list or, when
// a folder lands on a folder, one of its entries; the meter counts the job's own entries, so the
// entries of a merged folder move the bar within their folder's share. The job checks whether the
// target exists itself before it starts, because telling "the target already exists" from other
// failures by the text of `what()` would be guesswork. Someone may plant a file between the check
// and the copy; then `fs::Conflict::fail` refuses, the error window comes up, and Retry asks the
// right question. Midnight Commander has the same race and the same way out.
//
// Skipping is not a loop: every skipped file is one turn of the drawing loop, because the answer
// about the target comes from the pool. That builds no deep stack, since each step returns through
// `here()`.
void Panels::Batch::step() {
    if (over_) return;

    // The entry worked on is done when the next task belongs to another one, or none is left; a
    // retried task and the tasks of a merged folder belong to the same entry.
    if (settling_ && (tasks_.empty() || tasks_.front().top != *settling_)) settled();

    // A job closing ends between its entries (`closing`). Only a job out of tasks is whole.
    if (tasks_.empty() || (closing_ && !settling_)) {
        whole_ = tasks_.empty();

        finish();

        return;
    }

    current_ = std::move(tasks_.front());

    tasks_.pop_front();

    const Task task = current_;

    // A new entry starts: it no longer waits but is under way, dimmed until it is done.
    if (!settling_) {
        settling_ = task.top;
        begun_ = task.top + 1;

        panels_.queued(these_[task.top], false);
        panels_.underway(these_[task.top], true);
    }

    meter_->at = task.top;
    meter_->inner = task.inner;

    if (action_ == Operation::erase) {
        act(task.from, {}, talcite::fs::Conflict::fail);

        return;
    }

    const auto self = shared_from_this();

    // A folder whose entries were moved out of it goes when nothing is left in it; one that kept a
    // skipped entry stays, and that is no failure.
    if (task.sweep) {
        panels_.tend(talcite::fs::unmade(task.from)
                         .here()
                         .then([self] { self->step(); })
                         .recover([self](const std::exception&) {
                             if (self->over_) return;

                             self->step();
                         }),
                     {});

        return;
    }

    panels_.tend(looked_at(task, panels_.readers_.meta, archive_, place_)
                     .here()
                     .then([self, task](const Facing& facing) {
                         if (self->over_) return;

                         self->faced(task, facing);
                     })
                     .recover([self, task](const std::exception& why) {
                         if (self->over_) return;

                         self->troubled(task.from, why.what());
                     }),
                 {});
}

namespace {

// The entries of a folder; an unreadable folder has none here, and the step that needs it says why.
talcite::Promise<std::vector<talcite::fs::Entry>> listed_in(std::filesystem::path folder) {
    try {
        co_return co_await talcite::fs::list(folder);
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
        co_return std::vector<talcite::fs::Entry>{};
    }
}

// The paths of entries.
Paths paths_of(const std::vector<talcite::fs::Entry>& entries) {
    Paths made;

    for (const talcite::fs::Entry& one : entries) made.push_back(one.where);

    return made;
}

}

// What stands at the target of a task, found on the pool: nothing, the source itself, a folder
// under a folder (with the source's entries, for merging), or a clash, with both sides as the
// weighing sees them, whether their bytes are the same (read only when the sizes are equal) and the
// names taken in the target's folder.
struct Panels::Batch::Facing {
    bool there = false;
    bool itself = false;
    bool folders = false;
    Paths inside;
    shelf::Look incoming;
    shelf::Look present;
    std::optional<bool> same;
    std::vector<std::string> taken;
};

// Looks at the target of the task on the pool; see `Facing`. A member of an archive is looked at in
// the archive, without the disk: it is never the target itself, a folder's entries are its members,
// and what the clash window says of it is its name, size and time, since its content lies packed.
talcite::Promise<Panels::Batch::Facing> Panels::Batch::looked_at(Task task, codecs::Meta meta, talcite::archive::Archive archive,
                                                                  std::filesystem::path place) {
    Facing made;

    const talcite::fs::Entry theirs = co_await talcite::fs::entry(task.to);

    if (theirs.kind == talcite::fs::Kind::none) co_return made;

    made.there = true;

    if (archive.held()) {
        const std::filesystem::path inner = archives::inner_of(place, task.from);
        const std::optional<std::size_t> at = archive.found(inner);

        if (!at) throw std::runtime_error("The archive has no such member.");

        const talcite::archive::Member& mine = archive.members()[*at];

        if (mine.kind == talcite::fs::Kind::folder && theirs.kind == talcite::fs::Kind::folder) {
            made.folders = true;

            for (const std::size_t each : archive.within(inner)) made.inside.push_back(task.from / archive.members()[each].name.filename());

            co_return made;
        }

        const std::vector<talcite::fs::Entry> there = co_await listed_in(task.to.parent_path());

        for (const talcite::fs::Entry& one : there) made.taken.push_back(talcite::fs::to_string(one.where.filename()));

        made.incoming = shelf::Look{task.from.filename(), mine.size, mine.modified, std::nullopt, {}, mine.kind == talcite::fs::Kind::folder};
        made.present = co_await shelf::looked(theirs, paths_of(there), meta);

        co_return made;
    }

    made.itself = co_await talcite::fs::equivalent(task.from, task.to);

    if (made.itself) co_return made;

    const talcite::fs::Entry mine = co_await talcite::fs::entry(task.from);

    if (mine.kind == talcite::fs::Kind::folder && theirs.kind == talcite::fs::Kind::folder) {
        made.folders = true;
        made.inside = paths_of(co_await talcite::fs::list(task.from));

        co_return made;
    }

    const std::vector<talcite::fs::Entry> there = co_await listed_in(task.to.parent_path());
    const std::vector<talcite::fs::Entry> here = co_await listed_in(task.from.parent_path());

    for (const talcite::fs::Entry& one : there) made.taken.push_back(talcite::fs::to_string(one.where.filename()));

    made.incoming = co_await shelf::looked(mine, paths_of(here), meta);
    made.present = co_await shelf::looked(theirs, paths_of(there), meta);

    if (mine.kind == talcite::fs::Kind::file && theirs.kind == talcite::fs::Kind::file && mine.size == theirs.size) {
        const std::filesystem::path one = task.from;
        const std::filesystem::path two = task.to;

        made.same = co_await talcite::run(talcite::io(), [one, two] { return shelf::same_bytes(one, two); });
    }

    co_return made;
}

// What the pool found. Nothing at the target, or the source itself: the operation goes on, and for
// the source itself talcite refuses and says why, so such a copy cannot truncate the file to zero.
// A folder onto a folder merges, as in Windows Explorer; anything else is a clash.
void Panels::Batch::faced(const Task& task, const Facing& facing) {
    if (!facing.there || facing.itself) {
        act(task.from, task.to, talcite::fs::Conflict::fail);

        return;
    }

    if (facing.folders) {
        merged(task, facing.inside);

        return;
    }

    decided(task, facing);
}

// A folder lands on a folder of the same name: its entries go into the one there, each as a task of
// its own at the head of the line, so that every clash inside is asked about by itself. After
// moving, the source folder goes when the last of its entries has left it. Such a task carries a
// part of the job's entry, so the bar does not follow its operation (`Meter::inner`).
void Panels::Batch::merged(const Task& task, const Paths& inside) {
    if (action_ == Operation::move) tasks_.push_front(Task{task.from, {}, task.top, true, true});

    for (auto one = inside.rbegin(); one != inside.rend(); ++one) tasks_.push_front(Task{*one, task.to / one->filename(), task.top, false, true});

    step();
}

// A clash. Identical files are skipped without asking while the person wants that (on a move the
// source stays, and the end of the job counts them). For the clashes after the first one the
// person may have said to do the same, or to keep the better file: the better one replaces only
// when the other leads on nothing, and a file equal or worse is skipped; whatever is left is asked,
// identical files too when the person wants to see them.
// Replace is never repeated between a file and a folder, which only the window can decide.
void Panels::Batch::decided(const Task& task, const Facing& facing) {
    using Way = ClashDialog::Answer::Way;
    using Rest = ClashDialog::Answer::Rest;

    const bool kinds = facing.incoming.folder != facing.present.folder;
    const shelf::Weighing weighing = shelf::judged(facing.incoming, facing.present, facing.same);

    std::optional<Way> way;

    if (!kinds && identical_ && weighing.way == shelf::Weighing::Way::identical) {
        if (action_ == Operation::move) ++twins_;

        way = Way::skip;
    } else if (rest_ == Rest::same && repeated_ && !(kinds && *repeated_ == Way::replace)) {
        way = *repeated_;
    } else if (rest_ == Rest::better && !kinds) {
        way = ClashDialog::kept_better(weighing);
    }

    if (!way) {
        asked(task, facing);

        return;
    }

    ClashDialog::Answer answer;

    answer.way = *way;
    answer.incoming = shelf::numbered_aside(talcite::fs::to_string(task.to.filename()), facing.taken);
    answer.present = talcite::fs::to_string(task.to.filename());
    answer.rest = rest_;
    answer.identical = identical_;

    answered(task, answer);
}

// Opens the clash window. Its title is the operation's, with the entry's place in the job when the
// job has more than one; the row of the rest stands while more tasks wait, set as the job has it.
// Closing it without an answer (Esc) is Abort, as in Midnight Commander; otherwise the job would
// wait forever and hold up the queue behind it. Abort ends this job; the jobs waiting behind it go
// on, and stopping them all is the separate action of the screen (`Panels::halt`). A job that ended
// while the window stood (halted) takes no answer.
void Panels::Batch::asked(const Task& task, const Facing& facing) {
    if (closing_) {
        finish();

        return;
    }

    const Lang& said = Lang::instance();

    ClashDialog::Setting setting;

    setting.place = action_ == Operation::move ? ClashDialog::Place::move : ClashDialog::Place::copy;
    setting.title = said.get(word(), "title");

    if (these_.size() > 1) setting.counter = std::to_string(task.top + 1) + "/" + std::to_string(these_.size());

    setting.source = folder_named(task.from.parent_path());
    setting.target = folder_named(task.to.parent_path());
    setting.more = std::any_of(tasks_.begin(), tasks_.end(), [](const Task& one) { return !one.sweep; });
    setting.rest = rest_;
    setting.identical = identical_;
    setting.kinds = facing.incoming.folder != facing.present.folder;
    setting.proposed = shelf::numbered_aside(talcite::fs::to_string(task.to.filename()), facing.taken);

    const auto self = shared_from_this();
    const auto window = std::make_shared<ClashDialog>(std::move(setting), facing.incoming, facing.present, facing.same, facing.taken);
    const std::weak_ptr<ClashDialog> weak = window;

    window->keep(window->on<talcite::ui::CloseEvent>([self, weak, task](talcite::ui::CloseEvent&) {
        if (self->over_) return false;

        const auto one = weak.lock();
        const std::optional<ClashDialog::Answer> answer = one ? one->answer() : std::nullopt;

        if (!answer) {
            self->finish();

            return false;
        }

        self->rest_ = answer->rest;
        self->identical_ = answer->identical;
        self->repeated_ = answer->way;

        self->answered(task, *answer);

        return false;
    }));

    panels_.unbidden(window);
}

// Carries out the answer to a clash: Replace overwrites (talcite writes beside the target and
// swaps the two at the end, so a failure leaves the old file whole), Skip goes on, Abort ends the
// job, and Keep both renames.
void Panels::Batch::answered(const Task& task, const ClashDialog::Answer& answer) {
    using Way = ClashDialog::Answer::Way;

    switch (answer.way) {
        case Way::replace: act(task.from, task.to, talcite::fs::Conflict::overwrite); return;
        case Way::skip: step(); return;
        // What is it… and To the trash stand only in a library's window; outside one, ending is
        // all an answer without a way can mean.
        case Way::abort:
        case Way::identity:
        case Way::trash: finish(); return;
        case Way::both: kept(task, answer.incoming, answer.present); return;
    }
}

// Keeps both: the file there first takes its new name when the person gave it one, then the new
// file comes under its own. Both renames refuse a name that has been taken in the meantime, and the
// error window says so. The rename of the file there goes into the job's entry of the panels'
// history too, so undoing the job gives it its name back.
void Panels::Batch::kept(const Task& task, const std::string& incoming, const std::string& present) {
    const std::filesystem::path folder = task.to.parent_path();
    const std::filesystem::path aside = folder / talcite::fs::from_string(incoming);

    if (present == talcite::fs::to_string(task.to.filename())) {
        act(task.from, aside, talcite::fs::Conflict::fail);

        return;
    }

    const auto self = shared_from_this();
    const std::filesystem::path renamed = folder / talcite::fs::from_string(present);

    const auto rename = [from = task.to, renamed] { return talcite::fs::rename(from, renamed, talcite::fs::Conflict::fail); };

    panels_.tend((logbook_ ? logged(logbook_, task.top, shelf::Step{shelf::Moved{task.to, renamed}}, task.to, rename) : rename())
                     .here()
                     .then([self, task, aside] {
                         if (self->over_) return;

                         // The old file has its new name now, so Retry aims at the new file's.
                         self->current_.to = aside;

                         self->act(task.from, aside, talcite::fs::Conflict::fail);
                     })
                     .recover([self, task](const std::exception& why) {
                         if (self->over_) return;

                         self->troubled(task.to, why.what());
                     }),
                 {});
}

// Runs one operation as a single promise together with its continuation, which the meter holds. In
// talcite, cancelling the tail reaches the source, so the operation need not be held separately,
// and a cancelled one runs none of the continuation. A job that is over runs nothing and touches
// the meter no more: by then it may belong to the next job in the queue. Whatever the ending, the
// folder the step wrote to is read again once the operation has really stopped (`Revisit`).
void Panels::Batch::act(std::filesystem::path from, std::filesystem::path to, talcite::fs::Conflict how) {
    if (over_) return;

    const auto self = shared_from_this();

    // What an extraction leaves out (unsafe, encrypted, links, unknown methods) comes back from the
    // pool here, and the end of the job tells it (`told_refused`).
    const auto left = std::make_shared<std::vector<talcite::archive::Member>>();

    const auto operate = [archive = archive_, place = place_, action = action_, left, from, to, how]() -> talcite::Promise<void> {
        if (archive.held())
            return archive.extracted({talcite::archive::Pick{archives::inner_of(place, from), to}}, how)
                .then([left](std::vector<talcite::archive::Member> got) { *left = std::move(got); });

        if (action == Operation::erase) return talcite::fs::erase(from);

        if (action == Operation::move) return talcite::fs::move(from, to, how);

        return talcite::fs::copy(from, to, how);
    };

    // With a history of the panels, a copy, an extraction or a move goes into the job's entry.
    talcite::Promise<void> what =
        !logbook_ || action_ == Operation::erase
            ? operate()
            : logged(logbook_, current_.top,
                     action_ == Operation::move ? shelf::Step{shelf::Moved{from, to}}
                                                : shelf::Step{shelf::Copied{from, to, {}, how == talcite::fs::Conflict::overwrite}},
                     action_ == Operation::move ? from : to, operate);

    const std::filesystem::path touched = action_ == Operation::erase ? from.parent_path() : to.parent_path();

    // The meter reads the progress of the chain, which follows the operation's own. It lets go of the
    // chain when the operation settles: an ended chain would count as a whole entry on top of the
    // ones behind it, and the job and the chain would hold each other.
    meter_->now = paced(std::move(what))
                      .here()
                      .then([self, left] {
                          if (self->over_) return;

                          self->meter_->now.reset();

                          self->refused_.insert(self->refused_.end(), left->begin(), left->end());

                          self->step();
                      })
                      .recover([self, from](const std::exception& why) {
                          if (self->over_) return;

                          self->meter_->now.reset();

                          self->troubled(from, why.what());
                      })
                      .finally(Revisit{panels_.life_, &panels_, touched});
}

// The operation failed. As in Midnight Commander, the window offers Ignore, Ignore all, Retry and
// Abort, and this is the only place where an error halfway does not end the whole job. Retry puts
// the failed task back at the head of the line.
void Panels::Batch::troubled(const std::filesystem::path& where, const std::string& why) {
    if (failing_ == Told::always) {
        step();

        return;
    }

    if (closing_) {
        finish();

        return;
    }

    const Lang& said = Lang::instance();

    const std::string text = filled(said.get("error", word()), {talcite::fs::to_string(where)}) + "\n" + why;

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
        if (told == "retry") self->tasks_.push_front(self->current_);

        if (told == "abort") self->finish();
        else self->step();

        return false;
    }));

    panels_.unbidden(asked);
}

// The end of the job, also of an aborted one. The entries done have lost their marks one by one
// (`settled`); the entry under way when the job was aborted and those it never reached keep theirs,
// and the ones never reached stop waiting (`released`). Identical files a move skipped are counted
// in the hint line, since their sources stay where they were and someone would wonder why. The
// source folder is read again: a move changes it, while a step refreshes only the folder it wrote
// to (`Revisit` with `touched`), so the target already has its refresh and a second one would
// repeat the same read. The job's entry of the panels' history closes, as done when the job ran
// out of tasks and as aborted otherwise. The queue hears last, because it may hand the meter to the
// next job at once.
void Panels::Batch::finish() {
    if (over_) return;

    over_ = true;

    // An entry cut short is no longer under way; its mark stays, as on what was not done.
    if (settling_) {
        if (*settling_ < these_.size()) panels_.underway(these_[*settling_], false);

        settling_.reset();
    }

    released();

    weighing_.reset();

    if (meter_) meter_->now.reset();

    if (logbook_) panels_.tend(std::exchange(logbook_, nullptr)->closed(whole_ ? shelf::Ended::done : shelf::Ended::aborted), {});

    if (twins_ > 0) panels_.announce(filled(Lang::instance().get("clash", "twins"), {std::to_string(twins_)}));

    told_refused();

    panels_.revisit(from_);

    // Tells the mailroom about both folders: a mailbox that twa dropped files into or took them out
    // of asks for consent to the sync.
    if (!archive_.held()) panels_.mailroom_->looked(from_, Mailroom::Why::written);

    if (action_ != Operation::erase) panels_.mailroom_->looked(into_ ? to_ : to_.parent_path(), Mailroom::Why::written);

    panels_.queue_->ended();
}

// At the end of an extraction, the members it left out, each with the reason, in a window: someone
// who unpacked an archive must learn that a part of it did not come out, and why. A long list ends
// with how many more there were.
void Panels::Batch::told_refused() {
    constexpr std::size_t most = 12;

    if (refused_.empty()) return;

    const Lang& said = Lang::instance();

    std::string text = filled(said.counted(refused_.size(), "unpack", "refused"), {std::to_string(refused_.size())});

    for (std::size_t at = 0; at < refused_.size() && at < most; ++at)
        text += "\n" + filled(said.get("archive", "skipped"), {refused_[at].stored, archives::refused(refused_[at].refusal)});

    if (refused_.size() > most) text += "\n" + filled(said.get("unpack", "more"), {std::to_string(refused_.size() - most)});

    (void)noted(*panels_.modals_, said.get("unpack", "title"), text, nullptr);
}

// An empty queue over the screen's jobs.
Panels::Queue::Queue(Panels& panels) : panels_(panels) {}

// The screen goes: the jobs let go of their work and the meter of the step it reads, so the
// screen's own hold on the work is the last and its going cancels the work. The step holds its job,
// and the job the meter: without that the three would keep one another.
Panels::Queue::~Queue() {
    if (running_) running_->unpaced();

    for (const std::shared_ptr<Job>& one : waiting_) one->unpaced();

    meter_->now.reset();
}

// The queue yields to the person (`on`), or goes on: the running job rests, and a job that starts
// meanwhile rests from its start (`Job::rested`). The hint line says the queue waits for the plan.
void Panels::Queue::rested(bool on) {
    if (resting_ == on) return;

    resting_ = on;
    meter_->resting = on;

    if (running_) running_->rested(on);
}

// A job joins the queue and starts at once when nothing runs. Its entries wait from now on, dimmed
// in the panels, until the job takes each of them.
void Panels::Queue::add(std::shared_ptr<Job> one) {
    for (const std::filesystem::path& each : one->entries()) panels_.queued(each, true);

    waiting_.push_back(std::move(one));

    if (running_ == nullptr) next();
    else meter_->waiting = waiting_.size();

    panels_.hauled();
}

// The running job has ended; the next one in line takes its place, and a result window that waited
// for the job may come (`Panels::due`). It comes before the queue says it is idle
// (`Panels::hauled`), which after Stop and quit ends the program: so it still finds twa waiting to
// quit, and does not come at all (`unbidden`). The job calls this as the last thing it does, and it
// is still held by the continuation that called it.
void Panels::Queue::ended() {
    running_.reset();
    ++finished_;

    next();

    panels_.due();
    panels_.hauled();
}

// Stops everything: the waiting jobs are dropped, their entries waiting no longer, and the running
// one is aborted; a result window that waited for a dropped job may come. The local copy keeps the
// running job alive while it ends, because its end takes it out of the queue.
void Panels::Queue::halt() {
    dropped();

    if (const std::shared_ptr<Job> one = running_) one->aborted();

    panels_.due();
    panels_.hauled();
}

// The program is to end: the waiting jobs are dropped, as by Stop, and the running one closes
// safely (`Job::closing`). Until it has ended the queue starts nothing: a job that joins meanwhile
// is dropped when it would start (`next`). The local copy keeps the job alive while it ends. As
// after a job's end (`ended`), a result window may come before the queue says it is idle.
void Panels::Queue::closing() {
    dropped();

    if (const std::shared_ptr<Job> one = running_) {
        closing_ = true;

        one->closing();
    }

    panels_.due();
    panels_.hauled();
}

// The waiting jobs leave the queue, their entries waiting no longer.
void Panels::Queue::dropped() {
    for (const std::shared_ptr<Job>& one : waiting_) one->released();

    waiting_.clear();

    meter_->waiting = 0;
}

// Cancel beside the bar, or its key: the running job is aborted, and the next one in line starts
// when it has ended, as after Abort in a question of the job. The local copy keeps the job alive
// while it ends.
void Panels::Queue::cancel() {
    if (const std::shared_ptr<Job> one = running_) one->aborted();
}

// Takes a waiting entry out of every job it waits in, and a waiting job left with nothing by it out
// of the queue, so the count of waiting jobs in the hint line follows, and a result window that
// waited for such a job may come. A job that names no entries (tidying up a library, a return in
// its history) has nothing to lose and stays.
void Panels::Queue::withdrawn(const std::filesystem::path& one) {
    if (running_) running_->withdrawn(one);

    std::erase_if(waiting_, [&one](const std::shared_ptr<Job>& each) {
        if (each->entries().empty()) return false;

        each->withdrawn(one);

        return each->entries().empty();
    });

    if (running_) meter_->waiting = waiting_.size();

    panels_.due();
}

// The entries jobs running or waiting will take away from here (`Job::taking`), gathered once, so a
// selection of thousands asks a set and not every job's list for each of its entries.
std::set<std::filesystem::path> Panels::Queue::taken() const {
    std::set<std::filesystem::path> made;

    const auto add = [&made](const std::shared_ptr<Job>& each) {
        if (each->taking()) made.insert(each->entries().begin(), each->entries().end());
    };

    if (running_) add(running_);

    std::for_each(waiting_.begin(), waiting_.end(), add);

    return made;
}

// The entries jobs running or waiting bring into a library (`Job::bringing`), gathered as `taken`
// gathers.
std::set<std::filesystem::path> Panels::Queue::brought() const {
    std::set<std::filesystem::path> made;

    const auto add = [&made](const std::shared_ptr<Job>& each) {
        if (each->bringing()) made.insert(each->entries().begin(), each->entries().end());
    };

    if (running_) add(running_);

    std::for_each(waiting_.begin(), waiting_.end(), add);

    return made;
}

// Whether a job running or waiting works on the library `where` lies in (`library`).
bool Panels::Queue::holds(const std::filesystem::path& where) const {
    const auto on = [&where](const std::shared_ptr<Job>& one) { return twa::within(where, one->library()); };

    return (running_ && on(running_)) || std::any_of(waiting_.begin(), waiting_.end(), on);
}

// Whether a drop-in into the library at `root` runs or waits (`Job::bringing`): its result window
// waits for it, so a chain of drop-ins ends in one window.
bool Panels::Queue::brings(const std::filesystem::path& root) const {
    const auto into = [&root](const std::shared_ptr<Job>& one) { return one->bringing() && one->library() == root; };

    return (running_ && into(running_)) || std::any_of(waiting_.begin(), waiting_.end(), into);
}

// The running job in a sentence (`described`), or nothing while the queue is idle.
std::string Panels::Queue::doing() const { return running_ ? running_->described() : std::string{}; }

// What the queue has not finished, a line for every job: the running one with the entry it counts
// now (`reached`), or only under way while it does not know yet how many it has (a drop-in that
// checks the room), then those that wait.
std::vector<std::string> Panels::Queue::unfinished() const {
    const Lang& said = Lang::instance();

    std::vector<std::string> made;

    if (running_) {
        const auto [now, whole] = reached(*meter_);

        made.push_back(whole == 0 ? filled(said.get("leave", "begun"), {running_->described()})
                                  : filled(said.get("leave", "now"), {running_->described(), std::to_string(now), std::to_string(whole)}));
    }

    for (const std::shared_ptr<Job>& one : waiting_) made.push_back(filled(said.get("leave", "waits"), {one->described()}));

    return made;
}

// Starts the first waiting job, with the moment it began on the meter (`Meter::since`: Cancel from
// the keyboard stops the work that began last), or leaves the meter idle when none waits, so the
// hint line has nothing to show. After closing (`closing`) nothing starts: what joined meanwhile
// goes.
void Panels::Queue::next() {
    meter_->cleared();

    if (closing_) {
        closing_ = false;

        dropped();
    }

    if (waiting_.empty()) {
        running_.reset();

        meter_->waiting = 0;

        return;
    }

    running_ = std::move(waiting_.front());

    waiting_.pop_front();

    meter_->waiting = waiting_.size();
    meter_->since = std::chrono::steady_clock::now();

    const std::shared_ptr<Job> one = running_;

    one->rested(resting_);
    one->begin(meter_);
}

// The progress of the queue at the right end of the hint line: what runs, which entry of how many,
// the bytes carried for copying and moving, the bar with its percentage, how many jobs wait, and
// Cancel, which stops the running job. The text, the bar and Cancel are its children, so they take
// their colors from the skin like any other node: the text those of the hint line it stands in, the
// bar its own, Cancel the role of a button in the hint line.
Underway::Underway(std::shared_ptr<const Meter> meter)
    : meter_(std::move(meter)), text_(std::make_shared<talcite::ui::Span>(std::string{})),
      bar_(std::make_shared<talcite::ui::Gauge>(barred)), cancel_(std::make_shared<talcite::ui::Span>(std::string{})) {
    text_->role("twa.hint");
    cancel_->role("twa.hint.button");

    children().add(text_);
    children().add(bar_);
    children().add(cancel_);
}

// The text, the bar and Cancel.
int Underway::capacity() const { return 3; }

// Nothing while the queue is idle, so the hint line's sentence has the whole row; otherwise the text,
// a space, the bar, a space and Cancel.
talcite::ui::Size Underway::wants(talcite::ui::Size room) const {
    if (!meter_->running() || room.high <= 0) return {};

    const int cancel = talcite::measured(cancelled()).wide;

    return {std::min(room.wide, talcite::measured(said(true)).wide + 1 + barred + 1 + cancel), 1};
}

// A beat of the screen's schedule every 100 ms while something runs, so the bar moves while the pool
// copies: each beat brings a frame, whose layout reads the meter anew and repaints the row only
// when it shows something else. An idle row takes no room and is not drawn, so the beat ends itself
// once the queue is idle.
void Underway::beating() {
    if (!meter_->running()) {
        beat_.stop();

        return;
    }

    if (beat_.active()) return;

    if (talcite::ui::Root* const top = root())
        beat_ = top->schedule().every(progress_beat, [this] {
            if (!meter_->running()) beat_.stop();
        });
}

// Reads the meter on every frame. When the row is too narrow for all three, Cancel and the bar keep
// their places at the right and the text gives way: first the bytes go from it, since the count
// and the jobs waiting say more, and then its end is cut.
void Underway::layout(talcite::ui::Size given) {
    beating();

    const std::array<std::shared_ptr<talcite::ui::Node>, 3> parts{text_, bar_, cancel_};

    if (!meter_->running() || given.wide <= 0 || given.high <= 0) {
        for (const std::shared_ptr<talcite::ui::Node>& one : parts) one->arrange({});

        return;
    }

    bar_->part(share(*meter_));
    cancel_->text(cancelled());

    const int cancel = std::min(talcite::measured(cancel_->text()).wide, given.wide);
    const int bar = std::min(barred, std::max(0, given.wide - cancel - 1));
    const int text = std::max(0, given.wide - cancel - bar - 2);

    const std::string whole = said(true);

    text_->text(talcite::measured(whole).wide <= text ? whole : said(false));

    const std::array<talcite::ui::Area, 3> put{{{{0, 0}, {text, 1}},
                                               {{given.wide - cancel - 1 - bar, 0}, {bar, 1}},
                                               {{given.wide - cancel, 0}, {cancel, 1}}}};

    for (std::size_t which = 0; which < 3; ++which) parts[which]->arrange(put[which]);
}

// The text, the bar and Cancel where the layout put them; nothing while no job runs.
void Underway::paint(talcite::Canvas& onto) const {
    for (const std::shared_ptr<talcite::ui::Node>& one : children()) one->render(onto);
}

// A click on Cancel says so to the screen (`CancelEvent`), which holds the queue; the meter only
// reads it. A click elsewhere on the progress does nothing.
bool Underway::handle(talcite::ui::ClickEvent& what) {
    if (!meter_->running() || what.button() != talcite::ui::Mouse::left) return false;

    const talcite::ui::Spot at = cancel_->local(what.where());
    const talcite::ui::Size size = cancel_->area().size;

    if (at.x < 0 || at.y < 0 || at.x >= size.wide || at.y >= size.high) return false;

    CancelEvent told{Work::queue};

    (void)trigger(told);

    return true;
}

// The label of Cancel, in brackets, as a button reads.
std::string Underway::cancelled() const { return "[" + Lang::instance().get("queue", "cancel") + "]"; }

// The text before the bar: "Copying 3/12 · 12.4 GiB of 41.0 GiB · +1 waiting". The bytes come once
// the pool has weighed the entries, and only for carrying and when `weighed`; deleting counts
// entries. A job of a plan says its own word (`Meter::word`: "Tidying up 3/12"), that of the
// descriptions and posters while they come first (`Meter::preparing`), and counts the items of
// its plan, with the bytes it brings in once its execution has weighed them (`Tally::borne`): a
// series is one item of many files. A chain of plans counts its plans ("Returning: entry 2 of 5").
std::string Underway::said(bool weighed) const {
    const Meter& meter = *meter_;

    if (!meter.running()) return {};

    const Lang& words = Lang::instance();

    std::string made;

    if (meter.tally) {
        const bool preparing = meter.prepared && !meter.prepared->load() && meter.preparing != nullptr;
        const auto [now, whole] = reached(meter);

        // Before the plan has counted its items (a drop-in still checks the room on the disk) a
        // count would read "1/0".
        if (whole == 0) made = words.get("queue", "starting");
        else
            made = filled(words.get("queue", preparing ? meter.preparing : meter.word != nullptr ? meter.word : "tidy"),
                          {std::to_string(now), std::to_string(whole)});

        // The bytes of a single plan that brings files in, as a copy shows them: the bar counts
        // them, and the count of items alone would say "1/1" for a whole series.
        if (weighed && !preparing && meter.many == 0)
            if (const auto bytes = meter.tally->borne())
                made += " · " + filled(words.get("queue", "bytes"), {spoken(bytes->first), spoken(bytes->second)});
    } else {
        const auto [now, whole] = reached(meter);

        made = filled(words.get("queue", meter.word != nullptr ? meter.word : worded(*meter.doing)), {std::to_string(now), std::to_string(whole)});

        if (weighed && *meter.doing != Operation::erase)
            if (const auto bytes = borne(meter))
                made += " · " + filled(words.get("queue", "bytes"), {spoken(bytes->first), spoken(bytes->second)});
    }

    if (meter.waiting > 0) made += " · " + filled(words.get("queue", "waiting"), {std::to_string(meter.waiting)});

    if (meter.resting) made += " · " + words.get("queue", "resting");

    return made;
}

}
