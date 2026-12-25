#include "librarydesk.hpp"

#include <algorithm>
#include <chrono>
#include <string>
#include <utility>

#include "tal/clock.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"
#include "tal/trouble.hpp"

#include "backedfiles.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "founding.hpp"
#include "item.hpp"
#include "library.hpp"
#include "options.hpp"
#include "said.hpp"

namespace twa {

// The library of the active folder card, for the screen, through `files`: its review, the card of
// its history, a library founded, and entries of its history taken back through the queue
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

// The history of the library the active folder card shows (`show_history` of its root); nothing
// outside a library.
void LibraryDesk::show_history() {
    const FolderCard* card = folder_card();
    const Recognition* known = card != nullptr ? card->recognition() : nullptr;

    if (known != nullptr) show_history(known->root());
}

// The pane a card of the library goes into: one other than the active one when there is one, else
// the active one; none without panes.
Pane* LibraryDesk::pane_beside() const {
    Pane* into = workspace_.active();

    for (Pane* one : workspace_.panes())
        if (one != into) return one;

    return into;
}

// The history of the library at `root` (`HistoryCard`), in a pane other than the active one when
// there is one, which becomes active.
void LibraryDesk::show_history(const tal::Path& root) {
    Pane* into = pane_beside();

    if (into == nullptr) return;

    (void)workspace_.add(std::make_shared<HistoryCard>(files_, root), *into);
    workspace_.activate(*into);
}

// "Trash…": the trash of the library the active folder card shows (`library_trash`), as a folder
// card that shows it as a trash, beside it as the history is (`pane_beside`), the order `usual` for
// the folders it goes on to. The trash is made first when the library has none yet, so that the
// card follows what comes into it; nothing outside a library.
tal::Task<void> LibraryDesk::show_trash(Sorting usual) {
    const FolderCard* card = folder_card();
    const Recognition* known = card != nullptr ? card->recognition() : nullptr;

    if (known == nullptr) co_return;

    const tal::Path trash = library_trash(known->root());

    try {
        tal::Task<void> making = files_->make(trash);

        co_await std::move(making);
    } catch (const tal::Trouble&) {
    }

    Pane* into = pane_beside();

    if (into == nullptr) co_return;

    (void)workspace_.add(std::make_shared<FolderCard>(files_, trash, usual), *into);
    workspace_.activate(*into);
}

// Takes back the entries `numbers` of the history `card` shows, one after another: each checked
// first (`unreversible`), then replayed backwards by the queue, and once all of it came back noted
// in the history as reverted (`chronicled`). The first that cannot be taken back, or does
// not come back whole, stops the rest; the card hears how it ended.
tal::Task<void> LibraryDesk::revert_entries(std::weak_ptr<HistoryCard> card, std::vector<std::uint64_t> numbers) {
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
            const tal::Port<tal::fs::Files> backed{std::make_shared<BackedFiles>(files, operations_->elevation())};

            (void)co_await chronicled(backed, root, std::move(back));
        } catch (const tal::Trouble& trouble) {
            why = trouble.what();
        }

        if (!why.empty()) break;
    }

    if (const std::shared_ptr<HistoryCard> one = card.lock()) one->take_revert(why);
}

// Alt+B: a card in the active pane that founds a library on the folder of its folder card (none
// without one); it closes itself once the library is founded.
void LibraryDesk::open_founding() {
    Pane* pane = workspace_.active();
    const auto* card = pane != nullptr ? dynamic_cast<const FolderCard*>(pane->card()) : nullptr;

    if (card == nullptr || card->computer()) return;

    (void)workspace_.add(std::make_shared<FoundingCard>(files_, card->folder()), *pane);
}

// "Remove the library…" in the options of the library at `root`: the last window, once what lies
// in its trash is known (`ask_removal`).
void LibraryDesk::ask_unfounding(tal::Path root) { works_.run(ask_removal(std::move(root))); }

// What the trash of the library at `root` holds (how many things, how many bytes) and whether its
// place is on the network, where there is no trash of the system; then the last window
// (`RemovalForm`, class "error"): the files stay, the library goes, `.twa` into the trash of the
// system (whence it can be brought back), or for good where there is none, as the window says. Only
// the library's name typed lets Remove remove it (`remove_library`).
tal::Task<void> LibraryDesk::ask_removal(tal::Path root) {
    std::size_t thrown = 0;
    std::uint64_t bytes = 0;
    bool erasing = false;

    try {
        const std::optional<tal::fs::Entry> there = co_await files_->look(library_trash(root));

        if (there) {
            thrown = (co_await files_->list(library_trash(root))).size();

            for (const tal::fs::Entry& one : co_await files_->walk(library_trash(root)))
                if (one.type == tal::fs::Type::file) bytes += one.size;
        }
    } catch (const tal::Trouble&) {
        thrown = 0;
    }

    try {
        erasing = (co_await files_->volume(root)).remote;
    } catch (const tal::Trouble&) {
    }

    const std::string name{root.name()};
    std::vector<std::string> lines{said::library::remove_asked(name)};

    if (thrown > 0) lines.push_back(said::library::remove_held(said::aged::count(thrown, std::to_string(thrown)), tal::text::size(bytes)));

    lines.push_back(erasing ? said::library::remove_erase() : said::library::remove_trash());

    auto form = std::make_shared<RemovalForm>(name, lines);

    hooks_.add(form->on<RemovalConfirmed>([this, root, erasing](RemovalConfirmed&) { works_.run(remove_library(root, erasing)); }));

    if (open_window(form)) form->focus_first();
}

// Removes the library at `root`: `.twa` with all it holds (its settings, history, prints and trash)
// into the trash of the system, or for good when `erasing`; the files of the library stay. The
// folder cards in it read it again and no longer show a library, and the options look at it anew.
// What fails is said in a window, and the library stays.
tal::Task<void> LibraryDesk::remove_library(tal::Path root, bool erasing) {
    std::string trouble;

    try {
        if (erasing) co_await files_->remove(root / std::string{den}, tal::fs::Removing{false, true});
        else (void)co_await files_->trash(root / std::string{den});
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
    (void)open_window(told_on);
}

// Takes back the entries `numbers` of the history `card` shows, in the background (`revert_entries`).
void LibraryDesk::revert(std::shared_ptr<HistoryCard> card, std::vector<std::uint64_t> numbers) { works_.run(revert_entries(std::move(card), std::move(numbers))); }

}
