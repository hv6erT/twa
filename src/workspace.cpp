#include "workspace.hpp"

#include <algorithm>
#include <string>

#include "panewords.hpp"
#include "said.hpp"
#include "tree.hpp"

namespace twa {

// The workspace of twa: what the panes know of files is held here, for their folder cards and trees
// (`give_habits`), and what of files comes to them the folder cards and the trees take themselves
// (`FolderView::welcome`, `TreeView::welcome`), which tell it as `Delivered`. A pane whose last
// card went remembers the folder it showed (`last_folder`); entries that landed light no pane
// anymore.
Workspace::Workspace() : tal::workspace::Workspace(pane_words()) {
    heard_.add(on<tal::workspace::Joined>([this](tal::workspace::Joined& what) { give_habits_to(what.card); }));
    heard_.add(on<tal::workspace::Emptied>([this](tal::workspace::Emptied& what) { keep_last_folder(what.pane, what.last); }));
    heard_.add(on<EntriesLanded>([this](EntriesLanded&) { clear_aims(); }));
}

// What choosing `pane` does with the entry to open: the active pane keeps a folder in its card and
// a file in a new card there, the others take a new card.
Target EntryChoice::offered(const Pane& pane, bool active) const {
    (void)pane;

    return Target{active && opening.folder ? said::choose::here() : said::choose::new_card(), active};
}

// Begins the choice `one` of a pane: one that opens a card (its `kind` `open`: of `entry` of
// `files`, a `folder` or not, from the card `card`) is told on once made (`EntryChoice`), one that
// moves the card `card` moves it.
void Workspace::choose(Choice one) {
    if (one.kind == Choice::Kind::open) choose(std::make_shared<EntryChoice>(std::move(one)));
    else choose(std::make_shared<tal::workspace::CardChoice>(pane_words(), one.card, one.kind == Choice::Kind::card));
}

// The kind of the choice under way, or none.
std::optional<Choice::Kind> Workspace::chosen_kind() const {
    if (choosing() == nullptr) return std::nullopt;

    const auto* card = dynamic_cast<const tal::workspace::CardChoice*>(choosing().get());

    if (card == nullptr) return Choice::Kind::open;

    return card->carried() ? Choice::Kind::card : Choice::Kind::move;
}

// The folder the last card of `pane` showed, which "Open a card" starts from; none while there was
// none.
std::optional<tal::Path> Workspace::last_folder(const Pane& pane) const {
    const auto found = std::find_if(left_.begin(), left_.end(), [&pane](const Left& one) { return one.pane.lock().get() == &pane; });

    return found != left_.end() ? std::optional<tal::Path>{found->folder} : std::nullopt;
}

// Remembers the folder `last`, the last card of `pane`, showed, when it is a folder card of one
// (not this computer); panes that went are forgotten.
void Workspace::keep_last_folder(Pane& pane, const Card& last) {
    const auto* folder = dynamic_cast<const FolderCard*>(&last);

    if (folder == nullptr || folder->computer()) return;

    std::erase_if(left_, [&pane](const Left& one) {
        const std::shared_ptr<tal::Node> held = one.pane.lock();

        return held == nullptr || held.get() == &pane;
    });
    left_.push_back(Left{pane.weak_from_this(), folder->folder()});
}

// Keeps the memory of the lists of folders on the network in the folder `place` of `files` from
// now on; the folder cards reading take it at once (`FolderCard::remember`).
void Workspace::recall_in(tal::Port<tal::fs::Files> files, tal::Path place) {
    recall_->keep_in(std::move(files), std::move(place));
    give_habits();
}

// Holds `one` as the system's trash the folder cards show (`give_habits`).
void Workspace::set_trash(std::shared_ptr<SystemTrash> one) {
    trash_ = std::move(one);
    give_habits();
}

// Gives every card what `give_habits_to` does.
void Workspace::give_habits() {
    for (Card* one : cards()) give_habits_to(*one);
}

// Gives `card`, a folder card, the habits of the folders (`habits`: the orders and the columns
// chosen by hand in them), which it takes on as it shows a folder and keeps its own in, the places
// of the network kept (`places`), which this computer shows and a share gone into joins, the visits
// of the folders (`visits`), which this computer shows the most of, the memory of the lists of
// folders on the network (`recall`), the system's trash (`trash`), the favourites and the weights
// of the folders, which they share; every tree gets those places too, for its network, and the
// weights.
void Workspace::give_habits_to(Card& card) const {
    if (auto* folder = dynamic_cast<FolderCard*>(&card)) {
        folder->remember(habits_, places_, visits_, recall_, trash_);
        folder->set_favourites(favourites_);
        folder->set_weights(weights_);
    } else if (auto* tree = dynamic_cast<TreeCard*>(&card)) {
        tree->set_places(places_);
        tree->set_weights(weights_);
    }
}

// Forgets every visit of the folders: the folder cards of this computer show none visited most.
void Workspace::forget_visits() {
    visits_->clear();

    for (Card* one : cards())
        if (auto* folder = dynamic_cast<FolderCard*>(one); folder != nullptr && folder->computer()) folder->refresh();
}

// Holds `all` as the favourites, which every folder card of this computer shows.
void Workspace::set_favourites(std::vector<tal::Path> all) {
    favourites_ = std::move(all);

    for (Card* one : cards())
        if (auto* folder = dynamic_cast<FolderCard*>(one)) folder->set_favourites(favourites_);
}

}
