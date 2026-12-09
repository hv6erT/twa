#include "librarydesk.hpp"

#include <algorithm>
#include <chrono>
#include <string>
#include <utility>

#include "tal/clock.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"
#include "tal/trouble.hpp"

#include "folder.hpp"
#include "forms.hpp"
#include "founding.hpp"
#include "item.hpp"
#include "library.hpp"
#include "options.hpp"
#include "said.hpp"
#include "intake.hpp"
#include "intakeform.hpp"
#include "episodes.hpp"
#include "tidying.hpp"

namespace twa {

// The library of the active folder card, for the screen, through `files`: its review, the card of
// its history, a search of the sources or a title asked for an item of a window of what comes in
// or of the review, a library founded, and entries of its history taken back through the queue
// `operations`.
LibraryDesk::LibraryDesk(tal::Port<tal::fs::Files> files, Workspace& workspace, std::shared_ptr<Operations> operations)
    : ScreenPart(workspace), files_(std::move(files)), operations_(std::move(operations)) {}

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

// The title and year of the item `item` of `intake` asked by hand (Enter in its window without a
// source to search, or "Type it…" of the search over it, `over`), holding `typed`: set there (`Intake::name`), or the window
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

// "Remove the library…" in the options of the library at `root`: the window that asks first, once
// what lies in its trash is known (`unfound_asked`).
void LibraryDesk::unfounding(tal::Path root) { works_.run(unfound_asked(std::move(root))); }

// What the trash of the library at `root` holds (how many things, how many bytes) and whether its
// place is on the network, where there is no trash of the system; then the window (class "error")
// that asks whether to remove the library: the files stay, `.twa` goes, its trash into the trash of
// the system, or for good where there is none, as the window says. Remove (the primary button)
// removes it (`unfounded`); Cancel stands first.
tal::Task<void> LibraryDesk::unfound_asked(tal::Path root) {
    std::vector<tal::fs::Entry> thrown;
    std::uint64_t bytes = 0;
    bool erasing = false;

    try {
        const std::optional<tal::fs::Entry> there = co_await files_->look(library_trash(root));

        if (there) {
            thrown = co_await files_->list(library_trash(root));

            for (const tal::fs::Entry& one : co_await files_->walk(library_trash(root)))
                if (one.type == tal::fs::Type::file) bytes += one.size;
        }
    } catch (const tal::Trouble&) {
        thrown.clear();
    }

    try {
        erasing = (co_await files_->volume(root)).remote;
    } catch (const tal::Trouble&) {
    }

    std::string text = said::library::remove_asked(std::string{root.name()});

    if (!thrown.empty()) {
        const std::string many = said::aged::count(thrown.size(), std::to_string(thrown.size()));

        text += "\n" + (erasing ? said::library::remove_erase(many, tal::text::size(bytes)) : said::library::remove_trash(many, tal::text::size(bytes)));
    }

    auto remove = std::make_shared<tal::Action>(said::forms::remove());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    auto question = std::make_shared<tal::Message>(said::library::remove_title(), text, std::vector<std::shared_ptr<tal::Action>>{remove, cancel});

    question->add_class("error");
    primary(*question, *remove);
    hooks_.add(remove->on<tal::Run>([this, root, thrown, erasing](tal::Run&) { works_.run(unfounded(root, thrown, erasing)); }));

    if (shown(question))
        if (tal::Button* kept = button_of(*question, *cancel)) hooks_.add(standing(*question, *kept));
}

// Removes the library at `root`: what its trash held (`thrown`) into the trash of the system, or
// for good when `erasing`, then `.twa` with all it holds; the files of the library stay. The
// folder cards in it read it again and no longer show a library, and the options look at it anew.
// What fails stops the rest and is said in a window; the library stays as far as it was not taken.
tal::Task<void> LibraryDesk::unfounded(tal::Path root, std::vector<tal::fs::Entry> thrown, bool erasing) {
    std::string trouble;

    try {
        for (const tal::fs::Entry& one : thrown) {
            if (erasing) co_await files_->remove(one.where, tal::fs::Removing{false, true});
            else (void)co_await files_->trash(one.where);
        }

        co_await files_->remove(root / std::string{den}, tal::fs::Removing{false, true});
    } catch (const tal::Trouble& why) {
        trouble = why.what();
    }

    for (Card* one : workspace_.cards()) {
        if (auto* folder = dynamic_cast<FolderCard*>(one); folder != nullptr && !folder->computer() && folder->folder().within(root)) folder->reread();
        else if (auto* options = dynamic_cast<OptionsCard*>(one)) options->relook();
    }

    if (trouble.empty()) co_return;

    auto ok = std::make_shared<tal::Action>("OK");
    auto told_on = std::make_shared<tal::Message>(said::library::remove_title(), said::library::unremoved(std::string{root.name()}, trouble), std::vector<std::shared_ptr<tal::Action>>{ok});

    told_on->add_class("error");
    (void)shown(told_on);
}

// Takes back the entries `numbers` of the history `card` shows, in the background (`reverting`).
void LibraryDesk::revert(std::shared_ptr<HistoryCard> card, std::vector<std::uint64_t> numbers) { works_.run(reverting(std::move(card), std::move(numbers))); }

}
