#include "intake.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <utility>

#include "tal/pixels.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "albums.hpp"
#include "discid.hpp"
#include "hearing.hpp"
#include "evidence.hpp"
#include "info.hpp"
#include "item.hpp"
#include "books.hpp"
#include "comics.hpp"
#include "comicshelf.hpp"
#include "bookshelf.hpp"
#include "booktags.hpp"
#include "music.hpp"
#include "nfo.hpp"
#include "options.hpp"
#include "said.hpp"
#include "seeking.hpp"
#include "tidying.hpp"
#include "web.hpp"

// What comes into a library, as one window weighs it before anything moves: each entry recognized
// (the recognition of the library), compared with what is there already, judged file by file by
// the sieve, and either chosen to go in, left to be decided, or kept out with the reason why.
namespace twa {

namespace {

// Whether `one` is a folder or a link to one.
bool folder_like(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// The most albums offered an item, each picked by a digit.

// The most of a log or a cue sheet read for the table of contents of its disc.
constexpr std::uint64_t most_read_of_disc = std::uint64_t{1} << 20;

// How far the best result has to stand before the second to choose alone (W10f).
constexpr double alone_lead = 0.20;

}

// Whether the library holding `holding` recognizes `one`: a folder, or a film (of music, a sound;
// of books, a recording or an e-book; of comics, a comic).
bool recognizable_in(const tal::fs::Entry& one, Holding holding) {
    const std::string_view name = one.where.name();

    if (folder_like(one)) return true;

    switch (holding) {
        case Holding::music: return sound(name);
        case Holding::audiobooks: return spoken(name);
        case Holding::ebooks: return ebook(name);
        case Holding::comics: return comic(name);
        case Holding::films:
        case Holding::memories: break;
    }

    return video(name);
}

// The share of the best of `shares` (shares of certainty, in any order), in whole percent, when it
// chooses alone at `threshold` (percent; 0 is off): over the threshold, and `alone_lead` before the
// second; none otherwise.
std::optional<int> alone_at(std::vector<double> shares, int threshold) {
    if (threshold <= 0 || shares.empty()) return std::nullopt;

    std::sort(shares.begin(), shares.end(), std::greater<>{});

    const double best = shares.front();
    const double second = shares.size() > 1 ? shares[1] : 0.0;

    if (best * 100.0 <= threshold || best - second < alone_lead) return std::nullopt;

    return static_cast<int>(std::lround(best * 100.0));
}


// The entries `entries` copied or moved (`kind`) from the folder `from` into the library at `root`
// of `files` (holding as `library` says), weighed for the sieve `rules` and furnished as `furnish`
// says (of music and of books, from the sources `item_sources`), as `recognition`, started on them,
// recognizes them: an item for each, but for the files that go with a film among them by their
// names (its subtitles, its poster), which go in with it. What the library does not recognize is
// looked over at once (`look_over`); the rest as the recognition settles it (`take_recognized`).
// `clock` gives the year.
Intake::Intake(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Operation::Kind kind, tal::Path from, std::vector<tal::fs::Entry> entries, Vetting rules, Furnish furnish,
               std::shared_ptr<Recognition> recognition, std::vector<std::shared_ptr<Source>> item_sources, tal::Port<tal::Clock> clock)
    : files_(std::move(files)),
      root_(std::move(root)),
      library_(library),
      kind_(kind),
      from_(std::move(from)),
      rules_(vetting_of(std::move(rules), library.holding)),
      furnish_(furnish),
      recognition_(std::move(recognition)),
      item_sources_(std::move(item_sources)),
      clock_(std::move(clock)) {
    add_items(entries);

    if (recognition_ != nullptr) heard_ = recognition_->on<Recognizing>([this](Recognizing&) { take_recognized(); });

    take_recognized();
    works_.run(recall_decisions());
}

// The review of the library at `root` of `files` (holding as `library` says): every item of it,
// found folder by folder down from the root (`survey`), weighed as what comes in is, by the
// sieve `rules`, furnished as `furnish` says (films from the sources `films`, music and books from
// `item_sources`), and listed only when it is out of the rules in a way the library asks to report
// (`reports`). What it puts right is moved within the library. `clock` gives the year.
Intake::Intake(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Vetting rules, Furnish furnish, std::vector<std::shared_ptr<Source>> films,
               std::vector<std::shared_ptr<Source>> item_sources, tal::Port<tal::Clock> clock)
    : files_(std::move(files)),
      root_(std::move(root)),
      library_(library),
      kind_(Operation::Kind::move),
      from_(root_),
      rules_(vetting_of(std::move(rules), library.holding)),
      furnish_(furnish),
      reports_(library_.reports),
      reviewing_(true),
      surveying_(true),
      recognition_(std::make_shared<Recognition>(files_, root_, library_, clock)),
      item_sources_(std::move(item_sources)),
      clock_(std::move(clock)) {
    recognition_->set_gate(gate_);
    recognition_->set_checks_beneath(true);

    if (library_.holding == Holding::films) recognition_->consult(std::move(films));

    heard_ = recognition_->on<Recognizing>([this](Recognizing&) {
        if (!waiting_ || recognition_->running() || recognition_->asking()) return;

        tal::Pending<void> done = *waiting_;

        waiting_.reset();
        done.settle();
    });
    works_.run(recall_decisions());
    works_.run(survey());
}

// Items for `entries`: one for each, but for the files that go with a film among them by their
// names (its subtitles, its poster), which go with it. What the library does not recognize is
// looked over at once (`look_over`). The folders of twa itself (`named_as_den`), which nothing
// recognizes, are no items.
void Intake::add_items(const std::vector<tal::fs::Entry>& entries) {
    const std::size_t first = items_.size();
    std::set<std::string> going_with;

    for (const tal::fs::Entry& one : entries)
        if (!folder_like(one) && video(one.where.name()))
            for (const Companion& other : companions(one.where, entries, false))
                if (!other.where.same(one.where)) going_with.insert(other.where.text());

    for (const tal::fs::Entry& one : entries) {
        if (named_as_den(one)) continue;

        if (going_with.contains(one.where.text()) && !recognizable_in(one, library_.holding)) continue;

        Item made;

        made.name = std::string{one.where.name()};
        made.entry = one;
        made.foldered = folder_like(one);
        items_.push_back(std::move(made));
    }

    for (std::size_t at = first; at < items_.size(); ++at)
        if (!recognizable_in(items_[at].entry, library_.holding)) examine(at);
}

// The review going down the library folder by folder from its root, each folder waiting at the gate
// first (`gate`), what the queue works on left out (`set_occupied`): the items of each recognized
// from the disk (`await_recognition`), the sources not asked yet, so that the disk never waits for
// the network; each folder that only holds others (`container_of`) gone into in turn, the rest
// weighed (`take_recognized`); the folder looked at and the folders known so far are counted. Then
// the sources (of a library of films, held meanwhile): asked of the folder read last, then of every
// other folder with an item the disk does not settle, read again from what was seen of the disk.
tal::Task<void> Intake::survey() {
    struct Read {
        tal::Path folder;
        std::vector<tal::fs::Entry> entries;
        bool askable = false;
    };

    std::vector<tal::Path> folders{root_};
    std::vector<Read> read;
    const bool asking = recognition_->inquiry() != nullptr;

    if (asking) recognition_->hold_sources(true);

    for (std::size_t at = 0; at < folders.size(); ++at) {
        co_await gate_->pass();

        folders_seen_ = at + 1;
        folders_known_ = folders.size();
        tell_changed();

        const tal::Path folder = folders[at];
        std::vector<tal::fs::Entry> entries;

        try {
            entries = co_await files_->list(folder);
        } catch (const tal::Trouble&) {
        }

        std::erase_if(entries, [this](const tal::fs::Entry& one) { return named_as_den(one) || occupied(one.where); });

        const std::size_t first = items_.size();

        add_items(entries);
        recognition_->start(folder, entries);
        co_await await_recognition();

        for (std::size_t item = first; item < items_.size(); ++item) {
            const std::optional<tal::Path> inside = co_await container_of(item);

            if (!inside) continue;

            items_[item].container = true;
            folders.push_back(*inside);
            folders_known_ = folders.size();
        }

        take_recognized();

        const bool askable = std::any_of(items_.begin() + static_cast<std::ptrdiff_t>(first), items_.end(), [this](const Item& one) {
            const Recognized* said = recognition_->of(one.name);

            return !one.container && said != nullptr && said->askable();
        });

        read.push_back(Read{folder, std::move(entries), askable});
    }

    if (asking) {
        recognition_->hold_sources(false);
        co_await await_recognition();
        take_recognized();

        for (const Read& one : read) {
            if (!one.askable || one.folder.same(recognition_->folder())) continue;

            co_await gate_->pass();

            recognition_->start(one.folder, one.entries);
            co_await await_recognition();
            take_recognized();
        }
    }

    surveying_ = false;
    note_same_books();
    tell_changed();
}

// Waits until the recognition has settled the folder it was started on, asking the sources too.
tal::Task<void> Intake::await_recognition() {
    if (!recognition_->running() && !recognition_->asking()) co_return;

    tal::Pending<void> done;

    waiting_ = done;
    co_await done.task();
}

// The folder the item `item` of the folder last recognized stands for when it only holds others: of
// music, the folder of an artist (its albums under it); of films, a folder the library does not
// recognize (so with no film of its own) with folders in it. None for any other.
tal::Task<std::optional<tal::Path>> Intake::container_of(std::size_t item) const {
    const tal::fs::Entry entry = items_[item].entry;
    const Recognized* said = recognition_->of(items_[item].name);

    if (!folder_like(entry) || said == nullptr) co_return std::nullopt;

    if (library_.holding == Holding::music || library_.holding == Holding::comics || of_books(library_.holding)) co_return said->albums > 0 ? std::optional<tal::Path>{entry.where} : std::nullopt;

    if (said->standing != Standing::unknown) co_return std::nullopt;

    std::vector<tal::fs::Entry> inside;

    try {
        inside = co_await files_->list(entry.where);
    } catch (const tal::Trouble&) {
    }

    const bool folders = std::any_of(inside.begin(), inside.end(), [](const tal::fs::Entry& one) { return folder_like(one); });

    co_return folders ? std::optional<tal::Path>{entry.where} : std::nullopt;
}

// Where the item `item` stands in the window: kept out, to be decided (unrecognized, or the
// sources unsure), meeting what is there, or coming in. Under review, one in the rules (or a folder
// that only holds others) is not shown: fine; one out of them is to be put right, kept out or not,
// or meets another.
Bound Intake::bound(std::size_t item) const {
    const Item& one = items_.at(item);

    if (reviewing_) {
        if (one.container || (one.kept == Kept::none && one.found.standing == Standing::waiting)) return Bound::fine;

        if (one.kept != Kept::none) return one.flaws.empty() ? Bound::fine : Bound::coming;

        if (one.undecided || twin(item)) return Bound::deciding;

        if (one.flaws.empty()) return Bound::fine;

        return one.clash ? Bound::clash : Bound::coming;
    }

    if (one.container) return Bound::fine;

    if (one.kept != Kept::none) return Bound::out;

    if (one.undecided || one.found.standing == Standing::waiting || twin(item)) return Bound::deciding;

    return one.clash ? Bound::clash : Bound::coming;
}

// Whether the entries are still recognized (under review, still found), or still weighed one by
// one, or the sources still asked of albums and books.
bool Intake::recognizing() const { return surveying_ || examining_ > 0 || inquiring_ > 0 || (recognition_ != nullptr && (recognition_->running() || recognition_->asking())); }

// Whether the item `item` waits to be known: read from the disk still, or to be asked of the
// sources while they are asked, or its album, book or comics asked of them.
bool Intake::waiting(std::size_t item) const {
    if (item >= items_.size() || items_[item].kept != Kept::none) return false;

    const Item& one = items_[item];

    return one.found.standing == Standing::waiting || (recognition_ != nullptr && recognition_->asking() && one.found.askable()) || (one.album && !one.album->done) || (one.book && !one.book->done && !one.book->behind) || (one.comic && !one.comic->done);
}

// The item `item` under review going whole into the library's trash as it is put right (`on`), or
// not; it goes in place of what it would be put right by.
void Intake::remove(std::size_t item, bool on) {
    if (!reviewing_ || item >= items_.size() || items_[item].removed == on) return;

    items_[item].removed = on;
    tell_changed();
}

// The tracks `places` (under the root) of the album `item` under review marked to go into the
// library's trash as another album's doubles (`on`), or not: it goes to be put right while any is
// marked, and is chosen again as it was once none is.
void Intake::mark_doubles(std::size_t item, const std::vector<std::string>& places, bool on) {
    if (!reviewing_ || running_ || item >= items_.size() || items_[item].kept != Kept::none) return;

    Item& one = items_[item];

    if (one.doubled.empty() && on) one.chosen_before = one.chosen;

    for (const std::string& place : places) {
        const auto found = std::find(one.doubled.begin(), one.doubled.end(), place);

        if (on && found == one.doubled.end()) one.doubled.push_back(place);
        else if (!on && found != one.doubled.end()) one.doubled.erase(found);
    }

    if (!one.doubled.empty()) one.chosen = true;
    else if (one.chosen_before) one.chosen = *one.chosen_before;

    if (one.doubled.empty()) one.chosen_before.reset();

    tell_changed();
}

// How many items under review go whole into the library's trash (`remove`), not those thrown out
// already (`throw_out`).
std::size_t Intake::removed() const {
    return static_cast<std::size_t>(std::count_if(items_.begin(), items_.end(), [](const Item& one) { return one.removed && !one.thrown; }));
}

// Whether the item `item` can be thrown out into the library's trash at once (`throw_out`): it is
// under review, before the review carries in, not thrown out yet, and the queue does not work on it
// (`set_occupied`).
bool Intake::throwable(std::size_t item) const { return reviewing_ && !running_ && item < items_.size() && !items_[item].thrown && !occupied(items_[item].entry.where); }

// The entries the queue works on now, `taken`: the review lists none of them nor what is in them,
// and none can be thrown out (`throwable`).
void Intake::set_occupied(std::vector<Occupied> taken) { occupied_ = std::move(taken); }

// Whether the queue works on `one`, on something in it, or on what holds it (`set_occupied`).
bool Intake::occupied(const tal::Path& one) const {
    return std::any_of(occupied_.begin(), occupied_.end(), [&one](const Occupied& taken) { return taken.where.within(one) || one.within(taken.where); });
}

// Del on the item `item` under review, or its row dropped on the bin: it goes off the review at
// once and into the library's trash by an operation of its own, `named` as the window names it
// (`shelve_thrown`), the review going on; nothing when it cannot (`throwable`).
void Intake::throw_out(std::size_t item, std::string named) {
    if (!throwable(item)) return;

    items_[item].thrown = true;
    tell_changed();
    works_.run(shelve_thrown(item, std::move(named)));
}

// How many items go in (an item kept out is never chosen, one thrown out goes no more).
std::size_t Intake::chosen() const {
    return static_cast<std::size_t>(std::count_if(items_.begin(), items_.end(), [](const Item& one) { return one.chosen && !one.thrown; }));
}

// How many files the sieve leaves where they were as junk: of the items that go in, and the items
// kept out as junk or as files on their own.
std::size_t Intake::junk() const {
    std::size_t made = 0;

    for (const Item& one : items_) {
        if (one.thrown) continue;

        if (one.kept == Kept::junk || one.kept == Kept::loose) ++made;

        if (one.kept == Kept::none && one.chosen) made += static_cast<std::size_t>(std::count_if(one.files.begin(), one.files.end(), [](const Sifted& file) { return file.said.lot == Lot::junk; }));
    }

    return made;
}

// How many files are blocked, of all the items.
std::size_t Intake::blocked() const {
    std::size_t made = 0;

    for (const Item& one : items_)
        if (!one.thrown) made += static_cast<std::size_t>(std::count_if(one.files.begin(), one.files.end(), [](const Sifted& file) { return file.said.lot == Lot::blocked; }));

    return made;
}

// Whether what the sieve keeps out of `one` goes into the library's trash: it is moved in (not
// under review), chosen, and neither skipped nor thrown away.
bool Intake::discarding(const Item& one) const {
    const bool settled_out = one.clash && (one.clash->settling == Settling::skip || one.clash->settling == Settling::discard);

    return kind_ == Operation::Kind::move && !reviewing_ && one.kept == Kept::none && one.chosen && !settled_out;
}

// How many files the sieve keeps out of the items moved in, which go into the library's trash
// (`discarding`).
std::size_t Intake::discarded() const {
    std::size_t made = 0;

    for (const Item& one : items_)
        if (discarding(one)) made += static_cast<std::size_t>(std::count_if(one.files.begin(), one.files.end(), [](const Sifted& file) { return file.said.lot != Lot::kept; }));

    return made;
}

// How many items stay where they were: kept out by the sieve, not chosen, or skipped at a clash.
std::size_t Intake::left() const {
    return static_cast<std::size_t>(std::count_if(items_.begin(), items_.end(), [](const Item& one) { return !one.thrown && !one.container && (!one.chosen || (one.clash && one.clash->settling == Settling::skip)); }));
}

// How many files are added to the items that go in (`Item::adds`), each place once: the episodes
// of one series coming in apart all add the series' own poster, background and description, which
// go in once.
std::size_t Intake::added() const {
    std::set<std::string> places;

    for (const Item& one : items_)
        if (one.chosen && !one.thrown)
            for (const Furnishing& add : one.adds) places.insert(add.to.text());

    return places.size();
}

// How much junk the review puts into the library's trash: the files the sieve keeps out of the
// items chosen (an item kept out as junk or blocked is its one file) and the folders in them that
// go whole (`Nested::aside`, each one thing with what it holds), when junk is reported; and the
// tracks of albums that go as their twins are settled (`tracks_aside`).
std::size_t Intake::trashed() const {
    std::size_t made = 0;

    for (const Item& one : items_) {
        if (!one.chosen || one.thrown || !reports_.junk) continue;

        const auto apart = [&one](const Sifted& file) {
            return file.said.lot != Lot::kept && std::none_of(one.nested.aside.begin(), one.nested.aside.end(), [&file](const tal::Path& folder) { return file.from.within(folder); });
        };

        made += static_cast<std::size_t>(std::count_if(one.files.begin(), one.files.end(), apart)) + one.nested.aside.size();
    }

    for (const Item& one : items_)
        if (one.chosen && !one.thrown) made += tracks_aside(one).size();

    return made;
}

// The files of the album `one` under review (under the root) that go into the library's trash: the
// tracks marked as another album's doubles (`mark_doubles`), and as its twins are settled
// (`Item::twinning`) the worse of each (discard), the better (replace), none (both, skip); not its
// twins when they are not reported.
std::vector<std::string> Intake::tracks_aside(const Item& one) const {
    std::vector<std::string> made = one.doubled;

    if (!reviewing_ || !reports_.albums || library_.holding != Holding::music) return made;

    for (const TrackTwin& twin : one.known.order.twins) {
        if (one.twinning == Settling::discard) made.push_back(twin.worse);
        else if (one.twinning == Settling::replace) made.push_back(twin.better);
    }

    return made;
}

// How many items the review found so far, the folders that only hold others and the items thrown
// out left out.
std::size_t Intake::reviewed() const {
    return static_cast<std::size_t>(std::count_if(items_.begin(), items_.end(), [](const Item& one) { return !one.container && !one.thrown; }));
}

// How many items the review found out of the rules (`bound`), not those thrown out.
std::size_t Intake::deviating() const {
    std::size_t made = 0;

    for (std::size_t at = 0; at < items_.size(); ++at)
        if (!items_[at].thrown && bound(at) != Bound::fine) ++made;

    return made;
}

// The candidates of the sources the item `item` is offered, the most certain first (`ranked`), each
// picked by its place; none when the sources gave none.
std::vector<std::size_t> Intake::offered(std::size_t item) const {
    const Item& one = items_.at(item);

    return one.found.consulted ? ranked(*one.found.consulted) : std::vector<std::size_t>{};
}

// Space on the item `item`: it goes in or not; one kept out stays out (but junk under review, which
// goes into the trash or not). One that meets what is there and was to be skipped goes in as the
// comparison proposes, or as both when that is to skip. A folder of scans waits for its name.
void Intake::toggle(std::size_t item) {
    if (running_ || item >= items_.size() || (items_[item].kept != Kept::none && items_[item].flaws.empty())) return;

    Item& one = items_[item];

    if (unnamed_scans(one.known) && !one.chosen) return;

    one.chosen = !one.chosen;
    one.touched = true;
    one.automatic = false;
    one.toggled = true;

    if (one.chosen && one.clash && one.clash->settling == Settling::skip) {
        one.clash->settling = one.clash->comparison.proposed == Settling::skip ? Settling::both : one.clash->comparison.proposed;
        examine(item, false);
    }

    tell_changed();
}

// How the item `item` that meets what is there is to be settled: it goes in unless skipped, and its
// files are judged anew for where they go. Under review, an album with a track in two formats
// (`Flaw::twin`) and nothing to meet settles its twins so (`tracks_aside`): the worse into the
// library's trash (discard, as proposed), the better there (replace), both kept or left (both,
// skip); it goes to be put right when that leaves something to do.
void Intake::settle(std::size_t item, Settling how) {
    if (running_ || item >= items_.size() || items_[item].kept != Kept::none) return;

    Item& one = items_[item];

    if (!one.clash) {
        if (std::find(one.flaws.begin(), one.flaws.end(), Flaw::twin) == one.flaws.end() || one.twinning == how) return;

        one.twinning = how;
        one.touched = false;
        note_flaws(item);
        one.touched = true;
        one.automatic = false;
        tell_changed();

        return;
    }

    if (one.clash->settling == how) return;

    one.clash->settling = how;
    one.chosen = how != Settling::skip;
    one.touched = true;
    one.automatic = false;
    examine(item, false);
    tell_changed();
}

// The candidate at `place` of those offered the item `item` (`offered`), picked by hand: the item
// named by it (`settled`) goes in, decided, and is compared anew with what is there; nothing for a
// place there is not, or a candidate that leaves it unnamed.
void Intake::pick(std::size_t item, std::size_t place) {
    if (running_ || item >= items_.size() || items_[item].kept != Kept::none) return;

    const std::vector<std::size_t> order = offered(item);

    if (place >= order.size()) return;

    Item& one = items_[item];
    Recognized made = settled(one.found, chosen_of(*one.found.consulted, order[place]), library_.server, library_.titling);

    if (made.standing != Standing::moving && made.standing != Standing::placed) return;

    const Candidate& candidate = one.found.consulted->candidates[order[place]];

    one.decided = Decision{candidate.source, candidate.id, {}, false, {}};
    one.remembered = false;
    one.known = std::move(made);
    one.picked = order[place];
    one.alone.reset();
    one.manual = false;
    one.undecided = false;
    one.chosen = one.known.standing == Standing::moving;
    one.touched = true;
    one.automatic = false;
    one.clash.reset();
    examine(item);
    tell_changed();
}

// The title and year `given` for the item `item`, typed by hand (`retitled`), or chosen of a search
// of the sources when not `by_hand`: it goes in under that name, decided, compared anew with what
// is there. False when the name says too little (a film without a year), the item as it was.
bool Intake::name(std::size_t item, const std::string& given, bool by_hand) {
    if (running_ || item >= items_.size() || items_[item].kept != Kept::none) return false;

    Item& one = items_[item];
    const int now = this_year(clock_);
    const SeriesFolders series = recognition_->series() != nullptr ? *recognition_->series() : SeriesFolders{};
    std::optional<Recognized> made = library_.holding == Holding::comics ? comics_retitled(one.known, series, given, now) : retitled(root_, library_, one.entry.where, one.foldered, one.known, given, now);

    if (!made) return false;

    // An author who has a folder in the library goes into it, however his name is typed.
    if (made->book) made = book_renamed(std::move(*made), library_, book_of(*made), recognition_->authors());

    one.known = std::move(*made);
    one.picked.reset();
    one.alone.reset();
    one.decided = Decision{{}, {}, given, by_hand, {}};
    one.remembered = false;
    one.manual = by_hand;
    one.undecided = false;
    one.chosen = one.known.standing == Standing::moving;
    one.touched = true;
    one.automatic = false;
    one.toggled = false;

    if (one.album) one.album->release.reset();

    if (one.book) one.book->edition.reset();

    if (one.comic) one.comic->edition.reset();

    one.clash.reset();
    examine(item);
    tell_changed();

    return true;
}

// The item `item` back to what was found of it, undecided and not chosen, as if nothing had named
// it since: an episode whose number was given and is taken back.
void Intake::restore(std::size_t item) {
    if (running_ || item >= items_.size() || items_[item].kept != Kept::none) return;

    Item& one = items_[item];

    one.known = one.found;
    one.picked.reset();
    one.decided.reset();
    one.remembered = false;
    one.manual = false;
    one.undecided = true;
    one.chosen = false;
    one.touched = true;
    one.automatic = false;
    one.toggled = false;
    one.clash.reset();
    examine(item);
    tell_changed();
}

// The item `item` named as the search of the sources chose (`made`): it goes where that puts it,
// compared anew with what is there, decided now by the person. Nothing for a choice that puts it
// nowhere.
void Intake::identify(std::size_t item, Recognized made) {
    if (running_ || item >= items_.size() || items_[item].kept != Kept::none || (made.standing != Standing::moving && made.standing != Standing::placed)) return;

    Item& one = items_[item];

    one.decided = Decision{{}, {}, made.name.title + (made.name.year ? " (" + std::to_string(*made.name.year) + ")" : std::string{}), false, {}};
    one.remembered = false;
    one.known = std::move(made);
    one.picked.reset();
    one.alone.reset();
    one.manual = false;
    one.undecided = false;
    one.chosen = one.known.standing == Standing::moving;
    one.touched = true;
    one.automatic = false;
    one.toggled = false;
    one.clash.reset();
    examine(item);
    tell_changed();
}

// The items of this coming in that are episodes of the series the item `item` is one of without
// both their season and their number in their names: not kept out, of the same title as the disk
// gave it (case aside), not named since, in the order people sort their names; `item` among them
// when it is one. None for an item that is not such an episode.
std::vector<std::size_t> Intake::unnumbered(std::size_t item) const {
    std::vector<std::size_t> made;

    if (item >= items_.size()) return made;

    const auto open = [](const Item& one) { return one.kept == Kept::none && one.found.name.serial() && !one.found.name.numbered() && !one.known.name.numbered(); };

    if (!open(items_[item])) return made;

    const std::string title = tal::text::folded(items_[item].found.name.title);

    for (std::size_t at = 0; at < items_.size(); ++at)
        if (open(items_[at]) && tal::text::folded(items_[at].found.name.title) == title) made.push_back(at);

    const tal::text::Collation collation;

    std::stable_sort(made.begin(), made.end(), [this, &collation](std::size_t one, std::size_t other) {
        return collation.compare(items_[one].entry.where.stem(), items_[other].entry.where.stem()) == std::strong_ordering::less;
    });

    return made;
}

namespace {

// Whether `one` goes somewhere in the library: an item not kept out, moving to its target.
bool going(const Intake::Item& one) { return one.kept == Kept::none && one.known.standing == Standing::moving && !one.known.target.empty(); }

}

// The first other item of this coming in that would go where the item `item` goes (case aside),
// or none: neither goes in while the other is there. None for an item kept out or going nowhere.
// As the items stood when last told (`untwin`).
std::optional<std::size_t> Intake::twin(std::size_t item) const {
    if (item >= items_.size() || !going(items_[item])) return std::nullopt;

    const auto found = targets_.find(folded_target(item));

    if (found == targets_.end() || std::find(found->second.begin(), found->second.end(), item) == found->second.end()) return std::nullopt;

    for (const std::size_t other : found->second)
        if (other != item) return other;

    return std::nullopt;
}

// Gathers the items by where they go (`twin`); those going where another goes are not chosen,
// whoever chose them.
void Intake::untwin() {
    targets_.clear();

    for (std::size_t at = 0; at < items_.size(); ++at)
        if (going(items_[at])) targets_[folded_target(at)].push_back(at);

    for (const auto& [target, all] : targets_)
        if (all.size() > 1)
            for (const std::size_t one : all) items_[one].chosen = false;
}

// Where the item `item` goes, case aside (`tal::text::folded`), folded anew only when its target
// changed since it was last folded: `untwin` runs at every change of the intake, over all its
// items.
const std::string& Intake::folded_target(std::size_t item) const {
    if (folded_targets_.size() < items_.size()) folded_targets_.resize(items_.size());

    std::pair<std::string, std::string>& kept = folded_targets_[item];
    const std::string& target = items_[item].known.target;

    if (kept.first != target) kept = {target, tal::text::folded(target)};

    return kept.second;
}

// The release `release` chosen in the pane of the item `item` of music: weighed with the others the
// sources gave it (so its evidence shows), and it names the album and its tracks (`apply_release`),
// decided now by the person. Before the sources answered it waits for them. Empty when it was
// taken; else why it cannot be: it has no tracks to pair, or the item has none.
std::string Intake::choose_release(std::size_t item, AlbumRelease release) {
    if (running_ || item >= items_.size() || items_[item].kept != Kept::none) return {};

    if (release.tracks.empty()) return said::intake::release_trackless();

    Item& one = items_[item];

    if (!one.album || !one.album->done) {
        if (!one.album) {
            one.album.emplace();
            ++inquiring_;
            works_.run(inquire_album(item));
        }

        one.album->wanted = std::move(release);
        one.touched = true;
        one.automatic = false;
        tell_changed();

        return {};
    }

    AlbumInquired& album = *one.album;
    const auto found = std::find_if(album.releases.begin(), album.releases.end(), [&release](const AlbumRelease& other) { return other.id == release.id && other.source == release.source; });
    const auto at = static_cast<std::size_t>(found - album.releases.begin());

    if (found == album.releases.end()) {
        album.releases.push_back(std::move(release));
        album.judged = albums_judged(album.clues, album.releases);
    }

    if (!apply_release(item, at)) return said::intake::release_unpaired();

    items_[item].undecided = false;
    items_[item].alone.reset();
    items_[item].decided = Decision{{}, {}, {}, false, album.releases[at].id};
    items_[item].remembered = false;
    tell_changed();

    return {};
}

// The inquiry of the sources the items are asked of (of music, of books), made once.
std::shared_ptr<Inquiry> Intake::item_inquiry() {
    if (item_inquiry_ == nullptr) item_inquiry_ = std::make_shared<Inquiry>(files_, root_, item_sources_);

    return item_inquiry_;
}

// The release `release` of those of the item `item` names it: its tracks retagged by the release
// (`retagged`: the album, its artist, the year its group first came out, each track's title and
// number) and placed as the layout wants them (`album_named`), the folder with them. It goes in
// when it moves, compared anew with what is there; or, in its place, when the release gives it
// something to add (`weigh`). False, nothing changed, for a release without tracks or an item
// without them.
bool Intake::apply_release(std::size_t item, std::size_t release) {
    Item& one = items_[item];

    if (!one.album || release >= one.album->releases.size()) return false;

    AlbumInquired& album = *one.album;
    const AlbumRelease& chosen = album.releases[release];

    if (chosen.tracks.empty() || album.clues.tracks.empty()) return false;

    Recognized made = album_named(root_, one.entry.where, retagged(album.clues.tracks, chosen), album.rest, this_year(clock_));

    if (made.standing == Standing::unknown) return false;

    made.known = {Identity{"musicbrainz", chosen.id}};

    if (!chosen.group_id.empty()) made.known.push_back(Identity{"musicbrainz-group", chosen.group_id});

    album.release = release;
    one.known = std::move(made);
    one.picked.reset();
    one.manual = false;
    one.chosen = one.known.standing == Standing::moving;
    one.touched = true;
    one.automatic = false;
    one.toggled = false;
    one.clash.reset();
    examine(item);

    return true;
}

// The item after `after` still to be decided and not yet named by hand, by a digit or by a search
// (`bound`, `touched`), from the start again; none when no other one is.
std::optional<std::size_t> Intake::next_open(std::size_t after) const {
    for (std::size_t step = 1; step < items_.size(); ++step) {
        const std::size_t at = (after + step) % items_.size();

        if (!items_[at].thrown && bound(at) == Bound::deciding && !items_[at].touched) return at;
    }

    return std::nullopt;
}

// "Carry in": once all is weighed, the steps that carry the chosen items in (`shelving_of`, through
// the sieve) are told for the queue (`shelve`), the tracks of an album that go as its twins are
// settled put aside and not placed, and, when the library corrects tags (`Library::retag`), an
// album's tags written from its release (chosen, or found to furnish it), a book's from its name
// (`tags_changed`) and what the files of comics say (`Item::describing`); nothing while weighing,
// with nothing chosen, or a second time.
void Intake::run() {
    if (running_ || recognizing() || chosen() + removed() == 0) return;

    std::vector<Arrival> arrivals;

    note_decisions();

    for (const Item& one : items_) {
        if (one.thrown) continue;

        if (one.removed) {
            Arrival made{one.entry, one.known};

            made.reviewed = true;
            made.removed = true;
            arrivals.push_back(std::move(made));

            continue;
        }

        if (!one.chosen) continue;

        Arrival made{one.entry, one.known, one.clash, one.adds, reviewing_, one.kept == Kept::junk || one.kept == Kept::blocked};

        made.leaving = one.leaving;

        if (library_.retag && library_.holding == Holding::music && one.kept == Kept::none) made.retag = one.album && one.album->release ? one.album->releases[*one.album->release] : one.tagging;

        if (tags_changed(one).files > 0) made.tagging = book_of(one.known);

        made.describing = one.describing.says;

        for (const std::string& file : tracks_aside(one)) {
            made.aside.push_back(joined_under(root_, file));
            std::erase_if(made.known.inside, [&file](const std::pair<std::string, std::string>& pair) { return pair.first == file; });
        }

        arrivals.push_back(std::move(made));
    }

    running_ = true;
    works_.run(shelve(std::move(arrivals), chosen() + removed()));
}

// The items as the recognition has them now: one recognized for the first time, or anew while
// nobody touched it, takes what it says. One the sources are unsure of goes in under the candidate
// they give most, to be decided, unless it chooses alone: over the library's threshold
// (`Library::choosing`) and well before the second (`alone_at`); one unrecognized waits for a
// title, not chosen. Then each is weighed (`examine`). Under review, only the items of the folder
// the recognition holds, a folder that holds others passed over; one out of place stays where it
// is when that is not reported. Comics coming in are taken at once, by their series
// (`take_comics`).
void Intake::take_recognized() {
    if (recognition_ == nullptr || running_) return;

    if (library_.holding == Holding::comics && !reviewing_) {
        take_comics();
        tell_changed();

        return;
    }

    for (std::size_t at = 0; at < items_.size(); ++at) {
        Item& one = items_[at];

        if (!recognizable_in(one.entry, library_.holding) || one.touched || one.kept != Kept::none || one.container) continue;

        if (reviewing_ && !one.entry.where.parent().same(recognition_->folder())) continue;

        const Recognized* said = recognition_->of(one.name);

        if (said == nullptr || said->standing == Standing::waiting || (one.examined && *said == one.found)) continue;

        one.found = *said;
        one.known = *said;
        one.picked.reset();
        one.alone.reset();
        one.clash.reset();
        one.examined = true;
        one.undecided = said->standing == Standing::deciding || said->standing == Standing::unknown;
        one.chosen = said->standing == Standing::moving && said->misdescribed.empty();

        if (reviewing_ && !reports_.misplaced && said->standing == Standing::moving && !said->now.empty()) {
            one.known.target = said->now;
            one.known.standing = Standing::placed;
            one.chosen = false;
        }

        if (said->standing == Standing::deciding && said->consulted) {
            const std::vector<std::size_t> order = offered(at);

            if (!order.empty()) {
                Recognized made = settled(one.found, chosen_of(*one.found.consulted, order.front()), library_.server, library_.titling);

                if (made.standing == Standing::moving || made.standing == Standing::placed) {
                    one.known = std::move(made);
                    one.picked = order.front();
                    one.chosen = one.known.standing == Standing::moving && one.known.misdescribed.empty();
                    one.alone = alone_at(said->consulted->judged.certainties, library_.choosing);

                    if (one.alone) one.undecided = false;
                }
            }
        }

        examine(at);

        if (library_.holding == Holding::music && !item_sources_.empty() && one.foldered && !one.album && one.found.albums == 0 && (!reviewing_ || one.undecided)) {
            one.album.emplace();
            ++inquiring_;
            works_.run(inquire_album(at));
        }

        if (library_.holding == Holding::comics) ask_comic(at);

        if (const Asks asks = of_books(library_.holding) ? asks_book(one) : Asks::none; asks != Asks::none) {
            one.book.emplace();
            one.book->behind = asks == Asks::behind;
            ++(one.book->behind ? checking_ : inquiring_);
            works_.run(inquire_book(at));
        }
    }

    join_twins();
    tell_changed();
}

// Under review of a library of films, when out of place is reported: each folder of a series that
// another is too (`series_twins`) joins it (`twin_joined`), as it was recognized and while nobody
// touched it, and is weighed anew; one no longer a twin goes back to what it was recognized as.
void Intake::join_twins() {
    if (!reviewing_ || !reports_.misplaced || library_.holding != Holding::films) return;

    std::vector<std::size_t> places;
    std::vector<Recognized> found;

    for (std::size_t at = 0; at < items_.size(); ++at) {
        const Item& one = items_[at];

        if (one.examined && !one.touched && one.kept == Kept::none && !one.container) {
            places.push_back(at);
            found.push_back(one.found);
        }
    }

    const std::vector<std::optional<std::size_t>> joined = series_twins(found);

    for (std::size_t at = 0; at < places.size(); ++at) {
        Item& one = items_[places[at]];
        const Recognized wanted = joined[at] ? twin_joined(one.found, found[*joined[at]], library_.server) : one.found;

        if (one.known == wanted || (one.known != one.found && !one.joined)) continue;

        one.known = wanted;
        one.joined = joined[at].has_value();
        one.clash.reset();
        one.chosen = one.known.standing == Standing::moving && one.known.misdescribed.empty();
        examine(places[at]);
    }
}

namespace {

// Fills `clues` of the album `before` from the tracks in them: its artist (when a track credits
// one), album, year and marks of its edition, its discs, the barcode and the catalogue number of
// the tags (the first track that has one; the catalogue number else of the name of the folder,
// W10b). What to ask the sources of it: the titles of its tracks, the releases its tags name, the
// barcode and the catalogue number.
AlbumAsked fill_clues(AlbumClues& clues, const Intake::Item& before) {
    AlbumAsked asked;

    clues.artist = std::any_of(clues.tracks.begin(), clues.tracks.end(), [](const Track& one) { return !one.credited().empty(); }) ? before.found.artist : std::string{};
    clues.album = before.found.name.title;
    clues.year = before.found.name.year;
    clues.marks = edition_marks(std::string{before.entry.where.name()} + " " + before.found.name.title);

    for (const Track& one : clues.tracks) {
        clues.discs = std::max({clues.discs, one.discs.value_or(0), one.disc.value_or(0)});

        if (!one.title.empty()) asked.titles.push_back(one.title);

        if (!one.release_id.empty() && std::find(asked.releases.begin(), asked.releases.end(), one.release_id) == asked.releases.end()) asked.releases.push_back(one.release_id);
    }

    for (const Track& one : clues.tracks) {
        if (clues.barcode.empty()) clues.barcode = one.barcode;

        if (clues.catalog.empty()) clues.catalog = one.catalog;
    }

    if (clues.catalog.empty()) clues.catalog = catalog_named(before.entry.where.name());

    asked.barcode = clues.barcode;
    asked.catalog = clues.catalog;

    return asked;
}

}

// Adds to `clues` and `asked` the numbers of MusicBrainz of album.nfo among `rest` (W10b): its
// release, asked first, and its group of releases.
tal::Task<void> Intake::add_described(const std::vector<tal::fs::Entry>& rest, AlbumClues& clues, AlbumAsked& asked) {
    const auto described = std::find_if(rest.begin(), rest.end(), [](const tal::fs::Entry& one) { return tal::text::lowered(std::string{one.where.name()}) == "album.nfo"; });

    if (described == rest.end()) co_return;

    std::optional<tal::Bytes> bytes;

    try {
        bytes = co_await files_->read(described->where);
    } catch (const tal::Trouble&) {
    }

    const std::optional<Nfo> nfo = bytes ? Nfo::read(tal::text::of(*bytes)) : std::nullopt;

    if (!nfo || nfo->kind() != NfoKind::album) co_return;

    if (std::string id = tal::text::lowered(nfo->value("musicbrainzalbumid")); !id.empty()) {
        clues.described.insert(id);

        if (std::find(asked.releases.begin(), asked.releases.end(), id) == asked.releases.end()) asked.releases.insert(asked.releases.begin(), std::move(id));
    }

    if (std::string id = tal::text::lowered(nfo->value("musicbrainzreleasegroupid")); !id.empty()) {
        clues.described.insert(id);
        asked.groups.push_back(std::move(id));
    }
}

// Adds to `made` the disc ID of an album of one disc (`disc_read`) and to its clues and `asked`
// the releases `inquiry` names for it; the trouble of the source is kept to say.
tal::Task<void> Intake::add_disc(AlbumInquired& made, AlbumAsked& asked, std::shared_ptr<Inquiry> inquiry) {
    AlbumClues& clues = made.clues;

    made.disc = co_await disc_read(made.rest, clues.tracks.size() == 1 ? clues.tracks.front().length : std::nullopt);

    if (made.disc.empty()) co_return;

    try {
        for (const AlbumRelease& one : co_await inquiry->releases(AlbumAsked{{}, {}, {}, made.disc, {}})) {
            clues.read.insert(one.id);

            if (std::find(asked.releases.begin(), asked.releases.end(), one.id) == asked.releases.end()) asked.releases.push_back(one.id);
        }
    } catch (const tal::Trouble& why) {
        made.why = why.what();
    }
}

// Adds to the clues of `made` and to `asked` what AcoustID hears of a few tracks of an album
// (`listened`), when it is on and fpcalc is beside the program: the tracks heard and printed, the
// releases heard; the trouble of hearing is kept to say, unless no key was given.
tal::Task<void> Intake::add_heard(AlbumInquired& made, AlbumAsked& asked) {
    AlbumClues& clues = made.clues;
    const auto hearing = std::find_if(item_sources_.begin(), item_sources_.end(), [](const std::shared_ptr<Source>& one) { return one->id() == "acoustid"; });

    if (hearing == item_sources_.end() || !co_await fpcalc_present()) co_return;

    const Listened heard = co_await listened(clues.tracks, **hearing, fpcalc_path());

    clues.heard = heard.heard;
    clues.printed = heard.printed;

    if (heard.printed == 0 && !heard.why.empty() && !heard.keyless) made.why = heard.why;

    for (const std::string& id : heard.releases)
        if (std::find(asked.releases.begin(), asked.releases.end(), id) == asked.releases.end()) asked.releases.push_back(id);
}

// The item `item` takes what was inquired of its album, `made`. One the person chose a release for
// meanwhile takes it (`choose_release`); else one nobody touched takes the best album, when it is
// certain or, the disk unsure of it, close (`apply_release`); one named by its folder alone (no
// album in its tags) the sources answered for, not certain, is to be decided and goes in only as
// chosen, unless its album chooses alone (`alone_at`, by the shares of the albums). One left as it
// was is weighed anew (`examine`), for what it is furnished with.
void Intake::take_album(std::size_t item, AlbumInquired made) {
    Item& one = items_[item];
    std::optional<AlbumRelease> wanted = std::move(one.album->wanted);

    made.wanted.reset();
    one.album = std::move(made);

    bool named = false;
    const bool untagged = std::none_of(one.album->clues.tracks.begin(), one.album->clues.tracks.end(), [](const Track& track) { return !track.album.empty(); });
    const Verdict verdict = one.album->releases.empty() ? Verdict::none : one.album->judged.verdict;

    if (wanted) {
        named = choose_release(item, std::move(*wanted)).empty() && one.album->release.has_value();
    } else if (!one.touched && one.kept == Kept::none) {
        if (untagged && !one.album->clues.tracks.empty() && verdict != Verdict::certain && one.album->why.empty()) {
            one.undecided = true;
            one.chosen = false;
        }

        if (verdict == Verdict::certain || (verdict == Verdict::close && one.undecided)) named = apply_release(item, one.album->judged.best);

        // Named by twa's own choice, not the person's: a decision of theirs from before still goes
        // over it (`recall`).
        if (named) one.automatic = true;

        std::vector<double> shares;

        for (const AlbumGroup& group : one.album->judged.groups) shares.push_back(group.share);

        if (named && one.undecided) one.alone = alone_at(std::move(shares), library_.choosing);

        if (one.alone) {
            one.undecided = false;
            one.chosen = one.known.standing == Standing::moving;
        }
    }

    if (!named && one.kept == Kept::none) examine(item);
}

// What the sources say of the album of the item `item`, once the gate lets it: its tracks as
// their tags say them (`album_tracks`), the clues of them (`fill_clues`), the numbers of
// MusicBrainz of its album.nfo (`add_described`); of one disc, the disc ID of its log or cue sheet
// and the releases MusicBrainz names for it (`add_disc`); without numbers of MusicBrainz in its
// tags, what AcoustID hears of a few of its tracks (`add_heard`); then the releases of its artist
// and title (else of the titles of its tracks; neither when its tags name its releases), those
// named by its tags, its disc and AcoustID among them, weighed (`albums_judged`). The item, still
// there, takes them (`take_album`). The trouble of a source is kept to say.
tal::Task<void> Intake::inquire_album(std::size_t item) {
    co_await gate_->pass();

    const Item before = items_[item];
    const int now = this_year(clock_);
    const std::shared_ptr<Inquiry> inquiry = item_inquiry();
    AlbumInquired made;

    try {
        AlbumRead read = co_await album_read(files_, before.entry.where, now);

        made.clues.tracks = std::move(read.tracks);
        made.rest = std::move(read.rest);
    } catch (const tal::Trouble& why) {
        made.why = why.what();
    }

    AlbumClues& clues = made.clues;
    AlbumAsked asked = fill_clues(clues, before);
    tal::Task<void> describing = add_described(made.rest, clues, asked);

    co_await std::move(describing);

    asked.artist = clues.artist == various_artists ? std::string{} : clues.artist;

    if (asked.releases.empty()) {
        asked.album = clues.album;
    } else {
        asked.titles.clear();
    }

    if (!clues.tracks.empty() && clues.discs <= 1) {
        tal::Task<void> reading = add_disc(made, asked, inquiry);

        co_await std::move(reading);
    }

    if (!clues.tracks.empty() && asked.releases.empty()) {
        tal::Task<void> hearing = add_heard(made, asked);

        co_await std::move(hearing);
    }

    if (!clues.tracks.empty() && (!asked.album.empty() || !asked.titles.empty() || !asked.releases.empty())) {
        try {
            made.releases = co_await inquiry->releases(asked);
        } catch (const tal::Trouble& why) {
            made.why = why.what();
        }

        try {
            co_await inquiry->keep();
        } catch (const tal::Trouble&) {
        }
    }

    made.judged = albums_judged(clues, made.releases);
    made.done = true;

    const bool there = item < items_.size() && items_[item].name == before.name && items_[item].album;

    if (there) take_album(item, std::move(made));

    --inquiring_;

    if (there) recall(item);

    tell_changed();
}

// The disc ID of the album whose folder holds `rest`: of the first log of a rip with a table of
// contents (EAC, XLD), else of a cue sheet of its one image, `length` long (`toc_of_cue`); empty
// without either. A file that cannot be read is passed.
tal::Task<std::string> Intake::disc_read(std::vector<tal::fs::Entry> rest, std::optional<std::chrono::milliseconds> length) const {
    for (const bool logs : {true, false}) {
        for (const tal::fs::Entry& one : rest) {
            const std::string extension = tal::text::lowered(one.where.extension());

            if (folder_like(one) || extension != (logs ? ".log" : ".cue")) continue;

            std::optional<tal::Bytes> got;

            try {
                got = co_await files_->read(one.where, tal::fs::Range{0, most_read_of_disc});
            } catch (const tal::Trouble&) {
                continue;
            }

            if (!got) continue;

            const std::string text = text_decoded(*got);

            const std::optional<Toc> toc = logs ? toc_of_log(text) : toc_of_cue(text, length);

            if (toc) co_return disc_id(*toc);
        }
    }

    co_return std::string{};
}

// Weighs the item `item` anew in the background: an entry the library does not recognize by the
// sieve alone (`look_over`), any other by what it holds, what is there and its files
// (`weigh`), compared again with what is there when `clashing`, waiting at the gate first
// (`gate`). What was being weighed of it before counts no more. A wave of weighing, from the
// first started while none was under way, is counted: those weighed of those to weigh.
void Intake::examine(std::size_t item, bool clashing) {
    Item& one = items_[item];

    one.turn = ++turns_;

    if (examining_ == 0) {
        weighed_ = 0;
        to_weigh_ = 0;
    }

    ++examining_;
    ++to_weigh_;

    if (!recognizable_in(one.entry, library_.holding)) works_.run(look_over(item, one.turn));
    else works_.run(weigh(item, one.turn, clashing));
}

// Whether the weighing `turn` of the item `item` is still the one that counts.
bool Intake::current(std::size_t item, std::uint64_t turn) const { return item < items_.size() && items_[item].turn == turn; }

// A file the library does not recognize, by the sieve: a program is blocked; a sound in a library
// of films, or a film in one of music, belongs to the other library; junk stays where it was; a
// file the sieve keeps stays too, since it goes with nothing coming in.
tal::Task<void> Intake::look_over(std::size_t item, std::uint64_t turn) {
    co_await gate_->pass();

    const tal::fs::Entry entry = items_[item].entry;
    const std::string place{entry.where.name()};
    const Vetted said = co_await vetted(files_, entry, place, rules_, sieve_);

    --examining_;

    ++weighed_;

    if (!current(item, turn)) {
        tell_changed();

        co_return;
    }

    Item& one = items_[item];
    const bool other = library_.holding == Holding::films ? sound(place) : video(place);

    one.vetted = said;
    one.kept = said.lot == Lot::blocked ? Kept::blocked : other ? Kept::kind : said.lot == Lot::junk ? Kept::junk : Kept::loose;
    one.chosen = false;
    one.files = {Sifted{entry.where, place, said, {}}};

    if (reviewing_) note_flaws(item);

    tell_changed();
}

// An item the library recognizes, weighed: a series coming in goes into the folder of the series it
// belongs to in the library, of another year (`series_home`: its later seasons named by the years
// they came out). A folder whose files belong to the other library (sound and no film in one of
// films, films and no sound in one of music, or no book in one of books, no comic in one of comics)
// stays out. Else, when `clashing`, it is compared with what is there (`clash_of`): one that meets
// it goes in unless the comparison proposes to skip it, or as chosen by hand. A film's release is
// read for what it is (its picture, its sound). Then every file of it is judged by the sieve, with
// where it goes (`sifted_of`). What lies in the item is read once (`laid_of`) for all of it. Each
// step that comes too late, the item weighed anew meanwhile, is dropped.
tal::Task<void> Intake::weigh(std::size_t item, std::uint64_t turn, bool clashing) {
    co_await gate_->pass();

    Item before = items_[item];
    const int now = this_year(clock_);
    const bool moving = kind_ == Operation::Kind::move;
    const std::vector<tal::fs::Entry> laid = co_await laid_of(files_, before.entry);

    if (!reviewing_ && library_.holding == Holding::films && !before.touched && before.kept == Kept::none && before.known.form() == Form::series &&
        (before.known.standing == Standing::moving || before.known.standing == Standing::placed)) {
        const std::vector<Recognized> there = co_await series_there(files_, root_, before.known.name.title, now);

        if (!current(item, turn)) {
            --examining_;
            ++weighed_;
            tell_changed();

            co_return;
        }

        if (const std::optional<std::size_t> home = series_home(before.known, there)) {
            before.known = twin_joined(before.known, there[*home], library_.server);
            items_[item].known = before.known;
        }
    }

    // A book its edition names otherwise goes where it is already in the library.
    if (!reviewing_ && before.book && before.book->edition && before.kept == Kept::none && before.known.standing == Standing::moving) {
        const std::optional<BookPlace> home = co_await book_home(files_, root_, before.known, library_);

        if (!current(item, turn)) {
            --examining_;
            ++weighed_;
            tell_changed();

            co_return;
        }

        if (home && (home->folder != before.known.book->folder || home->stem != before.known.book->stem)) {
            before.known = book_settled(before.known, *home);
            items_[item].known = before.known;
        }
    }

    if (before.foldered && before.kept == Kept::none && !before.touched) {
        const auto counted = [&laid](bool (*of)(std::string_view)) {
            return std::count_if(laid.begin(), laid.end(), [of](const tal::fs::Entry& one) { return !folder_like(one) && of(one.where.name()); });
        };
        const bool films = counted(&video) > 0;
        const bool sounds = counted(library_.holding == Holding::comics ? &comic : library_.holding == Holding::ebooks ? &ebook : library_.holding == Holding::audiobooks ? &spoken : &sound) > 0;
        const bool other = library_.holding == Holding::films ? sounds && !films : films && !sounds;

        if (!current(item, turn)) {
            --examining_;
            ++weighed_;
            tell_changed();

            co_return;
        }

        if (other) {
            Item& one = items_[item];

            one.kept = Kept::kind;
            one.chosen = false;
            one.files.clear();
            --examining_;
            ++weighed_;
            tell_changed();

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
            ++weighed_;
            tell_changed();

            co_return;
        }

        Item& one = items_[item];

        one.clash = clash;

        if (clash && !before.touched) one.chosen = clash->settling != Settling::skip && one.known.misdescribed.empty();

        tell_changed();
    }

    std::optional<Release> release = clash ? std::optional<Release>{clash->coming} : before.release;

    if (!release && library_.holding == Holding::films) {
        const std::optional<tal::fs::Entry> film = before.foldered ? largest_of(before.entry.where, laid) : std::optional<tal::fs::Entry>{before.entry};

        if (film) release = co_await release_of(files_, *film);
    }

    std::vector<Sifted> sifted;
    Nested nested;

    try {
        const bool in_place = reviewing_ && before.known.standing == Standing::placed;

        if (in_place || (reviewing_ && reports_.junk && library_.holding == Holding::films)) nested = co_await nested_in_place(files_, before.entry, rules_, sieve_, laid);

        if (in_place) {
            sifted = co_await sifted_in_place(files_, before.entry, rules_, sieve_, laid, nested);

            if (!reports_.junk)
                for (Sifted& file : sifted)
                    if (!file.to.empty()) file.to = file.from;
        } else {
            sifted = co_await sifted_of(files_, root_, library_, kind_, Arrival{before.entry, before.known, clash, {}, reviewing_, false}, rules_, sieve_, now);
        }

        if (!(reviewing_ && reports_.junk && library_.holding == Holding::films)) nested = Nested{};
    } catch (const tal::Trouble&) {
    }

    if (current(item, turn)) {
        Item& one = items_[item];

        one.release = std::move(release);
        one.files = std::move(sifted);
        one.nested = std::move(nested);
        tell_changed();
        co_await furnish(item, turn);

        if (current(item, turn)) describe(item);

        if (reviewing_ && current(item, turn)) note_flaws(item);

        if (current(item, turn)) {
            Item& named = items_[item];

            if (named.touched && !named.toggled && named.kept == Kept::none && named.known.standing == Standing::placed && !named.clash) named.chosen = !named.adds.empty() || tags_changed(named).files > 0 || !named.describing.says.empty();
        }
    }

    const bool weighed = current(item, turn);

    --examining_;

    ++weighed_;

    if (weighed) recall(item);


    tell_changed();
}

// What the item `item` under review is out of the rules by, as far as they are reported: kept out
// as junk or blocked; out of its place; a description of another film (`misdescribed`, never chosen
// at first: the person decides); junk among its files; folders in it that are not needed (`nested`:
// one holding nothing kept, subtitles in a folder of their own); a picture or description missing,
// or a picture too small (its adds); of an album, when reported, its tracks out of order (`uneven`:
// a number held twice; its gaps the suggestions tell) and a track in two formats (`twin`); of a
// series of comics, its gaps and what it holds twice (`uneven`) and files that cannot be opened
// (`broken`) or say nothing (`missing`), each when reported; of a book, tags or a package that say
// it otherwise, and of comics what their files say so, where the library corrects them (`tags`). It
// goes to be put right when it is out of them and something is to be done (a gap alone is only
// said), unless it is still to be decided, or was chosen by hand.
void Intake::note_flaws(std::size_t item) {
    Item& one = items_[item];

    one.flaws.clear();

    if (one.kept == Kept::junk || one.kept == Kept::blocked) {
        if (reports_.junk) one.flaws.push_back(Flaw::junk);
    } else if (one.kept == Kept::none) {
        if (one.known.standing == Standing::moving) one.flaws.push_back(Flaw::misplaced);

        if (!one.known.misdescribed.empty()) one.flaws.push_back(Flaw::misdescribed);

        if (reports_.junk && std::any_of(one.files.begin(), one.files.end(), [](const Sifted& file) { return file.said.lot != Lot::kept; })) one.flaws.push_back(Flaw::junk);

        if (reports_.junk && (!one.nested.aside.empty() || !one.nested.subtitles.empty())) one.flaws.push_back(Flaw::nested);

        if (!one.lacking.empty()) one.flaws.push_back(Flaw::missing);

        if (one.narrowest > 0) one.flaws.push_back(Flaw::narrow);

        if (reviewing_ && reports_.albums && library_.holding == Holding::music && !one.known.order.repeated.empty()) one.flaws.push_back(Flaw::uneven);

        if (reviewing_ && reports_.albums && library_.holding == Holding::music && !one.known.order.twins.empty()) one.flaws.push_back(Flaw::twin);

        if (reviewing_ && reports_.albums && of_books(library_.holding)) {
            if (one.known.order.uneven()) one.flaws.push_back(Flaw::uneven);

            if (one.whole) one.flaws.push_back(Flaw::cut);

            if (!one.same_at.empty()) one.flaws.push_back(Flaw::twice);
        }

        if (reviewing_ && one.known.comics && one.known.albums == 0) {
            const std::vector<ShelvedVolume>& all = one.known.comics->all;

            if (reports_.albums && one.foldered && !all.empty() && !all.front().scans && !comic_gaps(comics_of(one.known)).empty()) one.flaws.push_back(Flaw::uneven);

            if (reports_.broken && std::any_of(all.begin(), all.end(), [](const ShelvedVolume& volume) { return volume.broken; })) one.flaws.push_back(Flaw::broken);

            if (reports_.missing && one.describing.bare > 0) one.flaws.push_back(Flaw::missing);
        }

        if (reviewing_ && (tags_changed(one).files > 0 || !one.describing.says.empty())) one.flaws.push_back(Flaw::tags);
    }

    const auto flawed_by = [&one](Flaw flaw) { return std::find(one.flaws.begin(), one.flaws.end(), flaw) != one.flaws.end(); };
    const bool doing = one.kept != Kept::none || one.known.standing == Standing::moving || !one.adds.empty() || flawed_by(Flaw::tags) || flawed_by(Flaw::junk) || flawed_by(Flaw::nested) || !tracks_aside(one).empty();

    if (!one.touched) one.chosen = !one.flaws.empty() && doing && !one.undecided && one.known.misdescribed.empty();
}

// What the item `item` is furnished with, as it stands after its weighing `turn` (`find_film_adds`,
// `find_album_adds`, `find_book_adds`): nothing for one that does not go anywhere yet (under
// review, that is not in its place either) or meets what is there and is skipped or thrown away,
// and nothing kept when it was weighed anew meanwhile.
tal::Task<void> Intake::furnish(std::size_t item, std::uint64_t turn) {
    co_await gate_->pass();

    const Item before = items_[item];
    Furnished made;

    const bool left = before.clash && (before.clash->settling == Settling::skip || before.clash->settling == Settling::discard);

    const bool chosen_release = (before.album && before.album->release) || (before.book && before.book->edition);
    const bool going = before.known.standing == Standing::moving || ((reviewing_ || chosen_release) && before.known.standing == Standing::placed);

    if (before.kept == Kept::none && going && !before.known.target.empty() && !left) {
        if (library_.holding == Holding::films) co_await find_film_adds(before, made);
        else if (library_.holding == Holding::music) co_await find_album_adds(before, made);
        else if (of_books(library_.holding)) co_await find_book_adds(before, made);
    }

    if (!current(item, turn)) co_return;

    Item& one = items_[item];

    one.adds = std::move(made.adds);
    one.unfurnished = std::move(made.why);
    one.narrowest = made.narrow;
    one.lacking = std::move(made.lacking);
    one.redescribed = std::move(made.redescribed);
    one.release_tracks = made.release_tracks;

    // The release the person chose before settles the album, as `recall` would.
    if (made.decided && made.release && !one.touched) {
        one.decided = std::move(made.decided);
        one.remembered = true;
        one.undecided = false;
        one.alone.reset();
    }

    one.tagging = std::move(made.release);
}

namespace {

// Whether `one` of the files of an item goes in as a picture named `word` ("poster", "fanart",
// "cover"): alone, after "-", or one of its other names.
bool goes_as(const Sifted& one, std::initializer_list<std::string_view> words) {
    if (one.to.empty() || one.said.lot != Lot::kept) return false;

    const std::string stem = tal::text::lowered(one.to.stem());
    const std::size_t dash = stem.rfind('-');
    const std::string word = dash == std::string::npos ? stem : stem.substr(dash + 1);

    return std::any_of(words.begin(), words.end(), [&word](std::string_view wanted) { return word == wanted; });
}

// How much of a picture is read to tell its size.
constexpr std::uint64_t picture_head = std::uint64_t{256} << 10;

}

// How wide the picture at `where` on `files` is, by its first bytes: a glance first
// (`picture_glance`), the long head only when the size lies further (behind a large EXIF block);
// none when it cannot be read or its size told.
tal::Task<std::optional<int>> picture_wide(tal::Port<tal::fs::Files> files, tal::Path where) {
    for (const std::uint64_t much : {picture_glance, picture_head}) {
        std::optional<tal::Bytes> got;

        try {
            got = co_await files->read(where, tal::fs::Range{0, much});
        } catch (const tal::Trouble&) {
            co_return std::nullopt;
        }

        if (!got) co_return std::nullopt;

        const tal::Bytes& head = *got;

        if (const std::optional<tal::media::Size> size = tal::media::size_of(head)) co_return static_cast<int>(size->width);

        if (head.size() < much) break;
    }

    co_return std::nullopt;
}

namespace {

// The width of the picture at `where` among the files `sifted` of an item, as the sieve read it
// (`Sifted::wide`); none when it is not among them or its head did not tell.
std::optional<int> sifted_wide(const std::vector<Sifted>& sifted, const tal::Path& where) {
    const auto found = std::find_if(sifted.begin(), sifted.end(), [&where](const Sifted& one) { return one.from.same(where); });

    return found != sifted.end() ? found->wide : std::nullopt;
}

// Whether `where` is on `files`; not when it cannot be looked at.
tal::Task<bool> standing(tal::Port<tal::fs::Files> files, tal::Path where) {
    try {
        const std::optional<tal::fs::Entry> found = co_await files->look(where);

        co_return found.has_value();
    } catch (const tal::Trouble&) {
        co_return false;
    }
}

// The description at `where` on `files`, or none when there is none or it is none of Kodi.
tal::Task<std::optional<Nfo>> read_nfo(tal::Port<tal::fs::Files> files, tal::Path where) {
    std::optional<tal::Bytes> got;

    try {
        got = co_await files->read(where);
    } catch (const tal::Trouble&) {
        co_return std::nullopt;
    }

    if (!got) co_return std::nullopt;

    co_return Nfo::read(tal::text::of(*got));
}

// `nfo` with the fields of `kind` its source says (`details`) where it has none, and the numbers of
// the film at the sources; whether anything was added.
bool completed(Nfo& nfo, NfoKind kind, const Details& details, const std::vector<Identity>& numbers) {
    const std::string before = nfo.written();

    for (const Field one : nfo_fields(kind)) {
        if (!nfo_value(nfo, one).empty()) continue;

        const std::string value = detail_of(details, one);

        if (value.empty()) continue;

        if (one == Field::nfo_director || one == Field::nfo_genre) nfo.set(nfo_tag(one), listed(value));
        else nfo.set(nfo_tag(one), value);
    }

    const std::vector<Identity> held = nfo.identities();

    for (const Identity& number : numbers)
        if (std::none_of(held.begin(), held.end(), [&number](const Identity& one) { return one.kind == number.kind; })) nfo.set_identity(number);

    return nfo.written() != before;
}

}

// The pictures `what` (posters, backgrounds or covers) of what the numbers `known` name (a film or
// a series, `form`), asked of `inquiry` once for the window: what was said the first time, its
// trouble in `why` too.
tal::Task<std::vector<Poster>> Intake::pictures(std::shared_ptr<Inquiry> inquiry, Picturing what, twa::Form form, std::vector<Identity> known, std::string& why) {
    std::string key = std::to_string(static_cast<int>(what));

    for (const Identity& one : known) key += "|" + one.kind + ":" + one.id;

    if (const auto held = pictured_.find(key); held != pictured_.end()) {
        if (!held->second.second.empty()) why = held->second.second;

        co_return held->second.first;
    }

    std::vector<Poster> made;
    std::string failed;

    try {
        switch (what) {
            case Picturing::posters: made = co_await inquiry->posters(form, known); break;
            case Picturing::backdrops: made = co_await inquiry->backdrops(form, known); break;
            case Picturing::covers: made = co_await inquiry->covers(known); break;
        }
    } catch (const tal::Trouble& trouble) {
        failed = trouble.what();
    }

    pictured_[key] = {made, failed};

    if (!failed.empty()) why = failed;

    co_return made;
}

// The picture at the first of `found` (its large size), fetched once for the window; none when
// there is none or it cannot be fetched (`why` says so).
tal::Task<std::optional<tal::Bytes>> Intake::drawn(std::vector<Poster> found, std::string& why) {
    if (found.empty()) co_return std::nullopt;

    const std::string address = found.front().large;

    if (const auto held = drawn_.find(address); held != drawn_.end()) {
        if (!held->second.second.empty()) why = held->second.second;

        co_return held->second.first;
    }

    std::optional<tal::Bytes> made;
    std::string failed;

    try {
        made = co_await picture_from(tal::Port<Web>{}, address);
    } catch (const tal::Trouble& trouble) {
        failed = trouble.what();
    }

    drawn_[address] = {made, failed};

    if (!failed.empty()) why = failed;

    co_return made;
}

// What the film or series `one` coming in lacks and may be furnished with, and where it goes:
// its folder (its own, under review in its place; else the one it goes to), the description there,
// whether it is in its place, whether a description of another film lies beside it
// (`misdescribed`), whether it replaces the one there, its own description (`own`), how wide the
// poster there is when narrow posters are reported (`wide`, `narrow`), whether a poster, a
// background, a description is wanted, and what it lacks all the same (`lacking`). None when
// nothing is to be sought: nothing to furnish with, nothing reported, an item in its place
// without a folder of its own and well described, or, under review, nothing lacking.
tal::Task<std::optional<Intake::FilmWanted>> Intake::film_wanted(const Item& one) const {
    FilmWanted made;

    made.in_place = reviewing_ && one.known.standing == Standing::placed;
    made.misdescribed = furnish_.descriptions && one.known.form() == twa::Form::film && !one.known.misdescribed.empty();

    const bool missing = !reviewing_ || reports_.missing;
    const bool narrowing = reviewing_ && reports_.narrow;

    if ((!furnish_.artwork && !furnish_.descriptions) || (!missing && !narrowing && !made.misdescribed) || (made.in_place && !one.foldered && !made.misdescribed)) co_return std::nullopt;

    const bool series = one.known.form() == twa::Form::series;
    const bool loose = made.in_place && !one.foldered;

    made.folder = loose ? one.entry.where.parent() : made.in_place ? one.entry.where : root_ / one.known.target.substr(0, one.known.target.find('/'));
    made.target = made.folder / (series ? "tvshow.nfo" : "movie.nfo");
    made.replacing = one.clash && one.clash->settling == Settling::replace && !one.clash->series;

    const bool both = one.clash && one.clash->settling == Settling::both;
    const bool own_poster = std::any_of(one.files.begin(), one.files.end(), [](const Sifted& file) { return goes_as(file, {"poster", "folder", "cover"}); });
    const bool own_fanart = std::any_of(one.files.begin(), one.files.end(), [](const Sifted& file) { return goes_as(file, {"fanart", "backdrop", "background", "landscape"}); });
    // In its own folder the item's files tell what lies there, read once already (`laid_of`);
    // elsewhere the disk is asked.
    const bool own_folder = made.in_place && !loose;
    const auto lying = [this, &one, own_folder](tal::Path where) -> tal::Task<bool> {
        if (own_folder && where.parent().same(one.entry.where))
            co_return std::any_of(one.files.begin(), one.files.end(), [&where](const Sifted& file) { return file.from.same(where); });

        co_return co_await standing(files_, where);
    };
    const bool poster_there = co_await lying(made.folder / "poster.jpg");
    const bool fanart_there = co_await lying(made.folder / "fanart.jpg");
    const auto own_nfo = std::find_if(one.files.begin(), one.files.end(), [](const Sifted& file) { return file.said.lot == Lot::kept && file.said.ground == Ground::description && !file.to.empty(); });
    const tal::Path& target = made.target;
    const bool swept = reviewing_ && reports_.junk && std::any_of(one.files.begin(), one.files.end(), [&target](const Sifted& file) { return file.said.lot != Lot::kept && file.from.same(target); });
    bool target_there = false;
    bool own_there = false;

    made.own = own_nfo != one.files.end() ? &*own_nfo : nullptr;

    if (!swept) target_there = co_await lying(made.target);

    if (both) own_there = co_await standing(files_, one.clash->present.parent() / (std::string{one.clash->present.stem()} + ".nfo"));

    if (furnish_.artwork && poster_there && narrowing && !loose) {
        made.wide = sifted_wide(one.files, made.folder / "poster.jpg");

        if (!made.wide) made.wide = co_await picture_wide(files_, made.folder / "poster.jpg");
    }

    made.narrow = made.wide && *made.wide < narrow_picture;
    made.poster = furnish_.artwork && missing && !loose && !own_poster && !poster_there;
    made.fanart = furnish_.artwork && missing && !loose && !own_fanart && !fanart_there;
    made.description = made.misdescribed || (furnish_.descriptions && missing && !loose && (made.own != nullptr ? !reviewing_ : made.replacing || (!target_there && !own_there)));

    if (made.poster) made.lacking.emplace_back("poster.jpg");

    if (made.fanart) made.lacking.emplace_back("fanart.jpg");

    if (made.description && !made.misdescribed && made.own == nullptr && !made.replacing) made.lacking.emplace_back(made.target.name());

    if (reviewing_ && made.lacking.empty() && !made.narrow && !made.misdescribed) co_return std::nullopt;

    co_return made;
}

// The number of TMDB or IMDb the film or series `one` is known by: the one of the source that
// named it (not when it was named by hand since), else the one its own description gives; under
// review, else the one `inquiry` judges certain now. None when none is known, `why` saying why.
tal::Task<std::optional<Identity>> Intake::film_identity(const Item& one, std::shared_ptr<Inquiry> inquiry, std::string& why) const {
    std::optional<Identity> named;
    const Candidate* best = one.known.consulted ? one.known.consulted->best() : nullptr;

    if (best != nullptr && !one.manual && one.known.consulted->judged.verdict != Verdict::none) named = Identity{best->source, best->id};

    for (const Identity& own : one.known.known)
        if (!named && (own.kind == "tmdb" || own.kind == "imdb")) named = own;

    if (named || !reviewing_) co_return named;

    std::optional<Consulted> said;

    try {
        said = co_await inquiry->consulted(one.known.clues(), one.known.form(), one.known.known, false);
    } catch (const tal::Trouble& trouble) {
        why = trouble.what();
    }

    const Candidate* found = said ? said->best() : nullptr;

    if (found != nullptr && said->judged.verdict == Verdict::certain) named = Identity{found->source, found->id};
    else if (why.empty()) why = said::intake::film_unknown();

    co_return named;
}

// The details of the film or series (`form`) known by `number`, from `inquiry`, asked once a
// session (`described_` keeps them, and why they could not be had, said into `why` each time).
tal::Task<std::optional<Details>> Intake::film_details(std::shared_ptr<Inquiry> inquiry, twa::Form form, Identity number, std::string& why) {
    std::optional<Details> details;
    const std::string described = number.kind + ":" + number.id;

    if (const auto held = described_.find(described); held != described_.end()) {
        details = held->second.first;

        if (!held->second.second.empty()) why = held->second.second;
    } else {
        std::string failed;

        try {
            details = co_await inquiry->details(form, {number});
        } catch (const tal::Trouble& trouble) {
            failed = trouble.what();
        }

        described_[described] = {details, failed};

        if (!failed.empty()) why = failed;
    }

    try {
        co_await inquiry->keep();
    } catch (const tal::Trouble&) {
    }

    co_return details;
}

// Adds to `made` the pictures `wanted` of the film or series `one` known by `number`, from
// `inquiry`: its poster, or a wider one in place of a narrow one (`Furnished::narrow` how wide it
// was), and its background.
tal::Task<void> Intake::add_film_pictures(const Item& one, const FilmWanted& wanted, std::shared_ptr<Inquiry> inquiry, const Identity& number, Furnished& made) {
    const twa::Form form = one.known.form();
    const std::vector<Identity> asked{number};
    const std::string source = source_named(number.kind);
    const tal::Path poster = wanted.folder / "poster.jpg";

    if (wanted.poster) {
        const std::vector<Poster> posters = co_await pictures(inquiry, Picturing::posters, form, asked, made.why);

        std::optional<tal::Bytes> picture = co_await drawn(posters, made.why);

        if (picture) made.adds.push_back(Furnishing{poster, std::move(*picture), said::intake::poster_from(source), {}, {}});
    } else if (wanted.narrow) {
        const std::vector<Poster> posters = co_await pictures(inquiry, Picturing::posters, form, asked, made.why);

        std::optional<tal::Bytes> picture = co_await drawn(posters, made.why);
        const std::optional<tal::media::Size> size = picture ? tal::media::size_of(*picture) : std::nullopt;

        if (size && static_cast<int>(size->width) > *wanted.wide) {
            made.narrow = *wanted.wide;
            made.adds.push_back(Furnishing{poster, std::move(*picture), said::intake::bigger_poster(std::to_string(static_cast<int>(size->width)), source), poster, {}});
        }
    }

    if (wanted.fanart) {
        const std::vector<Poster> backdrops = co_await pictures(inquiry, Picturing::backdrops, form, asked, made.why);

        std::optional<tal::Bytes> picture = co_await drawn(backdrops, made.why);

        if (picture) made.adds.push_back(Furnishing{wanted.folder / "fanart.jpg", std::move(*picture), said::intake::fanart_from(source), {}, {}});
    }
}

// Adds to `made` the description of the film or series `one` known by `number`, its details from
// `inquiry`: in place of a description of another film beside it (into the library's trash in its
// place; left behind when moving), its own completed in place of it, the one of the library it
// replaces completed (into the trash first when it stays where the film goes), else a new one.
// Nothing when the details cannot be had, or a description completed gains nothing; what the
// description of another film said is told beside what the new one says (`redescribed`).
tal::Task<void> Intake::add_film_description(const Item& one, const FilmWanted& wanted, std::shared_ptr<Inquiry> inquiry, const Identity& number, Furnished& made) {
    const twa::Form form = one.known.form();
    const bool series = form == twa::Form::series;
    const NfoKind kind = series ? NfoKind::tvshow : NfoKind::movie;
    const std::string source = source_named(number.kind);
    const tal::Path wrong = (one.foldered ? one.entry.where : one.entry.where.parent()) / one.known.misdescribed;
    std::optional<Nfo> base;
    tal::Path replacing;
    tal::Path trashed;
    std::string said_from = said::intake::nfo_from(source);
    tal::Path to = wanted.target;

    if (wanted.misdescribed) {
        const auto carried = std::find_if(one.files.begin(), one.files.end(), [&wrong](const Sifted& file) { return file.from.same(wrong) && !file.to.empty(); });

        said_from = said::intake::nfo_replaced(source);

        if (wanted.in_place) {
            trashed = wrong;
            to = wrong;
        } else if (carried != one.files.end()) {
            replacing = wrong;
            to = carried->to;
        }
    } else if (wanted.own != nullptr) {
        base = co_await read_nfo(files_, wanted.own->from);

        if (!base) co_return;

        replacing = wanted.own->from;
        to = wanted.own->to;
        said_from = said::intake::own_completed();
    } else if (wanted.replacing) {
        const tal::Path present = one.clash->present;
        const tal::Path common = present.parent() / (series ? "tvshow.nfo" : "movie.nfo");
        const tal::Path own = present.parent() / (std::string{present.stem()} + ".nfo");
        const bool common_there = co_await standing(files_, common);

        if (common_there) {
            base = co_await read_nfo(files_, common);

            if (present.parent().same(wanted.folder)) trashed = common;
        } else {
            base = co_await read_nfo(files_, own);
        }

        if (base) said_from = said::intake::library_completed();
    }

    tal::Task<std::optional<Details>> asking = film_details(inquiry, form, number, made.why);
    const std::optional<Details> details = co_await std::move(asking);

    if (!details) co_return;

    std::vector<Identity> numbers{number};

    for (const Identity& other : details->known)
        if (std::find(numbers.begin(), numbers.end(), other) == numbers.end()) numbers.push_back(other);

    Nfo nfo = base.value_or(Nfo{kind});

    const bool changed_now = completed(nfo, kind, *details, numbers);

    if (!changed_now && base) co_return;

    if (wanted.misdescribed) {
        const std::optional<Nfo> was = co_await read_nfo(files_, wrong);

        for (const auto& [tag, field] : {std::pair{"title", said::review::field_title()}, std::pair{"year", said::review::field_year()}, std::pair{"runtime", said::review::field_runtime()}})
            made.redescribed.push_back(Redescribed{field, was ? was->value(tag) : std::string{}, nfo.value(tag)});
    }

    made.adds.push_back(Furnishing{to, tal::bytes(nfo.written()), said_from, trashed, replacing});
}

// What a film or a series `one` coming in is furnished with (`made`), from the source that named
// it, in the folder where it goes (`film_wanted`): its poster and background (`Furnish::artwork`,
// `add_film_pictures`), unless it brings its own or the folder has them; its description
// (`Furnish::descriptions`, `add_film_description`). The source is the one that named it, else
// the number its own description gives (`film_identity`); nothing for an item no source named.
// What cannot be fetched is left out, `why` saying so; what it lacks is said all the same
// (`lacking`). Under review, only what is reported is sought, and the sources are asked to name a
// film only when it lacks anything.
tal::Task<void> Intake::find_film_adds(Item one, Furnished& made) {
    const std::shared_ptr<Inquiry> inquiry = recognition_ != nullptr ? recognition_->inquiry() : nullptr;

    if (inquiry == nullptr) co_return;

    tal::Task<std::optional<FilmWanted>> weighing = film_wanted(one);
    const std::optional<FilmWanted> wanted = co_await std::move(weighing);

    if (!wanted) co_return;

    made.lacking.insert(made.lacking.end(), wanted->lacking.begin(), wanted->lacking.end());

    tal::Task<std::optional<Identity>> naming = film_identity(one, inquiry, made.why);
    const std::optional<Identity> number = co_await std::move(naming);

    if (!number) co_return;

    tal::Task<void> picturing = add_film_pictures(one, *wanted, inquiry, *number, made);

    co_await std::move(picturing);

    if (!wanted->description) co_return;

    tal::Task<void> describing = add_film_description(one, *wanted, inquiry, *number, made);

    co_await std::move(describing);
}

// What an album `one` coming in is furnished with (`made`), from MusicBrainz and the Cover Art
// Archive, its release the one chosen for it (`AlbumInquired`), else known by the tags of its
// tracks, else, in its place, the one the person chose before (`decisions_`, `Furnished::decided`),
// else the one the sources judge certain: its cover (`Furnish::covers`), unless it brings its own
// or its folder has one; its description and its artist's (`Furnish::music`), unless they are
// there. Nothing for the albums of an artist; `why` says what could not be had, `lacking` what it
// lacks all the same. Under review, an album in its place is furnished in its own folder; a cover
// too small there gives way to a wider one (`narrow`, how wide it was); only what is reported is
// sought, and the sources are asked only when the album lacks anything, or when the library
// corrects tags (`Library::retag`). The release found goes with what it is furnished with
// (`Furnished::release`), with its count of tracks.
tal::Task<void> Intake::find_album_adds(Item one, Furnished& made) {
    const bool in_place = reviewing_ && one.known.standing == Standing::placed;
    const bool missing = !reviewing_ || reports_.missing;
    const bool narrowing = reviewing_ && reports_.narrow;

    if (one.known.albums > 0 || item_sources_.empty() || (!furnish_.covers && !furnish_.music) || (!missing && !narrowing) || (in_place && !one.foldered)) co_return;

    const tal::Path folder = in_place ? one.entry.where : joined_under(root_, one.known.target);
    const tal::Path artist = folder.parent() / "artist.nfo";
    const bool own_cover = std::any_of(one.files.begin(), one.files.end(), [](const Sifted& file) { return goes_as(file, {"cover", "folder", "front"}); });
    const bool cover_there = co_await standing(files_, folder / "cover.jpg");
    const bool album_there = co_await standing(files_, folder / "album.nfo");
    const bool artist_there = co_await standing(files_, artist);
    std::optional<int> wide;

    if (furnish_.covers && cover_there && narrowing) {
        wide = sifted_wide(one.files, folder / "cover.jpg");

        if (!wide) wide = co_await picture_wide(files_, folder / "cover.jpg");
    }

    const bool narrow_cover = wide && *wide < narrow_picture;
    const bool cover_wanted = furnish_.covers && missing && !own_cover && !cover_there;
    const bool album_wanted = furnish_.music && missing && !album_there;
    const bool artist_wanted = furnish_.music && missing && !artist_there && !folder.parent().same(root_);

    if (cover_wanted) made.lacking.emplace_back("cover.jpg");

    if (album_wanted) made.lacking.emplace_back("album.nfo");

    if (artist_wanted) made.lacking.emplace_back("artist.nfo");

    if (reviewing_ && made.lacking.empty() && !narrow_cover && !library_.retag) co_return;

    const std::shared_ptr<Inquiry> inquiry = item_inquiry();
    std::optional<AlbumRelease> release;

    if (one.album && one.album->release) {
        release = one.album->releases[*one.album->release];
    } else if (one.album && one.album->done) {
        made.why = one.album->why.empty() ? said::intake::album_unknown() : one.album->why;
    } else if (one.album) {
        co_return;
    } else {
        std::vector<Track> tracks;

        try {
            tracks = one.foldered ? co_await album_tracks(files_, one.entry.where, this_year(clock_)) : std::vector<Track>{};
        } catch (const tal::Trouble&) {
        }

        std::string id = tracks.empty() ? std::string{} : tracks.front().release_id;
        bool one_release = !id.empty() && std::all_of(tracks.begin(), tracks.end(), [&id](const Track& track) { return track.release_id == id; });
        const std::string key = one.name + "\n" + one.known.target;
        const auto held = released_.find(key);
        const bool known_before = held != released_.end();

        if (known_before) {
            release = held->second.first;
            made.why = held->second.second;
        }

        // An album in its place whose tracks do not name their release takes the one the person
        // chose for it before (W10f), as it would be given it in its pane.
        if (!known_before && !one_release && in_place && decisions_read_ && !tracks.empty()) {
            const auto found = decisions_.find(decision_key(one.entry.where, true, tracks.size(), this_year(clock_)));

            if (found != decisions_.end() && !found->second.release.empty()) {
                id = found->second.release;
                one_release = true;
                made.decided = found->second;
            }
        }

        if (!known_before && one_release) {
            for (const std::shared_ptr<Source>& source : item_sources_) {
                if (source->id() != "musicbrainz") continue;

                try {
                    release = co_await source->released(id);
                } catch (const tal::Trouble& trouble) {
                    made.why = trouble.what();
                }
            }
        }

        if (!known_before && !release) {
            const std::string album = one.known.name.title;
            const AlbumAsked about{one.known.artist, album};
            std::vector<AlbumRelease> releases;

            try {
                releases = co_await inquiry->releases(about);
            } catch (const tal::Trouble& trouble) {
                made.why = trouble.what();
            }

            const AlbumJudged judged = albums_judged(AlbumClues{one.known.artist, album, one.known.name.year, tracks}, releases);

            if (!releases.empty() && judged.verdict == Verdict::certain) release = releases[judged.best];
            else if (made.why.empty()) made.why = said::intake::album_unknown();
        }

        if (!known_before) released_[key] = {release, made.why};
    }

    if (!release) co_return;

    made.release_tracks = release->tracks.size();
    made.release = release;

    const std::vector<Identity> numbers{Identity{"musicbrainz", release->id}, Identity{"musicbrainz-group", release->group_id}};

    if (cover_wanted) {
        const std::vector<Poster> covers = co_await pictures(inquiry, Picturing::covers, twa::Form::film, numbers, made.why);

        std::optional<tal::Bytes> picture = co_await drawn(covers, made.why);

        if (picture) made.adds.push_back(Furnishing{folder / "cover.jpg", std::move(*picture), said::intake::cover_from(), {}, {}});
    } else if (narrow_cover) {
        const std::vector<Poster> covers = co_await pictures(inquiry, Picturing::covers, twa::Form::film, numbers, made.why);

        std::optional<tal::Bytes> picture = co_await drawn(covers, made.why);
        const std::optional<tal::media::Size> size = picture ? tal::media::size_of(*picture) : std::nullopt;

        if (size && static_cast<int>(size->width) > *wide) {
            made.narrow = *wide;
            made.adds.push_back(Furnishing{folder / "cover.jpg", std::move(*picture), said::intake::bigger_cover(std::to_string(static_cast<int>(size->width))), folder / "cover.jpg", {}});
        }
    }

    if (album_wanted) made.adds.push_back(Furnishing{folder / "album.nfo", tal::bytes(album_nfo(*release).written()), said::intake::album_from(), {}, {}});

    if (artist_wanted && !release->artist_id.empty()) made.adds.push_back(Furnishing{artist, tal::bytes(artist_nfo(release->artist, release->artist_id).written()), said::intake::artist_from(), {}, {}});

    try {
        co_await inquiry->keep();
    } catch (const tal::Trouble&) {
    }
}

// The steps that carry `arrivals`, the `many` items chosen, into the library, told for the queue
// (`ShelveAsked`), a tidying under review; when they cannot be worked out, why (`IntakeStopped`).
// What furnishes them is written into the library's trash at once, with the rights of an
// administrator where the person agrees to them (`RightsAsked`): then the steps go with them too.
tal::Task<void> Intake::shelve(std::vector<Arrival> arrivals, std::size_t many) {
    Operation::Shelving made;
    std::string trouble;

    co_await keep_decisions();

    const auto asking = std::make_shared<AskingFiles>(files_, said::intake::title(std::string{root_.name()}));
    const tal::Hook relayed = asking->on<RightsAsked>([this](RightsAsked& what) { bell_.ring(what); });

    try {
        made = co_await shelving_of(tal::Port<tal::fs::Files>{asking}, root_, library_, kind_, std::move(arrivals), rules_, sieve_, this_year(clock_), clock_, reviewing_ && reports_.junk);
    } catch (const tal::Trouble& one) {
        trouble = one.what();
    }

    if (!trouble.empty()) {
        IntakeStopped stopped{std::move(trouble)};

        bell_.ring(stopped);

        co_return;
    }

    made.tidying = reviewing_;
    made.items = many;

    ShelveAsked asked{kind_, files_, std::move(made), many, asking->agreed()};

    bell_.ring(asked);
}

// The steps that put the item `item` thrown out into the library's trash (`shelving_of`, one item
// under review removed whole), told for the queue as a tidying of their own under the name `named`
// (`ThrowOutAsked`); when they cannot be worked out, the item comes back to the review and why is
// told (`ThrowOutFailed`).
tal::Task<void> Intake::shelve_thrown(std::size_t item, std::string named) {
    Arrival arrival{items_[item].entry, items_[item].known};
    Operation::Shelving made;
    std::string trouble;

    arrival.reviewed = true;
    arrival.removed = true;

    try {
        made = co_await shelving_of(files_, root_, library_, Operation::Kind::move, {std::move(arrival)}, rules_, sieve_, this_year(clock_), clock_, false);
    } catch (const tal::Trouble& one) {
        trouble = one.what();
    }

    if (!trouble.empty()) {
        items_[item].thrown = false;
        tell_changed();

        ThrowOutFailed failed{std::move(trouble)};

        bell_.ring(failed);

        co_return;
    }

    made.tidying = true;
    made.items = 1;
    made.thrown = std::move(named);

    ThrowOutAsked asked{files_, std::move(made)};

    bell_.ring(asked);
}

// How much of the item `one` there is, which a decision about it is kept by beside its name: the
// size of a film's file (once read) or of a file of sound, the count of an album's tracks (once
// read) or of the files of a book; none before that is known.
std::optional<std::uint64_t> Intake::decision_measure(const Item& one) const {
    std::uint64_t measure = 0;

    if (library_.holding == Holding::films) measure = one.release ? one.release->size : (one.foldered ? 0 : one.entry.size);
    else if ((of_books(library_.holding) && one.foldered) || (one.known.comics && one.known.comics->all.size() > 1)) measure = one.known.inside.size();
    else if (one.foldered) measure = one.album && one.album->done ? one.album->clues.tracks.size() : 0;
    else measure = one.entry.size;

    if (measure == 0) return std::nullopt;

    return measure;
}

// What a decision about the item `one` is kept by (`decision_key`): its name and how much of it
// there is (`decision_measure`); none before that is known.
std::optional<std::string> Intake::decision_key_of(const Item& one) const {
    const std::optional<std::uint64_t> measure = decision_measure(one);

    if (!measure) return std::nullopt;

    return decision_key(one.entry.where, one.foldered, *measure, this_year(clock_));
}

// What a decision about the item `one` is kept by once it lies where it goes
// (`Recognized::target`), as the next review of the library meets it there: a film in the folder of
// its file, an album in its folder, a file of sound as itself. A person who decided an item once is
// not asked again after it was put in its place under the name the decision gave it. None for an
// item going nowhere, for an episode (a series is reviewed as a whole) and before its measure is
// known.
std::optional<std::string> Intake::decision_key_there(const Item& one) const {
    const std::optional<std::uint64_t> measure = decision_measure(one);
    std::string target = one.known.target;

    while (target.ends_with('/')) target.pop_back();

    if (!measure || target.empty() || one.known.standing != Standing::moving) return std::nullopt;

    const int now = this_year(clock_);
    const tal::Path there = root_ / target;

    if (library_.holding == Holding::films) {
        const Named name = named(there, now);

        if (name.season || name.episode) return std::nullopt;

        return target.find('/') == std::string::npos ? decision_key(there, false, *measure, now) : decision_key(there.parent(), true, *measure, now);
    }

    return decision_key(there, one.foldered, *measure, now);
}

// What the person decided of the items (`Item::decided`), chosen to go or not, put among the
// decisions of the library (`decisions_`) under the name each came with and the one it is given
// (`decision_key_of`, `decision_key_there`): one confirmed in its place is not asked of again. Of
// books `note_book_decision` tells, of comics `note_comic_decision`.
void Intake::note_decisions() {
    for (const Item& one : items_) {
        if (one.thrown) continue;

        if (of_books(library_.holding)) {
            note_book_decision(one);

            continue;
        }

        if (library_.holding == Holding::comics) {
            note_comic_decision(one);

            continue;
        }

        if (!one.decided) continue;

        for (const std::optional<std::string>& key : {decision_key_of(one), decision_key_there(one)})
            if (key) keep_decision(*key, *one.decided);
    }
}

// The decision `one` put among those of the library by `key`, unless it is there.
void Intake::keep_decision(const std::string& key, const Decision& one) {
    if (const auto held = decisions_.find(key); held != decisions_.end() && held->second == one) return;

    decisions_[key] = one;
    decisions_changed_ = true;
}

// The decisions of the window (`note_decisions`) written to the library's decisions.json, as it
// carries in (`shelve`) or is dismissed (`finish_dismissal`); nothing before they are read
// (`recall_decisions`) or when none changed. What cannot be written is let be: the items are asked
// of again.
tal::Task<void> Intake::keep_decisions() {
    if (!decisions_read_) co_return;

    note_decisions();

    if (!decisions_changed_) co_return;

    try {
        co_await files_->write(root_ / den / decisions_file, tal::bytes(decisions_written(decisions_)), tal::fs::Writing{tal::fs::Conflict::replace, true});
        decisions_changed_ = false;
    } catch (const tal::Trouble&) {
    }
}

// Its window closed without carrying in: what was decided in it is kept (`finish_dismissal`), then
// `IntakeDismissed` told, the intake free to be let go. Nothing while it carries in.
void Intake::dismiss() {
    if (running_) return;

    works_.run(finish_dismissal());
}

// The decisions kept (`keep_decisions`), then `IntakeDismissed` told.
tal::Task<void> Intake::finish_dismissal() {
    co_await keep_decisions();

    IntakeDismissed dismissed;

    bell_.ring(dismissed);
}

// The item `item` given what the person decided for the same item before (W10f: `decisions_`, the
// same name and as much of it), at once, as they did it: the same result of the sources picked,
// the same name, the same release of its album. Only for one still to be decided (or chosen alone)
// that the person did not touch (a release twa chose itself, `automatic`, gives way); one whose
// decision cannot be given again (that result or release is not offered now) stays as it is. Its
// chip says "jak wcześniej".
void Intake::recall(std::size_t item) {
    if (!decisions_read_ || running_ || item >= items_.size()) return;

    const Item& one = items_[item];

    if ((one.touched && !one.automatic) || one.remembered || one.kept != Kept::none || (!one.undecided && !one.alone)) return;

    const std::optional<std::string> key = decision_key_of(one);
    const auto found = key ? decisions_.find(*key) : decisions_.end();

    if (found == decisions_.end()) return;

    const Decision decision = found->second;
    bool given = false;

    if (!decision.release.empty() && one.album) {
        const std::vector<AlbumRelease>& releases = one.album->releases;
        const auto at = std::find_if(releases.begin(), releases.end(), [&decision](const AlbumRelease& other) { return other.id == decision.release; });

        given = at != releases.end() && apply_release(item, static_cast<std::size_t>(at - releases.begin()));
    } else if (!decision.id.empty() && one.found.consulted) {
        const std::vector<std::size_t> order = offered(item);

        for (std::size_t place = 0; place < order.size() && !given; ++place) {
            const Candidate& candidate = one.found.consulted->candidates[order[place]];

            if (candidate.source != decision.source || candidate.id != decision.id) continue;

            pick(item, place);
            given = items_[item].picked == order[place];
        }
    } else if (!decision.title.empty()) {
        given = name(item, decision.title, decision.by_hand);
    }

    if (!given) return;

    Item& after = items_[item];

    after.undecided = false;
    after.alone.reset();
    after.decided = decision;
    after.remembered = true;
    tell_changed();
}

// What the person decided before, read from the library's decisions.json (`decisions_read`), then
// given to the items read so far (`recall`); what cannot be read is none.
tal::Task<void> Intake::recall_decisions() {
    std::optional<tal::Bytes> bytes;

    try {
        bytes = co_await files_->read(root_ / den / decisions_file);
    } catch (const tal::Trouble&) {
    }

    if (bytes) decisions_ = decisions_read(tal::text::of(*bytes));

    decisions_read_ = true;

    for (std::size_t at = 0; at < items_.size(); ++at) recall(at);

    tell_changed();
}

// Tells `IntakeChanged`.
void Intake::tell_changed() {
    untwin();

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
            case Merit::pages: word = said::comics::pages_merit(); break;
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
