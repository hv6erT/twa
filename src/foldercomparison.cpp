#include "foldercomparison.hpp"

#include <algorithm>
#include <map>
#include <string_view>
#include <tuple>

#include "tal/bytes.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "folderrows.hpp"
#include "library.hpp"

namespace twa {

namespace {

// How many folders and files are read at once: the reads wait for the disks, not for the processor.
constexpr std::size_t at_once = 8;

// How far apart two times of a change may be and still be the same: FAT keeps them to 2 s.
constexpr std::chrono::seconds stamp_grain{2};

// How much of two files is read and compared at a time.
constexpr std::size_t stretch = std::size_t{1} << 20;

// How often at most the comparison tells how it goes on, and how many times longer than the telling
// takes it goes on in silence, so that thousands of rows laid anew do not hold it back.
constexpr std::chrono::milliseconds telling{100};
constexpr int quiet_times = 9;

// Whether `name`, in the folder `parent`, is the trash of the system or of a library, which is no
// part of what is compared.
bool trash_named(std::string_view parent, std::string_view name) {
    return name == "$RECYCLE.BIN" || name == "System Volume Information" || name == ".Trash" || name.starts_with(".Trash-") || (parent == den && name == "trash");
}

// The entries of `all`, by the names the system tells apart (`compared`), without the trashes and
// what is neither a file, a folder nor a link.
std::map<std::string, tal::fs::Entry> named(std::vector<tal::fs::Entry> all, std::string_view folder) {
    std::map<std::string, tal::fs::Entry> made;

    for (tal::fs::Entry& one : all) {
        if (one.type == tal::fs::Type::other || trash_named(folder, one.where.name())) continue;

        std::string key = compared(tal::Path{one.where.name()});

        made.emplace(std::move(key), std::move(one));
    }

    return made;
}

// Which of the two versions of `one` is newer, or neither.
Difference::Found newer(const Difference& one) {
    const auto apart = one.here->modified - one.there->modified;

    if (apart > stamp_grain) return Difference::Found::newer_here;

    if (apart < -stamp_grain) return Difference::Found::newer_there;

    return Difference::Found::unlike;
}

// Whether the files `one` and `two`, of one size, hold the same bytes, read through `files` a
// stretch of both at a time.
tal::Task<bool> same_contents(tal::Port<tal::fs::Files> files, tal::fs::Entry one, tal::fs::Entry two) {
    tal::Task<std::tuple<tal::fs::File, tal::fs::File>> opening = tal::all(files->open(one.where), files->open(two.where));
    const std::tuple<tal::fs::File, tal::fs::File> opened = co_await std::move(opening);

    for (std::uint64_t at = 0; at < one.size;) {
        tal::Task<std::tuple<tal::Bytes, tal::Bytes>> reading = tal::all(std::get<0>(opened).read(at, stretch), std::get<1>(opened).read(at, stretch));
        const std::tuple<tal::Bytes, tal::Bytes> read = co_await std::move(reading);
        const tal::Bytes& first = std::get<0>(read);
        const tal::Bytes& second = std::get<1>(read);
        const std::size_t both = std::min(first.size(), second.size());

        // A file shorter than it was listed changed meanwhile.
        if (both == 0) co_return false;

        if (!std::equal(first.begin(), first.begin() + static_cast<std::ptrdiff_t>(both), second.begin())) co_return false;

        at += both;
    }

    co_return true;
}

}

// The key that puts places in the order people sort names in, a folder's own entries right after
// it.
std::string order_of(const std::string& place) {
    const tal::text::Collation collation;
    std::string made;

    for (std::size_t from = 0; from <= place.size();) {
        const std::size_t slash = std::min(place.find('/', from), place.size());

        // A zero parts the names: it comes before anything a key may hold.
        made += collation.key(place.substr(from, slash - from)) + '\0';
        from = slash + 1;
    }

    return made;
}

// Where what was found as `found` goes when folders are synchronized in the `direction`: both ways,
// what is missing and what is newer goes to the other side; only there, as much of it as goes from
// here; there as here, everything there comes to be as it is here, what is only there being thrown
// away. Two versions of one day are left to the person (`undecided`), unless there is to be as
// here; a file and a folder of one name, and what cannot be read, are left alone.
Course course_of(Difference::Found found, Direction direction) {
    switch (found) {
        case Difference::Found::only_here:
        case Difference::Found::newer_here: return Course::there;
        case Difference::Found::only_there: return direction == Direction::both ? Course::here : direction == Direction::there ? Course::none : Course::erase;
        case Difference::Found::newer_there: return direction == Direction::both ? Course::here : direction == Direction::there ? Course::none : Course::there;
        case Difference::Found::unlike: return direction == Direction::mirror ? Course::there : Course::undecided;
        case Difference::Found::alike:
        case Difference::Found::mixed:
        case Difference::Found::unreadable: break;
    }

    return Course::none;
}

// Where what was found as `found` may go, in the order the person goes round them: what is on one
// side only is copied to the other, passed over or thrown away; of two versions either may win.
// What is left alone in any direction may go nowhere.
std::vector<Course> courses_of(Difference::Found found) {
    switch (found) {
        case Difference::Found::only_here: return {Course::there, Course::none, Course::erase};
        case Difference::Found::only_there: return {Course::here, Course::none, Course::erase};
        case Difference::Found::newer_here:
        case Difference::Found::newer_there:
        case Difference::Found::unlike: return {Course::there, Course::here, Course::none};
        case Difference::Found::alike:
        case Difference::Found::mixed:
        case Difference::Found::unreadable: break;
    }

    return {};
}

// The steps that make of `differences` what their courses say, in their order: what is new first,
// then what takes the place of another version, and last what is thrown away, so that nothing is
// lost when what should have come before did not.
std::vector<SyncStep> sync_steps(const Differences& differences) {
    std::vector<SyncStep> made;
    std::vector<SyncStep> replacing;
    std::vector<SyncStep> erasing;

    for (const std::shared_ptr<Difference>& each : differences) {
        const Difference& one = *each;

        if (one.course == Course::there || one.course == Course::here) {
            const bool there = one.course == Course::there;
            const std::optional<tal::fs::Entry>& source = there ? one.here : one.there;
            const std::optional<tal::fs::Entry>& target = there ? one.there : one.here;

            if (!source) continue;

            (target ? replacing : made).push_back(SyncStep{target ? SyncStep::Deed::replace : SyncStep::Deed::copy, *source, there ? one.there_at : one.here_at, target, one.files, one.bytes});
        } else if (one.course == Course::erase) {
            const tal::fs::Entry& gone = one.here ? *one.here : *one.there;

            erasing.push_back(SyncStep{SyncStep::Deed::erase, gone, gone.where, gone, one.files, one.bytes});
        }
    }

    made.insert(made.end(), replacing.begin(), replacing.end());
    made.insert(made.end(), erasing.begin(), erasing.end());

    return made;
}

// What the courses of `differences` come to: how many go there and here, how many are thrown away
// and how much they hold, how many wait for the person, how many are left alone whatever is chosen,
// how many versions are replaced, and how many of those are newer than what takes their place.
SyncSum summed_up(const Differences& differences) {
    SyncSum made;

    for (const std::shared_ptr<Difference>& each : differences) {
        const Difference& one = *each;

        if (one.found == Difference::Found::mixed || one.found == Difference::Found::unreadable) ++made.barred;

        if (one.course == Course::undecided) ++made.undecided;

        if (one.course == Course::there) ++made.there;

        if (one.course == Course::here) ++made.here;

        if (one.course == Course::erase) {
            ++(one.here ? made.erased_here : made.erased_there);
            made.erased_bytes += one.bytes;
        }

        if ((one.course == Course::there || one.course == Course::here) && one.here && one.there) {
            ++made.replaced;

            if ((one.course == Course::there && one.found == Difference::Found::newer_there) || (one.course == Course::here && one.found == Difference::Found::newer_here)) ++made.outdated;
        }
    }

    return made;
}

// The folder `here` against the folder `there`, both read through `files`, once started (`start`).
FolderComparison::FolderComparison(tal::Port<tal::fs::Files> files, tal::Path here, tal::Path there) : files_(std::move(files)), here_(std::move(here)), there_(std::move(there)) {}

// Compares the folders from the start, what was found before and the courses chosen forgotten:
// every folder both have is read on both sides, several at once, and `ComparisonChanged` is told as
// the differences come and once all is compared.
void FolderComparison::start() {
    works_.cancel();
    waiting_.clear();
    under_way_ = 0;
    differences_.clear();
    alike_.clear();
    trouble_.clear();
    stopped_ = false;
    going_ = true;

    Difference both;

    both.here_at = here_;
    both.there_at = there_;
    waiting_.push_back(Work{Work::Kind::folders, std::move(both)});
    tell(true);
    go_on();
}

// Stops comparing: what was found so far stays to be seen, but is not the whole (`stopped`).
void FolderComparison::stop() {
    if (!going_) return;

    works_.cancel();
    waiting_.clear();
    under_way_ = 0;
    going_ = false;
    stopped_ = true;
    tell(true);
}

// The folders synchronized in the direction `one`: every difference goes as that says, the courses
// chosen one by one forgotten.
void FolderComparison::set_direction(Direction one) {
    direction_ = one;

    for (const std::shared_ptr<Difference>& each : differences_) each->course = course_of(each->found, direction_);

    tell(true);
}

// Files of one size compared by `one` from now on: compared anew, when that is another.
void FolderComparison::set_likeness(Likeness one) {
    if (likeness_ == one) return;

    likeness_ = one;
    start();
}

// The difference at `place` (its path in both folders), or none.
const Difference* FolderComparison::difference(const std::string& place) const {
    const auto found = std::find_if(differences_.begin(), differences_.end(), [&place](const std::shared_ptr<Difference>& one) { return one->place == place; });

    return found == differences_.end() ? nullptr : found->get();
}

// The differences at `places` go as `one` says, those that may (`courses_of`).
void FolderComparison::set_courses(const std::set<std::string>& places, Course one) {
    bool changed = false;

    for (const std::shared_ptr<Difference>& each : differences_) {
        if (each->course == one || !places.contains(each->place)) continue;

        const std::vector<Course> open = courses_of(each->found);

        if (std::find(open.begin(), open.end(), one) == open.end()) continue;

        each->course = one;
        changed = true;
    }

    if (changed) tell(true);
}

// Starts as much of what waits as may go at once; with nothing left the comparison is whole. Work
// that ends at once comes here again from inside, and leaves the rest to the call it came from.
void FolderComparison::go_on() {
    if (starting_) return;

    starting_ = true;

    while (going_ && under_way_ < at_once && !waiting_.empty()) {
        Work next = std::move(waiting_.front());

        waiting_.pop_front();
        ++under_way_;
        works_.run(work(std::move(next)));
    }

    starting_ = false;

    if (going_ && under_way_ == 0 && waiting_.empty()) {
        going_ = false;
        tell(true);
    } else {
        tell(false);
    }
}

// Does `one` and goes on with what waits; what cannot be read is a difference of its own, and at
// the folders themselves the trouble of the whole.
tal::Task<void> FolderComparison::work(Work one) {
    std::string failed;

    try {
        tal::Task<void> working = one.kind == Work::Kind::folders ? match_folders(one.about) : one.kind == Work::Kind::contents ? match_contents(one.about) : count(one.about);

        co_await std::move(working);
    } catch (const tal::Trouble& why) {
        failed = why.what();
    }

    if (!failed.empty() && one.about.place.empty()) {
        trouble_ = failed;
    } else if (!failed.empty()) {
        one.about.found = Difference::Found::unreadable;
        keep(std::move(one.about));
    }

    --under_way_;
    go_on();
}

// Reads the folder at `about` on both sides at once and matches what they hold by name.
tal::Task<void> FolderComparison::match_folders(Difference about) {
    tal::Task<std::tuple<std::vector<tal::fs::Entry>, std::vector<tal::fs::Entry>>> listing = tal::all(files_->list(about.here_at), files_->list(about.there_at));
    std::tuple<std::vector<tal::fs::Entry>, std::vector<tal::fs::Entry>> listed = co_await std::move(listing);
    std::map<std::string, tal::fs::Entry> ours = named(std::move(std::get<0>(listed)), about.here_at.name());
    std::map<std::string, tal::fs::Entry> theirs = named(std::move(std::get<1>(listed)), about.there_at.name());

    for (auto& [key, one] : ours) {
        const std::string name{one.where.name()};
        Difference made;

        made.place = about.place.empty() ? name : about.place + "/" + name;
        made.here_at = one.where;
        made.there_at = about.there_at / name;
        made.here = std::move(one);

        if (const auto other = theirs.find(key); other != theirs.end()) {
            made.there_at = other->second.where;
            made.there = std::move(other->second);
            theirs.erase(other);
        }

        match(std::move(made));
    }

    for (auto& [key, one] : theirs) {
        const std::string name{one.where.name()};
        Difference made;

        made.place = about.place.empty() ? name : about.place + "/" + name;
        made.here_at = about.here_at / name;
        made.there_at = one.where;
        made.there = std::move(one);
        match(std::move(made));
    }
}

// Settles what `about` is: a folder of both sides waits to be read, one of a single side to be
// counted, two files of one size to be read when their contents decide, or their times differ and
// the contents would; two links are alike when they lead to the same place.
void FolderComparison::match(Difference about) {
    if (!about.here || !about.there) {
        const tal::fs::Entry& only = about.here ? *about.here : *about.there;

        about.found = about.here ? Difference::Found::only_here : Difference::Found::only_there;

        if (only.type == tal::fs::Type::folder) {
            waiting_.push_back(Work{Work::Kind::count, std::move(about)});

            return;
        }

        about.files = 1;
        about.bytes = only.size;
        keep(std::move(about));

        return;
    }

    if (about.here->type != about.there->type) {
        about.found = Difference::Found::mixed;
        keep(std::move(about));

        return;
    }

    if (about.here->type == tal::fs::Type::folder) {
        waiting_.push_back(Work{Work::Kind::folders, std::move(about)});

        return;
    }

    about.files = 1;

    if (about.here->type == tal::fs::Type::link) {
        about.found = about.here->target == about.there->target ? Difference::Found::alike : newer(about);
        keep(std::move(about));

        return;
    }

    about.bytes = about.here->size;

    if (about.here->size == about.there->size && likeness_ == Likeness::content) {
        waiting_.push_back(Work{Work::Kind::contents, std::move(about)});

        return;
    }

    about.found = newer(about);

    if (about.found == Difference::Found::unlike && about.here->size == about.there->size) about.found = Difference::Found::alike;

    keep(std::move(about));
}

// Reads both versions of the file `about`: the same bytes make them alike whatever their times.
tal::Task<void> FolderComparison::match_contents(Difference about) {
    tal::Task<bool> reading = same_contents(files_, *about.here, *about.there);

    about.found = co_await std::move(reading) ? Difference::Found::alike : newer(about);
    keep(std::move(about));
}

// Counts the files and the bytes in the folder `about`, which stands on one side only and goes
// whole.
tal::Task<void> FolderComparison::count(Difference about) {
    tal::Task<std::vector<tal::fs::Entry>> walking = files_->walk(about.here ? about.here_at : about.there_at);

    for (const tal::fs::Entry& one : co_await std::move(walking)) {
        if (one.type == tal::fs::Type::folder) continue;

        ++about.files;
        about.bytes += one.size;
    }

    keep(std::move(about));
}

// Keeps `one` among the differences, going as the direction says, or among what is alike.
void FolderComparison::keep(Difference one) {
    one.course = course_of(one.found, direction_);
    one.order = order_of(one.place);
    (one.found == Difference::Found::alike ? alike_ : differences_).push_back(std::make_shared<Difference>(std::move(one)));
}

// Tells `ComparisonChanged`, the differences in order (`sort`); unless `always`, no sooner than
// 100 ms after the last time, and later when the telling took long.
void FolderComparison::tell(bool always) {
    const auto now = std::chrono::steady_clock::now();

    if (!always && now < tell_next_) return;

    sort();

    ComparisonChanged told_on;

    bell_.ring(told_on);

    const auto after = std::chrono::steady_clock::now();

    tell_next_ = after + std::max<std::chrono::steady_clock::duration>(telling, (after - now) * quiet_times);
}

// Puts the differences, and what is alike, in the order of their places (`order_of`).
void FolderComparison::sort() {
    const auto before = [](const std::shared_ptr<Difference>& one, const std::shared_ptr<Difference>& two) { return one->order < two->order; };

    for (Differences* all : {&differences_, &alike_})
        if (!std::is_sorted(all->begin(), all->end(), before)) std::sort(all->begin(), all->end(), before);
}

}
