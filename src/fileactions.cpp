#include "fileactions.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <ctime>
#include <cstddef>
#include <cstdint>
#include <string>
#include <set>
#include <system_error>
#include <utility>
#include <vector>

#include "tal/clock.hpp"
#include "tal/meta.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "archiving.hpp"
#include "evidence.hpp"
#include "folderrows.hpp"
#include "forms.hpp"
#include "info.hpp"
#include "item.hpp"
#include "library.hpp"
#include "music.hpp"
#include "queue.hpp"
#include "said.hpp"

namespace twa {

namespace {

// The title of a naming: renaming `from`, else making a file (`file`) or a folder.
std::string naming_title(const std::optional<tal::Path>& from, bool file) { return from ? said::naming::rename() : file ? said::naming::create() : said::naming::make(); }

}

// The commands on files of the screen: the entries chosen in the active card trashed, erased,
// renamed or a folder made, the changes of a card of properties carried and saved, the journal and
// the queue shown, the questions of the operations of `operations` asked, what went to the
// clipboard (through `clipboard`) and what is pasted from it, the bar of the queue under the panes
// (`tasks`) and the line beside it (`summary`) saying how the queue goes and how it ended; the
// changes noted in `journal`, as the options `options` say.
FileActions::FileActions(Workspace& workspace, std::shared_ptr<Operations> operations, std::shared_ptr<Journal> journal, std::shared_ptr<Checks> checks, std::shared_ptr<Options> options,
                         tal::Port<tal::Clipboard> clipboard, tal::Label& summary, TaskBar& tasks)
    : ScreenPart(workspace), operations_(std::move(operations)), journal_(std::move(journal)), checks_(std::move(checks)), options_(std::move(options)), clipboard_(std::move(clipboard)),
      summary_(summary), tasks_(tasks) {}

// The entries the commands on files take from the active folder card: the marked ones, or else the
// one under the cursor (never the way up); from a tree, the folder under its cursor; none without
// either, nor while the card shows the memory's list (`FolderCard::recalled`).
std::vector<tal::fs::Entry> FileActions::chosen() const {
    if (const TreeCard* tree = tree_card()) return tree->entry() ? std::vector<tal::fs::Entry>{*tree->entry()} : std::vector<tal::fs::Entry>{};

    FolderCard* card = folder_card();

    if (card == nullptr || card->recalled()) return {};

    std::vector<tal::fs::Entry> made = card->marked();

    if (made.empty())
        if (const std::optional<tal::fs::Entry> under = card->current()) made.push_back(*under);

    return made;
}

// Del on a place of the network (a share or a server), in this computer or a tree: the screen
// forgets it, after a short question, when it is kept (`PlaceForgetAsked`). Only the entry goes:
// the share, its files and the system's connection stay. A place the system lists by itself is not
// kept and is not forgotten.
void FileActions::forget_place(const std::optional<Place>& place) {
    if (!place || (place->kind != Place::Kind::share && place->kind != Place::Kind::server)) return;

    PlaceForgetAsked forget{place->share};

    tell(forget);
}

// Del (or, with `erase`, Shift+Del) for the entries chosen (`trash`); in the computer, or on a
// place of the network in a tree, the place is forgotten instead, and Del on a folder visited most
// takes it off that list (`FolderCard::forget`), the folder staying on the disk. In the trash both
// remove the entries chosen for good (`erase_binned`); in an archive, they remove them from it
// (`remove_from_archive`), or say that its format is not written.
void FileActions::discard(bool erase) {
    FolderCard* card = folder_card();
    const TreeCard* tree = tree_card();

    if (card != nullptr && card->in_trash()) {
        erase_binned(card->files(), card->binned_marked(), false);

        return;
    }

    if (card != nullptr && card->computer()) {
        if (!erase && card->forget(card->cursor())) return;

        forget_place(card->place(card->cursor()));

        return;
    }

    if (tree != nullptr && tree->network_place()) {
        forget_place(tree->network_place());

        return;
    }

    std::vector<tal::fs::Entry> entries = chosen();

    if ((card == nullptr && tree == nullptr) || entries.empty()) return;

    if (card != nullptr && card->in_archive()) {
        if (card->archive_writable()) remove_from_archive(card->files(), card->archive_place(), std::move(entries), erase);
        else say_read_only(card->archive_place());

        return;
    }

    trash(card != nullptr ? card->files() : tree->files(), std::move(entries), erase, false);
}

// `entries` of the archive `archive` on `files` removed from it, by writing it anew in the queue,
// at once or, as the options say for Del, after a confirmation that says what and that the old
// version goes into the trash; for good (`erase`, Shift+Del: no old version kept), always after a
// confirmation in the class "error". Cancel stands first; none the queue works on.
void FileActions::remove_from_archive(tal::Port<tal::fs::Files> files, tal::Path archive, std::vector<tal::fs::Entry> entries, bool erase) {
    std::erase_if(entries, [this](const tal::fs::Entry& one) { return operations_->occupies(one.where); });

    if (entries.empty() || operations_->occupies(archive)) return;

    Rewrite job{archive};

    job.keep_old = !erase;

    for (const tal::fs::Entry& one : entries) job.changes.push_back(tal::archive::Change{tal::archive::Change::Kind::remove, inner_of(archive, one.where), {}, {}});

    job.touched = entries;

    const auto removing = [this, files, job] {
        RewriteAsked asked{files, job};

        tell(asked);
    };

    if (!erase && !options_->trash_asks()) {
        removing();

        return;
    }

    auto remove = std::make_shared<tal::Action>(said::forms::remove());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    const std::string text = chosen_said(entries) + "\n" + (erase ? said::archive::erase_said() : said::archive::keeps_old());
    auto question = std::make_shared<tal::Message>(said::archive::remove_title(std::string{archive.name()}), text, std::vector<std::shared_ptr<tal::Action>>{remove, cancel});

    if (erase) question->add_class("error");

    make_primary(*question, *remove);
    hooks_.add(remove->on<tal::Run>([removing](tal::Run&) { removing(); }));

    if (open_window(question))
        if (tal::Button* kept = button_of(*question, *cancel)) hooks_.add(standing(*question, *kept));
}

// The window that says the archive `archive` is of a format twa reads but does not write.
void FileActions::say_read_only(const tal::Path& archive) {
    auto ok = std::make_shared<tal::Action>("OK");

    (void)open_window(std::make_shared<tal::Message>(said::archive::read_only_title(), said::archive::read_only(std::string{archive.name()}), std::vector<std::shared_ptr<tal::Action>>{ok}));
}

// `entries` to go into the trash (for good: `erase`; `asking` always) among which stands a `.twa`:
// in a library, the window that asks whether it is to be removed (`ask_about_den`); anywhere else
// they go as any others (`throw_away`).
tal::Task<void> FileActions::weigh_den(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, bool erase, bool asking) {
    const tal::Path root = entries[*den_of(entries)].where.parent();
    bool library = false;

    try {
        library = (co_await shelf_at(files, root)).found == Found::library;
    } catch (const tal::Trouble&) {
    }

    if (library) ask_about_den(std::move(files), root, std::move(entries), erase ? Leaving::erase : Leaving::trash);
    else throw_away(std::move(files), std::move(entries), erase, asking);
}

// `entries` on `files`, among which stands the `.twa` of the library at `root`, about to leave
// (`how`; a move into `to`): the window (class "error") that says what `.twa` is and asks whether
// the library is to be removed. Alone, "No, keep it" stands first and nothing goes; among others,
// "No, remove (move) the rest" stands first, takes `.twa` off the marks and lets the rest go
// without it (`throw_away`, or a move told by `ArrivalAsked`), and Cancel lets nothing go. "Yes"
// goes on to the removal in the options of the library, which asks for its name
// (`LibraryRemovalAsked`).
void FileActions::ask_about_den(tal::Port<tal::fs::Files> files, tal::Path root, std::vector<tal::fs::Entry> entries, Leaving how, tal::Path to) {
    const std::optional<std::size_t> at = den_of(entries);

    if (!at) return;

    const std::string name{root.name()};
    const bool alone = entries.size() == 1;
    std::vector<tal::fs::Entry> rest = entries;

    rest.erase(rest.begin() + static_cast<std::ptrdiff_t>(*at));

    const std::string text = (alone ? said::library::den_alone(name) : said::library::den_among(name)) + "\n" + said::library::den_without() + "\n" + said::library::den_asked(name);
    const std::string many = std::to_string(rest.size());
    auto kept = std::make_shared<tal::Action>(alone ? said::library::den_keep() : how == Leaving::move ? said::library::den_rest_moved(many) : said::library::den_rest_removed(many));
    auto removal = std::make_shared<tal::Action>(said::library::den_remove());
    std::vector<std::shared_ptr<tal::Action>> actions{kept, removal};

    if (!alone) actions.push_back(std::make_shared<tal::Action>(said::forms::cancel()));

    auto question = std::make_shared<tal::Message>(said::library::den_title(), text, std::move(actions));

    question->add_class("error");
    make_primary(*question, *kept);

    if (!alone)
        hooks_.add(kept->on<tal::Run>([this, files, rest, how, to, den = entries[*at].where](tal::Run&) {
            for (Card* one : workspace_.cards())
                if (auto* card = dynamic_cast<FolderCard*>(one)) card->unmark(den);

            if (how != Leaving::move) {
                throw_away(files, rest, how == Leaving::erase, false);

                return;
            }

            ArrivalAsked arrival{Operation::Kind::move, files, rest, to};

            tell(arrival);
        }));

    hooks_.add(removal->on<tal::Run>([this, root](tal::Run&) {
        LibraryRemovalAsked asked{root};

        tell(asked);
    }));

    if (open_window(question))
        if (tal::Button* first = button_of(*question, *kept)) hooks_.add(standing(*question, *first));
}

// The entries `entries` on `files` into the trash, or for good (`erase`), as `throw_away` says, but
// none the queue works on (`Operations::occupies`) and none in the trash already; the `.twa` of a
// library among them is weighed first (`weigh_den`).
void FileActions::trash(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, bool erase, bool asking) {
    const std::shared_ptr<SystemTrash>& binned = workspace_.trash();

    std::erase_if(entries, [this, &binned](const tal::fs::Entry& one) { return operations_->occupies(one.where) || (binned != nullptr && binned->held_at(one.where)); });

    if (entries.empty()) return;

    if (den_of(entries)) {
        works_.run(weigh_den(std::move(files), std::move(entries), erase, asking));

        return;
    }

    throw_away(std::move(files), std::move(entries), erase, asking);
}

// The entries `entries` on `files` into the trash, or for good (`erase`), at once or, as the
// options say or always when `asking`, after a confirmation that says what and how much (for good
// in the class "error"), Cancel standing first. Where there is no trash, the operation skips or
// erases unasked when the options say so.
void FileActions::throw_away(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, bool erase, bool asking) {
    if (entries.empty()) return;

    const Trashless trashless = options_->trashless();
    const auto discarding = [this, files, erase, trashless](std::vector<tal::fs::Entry> which) {
        const std::shared_ptr<Operation> made = operations_->add(erase ? Operation::Kind::erase : Operation::Kind::trash, files, std::move(which));

        if (trashless != Trashless::ask) made->answer_all(Question::Concern::trashless, trashless == Trashless::skip ? Answer::skip : Answer::erase);
    };

    if (!asking && !(erase ? options_->erase_asks() : options_->trash_asks())) {
        discarding(std::move(entries));

        return;
    }

    auto remove = std::make_shared<tal::Action>(erase ? said::forms::remove() : said::forms::trash());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    const std::string text = erase ? chosen_said(entries) + "\n" + said::forms::erase_said() : chosen_said(entries);
    auto question = std::make_shared<tal::Message>(erase ? said::forms::erase_title() : said::forms::trash_title(), text, std::vector<std::shared_ptr<tal::Action>>{remove, cancel});

    if (erase) question->add_class("error");

    make_primary(*question, *remove);

    hooks_.add(remove->on<tal::Run>([discarding, entries](tal::Run&) { discarding(entries); }));

    if (open_window(question))
        if (tal::Button* kept = button_of(*question, *cancel)) hooks_.add(standing(*question, *kept));
}

// The entries of the trash `binned` on `files` given back where they were, at once, but none the
// queue works on (`Operations::occupies`).
void FileActions::give_back(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Binned> binned) {
    std::erase_if(binned, [this](const tal::fs::Binned& one) { return operations_->occupies(one.entry.where); });

    if (binned.empty()) return;

    (void)operations_->add(Operation::Kind::restore, std::move(files), std::move(binned));
}

// The entries of the trash `binned` on `files` removed for good, but none the queue works on
// (`Operations::occupies`), after a confirmation in the class "error" that says what and how much
// and that it cannot be undone, Cancel standing first: whatever the options say of asking, as the
// trash is the last way back. For the whole trash (`whole`) it asks to empty it (the trash of a
// library by that name).
void FileActions::erase_binned(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Binned> binned, bool whole) {
    std::erase_if(binned, [this](const tal::fs::Binned& one) { return operations_->occupies(one.entry.where); });

    if (binned.empty()) return;

    std::uint64_t bytes = 0;

    for (const tal::fs::Binned& one : binned) bytes += one.entry.size;

    const std::string many = std::to_string(binned.size());
    const std::string text = (whole ? said::forms::empty_said(binned.size(), many, tal::text::size(bytes)) : chosen_said(as_they_were(binned))) + "\n" + said::forms::erase_said();
    auto remove = std::make_shared<tal::Action>(whole ? said::forms::empty() : said::forms::remove());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    const std::string title = !whole ? said::forms::erase_title() : library_of_aside(binned.front().entry.where) ? said::forms::empty_library_title() : said::forms::empty_title();
    auto question = std::make_shared<tal::Message>(title, text, std::vector<std::shared_ptr<tal::Action>>{remove, cancel});

    question->add_class("error");
    make_primary(*question, *remove);

    hooks_.add(remove->on<tal::Run>([this, files, binned](tal::Run&) { (void)operations_->add(Operation::Kind::erase, files, binned); }));

    if (open_window(question))
        if (tal::Button* kept = button_of(*question, *cancel)) hooks_.add(standing(*question, *kept));
}

// F2: the name of the entry under the cursor of the active folder card (or of the folder under the
// cursor of a tree) edited on the spot (`Nameable::rename`), followed until it is given
// (`follow_naming`); nothing for one the queue works on (`Operations::occupies`).
void FileActions::rename() {
    Card* card = folder_card() != nullptr ? static_cast<Card*>(folder_card()) : tree_card();
    auto* naming = dynamic_cast<Nameable*>(card);
    const std::vector<tal::fs::Entry> under = chosen();

    if (!under.empty() && operations_->occupies(under.front().where)) return;

    if (naming != nullptr && naming->rename()) follow_naming(*card, NamingShown::What::renaming);
}

// Ctrl+N: a new folder named on the spot in the folder of the active folder card, or under the
// folder under the cursor of a tree (`Nameable::make_folder`); nothing in this computer, nor in a
// folder the queue works on (`Operations::encloses`).
void FileActions::create_folder() {
    Card* card = folder_card() != nullptr ? static_cast<Card*>(folder_card()) : tree_card();
    auto* naming = dynamic_cast<Nameable*>(card);
    const std::optional<tal::Path> into = folder_card() != nullptr ? std::optional<tal::Path>{folder_card()->folder()} : tree_card() != nullptr ? tree_card()->place() : std::nullopt;

    if (into && operations_->encloses(*into)) return;

    if (naming != nullptr && naming->make_folder()) follow_naming(*card, NamingShown::What::making);
}

// Shift+F4: a new empty file named on the spot in the folder of the active folder card
// (`FolderCard::make_file`), which, made, is opened in the editor (`EditAsked`); nothing in a
// folder the queue works on (`Operations::encloses`).
void FileActions::create_file() {
    FolderCard* card = folder_card();

    if (card == nullptr || operations_->encloses(card->folder())) return;

    if (card->make_file()) follow_naming(*card, NamingShown::What::creating);
}

// Follows the name given on the spot in `card` (renaming, or naming a new folder or file, as
// `doing` says): each name entered is given (`give_name`), and how the naming stands is told as
// `NamingShown`, for the foot of the screen, until it ends.
void FileActions::follow_naming(Card& card, NamingShown::What doing) {
    const std::weak_ptr<Card> held = card.weak_from_this();

    naming_ = tal::Hooks{};
    naming_.add(card.on<NameEntered>([this, held](NameEntered& what) {
        const std::shared_ptr<Card> one = held.lock();

        if (auto* naming = dynamic_cast<Nameable*>(one.get())) works_.run(give_name(held, naming->files(), what.from, what.to, what.file, false, what.outcome));
    }));
    naming_.add(card.on<NamingChanged>([this, held, doing](NamingChanged&) { tell_naming(held, doing); }));
    naming_.add(card.on<NamingEnded>([this](NamingEnded&) {
        NamingShown told_on{NamingShown::What::none, {}, {}};

        tell(told_on);
    }));
    tell_naming(held, doing);
}

// Tells how the naming in `card` stands (`NamingShown`): what is done (`doing`), the flaw of the
// name typed, and the name a new folder or file left empty gets.
void FileActions::tell_naming(const std::weak_ptr<Card>& card, NamingShown::What doing) {
    const std::shared_ptr<Card> one = card.lock();
    const auto* naming = dynamic_cast<const Nameable*>(one.get());

    if (naming == nullptr || !naming->naming()) return;

    NamingShown told_on{doing, naming->naming()->flaw, naming->naming()->fresh};

    tell(told_on);
}

// Gives the name entered in `card`: renames `from` to `to` through `files` (or, without `from`,
// makes the folder `to`, or the empty file `to` when `file`, which then opens in the editor:
// `EditAsked`), `outcome` telling the card how it went while it lives: given; refused, said as the
// person can act on it (`judged_refusal`), the name waiting for a better one; or withdrawn, for a
// refusal the rights of an administrator may help with, which ends the naming, as Explorer does,
// and asks in a window whether to give the name with them (`offer_lift`). An attempt `lifted` with
// them already says its refusal in a window of its own, the naming being over.
tal::Task<void> FileActions::give_name(std::weak_ptr<Card> card, tal::Port<tal::fs::Files> files, std::optional<tal::Path> from, tal::Path to, bool file, bool lifted, tal::Pending<NameOutcome> outcome) {
    tal::Task<std::optional<tal::Trouble>> naming = rename_entry(files, card, from, to, file);
    const std::optional<tal::Trouble> trouble = co_await std::move(naming);

    if (card.expired()) co_return;

    if (trouble) {
        const bool lifting = !lifted && !within_archive(to) && operations_->elevation()->available();
        const tal::Path where = trouble->where().empty() ? to : tal::Path{trouble->where()};
        tal::Task<Refusal> judging = judged_refusal(files, lifting, trouble->kind(), trouble->what(), where);
        const Refusal refusal = co_await std::move(judging);

        if (refusal.liftable) {
            outcome.settle(NameOutcome{NameOutcome::End::withdrawn});
            offer_lift(card, std::move(from), std::move(to), file, refusal.said);
        } else if (lifted) {
            say_unnamed(naming_title(from, file), refusal.said);
        } else {
            outcome.settle(NameOutcome{NameOutcome::End::refused, refusal.said});
        }

        co_return;
    }

    outcome.settle(NameOutcome{});

    if (!file) co_return;

    EditAsked asked{std::vector<tal::Path>{std::move(to)}};

    tell(asked);
}

// The window of a naming refused for want of rights: `why`, and "As administrator", which has the
// focus and gives the name to `to` in `card` through the helper with those rights
// (`give_name_lifted`), or Cancel, which leaves things as they were.
void FileActions::offer_lift(std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to, bool file, std::string why) {
    auto lifting = std::make_shared<tal::Action>(said::forms::answers::elevate::text());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    auto asking = std::make_shared<tal::Message>(naming_title(from, file), std::move(why), std::vector<std::shared_ptr<tal::Action>>{lifting, cancel});

    make_primary(*asking, *lifting);
    hooks_.add(lifting->on<tal::Run>([this, card, from, to, file](tal::Run&) { works_.run(give_name_lifted(card, from, to, file)); }));

    if (open_window(asking))
        if (tal::Button* kept = button_of(*asking, *lifting)) hooks_.add(standing(*asking, *kept));
}

// The files of the helper with the rights of an administrator, started now when it does not run
// (the system asks the person), its mark at the foot told of (`LiftChanged`); or why there are
// none.
tal::Task<Lending> FileActions::lend() {
    Lending made;

    try {
        tal::Task<tal::Port<tal::fs::Files>> lifting = operations_->elevation()->files();

        made.files = co_await std::move(lifting);
    } catch (const tal::Trouble& why) {
        made.refusal = why.kind() == tal::Kind::refused ? said::operations::lift_refused() : why.kind() == tal::Kind::unsupported ? said::operations::lift_unsupported() : std::string{why.what()};
    }

    LiftChanged told_on;

    tell(told_on);

    co_return made;
}

// Gives the name to `to` in `card` again through the files of the helper with the rights of an
// administrator (`lend`); refused there, a window says why.
tal::Task<void> FileActions::give_name_lifted(std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to, bool file) {
    tal::Task<Lending> lending = lend();
    const Lending lent = co_await std::move(lending);

    if (!lent.files) {
        say_unnamed(naming_title(from, file), lent.refusal);

        co_return;
    }

    tal::Task<void> giving = give_name(std::move(card), *lent.files, std::move(from), std::move(to), file, true, tal::Pending<NameOutcome>{});

    co_await std::move(giving);
}

// A card refused in a writing of its own asks for the rights of an administrator (`RightsAsked`):
// the answer comes once the person gave it (`ask_rights`).
void FileActions::lend_rights(RightsAsked& asked) {
    asked.take();
    works_.run(ask_rights(asked.title, asked.files, asked.trouble, asked.where, asked.lending));
}

// Settles `lending`: where the rights of an administrator may help with `trouble`, met at `where`
// on `files`, a window titled `title` says why and offers "As administrator", which has the focus
// and lends the files of the helper (`lend`), or Cancel; closed otherwise, or where they would not
// help, nothing is lent and the refusal is said as the person can act on it (`judged_refusal`).
tal::Task<void> FileActions::ask_rights(std::string title, tal::Port<tal::fs::Files> files, tal::Trouble trouble, tal::Path where, tal::Pending<Lending> lending) {
    tal::Task<Refusal> judging = judged_refusal(files, operations_->elevation()->available(), trouble.kind(), trouble.what(), where);
    const Refusal refusal = co_await std::move(judging);

    if (!refusal.liftable) {
        lending.settle(Lending{std::nullopt, refusal.said});

        co_return;
    }

    tal::Task<Refusal> plainly = judged_refusal(files, false, trouble.kind(), trouble.what(), where);
    const std::string kept = (co_await std::move(plainly)).said;
    const tal::Pending<bool> chosen;
    auto lifting = std::make_shared<tal::Action>(said::forms::answers::elevate::text());
    auto cancel = std::make_shared<tal::Action>(said::forms::cancel());
    const auto settled = [chosen](bool lent) {
        tal::Pending<bool> settling = chosen;

        if (!settling.settled()) settling.settle(lent);
    };

    // Heard before the window hears it too and closes, which says no.
    hooks_.add(lifting->on<tal::Run>([settled](tal::Run&) { settled(true); }));

    auto asking = std::make_shared<tal::Message>(std::move(title), refusal.said, std::vector<std::shared_ptr<tal::Action>>{lifting, cancel});

    make_primary(*asking, *lifting);
    hooks_.add(asking->on<tal::Closed>([settled](tal::Closed&) { settled(false); }));

    if (open_window(asking)) {
        if (tal::Button* kept_button = button_of(*asking, *lifting)) hooks_.add(standing(*asking, *kept_button));
    } else {
        settled(false);
    }

    tal::Task<bool> answered = chosen.task();

    if (!co_await std::move(answered)) {
        lending.settle(Lending{std::nullopt, kept});

        co_return;
    }

    tal::Task<Lending> lent = lend();

    lending.settle(co_await std::move(lent));
}

// The window titled `title` saying that the name was not given, and `why`.
void FileActions::say_unnamed(const std::string& title, const std::string& why) {
    auto ok = std::make_shared<tal::Action>("OK");
    auto told_on = std::make_shared<tal::Message>(title, why, std::vector<std::shared_ptr<tal::Action>>{ok});

    told_on->add_class("error");
    (void)open_window(told_on);
}

// Renames `from` to `to` (or, without `from`, makes the folder `to`, or the empty file `to` when
// `file`) through `files`, unless something else stands there; in an archive, by writing it anew in
// the queue (the folder card waits for the new name), or refused when twa does not write its
// format. Done, the journal notes it (not a name left as it was) and the folder card `card` reads
// its folder again with the cursor on the new name. What stood in the way, or nothing when it was
// done. A tree `card` is read again, its cursor on the new folder.
tal::Task<std::optional<tal::Trouble>> FileActions::rename_entry(tal::Port<tal::fs::Files> files, std::weak_ptr<Card> card, std::optional<tal::Path> from, tal::Path to, bool file) {
    std::optional<tal::Trouble> trouble;
    std::optional<tal::archive::Archive> archive;

    try {
        tal::Task<std::optional<tal::fs::Entry>> looking = files->look(to);
        const bool taken = (co_await std::move(looking)).has_value() && (!from || !to.same(*from));

        if (!taken && within_archive(to)) archive = co_await archive_of(files, to);

        if (taken) {
            trouble = tal::Trouble{tal::Kind::exists, said::forms::flaw::taken(std::string{to.name()}), to.text()};
        } else if (archive) {
            if (!archive->writable()) throw tal::Trouble{tal::Kind::unsupported, said::archive::read_only(std::string{archive->where().name()})};

            Rewrite job{archive->where()};

            if (from) job.changes.push_back(tal::archive::Change{tal::archive::Change::Kind::rename, inner_of(*archive, *from), {}, inner_of(*archive, to)});
            else job.changes.push_back(tal::archive::Change{tal::archive::Change::Kind::make, inner_of(*archive, to), {}, {}});

            if (auto* folder = dynamic_cast<FolderCard*>(card.lock().get())) folder->expect(std::string{to.name()});

            RewriteAsked asked{files, std::move(job)};

            tell(asked);

            co_return std::nullopt;
        } else if (from) {
            tal::Task<void> moving = files->move(*from, to, tal::fs::Moving{tal::fs::Conflict::fail});

            co_await std::move(moving);
        } else if (file) {
            tal::Task<void> writing = files->write(to, tal::Bytes{}, tal::fs::Writing{tal::fs::Conflict::fail, false});

            co_await std::move(writing);
        } else {
            tal::Task<void> making = files->make(to);

            co_await std::move(making);
        }
    } catch (const tal::Trouble& why) {
        trouble = why;
    }

    if (trouble) co_return trouble;

    if (from) {
        if (!to.same(*from)) journal_->note(Journal::Act::rename, {Operation::Trace{Operation::Deed::moved, *from, to, {}, {}, {}}});
    } else if (file) {
        journal_->note(Journal::Act::create, {Operation::Trace{Operation::Deed::created, {}, to, {}, {}, {}}});
    } else {
        journal_->note(Journal::Act::make, {Operation::Trace{Operation::Deed::made, {}, to, {}, {}, {}}});
    }

    if (auto* folder = dynamic_cast<FolderCard*>(card.lock().get())) folder->refresh(std::string{to.name()});

    if (auto* tree = dynamic_cast<TreeCard*>(card.lock().get())) tree->reveal(to);

    co_return std::nullopt;
}

// Alt+P, in a card of properties following a folder card or in that folder card: the rows picked
// in the card that change carried from the entry under the cursor of the folder card onto the
// others marked there, as changes that wait (`PropertiesCard::carry`). With nothing picked, or
// nothing to take them, a window that says how it goes.
void FileActions::carry_over() {
    Pane* pane = workspace_.active();
    auto* card = pane != nullptr ? dynamic_cast<PropertiesCard*>(pane->card()) : nullptr;

    if (const FolderCard* folder = folder_card(); card == nullptr && folder != nullptr)
        for (Card* one : workspace_.cards())
            if (auto* following = dynamic_cast<PropertiesCard*>(one); following != nullptr && following->source() == folder) card = following;

    if (card != nullptr && card->carry()) return;

    auto ok = std::make_shared<tal::Action>("OK");

    (void)open_window(std::make_shared<tal::Message>(said::sheet::title(), said::forms::carry_none(), std::vector<std::shared_ptr<tal::Action>>{ok}));
}

// A card of properties asks to save `changes` (`SaveAsked`): planned (`planned`) and done as one
// operation of the queue (`save`); refused while the queue works on an entry it changes
// (`Operations::occupies`).
void FileActions::start_save(const SaveAsked& asked) {
    std::vector<Edited> targets = asked.card.targets();

    if (std::any_of(targets.begin(), targets.end(), [this](const Edited& one) { return operations_->occupies(one.entry.where); })) {
        tal::Pending<SaveOutcome> outcome = asked.outcome;

        outcome.settle(SaveOutcome{false, {}, said::operations::occupied()});

        return;
    }

    works_.run(save(std::static_pointer_cast<PropertiesCard>(asked.card.shared_from_this()), asked.card.files(), asked.changes, std::move(targets), asked.card.item(), asked.outcome));
}

// Saves `changes` of the entries `targets` (and of `item`) through `files`: their plan
// (`planned`, which may refuse), then an operation of the queue that alters them step by step, the
// first step that fails ending it; the journal notes what it did as one record. The folder card
// the card `card` follows, while it lives, keeps its cursor on the entry under it renamed.
// `outcome` is which changes were written and why the rest were not.
// The checks of files whose tags were written pass to them as they are now (`Checks::carry`).
tal::Task<void> FileActions::save(std::weak_ptr<PropertiesCard> card, tal::Port<tal::fs::Files> files, std::vector<Change> changes, std::vector<Edited> targets, std::optional<Item> item,
                                  tal::Pending<SaveOutcome> outcome) {
    Plan plan;
    std::string why;
    std::vector<tal::fs::Entry> targets_before;

    for (const Edited& one : targets) targets_before.push_back(one.entry);

    try {
        tal::Task<Plan> planning = planned(files, changes, std::move(targets), std::move(item), this_year(tal::Port<tal::Clock>{}));

        plan = co_await std::move(planning);
    } catch (const tal::Trouble& trouble) {
        why = trouble.what();
    }

    std::vector<std::size_t> done;
    std::vector<std::size_t> replayed;

    if (why.empty() && !plan.steps.empty()) {
        std::vector<tal::Path> seen;

        for (const Operation::Trace& step : plan.steps)
            if (std::none_of(seen.begin(), seen.end(), [&step](const tal::Path& one) { return one.same(step.from); })) seen.push_back(step.from);

        const std::string label = seen.size() == 1 ? std::string{seen.front().name()} : said::sheet::entries(seen.size(), std::to_string(seen.size()));

        const std::shared_ptr<Operation> made = operations_->replay(Operation::Kind::alter, files, plan.steps, label);
        tal::Pending<void> ended;
        const tal::Hook heard = operations_->on<tal::Changes>([made, ended](tal::Changes&) mutable {
            if (made->finished() && !ended.settled()) ended.settle();
        });

        if (!made->finished()) co_await ended.task();

        std::vector<bool> stepped(plan.steps.size(), false);

        replayed = made->replayed();

        for (const std::size_t one : replayed) stepped[one] = true;

        for (std::size_t change = 0; change < changes.size(); ++change) {
            bool whole = true;

            for (std::size_t step = 0; step < plan.steps.size(); ++step)
                if (!stepped[step] && std::find(plan.by[step].begin(), plan.by[step].end(), change) != plan.by[step].end()) whole = false;

            if (whole) done.push_back(change);
        }

        if (made->stage() != Stage::done) why = made->troubles().empty() ? said::operations::failed() : made->troubles().back();

        // Tags written leave the sound as it was: its check passes to the file as it is now.
        for (const std::size_t one : replayed) {
            const Operation::Trace& step = plan.steps[one];

            if (step.deed != Operation::Deed::altered || (!step.after.tags && !step.after.fields)) continue;

            const auto before = std::find_if(targets_before.begin(), targets_before.end(), [&step](const tal::fs::Entry& entry) { return entry.where.same(step.from); });

            if (before == targets_before.end()) continue;

            try {
                tal::Task<std::optional<tal::fs::Entry>> looking = files->look(step.from);
                const std::optional<tal::fs::Entry> after = co_await std::move(looking);

                if (after) checks_->carry(*before, *after);
            } catch (const tal::Trouble&) {
            }
        }
    } else if (why.empty()) {
        for (std::size_t change = 0; change < changes.size(); ++change) done.push_back(change);
    }

    outcome.settle(SaveOutcome{true, std::move(done), std::move(why)});

    // The folder last, so that the card has ended its save when the folder tells of the new name.
    const std::shared_ptr<PropertiesCard> held = card.lock();
    FolderCard* folder = held != nullptr ? held->source() : nullptr;
    const std::optional<tal::fs::Entry> current = folder != nullptr ? folder->current() : std::nullopt;

    if (!current) co_return;

    for (const std::size_t one : replayed)
        if (const Operation::Trace& step = plan.steps[one]; step.deed == Operation::Deed::moved && step.from.same(current->where)) folder->refresh(std::string{step.to.name()});
}

// A card of a book or of a comic asks to write its tags by `steps` (`TaggingAsked`), as one
// operation of the queue (`tag`); refused while the queue works on a file they change
// (`Operations::occupies`).
void FileActions::start_tagging(const TaggingAsked& asked) {
    const bool taken = std::any_of(asked.steps.begin(), asked.steps.end(), [this](const Operation::Trace& one) { return operations_->occupies(one.from); });

    if (taken || asked.steps.empty()) {
        tal::Pending<TaggingOutcome> outcome = asked.outcome;

        outcome.settle(TaggingOutcome{!taken, taken ? said::operations::occupied() : std::string{}});

        return;
    }

    works_.run(tag(asked.card.files(), asked.steps, asked.card.tagged_name(), asked.outcome));
}

// Writes the tags of the book `label` by `steps` through `files`: an operation of the queue, the
// first step that fails ending it; the journal notes what it did as one record. `outcome` is that
// it ended, and why when it did not end well.
tal::Task<void> FileActions::tag(tal::Port<tal::fs::Files> files, std::vector<Operation::Trace> steps, std::string label, tal::Pending<TaggingOutcome> outcome) {
    const std::shared_ptr<Operation> made = operations_->replay(Operation::Kind::alter, files, std::move(steps), std::move(label));
    tal::Pending<void> ended;
    const tal::Hook heard = operations_->on<tal::Changes>([made, ended](tal::Changes&) mutable {
        if (made->finished() && !ended.settled()) ended.settle();
    });

    if (!made->finished()) co_await ended.task();

    std::string why;

    if (made->stage() == Stage::failed) why = made->troubles().empty() ? said::operations::failed() : made->troubles().back();

    outcome.settle(TaggingOutcome{true, std::move(why)});
}

// Alt+Y in a card of properties (`CheckAsked`): its files checked whole, as one operation of the
// queue (`check`).
void FileActions::start_check(PropertiesCard& card) {
    std::vector<tal::fs::Entry> entries;
    std::vector<bool> sounds;
    const std::vector<bool> sounding = card.sounds();

    for (std::size_t at = 0; at < card.entries().size(); ++at) {
        if (keep_folder_cards(card.entries()[at])) continue;

        entries.push_back(card.entries()[at]);
        sounds.push_back(at < sounding.size() && sounding[at]);
    }

    if (entries.empty()) return;

    works_.run(check(std::static_pointer_cast<PropertiesCard>(card.shared_from_this()), card.files(), std::move(entries), std::move(sounds)));
}

// A card of properties read its entries (`ChecksAsked`): their checks kept, then in the background
// the sums beside them and whether they are one whole album (`find_more`).
void FileActions::look_up(PropertiesCard& card) {
    std::vector<std::optional<Checked>> kept;

    for (const tal::fs::Entry& one : card.entries()) kept.push_back(keep_folder_cards(one) ? std::nullopt : checks_->find(one));

    card.take_checks(kept, {}, false);
    works_.run(find_more(std::static_pointer_cast<PropertiesCard>(card.shared_from_this()), card.files(), card.entries(), card.described()));
}

// Checks `entries` (`sounds` tells which are sound) through `files` as one operation of the queue,
// the card `card`, while it lives, told how far it is; the checks are kept, and every card of
// properties that shows any of them looks them up anew.
tal::Task<void> FileActions::check(std::weak_ptr<PropertiesCard> card, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, std::vector<bool> sounds) {
    const std::shared_ptr<Operation> made = operations_->check(std::move(files), entries, std::move(sounds));
    tal::Pending<void> ended;

    if (const std::shared_ptr<PropertiesCard> held = card.lock()) held->set_checking(0);

    const tal::Hook heard = operations_->on<tal::Changes>([made, ended, card](tal::Changes&) mutable {
        if (const std::shared_ptr<PropertiesCard> held = card.lock(); held != nullptr && !made->finished())
            held->set_checking(made->size() > 0 ? static_cast<int>(made->bytes() * 100 / made->size()) : 0);

        if (made->finished() && !ended.settled()) ended.settle();
    });

    if (!made->finished()) co_await ended.task();

    for (const auto& [entry, one] : made->checks()) checks_->put(entry, one);

    if (const std::shared_ptr<PropertiesCard> held = card.lock()) held->set_checking(std::nullopt);

    for (Card* one : workspace_.cards()) {
        auto* shown = dynamic_cast<PropertiesCard*>(one);

        if (shown == nullptr) continue;

        const bool touched = std::any_of(shown->entries().begin(), shown->entries().end(), [&entries](const tal::fs::Entry& entry) {
            return std::any_of(entries.begin(), entries.end(), [&entry](const tal::fs::Entry& checked) { return checked.where.same(entry.where); });
        });

        if (touched) look_up(*shown);
    }
}

// What a card of properties shows beyond the checks kept: for one file, the sums beside it in its
// folder; for several sounds that share their album, whether no other file of their folders is of
// it (one whole album). The card hears it while it lives.
tal::Task<void> FileActions::find_more(std::weak_ptr<PropertiesCard> card, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, std::vector<std::optional<tal::meta::Description>> described) {
    std::vector<std::vector<Beside>> beside(entries.size());
    bool whole = false;

    if (entries.size() == 1 && !keep_folder_cards(entries.front())) {
        tal::Task<std::vector<Beside>> looking = sums_beside(files, entries.front());

        beside.front() = co_await std::move(looking);
    } else if (entries.size() > 1 && described.size() == entries.size()) {
        std::optional<std::pair<std::string, std::string>> album;
        bool alike = true;

        for (std::size_t at = 0; at < entries.size() && alike; ++at) {
            if (!described[at] || medium_of(*described[at]) != Medium::sound) {
                alike = false;

                break;
            }

            const Track track = track_of(entries[at].where, *described[at], 0);
            const std::pair<std::string, std::string> own{track.album, track.album_artist};

            if (track.album.empty() || (album && *album != own)) alike = false;

            album = own;
        }

        whole = alike;

        std::vector<tal::Path> folders;

        for (const tal::fs::Entry& one : entries)
            if (std::none_of(folders.begin(), folders.end(), [&one](const tal::Path& held) { return held.same(one.where.parent()); })) folders.push_back(one.where.parent());

        for (const tal::Path& folder : folders) {
            if (!whole) break;

            std::vector<tal::fs::Entry> listed;

            try {
                tal::Task<std::vector<tal::fs::Entry>> listing = files->list(folder);

                listed = co_await std::move(listing);
            } catch (const tal::Trouble&) {
                whole = false;
            }

            for (const tal::fs::Entry& other : listed) {
                if (!whole) break;

                if (other.type != tal::fs::Type::file || std::any_of(entries.begin(), entries.end(), [&other](const tal::fs::Entry& one) { return one.where.same(other.where); })) continue;

                try {
                    tal::Task<tal::meta::Description> describing = tal::meta::described(other.where, files);
                    const tal::meta::Description told = co_await std::move(describing);

                    if (medium_of(told) != Medium::sound) continue;

                    const Track track = track_of(other.where, told, 0);

                    if (album && track.album == album->first && track.album_artist == album->second) whole = false;
                } catch (const tal::Trouble&) {
                }
            }
        }
    }

    const std::shared_ptr<PropertiesCard> held = card.lock();

    if (held == nullptr || held->entries().size() != entries.size()) co_return;

    for (std::size_t at = 0; at < entries.size(); ++at)
        if (!held->entries()[at].where.same(entries[at].where)) co_return;

    std::vector<std::optional<Checked>> kept;

    for (const tal::fs::Entry& one : held->entries()) kept.push_back(keep_folder_cards(one) ? std::nullopt : checks_->find(one));

    held->take_checks(std::move(kept), std::move(beside), whole);
}

// Alt+Z: the card of the journal of changes, shown in its pane, which becomes active; a new card in
// the active pane when there is none.
void FileActions::show_journal() {
    for (Card* one : workspace_.cards())
        if (dynamic_cast<JournalCard*>(one) != nullptr) {
            workspace_.pick(*one);

            return;
        }

    if (Pane* pane = workspace_.active()) (void)workspace_.add(std::make_shared<JournalCard>(journal_), *pane);
}

// F7: the card of the queue, shown in its pane, which becomes active; a new card in the active
// pane when there is none.
void FileActions::show_queue() {
    for (Card* one : workspace_.cards())
        if (dynamic_cast<QueueCard*>(one) != nullptr) {
            workspace_.pick(*one);

            return;
        }

    if (Pane* pane = workspace_.active()) (void)workspace_.add(std::make_shared<QueueCard>(operations_), *pane);
}

// Shows the question of `one`, or else of the first operation that asks and was not waved away,
// unless a question is shown already. A question closed unanswered is waved away until it is asked
// anew or recalled from the view of the queue.
void FileActions::ask(std::shared_ptr<Operation> one) {
    if (asking_.lock() != nullptr) return;

    if (const std::shared_ptr<Operation> waived = waived_.lock(); waived != nullptr && waived->stage() != Stage::asking) waived_.reset();

    if (one == nullptr)
        for (const std::shared_ptr<Operation>& other : operations_->all())
            if (other->stage() == Stage::asking && other != waived_.lock()) {
                one = other;

                break;
            }

    if (one == nullptr || one->stage() != Stage::asking || !one->question()) return;

    auto form = std::make_shared<QuestionForm>(one);
    const std::weak_ptr<Operation> asked_of = one;

    asking_ = form;
    hooks_.add(form->on<tal::Closed>([this, asked_of](tal::Closed&) {
        const std::shared_ptr<Operation> still = asked_of.lock();

        asking_.reset();

        if (still != nullptr && still->stage() == Stage::asking) waived_ = still;

        ask();
    }));

    if (open_window(form)) form->focus_first();
}

// How long the foot of the screen says how the queue ended.
constexpr std::chrono::milliseconds ended_told{10000};

// The foot of the screen: while operations are unfinished, the bar of the queue (`TaskBar`) alone;
// once the queue came to its end, how it ended for a while (`ended_told`): how the coming in into a
// library ended, else the sign and the words of the last operation that ended (`ended_said`; one
// that failed before others), in the class "failed" when it failed; else another note (`note`)
// until the clipboard changes, what twa gave the clipboard, plain, or nothing.
void FileActions::show_sum() {
    const std::shared_ptr<Operation> shelved = shelved_.lock();
    std::shared_ptr<Operation> ended;

    std::erase_if(seen_ended_, [](const std::weak_ptr<Operation>& one) { return one.expired(); });

    for (const std::shared_ptr<Operation>& one : operations_->all()) {
        if (!one->finished() || std::any_of(seen_ended_.begin(), seen_ended_.end(), [&one](const std::weak_ptr<Operation>& seen) { return seen.lock() == one; })) continue;

        seen_ended_.push_back(one);

        if (ended == nullptr || ended->stage() != Stage::failed) ended = one;
    }

    if (ended != nullptr && ended != shelved) last_ended_ = ended;

    tasks_.show(*operations_);

    if (operations_->busy()) {
        summary_.text = std::string{};
        summary_.drop_class("failed");
        summary_.set_share(tal::Share{0, 0});

        return;
    }

    summary_.set_share(tal::Share{1, 0});

    if (shelved != nullptr && shelved->finished()) {
        const std::string items = std::to_string(shelved_items_);

        if (shelved->stage() == Stage::done) note_ = shelved_review_ ? said::review::done(items) : said::intake::done(items);
        else note_ = said::intake::stopped(shelved->troubles().empty() ? twa::staged(shelved->stage()) : shelved->troubles().back());

        shelved_.reset();
        last_ended_.reset();
    } else if (const std::shared_ptr<Operation> last = last_ended_.lock()) {
        const std::string sign = tasks_.sign(last->stage());

        note_ = (sign.empty() ? std::string{} : sign + " ") + ended_said(*last);
        ended_note_ = note_;
        last_ended_.reset();

        if (last->stage() == Stage::failed) summary_.add_class("failed");
        else summary_.drop_class("failed");

        if (tal::Document* document = summary_.document())
            ended_timer_ = document->after(ended_told, [this](tal::Timer&) {
                if (note_ != ended_note_) return;

                note_.clear();
                summary_.drop_class("failed");
                show_sum();
            });
    }

    if (const std::shared_ptr<const std::string> waiting = waiting_.lock()) {
        summary_.text = *waiting;

        return;
    }

    if (!note_.empty()) {
        summary_.text = note_;

        return;
    }

    if (!handed_) {
        summary_.text = std::string{};

        return;
    }

    const std::size_t held = handed_->paths.size();
    const std::string items = said::clipboard::items(held, std::to_string(held));

    summary_.text = handed_->how == tal::Handing::cut ? said::clipboard::cut(items) : said::clipboard::copied(items);
}

// The coming in `one` into a library (or the putting right of the review of one, `reviewing`), of
// `items` items, put into the queue: the foot of the screen says how it ended.
void FileActions::queue_shelving(const std::shared_ptr<Operation>& one, std::size_t items, bool reviewing) {
    shelved_ = one;
    shelved_items_ = items;
    shelved_review_ = reviewing;
    note_.clear();
    show_sum();
}

// Del on the operation `one` in the queue: one that has not begun goes at once; one under way or
// paused is asked about first in a window in the class "error", since a stopped operation cannot
// be resumed: what it did so far stays (Ctrl+Z takes it back), a file copied halfway goes. "Back"
// keeps it as it is, "Pause" pauses it (for one that can be), "Stop" (the primary) stops it. A
// review read already goes off the list, with what it read.
void FileActions::stop(const std::shared_ptr<Operation>& one) {
    if (one != nullptr && one->finished() && one->kind() == Operation::Kind::review) operations_->forget(*one);

    if (one == nullptr || one->finished()) return;

    if (!one->started()) {
        one->cancel();

        return;
    }

    const std::string done = std::to_string(one->done());
    const std::string total = std::to_string(one->total());
    const std::string where = one->destination().text();
    std::string text;

    if (one->kind() == Operation::Kind::copy) text = said::operations::stop_copied(done, total, where);
    else if (one->kind() == Operation::Kind::move) text = said::operations::stop_moved(done, total, where);
    else text = said::operations::stop_done(done, total);

    if (one->size() > 0) text += "\n" + said::operations::stop_half();

    text += "\n" + said::operations::stop_final();

    auto back = std::make_shared<tal::Action>(said::operations::back());
    auto pause = std::make_shared<tal::Action>(said::operations::pause());
    auto stop = std::make_shared<tal::Action>(said::operations::stop());
    std::vector<std::shared_ptr<tal::Action>> actions{back};

    if (one->pausable() && one->stage() != Stage::paused) actions.push_back(pause);

    actions.push_back(stop);

    auto question = std::make_shared<tal::Message>(said::operations::stop_title(), twa::described(*one) + "\n" + text, actions);
    const std::weak_ptr<Operation> asked = one;

    question->add_class("error");
    make_primary(*question, *stop);
    hooks_.add(stop->on<tal::Run>([asked](tal::Run&) {
        if (const std::shared_ptr<Operation> held = asked.lock()) held->cancel();
    }));
    hooks_.add(pause->on<tal::Run>([asked](tal::Run&) {
        if (const std::shared_ptr<Operation> held = asked.lock()) held->pause();
    }));
    if (open_window(question))
        if (tal::Button* chosen = button_of(*question, *stop)) hooks_.add(standing(*question, *chosen));
}

// `text` at the foot of the screen while nothing goes on, until twa gives the clipboard something
// or pastes.
void FileActions::note(std::string text) {
    note_ = std::move(text);
    show_sum();
}

// `text` at the foot of the screen, before anything else there, while what is given back lives
// (until `end_waiting`), once the wait it tells of has lasted long enough to be seen
// (`tell_waiting`).
std::shared_ptr<const std::string> FileActions::start_waiting(std::string text) {
    auto told = std::make_shared<const std::string>(std::move(text));

    works_.run(tell_waiting(told));

    return told;
}

// Shows what `told` says a moment later, unless the wait is over by then: most are over at once.
tal::Task<void> FileActions::tell_waiting(std::weak_ptr<const std::string> told) {
    co_await tal::after(std::chrono::milliseconds{300});

    if (told.expired()) co_return;

    waiting_ = told;
    show_sum();
}

// The wait `told` is over, and `told` let go: the foot says again what it said before.
void FileActions::end_waiting(std::shared_ptr<const std::string>& told) {
    const bool shown = waiting_.lock() == told;

    told.reset();

    if (shown) show_sum();
}

// What twa gave the clipboard, shown: the paths cut in the rows of every folder card, and the foot
// of the screen.
void FileActions::show_clipped() {
    const std::vector<tal::Path> cut = handed_ && handed_->how == tal::Handing::cut ? handed_->paths : std::vector<tal::Path>{};

    for (Card* one : workspace_.cards())
        if (auto* folder = dynamic_cast<FolderCard*>(one)) folder->cut(cut);

    show_sum();
}

// Copy or Cut (`how`) for the entries chosen: their paths go to the clipboard, and twa remembers
// what it gave (`show_clipped` shows it); none the queue works on is cut (`Operations::occupies`).
void FileActions::hand(tal::Handing how) {
    std::vector<tal::fs::Entry> entries = chosen();

    if (how == tal::Handing::cut) std::erase_if(entries, [this](const tal::fs::Entry& one) { return operations_->occupies(one.where); });

    if (entries.empty()) return;

    if (const FolderCard* card = folder_card(); card != nullptr && card->computer() && how == tal::Handing::cut) return;

    tal::Handed given;

    given.how = how;

    for (const tal::fs::Entry& one : entries) given.paths.push_back(one.where);

    handed_ = given;
    note_.clear();
    show_clipped();
    works_.run([](tal::Port<tal::Clipboard> board, tal::Handed what) -> tal::Task<void> {
        tal::Task<bool> giving = board->give(std::move(what));

        (void)co_await std::move(giving);
    }(clipboard_, std::move(given)));
}

// "Copy path" or "Copy name" (`what`): the text of the entries chosen (`copied_texts`) goes to the
// clipboard (`give_text`).
void FileActions::copy_as_text(Copying what) { give_text(copied_texts(what), what); }

// The paths or names (`what`) of what is chosen, one for each line, as the system writes paths
// (`Path::system_text`): of the row under a tree's cursor, or of the places a folder card has
// chosen (`FolderCard::places_chosen`); a root, which has no name, by its path.
std::vector<std::string> FileActions::copied_texts(Copying what) const {
    const auto said = [what](const tal::Path& where) { return what == Copying::name && !where.name().empty() ? std::string{where.name()} : where.system_text(); };

    if (const TreeCard* tree = tree_card()) return tree->entry() ? std::vector<std::string>{said(tree->entry()->where)} : std::vector<std::string>{};

    const FolderCard* card = folder_card();

    if (card == nullptr) return {};

    std::vector<std::string> made;

    for (const tal::Path& one : card->places_chosen()) made.push_back(said(one));

    return made;
}

// `lines`, the paths or names (`what`) of entries, to the clipboard as text, one for each line: the
// foot of the screen says what went there (the text itself when one), and the entries twa gave
// the clipboard before are no longer held (no longer shown cut, nothing to paste); a clipboard that
// does not take the text says so and keeps what it had.
void FileActions::give_text(std::vector<std::string> lines, Copying what) {
    if (lines.empty()) return;

    std::string text;

    for (const std::string& one : lines) text += (text.empty() ? "" : "\n") + one;

    const std::string count = std::to_string(lines.size());
    const std::string said = lines.size() == 1     ? said::clipboard::text(lines.front())
                             : what == Copying::path ? said::clipboard::lines(said::clipboard::paths(lines.size(), count))
                                                     : said::clipboard::lines(said::clipboard::names(lines.size(), count));

    works_.run([](FileActions* self, tal::Port<tal::Clipboard> board, std::string given, std::string told) -> tal::Task<void> {
        bool went = false;

        try {
            tal::Task<bool> giving = board->copy(std::move(given));

            went = co_await std::move(giving);
        } catch (const tal::Trouble&) {
        }

        if (went) self->handed_.reset();

        self->note_ = went ? std::move(told) : said::clipboard::refused();
        self->show_clipped();
    }(this, clipboard_, std::move(text), said));
}

// Paste: what the clipboard holds goes into the folder of the active folder card, or of the row
// under the cursor of a tree (`paste_into`); nothing in this computer nor in the trash.
void FileActions::paste() {
    if (const TreeCard* tree = tree_card()) {
        if (const std::optional<tal::Path> into = tree->place(); into && *into != trash_place()) works_.run(paste_into(tree->files(), *into));

        return;
    }

    FolderCard* card = folder_card();

    if (card == nullptr || !card->changeable()) return;

    works_.run(paste_into(card->files(), card->folder()));
}

// What the clipboard holds, put into `to` through `files`: copied, or moved when it was cut, all
// but what lies in `to` already; a path that is gone goes as it is, and the operation meets the
// trouble. What twa gave before is forgotten once the clipboard holds something else, and a cut,
// once pasted, leaves the clipboard empty, as in Explorer.
tal::Task<void> FileActions::paste_into(tal::Port<tal::fs::Files> files, tal::Path to) {
    tal::Task<std::optional<tal::Handed>> taking = clipboard_->taken();
    const std::optional<tal::Handed> held = co_await std::move(taking);

    if (!note_.empty()) {
        note_.clear();
        show_sum();
    }

    if (handed_ && held != handed_) {
        handed_.reset();
        show_clipped();
    }

    if (!held) co_return;

    const bool cut = held->how == tal::Handing::cut;
    std::shared_ptr<const std::string> waiting = start_waiting(said::operations::checking_pasted());
    std::vector<tal::fs::Entry> entries;

    for (const tal::Path& one : held->paths) {
        if (cut && one.parent().same(to)) continue;

        tal::fs::Entry entry;

        entry.where = one;

        try {
            tal::Task<std::optional<tal::fs::Entry>> looking = files->look(one);

            if (std::optional<tal::fs::Entry> found = co_await std::move(looking)) entry = std::move(*found);
        } catch (const tal::Trouble&) {
        }

        entries.push_back(std::move(entry));
    }

    end_waiting(waiting);

    if (entries.empty()) co_return;

    queue_arrival(cut ? Operation::Kind::move : Operation::Kind::copy, files, std::move(entries), to);

    if (!cut) co_return;

    handed_.reset();
    show_clipped();

    tal::Task<bool> emptying = clipboard_->give(tal::Handed{});

    (void)co_await std::move(emptying);
}

// The question of `one`, recalled from the view of the queue: asked again, though it was waved
// away.
void FileActions::ask_again(std::shared_ptr<Operation> one) {
    waived_.reset();
    ask(std::move(one));
}

// The copy or move (`kind`) of `entries` through `files` into `to`, which the screen puts in the
// queue, compared with a library they come into (`ArrivalAsked`).
void FileActions::queue_arrival(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to) {
    ArrivalAsked arrival{kind, std::move(files), std::move(entries), std::move(to)};

    tell(arrival);
}

}
