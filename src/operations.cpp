#include "operations.hpp"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <iterator>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/clock.hpp"
#include "tal/crypto.hpp"
#include "tal/json.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "altering.hpp"
#include "archiving.hpp"
#include "backedfiles.hpp"
#include "comicfiles.hpp"
#include "item.hpp"
#include "library.hpp"
#include "renaming.hpp"
#include "said.hpp"
#include "stepping.hpp"
#include "trashledger.hpp"

namespace twa {

namespace {

using namespace std::chrono_literals;

// How often the rows of operations under way are told anew, so that their progress shows.
constexpr auto beat = 250ms;

// How far back the pace of an operation is taken from, so that it does not jump with every piece.
constexpr auto pace_span = 5s;

// How long the samples of the pace must span before it is told.
constexpr auto pace_least = 1s;

// The sorts of question an answer given "for the rest" is kept for: a clash of two files, of two
// folders, of a folder and a file, of an entry with itself; a trouble; a place without a trash; a
// file read-only or of the system.
enum Sort : int { files, folders, mixed, itself, trouble, trashless, readonly };

// Whether `one` is a folder itself (a link to a folder is carried as a link).
bool folder(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder; }

// The sort of question `one` is, for the answers kept "for the rest".
int sort_of(const Question& one) {
    if (one.concern == Question::Concern::trashless) return trashless;

    if (one.concern == Question::Concern::readonly) return readonly;

    if (one.concern == Question::Concern::trouble || !one.target) return trouble;

    if (one.target->where.same(one.source.where)) return itself;

    if (folder(one.source) && folder(*one.target)) return folders;

    if (!folder(one.source) && !folder(*one.target)) return files;

    return mixed;
}

// The answers a clash of `source` with `target` offers: Merge for two folders, Replace for two
// files, Keep both and Skip always, and nothing more for an entry met by itself.
std::vector<Answer> clash_answers(const tal::fs::Entry& source, const tal::fs::Entry& target) {
    if (target.where.same(source.where)) return {Answer::both, Answer::skip, Answer::abort};

    if (folder(source) && folder(target)) return {Answer::merge, Answer::both, Answer::skip, Answer::abort};

    if (!folder(source) && !folder(target)) return {Answer::replace, Answer::both, Answer::skip, Answer::abort};

    return {Answer::both, Answer::skip, Answer::abort};
}

// The claim on the volume with the root `root` through `files`: the adapter and the root, so that
// two adapters never share a volume.
std::string claim_of(const tal::Port<tal::fs::Files>& files, const tal::Path& root) {
    return std::to_string(reinterpret_cast<std::uintptr_t>(files.shared().get())) + "|" + root.text();
}

}

// What a refusal of the kind `kind` at `where` through `files` says to the person: for refused
// access, that the medium takes no writing, else that the account has no right to change the folder
// of `where`, and with `lifting` that the rights of an administrator would do (liftable); any other
// trouble as it was said (`said`).
tal::Task<Refusal> judged_refusal(tal::Port<tal::fs::Files> files, bool lifting, tal::Kind kind, std::string said, tal::Path where) {
    if (kind != tal::Kind::denied || where.empty()) co_return Refusal{std::move(said), false};

    try {
        tal::Task<tal::fs::Volume> asking = files->volume(where);
        const tal::fs::Volume medium = co_await std::move(asking);

        if (medium.readonly) co_return Refusal{said::operations::write_protected(medium.where.text()), false};
    } catch (const tal::Trouble&) {
    }

    const tal::Path folder_of = where.parent().empty() ? where : where.parent();

    if (lifting) co_return Refusal{said::operations::no_rights_lift(folder_of.text()), true};

    co_return Refusal{said::operations::no_rights(folder_of.text()), false};
}

// While it lives, the files of the operation are those of the helper with the rights of an
// administrator (`lifted_`), when `lift` says so; then those it had before again.
class Operation::Lent {
public:
    Lent(Operation& one, bool lift) : one_(one), own_(one.files_), lifting_(one.lifting_), lent_(lift && one.lifted_) {
        if (!lent_) return;

        one_.files_ = *one_.lifted_;
        one_.lifting_ = true;
    }

    Lent(const Lent&) = delete;
    Lent& operator=(const Lent&) = delete;

    ~Lent() {
        if (!lent_) return;

        one_.files_ = own_;
        one_.lifting_ = lifting_;
    }

private:
    Operation& one_;
    tal::Port<tal::fs::Files> own_;
    bool lifting_;
    bool lent_;
};

// The change of the file system that gives an entry the properties `one` holds.
tal::fs::Changing changing_of(const Alteration& one) { return tal::fs::Changing{one.attributes, one.modified, one.rights}; }

// Whether `one` changes the entry itself (its attributes, its last change or its rights), not only
// the fields of a photo.
bool changes_entry(const Alteration& one) { return one.attributes || one.modified || one.rights; }

// An operation of `queue`, of the kind `kind`, on `sources` (into the folder `target` for a copy
// and a move) through `files`; it waits until the queue starts it.
Operation::Operation(Operations& queue, Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> sources, std::optional<tal::Path> target)
    : queue_(&queue), kind_(kind), files_(std::move(files)), sources_(std::move(sources)), target_(std::move(target)), sizes_(sources_.size(), 0) {}

// An operation of `queue` that undoes or redoes (`kind`) the traces `steps` through `files`,
// undoing from the last to the first, redoing from the first, or alters entries by them (doing
// them from the first, the first that fails ending it); `label` says what they did. It waits
// until the queue starts it.
Operation::Operation(Operations& queue, Kind kind, tal::Port<tal::fs::Files> files, std::vector<Trace> steps, std::string label)
    : queue_(&queue), kind_(kind), files_(std::move(files)), sizes_(steps.size(), 0), steps_(std::move(steps)), label_(std::move(label)) {}

// An operation of `queue` on entries of the system's trash or of a library's trash `binned` through
// `files`, each known by the name it had: given back (`Kind::restore`) where it was, or into the
// folder `target`; copied (`Kind::copy`) into `target` under that name; or removed from the trash
// for good (`Kind::erase`). It waits until the queue starts it.
Operation::Operation(Operations& queue, Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Binned> binned, std::optional<tal::Path> target)
    : queue_(&queue), kind_(kind), files_(std::move(files)), target_(std::move(target)) {
    for (tal::fs::Binned& one : binned) {
        if (kind_ != Kind::erase) aims_.push_back(target_ ? *target_ / one.trashed.from.name() : one.trashed.from);

        origins_.push_back(std::move(one.trashed.from));
        sources_.push_back(std::move(one.entry));
    }

    sizes_.assign(sources_.size(), 0);
}

// The name the source `at` goes by: its own, or for an entry of the trash the one it had.
std::string Operation::named(std::size_t at) const {
    if (at < origins_.size()) return std::string{origins_[at].name()};

    return at < sources_.size() ? std::string{sources_[at].where.name()} : std::string{};
}

// `source` as the questions show it: an entry of the trash where it was, by the name it had.
tal::fs::Entry Operation::shown(const tal::fs::Entry& source) const {
    tal::fs::Entry made = source;

    if (const tal::Path was = origin_of(source.where); !was.empty()) made.where = was;

    return made;
}

// Where the entry of the trash kept at `kept` was before it was thrown away; none for a source not
// of the trash.
tal::Path Operation::origin_of(const tal::Path& kept) const {
    for (std::size_t at = 0; at < origins_.size() && at < sources_.size(); ++at)
        if (sources_[at].where.same(kept)) return origins_[at];

    return {};
}

// An operation of `queue` that carries entries into a library (`shelving`), copying or moving
// them (`kind`) through `files`: first the steps before (the folders made, what was there put
// aside, what came in thrown away, what goes in ahead with its metadata written), then each entry
// placed under its own name in the library (what furnishes it moved out of the library's trash
// also in a copy), then the steps after (the tags written in what was placed, never in what it came
// from), and for a move the folders the entries came from taken away once empty. Into a library
// (`root`) its steps go through a log there (`shelve_log`), so that a coming in cut short can be
// finished or taken back. It waits until the queue starts it.
Operation::Operation(Operations& queue, Kind kind, tal::Port<tal::fs::Files> files, Shelving shelving)
    : queue_(&queue), kind_(kind), files_(std::move(files)), emptied_(std::move(shelving.emptied)), shelving_(true), tidying_(shelving.tidying), items_(shelving.items), thrown_(std::move(shelving.thrown)), steps_(std::move(shelving.before)),
      label_(std::move(shelving.library)) {
    for (Placing& one : shelving.placings) {
        if (one.binding) bindings_.emplace(one.source.where.text(), std::move(*one.binding));

        sources_.push_back(std::move(one.source));
        aims_.push_back(std::move(one.to));
    }

    ahead_ = steps_.size();
    steps_.insert(steps_.end(), std::make_move_iterator(shelving.after.begin()), std::make_move_iterator(shelving.after.end()));
    sizes_.assign(sources_.size() + steps_.size() - ahead_, 0);

    if (shelving.root.empty()) return;

    root_ = std::move(shelving.root);
    log_ = std::make_shared<TidyLog>();
    log_->when = std::chrono::system_clock::now();
    log_->shelving = true;

    const auto log_from = [this](std::size_t from, std::size_t end) {
        for (std::size_t at = from; at < end; ++at) {
            const Trace& one = steps_[at];

            if (one.deed == Deed::made) log_->steps.push_back(TidyStep{TidyStep::Deed::make, {}, one.to});
            else if (one.deed == Deed::trashed) log_->steps.push_back(TidyStep{TidyStep::Deed::trash, one.from, {}});
            else if (one.deed == Deed::altered) log_->steps.push_back(tag_step(one));
            else if (one.deed == Deed::copied) log_->steps.push_back(TidyStep{TidyStep::Deed::copy, one.from, one.to});
            else log_->steps.push_back(TidyStep{TidyStep::Deed::move, one.from, one.to});
        }
    };

    log_from(0, ahead_);

    // What the library's trash holds for the coming in (the files that furnish it, written there
    // first) moves out of it even in a copy, so that no copy of it stays behind in the trash.
    const tal::Path trash = library_trash(root_);

    for (std::size_t at = 0; at < sources_.size(); ++at) {
        const bool staged = sources_[at].where.within(trash);

        if (const ComicBinding* binding = binding_of(sources_[at])) {
            log_->steps.push_back(bind_step(sources_[at].where, aims_[at], *binding));

            continue;
        }

        log_->steps.push_back(TidyStep{kind_ == Kind::move || staged ? TidyStep::Deed::move : TidyStep::Deed::copy, sources_[at].where, aims_[at]});
    }

    log_from(ahead_, steps_.size());

    if (kind_ == Kind::move)
        for (const tal::Path& one : emptied_) log_->steps.push_back(TidyStep{TidyStep::Deed::clear, {}, one});
}

// An operation of `queue` that finishes (`Kind::finish`) or takes back (`Kind::take_back`) the
// coming in or the tidying of the library at `root` that `log` holds, cut short, through `files`:
// the steps not done carried out in order, or those done taken back, the last first
// (`finish_log`, `take_back_log`). It waits until the queue starts it.
Operation::Operation(Operations& queue, Kind kind, tal::Port<tal::fs::Files> files, tal::Path root, std::shared_ptr<TidyLog> log)
    : queue_(&queue), kind_(kind), files_(std::move(files)), shelving_(log->shelving), root_(std::move(root)), log_(std::move(log)), label_(root_.name()) {
    done_ = kind_ == Kind::finish ? log_->done() : 0;
}

// An operation of `queue` that fetches what `fetching` fetches into `folder`, through `files` for
// the volume it claims: its steps in turn, each with its size in bytes (`fetch`). It waits until
// the queue starts it.
Operation::Operation(Operations& queue, tal::Port<tal::fs::Files> files, std::shared_ptr<Fetching> fetching, tal::Path folder)
    : queue_(&queue), kind_(Kind::fetch), files_(std::move(files)), target_(std::move(folder)), fetching_(std::move(fetching)) {
    label_ = fetching_->name();
    sizes_.assign(fetching_->steps().size(), 0);
}

// An operation of `queue` that reads what `reading` reads (the review of a library), on no volume
// of its own, so that it goes beside the others; it ends once all is read, and what was read stays
// with it till it is taken off the list.
Operation::Operation(Operations& queue, std::shared_ptr<Reading> reading) : queue_(&queue), kind_(Kind::review), reading_(std::move(reading)) { label_ = reading_->name(); }

// An operation of `queue` that writes an archive anew through `files` by `rewrite`
// (`Kind::archive`): what is added, moved out, removed, renamed or made. Its sources are the
// entries it touches, its target the archive. It waits until the queue starts it.
Operation::Operation(Operations& queue, tal::Port<tal::fs::Files> files, Rewrite rewrite)
    : queue_(&queue), kind_(Kind::archive), files_(std::move(files)), target_(rewrite.archive), rewrite_(std::move(rewrite)) {
    for (const std::vector<tal::fs::Entry>* part : {&rewrite_->added, &rewrite_->taken, &rewrite_->touched}) sources_.insert(sources_.end(), part->begin(), part->end());

    sizes_.assign(sources_.size(), 0);
}

// An operation of `queue` that packs `sources` through `files` into a new archive `target` of
// `format` (`Kind::pack`), each under the name of its place in `names`, else under its own,
// encrypted by `lock` when there is one, whose password is wiped once the operation ends or goes.
// It waits until the queue starts it.
Operation::Operation(Operations& queue, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> sources, std::vector<std::string> names, tal::Path target, tal::archive::Format format,
                     std::optional<tal::archive::Lock> lock)
    : queue_(&queue), kind_(Kind::pack), files_(std::move(files)), sources_(std::move(sources)), target_(std::move(target)), format_(format), packed_names_(std::move(names)), lock_(std::move(lock)), sizes_(sources_.size(), 0) {}

// An operation of `queue` that synchronizes the folder `here` with `there` through `files`, by the
// `steps` their comparison came to (`sync_steps`), in that order (`synchronize`). It waits until
// the queue starts it.
Operation::Operation(Operations& queue, tal::Port<tal::fs::Files> files, std::vector<SyncStep> steps, const tal::Path& here, tal::Path there)
    : queue_(&queue), kind_(Kind::sync), files_(std::move(files)), target_(std::move(there)), syncs_(std::move(steps)), synced_(here), label_(here.text()) {
    for (const SyncStep& one : syncs_) {
        sources_.push_back(one.source);
        aims_.push_back(one.to);
    }

    sizes_.assign(sources_.size(), 0);
}

// How many steps or sources the operation goes through: the steps of a log it finishes or takes
// back, the steps it replays or fetches, what it reads now, else its sources, of a coming in with
// the steps after them.
std::size_t Operation::total() const {
    if (finishing()) return log_->steps.size();

    if (reading_ != nullptr) return reading_->total();

    if (fetching_ != nullptr) return sizes_.size();

    if (shelving_) return sources_.size() + steps_.size() - ahead_;

    return replaying() ? steps_.size() : sources_.size();
}

// Whether this is a copy out of an archive: its sources all lie in one folder of an archive. It is
// unpacked in one pass through the archive (`unpack_planned`), after the way is cleared for every
// entry.
bool Operation::unpacking() const {
    if (kind_ != Kind::copy || sources_.empty() || shelving_) return false;

    const tal::Path folder = sources_.front().where.parent();

    return within_archive(sources_.front().where) && std::all_of(sources_.begin(), sources_.end(), [&folder](const tal::fs::Entry& one) { return one.where.parent().same(folder); });
}

// Whether the operation came to an end: done, failed or cancelled.
bool Operation::finished() const { return stage_ == Stage::done || stage_ == Stage::failed || stage_ == Stage::cancelled; }

// The bytes done so far: those of the sources finished and of the one under way, never more than
// that one was counted to have.
std::uint64_t Operation::bytes() const {
    if (planning_ || kind_ == Kind::archive || kind_ == Kind::pack) return std::min(size_, partial_ + (progress_ != nullptr ? progress_->done() : 0));

    if (done_ >= sizes_.size()) return banked_;

    const std::uint64_t going = partial_ + (progress_ != nullptr ? progress_->done() : 0);

    return banked_ + std::min(going, sizes_[done_]);
}

// Answers every question about `concern` with `chosen` from the start, unasked, as if it had been
// chosen for all of them: where there is no trash, skip or erase.
void Operation::answer_all(Question::Concern concern, Answer chosen) { remember(Question{concern, {}, std::nullopt, {}, {chosen}}, chosen); }

// Answers every clash of this operation ahead as `chosen`: Replace replaces a file and merges a
// folder (an entry met by one of another kind is still asked about), Skip and Keep both do so for
// every clash; an entry met by itself, which can only be kept twice or passed over, takes Skip or
// Keep both alone.
void Operation::settle_clashes(Answer chosen) {
    const auto keep = [this](int sort, Answer answer) {
        for (auto& [kept, given] : always_)
            if (kept == sort) {
                given = answer;

                return;
            }

        always_.emplace_back(sort, answer);
    };

    keep(files, chosen);
    keep(folders, chosen == Answer::replace ? Answer::merge : chosen);
    keep(mixed, chosen);

    if (chosen != Answer::replace) keep(itself, chosen);
}

// Answers the question asked with `chosen`, one of those it offers; `always` answers every later
// question of the same sort in this operation the same way (not Retry, which would never end).
void Operation::answer(Answer chosen, bool always) {
    if (!answering_ || !question_) return;

    const std::vector<Answer>& offered = question_->offered;

    if (std::find(offered.begin(), offered.end(), chosen) == offered.end()) return;

    if (always && chosen != Answer::retry) remember(*question_, chosen);

    tal::Pending<Answer> waiting = *answering_;

    answering_.reset();
    waiting.settle(chosen);
}

// Holds `key` to an archive locked by a password while the operation lasts, so that the archive is
// read with the password until it ends.
void Operation::hold(tal::fs::Archives::Key key) {
    if (!finished()) keys_.push_back(std::move(key));
}

// The password goes with the operation.
Operation::~Operation() { forget_lock(); }

// The password the archive packed is encrypted by wiped.
void Operation::forget_lock() {
    if (lock_) tal::crypto::wipe(lock_->password);

    lock_.reset();
}

// Stops the operation: a waiting one goes without starting, one under way is cancelled, and tal
// takes back what it had half written; a reading stops and lets go of what it read. A finished one
// stays as it is.
void Operation::cancel() {
    if (finished()) return;

    if (started()) {
        fetch_scope_.cancel();
        scope_.cancel();
    }

    answering_.reset();
    question_.reset();
    resting_.reset();
    resuming_ = false;
    pause_->release();

    if (reading_ != nullptr) reading_->stop();

    end(Stage::cancelled);
}

// Whether the operation may be paused or resumed: one that has not ended, does not ask, and does
// not finish or take back a coming in or a tidying cut short (that one mends a library and goes to
// its end).
bool Operation::pausable() const {
    if (finishing()) return false;

    return stage_ == Stage::waiting || stage_ == Stage::counting || stage_ == Stage::running || stage_ == Stage::paused;
}

// Whether the work began: not waiting, nor paused before it began.
bool Operation::started() const {
    if (stage_ == Stage::waiting) return false;

    return stage_ != Stage::paused || paused_from_ != Stage::waiting;
}

// Pauses the operation: one waiting does not start, one under way rests where it is (inside a file
// that is copied, else before its next entry or step); a reading, which goes from its start, rests
// at its next piece either way. A paused operation gives its volumes free,
// so that those behind it may go; its pace is forgotten.
void Operation::pause() {
    if (!pausable() || stage_ == Stage::paused) return;

    paused_from_ = stage_;
    resuming_ = false;
    stage_ = Stage::paused;

    if (paused_from_ != Stage::waiting) pause_->hold();

    if (reading_ != nullptr) reading_->hold();

    // A step that a pause cuts short (a download) stops now; it goes on from where it stood once
    // resumed.
    if (cutting_) {
        tal::Pending<bool> cut = *cutting_;

        cutting_.reset();
        fetch_scope_.cancel();
        cut.settle(false);
    }

    samples_.clear();
    tell_changed();

    if (queue_ != nullptr) queue_->dispatch();
}

// A review read and carried out (its intake gave the steps of its tidying to the queue): what it
// read is let go, so that its window opens no more and a new review of the library begins anew,
// what it found kept for its line (`handed`); the queue tells its row changed. Nothing for another
// operation, or a review not read to its end.
void Operation::hand_over() {
    if (kind_ != Kind::review || reading_ == nullptr || stage_ != Stage::done) return;

    handed_ = reading_->summary();
    handed_over_ = true;
    reading_.reset();
    tell_changed();
}

// Stops the work without ending it, as the queue takes the operation off its list: its scopes
// cancelled, its reading let go.
void Operation::drop() {
    fetch_scope_.cancel();
    scope_.cancel();
    pause_->release();

    if (reading_ != nullptr) reading_->stop();
}

// Asks to resume the paused operation: it goes on as soon as its volumes are free, in its place in
// the queue (`go_on`).
void Operation::resume() {
    if (stage_ != Stage::paused || resuming_) return;

    resuming_ = true;
    tell_changed();

    if (queue_ != nullptr) queue_->dispatch();
}

// Goes on where the pause found it, a reading too: one paused before it began starts; one under way
// takes up its stage again and its work goes on.
void Operation::go_on() {
    resuming_ = false;

    if (reading_ != nullptr) reading_->go_on();

    if (paused_from_ == Stage::waiting) {
        start();

        return;
    }

    stage_ = paused_from_;
    pause_->release();
    samples_.clear();
    tell_changed();

    if (resting_) {
        tal::Pending<void> waiting = *resting_;

        resting_.reset();
        waiting.settle();
    }
}

// Rests here while the operation is paused, till it is resumed.
tal::Task<void> Operation::rest() {
    if (stage_ != Stage::paused) co_return;

    tal::Pending<void> pending;

    resting_ = pending;

    tal::Task<void> waiting = pending.task();

    co_await std::move(waiting);
}

// Notes how many bytes are done at `now`, for the pace, while the operation is under way; the
// samples older than the span of the pace go.
void Operation::sample(std::chrono::steady_clock::time_point now) {
    if (stage_ != Stage::running || size_ == 0) {
        samples_.clear();

        return;
    }

    samples_.emplace_back(now, bytes());

    while (samples_.size() > 2 && now - samples_[1].first >= pace_span) samples_.pop_front();
}

// The pace in bytes a second, over the last seconds; none until the samples span a second, and
// none at a standstill.
std::optional<double> Operation::rate() const {
    if (samples_.size() < 2) return std::nullopt;

    const auto span = samples_.back().first - samples_.front().first;

    if (span < pace_least || samples_.back().second <= samples_.front().second) return std::nullopt;

    return static_cast<double>(samples_.back().second - samples_.front().second) / std::chrono::duration<double>(span).count();
}

// Whether all an archive takes was read, while the last parts of it are still packed: on many
// threads that is much of a small one.
bool Operation::closing() const { return kind_ == Kind::pack && stage_ == Stage::running && size_ > 0 && bytes() >= size_; }

// How long the rest of the bytes take at the pace, when it is known.
std::optional<std::chrono::seconds> Operation::remaining() const {
    const std::optional<double> pace = rate();

    if (!pace || size_ == 0) return std::nullopt;

    const std::uint64_t done = bytes();

    return std::chrono::seconds{static_cast<std::int64_t>(std::ceil(static_cast<double>(size_ > done ? size_ - done : 0) / *pace))};
}

// Where the operation leads, for a pane to show: the folder it copies or moves into, the library it
// carries into, finishes or takes back, else the folder of its first source or of its first step.
tal::Path Operation::destination() const {
    if (target_) return *target_;

    if (!root_.empty()) return root_;

    if (!sources_.empty()) return sources_.front().where.parent();

    if (!steps_.empty()) return (steps_.front().to.empty() ? steps_.front().from : steps_.front().to).parent();

    return {};
}

// The places the operation writes (`writing`) or only reads: a copy and a check read their sources;
// a move, the trash and erasing write theirs; the target of a copy or a move, the places of a
// coming in, the library it finishes or takes back, the places of the steps it replays, and both
// folders of a synchronization are written.
std::vector<tal::Path> Operation::places(bool writing) const {
    if (kind_ == Kind::sync) return writing ? occupied() : std::vector<tal::Path>{};

    std::vector<tal::Path> made;
    const bool reads = kind_ == Kind::copy || kind_ == Kind::check;

    if (reads != writing)
        for (const tal::fs::Entry& one : sources_) made.push_back(one.where);

    if (!writing) return made;

    if (target_) made.push_back(*target_);

    for (const tal::Path& one : aims_) made.push_back(one);

    if (!root_.empty()) made.push_back(root_);

    for (const Trace& one : steps_)
        for (const tal::Path& place : {one.from, one.to, one.kept})
            if (!place.empty()) made.push_back(place);

    return made;
}

// The entries the operation works on, which nothing else may change while it is in the queue: its
// sources and what each becomes (of a copy or a move, the entry of its name in the target; of a
// coming in, its places), and the places the steps it replays or finishes come from and go to;
// never the whole target nor the root of a library, and nothing of a review. A synchronization
// works on both its folders whole.
std::vector<tal::Path> Operation::occupied() const {
    std::vector<tal::Path> made;

    if (kind_ == Kind::review) return made;

    if (kind_ == Kind::sync) return {synced_, *target_};

    for (const tal::fs::Entry& one : sources_) {
        made.push_back(one.where);

        if (target_ && aims_.empty()) made.push_back(*target_ / one.where.name());
    }

    for (const tal::Path& one : aims_) made.push_back(one);

    for (const Trace& one : steps_)
        for (const tal::Path& place : {one.from, one.to})
            if (!place.empty()) made.push_back(place);

    return made;
}

// Starts the work: the count first, then the sources one by one.
void Operation::start() {
    backed_ = files_;
    stage_ = Stage::counting;
    tell_changed();
    scope_.run(work());
}

// Claims the volumes the operation works on (those of its sources and of its target, of a
// synchronization those of its two folders), which the queue gives to one operation at a time; a
// path whose volume cannot be asked about claims itself. Each claim keeps the root of its volume
// (or that path), to say what a waiting one waits for.
tal::Task<void> Operation::claim_volumes() {
    std::vector<tal::Path> places;

    if (target_) places.push_back(*target_);

    if (kind_ == Kind::sync) {
        places.push_back(synced_);
    } else {
        for (const tal::fs::Entry& one : sources_) places.push_back(one.where);

        for (const tal::Path& one : aims_) places.push_back(one.parent());
    }

    if (finishing()) places.push_back(root_);

    for (const Trace& one : steps_)
        for (const tal::Path& place : {one.from, one.to, one.kept})
            if (!place.empty()) places.push_back(place);

    for (const tal::Path& one : places) {
        std::string claim;
        tal::Path place = one;

        try {
            tal::Task<tal::fs::Volume> asking = files_->volume(one);
            const tal::fs::Volume volume = co_await std::move(asking);

            claim = claim_of(files_, volume.where);
            place = volume.where;
        } catch (const tal::Trouble&) {
            claim = claim_of(files_, one);
        }

        if (std::find(claims_.begin(), claims_.end(), claim) == claims_.end()) {
            claims_.push_back(claim);
            claimed_at_.push_back(place);
        }
    }

    claimed_ = true;

    if (queue_ != nullptr) queue_->dispatch();
}

// The work: the count, then every source in turn, each step of a coming in noted in its log
// (`log_step`), which goes once it is done; an operation that finishes or takes back a log goes
// through its steps (`finish_log`, `take_back_log`). Abort in a question ends it as cancelled
// (after a clash or at a place without a trash; the log goes too, but that of a finishing stays, to
// be finished later) or failed (after a trouble; the log stays, with why, to be finished or taken
// back).
tal::Task<void> Operation::work() {
    bool halted = false;
    bool failing = false;

    try {
        tal::Task<void> counting = count_bytes();

        co_await std::move(counting);

        if (stage_ == Stage::paused) paused_from_ = Stage::running;
        else stage_ = Stage::running;

        tell_changed();

        tal::Task<void> readying = make_target();

        co_await std::move(readying);

        if (kind_ == Kind::archive || kind_ == Kind::pack) {
            tal::Task<void> writing = kind_ == Kind::archive ? rewrite_archive() : pack_archive();

            co_await std::move(writing);
        }

        if (shelving_ && log_ != nullptr) {
            tal::Task<void> noting = write_log(backed_, root_, *log_);

            co_await std::move(noting);
        }

        for (std::size_t at = 0; at < (shelving_ ? ahead_ : steps_.size()); ++at) {
            const std::size_t step = kind_ == Kind::undo ? steps_.size() - 1 - at : at;

            // Names changing places are never left half way by a pause.
            if (kind_ != Kind::rename || at == 0 || rings_[at] == 0 || rings_[at] != rings_[at - 1]) {
                tal::Task<void> resting = rest();

                co_await std::move(resting);
            }

            tal::Task<void> taking = take_step(step);

            co_await std::move(taking);

            if (!shelving_) ++done_;
        }

        if (reading_ != nullptr) {
            tal::Task<void> reading = reading_->read();

            co_await std::move(reading);
        }

        for (std::size_t at = 0; fetching_ != nullptr && at < sizes_.size(); ++at) {
            tal::Task<void> fetching_step = fetch(at);

            co_await std::move(fetching_step);

            banked_ += sizes_[done_];
            partial_ = 0;
            progress_.reset();
            ++done_;
        }

        planning_ = unpacking();

        for (std::size_t at = 0; at < sources_.size() && kind_ != Kind::archive && kind_ != Kind::pack; ++at) {
            const tal::fs::Entry& one = sources_[at];
            tal::Task<void> resting = rest();

            co_await std::move(resting);
            current_ = named(at);

            if (!planning_) partial_ = 0;

            tell_step();

            if (kind_ == Kind::trash || kind_ == Kind::erase) {
                tal::Task<void> throwing = throw_away(at, kind_ == Kind::trash);

                co_await std::move(throwing);
            } else if (kind_ == Kind::sync) {
                tal::Task<void> synchronizing = synchronize(at);

                co_await std::move(synchronizing);
            } else if (kind_ == Kind::check) {
                tal::Task<void> checking = check(at);

                co_await std::move(checking);
            } else if (shelving_) {
                const std::size_t traced = traces_.size();
                tal::Task<void> placing = place_as(one, aims_[at], ahead_ + at);

                co_await std::move(placing);
                follow_placing(at, traced);

                tal::Task<void> ending = log_step(ahead_ + at, false);

                co_await std::move(ending);
            } else if (!aims_.empty()) {
                tal::Task<void> placing = place_as(one, aims_[at]);

                co_await std::move(placing);
            } else {
                tal::Task<void> placing = place(one, *target_);

                co_await std::move(placing);
            }

            if (planning_) continue;

            banked_ += sizes_[done_];
            partial_ = 0;
            progress_.reset();
            ++done_;
        }

        for (std::size_t at = ahead_; shelving_ && at < steps_.size(); ++at) {
            tal::Task<void> resting = rest();

            co_await std::move(resting);

            // What was not placed has nothing written in it (`follow_placing`).
            if (!steps_[at].from.empty()) {
                tal::Task<void> taking = take_step(at);

                co_await std::move(taking);
            }

            banked_ += sizes_[done_];
            ++done_;
        }

        if (planning_) {
            tal::Task<void> unpacking_them = unpack_planned();

            co_await std::move(unpacking_them);
            planning_ = false;
            banked_ = size_;
            done_ = sources_.size();
        }

        if (finishing()) {
            tal::Task<void> going = kind_ == Kind::finish ? finish_log() : take_back_log();

            co_await std::move(going);
        }

        if (shelving_ && kind_ == Kind::move) {
            tal::Task<void> clearing = remove_emptied();

            co_await std::move(clearing);
        }

        if (log_ != nullptr) {
            tal::Task<void> removing = remove_log(backed_, root_, *log_);

            co_await std::move(removing);
        }

        end(Stage::done);
    } catch (const Halted& why) {
        failing = why.failing;
        halted = true;
    }

    if (!halted) co_return;

    if (log_ != nullptr) {
        if (failing) {
            log_->trouble = troubles_.empty() ? std::string{} : troubles_.back();
            log_->replanned = true;
        }

        tal::Task<void> settling = failing || finishing() ? write_log(backed_, root_, *log_) : remove_log(backed_, root_, *log_);

        co_await std::move(settling);
    }

    end(failing ? Stage::failed : Stage::cancelled);
}

// Takes the step `step` of those the operation replays, or of those before and after the entries of
// a coming in (`replay`, `give_name`), noted in the log of that; one done is traced, one passed
// over is skipped in the log.
tal::Task<void> Operation::take_step(std::size_t step) {
    current_ = std::string{(steps_[step].to.empty() ? steps_[step].from : steps_[step].to).name()};
    tell_step();

    tal::Task<void> beginning = log_step(log_place(step), true);

    co_await std::move(beginning);

    const std::size_t replayed_before = replayed_.size();
    tal::Task<void> replaying = kind_ == Kind::rename ? give_name(step) : replay(step);

    co_await std::move(replaying);

    const bool taken = replayed_.size() > replayed_before;

    if ((shelving_ || kind_ == Kind::alter || kind_ == Kind::rename) && taken) traces_.push_back(steps_[step]);

    if (log_ != nullptr && !taken) log_->steps[log_place(step)].skipped = true;

    tal::Task<void> ending = log_step(log_place(step), false);

    co_await std::move(ending);
}

// The log and the steps after the entries follow the source `at` of a coming in to where it went,
// by what was traced since `traced`: under a name of its own beside what stood in its place, or
// nowhere at all; then what stands in its place is not taken for it, neither to write tags in it
// nor to take it back.
void Operation::follow_placing(std::size_t at, std::size_t traced) {
    const tal::Path aim = aims_[at];
    const tal::Path& source = sources_[at].where;
    const auto went = std::find_if(traces_.begin() + static_cast<std::ptrdiff_t>(traced), traces_.end(), [&source](const Trace& one) { return (one.deed == Deed::copied || one.deed == Deed::moved || one.deed == Deed::bound) && one.from.same(source); });
    const tal::Path to = went != traces_.end() ? went->to : tal::Path{};

    if (to.same(aim) || folder(sources_[at])) return;

    const auto follow = [this, &to](std::size_t step) {
        if (log_ == nullptr) return;

        TidyStep& one = log_->steps[step];

        if (to.empty()) {
            one.skipped = true;
            one.done = true;

            return;
        }

        (one.deed == TidyStep::Deed::tag ? one.from : one.to) = to;
        log_->replanned = true;
    };

    follow(ahead_ + at);

    for (std::size_t step = ahead_; step < steps_.size(); ++step)
        if (steps_[step].from.same(aim)) {
            follow(log_place(step));
            steps_[step].from = to;
        }
}

// Notes in the log of a coming in (when there is one) that its step `step` begins (`doing`) or
// is done, and so traced for the journal (`noted`); a thing thrown into the trash keeps where the
// trash keeps it.
tal::Task<void> Operation::log_step(std::size_t step, bool doing) {
    if (log_ == nullptr || step >= log_->steps.size()) co_return;

    TidyStep& one = log_->steps[step];

    one.doing = doing;

    if (!doing) {
        one.done = true;
        one.noted = true;

        if (one.deed == TidyStep::Deed::trash && step < ahead_) {
            one.to = steps_[step].kept;
            log_->replanned = true;
        }
    }

    tal::Task<void> writing = write_log(backed_, root_, *log_);

    co_await std::move(writing);
}

// Carries out the steps of the log not done, in order: a folder to clear (`clear_step`), a step
// done already (`found_done`), else the step itself (`carry_out_step`) once its target is free
// (`clear_way`). The steps done before that no record of the journal has are traced first; then
// each step done is traced as it goes, and noted so in the log. A step that fails asks whether to
// try it again (also with the rights of an administrator, `settle_refusal`), skip it (and the steps
// inside its target) or stop, the log keeping why.
tal::Task<void> Operation::finish_log() {
    for (TidyStep& step : log_->steps)
        if (step.done && !step.doing && !step.skipped && !step.noted) {
            if (const std::optional<Trace> made = trace_of(step)) traces_.push_back(*made);

            step.noted = true;
        }

    tal::Task<void> noting = write_log(backed_, root_, *log_);

    co_await std::move(noting);

    std::size_t at = 0;
    bool lift = false;

    while (at < log_->steps.size()) {
        const bool lifting = std::exchange(lift, false);

        if (log_->steps[at].done) {
            ++at;

            continue;
        }

        const TidyStep& next = log_->steps[at];

        current_ = std::string{(next.to.empty() ? next.from : next.to).name()};
        tell_changed();

        if (log_->steps[at].deed == TidyStep::Deed::clear) {
            tal::Task<void> clearing = clear_step(files_, backed_, root_, *log_, log_->steps[at]);

            co_await std::move(clearing);
            ++done_;
            ++at;

            continue;
        }

        tal::Task<bool> finding = found_done(files_, backed_, root_, *log_, log_->steps[at]);
        bool went = co_await std::move(finding);

        if (!went) {
            tal::Task<Passage> unblocking = clear_way(at);
            const Passage passage = co_await std::move(unblocking);

            if (passage == Passage::again) continue;

            if (passage == Passage::skipped) {
                ++done_;
                ++at;

                continue;
            }

            std::string failed;
            tal::Kind kind = tal::Kind::other;
            tal::Path refused;

            try {
                const Lent lent{*this, lifting};
                tal::Task<void> stepping = carry_out_step(files_, backed_, root_, *log_, log_->steps[at]);

                co_await std::move(stepping);
                went = true;
            } catch (const tal::Trouble& why) {
                failed = why.what();
                kind = why.kind();
                refused = tal::Path{why.where()};
            }

            if (!went) {
                tal::fs::Entry concerned;

                concerned.where = log_->steps[at].from.empty() ? log_->steps[at].to : log_->steps[at].from;

                tal::Task<Refusal> judging = refusal_of(kind, failed, refused.empty() ? concerned.where : refused);
                const Refusal refusal = co_await std::move(judging);

                failed = refusal.said;

                tal::Task<Answer> settling = settle_refusal(concerned, refusal, {Answer::retry, Answer::skip, Answer::abort});
                const Answer chosen = co_await std::move(settling);

                lift = chosen == Answer::elevate;

                if (lift || chosen == Answer::retry) continue;

                troubles_.push_back(failed);

                if (chosen == Answer::abort) throw Halted{true};

                skipped_.push_back(concerned.where);
                skip_from(at);

                tal::Task<void> writing = write_log(backed_, root_, *log_);

                co_await std::move(writing);
                ++done_;
                ++at;

                continue;
            }
        }

        TidyStep& carried_step = log_->steps[at];

        if (!carried_step.noted && !carried_step.doing) {
            if (const std::optional<Trace> made = trace_of(carried_step)) traces_.push_back(*made);

            carried_step.noted = true;

            tal::Task<void> writing = write_log(backed_, root_, *log_);

            co_await std::move(writing);
        }

        ++done_;
        ++at;
    }
}

// Whether the step `at` of the log may go (`Passage::go`): a move or a copy (not one cut short,
// which is made anew) whose target is taken asks first. Replace puts what is there aside in the
// library's trash, by steps of their own before it, so that the step comes again
// (`Passage::again`); both gives the step a free name beside (`vacant`), the steps after it inside
// its target following; skip leaves the step and those inside its target undone
// (`Passage::skipped`); abort stops the operation, the log kept.
tal::Task<Operation::Passage> Operation::clear_way(std::size_t at) {
    const TidyStep step = log_->steps[at];

    const bool written = step.deed == TidyStep::Deed::copy || step.deed == TidyStep::Deed::bind;

    if ((step.deed != TidyStep::Deed::move && !written) || step.to.empty() || (step.doing && written) || step.to.same(step.from)) co_return Passage::go;

    tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(step.to);
    const std::optional<tal::fs::Entry> there = co_await std::move(looking);

    if (!there) co_return Passage::go;

    tal::Task<std::optional<tal::fs::Entry>> finding = files_->look(step.from);
    const std::optional<tal::fs::Entry> source = co_await std::move(finding);

    if (!source) co_return Passage::go;

    tal::Task<Answer> settling = settle_question(Question{Question::Concern::clash, *source, there, {}, {Answer::replace, Answer::both, Answer::skip, Answer::abort}});
    const Answer chosen = co_await std::move(settling);
    Passage passage = Passage::go;

    switch (chosen) {
        case Answer::abort: throw Halted{false};
        case Answer::skip:
            skipped_.push_back(step.from);
            skip_from(at);
            passage = Passage::skipped;

            break;
        case Answer::replace: {
            const tal::Path kept = put_aside(root_, there->where.name(), tal::Port<tal::Clock>{});
            const std::vector<TidyStep> before{TidyStep{TidyStep::Deed::make, {}, library_trash(root_)}, TidyStep{TidyStep::Deed::move, there->where, kept}};

            log_->steps.insert(log_->steps.begin() + static_cast<std::ptrdiff_t>(at), before.begin(), before.end());
            log_->replanned = true;
            passage = Passage::again;

            break;
        }
        default: {
            tal::Task<tal::Path> naming = vacant(step.to);
            const tal::Path free = co_await std::move(naming);

            for (std::size_t later = at + 1; later < log_->steps.size(); ++later)
                for (tal::Path* place : {&log_->steps[later].from, &log_->steps[later].to})
                    if (!place->empty() && place->within(step.to)) *place = rebased(*place, step.to, free);

            log_->steps[at].to = free;
            log_->replanned = true;

            break;
        }
    }

    tal::Task<void> writing = write_log(backed_, root_, *log_);

    co_await std::move(writing);

    co_return passage;
}

// Leaves the step `at` of the log undone and so done with (`skipped`), and with it the steps after
// it that work inside its target, which would come to nothing.
void Operation::skip_from(std::size_t at) {
    const tal::Path target = log_->steps[at].to;

    for (std::size_t one = at; one < log_->steps.size(); ++one) {
        TidyStep& step = log_->steps[one];

        if (one != at && (step.done || target.empty() || step.from.empty() || !step.from.within(target))) continue;

        step.skipped = true;
        step.done = true;
        step.doing = false;
    }
}

// Takes back the steps of the log that were done or begun, the last first (`take_step_back`), the
// log written after each; a step that will not go back asks whether to try it again (also with the
// rights of an administrator, `settle_refusal`), leave it as it is or stop, the log kept with why.
tal::Task<void> Operation::take_back_log() {
    for (std::size_t at = log_->steps.size(); at-- > 0;) {
        if (!log_->steps[at].done && !log_->steps[at].doing) continue;

        const TidyStep& next = log_->steps[at];

        current_ = std::string{(next.to.empty() ? next.from : next.to).name()};
        tell_changed();

        bool lift = false;

        for (;;) {
            std::string failed;
            tal::Kind kind = tal::Kind::other;
            tal::Path refused;

            try {
                const Lent lent{*this, lift};
                tal::Task<void> stepping = take_step_back(files_, backed_, log_->steps[at]);

                co_await std::move(stepping);

                break;
            } catch (const tal::Trouble& why) {
                failed = why.what();
                kind = why.kind();
                refused = tal::Path{why.where()};
            }

            tal::fs::Entry concerned;

            concerned.where = log_->steps[at].to.empty() ? log_->steps[at].from : log_->steps[at].to;

            tal::Task<Refusal> judging = refusal_of(kind, failed, refused.empty() ? concerned.where : refused);
            const Refusal refusal = co_await std::move(judging);

            failed = refusal.said;

            tal::Task<Answer> settling = settle_refusal(concerned, refusal, {Answer::retry, Answer::skip, Answer::abort});
            const Answer chosen = co_await std::move(settling);

            lift = chosen == Answer::elevate;

            if (lift || chosen == Answer::retry) continue;

            troubles_.push_back(failed);

            if (chosen == Answer::abort) throw Halted{true};

            skipped_.push_back(concerned.where);

            break;
        }

        tal::Task<void> writing = write_log(backed_, root_, *log_);

        co_await std::move(writing);
        ++done_;
    }
}

// The step `at` of a synchronization, unless one of its entries is no longer as it was compared
// (`changed_since`): then it is passed over, with why. A new entry is copied, one that takes the
// place of another version once that one is in the trash (`place_as`), and one that is to go is
// thrown away; but once anything was not copied nothing more is thrown away, since an entry moved
// to another folder is one missing there and one too many here, and it may be the only copy left.
tal::Task<void> Operation::synchronize(std::size_t at) {
    const SyncStep step = syncs_[at];
    const bool erasing = step.deed == SyncStep::Deed::erase;
    const std::size_t skipped_before = skipped_.size();

    if (erasing && uncopied_) {
        pass_over(step.source.where, said::operations::sync_kept(std::string{step.source.where.name()}));

        co_return;
    }

    tal::Task<std::string> checking = changed_since(step);
    std::string changed = co_await std::move(checking);

    if (!changed.empty()) {
        pass_over(step.source.where, std::move(changed));
    } else if (erasing) {
        tal::Task<void> throwing = throw_away(at, true);

        co_await std::move(throwing);
    } else {
        tal::Task<void> placing = place_as(step.source, step.to);

        co_await std::move(placing);
    }

    if (!erasing && skipped_.size() > skipped_before) uncopied_ = true;
}

// Why the entries of `step` are not as they were compared, or nothing when they are: the source and
// what it takes the place of have the sort, the size and the time of change they had, nothing
// stands where nothing stood, and a folder thrown away holds as many files and bytes as it did.
tal::Task<std::string> Operation::changed_since(SyncStep step) const {
    const auto as_it_was = [](const std::optional<tal::fs::Entry>& now, const std::optional<tal::fs::Entry>& then) {
        if (!now || !then) return now.has_value() == then.has_value();

        return now->type == then->type && (folder(*now) || (now->size == then->size && now->modified == then->modified));
    };
    const std::string changed = said::operations::sync_changed(std::string{step.source.where.name()});

    try {
        tal::Task<std::tuple<std::optional<tal::fs::Entry>, std::optional<tal::fs::Entry>>> looking = tal::all(files_->look(step.source.where), files_->look(step.to));
        const std::tuple<std::optional<tal::fs::Entry>, std::optional<tal::fs::Entry>> found = co_await std::move(looking);

        if (!as_it_was(std::get<0>(found), step.source) || !as_it_was(std::get<1>(found), step.there)) co_return changed;

        if (step.deed != SyncStep::Deed::erase || !folder(step.source)) co_return std::string{};

        std::size_t files = 0;
        std::uint64_t bytes = 0;
        tal::Task<std::vector<tal::fs::Entry>> walking = files_->walk(step.source.where);

        for (const tal::fs::Entry& one : co_await std::move(walking)) {
            if (folder(one)) continue;

            ++files;
            bytes += one.size;
        }

        co_return files == step.files && bytes == step.bytes ? std::string{} : changed;
    } catch (const tal::Trouble& why) {
        co_return std::string{why.what()};
    }
}

// Checks the source `at` whole (`checked_whole`): its sums, and its sound when it is sound; the
// check is kept for the queue to give on. A file that cannot be read is skipped with why.
tal::Task<void> Operation::check(std::size_t at) {
    const tal::fs::Entry& one = sources_[at];

    progress_ = std::make_shared<tal::Progress>();

    try {
        tal::Task<Checked> checking = checked_whole(files_, one, at < sounds_.size() && sounds_[at], *progress_);
        Checked made = co_await std::move(checking);

        checks_.emplace_back(one, std::move(made));
    } catch (const tal::Trouble& trouble) {
        troubles_.push_back(trouble.what());
        skipped_.push_back(one.where);
    }
}

// The bytes of every source, for the progress: the files of a folder summed, a file by its size.
// Only a copy and a move between volumes count; a move on one volume is a rename. What cannot be
// read counts as nothing.
tal::Task<void> Operation::count_bytes() {
    if (fetching_ != nullptr) {
        sizes_ = fetching_->sizes();
        sizes_.resize(fetching_->steps().size(), 0);

        for (const std::uint64_t one : sizes_) size_ += one;

        co_return;
    }

    if (kind_ != Kind::copy && kind_ != Kind::move && kind_ != Kind::restore && kind_ != Kind::check && kind_ != Kind::pack && kind_ != Kind::sync) co_return;

    for (std::size_t at = 0; at < sources_.size(); ++at) {
        const tal::fs::Entry& one = sources_[at];

        // A synchronization counted its folders when it compared them, and throws away for nothing.
        if (kind_ == Kind::sync) {
            sizes_[at] = syncs_[at].deed == SyncStep::Deed::erase ? 0 : folder(one) ? syncs_[at].bytes : one.size;
            size_ += sizes_[at];

            continue;
        }

        if (kind_ == Kind::move || kind_ == Kind::restore) {
            bool renamed = false;

            try {
                tal::Task<tal::fs::Volume> from = files_->volume(one.where);
                const tal::fs::Volume source = co_await std::move(from);
                const tal::Path aim = aims_.empty() ? *target_ : aims_[at].parent();
                tal::Task<tal::fs::Volume> to = files_->volume(aim);
                const tal::fs::Volume target = co_await std::move(to);

                renamed = source.where == target.where;
            } catch (const tal::Trouble&) {
            }

            if (renamed && binding_of(one) == nullptr) continue;
        }

        if (!folder(one)) {
            sizes_[at] = one.size;
        } else {
            try {
                tal::Task<std::vector<tal::fs::Entry>> walking = files_->walk(one.where);
                const std::vector<tal::fs::Entry> all = co_await std::move(walking);

                for (const tal::fs::Entry& inner : all)
                    if (!folder(inner)) sizes_[at] += inner.size;
            } catch (const tal::Trouble&) {
            }
        }

        size_ += sizes_[at];
    }

    // Tags are written into a file anew, whole: as long as it is.
    std::map<std::string, std::uint64_t> aimed;

    for (std::size_t at = 0; shelving_ && ahead_ < steps_.size() && at < sources_.size(); ++at) aimed.emplace(aims_[at].text(), sources_[at].size);

    for (std::size_t step = ahead_; shelving_ && step < steps_.size(); ++step) {
        const tal::Path& where = steps_[step].from;
        std::uint64_t& much = sizes_[sources_.size() + step - ahead_];

        if (const auto placed = aimed.find(where.text()); placed != aimed.end()) {
            much = placed->second;
        } else {
            try {
                tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(where);
                const std::optional<tal::fs::Entry> there = co_await std::move(looking);

                much = there ? there->size : 0;
            } catch (const tal::Trouble&) {
            }
        }

        size_ += much;
    }
}

// Makes the folder a copy, a move or a packing goes into when it is not there; refused for want of
// rights, with those of an administrator once agreed to (`lift_or_fail`). One that cannot be made
// ends the operation as failed, with why.
tal::Task<void> Operation::make_target() {
    if (!target_ || (kind_ != Kind::copy && kind_ != Kind::move && kind_ != Kind::restore && kind_ != Kind::pack)) co_return;

    const tal::Path folder_to = kind_ == Kind::pack ? target_->parent() : *target_;
    bool lift = false;

    for (;;) {
        std::string failed;
        tal::Kind kind = tal::Kind::other;
        tal::Path refused;

        try {
            const Lent lent{*this, lift};
            tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(folder_to);

            if (!(co_await std::move(looking)).has_value()) {
                tal::Task<void> making = files_->make(folder_to);

                co_await std::move(making);
            }

            co_return;
        } catch (const tal::Trouble& why) {
            failed = why.what();
            kind = why.kind();
            refused = tal::Path{why.where()};
        }

        tal::Task<bool> asking = lift_or_fail(folder_to, kind, failed, refused);

        if (!co_await std::move(asking)) throw Halted{true};

        lift = true;
    }
}

// The step `at` of what the operation fetches, its bytes counted as they come. A step a pause cuts
// short (`Fetching::cut`, a download) runs on its own and stops at the pause; once resumed it runs
// again and goes on from where it stood. Another rests inside while paused. A trouble ends the
// operation as failed, with why.
tal::Task<void> Operation::fetch(std::size_t at) {
    const std::vector<std::string> names = fetching_->steps();

    for (;;) {
        tal::Task<void> resting = rest();

        co_await std::move(resting);

        current_ = at < names.size() ? names[at] : std::string{};
        progress_ = std::make_shared<tal::Progress>();
        tell_changed();

        if (!fetching_->cut(at)) {
            try {
                tal::Task<void> stepping = fetching_->step(at, progress_, pause_);

                co_await std::move(stepping);
            } catch (const tal::Trouble& why) {
                troubles_.push_back(why.what());

                throw Halted{true};
            }

            co_return;
        }

        tal::Pending<bool> outcome;

        cutting_ = outcome;
        fetch_scope_.run(fetch_step(at, outcome));

        tal::Task<bool> waiting = outcome.task();
        bool whole = false;

        try {
            whole = co_await std::move(waiting);
        } catch (const tal::Trouble& why) {
            cutting_.reset();
            troubles_.push_back(why.what());

            throw Halted{true};
        }

        cutting_.reset();

        if (whole) co_return;
    }
}

// The step `at`, cut short by a pause, run on its own: `outcome` settles true once it is done,
// fails with its trouble, and is left alone when the step is cancelled.
tal::Task<void> Operation::fetch_step(std::size_t at, tal::Pending<bool> outcome) {
    try {
        tal::Task<void> stepping = fetching_->step(at, progress_, pause_);

        co_await std::move(stepping);
    } catch (const tal::Trouble&) {
        cutting_.reset();
        outcome.fail(std::current_exception());

        co_return;
    }

    cutting_.reset();
    outcome.settle(true);
}

// Copies or moves `source` into the folder `into`. A folder never goes into itself, nor a move
// onto itself; a clash with what stands under the name asks (or takes the answer kept for its
// sort): two folders merge, a file is replaced (thrown into the trash first, `throw_aside`, so that
// it can come back), both are kept with the new one under a free name (`vacant`, so that the trace
// knows it), or it is skipped.
tal::Task<void> Operation::place(tal::fs::Entry source, tal::Path into) {
    tal::Path to = into / source.where.name();
    tal::Task<void> placing = place_as(std::move(source), std::move(to));

    co_await std::move(placing);
}

// Copies or moves `source` to `to`, its name there (`place`). In a coming in, its step `logged` of
// the log begins only once its place is free, and under the name it goes by: until then what stands
// there is not its own, and must not be taken for a copy cut short.
tal::Task<void> Operation::place_as(tal::fs::Entry source, tal::Path to, std::optional<std::size_t> logged) {
    const tal::Path into = to.parent();
    const bool inside = folder(source) && into.within(source.where);
    const bool rewriting = binding_of(source) != nullptr && to.same(source.where);

    if (inside || (kind_ == Kind::move && to.same(source.where) && !rewriting)) {
        Question refused{Question::Concern::trouble, source, std::nullopt, inside ? said::operations::inside(source.where.text()) : said::operations::there(source.where.text()), {Answer::skip, Answer::abort}};
        tal::Task<Answer> settling = settle_question(refused);
        const Answer chosen = co_await std::move(settling);

        if (chosen == Answer::abort) throw Halted{true};

        skipped_.push_back(source.where);
        troubles_.push_back(refused.trouble);

        co_return;
    }

    tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(to);
    const std::optional<tal::fs::Entry> found = co_await std::move(looking);
    const std::optional<tal::fs::Entry> there = rewriting ? std::nullopt : found;
    tal::fs::Conflict how = tal::fs::Conflict::fail;
    bool lift = false;

    // What twa furnished gives way to what stands there without a question: the person never
    // chose it, nor knows where it waited. It leaves the library's trash all the same.
    if (there && furnishing(source)) {
        try {
            tal::Task<void> removing = backed_->remove(source.where, tal::fs::Removing{false, false});

            co_await std::move(removing);
        } catch (const tal::Trouble&) {
        }

        co_return;
    }

    if (there) {
        std::vector<Answer> offered = clash_answers(source, *there);

        // An entry of the trash comes back whole or not at all: its record goes with it.
        if (kind_ == Kind::restore) std::erase(offered, Answer::merge);

        tal::Task<Answer> settling = settle_question(Question{Question::Concern::clash, shown(source), there, {}, std::move(offered)});
        const Answer chosen = co_await std::move(settling);

        switch (chosen) {
            case Answer::abort: throw Halted{false};
            case Answer::skip: skipped_.push_back(source.where); co_return;
            case Answer::merge: {
                tal::Task<void> merging = merge(source, to);

                co_await std::move(merging);

                co_return;
            }
            case Answer::replace: {
                tal::Task<Aside> displacing = throw_aside(*there);
                const Aside went = co_await std::move(displacing);

                if (went.skipped) {
                    skipped_.push_back(source.where);

                    co_return;
                }

                // The file there went with the rights of an administrator, so what takes its place
                // needs them too: the question is not asked twice.
                lift = went.lifted;
                how = went.binned ? tal::fs::Conflict::fail : tal::fs::Conflict::replace;

                // Replaced for good, a file read-only or of the system is asked about first, and
                // loses its read-only mark (a refusal then shows in the carrying).
                if (!went.binned) {
                    tal::Task<bool> allowing = allow_readonly(*there, Answer::replace, 0);

                    if (!co_await std::move(allowing)) co_return;

                    if (there->attributes.readonly) {
                        try {
                            tal::Task<void> clearing = clear_readonly(*there);

                            co_await std::move(clearing);
                        } catch (const tal::Trouble&) {
                        }
                    }
                }

                break;
            }
            default: {
                tal::Task<tal::Path> finding = vacant(to);

                to = co_await std::move(finding);

                break;
            }
        }
    }

    if (logged && log_ != nullptr) {
        if (TidyStep& step = log_->steps[*logged]; !step.to.same(to)) {
            step.to = to;
            log_->replanned = true;
        }

        tal::Task<void> beginning = log_step(*logged, true);

        co_await std::move(beginning);
    }

    tal::Task<void> carrying = carry(source, to, how, lift);

    co_await std::move(carrying);
}

// The folders the entries of a move into a library came from, taken away when they are left
// empty (one that is not, or that will not go, stays); the journal makes them again when the move
// is undone.
tal::Task<void> Operation::remove_emptied() {
    for (const tal::Path& one : emptied_) {
        try {
            tal::Task<void> removing = backed_->remove(one, tal::fs::Removing{false, false});

            co_await std::move(removing);
        } catch (const tal::Trouble&) {
        }
    }
}

// Merges the folder `source` into the folder `to` that stands already: every entry of it goes in
// by the same rules, and a moved folder left empty goes.
tal::Task<void> Operation::merge(tal::fs::Entry source, tal::Path to) {
    std::vector<tal::fs::Entry> inside;

    for (;;) {
        std::string failed;

        try {
            tal::Task<std::vector<tal::fs::Entry>> listing = files_->list(source.where);

            inside = co_await std::move(listing);

            break;
        } catch (const tal::Trouble& why) {
            failed = why.what();
        }

        tal::Task<Answer> settling = settle_question(Question{Question::Concern::trouble, source, std::nullopt, failed, {Answer::retry, Answer::skip, Answer::abort}});
        const Answer chosen = co_await std::move(settling);

        if (chosen == Answer::abort) throw Halted{true};

        if (chosen == Answer::skip) {
            skipped_.push_back(source.where);
            troubles_.push_back(failed);

            co_return;
        }
    }

    for (const tal::fs::Entry& one : inside) {
        tal::Task<void> placing = place(one, to);

        co_await std::move(placing);
    }

    if (kind_ != Kind::move) co_return;

    try {
        tal::Task<void> removing = backed_->remove(source.where, tal::fs::Removing{false, false});

        co_await std::move(removing);
    } catch (const tal::Trouble&) {
    }
}

// Whether `one` is what a coming in furnishes: written by twa into the library's trash before the
// operation, to be placed from there.
bool Operation::furnishing(const tal::fs::Entry& one) const { return shelving_ && !root_.empty() && one.where.within(library_trash(root_)); }

// How the CBZ that `one` goes into the library as is to be made; null for one that goes as it is.
const ComicBinding* Operation::binding_of(const tal::fs::Entry& one) const {
    const auto found = bindings_.find(one.where.text());

    return found != bindings_.end() ? &found->second : nullptr;
}

// Copies or moves `source` to `to` by the rule `how`, or gives an entry of the system's trash back
// there (into a folder made when it is gone; one of a library's trash by a move), leaving a trace;
// a move into a library's trash is noted in its ledger first (`note_aside`); a trouble asks whether
// to try again (also with the rights of an administrator, `settle_refusal`), skip the entry or
// stop; with `lift`, it goes with those rights from the first. A comic that goes in as a CBZ is
// written there anew (`bind_comic`). What a coming in furnishes, written
// first into the library's trash, moves out of it even in a copy, so that no copy of it stays
// there.
tal::Task<void> Operation::carry(const tal::fs::Entry& source, const tal::Path& to, tal::fs::Conflict how, bool lift) {
    const bool copying_it = (kind_ == Kind::copy || kind_ == Kind::sync) && !furnishing(source);
    const bool kept_aside = library_of_aside(source.where).has_value();
    const ComicBinding* binding = binding_of(source);

    if (planning_) {
        unpacks_.push_back(Unpack{tal::archive::Pick{source.where, to}, how, lift, Trace{Deed::copied, source.where, to, {}, {}, {}}});

        co_return;
    }

    for (;;) {
        std::string failed;
        tal::Kind kind = tal::Kind::other;
        tal::Path refused;

        try {
            const Lent lent{*this, lift};

            progress_ = std::make_shared<tal::Progress>();

            if (kind_ == Kind::restore) {
                tal::Task<void> founding = files_->make(to.parent());

                co_await std::move(founding);
            }

            if (binding != nullptr) {
                progress_->expect(sizes_[done_]);

                tal::Task<void> rebinding = bind_comic(files_, backed_, source.where, to, *binding, progress_);

                co_await std::move(rebinding);
            } else if (kind_ == Kind::restore && !kept_aside) {
                tal::Task<void> restoring = files_->restore(tal::fs::Trashed{to, source.where}, how);

                co_await std::move(restoring);
            } else if (copying_it) {
                tal::Task<void> copying = files_->copy(source.where, to, tal::fs::Copying{how, progress_.get(), pause_.get()});

                co_await std::move(copying);
            } else {
                tal::Task<void> noting = note_aside(backed_, source.where, to);

                co_await std::move(noting);

                tal::Task<void> moving = files_->move(source.where, to, tal::fs::Moving{how, progress_.get(), pause_.get()});

                co_await std::move(moving);
            }

            partial_ += progress_->total();
            progress_.reset();

            if (binding != nullptr) {
                Trace trace{Deed::bound, source.where, to, binding->kept, {}, {}};

                trace.after.comic = *binding;
                traces_.push_back(std::move(trace));
            } else if (kind_ == Kind::restore && !kept_aside) traces_.push_back(Trace{Deed::restored, origin_of(source.where), to, source.where, {}, {}});
            else traces_.push_back(Trace{copying_it ? Deed::copied : Deed::moved, source.where, to, {}, {}, {}});

            co_return;
        } catch (const tal::Trouble& why) {
            failed = why.what();
            kind = why.kind();
            refused = tal::Path{why.where()};
        }

        progress_.reset();

        tal::Task<Refusal> judging = refusal_of(kind, failed, refused.empty() ? to : refused);
        const Refusal refusal = co_await std::move(judging);

        failed = refusal.said;

        tal::Task<Answer> settling = settle_refusal(shown(source), refusal, {Answer::retry, Answer::skip, Answer::abort});
        const Answer chosen = co_await std::move(settling);

        if (chosen == Answer::abort) throw Halted{true};

        if (chosen == Answer::skip) {
            skipped_.push_back(source.where);
            troubles_.push_back(failed);

            co_return;
        }

        lift = chosen == Answer::elevate;
    }
}

// What a copy out of an archive planned (`carry`, the way cleared for every entry), unpacked in one
// pass through the archive for each way of meeting what stands there (where something stood, it was
// thrown aside first, unless the trash was missing and the way is to replace it), its bytes counted
// as they come; then every entry is done, with its trace. A trouble asks whether to try again (also
// with the rights of an administrator, `settle_refusal`), skip what is left or stop: the pass that
// failed leaves nothing of itself behind.
tal::Task<void> Operation::unpack_planned() {
    for (const tal::fs::Conflict how : {tal::fs::Conflict::fail, tal::fs::Conflict::replace}) {
        std::vector<tal::archive::Pick> picks;
        std::vector<Trace> traced;
        bool lift = false;

        for (const Unpack& one : unpacks_) {
            if (one.how != how) continue;

            picks.push_back(one.pick);
            traced.push_back(one.trace);
            lift = lift || one.lift;
        }

        if (picks.empty()) continue;

        for (;;) {
            std::string failed;
            tal::Kind kind = tal::Kind::other;
            tal::Path refused_at;

            try {
                const Lent lent{*this, lift};
                tal::Task<std::optional<tal::archive::Archive>> finding = archive_of(files_, picks.front().inner);
                const std::optional<tal::archive::Archive> archive = co_await std::move(finding);

                if (!archive) throw tal::Trouble{tal::Kind::missing, said::operations::archive_gone(), picks.front().inner.text()};

                std::vector<tal::archive::Pick> inner;
                std::set<std::string> refused_names;

                for (const tal::archive::Pick& one : picks) inner.push_back(tal::archive::Pick{inner_of(*archive, one.inner), one.to});

                const std::vector<tal::archive::Pick> asked = inner;

                current_ = std::string{archive->where().name()};
                progress_ = std::make_shared<tal::Progress>();
                tell_changed();

                tal::Task<std::vector<tal::archive::Member>> extracting = archive->extracted(std::move(inner), how, progress_.get());
                const std::vector<tal::archive::Member> refused = co_await std::move(extracting);

                partial_ += progress_->total();
                progress_.reset();

                for (const tal::archive::Member& one : refused) {
                    skipped_.push_back(archive->where() / one.name.stored());
                    troubles_.push_back(said::operations::refused_member(std::string{one.name.stored()}, refusal_said(one.refusal)));
                    refused_names.emplace(one.name.stored());
                }

                // A member picked by itself and refused left no copy to trace.
                for (std::size_t at = 0; at < traced.size(); ++at)
                    if (!refused_names.contains(std::string{asked[at].inner.stored()})) traces_.push_back(traced[at]);

                break;
            } catch (const tal::Trouble& why) {
                failed = why.what();
                kind = why.kind();
                refused_at = tal::Path{why.where()};
            }

            progress_.reset();

            // Refused outside the archive, a place it goes to takes no writing; refused in it, a
            // member is locked by another password than the one the archive was opened with.
            const std::optional<tal::Path> unpacked_from = archive_along(picks.front().inner);

            if (kind == tal::Kind::denied && (refused_at.empty() || (unpacked_from && (refused_at.same(*unpacked_from) || refused_at.within(*unpacked_from))))) {
                failed = said::archive::wrong_password();
                kind = tal::Kind::other;
            }

            tal::Task<Refusal> judging = refusal_of(kind, failed, refused_at);
            const Refusal refusal = co_await std::move(judging);

            failed = refusal.said;

            tal::Task<Answer> settling = settle_refusal(sources_.front(), refusal, {Answer::retry, Answer::skip, Answer::abort});
            const Answer chosen = co_await std::move(settling);

            lift = chosen == Answer::elevate;

            if (chosen == Answer::abort) throw Halted{true};

            if (chosen == Answer::skip) {
                for (const Trace& one : traced) skipped_.push_back(one.from);

                troubles_.push_back(failed);

                break;
            }
        }
    }

    unpacks_.clear();
}

// Writes the archive anew by the rewrite asked for (`Kind::archive`). The archive is opened and
// must be one its readers write. What is moved out is unpacked first, in one pass, each entry's way
// cleared as for a copy, and then removed from the archive; what is added is asked about where a
// name in the archive is taken (`plan_additions`), and members that cannot be carried over are
// asked about (`keep_refused`). The new version is written beside the archive and takes its place
// (`put_in_place`); what was moved in is thrown away last. Refused for want of rights, it may be
// written with those of an administrator (`lift_or_fail`). The bytes are counted as they are
// written.
tal::Task<void> Operation::rewrite_archive() {
    Rewrite& job = *rewrite_;
    std::optional<tal::archive::Archive> archive;
    std::string failed;

    try {
        tal::Task<std::optional<tal::archive::Archive>> opening = archive_of(files_, job.archive);

        archive = co_await std::move(opening);

        if (!archive) failed = said::operations::archive_gone();
        else if (!archive->writable()) failed = said::archive::read_only(std::string{job.archive.name()});
    } catch (const tal::Trouble& why) {
        failed = why.what();
    }

    if (!failed.empty()) {
        troubles_.push_back(failed);

        throw Halted{true};
    }

    for (const tal::archive::Member& one : archive->members()) size_ += one.size;

    std::vector<tal::archive::Change> changes = job.changes;

    if (!job.taken.empty()) {
        planning_ = true;

        for (const tal::fs::Entry& one : job.taken) {
            current_ = std::string{one.where.name()};
            tell_changed();

            tal::Task<void> placing = place(one, job.out);

            co_await std::move(placing);
        }

        tal::Task<void> unpacking_them = unpack_planned();

        co_await std::move(unpacking_them);
        planning_ = false;

        for (const Trace& one : traces_)
            if (one.deed == Deed::copied && one.from.within(job.archive)) changes.push_back(tal::archive::Change{tal::archive::Change::Kind::remove, inner_of(*archive, one.from), {}, {}});

        if (changes.empty()) co_return;
    }

    tal::Task<std::vector<tal::archive::Change>> planning = plan_additions(*archive);
    const std::vector<tal::archive::Change> added = co_await std::move(planning);

    changes.insert(changes.end(), added.begin(), added.end());

    if (changes.empty()) co_return;

    tal::Task<bool> asking = keep_refused(*archive, changes);

    if (!co_await std::move(asking)) throw Halted{false};

    std::string mark;

    for (const std::byte one : tal::crypto::random(6)) {
        mark += "0123456789abcdef"[std::to_integer<unsigned>(one) >> 4];
        mark += "0123456789abcdef"[std::to_integer<unsigned>(one) & 15];
    }

    const tal::Path made = job.archive.parent() / ("." + std::string{job.archive.name()} + "." + mark + ".new");
    std::vector<tal::archive::Member> left;

    current_ = std::string{job.archive.name()};
    progress_ = std::make_shared<tal::Progress>();
    tell_changed();

    bool lift = false;

    for (;;) {
        tal::Kind kind = tal::Kind::other;
        tal::Path refused;

        failed.clear();

        try {
            const Lent lent{*this, lift};

            // An archive writes through the files it was opened with.
            if (lift) {
                tal::Task<std::optional<tal::archive::Archive>> opening = archive_of(files_, job.archive);

                archive = co_await std::move(opening);

                if (!archive) throw tal::Trouble{tal::Kind::missing, said::operations::archive_gone(), job.archive.text()};
            }

            tal::Task<std::vector<tal::archive::Member>> writing = archive->rewritten(changes, made, files_, progress_.get());

            left = co_await std::move(writing);

            break;
        } catch (const tal::Trouble& why) {
            failed = why.what();
            kind = why.kind();
            refused = tal::Path{why.where()};
        }

        // Refused at the archive itself, it is what lies in it that will not be read.
        if (refused.same(job.archive)) kind = tal::Kind::other;

        tal::Task<bool> asking_rights = lift_or_fail(job.archive, kind, failed, refused);

        if (!co_await std::move(asking_rights)) {
            progress_.reset();

            throw Halted{true};
        }

        lift = true;
        progress_ = std::make_shared<tal::Progress>();
    }

    partial_ += progress_->done();
    progress_.reset();

    for (const tal::archive::Member& one : left) {
        skipped_.push_back(job.archive / one.name.stored());
        troubles_.push_back(said::operations::refused_member(std::string{one.name.stored()}, refusal_said(one.refusal)));
    }

    tal::Task<void> placing = put_in_place(made, job.archive, job.keep_old, lift);

    co_await std::move(placing);

    if (!job.moving) co_return;

    for (std::size_t at = 0; at < job.added.size(); ++at) {
        if (std::any_of(skipped_.begin(), skipped_.end(), [this, at](const tal::Path& one) { return one.same(sources_[at].where); })) continue;

        tal::Task<void> throwing = throw_away(at, true);

        co_await std::move(throwing);
    }
}

// The changes that add what the rewrite asked to add into its folder of `archive`: each entry under
// its name, or, where the archive holds that name already, as the question about it says (replace
// it, keep both with the new one under a free name, merge two folders, the new files replacing
// those of their names, or skip it). An entry that holds the archive itself cannot go into it.
tal::Task<std::vector<tal::archive::Change>> Operation::plan_additions(const tal::archive::Archive& archive) {
    std::vector<tal::archive::Change> made;
    const Rewrite& job = *rewrite_;

    for (const tal::fs::Entry& source : job.added) {
        current_ = std::string{source.where.name()};
        tell_changed();

        if (job.archive.within(source.where) || job.archive.same(source.where)) {
            Question refused{Question::Concern::trouble, source, std::nullopt, said::operations::inside(source.where.text()), {Answer::skip, Answer::abort}};
            tal::Task<Answer> settling = settle_question(refused);

            if (co_await std::move(settling) == Answer::abort) throw Halted{true};

            skipped_.push_back(source.where);
            troubles_.push_back(refused.trouble);

            continue;
        }

        tal::Path to = job.archive / std::string{(job.into / std::string{source.where.name()}).stored()};
        tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(to);
        const std::optional<tal::fs::Entry> there = co_await std::move(looking);

        if (there) {
            std::vector<Answer> offered = clash_answers(source, *there);
            tal::Task<Answer> settling = settle_question(Question{Question::Concern::clash, source, there, {}, std::move(offered)});
            const Answer chosen = co_await std::move(settling);

            if (chosen == Answer::abort) throw Halted{false};

            if (chosen == Answer::skip) {
                skipped_.push_back(source.where);

                continue;
            }

            if (chosen == Answer::both) {
                tal::Task<tal::Path> finding = vacant(to);

                to = co_await std::move(finding);
            }
        }

        made.push_back(tal::archive::Change{tal::archive::Change::Kind::add, inner_of(archive, to), source.where, {}});
    }

    co_return made;
}

// Whether the rewrite goes on when members of `archive` that cannot be unpacked would stay behind
// (`changes` remove none of them): it asks, naming the first of them; skipping them goes on.
tal::Task<bool> Operation::keep_refused(const tal::archive::Archive& archive, const std::vector<tal::archive::Change>& changes) {
    std::vector<std::string> refused;

    for (const tal::archive::Member& one : archive.members()) {
        if (one.refusal == tal::archive::Refusal::none) continue;

        const bool removed = std::any_of(changes.begin(), changes.end(), [&one](const tal::archive::Change& change) {
            return change.kind == tal::archive::Change::Kind::remove && (change.inner.empty() || one.name.same(change.inner) || one.name.within(change.inner));
        });

        if (!removed) refused.emplace_back(one.name.stored());
    }

    if (refused.empty()) co_return true;

    std::string named;

    for (std::size_t at = 0; at < refused.size() && at < 3; ++at) named += (at == 0 ? "" : ", ") + refused[at];

    if (refused.size() > 3) named += ", …";

    tal::fs::Entry shown;

    shown.where = archive.where();

    tal::Task<Answer> settling = settle_question(Question{Question::Concern::trouble, shown, std::nullopt, said::operations::left_out(refused.size(), std::to_string(refused.size()), named), {Answer::skip, Answer::abort}});

    co_return co_await std::move(settling) == Answer::skip;
}

// The archive written anew at `made` put in the place of `place`: the old version thrown into the
// trash first (`keep_old`; where there is no trash, the operation asks whether to delete it for
// good instead), or deleted for good; then the new one moved into its place, with the rights of an
// administrator from the first when `lift`, or once refused without them (`lift_or_fail`). A
// failure on the way gives the old version its place back and takes the new one away. The traces:
// the old version thrown away and the new one come in (as if given back from the trash, so that
// undoing throws it there and redoing gives it back); deleted for good, nothing that can be undone.
tal::Task<void> Operation::put_in_place(tal::Path made, tal::Path place, bool keep_old, bool lift) {
    std::optional<tal::Path> kept;

    for (;;) {
        std::string failed;
        tal::Kind kind = tal::Kind::other;
        tal::Path refused;
        bool throwing_old = false;

        kept.reset();

        try {
            const Lent lent{*this, lift};

            throwing_old = keep_old;

            if (keep_old) {
                tal::Task<tal::fs::Trashed> throwing = files_->trash(place);

                kept = (co_await std::move(throwing)).kept;
            } else {
                tal::Task<void> removing = files_->remove(place, tal::fs::Removing{false, false});

                co_await std::move(removing);
            }

            throwing_old = false;

            tal::Task<void> moving = files_->move(made, place, tal::fs::Moving{tal::fs::Conflict::fail});

            co_await std::move(moving);

            break;
        } catch (const tal::Trouble& why) {
            failed = why.what();
            kind = why.kind();
            refused = tal::Path{why.where()};
        }

        if (kept) {
            try {
                const Lent lent{*this, lift};
                tal::Task<void> restoring = files_->restore(tal::fs::Trashed{place, *kept}, tal::fs::Conflict::fail);

                co_await std::move(restoring);
            } catch (const tal::Trouble&) {
            }
        }

        bool failing = true;

        if (throwing_old && kind == tal::Kind::unsupported) {
            tal::fs::Entry shown;

            shown.where = place;

            tal::Task<Answer> settling = settle_question(Question{Question::Concern::trashless, shown, std::nullopt, failed, {Answer::erase, Answer::abort}});

            if (co_await std::move(settling) == Answer::erase) {
                keep_old = false;

                continue;
            }

            failing = false;
        } else {
            tal::Task<bool> asking = lift_or_fail(place, kind, failed, refused);

            if (co_await std::move(asking)) {
                lift = true;

                continue;
            }
        }

        try {
            const Lent lent{*this, lift};
            tal::Task<void> removing = files_->remove(made, tal::fs::Removing{false, false});

            co_await std::move(removing);
        } catch (const tal::Trouble&) {
        }

        throw Halted{failing};
    }

    if (!kept) {
        traces_.push_back(Trace{Deed::erased, place, {}, {}, {}, {}});

        co_return;
    }

    traces_.push_back(Trace{Deed::trashed, place, {}, *kept, {}, {}});
    traces_.push_back(Trace{Deed::restored, place, place, {}, {}, {}});
}

// Packs the sources into a new archive at the target, of the format asked for (`Kind::pack`), each
// under its name or the one given; a name taken asks as a copy does (replace it, the old one thrown
// into the trash first; keep both, the new one under a free name; skip). Refused for want of
// rights, it may be written with those of an administrator (`lift_or_fail`). The bytes are counted
// as they are written; links among what is packed are left out and said so. The trace: the archive
// come in (as if given back from the trash, so that undoing throws it there and redoing gives it
// back).
tal::Task<void> Operation::pack_archive() {
    tal::Path into = *target_;
    bool lift = false;
    bool replacing = false;
    tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(into);
    const std::optional<tal::fs::Entry> there = co_await std::move(looking);

    if (there) {
        tal::fs::Entry made;

        made.where = into;

        tal::Task<Answer> settling = settle_question(Question{Question::Concern::clash, made, there, {}, {Answer::replace, Answer::both, Answer::skip, Answer::abort}});
        const Answer chosen = co_await std::move(settling);

        if (chosen == Answer::abort) throw Halted{false};

        if (chosen == Answer::skip) {
            skipped_.push_back(into);

            co_return;
        }

        if (chosen == Answer::both) {
            tal::Task<tal::Path> finding = vacant(into);

            into = co_await std::move(finding);
        } else {
            tal::Task<Aside> displacing = throw_aside(*there);
            const Aside went = co_await std::move(displacing);

            if (went.skipped) {
                skipped_.push_back(into);

                co_return;
            }

            lift = went.lifted;
            replacing = !went.binned;
        }
    }

    std::vector<tal::archive::Piece> pieces;

    for (std::size_t at = 0; at < sources_.size(); ++at)
        pieces.push_back(tal::archive::Piece{sources_[at].where, tal::Path{at < packed_names_.size() ? std::string_view{packed_names_[at]} : sources_[at].where.name()}});

    current_ = std::string{into.name()};
    progress_ = std::make_shared<tal::Progress>();
    tell_changed();

    std::vector<tal::archive::Member> left;

    for (;;) {
        std::string failed;
        tal::Kind kind = tal::Kind::other;
        tal::Path refused;

        try {
            const Lent lent{*this, lift};

            if (replacing) {
                tal::Task<void> removing = files_->remove(into, tal::fs::Removing{false, true});

                co_await std::move(removing);
                replacing = false;
            }

            tal::Task<std::vector<tal::archive::Member>> packing = tal::archive::packed(into, *format_, pieces, files_, tal::Port<tal::archive::Archiving>{}, progress_.get(), lock_);

            left = co_await std::move(packing);

            break;
        } catch (const tal::Trouble& why) {
            failed = why.what();
            kind = why.kind();
            refused = tal::Path{why.where()};
        }

        tal::Task<bool> asking = lift_or_fail(into, kind, failed, refused);

        if (!co_await std::move(asking)) {
            progress_.reset();

            throw Halted{true};
        }

        lift = true;
        progress_ = std::make_shared<tal::Progress>();
    }

    partial_ += progress_->done();
    progress_.reset();

    for (const tal::archive::Member& one : left) {
        skipped_.push_back(tal::Path{one.name.stored()});
        troubles_.push_back(said::operations::refused_member(std::string{one.name.stored()}, refusal_said(one.refusal)));
    }

    traces_.push_back(Trace{Deed::restored, into, into, {}, {}, {}});
}

// Throws the source `at` into the trash, or erases it; one of the trash goes from there for good,
// with the trash's record of it. Where there is no trash (tal refuses rather than destroy), the
// operation asks whether to erase it instead. A file read-only or of the system is asked about
// before it is erased for good (`allow_readonly`), its read-only mark taken away first; a folder
// the system will not erase for the read-only files in it (as Windows does) has those asked about
// once, freed and the folder erased again. A refusal is said as the person can act on it, and may
// be tried again with the rights of an administrator (`settle_refusal`): into the trash of the
// person all the same.
tal::Task<void> Operation::throw_away(std::size_t at, bool trash) {
    const tal::fs::Entry source = sources_[at];
    const bool kept_in_trash = at < origins_.size();
    std::vector<tal::fs::Entry> freeing;
    bool asked = false;
    bool searched = false;
    bool lift = false;

    for (;;) {
        if (!trash && !kept_in_trash && !asked && !folder(source)) {
            asked = true;

            tal::Task<bool> allowing = allow_readonly(source, Answer::erase, 0);

            if (!co_await std::move(allowing)) co_return;

            if (source.attributes.readonly) freeing.push_back(source);
        }

        std::string failed;
        tal::Path refused;
        bool trashless = false;
        bool denied = false;

        try {
            const Lent lent{*this, lift};

            for (const tal::fs::Entry& one : freeing) {
                tal::Task<void> clearing = clear_readonly(one);

                co_await std::move(clearing);
            }

            freeing.clear();

            if (trash) {
                tal::Task<tal::fs::Trashed> throwing = files_->trash(source.where);
                const tal::fs::Trashed went = co_await std::move(throwing);

                traces_.push_back(Trace{Deed::trashed, source.where, {}, went.kept, {}, {}});
            } else if (kept_in_trash && library_of_aside(source.where)) {
                tal::Task<void> removing = files_->remove(source.where, tal::fs::Removing{false, true});

                co_await std::move(removing);
                traces_.push_back(Trace{Deed::erased, origins_[at].absolute() ? origins_[at] : source.where, {}, source.where, {}, {}});
            } else if (kept_in_trash) {
                tal::Task<void> erasing = files_->erase(tal::fs::Trashed{origins_[at], source.where});

                co_await std::move(erasing);
                traces_.push_back(Trace{Deed::erased, origins_[at], {}, source.where, {}, {}});
            } else {
                tal::Task<void> removing = files_->remove(source.where, tal::fs::Removing{false, true});

                co_await std::move(removing);
                traces_.push_back(Trace{Deed::erased, source.where, {}, {}, {}, {}});
            }

            co_return;
        } catch (const tal::Trouble& why) {
            failed = why.what();
            refused = tal::Path{why.where()};
            trashless = trash && why.kind() == tal::Kind::unsupported;
            denied = why.kind() == tal::Kind::denied;
        }

        if (denied && !trash && !kept_in_trash && !searched && folder(source)) {
            searched = true;

            tal::Task<std::vector<tal::fs::Entry>> finding = readonly_within(source.where);
            std::vector<tal::fs::Entry> fastened = co_await std::move(finding);

            if (!fastened.empty()) {
                tal::Task<bool> allowing = allow_readonly(source, Answer::erase, fastened.size());

                if (!co_await std::move(allowing)) co_return;

                freeing = std::move(fastened);

                continue;
            }
        }

        Answer chosen = Answer::retry;

        if (trashless) {
            tal::Task<Answer> settling = settle_question(Question{Question::Concern::trashless, shown(source), std::nullopt, failed, {Answer::erase, Answer::skip, Answer::abort}});

            chosen = co_await std::move(settling);
        } else {
            tal::Task<Refusal> judging = refusal_of(denied ? tal::Kind::denied : tal::Kind::other, failed, refused.empty() ? source.where : refused);
            const Refusal refusal = co_await std::move(judging);

            failed = refusal.said;

            tal::Task<Answer> settling = settle_refusal(shown(source), refusal, {Answer::retry, Answer::skip, Answer::abort});

            chosen = co_await std::move(settling);
        }

        if (chosen == Answer::abort) throw Halted{!trashless};

        if (chosen == Answer::erase) {
            trash = false;

            continue;
        }

        if (chosen == Answer::skip) {
            skipped_.push_back(source.where);
            troubles_.push_back(failed);

            co_return;
        }

        lift = chosen == Answer::elevate;
    }
}

// Whether the file `one`, read-only or of the system, may be erased (`doing` Erase) or replaced
// (Replace) all the same, or the folder `one` with `inside` read-only files in it erased: asked
// (`Question::Concern::readonly`) unless there is nothing to ask about. Skip leaves the entry
// (skipped) and gives false; Abort stops the operation.
tal::Task<bool> Operation::allow_readonly(tal::fs::Entry one, Answer doing, std::size_t inside) {
    if (inside == 0 && !one.attributes.readonly && !one.attributes.system) co_return true;

    std::string said;

    if (inside > 0) said = said::forms::readonly::inside(inside, std::to_string(inside));
    else if (doing == Answer::replace) said = one.attributes.readonly ? said::forms::readonly::replace() : said::forms::readonly::system_replace();
    else said = one.attributes.readonly ? said::forms::readonly::erase() : said::forms::readonly::system_erase();

    tal::Task<Answer> settling = settle_question(Question{Question::Concern::readonly, shown(one), std::nullopt, std::move(said), {doing, Answer::skip, Answer::abort}});
    const Answer chosen = co_await std::move(settling);

    if (chosen == Answer::abort) throw Halted{false};

    if (chosen == Answer::skip) {
        skipped_.push_back(one.where);

        co_return false;
    }

    co_return true;
}

// The entries inside the folder `folder` marked read-only; none when it cannot be walked.
tal::Task<std::vector<tal::fs::Entry>> Operation::readonly_within(tal::Path folder) const {
    std::vector<tal::fs::Entry> found;

    try {
        tal::Task<std::vector<tal::fs::Entry>> walking = files_->walk(folder);

        for (tal::fs::Entry& one : co_await std::move(walking))
            if (one.attributes.readonly) found.push_back(std::move(one));
    } catch (const tal::Trouble&) {
    }

    co_return found;
}

// Takes the read-only mark from `one`, its other attributes kept.
tal::Task<void> Operation::clear_readonly(const tal::fs::Entry& one) {
    tal::fs::Attributes freed = one.attributes;

    freed.readonly = false;

    tal::Task<void> changing = files_->change(one.where, tal::fs::Changing{freed, std::nullopt, std::nullopt});

    co_await std::move(changing);
}

// What a refusal of the kind `kind` at `where` says to the person (`judged_refusal`), offering the
// rights of an administrator where they may help: in every operation that changes what a person
// has, not in an attempt made with them already, and where the system has a way to them
// (`tal::fs::Elevation::available`).
tal::Task<Refusal> Operation::refusal_of(tal::Kind kind, std::string said, tal::Path where) const {
    const bool changing = kind_ != Kind::check && kind_ != Kind::review && kind_ != Kind::fetch;
    const bool lifting = changing && !lifting_ && queue_ != nullptr && queue_->elevation()->available();
    tal::Task<Refusal> judging = judged_refusal(files_, lifting, kind, std::move(said), std::move(where));

    co_return co_await std::move(judging);
}

// Whether a step the operation cannot go on without, refused (`kind`, `said`, `where`), goes again
// with the rights of an administrator: asked about `concerned` where they may help
// (`settle_refusal`). Any other trouble, and Abort, leaves why among the troubles, for the
// operation to fail.
tal::Task<bool> Operation::lift_or_fail(tal::Path concerned, tal::Kind kind, std::string said, tal::Path where) {
    tal::Task<Refusal> judging = refusal_of(kind, std::move(said), where.empty() ? concerned : std::move(where));
    const Refusal refusal = co_await std::move(judging);

    if (refusal.liftable) {
        tal::fs::Entry shown_as;

        shown_as.where = std::move(concerned);

        tal::Task<Answer> settling = settle_refusal(shown_as, refusal, {Answer::abort});

        if (co_await std::move(settling) == Answer::elevate) co_return true;
    }

    troubles_.push_back(refusal.said);

    co_return false;
}

// Asks about the refusal `refusal` of `concerned` with the answers `offered`, and "As
// administrator" before them when it is liftable. That answer starts the helper with the rights of
// an administrator, unless it runs already (the system asks the person), and comes back for the
// step to be tried again with its files (`Lent`), while what goes along with the steps (the log,
// the ledger of a library's trash) is written by the person where they may (`backed_`); refused, or
// impossible, the question comes again saying so, and an answer of "As administrator" kept for the
// rest is forgotten.
tal::Task<Answer> Operation::settle_refusal(tal::fs::Entry concerned, Refusal refusal, std::vector<Answer> offered) {
    for (;;) {
        std::vector<Answer> asked = offered;

        if (refusal.liftable) asked.insert(asked.begin(), Answer::elevate);

        tal::Task<Answer> settling = settle_question(Question{Question::Concern::trouble, concerned, std::nullopt, refusal.said, std::move(asked)});
        const Answer chosen = co_await std::move(settling);

        if (chosen != Answer::elevate) co_return chosen;

        if (lifted_ && queue_->elevation()->running()) co_return chosen;

        try {
            tal::Task<tal::Port<tal::fs::Files>> lifting = queue_->elevation()->files();

            lifted_ = overlaid(files_, co_await std::move(lifting));
            backed_ = tal::Port<tal::fs::Files>{std::make_shared<BackedFiles>(files_, queue_->elevation())};
            tell_changed();

            co_return chosen;
        } catch (const tal::Trouble& why) {
            refusal.liftable = why.kind() == tal::Kind::refused;
            refusal.said = why.kind() == tal::Kind::refused ? said::operations::lift_refused() : why.kind() == tal::Kind::unsupported ? said::operations::lift_unsupported() : std::string{why.what()};
        }

        std::erase_if(always_, [](const std::pair<int, Answer>& kept) { return kept.second == Answer::elevate; });
    }
}

// Puts `target`, which a file is about to replace, out of its way (`displace`), telling whether it
// went to a trash. Refused for want of rights that those of an administrator may help with, it asks
// (`settle_refusal`) and goes with them, or the entry that was to replace it is passed over. Where
// there is no trash, or the trash will not take it, it stays to be replaced for good, as before
// there was a way back.
tal::Task<Operation::Aside> Operation::throw_aside(tal::fs::Entry target) {
    Aside made;

    for (;;) {
        std::string failed;
        tal::Path refused;

        try {
            const Lent lent{*this, made.lifted};
            tal::Task<void> displacing = displace(target);

            co_await std::move(displacing);
            made.binned = true;

            co_return made;
        } catch (const tal::Trouble& why) {
            if (why.kind() != tal::Kind::denied) co_return made;

            failed = why.what();
            refused = tal::Path{why.where()};
        }

        // Tried with those rights already, nothing more can be asked for.
        if (made.lifted) co_return made;

        tal::Task<Refusal> judging = refusal_of(tal::Kind::denied, failed, refused.empty() ? target.where : refused);
        const Refusal refusal = co_await std::move(judging);

        if (!refusal.liftable) co_return made;

        tal::Task<Answer> settling = settle_refusal(shown(target), refusal, {Answer::retry, Answer::skip, Answer::abort});
        const Answer chosen = co_await std::move(settling);

        if (chosen == Answer::abort) {
            troubles_.push_back(refusal.said);

            throw Halted{true};
        }

        if (chosen == Answer::skip) {
            troubles_.push_back(refusal.said);
            made.skipped = true;

            co_return made;
        }

        made.lifted = chosen == Answer::elevate;
    }
}

// Throws `target` into the trash, leaving a trace. What a thing given back from the trash of a
// library replaces there is put aside into that trash in turn (`put_aside`, noted in its ledger,
// `note_aside`), as a move.
tal::Task<void> Operation::displace(tal::fs::Entry target) {
    std::optional<tal::Path> root;

    if (kind_ == Kind::restore)
        for (const tal::fs::Entry& one : sources_)
            if (const std::optional<tal::Path> owner = library_of_aside(one.where); owner && target.where.within(*owner)) root = owner;

    if (root) {
        const tal::Path kept = put_aside(*root, target.where.name(), tal::Port<tal::Clock>{});
        tal::Task<void> founding = files_->make(kept.parent());

        co_await std::move(founding);

        tal::Task<void> noting = note_aside(backed_, target.where, kept);

        co_await std::move(noting);

        tal::Task<void> moving = files_->move(target.where, kept, tal::fs::Moving{tal::fs::Conflict::fail});

        co_await std::move(moving);
        traces_.push_back(Trace{Deed::moved, target.where, kept, {}, {}, {}});

        co_return;
    }

    tal::Task<tal::fs::Trashed> throwing = files_->trash(target.where);
    const tal::fs::Trashed went = co_await std::move(throwing);

    traces_.push_back(Trace{Deed::trashed, target.where, {}, went.kept, {}, {}});
}

// Undoes or redoes the step `at` (`undo_step`, `redo_step`), noting it among those replayed. A
// trouble asks whether to try again (also with the rights of an administrator, `settle_refusal`),
// skip the step or stop; a copy that cannot go back to the trash asks whether to erase it instead.
// A change of properties refused stops, unless the rights of an administrator may help: then it
// asks too.
tal::Task<void> Operation::replay(std::size_t at) {
    Trace& step = steps_[at];
    bool erasing = false;
    bool lift = false;

    for (;;) {
        std::string failed;
        tal::Kind kind = tal::Kind::other;
        tal::Path refused;
        bool trashless = false;

        try {
            const Lent lent{*this, lift};

            if (kind_ == Kind::undo) {
                tal::Task<void> undoing = undo_step(step, erasing);

                co_await std::move(undoing);
            } else {
                tal::Task<void> redoing = redo_step(step);

                co_await std::move(redoing);
            }

            replayed_.push_back(at);

            co_return;
        } catch (const tal::Trouble& why) {
            failed = why.what();
            kind = why.kind();
            refused = tal::Path{why.where()};
            trashless = kind_ == Kind::undo && step.deed == Deed::copied && why.kind() == tal::Kind::unsupported;
        }

        tal::fs::Entry source;

        source.where = step.to.empty() || (kind_ == Kind::rename && !passing_name(step.from.name())) ? step.from : step.to;

        tal::Task<Refusal> judging = refusal_of(kind, failed, refused.empty() ? source.where : refused);
        const Refusal refusal = co_await std::move(judging);

        failed = refusal.said;

        // A change of properties refused stops, unless the rights of an administrator may help.
        if (kind_ == Kind::alter && !refusal.liftable) {
            troubles_.push_back(failed);

            throw Halted{true};
        }

        Answer chosen = Answer::retry;

        if (trashless) {
            tal::Task<Answer> settling = settle_question(Question{Question::Concern::trashless, source, std::nullopt, failed, {Answer::erase, Answer::skip, Answer::abort}});

            chosen = co_await std::move(settling);
        } else {
            std::vector<Answer> offered{Answer::retry, Answer::skip, Answer::abort};

            if (kind_ == Kind::alter) offered = {Answer::abort};

            tal::Task<Answer> settling = settle_refusal(source, refusal, std::move(offered));

            chosen = co_await std::move(settling);
        }

        if (chosen == Answer::abort) {
            if (kind_ == Kind::alter) troubles_.push_back(failed);

            throw Halted{!trashless};
        }

        if (chosen == Answer::erase) erasing = true;

        if (chosen == Answer::skip) {
            // An entry under a passing name is passed over with its ring (`close_ring`).
            if (kind_ != Kind::rename || !passing_name(step.from.name())) skipped_.push_back(source.where);

            troubles_.push_back(failed);

            co_return;
        }

        lift = chosen == Answer::elevate;
    }
}

// Whether the step `at` of a renaming waits in vain: its ring was given up, or an entry passed over
// still has the name it gives.
bool Operation::barred(std::size_t at) const {
    const auto done = [this](std::size_t step) { return std::find(replayed_.begin(), replayed_.end(), step) != replayed_.end(); };

    for (std::size_t before = 0; before < at; ++before)
        if (!done(before) && ((rings_[at] != 0 && rings_[before] == rings_[at]) || steps_[before].from.same(steps_[at].to))) return true;

    return false;
}

// Notes that `one` was passed over, and `why`.
void Operation::pass_over(const tal::Path& one, std::string why) {
    skipped_.push_back(one);
    troubles_.push_back(std::move(why));
}

// Gives the name of the step `at` of a renaming (`replay`), unless it waits in vain (`barred`):
// then the entry is passed over, and why. A step passed over, or a halt, among names changing
// places takes back those already given there (`close_ring`), so that none stays under a passing
// name.
tal::Task<void> Operation::give_name(std::size_t at) {
    const std::size_t replayed_before = replayed_.size();
    std::optional<Halted> halted;

    if (barred(at)) {
        // An entry under a passing name was passed over with its ring.
        if (!passing_name(steps_[at].from.name())) pass_over(steps_[at].from, said::renaming::waited(std::string{steps_[at].from.name()}));

        co_return;
    }

    try {
        tal::Task<void> giving = replay(at);

        co_await std::move(giving);
    } catch (const Halted& why) {
        halted = why;
    }

    if (replayed_.size() == replayed_before && rings_[at] != 0) {
        tal::Task<void> closing = close_ring(at);

        co_await std::move(closing);
    }

    if (halted) throw *halted;
}

// Takes back the names given in the ring of the step `at` before it, the last first, their entries
// passed over; one that cannot be taken back stays as it is, and why.
tal::Task<void> Operation::close_ring(std::size_t at) {
    for (std::size_t step = at; step-- > 0 && rings_[step] == rings_[at];) {
        const auto done = std::find(replayed_.begin(), replayed_.end(), step);

        if (done == replayed_.end()) continue;

        std::string failed;

        try {
            bool erasing = false;
            tal::Task<void> undoing = undo_step(steps_[step], erasing);

            co_await std::move(undoing);
        } catch (const tal::Trouble& why) {
            failed = why.what();
        }

        if (!failed.empty()) {
            troubles_.push_back(failed);

            continue;
        }

        replayed_.erase(done);
        std::erase_if(traces_, [this, step](const Trace& one) { return one == steps_[step]; });
        pass_over(steps_[step].from, said::renaming::waited(std::string{steps_[step].from.name()}));
    }
}

// Undoes `step`: a copy goes to the trash (or, `erasing`, for good), a move goes back (into a
// library's trash noted in its ledger, `note_aside`) and an entry thrown away comes back from the
// trash (into a folder made again when it is gone: `make` leaves one that is there), a link or a
// shortcut made goes (never what it leads to), a folder made goes when it is empty, an empty file
// made goes while it is still empty, an entry altered takes its properties as they were, and an
// entry given back from the trash goes there again (where the trash keeps it now goes into the
// step); what a CBZ was made of comes back and the CBZ goes. What stands in the way is never
// replaced: the step fails.
tal::Task<void> Operation::undo_step(Trace& step, bool& erasing) {
    switch (step.deed) {
        case Deed::copied: {
            if (erasing) {
                tal::Task<void> removing = files_->remove(step.to, tal::fs::Removing{false, true});

                co_await std::move(removing);
            } else {
                tal::Task<tal::fs::Trashed> throwing = files_->trash(step.to);

                (void)co_await std::move(throwing);
            }

            break;
        }
        case Deed::moved: {
            const tal::Path folder = step.from.parent();
            tal::Task<void> founding = files_->make(folder);

            co_await std::move(founding);

            tal::Task<void> noting = note_aside(backed_, step.to, step.from);

            co_await std::move(noting);

            tal::Task<void> moving = files_->move(step.to, step.from, tal::fs::Moving{tal::fs::Conflict::fail});

            co_await std::move(moving);

            break;
        }
        case Deed::trashed: {
            const tal::Path folder = step.from.parent();
            tal::Task<void> founding = files_->make(folder);

            co_await std::move(founding);

            tal::Task<void> restoring = files_->restore(tal::fs::Trashed{step.from, step.kept}, tal::fs::Conflict::fail);

            co_await std::move(restoring);

            break;
        }
        case Deed::made: {
            tal::Task<void> removing = files_->remove(step.to, tal::fs::Removing{false, false});

            co_await std::move(removing);

            break;
        }
        case Deed::altered: {
            tal::Task<void> altering = restore_entry(files_, backed_, step.from, step.before, step.after);

            co_await std::move(altering);

            break;
        }
        case Deed::bound: {
            tal::Task<void> unbinding = unbind_comic(files_, backed_, step.from, step.to, step.after.comic ? *step.after.comic : ComicBinding{});

            co_await std::move(unbinding);

            break;
        }
        case Deed::restored: {
            tal::Task<tal::fs::Trashed> throwing = files_->trash(step.to);

            step.kept = (co_await std::move(throwing)).kept;

            break;
        }
        case Deed::linked:
        case Deed::shortcut: {
            tal::Task<void> removing = files_->remove(step.to, tal::fs::Removing{false, false});

            co_await std::move(removing);

            break;
        }
        case Deed::created: {
            tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(step.to);
            const std::optional<tal::fs::Entry> made = co_await std::move(looking);

            if (made && made->size > 0) throw tal::Trouble{tal::Kind::exists, said::chronicle::filled(step.to.text()), step.to.text()};

            tal::Task<void> removing = files_->remove(step.to, tal::fs::Removing{false, false});

            co_await std::move(removing);

            break;
        }
        case Deed::erased: break;
    }
}

// Redoes `step` as it was first done: the copy made again, the move made again (into a folder made
// again when it is gone; into a library's trash noted in its ledger), the entry thrown into the
// trash again (where the trash keeps it now goes into the step), the link or the shortcut made
// again, the folder made again, the empty file made again, the entry altered again, the entry given
// back from the trash again. What stands in the way is never replaced: the step fails.
tal::Task<void> Operation::redo_step(Trace& step) {
    switch (step.deed) {
        case Deed::copied: {
            tal::Task<void> copying = files_->copy(step.from, step.to, tal::fs::Copying{tal::fs::Conflict::fail, nullptr});

            co_await std::move(copying);

            break;
        }
        case Deed::moved: {
            const tal::Path folder = step.to.parent();
            tal::Task<void> founding = files_->make(folder);

            co_await std::move(founding);

            tal::Task<void> noting = note_aside(backed_, step.from, step.to);

            co_await std::move(noting);

            tal::Task<void> moving = files_->move(step.from, step.to, tal::fs::Moving{tal::fs::Conflict::fail});

            co_await std::move(moving);

            break;
        }
        case Deed::trashed: {
            tal::Task<tal::fs::Trashed> throwing = files_->trash(step.from);

            step.kept = (co_await std::move(throwing)).kept;

            break;
        }
        case Deed::made: {
            tal::Task<void> making = files_->make(step.to);

            co_await std::move(making);

            break;
        }
        case Deed::altered: {
            tal::Task<void> altering = alter_entry(files_, backed_, step.from, step.before, step.after);

            co_await std::move(altering);

            break;
        }
        case Deed::bound: {
            tal::Task<void> rebinding = bind_comic(files_, backed_, step.from, step.to, step.after.comic ? *step.after.comic : ComicBinding{});

            co_await std::move(rebinding);

            break;
        }
        case Deed::restored: {
            tal::Task<void> founding = files_->make(step.to.parent());

            co_await std::move(founding);

            tal::Task<void> restoring = files_->restore(tal::fs::Trashed{step.to, step.kept}, tal::fs::Conflict::fail);

            co_await std::move(restoring);

            break;
        }
        case Deed::linked: {
            tal::Task<void> linking = files_->link(step.to, step.from);

            co_await std::move(linking);

            break;
        }
        case Deed::shortcut: {
            tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(step.to);

            if ((co_await std::move(looking)).has_value()) throw tal::Trouble{tal::Kind::exists, step.to.text() + " exists already.", step.to.text()};

            tal::Task<void> making = queue_->desktop()->make_shortcut(step.to, step.from);

            co_await std::move(making);

            break;
        }
        case Deed::created: {
            tal::Task<void> writing = files_->write(step.to, tal::Bytes{}, tal::fs::Writing{tal::fs::Conflict::fail, false});

            co_await std::move(writing);

            break;
        }
        case Deed::erased: break;
    }
}

// Asks `one` and waits for the answer (`answer`); the operation stands in the stage `asking`
// meanwhile.
tal::Task<Answer> Operation::ask(Question one) {
    tal::Pending<Answer> pending;
    // A pause asked for while the entry under way was still going holds after the answer.
    const Stage after = stage_ == Stage::paused ? Stage::paused : Stage::running;

    question_ = std::move(one);
    answering_ = pending;
    stage_ = Stage::asking;
    tell_changed();

    tal::Task<Answer> waiting = pending.task();
    const Answer chosen = co_await std::move(waiting);

    question_.reset();
    stage_ = after;
    tell_changed();

    co_return chosen;
}

// The answer to `one`: the one kept for its sort, or else the one given when it is asked.
tal::Task<Answer> Operation::settle_question(Question one) {
    if (const std::optional<Answer> kept = remembered(one)) co_return *kept;

    tal::Task<Answer> asking = ask(std::move(one));
    const Answer chosen = co_await std::move(asking);

    co_return chosen;
}

// The first free name beside `taken` as Explorer makes it: "name (2).ext", "name (3).ext", ….
tal::Task<tal::Path> Operation::vacant(tal::Path taken) const {
    const std::string stem{taken.stem()};
    const std::string extension = taken.extension().empty() ? std::string{} : "." + std::string{taken.extension()};

    for (int number = 2;; ++number) {
        const tal::Path free = taken.parent() / (stem + " (" + std::to_string(number) + ")" + extension);
        tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(free);
        const std::optional<tal::fs::Entry> there = co_await std::move(looking);

        if (!there) co_return free;
    }
}

// The answer kept for questions of the sort of `one`, when `one` offers it.
std::optional<Answer> Operation::remembered(const Question& one) const {
    const int sort = sort_of(one);

    for (const auto& [kept, chosen] : always_)
        if (kept == sort && std::find(one.offered.begin(), one.offered.end(), chosen) != one.offered.end()) return chosen;

    return std::nullopt;
}

// Keeps `chosen` for every later question of the sort of `one`.
void Operation::remember(const Question& one, Answer chosen) {
    const int sort = sort_of(one);

    for (auto& [kept, answer] : always_)
        if (kept == sort) {
            answer = chosen;

            return;
        }

    always_.emplace_back(sort, chosen);
}

// Ends the operation as `how`, and lets the queue start what waited for its volumes.
void Operation::end(Stage how) {
    stage_ = how;
    keys_.clear();
    forget_lock();
    current_.clear();
    progress_.reset();
    tell_changed();

    if (queue_ != nullptr) queue_->dispatch();
}

// Tells the queue that the operation changed, for its row.
void Operation::tell_changed() {
    if (queue_ != nullptr) queue_->tell_changed(*this);

    told_at_ = std::chrono::steady_clock::now();
}

// The operation goes on to its next step, told unless it told anything within the last beat: the
// next one shows the step then (`Operations::show_progress`), so that thousands of short steps cost
// no more than their work.
void Operation::tell_step() {
    if (std::chrono::steady_clock::now() - told_at_ >= beat) tell_changed();
}

// An empty queue, which takes the pace of its operations by `clock`.
Operations::Operations(tal::Port<tal::Clock> clock) : clock_(std::move(clock)) {}

// Stops every operation; those still held elsewhere know no queue any more.
Operations::~Operations() {
    for (const std::shared_ptr<Operation>& one : held_) {
        one->scope_.cancel();
        one->queue_ = nullptr;
    }
}

// Puts an operation at the end of the queue: of the kind `kind` on `sources` through `files`, into
// the folder `target` for a copy and a move. It starts once no earlier one holds its volumes.
std::shared_ptr<Operation> Operations::add(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> sources, std::optional<tal::Path> target) {
    auto made = std::make_shared<Operation>(*this, kind, std::move(files), std::move(sources), std::move(target));

    held_.push_back(made);
    tell(tal::Changes{tal::Changes::Kind::inserted, held_.size() - 1, 1});
    made->scope_.run(made->claim_volumes());

    return made;
}

// Puts the writing anew of an archive (`rewrite`) through `files` at the end of the queue. It
// starts once no earlier one holds its volumes.
std::shared_ptr<Operation> Operations::rewrite(tal::Port<tal::fs::Files> files, Rewrite rewrite) {
    auto made = std::make_shared<Operation>(*this, std::move(files), std::move(rewrite));

    held_.push_back(made);
    tell(tal::Changes{tal::Changes::Kind::inserted, held_.size() - 1, 1});
    made->scope_.run(made->claim_volumes());

    return made;
}

// Puts the packing of `sources` through `files` into a new archive `target` of `format` at the end
// of the queue, each source under the name of its place in `names` (where it lies in the archive),
// else under its own, encrypted by `lock` when there is one. It starts once no earlier one holds
// its volumes.
std::shared_ptr<Operation> Operations::pack(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> sources, tal::Path target, tal::archive::Format format, std::vector<std::string> names,
                                            std::optional<tal::archive::Lock> lock) {
    auto made = std::make_shared<Operation>(*this, std::move(files), std::move(sources), std::move(names), std::move(target), format, std::move(lock));

    held_.push_back(made);
    tell(tal::Changes{tal::Changes::Kind::inserted, held_.size() - 1, 1});
    made->scope_.run(made->claim_volumes());

    return made;
}

// Puts an operation on entries of the system's trash `binned` at the end of the queue: of the kind
// `kind` (restore, copy or erase) through `files`, into the folder `target` when it is given. It
// starts once no earlier one holds its volumes.
std::shared_ptr<Operation> Operations::add(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Binned> binned, std::optional<tal::Path> target) {
    auto made = std::make_shared<Operation>(*this, kind, std::move(files), std::move(binned), std::move(target));

    held_.push_back(made);
    tell(tal::Changes{tal::Changes::Kind::inserted, held_.size() - 1, 1});
    made->scope_.run(made->claim_volumes());

    return made;
}

// Puts at the end of the queue an operation that checks the files `sources` whole through `files`
// (`sounds` tells which of them are sound). It starts once no earlier one holds their volumes.
std::shared_ptr<Operation> Operations::check(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> sources, std::vector<bool> sounds) {
    auto made = std::make_shared<Operation>(*this, Operation::Kind::check, std::move(files), std::move(sources), std::nullopt);

    made->sounds_ = std::move(sounds);
    held_.push_back(made);
    tell(tal::Changes{tal::Changes::Kind::inserted, held_.size() - 1, 1});
    made->scope_.run(made->claim_volumes());

    return made;
}

// Puts at the end of the queue an operation that fetches what `fetching` fetches into `folder`
// (whose volume it claims through `files`). It starts once no earlier one holds that volume.
std::shared_ptr<Operation> Operations::fetch(tal::Port<tal::fs::Files> files, std::shared_ptr<Fetching> fetching, tal::Path folder) {
    auto made = std::make_shared<Operation>(*this, std::move(files), std::move(fetching), std::move(folder));

    held_.push_back(made);
    tell(tal::Changes{tal::Changes::Kind::inserted, held_.size() - 1, 1});
    made->scope_.run(made->claim_volumes());

    return made;
}

// Puts at the end of the list an operation that reads what `reading` reads (the review of a
// library); it claims no volume, so it starts at once beside the others.
std::shared_ptr<Operation> Operations::review(std::shared_ptr<Reading> reading) {
    auto made = std::make_shared<Operation>(*this, std::move(reading));

    held_.push_back(made);
    tell(tal::Changes{tal::Changes::Kind::inserted, held_.size() - 1, 1});
    made->scope_.run(made->claim_volumes());

    return made;
}

// Puts at the end of the queue an operation that carries entries into a library (`shelving`),
// copying or moving them (`kind`) through `files`. It starts once no earlier one holds its
// volumes.
std::shared_ptr<Operation> Operations::shelve(Operation::Kind kind, tal::Port<tal::fs::Files> files, Operation::Shelving shelving) {
    auto made = std::make_shared<Operation>(*this, kind, std::move(files), std::move(shelving));

    held_.push_back(made);
    tell(tal::Changes{tal::Changes::Kind::inserted, held_.size() - 1, 1});
    made->scope_.run(made->claim_volumes());

    return made;
}

// Puts at the end of the queue an operation that finishes (`Operation::Kind::finish`) or takes
// back (`Operation::Kind::take_back`) the coming in or the tidying of the library at `root` that
// `log` holds, cut short, through `files`. It starts once no earlier one holds its volumes.
std::shared_ptr<Operation> Operations::finish(Operation::Kind kind, tal::Port<tal::fs::Files> files, tal::Path root, std::shared_ptr<TidyLog> log) {
    auto made = std::make_shared<Operation>(*this, kind, std::move(files), std::move(root), std::move(log));

    held_.push_back(made);
    tell(tal::Changes{tal::Changes::Kind::inserted, held_.size() - 1, 1});
    made->scope_.run(made->claim_volumes());

    return made;
}

// Puts at the end of the queue an operation that undoes or redoes (`kind`) the traces `steps`
// through `files`, `label` saying what they did. It starts once no earlier one holds its volumes.
std::shared_ptr<Operation> Operations::replay(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<Operation::Trace> steps, std::string label) {
    auto made = std::make_shared<Operation>(*this, kind, std::move(files), std::move(steps), std::move(label));

    held_.push_back(made);
    tell(tal::Changes{tal::Changes::Kind::inserted, held_.size() - 1, 1});
    made->scope_.run(made->claim_volumes());

    return made;
}

// Puts at the end of the queue the giving of new names by `steps` (`rename_steps`) through `files`,
// to `many` entries of the folder `where`, as one operation. It starts once no earlier one holds
// its volumes.
std::shared_ptr<Operation> Operations::rename(tal::Port<tal::fs::Files> files, std::vector<RenameStep> steps, std::size_t many, std::string where) {
    std::vector<Operation::Trace> traces;
    std::vector<std::size_t> rings;

    for (RenameStep& one : steps) {
        traces.push_back(Operation::Trace{Operation::Deed::moved, std::move(one.from), std::move(one.to), {}, {}, {}});
        rings.push_back(one.ring);
    }

    auto made = std::make_shared<Operation>(*this, Operation::Kind::rename, std::move(files), std::move(traces), std::move(where));

    made->rings_ = std::move(rings);
    made->items_ = many;
    held_.push_back(made);
    tell(tal::Changes{tal::Changes::Kind::inserted, held_.size() - 1, 1});
    made->scope_.run(made->claim_volumes());

    return made;
}

// Puts at the end of the queue the synchronizing of the folder `here` with `there` through `files`,
// by the `steps` their comparison came to. What takes the place of another version was agreed to
// there, and asks no more. It starts once no earlier one holds its volumes.
std::shared_ptr<Operation> Operations::synchronize(tal::Port<tal::fs::Files> files, std::vector<SyncStep> steps, const tal::Path& here, tal::Path there) {
    auto made = std::make_shared<Operation>(*this, std::move(files), std::move(steps), here, std::move(there));

    made->settle_clashes(Answer::replace);
    held_.push_back(made);
    tell(tal::Changes{tal::Changes::Kind::inserted, held_.size() - 1, 1});
    made->scope_.run(made->claim_volumes());

    return made;
}

// Whether an operation has not finished yet.
bool Operations::busy() const {
    return std::any_of(held_.begin(), held_.end(), [](const std::shared_ptr<Operation>& one) { return !one->finished(); });
}

// Takes the finished operations off the list.
void Operations::clear_finished() {
    std::erase_if(held_, [](const std::shared_ptr<Operation>& one) { return one->finished(); });
    tell(tal::Changes{tal::Changes::Kind::reset});
}

// Takes `one` off the list: one not finished stops first without a word of its end (`drop`).
void Operations::forget(const Operation& one) {
    const auto at = std::find_if(held_.begin(), held_.end(), [&one](const std::shared_ptr<Operation>& held) { return held.get() == &one; });

    if (at == held_.end()) return;

    if (!one.finished()) (*at)->drop();

    std::erase_if(held_, [&one](const std::shared_ptr<Operation>& held) { return held.get() == &one; });
    tell(tal::Changes{tal::Changes::Kind::reset});
}

// Stops every operation: the waiting and the paused ones first, so that none of them starts as the
// others end.
void Operations::stop_all() {
    const std::vector<std::shared_ptr<Operation>> all = held_;

    for (const std::shared_ptr<Operation>& one : all)
        if (one->stage() == Stage::waiting || one->stage() == Stage::paused) one->cancel();

    for (const std::shared_ptr<Operation>& one : all) one->cancel();
}

// The entries the operations not finished yet work on (`Operation::occupied`), each with the stage
// of its operation.
std::vector<Occupied> Operations::occupied() const {
    std::vector<Occupied> made;

    for (const std::shared_ptr<Operation>& one : held_)
        if (!one->finished())
            for (tal::Path& where : one->occupied()) made.push_back(Occupied{std::move(where), one->stage()});

    return made;
}

// Whether an operation not finished yet works on `one`, on something in it, or on what holds it:
// then nothing else may change it.
bool Operations::occupies(const tal::Path& one) const {
    for (const std::shared_ptr<Operation>& held : held_) {
        if (held->finished()) continue;

        for (const tal::Path& where : held->occupied())
            if (where.within(one) || one.within(where)) return true;
    }

    return false;
}

// Whether `one` is an entry an operation not finished yet works on, or lies in one: then nothing
// may go into it.
bool Operations::encloses(const tal::Path& one) const {
    for (const std::shared_ptr<Operation>& held : held_) {
        if (held->finished()) continue;

        for (const tal::Path& where : held->occupied())
            if (one.within(where)) return true;
    }

    return false;
}

// Pauses every operation that can be.
void Operations::pause_all() {
    const std::vector<std::shared_ptr<Operation>> all = held_;

    for (const std::shared_ptr<Operation>& one : all) one->pause();
}

// Resumes every paused operation, each in its place in the queue.
void Operations::resume_all() {
    const std::vector<std::shared_ptr<Operation>> all = held_;

    for (const std::shared_ptr<Operation>& one : all) one->resume();
}

// The operations waiting for their turn, in the order they take it.
std::vector<std::shared_ptr<Operation>> Operations::waiting() const {
    std::vector<std::shared_ptr<Operation>> made;

    for (const std::shared_ptr<Operation>& one : held_)
        if (one->stage() == Stage::waiting) made.push_back(one);

    return made;
}

namespace {

// Whether `one` and `other` cannot change their order: one writes where the other reads or writes
// (a place within the other, or the same).
bool bound(const Operation& one, const Operation& other) {
    const auto meet = [](const std::vector<tal::Path>& some, const std::vector<tal::Path>& others) {
        for (const tal::Path& a : some)
            for (const tal::Path& b : others)
                if (a.within(b) || b.within(a)) return true;

        return false;
    };
    const std::vector<tal::Path> writes = one.places(true);
    const std::vector<tal::Path> others_write = other.places(true);

    return meet(writes, others_write) || meet(writes, other.places(false)) || meet(others_write, one.places(false));
}

}

// The waiting operation that `one` (waiting too) depends on and would pass, were it put at `place`
// among the waiting ones: the nearest between them that writes where the other reads or writes.
// None when it may go there.
std::shared_ptr<Operation> Operations::depended(const Operation& one, std::size_t place) const {
    const std::vector<std::shared_ptr<Operation>> queued = waiting();
    const auto here = std::find_if(queued.begin(), queued.end(), [&one](const std::shared_ptr<Operation>& other) { return other.get() == &one; });

    if (here == queued.end()) return nullptr;

    const std::size_t at = static_cast<std::size_t>(here - queued.begin());
    const std::size_t to = std::min(place, queued.size() - 1);

    for (std::size_t passed = at; passed != to;) {
        passed = to < at ? passed - 1 : passed + 1;

        if (bound(one, *queued[passed])) return queued[passed];
    }

    return nullptr;
}

// Puts the waiting operation `one` at `place` among the waiting ones (past the last, the last),
// unless it depends on one it would pass (`depended`); whether it moved.
bool Operations::reorder(const Operation& one, std::size_t place) {
    const std::vector<std::shared_ptr<Operation>> queued = waiting();
    const auto here = std::find_if(queued.begin(), queued.end(), [&one](const std::shared_ptr<Operation>& other) { return other.get() == &one; });

    if (here == queued.end() || depended(one, place) != nullptr) return false;

    const std::size_t to = std::min(place, queued.size() - 1);

    if (queued.begin() + static_cast<std::ptrdiff_t>(to) == here) return false;

    const std::shared_ptr<Operation> moving = *here;
    const std::shared_ptr<Operation> other = queued[to];
    const bool later = to > static_cast<std::size_t>(here - queued.begin());

    std::erase(held_, moving);

    auto at = std::find(held_.begin(), held_.end(), other);

    if (later) ++at;

    held_.insert(at, moving);
    tell(tal::Changes{tal::Changes::Kind::reset});
    dispatch();

    return true;
}

// The volume that holds `one` back, waiting or resuming, by its root: the first of its claims that
// an operation under way holds, or one waiting or resuming ahead of it; none when it is not held
// back by a claim.
std::optional<tal::Path> Operations::awaited(const Operation& one) const {
    bool ahead = true;

    for (const std::shared_ptr<Operation>& other : held_) {
        if (other.get() == &one) {
            ahead = false;

            continue;
        }

        const Stage stage = other->stage();
        const bool under_way = stage == Stage::counting || stage == Stage::running || stage == Stage::asking;
        const bool holds = under_way || (ahead && (stage == Stage::waiting || (stage == Stage::paused && other->resuming())));

        if (!holds) continue;

        for (std::size_t at = 0; at < one.claims_.size(); ++at)
            if (std::find(other->claims_.begin(), other->claims_.end(), one.claims_[at]) != other->claims_.end()) return one.claimed_at_[at];
    }

    return std::nullopt;
}

// One row an operation.
std::size_t Operations::rows() const { return held_.size(); }

// The stage, what the operation does, how far it is, and why it stands (`reasoned`); the cells of
// an operation that asks are in the part "asking".
tal::Entry Operations::entry(std::size_t row, std::size_t column) const {
    const Operation& one = *held_.at(row);
    const std::string part = one.stage() == Stage::asking ? "asking" : "";

    switch (column) {
        case 0: return tal::Entry{staged(one.stage()), part, {}, tal::Elide::none, false};
        case 1: return tal::Entry{described(one), part, {}, tal::Elide::middle, false};
        case 2: return tal::Entry{progressed(one), part, {}, tal::Elide::none, false};
        default: return tal::Entry{reasoned(one, *this), part, {}, tal::Elide::end, false};
    }
}

// Starts every waiting operation whose volumes are free, and goes on with every one resumed whose
// volumes are, in the order of the queue. A waiting one keeps its volumes from those behind it, so
// that a large one is not passed by small ones forever, and one whose volumes are not known yet
// keeps every volume. A paused one keeps none.
void Operations::dispatch() {
    std::set<std::string> taken;

    for (const std::shared_ptr<Operation>& one : held_)
        if (one->stage() == Stage::counting || one->stage() == Stage::running || one->stage() == Stage::asking) taken.insert(one->claims().begin(), one->claims().end());

    const std::vector<std::shared_ptr<Operation>> all = held_;

    for (const std::shared_ptr<Operation>& one : all) {
        const bool resuming = one->stage() == Stage::paused && one->resuming();

        if (one->stage() != Stage::waiting && !resuming) continue;

        if (!one->claimed_) break;

        const bool free = std::none_of(one->claims().begin(), one->claims().end(), [&taken](const std::string& claim) { return taken.contains(claim); });

        taken.insert(one->claims().begin(), one->claims().end());

        if (!free) continue;

        if (resuming) one->go_on();
        else one->start();
    }

    if (!beating_ && busy()) {
        beating_ = true;
        scope_.run(show_progress());
    }
}

// Tells the row of `one` changed.
void Operations::tell_changed(const Operation& one) {
    for (std::size_t at = 0; at < held_.size(); ++at)
        if (held_[at].get() == &one) tell(tal::Changes{tal::Changes::Kind::changed, at, 1});
}

// While operations are under way, tells their rows anew every beat, so that their progress shows.
tal::Task<void> Operations::show_progress() {
    while (busy()) {
        co_await tal::after(beat);

        const auto now = clock_->now();

        for (const std::shared_ptr<Operation>& one : held_) one->sample(now);

        tell(tal::Changes{tal::Changes::Kind::changed, 0, held_.size()});
    }

    beating_ = false;
}

namespace {

// What the writing anew of an archive (`one`) does, or did when `ended`: what it adds, moves out,
// removes, renames or makes, by the first of those it holds, with the archive's name.
std::string rewrite_said(const Operation& one, bool ended) {
    const Rewrite& job = *one.rewrite();
    const std::string archive{job.archive.name()};

    if (!job.added.empty()) {
        const std::size_t many = job.added.size();
        const std::string counted = std::to_string(many);

        return ended ? said::operations::ended_add(many, archive, counted) : said::operations::add(many, archive, counted);
    }

    if (!job.taken.empty()) {
        const std::size_t many = job.taken.size();
        const std::string counted = std::to_string(many);

        return ended ? said::operations::ended_take(many, archive, counted, job.out.text()) : said::operations::take(many, archive, counted, job.out.text());
    }

    const auto kind = job.changes.empty() ? tal::archive::Change::Kind::remove : job.changes.front().kind;
    const std::string inner = job.changes.empty() ? std::string{} : std::string{job.changes.front().inner.name()};

    if (kind == tal::archive::Change::Kind::rename && job.changes.size() > 1) {
        const auto many = static_cast<std::size_t>(std::count_if(job.changes.begin(), job.changes.end(), [](const tal::archive::Change& change) { return !passing_name(change.inner.name()); }));

        return ended ? said::operations::ended_rename(many, std::to_string(many), archive) : said::operations::rename(many, std::to_string(many), archive);
    }

    if (kind == tal::archive::Change::Kind::rename) {
        const std::string to{job.changes.front().to.name()};

        return ended ? said::operations::ended_rename_in(archive, inner, to) : said::operations::rename_in(archive, inner, to);
    }

    if (kind == tal::archive::Change::Kind::make) return ended ? said::operations::ended_make_in(archive, inner) : said::operations::make_in(archive, inner);

    const std::size_t many = job.changes.size();
    const std::string counted = std::to_string(many);

    return ended ? said::operations::ended_remove_from(many, archive, counted) : said::operations::remove_from(many, archive, counted);
}

}

// What `one` does, as its row says it: the name of a single source, the count of several (a copy
// out of an archive says it unpacks); an undo or a redo by what it replays, an alteration by what
// it changes; an item thrown out of a review by its name, a tidying after a review by its library,
// a coming in into a library by how many items come and the library; finishing or taking back a
// coming in or a tidying by its library.
std::string described(const Operation& one) {
    const std::size_t many = one.sources().size();
    const std::string name = many == 1 ? one.named(0) : std::string{};
    const std::string where = one.target() ? one.target()->text() : one.root().text();
    const std::string counted = std::to_string(many);

    if (one.shelving() && !one.finishing() && (one.kind() == Operation::Kind::copy || one.kind() == Operation::Kind::move)) {
        if (!one.thrown().empty()) return said::operations::throw_out(one.thrown());

        if (one.tidying()) return said::operations::tidy(one.label());

        return said::operations::bring(one.items(), std::to_string(one.items()), one.label());
    }

    switch (one.kind()) {
        case Operation::Kind::copy:
            if (one.unpacking()) return many == 1 ? said::operations::unpack_named(name, where) : said::operations::unpack(many, counted, where);

            return many == 1 ? said::operations::copy_named(name, where) : said::operations::copy(many, counted, where);
        case Operation::Kind::move: return many == 1 ? said::operations::move_named(name, where) : said::operations::move(many, counted, where);
        case Operation::Kind::trash: return many == 1 ? said::operations::trash_named(name) : said::operations::trash(many, counted);
        case Operation::Kind::erase: return many == 1 ? said::operations::erase_named(name) : said::operations::erase(many, counted);
        case Operation::Kind::undo: return said::operations::undo(one.label());
        case Operation::Kind::redo: return said::operations::redo(one.label());
        case Operation::Kind::alter: return said::operations::alter(one.label());
        case Operation::Kind::rename: return said::operations::rename(one.items(), std::to_string(one.items()), one.label());
        case Operation::Kind::check: return many == 1 ? said::operations::check_named(name) : said::operations::check(many, counted);
        case Operation::Kind::finish: return one.shelving() ? said::operations::finish_in(one.label()) : said::operations::finish_tidy(one.label());
        case Operation::Kind::take_back: return one.shelving() ? said::operations::back_in(one.label()) : said::operations::back_tidy(one.label());
        case Operation::Kind::fetch: return said::operations::fetch(one.label());
        case Operation::Kind::review: return said::operations::review(one.label());
        case Operation::Kind::restore: return many == 1 ? said::operations::restore_named(name) : said::operations::restore(many, counted);
        case Operation::Kind::archive: return rewrite_said(one, false);
        case Operation::Kind::sync: return said::operations::sync(one.label(), where);
        case Operation::Kind::pack: return many == 1 ? said::operations::pack_named(name, std::string{one.target()->name()}) : said::operations::pack(many, counted, std::string{one.target()->name()});
    }

    return {};
}

// How far `one` is: the share of the bytes, or of the sources when no bytes were counted; that an
// archive whose files are all read is being closed; for a finished one, how many entries were
// skipped.
std::string progressed(const Operation& one) {
    if (one.stage() == Stage::waiting || one.stage() == Stage::counting) return {};

    if (one.finished()) return one.skipped().empty() ? std::string{} : said::operations::skipped(one.skipped().size(), std::to_string(one.skipped().size()));

    if (one.closing()) return said::operations::closing();

    if (one.size() > 0) return said::operations::bytes(std::to_string(one.bytes() * 100 / one.size()), tal::text::size(one.bytes()), tal::text::size(one.size()));

    return said::operations::items(std::to_string(one.done()), std::to_string(one.total()));
}

// How far `one` is, from 0 to 1: its bytes when they were counted, else its entries or steps; a
// finished one is whole.
double fraction(const Operation& one) {
    if (one.stage() == Stage::done) return 1.0;

    if (one.size() > 0) return static_cast<double>(one.bytes()) / static_cast<double>(one.size());

    return one.total() > 0 ? static_cast<double>(std::min(one.done(), one.total())) / static_cast<double>(one.total()) : 0.0;
}

// How many entries of the renaming `one` were passed over.
std::size_t given_up(const Operation& one) { return std::min(one.skipped().size(), one.items()); }

// How `one` ended, said once the queue came to its end: what it did, in the past (a coming in into
// a library, a tidying and an item thrown out say it apart); for one that failed, what it was doing
// and why; for one stopped, what it was doing.
std::string ended_said(const Operation& one) {
    if (one.stage() == Stage::failed) return said::operations::failed_with(described(one), one.troubles().empty() ? staged(one.stage()) : one.troubles().back());

    if (one.stage() == Stage::cancelled) return said::operations::stopped_with(described(one));

    const std::size_t many = one.sources().size();
    const std::string name = many == 1 ? one.named(0) : std::string{};
    const std::string where = one.target() ? one.target()->text() : one.root().text();
    const std::string counted = std::to_string(many);

    if (one.shelving() && !one.finishing() && (one.kind() == Operation::Kind::copy || one.kind() == Operation::Kind::move)) {
        if (!one.thrown().empty()) return said::operations::thrown_out(one.thrown());

        if (one.tidying()) return said::operations::ended_tidy(one.label());

        return said::operations::ended_bring(one.items(), std::to_string(one.items()), one.label());
    }

    switch (one.kind()) {
        case Operation::Kind::copy:
            if (one.unpacking()) return many == 1 ? said::operations::ended_unpack_named(name, where) : said::operations::ended_unpack(many, counted, where);

            return many == 1 ? said::operations::ended_copy_named(name, where) : said::operations::ended_copy(many, counted, where);
        case Operation::Kind::move: return many == 1 ? said::operations::ended_move_named(name, where) : said::operations::ended_move(many, counted, where);
        case Operation::Kind::trash: return many == 1 ? said::operations::ended_trash_named(name) : said::operations::ended_trash(many, counted);
        case Operation::Kind::erase: return many == 1 ? said::operations::ended_erase_named(name) : said::operations::ended_erase(many, counted);
        case Operation::Kind::undo: return said::operations::ended_undo(one.label());
        case Operation::Kind::redo: return said::operations::ended_redo(one.label());
        case Operation::Kind::alter: return said::operations::ended_alter(one.label());
        case Operation::Kind::rename: return said::operations::ended_rename(one.items() - given_up(one), std::to_string(one.items() - given_up(one)), one.label());
        case Operation::Kind::check: return many == 1 ? said::operations::ended_check_named(name) : said::operations::ended_check(many, counted);
        case Operation::Kind::finish: return one.shelving() ? said::operations::ended_finish_in(one.label()) : said::operations::ended_finish_tidy(one.label());
        case Operation::Kind::take_back: return one.shelving() ? said::operations::ended_back_in(one.label()) : said::operations::ended_back_tidy(one.label());
        case Operation::Kind::fetch: return said::operations::ended_fetch(one.label());
        case Operation::Kind::review: return said::operations::ended_review(one.label());
        case Operation::Kind::restore: return many == 1 ? said::operations::ended_restore_named(name) : said::operations::ended_restore(many, counted);
        case Operation::Kind::archive: return rewrite_said(one, true);
        case Operation::Kind::sync: return said::operations::ended_sync(one.label(), where);
        case Operation::Kind::pack: return many == 1 ? said::operations::ended_pack_named(name, std::string{one.target()->name()}) : said::operations::ended_pack(many, counted, std::string{one.target()->name()});
    }

    return {};
}

// What the question of `one` asks, in short: that the entry is there already, or the trouble met;
// nothing when it asks nothing.
std::string questioned(const Operation& one) {
    if (!one.question()) return {};

    const Question& asked = *one.question();

    return asked.concern == Question::Concern::clash ? said::operations::clashes(std::string{asked.source.where.name()}) : asked.trouble;
}

// Why `one` stands as it does, a line under its row: what holds a waiting one or one resuming back
// (the place of its volume ahead in `queue`), what a question asks, why one failed, how far one cut
// short came (Ctrl+Z takes it back), how many entries a finished one skipped, how many changes a
// tidying made (Ctrl+Z takes them back, Enter opens the history of the library; of an item thrown
// out of a review only that); of a review, that Enter opens its window while it reads, what it
// found once it waits to be decided, and that it went to its tidying once carried out. Nothing
// else.
std::string reasoned(const Operation& one, const Operations& queue) {
    if (one.handed_over()) return one.handed().empty() ? said::operations::review_handed() : one.handed() + " · " + said::operations::review_handed();

    if (one.tidying() && one.stage() == Stage::done) {
        const std::size_t made = one.traces().size();
        const std::string changes = one.thrown().empty() ? said::operations::tidied(made, std::to_string(made)) : said::operations::thrown_back();

        return one.skipped().empty() ? changes : said::operations::skipped(one.skipped().size(), std::to_string(one.skipped().size())) + " · " + changes;
    }

    if (one.reading() != nullptr && one.stage() == Stage::done) {
        const std::string summary = one.reading()->summary();

        return summary.empty() ? said::operations::review_read() : summary + " · " + said::operations::review_read();
    }

    if (one.reading() != nullptr && one.stage() != Stage::cancelled && !(one.stage() == Stage::paused && one.resuming())) return said::operations::review_open();

    switch (one.stage()) {
        case Stage::waiting:
        case Stage::paused: {
            if (one.stage() == Stage::paused && !one.resuming()) return {};

            const std::optional<tal::Path> held = queue.awaited(one);

            if (!held) return {};

            return one.stage() == Stage::paused ? said::operations::resumes_on(held->text()) : said::operations::waits_on(held->text());
        }
        case Stage::asking: return one.question() ? said::operations::asks(questioned(one)) : std::string{};
        case Stage::failed: return one.troubles().empty() ? std::string{} : one.troubles().back();
        case Stage::cancelled: {
            if (one.done() == 0) return {};

            const std::string done = std::to_string(one.done());
            const std::string total = std::to_string(one.total());

            if (one.kind() == Operation::Kind::copy && !one.replaying()) return said::operations::cut_copy(done, total);

            if (one.kind() == Operation::Kind::move) return said::operations::cut_move(done, total);

            return said::operations::cut(done, total);
        }
        case Stage::done: return one.skipped().empty() ? std::string{} : said::operations::skipped(one.skipped().size(), std::to_string(one.skipped().size()));
        case Stage::counting:
        case Stage::running: return {};
    }

    return {};
}

// The name of `stage` in the glyphs of the signs (`queue.<name>`) and in the parts of the rows.
std::string_view stage_name(Stage stage) {
    switch (stage) {
        case Stage::waiting: return "waiting";
        case Stage::counting: return "counting";
        case Stage::running: return "running";
        case Stage::asking: return "asking";
        case Stage::paused: return "paused";
        case Stage::done: return "done";
        case Stage::failed: return "failed";
        case Stage::cancelled: return "cancelled";
    }

    return {};
}

// The stage as a row says it.
std::string staged(Stage one) {
    switch (one) {
        case Stage::waiting: return said::operations::waiting();
        case Stage::counting: return said::operations::counting();
        case Stage::running: return said::operations::running();
        case Stage::asking: return said::operations::asking();
        case Stage::paused: return said::operations::paused();
        case Stage::done: return said::operations::done();
        case Stage::failed: return said::operations::failed();
        case Stage::cancelled: return said::operations::cancelled();
    }

    return {};
}

}
