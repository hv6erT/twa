#include "memoryintake.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "tal/meta.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "incoming.hpp"
#include "photos.hpp"

namespace twa {

namespace {

// How many memories are read between two tellings of how far the reading got.
constexpr std::size_t told_every = 25;

// `root` with the names of `relative`, parted by "/", under it.
tal::Path joined(tal::Path root, const std::string& relative) {
    std::size_t at = 0;

    while (at < relative.size()) {
        const std::size_t end = std::min(relative.find('/', at), relative.size());

        if (end > at) root = root / relative.substr(at, end - at);

        at = end + 1;
    }

    return root;
}

// The endings whose metadata take a date written into the file; the rest get it in a sidecar.
constexpr std::array<std::string_view, 5> embedded_endings{"jpg", "jpeg", "jpe", "png", "webp"};

// The keys of a sidecar of XMP that hold when a memory was taken.
constexpr std::array<std::string_view, 2> taken_keys{"Xmp.photoshop.DateCreated", "Xmp.exif.DateTimeOriginal"};

// The day of `at` alone, without its time.
Moment day_of(const Moment& at) { return Moment{at.year, at.month, at.day}; }

// The event the folder of `target` (parted by "/") names after the day `day`: "Hel" of
// "2024/2024-07-14 Hel/…"; none where it names none.
std::string event_of(const std::string& target, const Moment& day) {
    const std::size_t name = target.rfind('/');

    if (name == std::string::npos) return {};

    const std::size_t up = target.rfind('/', name == 0 ? 0 : name - 1);
    const std::size_t begin = up == std::string::npos || up >= name ? 0 : up + 1;
    const std::string folder = target.substr(begin, name - begin);
    const std::string text = moment_text(day);

    return folder.size() > text.size() + 1 && folder.starts_with(text) && folder[text.size()] == ' ' ? folder.substr(text.size() + 1) : std::string{};
}

}

// The memories `entries` (photos and recordings, and folders of them) of the folder `from`, copied
// or moved (`kind`) through `files` into the library of memories `library` at `root`: read in the
// background, several at once (`reads`, more on the network), then gathered by the days they were
// taken.
MemoryIntake::MemoryIntake(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Operation::Kind kind, tal::Path from, std::vector<tal::fs::Entry> entries, Reads reads)
    : files_(std::move(files)), root_(std::move(root)), library_(library), kind_(kind), from_(std::move(from)), reads_(reads), places_(files_, root_) {
    works_.run(gather(std::move(entries)));
}

// The review of the whole library of memories `library` at `root` of `files`: every memory in it
// read as above and gathered by days, those out of their place to be moved.
MemoryIntake::MemoryIntake(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Reads reads)
    : files_(std::move(files)), root_(std::move(root)), library_(library), from_(root_), reads_(reads), reviewing_(true), places_(files_, root_) {
    works_.run(gather({}));
}

// The memories waiting aside in `lot`: those whose dates differ, those dated by their files alone,
// those nothing dates; none for another lot.
const std::vector<std::size_t>& MemoryIntake::aside(Gathered::Lot lot) const {
    static const std::vector<std::size_t> none;

    switch (lot) {
        case Gathered::Lot::differing: return differing_;
        case Gathered::Lot::modified: return modified_;
        case Gathered::Lot::undated: return undated_;
        case Gathered::Lot::day:
        case Gathered::Lot::others: break;
    }

    return none;
}

// The memories `pick` holds: of a day, or of a lot aside; none of the other files.
std::vector<std::size_t> MemoryIntake::held(Gathered pick) const {
    if (pick.lot == Gathered::Lot::day) return pick.day < days_.size() ? days_[pick.day].memories : std::vector<std::size_t>{};

    return aside(pick.lot);
}

// Whether every memory is read and every day placed.
bool MemoryIntake::settled() const {
    return !gathering_ && std::none_of(days_.begin(), days_.end(), [](const Day& one) { return one.placing; });
}

// Whether every memory of the day `day` lies in its place already, its date as it should be
// (under review).
bool MemoryIntake::in_place(std::size_t day) const {
    const Day& one = days_.at(day);

    return reviewing_ && !one.placing && std::none_of(one.memories.begin(), one.memories.end(), [this](std::size_t at) { return pending(memories_[at]); });
}

// Whether the layout of the library takes the name of an event: by days or by events.
bool MemoryIntake::evented() const { return library_.layout == MemoryLayout::days || library_.layout == MemoryLayout::events; }

// Whether the date of `one` is written into it (or its sidecar) as it goes in: the library writes
// the dates set right, and its own was not there, but of Google Takeout, its name, its file, or set
// by hand; to the second.
bool MemoryIntake::rewritten(const Memory& one) const {
    if (!library_.write_dates || !one.taken || !one.taken->at.timed) return false;

    const Whence whence = one.taken->whence;

    return whence == Whence::takeout || whence == Whence::name || whence == Whence::file || whence == Whence::given;
}

// How many memories go in (move, or have their dates written, under review): those of the days
// chosen whose places are known, but those in their place as they should be.
std::size_t MemoryIntake::chosen() const {
    std::size_t made = 0;

    for (const Day& one : days_) {
        if (!one.chosen || one.placing) continue;

        for (const std::size_t at : one.memories) made += pending(memories_[at]) ? 1U : 0U;
    }

    return made;
}

// The memories of `pick` a shift of time moves together: those of the camera of its first memory
// (its make and model; a recording, of none), all of those nothing dates.
std::vector<std::size_t> MemoryIntake::shifted_with(Gathered pick) const {
    const std::vector<std::size_t> all = held(pick);

    if (all.empty() || pick.lot == Gathered::Lot::undated) return all;

    std::vector<std::size_t> made;
    const std::string& camera = memories_[all.front()].camera;

    for (const std::size_t at : all)
        if (memories_[at].camera == camera) made.push_back(at);

    return made;
}

// The day `day` in or out; nothing while it is run.
void MemoryIntake::toggle(std::size_t day) {
    if (running_ || day >= days_.size()) return;

    days_[day].chosen = !days_[day].chosen;
    tell_changed();
}

// The day `day` named by hand as the event `event`, its memories placed anew (`place_day`); nothing
// where the layout takes no event, or while it is run.
void MemoryIntake::name(std::size_t day, std::string event) {
    if (running_ || day >= days_.size() || !evented()) return;

    Day& one = days_[day];

    one.event = file_safe(event);
    one.by_hand = true;
    one.placing = true;
    tell_changed();
    works_.run(place_day(day, ++one.turn, generation_));
}

// The dates of the memories of `pick` (those whose dates differ, or are their files') taken as
// they are: they join their days, which are gathered and placed anew (`arrange`).
void MemoryIntake::accept(Gathered pick) {
    if (running_ || gathering_ || (pick.lot != Gathered::Lot::differing && pick.lot != Gathered::Lot::modified)) return;

    for (const std::size_t at : aside(pick.lot)) memories_[at].accepted = true;

    arrange();
}

// The time of the memories of `pick` set right by the real time `real` of its first memory: those
// shifted with it (`shifted_with`) move by the same difference on the wall clock, or take `real`
// itself when nothing dated them, with the offset `real` has (mostly none: the zone they were
// taken in is not known); they are taken as set by hand and join their days, gathered and placed
// anew.
void MemoryIntake::shift(Gathered pick, Moment real) {
    const std::vector<std::size_t> moving = shifted_with(pick);

    if (running_ || gathering_ || moving.empty()) return;

    const std::optional<Taken>& first = memories_[moving.front()].taken;
    const std::int64_t by = first ? seconds_between(first->at, real) : 0;

    for (const std::size_t at : moving) {
        Memory& one = memories_[at];
        Moment made = one.taken ? moment_shifted(one.taken->at, by) : real;

        made.offset = real.offset;
        made.timed = made.timed || real.timed;
        one.taken = Taken{made, Whence::given};
        one.differs = false;
        one.accepted = true;
    }

    arrange();
}

// The memories chosen carried into the library: the steps worked out in the background, then told
// for the queue (`ShelveAsked`); nothing while it gathers, or once it runs.
void MemoryIntake::run() {
    if (running_ || gathering_ || chosen() == 0) return;

    running_ = true;
    works_.run(shelve());
}

// Finds the memories of `entries` (under review, of the whole library), each folder in turn, what
// is hidden and the folders of twa passed by: what is neither a photo nor a recording stays, but
// the companions of a memory beside it (`companion_of`: its XMP, AAE, JSON), which go with it; then
// reads them, several at once, and gathers them by days (`arrange`). Each folder waits at the gate
// first (`gate`).
tal::Task<void> MemoryIntake::gather(std::vector<tal::fs::Entry> entries) {
    std::deque<tal::Path> waiting;

    if (reviewing_) waiting.push_back(root_);

    const auto met = [this, &waiting](const tal::fs::Entry& one) {
        const std::string_view name = one.where.name();

        if (name.starts_with(".") || name == den || name == twa::aside) return;

        if (one.type == tal::fs::Type::folder) {
            waiting.push_back(one.where);
            folders_.push_back(one.where);

            return;
        }

        if (one.type != tal::fs::Type::file) return;

        if (photo(name) || recording(name)) memories_.push_back(Memory{one, under(from_, one.where)});
        else staying_.push_back(one);
    };

    for (const tal::fs::Entry& one : entries) met(one);

    while (!waiting.empty()) {
        co_await gate_->pass();

        const tal::Path here = std::move(waiting.front());
        std::vector<tal::fs::Entry> inside;

        waiting.pop_front();

        try {
            inside = co_await files_->list(here);
        } catch (const tal::Trouble&) {
        }

        std::sort(inside.begin(), inside.end(), [](const tal::fs::Entry& one, const tal::fs::Entry& other) { return one.where.text() < other.where.text(); });

        for (const tal::fs::Entry& one : inside) met(one);
    }

    std::map<std::string, std::vector<std::size_t>> beside;
    std::vector<tal::fs::Entry> others;

    for (std::size_t at = 0; at < memories_.size(); ++at) beside[memories_[at].entry.where.parent().text()].push_back(at);

    for (tal::fs::Entry& one : staying_) {
        const auto found = beside.find(one.where.parent().text());
        const auto owner = found == beside.end() ? std::vector<std::size_t>::const_iterator{} : std::find_if(found->second.begin(), found->second.end(), [this, &one](std::size_t at) {
            return companion_of(one.where.name(), memories_[at].entry.where.name());
        });

        if (found != beside.end() && owner != found->second.end()) memories_[*owner].companions.push_back(std::move(one));
        else others.push_back(std::move(one));
    }

    staying_ = std::move(others);
    tell_changed();

    bool remote = false;

    try {
        remote = (co_await files_->volume(from_)).remote;
    } catch (const tal::Trouble&) {
    }

    const auto next = std::make_shared<std::size_t>(0);
    const auto left = std::make_shared<std::size_t>(std::min<std::size_t>(memories_.size(), static_cast<std::size_t>(std::max(remote ? reads_.network : reads_.local, 1))));

    if (*left == 0) {
        gathering_ = false;
        arrange();

        co_return;
    }

    for (std::size_t at = *left; at > 0; --at) works_.run(read_memories(next, left));
}

// Reads the memories one after another, the next one not read yet each time: what says when each
// was taken (`witnesses_local`; its sidecar of XMP, what Google Takeout wrote beside it, its file's
// time of change, on the clock of the system's zone then), the most trusted of it (`taken_from`)
// and whether the rest disagrees (`dates_differ`), its camera and the length of a recording, each
// waiting at the gate first (`gate`); the last reader to end gathers them (`arrange`).
tal::Task<void> MemoryIntake::read_memories(std::shared_ptr<std::size_t> next, std::shared_ptr<std::size_t> left) {
    while (true) {
        co_await gate_->pass();

        if (*next >= memories_.size()) break;

        const std::size_t at = (*next)++;
        const tal::fs::Entry entry = memories_[at].entry;
        const std::vector<tal::fs::Entry> companions = memories_[at].companions;
        tal::meta::Description told;

        try {
            told = co_await tal::meta::described(entry.where, files_);
        } catch (const tal::Trouble&) {
        }

        Witnesses said = witnesses_local(told, entry.where.stem());

        for (const tal::fs::Entry& companion : companions) {
            const std::string ending = tal::text::lowered(companion.where.extension());

            try {
                if (ending == "xmp") {
                    const tal::meta::Description side = co_await tal::meta::described(companion.where, files_);

                    if (side.photo && !side.photo->taken.empty()) said.sidecar = moment_written(side.photo->taken);
                } else if (ending == "json") {
                    const std::optional<tal::Bytes> text = co_await files_->read(companion.where);
                    const std::optional<std::int64_t> seconds = text ? takeout_taken(tal::text::of(*text)) : std::nullopt;

                    if (seconds) said.takeout = moment_local(std::chrono::system_clock::time_point{std::chrono::seconds{*seconds}});
                }
            } catch (const tal::Trouble&) {
            }
        }

        if (entry.modified.time_since_epoch().count() > 0) {
            const Moment changed_at = moment_local(entry.modified);

            if (changed_at.year > 1970) said.modified = changed_at;
        }

        Memory& one = memories_[at];

        one.witnesses = said;
        one.taken = taken_from(said);
        one.differs = one.taken && dates_differ(said, *one.taken);

        if (told.photo) one.camera = told.photo->make + (told.photo->make.empty() || told.photo->model.empty() ? "" : " ") + told.photo->model;

        if (told.properties.duration && recording(entry.where.name())) one.length = std::chrono::duration_cast<std::chrono::seconds>(*told.properties.duration);

        if (++read_ % told_every == 0) tell_changed();
    }

    if (--*left > 0) co_return;

    gathering_ = false;
    arrange();
}

// The memories read gathered anew, the places they had given back: aside those whose dates differ,
// those dated by their files alone (unless their dates were taken as they are) and those nothing
// dates; the rest by the days they were taken, in order, each day's in the order they were taken,
// a day keeping the event named by hand and its choice from before. Then every day is placed in the
// background (`place_all`).
void MemoryIntake::arrange() {
    std::map<std::tuple<int, int, int>, Day> kept;

    for (const Day& one : days_) kept.emplace(std::tuple{one.day.year, one.day.month, one.day.day}, one);

    for (const Memory& one : memories_) places_.release(one.target);

    ++generation_;
    days_.clear();
    differing_.clear();
    modified_.clear();
    undated_.clear();

    std::map<std::tuple<int, int, int>, std::size_t> found;

    for (std::size_t at = 0; at < memories_.size(); ++at) {
        Memory& one = memories_[at];

        one.target.clear();

        if (!one.taken) {
            undated_.push_back(at);

            continue;
        }

        if (one.differs && !one.accepted) {
            differing_.push_back(at);

            continue;
        }

        if (one.taken->whence == Whence::file && !one.accepted) {
            modified_.push_back(at);

            continue;
        }

        const Moment day = day_of(one.taken->at);
        const std::tuple key{day.year, day.month, day.day};
        const auto [place, fresh] = found.try_emplace(key, days_.size());

        if (fresh) {
            Day made{day};

            if (const auto before = kept.find(key); before != kept.end()) {
                made.event = before->second.event;
                made.by_hand = before->second.by_hand;
                made.chosen = before->second.chosen;
            }

            days_.push_back(std::move(made));
        }

        days_[place->second].memories.push_back(at);
    }

    std::sort(days_.begin(), days_.end(), [](const Day& one, const Day& other) { return one.day < other.day; });

    for (Day& one : days_)
        std::stable_sort(one.memories.begin(), one.memories.end(), [this](std::size_t left, std::size_t right) {
            return std::tie(memories_[left].taken->at, memories_[left].now) < std::tie(memories_[right].taken->at, memories_[right].now);
        });

    tell_changed();
    works_.run(place_all(generation_));
}

// Every day placed (`place_day`), one after another, so that the numbers after names come out the same
// every time; nothing once the memories were gathered anew (`generation`).
tal::Task<void> MemoryIntake::place_all(std::uint64_t generation) {
    for (std::size_t day = 0; generation == generation_ && day < days_.size(); ++day) co_await place_day(day, days_[day].turn, generation);
}

// Where each memory of the day `day` goes (`memory_placed`, `MemoryPlaces`), the places it had
// given back first. By days, every memory of the day goes into one folder: of the event named by
// hand, else of the first event its memories' folders name, else of the folder of that day with an
// event the library has, else of the day alone. By events, one named by hand takes the day; else
// each memory keeps the folder of its year. Nothing once the day was named again (`turn`) or the
// memories were gathered anew (`generation`).
tal::Task<void> MemoryIntake::place_day(std::size_t day, std::uint64_t turn, std::uint64_t generation) {
    const auto stale = [this, day, turn, generation] { return generation != generation_ || turn != days_[day].turn; };

    for (const std::size_t at : days_[day].memories) {
        places_.release(memories_[at].target);
        memories_[at].target.clear();
    }

    if (library_.layout == MemoryLayout::days && !days_[day].by_hand) {
        std::string event;

        for (const std::size_t at : days_[day].memories) {
            event = event_of(memory_placed(memories_[at].now, memories_[at].taken->at, library_.layout, library_.dated_names), days_[day].day);

            if (!event.empty()) break;
        }

        if (event.empty() && !days_[day].memories.empty()) {
            const Memory& first = memories_[days_[day].memories.front()];
            const std::string bare = memory_placed(first.now, first.taken->at, library_.layout, library_.dated_names, std::string{});
            const std::string found = co_await places_.evented(bare);

            if (generation != generation_ || turn != days_[day].turn) co_return;

            event = event_of(found, days_[day].day);
        }

        days_[day].event = event;
    }

    const bool given = days_[day].by_hand || library_.layout == MemoryLayout::days;
    const std::vector<std::size_t> memories = days_[day].memories;

    for (const std::size_t at : memories) {
        const Memory& memory = memories_[at];
        const std::optional<std::string> event = given ? std::optional<std::string>{days_[day].event} : std::nullopt;
        const std::string wanted = memory_placed(memory.now, memory.taken->at, library_.layout, library_.dated_names, event);
        const std::string target = co_await places_.reserve_place(own(memory), wanted);

        if (stale()) {
            places_.release(target);

            co_return;
        }

        memories_[at].target = target;
    }

    days_[day].placing = false;
    tell_changed();
}

// Where the memory `one` lies under the root of the library: under review, where it is now; coming
// in, nowhere yet (empty).
std::string MemoryIntake::own(const Memory& one) const { return reviewing_ ? one.now : std::string{}; }

// Whether `one` has something to do: a place to go to, or a date to be written (`rewritten`).
bool MemoryIntake::pending(const Memory& one) const { return !one.target.empty() && (one.target != own(one) || rewritten(one)); }

// The steps that carry the memories chosen into their places, told for the queue (`ShelveAsked`):
// the folders they go to made first, each once, then every memory copied or moved there, its
// companions beside it under its new name (`companion_named`); one whose date is written goes
// with its companions among the first steps, followed by the writing (`note_rewrite`). A move takes
// away the folders it leaves empty, the deepest first: coming in, those it came from; under review,
// those above a memory up to the root. Why, when they cannot be worked out (`IntakeStopped`).
tal::Task<void> MemoryIntake::shelve() {
    Operation::Shelving made;
    std::set<std::string> noted;
    std::set<std::string> left;
    std::size_t many = 0;
    std::string trouble;
    const Operation::Deed carried = kind_ == Operation::Kind::copy ? Operation::Deed::copied : Operation::Deed::moved;

    try {
        for (const Day& day : days_) {
            if (!day.chosen || day.placing) continue;

            for (const std::size_t at : day.memories) {
                const Memory& one = memories_[at];

                if (!pending(one)) continue;

                const tal::Path to = joined(root_, one.target);
                const bool moving = one.target != own(one);

                co_await note_folders_made(files_, root_, to.parent(), made.before, noted);
                ++many;

                if (reviewing_ && moving)
                    for (tal::Path up = one.entry.where.parent(); up.within(root_) && !up.same(root_); up = up.parent()) left.insert(up.text());

                if (!rewritten(one)) {
                    made.placings.push_back(Operation::Placing{one.entry, to});

                    for (const tal::fs::Entry& companion : one.companions)
                        made.placings.push_back(Operation::Placing{companion, to.parent() / companion_named(companion.where.name(), one.entry.where.name(), to.name())});

                    continue;
                }

                if (moving) {
                    made.before.push_back(Operation::Trace{carried, one.entry.where, to, {}, {}, {}});

                    for (const tal::fs::Entry& companion : one.companions)
                        made.before.push_back(Operation::Trace{carried, companion.where, to.parent() / companion_named(companion.where.name(), one.entry.where.name(), to.name()), {}, {}, {}});
                }

                co_await note_rewrite(one, to, made.before);
            }
        }
    } catch (const tal::Trouble& why) {
        trouble = why.what();
    }

    if (!trouble.empty()) {
        running_ = false;

        IntakeStopped stopped{std::move(trouble)};

        bell_.ring(stopped);

        co_return;
    }

    if (kind_ == Operation::Kind::move) {
        if (!reviewing_)
            for (const tal::Path& one : folders_) left.insert(one.text());

        std::vector<tal::Path> emptied;

        for (const std::string& one : left) emptied.push_back(tal::Path{one});

        std::sort(emptied.begin(), emptied.end(), [](const tal::Path& one, const tal::Path& other) { return one.text().size() > other.text().size(); });
        made.emptied = std::move(emptied);
    }

    made.library = std::string{root_.name()};
    made.root = root_;
    made.tidying = reviewing_;
    made.items = many;

    ShelveAsked asked{kind_, files_, std::move(made), many};

    bell_.ring(asked);
}

// The writing of the date of `one`, lying at `to` once carried, noted among `before` as altered,
// with what it was, so that Ctrl+Z puts it back: into its sidecar of XMP when it has one (beside it
// under its new name), else into its EXIF and XMP where its format takes them (JPEG, PNG, WebP),
// else into a new sidecar beside it ("name.ext.xmp"), which Ctrl+Z takes away.
tal::Task<void> MemoryIntake::note_rewrite(const Memory& one, tal::Path to, std::vector<Operation::Trace>& before) {
    tal::meta::Edit edit;

    edit.taken = moment_text(one.taken->at);

    const auto sidecar = std::find_if(one.companions.begin(), one.companions.end(), [](const tal::fs::Entry& companion) { return tal::text::lowered(companion.where.extension()) == "xmp"; });

    if (sidecar != one.companions.end()) {
        const tal::meta::Description side = co_await tal::meta::described(sidecar->where, files_);
        std::vector<tal::meta::Change> was;

        for (const std::string_view key : taken_keys) {
            tal::meta::Change change{tal::meta::Scheme::xmp, std::string{key}, {}};

            for (const tal::meta::Field& field : side.fields)
                if (field.scheme == tal::meta::Scheme::xmp && field.key == key) change.values.push_back(field.value);

            was.push_back(std::move(change));
        }

        const tal::Path at = to.parent() / companion_named(sidecar->where.name(), one.entry.where.name(), to.name());

        Alteration back;
        Alteration made;

        back.fields = std::move(was);
        made.tags = edit;
        before.push_back(Operation::Trace{Operation::Deed::altered, at, {}, {}, std::move(back), std::move(made)});

        co_return;
    }

    const std::string ending = tal::text::lowered(to.extension());

    if (std::find(embedded_endings.begin(), embedded_endings.end(), ending) != embedded_endings.end()) {
        const tal::meta::Description told = co_await tal::meta::described(one.entry.where, files_);
        PhotoMeta after;

        after.set.taken = edit.taken;
        Alteration back;
        Alteration made;

        back.photo = photo_before(told, after);
        made.photo = after;
        before.push_back(Operation::Trace{Operation::Deed::altered, to, {}, {}, std::move(back), std::move(made)});

        co_return;
    }

    const tal::Path at = to.parent() / (std::string{to.name()} + ".xmp");

    Alteration back;
    Alteration made;

    back.content = std::optional<std::string>{};
    made.tags = edit;
    made.content = std::optional<std::string>{std::string{}};
    before.push_back(Operation::Trace{Operation::Deed::altered, at, {}, {}, std::move(back), std::move(made)});
}

// The window is told the intake changed (`IntakeChanged`).
void MemoryIntake::tell_changed() {
    IntakeChanged made;

    bell_.ring(made);
}

}
