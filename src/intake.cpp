#include "intake.hpp"

#include <algorithm>
#include <set>
#include <utility>

#include "tal/trouble.hpp"

#include "evidence.hpp"
#include "item.hpp"
#include "said.hpp"
#include "searching.hpp"
#include "tidying.hpp"

// What comes into a library, as one window weighs it before anything moves: each entry recognized
// (the recognition of the library), compared with what is there already, judged file by file by
// the sieve, and either chosen to go in, left to be decided, or kept out with the reason why.
namespace twa {

namespace {

// Whether `one` is a folder or a link to one.
bool folder_like(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// Whether the library holding `holding` recognizes `one`: a folder, or a film (of music, a sound).
bool recognizable_in(const tal::fs::Entry& one, Holding holding) { return folder_like(one) || (holding == Holding::music ? sound(one.where.name()) : video(one.where.name())); }

}

// The entries `entries` copied or moved (`kind`) from the folder `from` into the library at `root`
// of `files` (holding as `library` says), weighed for the sieve `rules` as `recognition`, started
// on them, recognizes them: an item for each, but for the files that go with a film among them by
// their names (its subtitles, its poster), which go in with it. What the library does not
// recognize is looked over at once (`looked_over`); the rest as the recognition settles it
// (`arrived`). `clock` gives the year.
Intake::Intake(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Operation::Kind kind, tal::Path from, std::vector<tal::fs::Entry> entries, Vetting rules,
               std::shared_ptr<Recognition> recognition, tal::Port<tal::Clock> clock)
    : files_(std::move(files)),
      root_(std::move(root)),
      library_(library),
      kind_(kind),
      from_(std::move(from)),
      rules_(std::move(rules)),
      recognition_(std::move(recognition)),
      clock_(std::move(clock)) {
    std::set<std::string> going_with;

    for (const tal::fs::Entry& one : entries)
        if (!folder_like(one) && video(one.where.name()))
            for (const Companion& other : companions(one.where, entries, false))
                if (!other.where.same(one.where)) going_with.insert(other.where.text());

    for (const tal::fs::Entry& one : entries) {
        if (going_with.contains(one.where.text()) && !recognizable_in(one, library_.holding)) continue;

        Item made;

        made.name = std::string{one.where.name()};
        made.entry = one;
        made.foldered = folder_like(one);
        items_.push_back(std::move(made));
    }

    for (std::size_t at = 0; at < items_.size(); ++at)
        if (!recognizable_in(items_[at].entry, library_.holding)) examine(at);

    if (recognition_ != nullptr) heard_ = recognition_->on<Recognizing>([this](Recognizing&) { arrived(); });

    arrived();
}

// Where the item `item` stands in the window: kept out, to be decided (unrecognized, or the
// sources unsure), meeting what is there, or coming in.
Bound Intake::bound(std::size_t item) const {
    const Item& one = items_.at(item);

    if (one.kept != Kept::none) return Bound::out;

    if (one.undecided || one.found.standing == Standing::waiting) return Bound::deciding;

    return one.clash ? Bound::clash : Bound::coming;
}

// Whether the entries are still recognized, or still weighed one by one.
bool Intake::recognizing() const { return examining_ > 0 || (recognition_ != nullptr && (recognition_->running() || recognition_->asking())); }

// How many items go in (an item kept out is never chosen).
std::size_t Intake::chosen() const {
    return static_cast<std::size_t>(std::count_if(items_.begin(), items_.end(), [](const Item& one) { return one.chosen; }));
}

// How many files the sieve leaves where they were as junk: of the items that go in, and the items
// kept out as junk or as files on their own.
std::size_t Intake::junk() const {
    std::size_t made = 0;

    for (const Item& one : items_) {
        if (one.kept == Kept::junk || one.kept == Kept::loose) ++made;

        if (one.kept == Kept::none && one.chosen) made += static_cast<std::size_t>(std::count_if(one.files.begin(), one.files.end(), [](const Sifted& file) { return file.said.lot == Lot::junk; }));
    }

    return made;
}

// How many files are blocked, of all the items.
std::size_t Intake::blocked() const {
    std::size_t made = 0;

    for (const Item& one : items_) made += static_cast<std::size_t>(std::count_if(one.files.begin(), one.files.end(), [](const Sifted& file) { return file.said.lot == Lot::blocked; }));

    return made;
}

// The candidates of the sources the item `item` is offered, the most certain first (`ranked`), each
// picked by its place; none when the sources gave none.
std::vector<std::size_t> Intake::offered(std::size_t item) const {
    const Item& one = items_.at(item);

    return one.found.consulted ? ranked(*one.found.consulted) : std::vector<std::size_t>{};
}

// Space on the item `item`: it goes in or not; one kept out stays out. One that meets what is there
// and was to be skipped goes in as the comparison proposes, or as both when that is to skip.
void Intake::toggle(std::size_t item) {
    if (running_ || item >= items_.size() || items_[item].kept != Kept::none) return;

    Item& one = items_[item];

    one.chosen = !one.chosen;
    one.touched = true;

    if (one.chosen && one.clash && one.clash->settling == Settling::skip) {
        one.clash->settling = one.clash->comparison.proposed == Settling::skip ? Settling::both : one.clash->comparison.proposed;
        examine(item, false);
    }

    changed();
}

// How the item `item` that meets what is there is to be settled: it goes in unless skipped, and its
// files are judged anew for where they go.
void Intake::settle(std::size_t item, Settling how) {
    if (running_ || item >= items_.size() || !items_[item].clash || items_[item].kept != Kept::none) return;

    Item& one = items_[item];

    if (one.clash->settling == how) return;

    one.clash->settling = how;
    one.chosen = how != Settling::skip;
    one.touched = true;
    examine(item, false);
    changed();
}

// The candidate at `place` of those offered the item `item` (`offered`), picked by hand: the item
// named by it (`settled`) goes in, and is compared anew with what is there; nothing for a place
// there is not, or a candidate that leaves it unnamed.
void Intake::pick(std::size_t item, std::size_t place) {
    if (running_ || item >= items_.size() || items_[item].kept != Kept::none) return;

    const std::vector<std::size_t> order = offered(item);

    if (place >= order.size()) return;

    Item& one = items_[item];
    Recognized made = settled(one.found, chosen_of(*one.found.consulted, order[place]), library_.server);

    if (made.standing != Standing::moving && made.standing != Standing::placed) return;

    one.known = std::move(made);
    one.picked = order[place];
    one.manual = false;
    one.chosen = one.known.standing == Standing::moving;
    one.touched = true;
    one.clash.reset();
    examine(item);
    changed();
}

// The title and year `given` for the item `item`, typed by hand (`retitled`): it goes in under that
// name, compared anew with what is there. False when the name says too little (a film without a
// year), the item as it was.
bool Intake::name(std::size_t item, const std::string& given) {
    if (running_ || item >= items_.size() || items_[item].kept != Kept::none) return false;

    Item& one = items_[item];
    std::optional<Recognized> made = retitled(root_, library_, one.entry.where, one.foldered, one.known, given, this_year(clock_));

    if (!made) return false;

    one.known = std::move(*made);
    one.picked.reset();
    one.manual = true;
    one.chosen = one.known.standing == Standing::moving;
    one.touched = true;
    one.clash.reset();
    examine(item);
    changed();

    return true;
}

// "Carry in": once all is weighed, the steps that carry the chosen items in (`shelving_of`, through
// the sieve) are told for the queue (`shelved`); nothing while weighing, with nothing chosen, or a
// second time.
void Intake::run() {
    if (running_ || recognizing() || chosen() == 0) return;

    std::vector<Arrival> arrivals;

    for (const Item& one : items_)
        if (one.chosen) arrivals.push_back(Arrival{one.entry, one.known, one.clash});

    running_ = true;
    works_.run(shelved(std::move(arrivals), chosen()));
}

// The items as the recognition has them now: one recognized for the first time, or anew while
// nobody touched it, takes what it says. One the sources are unsure of goes in under the candidate
// they give most, to be decided; one unrecognized waits for a title, not chosen. Then each is
// weighed (`examine`).
void Intake::arrived() {
    if (recognition_ == nullptr || running_) return;

    for (std::size_t at = 0; at < items_.size(); ++at) {
        Item& one = items_[at];

        if (!recognizable_in(one.entry, library_.holding) || one.touched || one.kept != Kept::none) continue;

        const Recognized* said = recognition_->of(one.name);

        if (said == nullptr || said->standing == Standing::waiting || (one.examined && *said == one.found)) continue;

        one.found = *said;
        one.known = *said;
        one.picked.reset();
        one.clash.reset();
        one.examined = true;
        one.undecided = said->standing == Standing::deciding || said->standing == Standing::unknown;
        one.chosen = said->standing == Standing::moving;

        if (said->standing == Standing::deciding && said->consulted) {
            const std::vector<std::size_t> order = offered(at);

            if (!order.empty()) {
                Recognized made = settled(one.found, chosen_of(*one.found.consulted, order.front()), library_.server);

                if (made.standing == Standing::moving || made.standing == Standing::placed) {
                    one.known = std::move(made);
                    one.picked = order.front();
                    one.chosen = one.known.standing == Standing::moving;
                }
            }
        }

        examine(at);
    }

    changed();
}

// Weighs the item `item` anew in the background: an entry the library does not recognize by the
// sieve alone (`looked_over`), any other by what it holds, what is there and its files
// (`examined`), compared again with what is there when `clashing`. What was being weighed of it
// before counts no more.
void Intake::examine(std::size_t item, bool clashing) {
    Item& one = items_[item];

    one.turn = ++turns_;
    ++examining_;

    if (!recognizable_in(one.entry, library_.holding)) works_.run(looked_over(item, one.turn));
    else works_.run(examined(item, one.turn, clashing));
}

// Whether the weighing `turn` of the item `item` is still the one that counts.
bool Intake::current(std::size_t item, std::uint64_t turn) const { return item < items_.size() && items_[item].turn == turn; }

// A file the library does not recognize, by the sieve: a program is blocked; a sound in a library
// of films, or a film in one of music, belongs to the other library; junk stays where it was; a
// file the sieve keeps stays too, since it goes with nothing coming in.
tal::Task<void> Intake::looked_over(std::size_t item, std::uint64_t turn) {
    const tal::fs::Entry entry = items_[item].entry;
    const std::string place{entry.where.name()};
    const Vetted said = co_await vetted(files_, entry.where, place, rules_);

    --examining_;

    if (!current(item, turn)) {
        changed();

        co_return;
    }

    Item& one = items_[item];
    const bool other = library_.holding == Holding::films ? sound(place) : video(place);

    one.vetted = said;
    one.kept = said.lot == Lot::blocked ? Kept::blocked : other ? Kept::kind : said.lot == Lot::junk ? Kept::junk : Kept::loose;
    one.chosen = false;
    one.files = {Sifted{entry.where, place, said, {}}};
    changed();
}

// An item the library recognizes, weighed: a folder whose files belong to the other library (sound
// and no film in one of films, films and no sound in one of music) stays out. Else, when
// `clashing`, it is compared with what is there (`clash_of`): one that meets it goes in unless the
// comparison proposes to skip it, or as chosen by hand. A film's release is read for what it is
// (its picture, its sound). Then every file of it is judged by the sieve, with where it goes
// (`sifted_of`). Each step that comes too late, the item weighed anew meanwhile, is dropped.
tal::Task<void> Intake::examined(std::size_t item, std::uint64_t turn, bool clashing) {
    const Item before = items_[item];
    const int now = this_year(clock_);
    const bool moving = kind_ == Operation::Kind::move;

    if (before.foldered && before.kept == Kept::none && !before.touched) {
        std::vector<tal::fs::Entry> inside;

        try {
            inside = co_await files_->walk(before.entry.where);
        } catch (const tal::Trouble&) {
        }

        const auto counted = [&inside](bool (*of)(std::string_view)) {
            return std::count_if(inside.begin(), inside.end(), [of](const tal::fs::Entry& one) { return !folder_like(one) && of(one.where.name()); });
        };
        const bool films = counted(&video) > 0;
        const bool sounds = counted(&sound) > 0;
        const bool other = library_.holding == Holding::films ? sounds && !films : films && !sounds;

        if (!current(item, turn)) {
            --examining_;
            changed();

            co_return;
        }

        if (other) {
            Item& one = items_[item];

            one.kept = Kept::kind;
            one.chosen = false;
            one.files.clear();
            --examining_;
            changed();

            co_return;
        }
    }

    std::optional<Clash> clash = before.clash;

    if (clashing) {
        clash.reset();

        if (before.known.standing == Standing::moving && !before.known.target.empty()) {
            try {
                clash = co_await clash_of(files_, root_, before.entry, before.known, moving, now);
            } catch (const tal::Trouble&) {
            }
        }

        if (!current(item, turn)) {
            --examining_;
            changed();

            co_return;
        }

        Item& one = items_[item];

        one.clash = clash;

        if (clash && !before.touched) one.chosen = clash->settling != Settling::skip;

        changed();
    }

    std::optional<Release> release = clash ? std::optional<Release>{clash->coming} : before.release;

    if (!release && library_.holding == Holding::films) {
        std::optional<tal::Path> film;

        if (!before.foldered) {
            film = before.entry.where;
        } else {
            std::vector<tal::fs::Entry> inside;

            try {
                inside = co_await files_->list(before.entry.where);
            } catch (const tal::Trouble&) {
            }

            std::uint64_t largest = 0;

            for (const tal::fs::Entry& one : inside)
                if (!folder_like(one) && video(one.where.name()) && (!film || one.size > largest)) {
                    film = one.where;
                    largest = one.size;
                }
        }

        if (film) release = co_await release_of(files_, *film);
    }

    std::vector<Sifted> sifted;

    try {
        sifted = co_await sifted_of(files_, root_, library_, kind_, Arrival{before.entry, before.known, clash}, rules_, now);
    } catch (const tal::Trouble&) {
    }

    --examining_;

    if (current(item, turn)) {
        Item& one = items_[item];

        one.release = std::move(release);
        one.files = std::move(sifted);
    }

    changed();
}

// The steps that carry `arrivals`, the `many` items chosen, into the library, told for the queue
// (`ShelveAsked`); when they cannot be worked out, why (`IntakeStopped`).
tal::Task<void> Intake::shelved(std::vector<Arrival> arrivals, std::size_t many) {
    Operation::Shelving made;
    std::string trouble;

    try {
        made = co_await shelving_of(files_, root_, library_, kind_, std::move(arrivals), rules_, this_year(clock_), clock_);
    } catch (const tal::Trouble& one) {
        trouble = one.what();
    }

    if (!trouble.empty()) {
        IntakeStopped stopped{std::move(trouble)};

        bell_.ring(stopped);

        co_return;
    }

    ShelveAsked asked{kind_, files_, std::move(made), many};

    bell_.ring(asked);
}

// Tells `IntakeChanged`.
void Intake::changed() {
    IntakeChanged made;

    bell_.ring(made);
}

// How the comparison of a clash says the factors `merits`: "resolution, Polish subtitles".
std::string merits_said(const std::vector<Merit>& merits) {
    std::string made;

    for (const Merit one : merits) {
        std::string word;

        switch (one) {
            case Merit::resolution: word = said::incoming::resolution(); break;
            case Merit::hdr: word = said::incoming::hdr(); break;
            case Merit::depth: word = said::incoming::depth(); break;
            case Merit::codec: word = said::incoming::codec(); break;
            case Merit::bitrate: word = said::incoming::bitrate(); break;
            case Merit::polish_sound: word = said::incoming::polish_sound(); break;
            case Merit::polish_subtitles: word = said::incoming::polish_subtitles(); break;
            case Merit::sounds: word = said::incoming::sounds(); break;
        }

        made += (made.empty() ? "" : ", ") + word;
    }

    return made;
}

// What the comparison of `clash` found, in words: the same bytes, another version, what the one
// coming has better and worse, or that they are even.
std::string compared_said(const Clash& clash) {
    const Comparison& one = clash.comparison;

    if (one.same) return said::incoming::same();

    std::string made;

    if (one.version) made = said::incoming::version();

    if (!one.better.empty()) made += (made.empty() ? "" : " · ") + said::incoming::better(merits_said(one.better));

    if (!one.worse.empty()) made += (made.empty() ? "" : " · ") + said::incoming::worse(merits_said(one.worse));

    return made.empty() ? said::incoming::even() : made;
}

// How `how` settles a clash, in words, for a film or a `series`.
std::string settling_said(Settling how, bool series) {
    switch (how) {
        case Settling::replace: return series ? said::incoming::settle_replace_series() : said::incoming::settle_replace();
        case Settling::both: return series ? said::incoming::settle_add() : said::incoming::settle_both();
        case Settling::discard: return said::incoming::settle_discard();
        case Settling::skip: return said::incoming::settle_skip();
    }

    return {};
}

}
