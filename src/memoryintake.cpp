#include "memoryintake.hpp"

#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "tal/meta.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "incoming.hpp"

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
    works_.run(gathered(std::move(entries)));
}

// The review of the whole library of memories `library` at `root` of `files`: every memory in it
// read as above and gathered by days, those out of their place to be moved.
MemoryIntake::MemoryIntake(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Reads reads)
    : files_(std::move(files)), root_(std::move(root)), library_(library), from_(root_), reads_(reads), reviewing_(true), places_(files_, root_) {
    works_.run(gathered({}));
}

// Whether every memory is read and every day placed.
bool MemoryIntake::settled() const {
    return !gathering_ && std::none_of(days_.begin(), days_.end(), [](const Day& one) { return one.placing; });
}

// Whether every memory of the day `day` lies in its place already (under review).
bool MemoryIntake::in_place(std::size_t day) const {
    const Day& one = days_.at(day);

    return reviewing_ && !one.placing && std::all_of(one.memories.begin(), one.memories.end(), [this](std::size_t at) { return memories_[at].target == memories_[at].now; });
}

// Whether the layout of the library takes the name of an event: by days or by events.
bool MemoryIntake::evented() const { return library_.layout == MemoryLayout::days || library_.layout == MemoryLayout::events; }

// How many memories go in (move, under review): those of the days chosen whose places are known,
// but those in their place.
std::size_t MemoryIntake::chosen() const {
    std::size_t made = 0;

    for (const Day& one : days_) {
        if (!one.chosen || one.placing) continue;

        for (const std::size_t at : one.memories)
            if (!memories_[at].target.empty() && memories_[at].target != own(memories_[at])) ++made;
    }

    return made;
}

// The day `day` in or out; nothing while it is run.
void MemoryIntake::toggle(std::size_t day) {
    if (running_ || day >= days_.size()) return;

    days_[day].chosen = !days_[day].chosen;
    changed();
}

// The day `day` named by hand as the event `event`, its memories placed anew (`placed`); nothing
// where the layout takes no event, or while it is run.
void MemoryIntake::name(std::size_t day, std::string event) {
    if (running_ || day >= days_.size() || !evented()) return;

    Day& one = days_[day];

    one.event = file_safe(event);
    one.by_hand = true;
    one.placing = true;
    changed();
    works_.run(placed(day, ++one.turn));
}

// The memories chosen carried into the library: the steps worked out in the background, then told
// for the queue (`ShelveAsked`); nothing while it gathers, or once it runs.
void MemoryIntake::run() {
    if (running_ || gathering_ || chosen() == 0) return;

    running_ = true;
    works_.run(shelved());
}

// Finds the memories of `entries` (under review, of the whole library), each folder in turn, what
// is hidden and the folders of twa passed by: what is neither a photo nor a recording stays, but
// the companions of a memory beside it (`companion_of`: its XMP, AAE, JSON), which go with it; then
// reads them, several at once, and gathers them by days (`arranged`).
tal::Task<void> MemoryIntake::gathered(std::vector<tal::fs::Entry> entries) {
    std::deque<tal::Path> waiting;

    if (reviewing_) waiting.push_back(root_);

    const auto met = [this, &waiting](const tal::fs::Entry& one) {
        const std::string_view name = one.where.name();

        if (name.starts_with(".") || name == den || name == aside) return;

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
    changed();

    bool remote = false;

    try {
        remote = (co_await files_->volume(from_)).remote;
    } catch (const tal::Trouble&) {
    }

    const auto next = std::make_shared<std::size_t>(0);
    const auto left = std::make_shared<std::size_t>(std::min<std::size_t>(memories_.size(), static_cast<std::size_t>(std::max(remote ? reads_.network : reads_.local, 1))));

    if (*left == 0) {
        co_await arranged();

        co_return;
    }

    for (std::size_t at = *left; at > 0; --at) works_.run(reading(next, left));
}

// Reads the memories one after another, the next one not read yet each time: when each was taken
// (`taken_of`, a recording's time on the clock of the system's zone then) and the length of a
// recording; the last reader to end gathers them (`arranged`).
tal::Task<void> MemoryIntake::reading(std::shared_ptr<std::size_t> next, std::shared_ptr<std::size_t> left) {
    while (*next < memories_.size()) {
        const std::size_t at = (*next)++;
        tal::meta::Description told;

        try {
            told = co_await tal::meta::described(memories_[at].entry.where, files_);
        } catch (const tal::Trouble&) {
        }

        Memory& one = memories_[at];
        const int offset = told.container && told.container->made ? system_offset(*told.container->made) : 0;

        one.taken = taken_of(told, one.entry.where.stem(), offset);

        if (told.properties.duration && recording(one.entry.where.name())) one.length = std::chrono::duration_cast<std::chrono::seconds>(*told.properties.duration);

        if (++read_ % told_every == 0) changed();
    }

    if (--*left > 0) co_return;

    co_await arranged();
}

// The memories read gathered by the days they were taken, in order, each day's in the order they
// were taken; those nothing dates aside (`undated`). Then every day not named by hand meanwhile is
// placed (`placed`), one after another, so that the numbers after names come out the same every
// time.
tal::Task<void> MemoryIntake::arranged() {
    std::map<std::tuple<int, int, int>, std::size_t> found;

    for (std::size_t at = 0; at < memories_.size(); ++at) {
        const Memory& one = memories_[at];

        if (!one.taken) {
            undated_.push_back(at);

            continue;
        }

        const Moment day = day_of(one.taken->at);
        const auto [place, fresh] = found.try_emplace(std::tuple{day.year, day.month, day.day}, days_.size());

        if (fresh) days_.push_back(Day{day});

        days_[place->second].memories.push_back(at);
    }

    std::sort(days_.begin(), days_.end(), [](const Day& one, const Day& other) { return one.day < other.day; });

    for (Day& one : days_)
        std::stable_sort(one.memories.begin(), one.memories.end(), [this](std::size_t left, std::size_t right) {
            return std::tie(memories_[left].taken->at, memories_[left].now) < std::tie(memories_[right].taken->at, memories_[right].now);
        });

    gathering_ = false;
    changed();

    for (std::size_t day = 0; day < days_.size(); ++day)
        if (!days_[day].by_hand) co_await placed(day, days_[day].turn);
}

// Where each memory of the day `day` goes (`memory_placed`, `MemoryPlaces`), the places it had
// given back first. By days, every memory of the day goes into one folder: of the event named by
// hand, else of the first event its memories' folders name, else of the folder of that day with an
// event the library has, else of the day alone. By events, one named by hand takes the day; else
// each memory keeps the folder of its year. Nothing once the day was named again (`turn`).
tal::Task<void> MemoryIntake::placed(std::size_t day, std::uint64_t turn) {
    Day& one = days_[day];

    for (const std::size_t at : one.memories) {
        places_.release(memories_[at].target);
        memories_[at].target.clear();
    }

    if (library_.layout == MemoryLayout::days && !one.by_hand) {
        std::string event;

        for (const std::size_t at : one.memories) {
            event = event_of(memory_placed(memories_[at].now, memories_[at].taken->at, library_.layout, library_.dated_names), one.day);

            if (!event.empty()) break;
        }

        if (event.empty() && !one.memories.empty()) {
            const std::string bare = memory_placed(memories_[one.memories.front()].now, memories_[one.memories.front()].taken->at, library_.layout, library_.dated_names, std::string{});

            event = event_of(co_await places_.evented(bare), one.day);
        }

        if (turn != days_[day].turn) co_return;

        days_[day].event = event;
    }

    const bool given = days_[day].by_hand || library_.layout == MemoryLayout::days;

    for (const std::size_t at : days_[day].memories) {
        const Memory& memory = memories_[at];
        const std::optional<std::string> event = given ? std::optional<std::string>{days_[day].event} : std::nullopt;
        const std::string wanted = memory_placed(memory.now, memory.taken->at, library_.layout, library_.dated_names, event);
        const std::string target = co_await places_.unclashed(own(memory), wanted);

        if (turn != days_[day].turn) {
            places_.release(target);

            co_return;
        }

        memories_[at].target = target;
    }

    days_[day].placing = false;
    changed();
}

// Where the memory `one` lies under the root of the library: under review, where it is now; coming
// in, nowhere yet (empty).
std::string MemoryIntake::own(const Memory& one) const { return reviewing_ ? one.now : std::string{}; }

// The steps that carry the memories chosen into their places, told for the queue (`ShelveAsked`):
// the folders they go to made first, each once, then every memory copied or moved there, its
// companions beside it under its new name (`companion_named`); a move
// takes away the folders it leaves empty, the deepest first: coming in, those it came from; under
// review, those above a memory up to the root. Why, when they cannot be worked out (`IntakeStopped`).
tal::Task<void> MemoryIntake::shelved() {
    Operation::Shelving made;
    std::set<std::string> noted;
    std::set<std::string> left;
    std::size_t many = 0;
    std::string trouble;

    try {
        for (const Day& day : days_) {
            if (!day.chosen || day.placing) continue;

            for (const std::size_t at : day.memories) {
                const Memory& one = memories_[at];

                if (one.target.empty() || one.target == own(one)) continue;

                const tal::Path to = joined(root_, one.target);

                co_await founded_down(files_, root_, to.parent(), made.before, noted);
                made.placings.push_back(Operation::Placing{one.entry, to});
                ++many;

                for (const tal::fs::Entry& companion : one.companions)
                    made.placings.push_back(Operation::Placing{companion, to.parent() / companion_named(companion.where.name(), one.entry.where.name(), to.name())});

                if (reviewing_)
                    for (tal::Path up = one.entry.where.parent(); up.within(root_) && !up.same(root_); up = up.parent()) left.insert(up.text());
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

    ShelveAsked asked{kind_, files_, std::move(made), many};

    bell_.ring(asked);
}

// The window is told the intake changed (`IntakeChanged`).
void MemoryIntake::changed() {
    IntakeChanged made;

    bell_.ring(made);
}

}
