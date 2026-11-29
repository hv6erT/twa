#include "foldershelf.hpp"

#include <utility>

#include "tal/trouble.hpp"

#include "card.hpp"

namespace twa {

// The library of a folder card: whether the folder shown lies in one, its entries (`entries`, the
// card's, which outlive this) recognized in the background, what a tidying that stopped and the
// trash of the library ask, through `files`. It tells `Reshelved` when the card is to show its rows
// anew, tell them changed or read its folder again, `Restated` when what it says changes,
// `Tallied` as the recognition goes on and `Tidied` when a tidying that stopped is finished.
FolderShelf::FolderShelf(tal::Port<tal::fs::Files> files, const std::vector<tal::fs::Entry>& entries) : files_(std::move(files)), entries_(entries) {}

// Finds whether `folder`, just read, lies in a library (`shelved`), what was found before given up.
void FolderShelf::shelve(tal::Path folder) {
    ++generation_;
    folder_ = folder;
    shelves_.run(shelved(std::move(folder), generation_));
}

// The card goes to another folder: what was being found of the one before is given up.
void FolderShelf::left() { ++generation_; }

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
void FolderShelf::reading(Reads how) {
    at_once_ = how;

    if (recognition_ != nullptr) recognition_->reads(how);
}

// Finds whether `folder` lies in a library (what was found kept, `found`) and, when it does,
// recognizes the entries in the background (`Recognition`, the one there was for the same library
// going on; the sources asked in a library of films only), the card showing the columns of a
// library (`Reshelved`) and telling `Tallied` as the recognition goes; else the card shows plain
// entries again. Then finds a tidying that stopped there and what lies in its trash past its days.
// Nothing once the card went elsewhere (`generation`).
tal::Task<void> FolderShelf::shelved(tal::Path folder, std::uint64_t generation) {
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
        rang(Reshelved::What::rows);
        restated();
        tallied();

        co_return;
    }

    if (recognition_ == nullptr || !recognition_->root().same(found->first)) {
        recognition_ = std::make_shared<Recognition>(files_, found->first, found->second.library);
        recognition_->reads(at_once_);
        recognizing_ = recognition_->on<Recognizing>([this](Recognizing&) { recognized(); });
        sift_.reset();

        if (found->second.library.holding == Holding::films) recognition_->consult(sources_);
    }

    recognition_->start(folder_, entries_, std::exchange(again_, false));
    rang(Reshelved::What::rows);
    restated();

    if (postponed_ || resuming_) co_return;

    const tal::Path root = recognition_->root();
    std::optional<TidyLog> log = co_await pending_tidy(files_, root);

    if (generation != generation_ || recognition_ == nullptr || !recognition_->root().same(root)) co_return;

    interrupted_ = log ? std::make_shared<TidyLog>(std::move(*log)) : nullptr;
    restated();

    const int days = found->second.library.trash_days;

    if (interrupted_ != nullptr || spared_->contains(root.text()) || days <= 0) {
        if (aged_) {
            aged_.reset();
            restated();
        }

        co_return;
    }

    Aged aged = co_await aged_in_trash(files_, root, days);

    if (generation != generation_ || recognition_ == nullptr || !recognition_->root().same(root)) co_return;

    aged_ = aged.entries.empty() ? std::nullopt : std::optional<Aged>{std::move(aged)};
    restated();
}

// "Erase for good": what lay in the library's trash past its days goes for good (`erased_aged`).
void FolderShelf::erase_aged() {
    if (!aged_ || erasing_) return;

    erasing_ = true;
    restated();
    resumes_.run(erased_aged(*aged_));
}

// "Later": the card no longer says what lies in the library's trash, and no card asks again of
// this library until twa starts anew.
void FolderShelf::spare_aged() {
    if (!aged_ || erasing_ || recognition_ == nullptr) return;

    spared_->insert(recognition_->root().text());
    aged_.reset();
    restated();
}

// The libraries whose trash no card asks about any more in this run, `roots`, shared with the other
// cards.
void FolderShelf::spare(std::shared_ptr<std::set<std::string>> roots) {
    if (roots != nullptr) spared_ = std::move(roots);
}

// Erases `aged` for good (`trash_emptied`), then the card says nothing more of it.
tal::Task<void> FolderShelf::erased_aged(Aged aged) {
    (void)co_await trash_emptied(files_, std::move(aged));

    erasing_ = false;
    aged_.reset();
    restated();
}

// "Finish": carries out the rest of the tidying that stopped (`carried_out`), told to the journal
// (`Tidied`) once done.
void FolderShelf::resume() {
    if (interrupted_ == nullptr || resuming_) return;

    resuming_ = true;
    restated();
    resumes_.run(resumed(true));
}

// "Undo": takes back what the tidying that stopped did (`taken_back`).
void FolderShelf::take_back() {
    if (interrupted_ == nullptr || resuming_) return;

    resuming_ = true;
    restated();
    resumes_.run(resumed(false));
}

// "Later": the card no longer says that the tidying stopped; it stays in the library for later.
void FolderShelf::postpone() {
    if (interrupted_ == nullptr || resuming_) return;

    interrupted_.reset();
    postponed_ = true;
    restated();
}

// Finishes the tidying that stopped (`forward`), or takes it back; then the card reads its folder
// again (`Reshelved`). One that stops again says so anew.
tal::Task<void> FolderShelf::resumed(bool forward) {
    const std::shared_ptr<TidyLog> log = interrupted_;
    const tal::Path root = recognition_ != nullptr ? recognition_->root() : folder_;
    std::vector<Operation::Trace> traces;
    bool went = true;

    try {
        if (forward) traces = co_await carried_out(files_, root, log);
        else co_await taken_back(files_, root, log);
    } catch (const tal::Trouble&) {
        went = false;
    }

    resuming_ = false;

    if (went) {
        interrupted_.reset();

        if (forward) {
            Tidied tidied{std::move(traces), log->shelving};

            bell_.ring(tidied);
        }
    }

    restated();
    rang(Reshelved::What::folder);
}

// The recognition went on: every row shows anew, the rows sifted by a state sifted again, and
// `Tallied` is told.
void FolderShelf::recognized() {
    rang(sift_ ? Reshelved::What::rows : Reshelved::What::retold);
    tallied();
}

// Shows only the entries that stand as `one` (a click on a count of the library), or all again
// for none or the same once more; `Tallied` is told.
void FolderShelf::sift(std::optional<Standing> one) {
    if (recognition_ == nullptr) return;

    sift_ = one == sift_ ? std::nullopt : one;
    rang(Reshelved::What::rows);
    tallied();
}

// Gives up the recognition in the background, or asking the sources; what waits stays waiting, what
// the sources answered stays.
void FolderShelf::unrecognized() {
    if (recognition_ != nullptr) recognition_->stop();
}

// Tells `Reshelved` with `what`.
void FolderShelf::rang(Reshelved::What what) {
    Reshelved made{what};

    bell_.ring(made);
}

// Tells `Restated`.
void FolderShelf::restated() {
    Restated made;

    bell_.ring(made);
}

// Tells `Tallied`.
void FolderShelf::tallied() {
    Tallied made;

    bell_.ring(made);
}

}
