#include "foldershelf.hpp"

#include <utility>

#include "tal/trouble.hpp"

#include "card.hpp"

namespace twa {

// The library of a folder card: whether the folder shown lies in one, its entries (`entries`, the
// card's, which outlive this) recognized in the background, what a tidying that stopped and the
// trash of the library ask, through `files`. It tells `Reshelved` when the card is to show its rows
// anew, tell them changed or read its folder again, `Restated` when what it says changes,
// `Tallied` as the recognition goes on and `FinishAsked` when a tidying or a coming in that stopped
// is to be finished or taken back.
FolderShelf::FolderShelf(tal::Port<tal::fs::Files> files, const std::vector<tal::fs::Entry>& entries) : files_(std::move(files)), entries_(entries) {}

// Finds whether `folder`, just read, lies in a library (`find_library`), what was found before given up.
void FolderShelf::shelve(tal::Path folder) {
    ++generation_;
    folder_ = folder;
    shelves_.run(find_library(std::move(folder), generation_));
}

// The card goes to another folder: what was being found of the one before is given up.
void FolderShelf::leave() { ++generation_; }

// Whether the card shows `one`: every entry, or with a state sifted (`sift`) those that stand so.
bool FolderShelf::admits(const tal::fs::Entry& one) const {
    if (!sift_ || recognition_ == nullptr) return true;

    const Recognized* known = recognition_->of(one.where.name());

    return known != nullptr && known->standing == *sift_;
}

// The sources a library of films shown asks of what its disk does not settle, in their order; none
// asks nothing.
void FolderShelf::consult(std::vector<std::shared_ptr<Source>> sources) {
    if (sources == sources_) return;

    sources_ = std::move(sources);

    if (recognition_ != nullptr) recognition_->consult(sources_);
}

// "Ask the sources again": what the library shown is not certain of, asked anew past the answers
// kept.
void FolderShelf::ask_again() {
    if (recognition_ != nullptr) recognition_->ask_again();
}

// How many entries the recognition of a library reads at once, on this computer and on the
// network, from now on.
void FolderShelf::set_reads(Reads how) {
    at_once_ = how;

    if (recognition_ != nullptr) recognition_->set_reads(how);
}

// Finds whether `folder` lies in a library (what was found kept, `found`) and, when it does,
// recognizes the entries in the background (`Recognition`, the one there was for the same library
// going on; the sources asked in a library of films only), the card showing the columns of a
// library (`Reshelved`) and telling `Tallied` as the recognition goes; else the card shows plain
// entries again. Then finds a tidying that stopped there and what lies in its trash past its days.
// Nothing once the card went elsewhere (`generation`).
tal::Task<void> FolderShelf::find_library(tal::Path folder, std::uint64_t generation) {
    std::optional<std::pair<tal::Path, Shelf>> found;

    if (!folder.empty()) {
        try {
            found = co_await shelf_of(files_, folder);
        } catch (const tal::Trouble&) {
        }
    }

    if (generation != generation_) co_return;

    found_ = found ? found->second.found : Found::none;

    const bool library = found && found->second.found == Found::library;

    if (!library) {
        again_ = false;

        if (recognition_ == nullptr) co_return;

        recognition_.reset();
        recognizing_ = tal::Hook{};
        sift_.reset();
        tell_reshelved(Reshelved::What::rows);
        tell_restated();
        tell_tallied();

        co_return;
    }

    if (recognition_ == nullptr || !recognition_->root().same(found->first)) {
        recognition_ = std::make_shared<Recognition>(files_, found->first, found->second.library);
        recognition_->set_reads(at_once_);
        recognizing_ = recognition_->on<Recognizing>([this](Recognizing&) { take_recognition(); });
        sift_.reset();

        if (found->second.library.holding == Holding::films) recognition_->consult(sources_);
    }

    recognition_->start(folder_, entries_, std::exchange(again_, false));
    tell_reshelved(Reshelved::What::rows);
    tell_restated();

    if (postponed_) co_return;

    const tal::Path root = recognition_->root();
    std::optional<TidyLog> log = co_await pending_tidy(files_, root);

    if (generation != generation_ || recognition_ == nullptr || !recognition_->root().same(root)) co_return;

    interrupted_ = log && !held_->contains(root.text()) ? std::make_shared<TidyLog>(std::move(*log)) : nullptr;
    tell_restated();

    const int days = found->second.library.trash_days;

    if (interrupted_ != nullptr || spared_->contains(root.text()) || days <= 0) {
        if (aged_) {
            aged_.reset();
            tell_restated();
        }

        co_return;
    }

    Aged aged = co_await aged_in_trash(files_, root, days);

    if (generation != generation_ || recognition_ == nullptr || !recognition_->root().same(root)) co_return;

    aged_ = aged.entries.empty() ? std::nullopt : std::optional<Aged>{std::move(aged)};
    tell_restated();
}

// "Erase for good": what lay in the library's trash past its days goes for good (`erase_for_good`).
void FolderShelf::erase_aged() {
    if (!aged_ || erasing_) return;

    erasing_ = true;
    tell_restated();
    erases_.run(erase_for_good(*aged_));
}

// "Later": the card no longer says what lies in the library's trash, and no card asks again of
// this library until twa starts anew.
void FolderShelf::spare_aged() {
    if (!aged_ || erasing_ || recognition_ == nullptr) return;

    spared_->insert(recognition_->root().text());
    aged_.reset();
    tell_restated();
}

// The libraries whose trash no card asks about any more in this run, `roots`, shared with the other
// cards.
void FolderShelf::spare(std::shared_ptr<std::set<std::string>> roots) {
    if (roots != nullptr) spared_ = std::move(roots);
}

// The libraries whose log of a coming in or a tidying an operation of the queue holds now, `roots`,
// shared with the other cards: such a log is not one that stopped.
void FolderShelf::hold(std::shared_ptr<const std::set<std::string>> roots) {
    if (roots != nullptr) held_ = std::move(roots);
}

// Erases `aged` for good (`trash_emptied`), then the card says nothing more of it.
tal::Task<void> FolderShelf::erase_for_good(Aged aged) {
    (void)co_await trash_emptied(files_, std::move(aged));

    erasing_ = false;
    aged_.reset();
    tell_restated();
}

// "Finish": asks for the rest of the tidying or the coming in that stopped to be carried out by
// the queue (`FinishAsked`); the card says no more of it meanwhile.
void FolderShelf::resume() {
    if (interrupted_ == nullptr || recognition_ == nullptr) return;

    FinishAsked asked{files_, recognition_->root(), std::exchange(interrupted_, nullptr), true};

    tell_restated();
    bell_.ring(asked);
}

// "Undo": asks for what the tidying or the coming in that stopped did to be taken back by the queue
// (`FinishAsked`); the card says no more of it meanwhile.
void FolderShelf::take_back() {
    if (interrupted_ == nullptr || recognition_ == nullptr) return;

    FinishAsked asked{files_, recognition_->root(), std::exchange(interrupted_, nullptr), false};

    tell_restated();
    bell_.ring(asked);
}

// "Later": the card no longer says that the tidying stopped; it stays in the library for later.
void FolderShelf::postpone() {
    if (interrupted_ == nullptr) return;

    interrupted_.reset();
    postponed_ = true;
    tell_restated();
}

// The recognition went on: every row shows anew, the rows sifted by a state sifted again, and
// `Tallied` is told.
void FolderShelf::take_recognition() {
    tell_reshelved(sift_ ? Reshelved::What::rows : Reshelved::What::retold);
    tell_tallied();
}

// Shows only the entries that stand as `one` (a click on a count of the library), or all again
// for none or the same once more; `Tallied` is told.
void FolderShelf::sift(std::optional<Standing> one) {
    if (recognition_ == nullptr) return;

    sift_ = one == sift_ ? std::nullopt : one;
    tell_reshelved(Reshelved::What::rows);
    tell_tallied();
}

// Gives up the recognition in the background, or asking the sources; what waits stays waiting, what
// the sources answered stays.
void FolderShelf::give_up_recognition() {
    if (recognition_ != nullptr) recognition_->stop();
}

// Tells `Reshelved` with `what`.
void FolderShelf::tell_reshelved(Reshelved::What what) {
    Reshelved made{what};

    bell_.ring(made);
}

// Tells `Restated`.
void FolderShelf::tell_restated() {
    Restated made;

    bell_.ring(made);
}

// Tells `Tallied`.
void FolderShelf::tell_tallied() {
    Tallied made;

    bell_.ring(made);
}

}
