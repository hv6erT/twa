#include "screen.hpp"

#include <algorithm>
#include <memory>
#include <utility>

#include "tal/clock.hpp"
#include "tal/layout.hpp"
#include "tal/trouble.hpp"

#include "archiving.hpp"
#include "evidence.hpp"
#include "imdbsource.hpp"
#include "library.hpp"
#include "mediasaid.hpp"
#include "shelving.hpp"
#include "tidying.hpp"
#include "item.hpp"
#include "trashledger.hpp"
#include "nfo.hpp"
#include "reviewreading.hpp"
#include "said.hpp"
#include "seeking.hpp"
#include "web.hpp"

namespace twa {

namespace {

// The library `folder` lies in, read from the disk (`shelf_of`); none too when it cannot be read.
tal::Task<std::optional<std::pair<tal::Path, Shelf>>> shelf_told(tal::Port<tal::fs::Files> files, tal::Path folder) {
    try {
        co_return co_await shelf_of(files, folder);
    } catch (const tal::Trouble&) {
        co_return std::nullopt;
    }
}

}

// Entries `entries` copied or moved (`kind`) through `files` into the folder `to`: those of the
// system's trash or of a library's trash straight into the queue, given back there (a move) or
// copied under the names they had; into the trash, thrown away as by Del (`FileActions::trash`);
// into a library (of films, asking the sources; of music, by the tags), from one folder outside it,
// the window of their coming in (`IntakeForm`; of memories, by days, `MemoryForm`), every entry
// weighed there before anything moves; anything else straight into the queue as before. A move of
// the `.twa` of a library asks first (`FileActions::ask_about_den`). Nothing goes into what the
// queue works on (`Operations::encloses`), and nothing it works on moves or comes into a library
// (`Operations::occupies`). Into an archive, or moved out of one, the archive is written anew
// (`Operations::rewrite`). The clashes of an operation put straight into the queue are settled
// ahead as `clashing` says, when it does (`Operation::settle_clashes`).
tal::Task<void> Screen::take_arrival(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to, std::optional<Answer> clashing) {
    if (operations_->encloses(to)) co_return;

    // A copy out of an archive locked by a password asks for it first, and the copy holds the key
    // to the archive while it lasts.
    tal::fs::Archives::Key key;

    if (kind == Operation::Kind::copy && !entries.empty() && within_archive(entries.front().where)) {
        Clearance clearance = co_await locks_->unlock_chosen(files, entries);

        if (!clearance.cleared) co_return;

        key = std::move(clearance.key);
    }

    if (kind == Operation::Kind::move) std::erase_if(entries, [this](const tal::fs::Entry& one) { return operations_->occupies(one.where); });

    if (to == trash_place()) {
        actions_->trash(std::move(files), std::move(entries), false, false);

        co_return;
    }

    std::vector<tal::fs::Binned> binned;

    if (trash_ != nullptr)
        std::erase_if(entries, [this, &binned](const tal::fs::Entry& one) {
            std::optional<tal::fs::Binned> held = trash_->held_at(one.where);

            if (held) binned.push_back(std::move(*held));

            return held.has_value();
        });

    // Those of the trash of a library likewise, by what the trash and its ledger tell of them.
    if (const std::optional<tal::Path> root = entries.empty() ? std::nullopt : library_of_aside(entries.front().where)) {
        std::vector<tal::fs::Binned> held;

        try {
            tal::Task<std::vector<tal::fs::Binned>> holding = held_aside(files, *root);

            held = co_await std::move(holding);
        } catch (const tal::Trouble&) {
        }

        std::erase_if(entries, [&held, &binned](const tal::fs::Entry& one) {
            const auto found = std::find_if(held.begin(), held.end(), [&one](const tal::fs::Binned& kept) { return kept.trashed.kept.same(one.where); });

            if (found != held.end()) binned.push_back(*found);

            return found != held.end();
        });
    }

    if (!binned.empty()) {
        const std::shared_ptr<Operation> made = operations_->add(kind == Operation::Kind::move ? Operation::Kind::restore : Operation::Kind::copy, files, std::move(binned), to);

        if (made != nullptr && clashing) made->settle_clashes(*clashing);
    }

    if (entries.empty()) co_return;

    // Into an archive: written anew with what comes (moved within it: renamed into its place); a
    // move out of an archive: unpacked, then removed from it. An archive of a format twa does not
    // write says so.
    const bool into_archive = archive_named(to) || within_archive(to);
    const bool out_of_archive = kind == Operation::Kind::move && within_archive(entries.front().where);

    if (into_archive || out_of_archive) {
        // An archive locked even against listing opens only with its password, asked for here; the
        // key lasts until the operation holds it.
        const tal::Path inside_it = into_archive ? to : entries.front().where;
        const Clearance opening = co_await locks_->unlock_whole(files, archive_along(inside_it).value_or(inside_it));

        if (!opening.cleared) co_return;

        std::optional<tal::archive::Archive> archive;

        try {
            archive = co_await archive_of(files, inside_it);
        } catch (const tal::Trouble&) {
        }

        if (archive) {
            if (!archive->writable()) {
                actions_->say_read_only(archive->where());

                co_return;
            }

            if (operations_->occupies(archive->where())) co_return;

            const tal::Path place = archive->where();
            Rewrite job{place};
            const bool inside = std::all_of(entries.begin(), entries.end(), [&place](const tal::fs::Entry& one) { return one.where.within(place); });

            if (into_archive && kind == Operation::Kind::move && inside) {
                const tal::Path folder = inner_of(*archive, to);

                for (const tal::fs::Entry& one : entries) job.changes.push_back(tal::archive::Change{tal::archive::Change::Kind::rename, inner_of(*archive, one.where), {}, folder / std::string{one.where.name()}});

                job.touched = std::move(entries);
            } else if (into_archive) {
                job.added = std::move(entries);
                job.into = inner_of(*archive, to);
                job.moving = kind == Operation::Kind::move;
            } else {
                job.taken = std::move(entries);
                job.out = to;
            }

            (void)co_await rewrite(std::move(files), std::move(job));

            co_return;
        }
    }

    if (const std::optional<std::size_t> at = den_of(entries); at && kind == Operation::Kind::move) {
        const tal::Path root = entries[*at].where.parent();
        bool library = false;

        try {
            library = (co_await shelf_at(files, root)).found == Found::library;
        } catch (const tal::Trouble&) {
        }

        if (library) {
            actions_->ask_about_den(std::move(files), root, std::move(entries), Leaving::move, std::move(to));

            co_return;
        }
    }

    // The window waits for no disk when a card shows the library already: a share whose disks sleep
    // answers after seconds. What the disk says is compared after, and a library changed since
    // opens its window anew.
    std::optional<std::pair<tal::Path, Shelf>> found = library_seen(to);
    const bool seen = found.has_value();

    if (!seen) {
        std::shared_ptr<const std::string> waiting = actions_->start_waiting(said::operations::checking_folder(to.name().empty() ? to.text() : std::string{to.name()}));

        found = co_await shelf_told(files, to);
        actions_->end_waiting(waiting);
    }

    const Arriving arriving = bring_in(kind, files, entries, to, clashing, key, found);

    if (!seen) co_return;

    std::optional<std::pair<tal::Path, Shelf>> told = co_await shelf_told(files, to);

    if (told && told->first.same(found->first)) told->second.library.folded = found->second.library.folded;

    const std::shared_ptr<tal::Window> window = arriving.window.lock();

    if (!told || told == found || window == nullptr || window->parent() == nullptr || arriving.running()) co_return;

    window->close();
    (void)bring_in(kind, std::move(files), std::move(entries), std::move(to), clashing, std::move(key), told);
}

// The library `folder` lies in, as a folder card shows it already; none when no card does.
std::optional<std::pair<tal::Path, Shelf>> Screen::library_seen(const tal::Path& folder) const {
    for (const Card* one : workspace_->cards()) {
        const auto* card = dynamic_cast<const FolderCard*>(one);
        const Recognition* known = card != nullptr ? card->library_seen() : nullptr;

        if (known != nullptr && (folder.same(known->root()) || folder.within(known->root()))) return std::pair{known->root(), Shelf{Found::library, known->library(), {}}};
    }

    return std::nullopt;
}

// Whether the coming in shown by the window carries in already.
bool Screen::Arriving::running() const {
    const std::shared_ptr<Intake> one = intake.lock();
    const std::shared_ptr<MemoryIntake> other = gathering.lock();

    return (one != nullptr && one->running()) || (other != nullptr && other->running());
}

// `entries` copied or moved (`kind`) into the folder `to`, which lies in the library `found` or in
// none: into a library, from one folder outside it, by the window of their coming in, the one
// given, the folders of twa itself left out (`named_as_den`); anything else straight into the queue
// (`clashing` settles its clashes ahead, `key` is held while it lasts). See `take_arrival`.
Screen::Arriving Screen::bring_in(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to, std::optional<Answer> clashing, tal::fs::Archives::Key key,
                                  const std::optional<std::pair<tal::Path, Shelf>>& found) {
    const bool library = found && found->second.found == Found::library;

    if (library) std::erase_if(entries, [this](const tal::fs::Entry& one) { return operations_->occupies(one.where); });

    if (entries.empty()) return Arriving{};

    const tal::Path from = entries.empty() ? tal::Path{} : entries.front().where.parent();
    bool coming = library && !entries.empty();

    for (const tal::fs::Entry& one : entries)
        if (coming && (one.where.within(found->first) || !one.where.parent().same(from))) coming = false;

    if (!coming) {
        const std::shared_ptr<Operation> made = operations_->add(kind, files, std::move(entries), to);

        if (made != nullptr && key.held()) made->hold(std::move(key));

        if (made != nullptr && clashing) made->settle_clashes(*clashing);

        return Arriving{};
    }

    std::erase_if(entries, named_as_den);

    if (entries.empty()) {
        actions_->note(said::library::den_stays());

        return Arriving{};
    }

    if (found->second.library.holding == Holding::memories) {
        auto gathering = std::make_shared<MemoryIntake>(files, found->first, found->second.library, kind, from, std::move(entries), Reads{options_->reads(false), options_->reads(true)});

        listen_to_gathering(gathering);

        return Arriving{open_gathering(gathering), {}, gathering};
    }

    auto recognition = std::make_shared<Recognition>(files, found->first, found->second.library);

    if (found->second.library.holding == Holding::films) recognition->consult(consulted(Subject::films));

    recognition->set_checks_beneath(true);
    recognition->start(from, entries);

    auto intake = std::make_shared<Intake>(files, found->first, found->second.library, kind, from, std::move(entries), options_->vetting(), options_->furnish(), recognition,
                                           asked_when_weighed(found->second.library.holding));

    listen_to_intake(intake);

    return Arriving{open_intake(intake), intake, {}};
}

// Hears the coming in or the review `intake` once, whichever windows show it: its steps go to the
// queue (`FileActions::queue_shelving`), the review handed over to its tidying
// (`hand_over_review`), or why they could not be worked out is said; then, or once it is dismissed
// (`IntakeDismissed`), the screen lets go of it (`let_go_intake_later`). An item thrown out of the
// review goes to the queue by its own steps while the review goes on, or the foot of the screen
// says why it could not.
void Screen::listen_to_intake(const std::shared_ptr<Intake>& intake) {
    const std::weak_ptr<Intake> held = intake;

    hooks_.add(intake->on<ShelveAsked>([this, held](ShelveAsked& what) {
        const std::shared_ptr<Operation> made = operations_->shelve(what.kind, what.files, what.shelving);
        const std::shared_ptr<Intake> one = held.lock();

        // Agreed to already for what goes ahead of the steps, the rights are not asked for again.
        if (what.agreed) made->answer_all(Question::Concern::trouble, Answer::elevate);

        actions_->queue_shelving(made, what.items, one != nullptr && one->reviewing());

        if (one != nullptr && one->reviewing()) hand_over_review(one->root());

        let_go_intake_later(held);
    }));
    hooks_.add(intake->on<IntakeStopped>([this, held](IntakeStopped& what) {
        actions_->note(said::intake::stopped(what.why));
        let_go_intake_later(held);
    }));
    hooks_.add(intake->on<RightsAsked>([this](RightsAsked& what) { actions_->lend_rights(what); }));
    hooks_.add(intake->on<IntakeDismissed>([this, held](IntakeDismissed&) { let_go_intake_later(held); }));
    hooks_.add(intake->on<ThrowOutAsked>([this](ThrowOutAsked& what) { operations_->shelve(Operation::Kind::move, what.files, std::move(what.shelving)); }));
    hooks_.add(intake->on<ThrowOutFailed>([this](ThrowOutFailed& what) { actions_->note(said::review::throw_failed(what.why)); }));
}

// Hears the memories `intake` gathers once, as `listen_to_intake` hears an intake.
void Screen::listen_to_gathering(const std::shared_ptr<MemoryIntake>& intake) {
    const std::weak_ptr<MemoryIntake> held = intake;

    hooks_.add(intake->on<ShelveAsked>([this, held](ShelveAsked& what) {
        const std::shared_ptr<Operation> made = operations_->shelve(what.kind, what.files, what.shelving);
        const std::shared_ptr<MemoryIntake> one = held.lock();

        actions_->queue_shelving(made, what.items, one != nullptr && one->reviewing());

        if (one != nullptr && one->reviewing()) hand_over_review(one->root());

        let_go_gathering_later(held);
    }));
    hooks_.add(intake->on<IntakeStopped>([this, held](IntakeStopped& what) {
        actions_->note(said::intake::stopped(what.why));
        let_go_gathering_later(held);
    }));
}

// The window of the coming in `intake` (or of the review of a library, with its `suggestions`), the
// one made. The intake is held while the window is open and, once it carries in, until its steps go
// to the queue, the foot of the screen saying how it goes (`FileActions::queue_shelving`), or why
// they could not be worked out; closed without carrying in, until it is dismissed
// (`Intake::dismiss`), what was decided in it kept. What a suggestion misses goes to the clipboard
// (`copy_missing`), and its item asked for in the panel is shown in the active folder card, the
// cursor on it; the crew of IMDb's films asked for opens the window of IMDb's files to add it
// (`ask_imdb`).
std::shared_ptr<IntakeForm> Screen::open_intake(const std::shared_ptr<Intake>& intake, std::shared_ptr<Suggestions> suggestions) {
    auto form = std::make_shared<IntakeForm>(intake, std::move(suggestions));
    const std::weak_ptr<Intake> held = intake;

    hooks_.add(form->on<MissingCopied>([this](MissingCopied& what) { works_.run(copy_missing(std::move(what.text))); }));
    hooks_.add(form->on<CrewWanted>([this](CrewWanted&) { ask_imdb(true); }));
    hooks_.add(form->on<PlaceShown>([this](PlaceShown& what) {
        if (FolderCard* card = folder_card()) card->go_to(what.where);
    }));
    hooks_.add(form->on<tal::Closed>([held](tal::Closed&) {
        const std::shared_ptr<Intake> one = held.lock();

        if (one != nullptr && !one->running()) one->dismiss();
    }));
    intakes_.push_back(intake);

    if (tal::Layers* above = layers()) {
        (void)above->open(form);
        form->focus_first();
    }

    return form;
}

// The window of the memories `intake` gathers by days (coming in, or the review of a library of
// memories), the one made: held as `open_intake` holds an intake.
std::shared_ptr<MemoryForm> Screen::open_gathering(const std::shared_ptr<MemoryIntake>& intake) {
    auto form = std::make_shared<MemoryForm>(intake);
    const std::weak_ptr<MemoryIntake> held = intake;

    hooks_.add(form->on<tal::Closed>([this, held](tal::Closed&) {
        const std::shared_ptr<MemoryIntake> one = held.lock();

        if (one != nullptr && !one->running()) let_go_gathering_later(held);
    }));
    gatherings_.push_back(intake);

    if (tal::Layers* above = layers()) {
        (void)above->open(form);
        form->focus_first();
    }

    return form;
}

// The memories `intake` gathered let go, once its steps are told, in a turn of its own.
void Screen::let_go_gathering_later(std::weak_ptr<MemoryIntake> intake) { works_.run(let_go_gathering(std::move(intake))); }

// Lets go of the memories `intake` gathered once the turn that told its end is over.
tal::Task<void> Screen::let_go_gathering(std::weak_ptr<MemoryIntake> intake) {
    co_await tal::after(std::chrono::milliseconds{0});

    const std::shared_ptr<MemoryIntake> one = intake.lock();

    std::erase(gatherings_, one);
}

// The coming in `intake` let go, once its steps are told, in a turn of its own: it is telling them.
void Screen::let_go_intake_later(std::weak_ptr<Intake> intake) { works_.run(let_go_intake(std::move(intake))); }

// Lets go of the coming in `intake` once the turn that told its end is over.
tal::Task<void> Screen::let_go_intake(std::weak_ptr<Intake> intake) {
    co_await tal::after(std::chrono::milliseconds{0});

    const std::shared_ptr<Intake> one = intake.lock();

    std::erase(intakes_, one);
}

// The address `typed` given for the item at `where` in its card (`LinkGiven`): the review of the
// library it is in opens (as Alt+U does, `begin_review`), and once it is read (`review_step`) the
// address is searched for that item in its pane (`IntakeForm::seek_typed`); nothing outside a
// library or in one of memories, and nothing for an item the review does not hold.
tal::Task<void> Screen::seek_link(tal::Path where, std::string typed) {
    std::optional<std::pair<tal::Path, Shelf>> found;

    try {
        found = co_await shelf_of(files_, where.parent());
    } catch (const tal::Trouble&) {
    }

    if (!found || found->second.found != Found::library || found->second.library.holding == Holding::memories) co_return;

    const std::shared_ptr<Operation> review = begin_review(found->first, found->second.library);
    const auto reading = std::dynamic_pointer_cast<IntakeReading>(review->reading());

    if (reading == nullptr || reading->intake() == nullptr) co_return;

    const std::weak_ptr<Intake> held = reading->intake();
    const std::weak_ptr<Suggestions> suggested = reading->suggestions();
    const std::weak_ptr<IntakeForm> window = std::dynamic_pointer_cast<IntakeForm>(show_review(review));
    const auto searching = [held, suggested, window, where, typed] {
        const std::shared_ptr<Intake> one = held.lock();
        const std::shared_ptr<Suggestions> suggestions = suggested.lock();

        if (one == nullptr || review_step(*one, suggestions.get())) return false;

        for (std::size_t at = 0; at < one->items().size(); ++at) {
            if (!one->items()[at].entry.where.same(where)) continue;

            if (const std::shared_ptr<IntakeForm> form = window.lock()) form->seek_typed(at, typed);
        }

        return true;
    };

    if (searching()) co_return;

    auto done = std::make_shared<bool>(false);

    linking_ = tal::Hooks{};
    linking_.add(reading->intake()->on<IntakeChanged>([searching, done](IntakeChanged&) {
        if (!*done) *done = searching();
    }));

    if (reading->suggestions() != nullptr)
        linking_.add(reading->suggestions()->on<SuggestionsChanged>([searching, done](SuggestionsChanged&) {
            if (!*done) *done = searching();
        }));
}

// The sources asked while what comes into a library that holds `holding`, or its review, is weighed
// item by item: of music, of books and of comics; those of films its recognition asks.
std::vector<std::shared_ptr<Source>> Screen::asked_when_weighed(Holding holding) const {
    if (holding == Holding::music) return consulted(Subject::music);

    if (holding == Holding::comics) return consulted(Subject::comics);

    return of_books(holding) ? consulted(Subject::books) : std::vector<std::shared_ptr<Source>>{};
}

// Alt+U: the review of the whole library the active folder card is in (`begin_review`), its window
// shown (`show_review`); nothing outside a library.
void Screen::review_library() {
    const std::optional<std::pair<tal::Path, Library>> found = library_->reviewed();

    if (!found) return;

    (void)show_review(begin_review(found->first, found->second));
}

// The review of the library `library` at `root` in the list of tasks: the one there is, not
// stopped, else a new one (`Operations::review`). Of films and music the review of the whole
// library (`Intake` under review) by the sieve and the furnishing of the options and what the
// library asks to report, with its suggestions (`Suggestions`, films with IMDb); of memories, by
// days (`MemoryIntake`). It reads in the background; the screen hears it once (`listen_to_intake`,
// `listen_to_gathering`).
std::shared_ptr<Operation> Screen::begin_review(const tal::Path& root, const Library& library) {
    if (std::shared_ptr<Operation> held = review_of(root)) return held;

    if (library.holding == Holding::memories) {
        auto intake = std::make_shared<MemoryIntake>(files_, root, library, Reads{options_->reads(false), options_->reads(true)});

        listen_to_gathering(intake);

        return operations_->review(std::make_shared<MemoryReading>(intake));
    }

    const std::vector<std::shared_ptr<Source>> films = library.holding == Holding::films ? consulted(Subject::films) : std::vector<std::shared_ptr<Source>>{};
    auto intake = std::make_shared<Intake>(files_, root, library, options_->vetting(), options_->furnish(), films, asked_when_weighed(library.holding));
    std::shared_ptr<ImdbSource> imdb;

    intake->set_occupied(operations_->occupied());

    for (const std::shared_ptr<Source>& one : every_source_)
        if (auto found_imdb = std::dynamic_pointer_cast<ImdbSource>(one)) imdb = found_imdb;

    listen_to_intake(intake);

    return operations_->review(std::make_shared<IntakeReading>(intake, std::make_shared<Suggestions>(intake, library.holding == Holding::films ? imdb : nullptr)));
}

// The window of the review `one` (`open_intake`, `open_gathering`), on what it has read so far: the
// one open, else a new one, which closes with the review stopped or taken off the list
// (`prune_reviews`). None once the review let go of what it read.
std::shared_ptr<tal::Form> Screen::show_review(const std::shared_ptr<Operation>& one) {
    for (const auto& [review, window] : review_windows_)
        if (review.lock() == one)
            if (std::shared_ptr<tal::Form> open = window.lock()) return open;

    std::shared_ptr<tal::Form> made;

    if (const auto reading = std::dynamic_pointer_cast<IntakeReading>(one->reading()); reading != nullptr && reading->intake() != nullptr) made = open_intake(reading->intake(), reading->suggestions());
    else if (const auto memories = std::dynamic_pointer_cast<MemoryReading>(one->reading()); memories != nullptr && memories->intake() != nullptr) made = open_gathering(memories->intake());

    if (made == nullptr) return nullptr;

    std::erase_if(review_windows_, [](const auto& held) { return held.second.expired(); });
    review_windows_.emplace_back(one, made);

    return made;
}

// The review of the library at `root` in the list of tasks, not stopped, or none.
std::shared_ptr<Operation> Screen::review_of(const tal::Path& root) const {
    for (const std::shared_ptr<Operation>& one : operations_->all()) {
        if (one->kind() != Operation::Kind::review || one->stage() == Stage::cancelled) continue;

        if (const auto reading = std::dynamic_pointer_cast<IntakeReading>(one->reading()); reading != nullptr && reading->intake() != nullptr && reading->intake()->root().same(root)) return one;

        if (const auto memories = std::dynamic_pointer_cast<MemoryReading>(one->reading()); memories != nullptr && memories->intake() != nullptr && memories->intake()->root().same(root)) return one;
    }

    return nullptr;
}

// The review of the library at `root`, its plan carried out: one read to its end stays among the
// finished, handed over to its tidying (`Operation::hand_over`), so that a new review begins anew;
// another is taken off the list of tasks (`Operations::forget`).
void Screen::hand_over_review(const tal::Path& root) {
    const std::shared_ptr<Operation> one = review_of(root);

    if (one == nullptr) return;

    if (one->stage() == Stage::done) one->hand_over();
    else operations_->forget(*one);
}

// The list of tasks changed: the window of a review stopped or taken off the list closes.
void Screen::prune_reviews() {
    std::vector<std::shared_ptr<tal::Form>> closing;

    std::erase_if(review_windows_, [this, &closing](const auto& held) {
        const std::shared_ptr<Operation> one = held.first.lock();
        const std::shared_ptr<tal::Form> window = held.second.lock();
        const auto& all = operations_->all();
        const bool listed = one != nullptr && one->stage() != Stage::cancelled && std::find(all.begin(), all.end(), one) != all.end();

        if (listed && window != nullptr) return false;

        if (window != nullptr) closing.push_back(window);

        return true;
    });

    for (const std::shared_ptr<tal::Form>& one : closing) one->close();
}

// Puts `text` (what suggestions miss) on the clipboard, the foot saying whether it went there.
tal::Task<void> Screen::copy_missing(std::string text) {
    bool went = false;

    try {
        tal::Task<bool> giving = clipboard_->copy(std::move(text));

        went = co_await std::move(giving);
    } catch (const tal::Trouble&) {
    }

    actions_->note(went ? said::review::copied() : said::review::uncopied());
}

}
