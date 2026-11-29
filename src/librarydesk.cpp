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

namespace twa {

// The library of the active folder card, for the screen, through `files`: the cards of its tidying,
// history and duplicates, the prints of its films (said in `summary`, the line under the panes), a
// title asked for an item of its tidying, a library founded, and entries of its history taken back
// through the queue `operations`.
LibraryDesk::LibraryDesk(tal::Port<tal::fs::Files> files, Workspace& workspace, std::shared_ptr<Operations> operations, tal::Label& summary)
    : ScreenPart(workspace), files_(std::move(files)), operations_(std::move(operations)), summary_(summary) {}

// Whether the active card is a folder card in a library (one of the old twa's or a broken one too,
// whose options say what is wrong): Library → Options of the library goes only there.
bool LibraryDesk::shelved() const {
    const FolderCard* card = folder_card();

    return card != nullptr && card->shelf() != Found::none;
}

// Whether the active card is a folder card of a library of films that has recognized all its
// entries: Library → Tidy goes only there.
bool LibraryDesk::tidiable() const {
    const FolderCard* card = folder_card();
    const Recognition* known = card != nullptr ? card->recognition() : nullptr;

    return known != nullptr && !known->running() && known->counted(Standing::waiting) == 0;
}

// Alt+U: the tidying of the folder of the library the active folder card shows (`TidyCard`), in a
// pane other than the active one when there is one, which becomes active; its items are what the
// card has recognized there. Nothing for a card outside a library, or one that has not
// recognized everything yet.
void LibraryDesk::tidying() {
    if (!tidiable()) return;

    const Recognition* known = folder_card()->recognition();

    std::vector<TidyCard::Item> items;

    for (const auto& [name, one] : known->all()) {
        const tal::Path where = known->folder() / name;

        items.push_back(TidyCard::Item{name, where, one.now != under(known->root(), where), one});
    }

    Pane* into = workspace_.active();

    for (Pane* one : workspace_.panes())
        if (one != into) {
            into = one;

            break;
        }

    auto made = std::make_shared<TidyCard>(files_, known->root(), known->library(), std::move(items), known->inquiry());

    (void)workspace_.add(made, *into);
    workspace_.activate(*into);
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

// A title asked for the item `item` of the tidying in the active pane: the window of its title
// and year, which sets it there, or says that it wants a year and stays (an album wants none:
// "Artist - Album", the year when it is known).
void LibraryDesk::titling(const std::string& item) {
    auto form = std::make_shared<TitleForm>(item);
    const std::weak_ptr<TitleForm> held = form;

    hooks_.add(form->on<TitleGiven>([this, held](TitleGiven& what) {
        const std::shared_ptr<TitleForm> window = held.lock();
        Pane* pane = workspace_.active();
        auto* card = pane != nullptr ? dynamic_cast<TidyCard*>(pane->card()) : nullptr;

        if (window == nullptr || card == nullptr) return;

        const Named given = twa::named(tal::Path{what.text + ".mkv"}, this_year(tal::Port<tal::Clock>{}));

        if (given.title.empty() || (!given.year && card->library().holding == Holding::films)) {
            window->refused(said::tidy::unparsed());

            return;
        }

        window->close();
        card->name(window->name(), what.text);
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
