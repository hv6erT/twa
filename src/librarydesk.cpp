#include "librarydesk.hpp"

#include <algorithm>
#include <chrono>
#include <string>
#include <utility>

#include "tal/clock.hpp"
#include "tal/trouble.hpp"

#include "duplicates.hpp"
#include "founding.hpp"
#include "said.hpp"
#include "searching.hpp"
#include "intake.hpp"
#include "tidying.hpp"

namespace twa {

// The library of the active folder card, for the screen, through `files`: its review, the cards of
// its history and duplicates, the prints of its films (said in `summary`, the line under the
// panes), a search of the sources or a title asked for an item of a window of what comes in or of
// the review, a library founded, and entries of its history taken back through the queue
// `operations`.
LibraryDesk::LibraryDesk(tal::Port<tal::fs::Files> files, Workspace& workspace, std::shared_ptr<Operations> operations, tal::Label& summary)
    : ScreenPart(workspace), files_(std::move(files)), operations_(std::move(operations)), summary_(summary) {}

// Whether the active card is a folder card in a library (one of the old twa's or a broken one too,
// whose options say what is wrong): Library → Options of the library goes only there.
bool LibraryDesk::shelved() const {
    const FolderCard* card = folder_card();

    return card != nullptr && card->shelf() != Found::none;
}

// Whether the active card is a folder card in a library twa reads: Library → Review goes only there.
bool LibraryDesk::reviewable() const {
    const FolderCard* card = folder_card();

    return card != nullptr && card->recognition() != nullptr;
}

// The library the active folder card is in, to be reviewed whole (Alt+U): its root and what it
// holds; none outside one.
std::optional<std::pair<tal::Path, Library>> LibraryDesk::reviewed() const {
    if (!reviewable()) return std::nullopt;

    const Recognition* known = folder_card()->recognition();

    return std::pair<tal::Path, Library>{known->root(), known->library()};
}

// The history of the library the active folder card shows (`HistoryCard`), in a pane other than
// the active one when there is one, which becomes active; nothing outside a library.
void LibraryDesk::historied() {
    const FolderCard* card = folder_card();
    const Recognition* known = card != nullptr ? card->recognition() : nullptr;

    if (known == nullptr) return;

    Pane* into = workspace_.active();

    for (Pane* one : workspace_.panes())
        if (one != into) {
            into = one;

            break;
        }

    (void)workspace_.add(std::make_shared<HistoryCard>(files_, known->root()), *into);
    workspace_.activate(*into);
}

// The duplicates of the library the active folder card shows (`DuplicatesCard`), in a pane other
// than the active one when there is one, which becomes active; nothing outside a library.
void LibraryDesk::duplicated() {
    const FolderCard* card = folder_card();
    const Recognition* known = card != nullptr ? card->recognition() : nullptr;

    if (known == nullptr) return;

    Pane* into = workspace_.active();

    for (Pane* one : workspace_.panes())
        if (one != into) {
            into = one;

            break;
        }

    (void)workspace_.add(std::make_shared<DuplicatesCard>(files_, known->root()), *into);
    workspace_.activate(*into);
}

// "Print of the whole file": the films marked in the active folder card of a library (else the one
// under its cursor) printed whole in the background (`printed_whole`).
void LibraryDesk::printing_whole() {
    const FolderCard* card = folder_card();
    const Recognition* known = card != nullptr ? card->recognition() : nullptr;

    if (known == nullptr) return;

    std::vector<tal::Path> films;
    std::vector<tal::fs::Entry> chosen = card->marked();

    if (chosen.empty())
        if (const std::optional<tal::fs::Entry> under_cursor = card->current()) chosen.push_back(*under_cursor);

    for (const tal::fs::Entry& one : chosen)
        if (one.type == tal::fs::Type::file && video(one.where.name())) films.push_back(one.where);

    if (films.empty()) return;

    works_.run(printed_whole(card->files(), known->root(), std::move(films)));
}

// The prints of all the bytes of `films` in the library at `root` of `files`, kept with what the
// library knew of each (else what its name says) and written; the line under the panes says how
// many were printed.
tal::Task<void> LibraryDesk::printed_whole(tal::Port<tal::fs::Files> files, tal::Path root, std::vector<tal::Path> films) {
    Prints prints{files, root};
    std::size_t done = 0;

    co_await prints.read();

    for (const tal::Path& one : films) {
        Printed made;

        try {
            made.print = co_await print_of(files, one, true);
        } catch (const tal::Trouble&) {
            continue;
        }

        made.place = under(root, one);

        if (const Printed* kept = prints.at(made.place)) {
            made.title = kept->title;
            made.year = kept->year;
            made.season = kept->season;
            made.episode = kept->episode;
        } else {
            const Named name = twa::named(one, this_year(tal::Port<tal::Clock>{}));

            made.title = name.title;
            made.year = name.year;
            made.season = name.season;
            made.episode = name.episode;
        }

        made.when = std::chrono::system_clock::now();
        prints.keep(std::move(made));
        ++done;
    }

    try {
        co_await prints.write();
    } catch (const tal::Trouble&) {
    }

    summary_.text = said::prints::whole_done(std::to_string(done), std::to_string(films.size()));
}

// Takes back the entries `numbers` of the history `card` shows, one after another: each checked
// first (`unreversible`), then replayed backwards by the queue, and once all of it came back noted
// in the history as reverted (`chronicled`). The first that cannot be taken back, or does
// not come back whole, stops the rest; the card hears how it ended.
tal::Task<void> LibraryDesk::reverting(std::weak_ptr<HistoryCard> card, std::vector<std::uint64_t> numbers) {
    tal::Port<tal::fs::Files> files;
    tal::Path root;

    if (const std::shared_ptr<HistoryCard> one = card.lock()) {
        files = one->files();
        root = one->root();
    } else {
        co_return;
    }

    const std::vector<HistoryEntry> entries = co_await chronicle_of(files, root);
    std::string why;

    for (const std::uint64_t number : numbers) {
        const auto found = std::find_if(entries.begin(), entries.end(), [number](const HistoryEntry& one) { return one.number == number; });

        if (found == entries.end()) continue;

        why = co_await unreversible(files, *found);

        if (!why.empty()) break;

        Journal::Record record;

        record.act = found->act;

        for (const Operation::Trace& step : found->steps) record.steps.push_back(Journal::Step{step, false});

        const std::shared_ptr<Operation> made = operations_->replay(Operation::Kind::undo, files, found->steps, twa::described(record));
        tal::Pending<void> ended;
        const tal::Hook heard = operations_->on<tal::Changes>([made, ended](tal::Changes&) mutable {
            if (made->finished() && !ended.settled()) ended.settle();
        });

        if (!made->finished()) co_await ended.task();

        if (made->replayed().size() != found->steps.size()) {
            why = made->troubles().empty() ? said::chronicle::partly(std::to_string(made->replayed().size()), std::to_string(found->steps.size())) : made->troubles().back();

            break;
        }

        HistoryEntry back{0, std::chrono::system_clock::now(), found->act, found->steps, number};

        try {
            (void)co_await chronicled(files, root, std::move(back));
        } catch (const tal::Trouble& trouble) {
            why = trouble.what();
        }

        if (!why.empty()) break;
    }

    if (const std::shared_ptr<HistoryCard> one = card.lock()) one->reverted(why);
}

// The window that searches the sources for the item `item` of `intake` (Ctrl+F in its window), from
// what its files say while it is still to be decided, what they said of it already shown at once: the result chosen names the item
// (`Intake::identify`), and with "Choose and next" the window opens for the next item still to be
// decided, once this one closed (`searched_next`); "Type it…" asks for the title by hand over it,
// from what is typed in it (`titling`). An album is searched for as an album (`album_searched`, of
// the sources of music the screen gives, `consult`); without a source, or for the albums of an
// artist, the title is asked by hand at once.
void LibraryDesk::searched(const std::shared_ptr<Intake>& intake, std::size_t item) {
    if (intake == nullptr || item >= intake->items().size()) return;

    const Intake::Item& one = intake->items()[item];
    const bool music = intake->library().holding == Holding::music;
    const std::shared_ptr<Inquiry> inquiry = intake->recognition() != nullptr ? intake->recognition()->inquiry() : nullptr;

    if (music ? music_.empty() || one.known.albums > 0 : inquiry == nullptr) {
        titling(intake, item);

        return;
    }

    if (music) {
        album_searched(intake, item);

        return;
    }

    auto form = std::make_shared<SearchForm>(one.name, one.undecided ? one.found : one.known, intake->library().server, inquiry);
    const std::weak_ptr<SearchForm> held = form;
    const std::weak_ptr<Intake> asking = intake;

    hooks_.add(form->on<Identified>([this, asking, item](Identified& what) {
        const std::shared_ptr<Intake> owner = asking.lock();

        if (owner == nullptr) return;

        owner->identify(item, std::move(what.known));

        if (!what.next) return;

        if (const std::optional<std::size_t> next = owner->next_open(item)) works_.run(searched_next(asking, *next));
    }));
    hooks_.add(form->on<ManualAsked>([this, held, asking, item](ManualAsked& what) { titling(asking, item, what.typed, held); }));

    if (shown(form)) form->focused();
}

// The window that searches the sources of music for the album `item` of `intake`, by its artist
// and title: the release chosen names it "Artist - Album (Year)" (`Intake::name`), and the rest as
// for a film (`searched`).
void LibraryDesk::album_searched(const std::shared_ptr<Intake>& intake, std::size_t item) {
    const Intake::Item& one = intake->items()[item];
    auto inquiry = std::make_shared<Inquiry>(intake->files(), intake->root(), music_);
    auto form = std::make_shared<AlbumSearchForm>(one.name, AlbumClues{one.known.artist, one.known.name.title, one.known.name.year, {}}, inquiry);
    const std::weak_ptr<AlbumSearchForm> held = form;
    const std::weak_ptr<Intake> asking = intake;

    hooks_.add(form->on<AlbumIdentified>([this, asking, item](AlbumIdentified& what) {
        const std::shared_ptr<Intake> owner = asking.lock();

        if (owner == nullptr) return;

        const AlbumRelease& release = what.release;
        const std::optional<int> year = release.first_year ? release.first_year : release.year;

        (void)owner->name(item, release.artist + " - " + release.title + (year ? " (" + std::to_string(*year) + ")" : std::string{}), false);

        if (!what.next) return;

        if (const std::optional<std::size_t> next = owner->next_open(item)) works_.run(searched_next(asking, *next));
    }));
    hooks_.add(form->on<ManualAsked>([this, held, asking, item](ManualAsked&) {
        if (const std::shared_ptr<AlbumSearchForm> window = held.lock()) window->close();

        titling(asking, item);
    }));

    if (shown(form)) form->focused();
}

// The window that searches the sources for the item `item` of `intake`, once the one before closed.
tal::Task<void> LibraryDesk::searched_next(std::weak_ptr<Intake> intake, std::size_t item) {
    co_await tal::after(std::chrono::milliseconds{0});

    if (const std::shared_ptr<Intake> one = intake.lock()) searched(one, item);
}

// The title and year of the item `item` of `intake` asked by hand (Enter in its window, or "Type
// it…" of the search over it, `over`), holding `typed`: set there (`Intake::name`), or the window
// says that it wants a year and stays (an album wants none). Over the search, it goes back to it in
// place of cancelling, and setting the title closes that too.
void LibraryDesk::titling(std::weak_ptr<Intake> intake, std::size_t item, std::string typed, std::weak_ptr<tal::Window> over) {
    const std::shared_ptr<Intake> one = intake.lock();

    if (one == nullptr || item >= one->items().size()) return;

    auto form = std::make_shared<TitleForm>(one->items()[item].name, std::move(typed), !over.expired());
    const std::weak_ptr<TitleForm> held = form;

    hooks_.add(form->on<TitleGiven>([intake, held, item, over](TitleGiven& what) {
        const std::shared_ptr<TitleForm> window = held.lock();
        const std::shared_ptr<Intake> asked = intake.lock();

        if (window == nullptr || asked == nullptr) return;

        if (!asked->name(item, what.text)) {
            window->refused(said::tidy::unparsed());

            return;
        }

        window->close();

        if (const std::shared_ptr<tal::Window> searching = over.lock()) searching->close();
    }));

    if (shown(form)) form->focused();
}

// Alt+B: a card in the active pane that founds a library on the folder of its folder card (none
// without one); it closes itself once the library is founded.
void LibraryDesk::founding() {
    Pane* pane = workspace_.active();
    const auto* card = pane != nullptr ? dynamic_cast<const FolderCard*>(pane->card()) : nullptr;

    if (card == nullptr || card->computer()) return;

    (void)workspace_.add(std::make_shared<FoundingCard>(files_, card->folder()), *pane);
}

// Takes back the entries `numbers` of the history `card` shows, in the background (`reverting`).
void LibraryDesk::revert(std::shared_ptr<HistoryCard> card, std::vector<std::uint64_t> numbers) { works_.run(reverting(std::move(card), std::move(numbers))); }

}
