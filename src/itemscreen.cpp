#include "screen.hpp"

#include <algorithm>
#include <memory>
#include <utility>

#include "tal/clock.hpp"
#include "tal/layout.hpp"
#include "tal/trouble.hpp"

#include "evidence.hpp"
#include "library.hpp"
#include "mediasaid.hpp"
#include "shelving.hpp"
#include "tidying.hpp"
#include "item.hpp"
#include "nfo.hpp"
#include "said.hpp"
#include "searching.hpp"
#include "web.hpp"

namespace twa {

// Entries `entries` copied or moved (`kind`) through `files` into the folder `to`: into a library
// (of films, asking the sources; of music, by the tags), from one folder outside it, the window of
// their coming in (`IntakeForm`), every entry weighed there before anything moves; anything else
// straight into the queue as before.
tal::Task<void> Screen::arriving(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to) {
    std::optional<std::pair<tal::Path, Shelf>> found;

    try {
        found = co_await shelf_of(files, to);
    } catch (const tal::Trouble&) {
    }

    const bool library = found && found->second.found == Found::library;
    const bool music = library && found->second.library.holding == Holding::music;
    const tal::Path from = entries.empty() ? tal::Path{} : entries.front().where.parent();
    bool coming = library && !entries.empty();

    for (const tal::fs::Entry& one : entries)
        if (coming && (one.where.within(found->first) || !one.where.parent().same(from))) coming = false;

    if (!coming) {
        (void)operations_->add(kind, files, std::move(entries), to);

        co_return;
    }

    auto recognition = std::make_shared<Recognition>(files, found->first, found->second.library);

    if (!music) recognition->consult(consulted(false));

    recognition->start(from, entries);

    auto intake = std::make_shared<Intake>(files, found->first, found->second.library, kind, from, std::move(entries), options_->vetting(), options_->furnish(), recognition,
                                           music ? consulted(true) : std::vector<std::shared_ptr<Source>>{});

    intaken(intake);
}

// The window of the coming in `intake` (or of the review of a library), the one made: an item it
// does not search for in its pane is searched for in a window of its own (`SearchAsked`,
// `LibraryDesk::searched`), a title is asked by hand (`TitlingAsked`, `LibraryDesk::titling`), and
// a series chosen for files without their episodes asks for them (`EpisodesAsked`,
// `LibraryDesk::episodes`). The intake is held while the window is open and, once it carries in,
// until its steps go to the queue, the foot of the screen saying how it goes
// (`FileActions::shelving`), or why they could not be worked out.
std::shared_ptr<IntakeForm> Screen::intaken(const std::shared_ptr<Intake>& intake) {
    auto form = std::make_shared<IntakeForm>(intake);
    const std::weak_ptr<Intake> held = intake;

    hooks_.add(form->on<SearchAsked>([this, held](SearchAsked& what) { library_->searched(held.lock(), what.item); }));
    hooks_.add(form->on<TitlingAsked>([this, held](TitlingAsked& what) { library_->titling(held, what.item, what.typed); }));
    hooks_.add(form->on<EpisodesAsked>([this, held](EpisodesAsked& what) { library_->episodes(held.lock(), what.item, std::move(what.known)); }));
    hooks_.add(intake->on<ShelveAsked>([this, held](ShelveAsked& what) {
        const std::shared_ptr<Operation> made = operations_->shelve(what.kind, what.files, what.shelving);
        const std::shared_ptr<Intake> one = held.lock();

        actions_->shelving(made, what.items, one != nullptr && one->reviewing());
        intake_done(held);
    }));
    hooks_.add(intake->on<IntakeStopped>([this, held](IntakeStopped& what) {
        actions_->noted(said::intake::stopped(what.why));
        intake_done(held);
    }));
    hooks_.add(form->on<tal::Closed>([this, held](tal::Closed&) {
        const std::shared_ptr<Intake> one = held.lock();

        if (one != nullptr && !one->running()) intake_done(held);
    }));
    intakes_.push_back(intake);

    if (tal::Layers* above = layers()) {
        (void)above->open(form);
        form->focused();
    }

    return form;
}

// The coming in `intake` let go, once its steps are told, in a turn of its own: it is telling them.
void Screen::intake_done(std::weak_ptr<Intake> intake) { works_.run(intake_let_go(std::move(intake))); }

// Lets go of the coming in `intake` once the turn that told its end is over.
tal::Task<void> Screen::intake_let_go(std::weak_ptr<Intake> intake) {
    co_await tal::after(std::chrono::milliseconds{0});

    const std::shared_ptr<Intake> one = intake.lock();

    std::erase(intakes_, one);
}

// The address `typed` given for the item at `where` in its card (`LinkGiven`): the review of the
// library it is in opens (as Alt+U does), and once it has recognized its items the address is
// searched for that item, in its pane (`IntakeForm::sought`) or, for an album, in the window that
// searches for it (`LibraryDesk::searched`); nothing outside a library, and nothing for an item the
// review does not hold.
tal::Task<void> Screen::linked(tal::Path where, std::string typed) {
    std::optional<std::pair<tal::Path, Shelf>> found;

    try {
        found = co_await shelf_of(files_, where.parent());
    } catch (const tal::Trouble&) {
    }

    if (!found || found->second.found != Found::library) co_return;

    const bool music = found->second.library.holding == Holding::music;
    auto intake = std::make_shared<Intake>(files_, found->first, found->second.library, options_->vetting(), options_->furnish(), options_->reports(),
                                           music ? std::vector<std::shared_ptr<Source>>{} : consulted(false), music ? consulted(true) : std::vector<std::shared_ptr<Source>>{});
    const std::weak_ptr<Intake> held = intake;
    const std::weak_ptr<IntakeForm> window = intaken(intake);
    const auto searching = [this, held, window, where, typed, music] {
        const std::shared_ptr<Intake> one = held.lock();

        if (one == nullptr || one->recognizing()) return false;

        for (std::size_t at = 0; at < one->items().size(); ++at) {
            if (!one->items()[at].entry.where.same(where)) continue;

            if (const std::shared_ptr<IntakeForm> form = window.lock(); form != nullptr && !music) form->sought(at, typed);
            else library_->searched(one, at, typed);
        }

        return true;
    };

    if (searching()) co_return;

    auto done = std::make_shared<bool>(false);

    linking_ = intake->on<IntakeChanged>([searching, done](IntakeChanged&) {
        if (!*done) *done = searching();
    });
}

// Alt+U: the review of the whole library the active folder card is in (`Intake` under review), in
// the window of what comes in (`intaken`), by the sieve, the furnishing and the reports of the
// options; nothing outside a library.
void Screen::reviewing() {
    const std::optional<std::pair<tal::Path, Library>> found = library_->reviewed();

    if (!found) return;

    const bool music = found->second.holding == Holding::music;

    intaken(std::make_shared<Intake>(files_, found->first, found->second, options_->vetting(), options_->furnish(), options_->reports(),
                                     music ? std::vector<std::shared_ptr<Source>>{} : consulted(false), music ? consulted(true) : std::vector<std::shared_ptr<Source>>{}));
}

}
