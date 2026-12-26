#include "workspace.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "tal/document.hpp"
#include "tal/layout.hpp"

#include "album.hpp"
#include "historycard.hpp"
#include "arrangement.hpp"
#include "folder.hpp"
#include "following.hpp"
#include "info.hpp"
#include "layouts.hpp"
#include "bookcard.hpp"
#include "properties.hpp"
#include "said.hpp"
#include "about.hpp"
#include "tidying.hpp"
#include "tree.hpp"

namespace twa {

namespace {

// The rows the workspace keeps at least: with fewer on the screen, the bars over and under it give
// up theirs.
constexpr int roomy = 10;

// The name of `folder` as the words by the pointer say it: its own name, the whole path for a root,
// "Trash" for the system's trash.
std::string named(const tal::Path& folder) {
    if (folder == trash_place()) return said::folder::trash();

    const std::string_view name = folder.name();

    return name.empty() ? folder.text() : std::string{name};
}

// How entries dropped into `folder` go: thrown away into the system's trash, or put there.
Aiming aiming_into(const tal::Path& folder) { return folder == trash_place() ? Aiming::remove : Aiming::target; }

// The panes under `from` in the order of the tree: a split's children one after another, each
// pane once.
void gather_panes(tal::Node& from, std::vector<Pane*>& into) {
    if (auto* pane = dynamic_cast<Pane*>(&from)) {
        into.push_back(pane);

        return;
    }

    if (dynamic_cast<tal::Split*>(&from) == nullptr) return;

    for (tal::Node& child : from.children()) gather_panes(child, into);
}

// The splits under `from`, each before those inside it.
void gather_splits(tal::Node& from, std::vector<tal::Split*>& into) {
    auto* split = dynamic_cast<tal::Split*>(&from);

    if (split == nullptr) return;

    into.push_back(split);

    for (tal::Node& child : from.children()) gather_splits(child, into);
}

// Whether `folder` takes `entries`: it is not the folder they lie in, nor one of them or inside
// one.
bool takes(const tal::Path& folder, const EntriesCarried& entries) {
    return std::none_of(entries.entries.begin(), entries.entries.end(), [&folder](const tal::fs::Entry& one) { return one.where.parent().same(folder) || folder.within(one.where); });
}

}

// A workspace, in the class "workspace": the panes of a layout over the whole of its room, each
// holding its own cards and showing one of them. A press of a mouse button in a pane makes it the
// active one, as a focus moved there by the mouse does; while panes are being chosen (`choose`) it
// chooses the pane instead ("+" on its strip asking for a new card). A card carried over a pane is
// taken by it where a drop changes something: dropped on a gap of its strip it goes there, dropped
// on another pane's view it goes to the end of that pane's cards, the words by the pointer naming
// the pane; a pane its last card leaves stays empty. Entries carried over the row of a folder (or
// "..") in a view of the same files are taken to be copied or moved into that folder when it takes
// them (`Delivered`), the row lit meanwhile; over a card on a strip that is not shown, a folder
// card of the same files, into its folder; carried elsewhere over a pane that shows another folder
// of the same files, into that folder, the pane lit meanwhile. The words by the pointer name the
// folder (`Carriage::set_aim`). A row or such a card under them for 800 ms, filling meanwhile,
// opens (`follow_spring`, `follow_card_spring`), the words saying so; a list under them at its
// first or last row moves, its pane showing which way (`Pane::set_leaning`). A pane's strip picks
// and closes its cards; "+" on it is told on as `CardAsked`, "Open a card" of an empty pane as
// `OpenAsked`, a card lifted off a strip and landed as `CardLifted` and `CardLanded`, entries
// carried off a card landing as `EntriesLanded`. A focus that waits for a pane to be laid out
// (`activate`) goes in once the workspace is. The workspace tells `Shown` whenever which card a
// pane shows, the active pane, the cards or the choice change.
Workspace::Workspace() {
    set_classes({"workspace"});
    set_share(tal::Share{1, roomy});

    hooks_.add(on<tal::MouseEvent>(
        [this](tal::MouseEvent& what) {
            if (what.press != tal::Press::down) return;

            for (tal::Node* at = &what.target(); at != nullptr && at != this; at = at->parent())
                if (auto* pane = dynamic_cast<Pane*>(at)) {
                    if (choice_) {
                        what.take();
                        (void)choose_pane(*pane, pane->adding_at(what.screen));

                        return;
                    }

                    active_ = pane->weak_from_this();
                    touch(*pane);
                    light(pane);
                    tell_shown();

                    return;
                }
        },
        tal::Phase::capture));

    hooks_.add(on<tal::Arranged>([this](tal::Arranged&) {
        const std::shared_ptr<tal::Node> waiting = focusing_.lock();

        focusing_.reset();

        if (auto* pane = dynamic_cast<Pane*>(waiting.get()); pane != nullptr && active() == pane) pane->focus_in();
    }));

    hooks_.add(on<tal::DragOver>([this](tal::DragOver& what) {
        over_ = what.screen;

        if (auto* load = dynamic_cast<Carriage*>(what.carried.get())) load->clear_aim();

        Pane* pane = nullptr;

        for (tal::Node* at = &what.target(); at != nullptr && at != this; at = at->parent())
            if ((pane = dynamic_cast<Pane*>(at)) != nullptr) break;

        bool taken = false;
        bool entries = false;
        std::optional<Pane::Aim> aim;
        std::optional<Landing> lit;
        std::optional<std::size_t> waited;

        if (pane != nullptr) {
            if (auto* load = dynamic_cast<CardCarried*>(what.carried.get())) {
                const std::shared_ptr<Card> card = load->card.lock();

                if (card != nullptr) {
                    aim = pane->aim_at(what.screen, *card);
                    taken = aim ? aim->slot.has_value() : pane_of(*card) != pane;
                }

                if (taken) load->set_aim(said::drag::pane(std::to_string(pane->number())), Aiming::target);
            } else if (auto* carried = dynamic_cast<EntriesCarried*>(what.carried.get()); carried != nullptr && !carried->entries.empty()) {
                if (std::optional<Landing> landed = landing(*pane, *carried, what.screen)) {
                    taken = landed->fits;

                    if (taken) lit = std::move(landed);
                } else if (const std::optional<std::size_t> card = strip_landing(*pane, *carried, what.screen)) {
                    taken = true;
                    waited = card;
                    const tal::Path& into = dynamic_cast<const FolderCard&>(*pane->cards()[*card]).folder();

                    carried->set_aim(named(into), aiming_into(into));
                } else if (receives(*pane, *carried)) {
                    entries = taken = true;

                    if (const auto* view = dynamic_cast<const FolderView*>(pane->view())) carried->set_aim(named(view->folder().folder()), aiming_into(view->folder().folder()));
                }
            }
        }

        if (waited) follow_card_spring(*pane, *waited);
        else follow_spring(pane, lit);

        if (auto* carried = dynamic_cast<EntriesCarried*>(what.carried.get()); carried != nullptr && taken) {
            const bool waiting = spring_ && spring_->ticks > 0;

            if (lit) carried->set_aim(named(lit->folder), aiming_into(lit->folder), waiting);
            else if (waited) carried->set_aim(carried->aim(), carried->aiming(), waiting);
        }

        for (Pane* one : panes()) {
            const std::optional<std::size_t> row = one == pane && lit ? std::optional<std::size_t>{lit->row} : std::nullopt;

            one->set_receiving(one == pane && entries);
            one->aim(one == pane ? aim : std::nullopt);

            if (auto* view = dynamic_cast<FolderView*>(one->view())) {
                view->aim(row);
                one->set_leaning(one == pane ? view->leaning_at(what.screen) : std::nullopt);
            } else {
                one->set_leaning(std::nullopt);
            }

            if (auto* view = dynamic_cast<TreeView*>(one->view())) view->aim(row);
        }

        if (taken) what.accept(pane->taker());
    }));
}

// Holds `decks` in panes laid out as the layout called `layout` says, one deck a pane, and the
// splits in `parts` when they fit. A layout of another name, a count of decks other than its
// panes', throws std::invalid_argument; a deck without cards leaves its pane empty. The first pane
// becomes the active one.
void Workspace::hold(std::vector<Deck> decks, std::string_view layout, std::vector<double> parts) {
    const Layout* found = layout_of(layout);

    if (found == nullptr) throw std::invalid_argument{"twa::Workspace::hold: no layout \"" + std::string{layout} + "\""};

    if (decks.size() != panes_of(found->shape)) throw std::invalid_argument{"twa::Workspace::hold: not a deck a pane"};

    choice_.reset();

    std::vector<std::shared_ptr<Pane>> made;

    for (Deck& one : decks) {
        auto pane = std::make_shared<Pane>();

        pane->hold(std::move(one));
        made.push_back(std::move(pane));
    }

    active_ = made.front()->weak_from_this();
    place(std::move(made), found->id, parts);
    give_habits();
    light(active());
    renumber();
    tell_shown();
}

// Every card, pane after pane, each pane's in order.
std::vector<Card*> Workspace::cards() const {
    std::vector<Card*> made;

    for (const Pane* pane : panes())
        for (const std::shared_ptr<Card>& one : pane->cards()) made.push_back(one.get());

    return made;
}

// Puts `card` at the end of the cards of `into` and gives it, shown there, the pane made active.
Card& Workspace::add(std::shared_ptr<Card> card, Pane& into) {
    Card& made = *card;

    into.put(std::move(card), into.cards().size());
    give_habits();
    into.show(made);
    activate(into);
    point_arrows();

    return made;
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

// Gives every folder card the habits of the folders (`habits`: the orders and the columns chosen by
// hand in them), which it takes on as it shows a folder and keeps its own in, the places of the
// network kept (`places`), which this computer shows and a share gone into joins, the visits of the
// folders (`visits`), which this computer shows the most of, the memory of the lists of folders on
// the network (`recall`), the system's trash (`trash`), the favourites and the weights of the
// folders, which they share; every tree gets those places too, for its network, and the weights.
void Workspace::give_habits() {
    for (Card* one : cards())
        if (auto* folder = dynamic_cast<FolderCard*>(one)) {
            folder->remember(habits_, places_, visits_, recall_, trash_);
            folder->set_favourites(favourites_);
            folder->set_weights(weights_);
        } else if (auto* tree = dynamic_cast<TreeCard*>(one)) {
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

// Closes `card`: its pane shows the card before it (after it, for the first), or nothing when it
// was the pane's only one (`take_out`). A busy card (`Card::busy`) stays, told on as `CloseHeld`,
// unless `anyway`. False for a card in no pane, and for one that stays.
bool Workspace::close(Card& card, bool anyway) {
    Pane* pane = pane_of(card);

    if (pane == nullptr) return false;

    if (card.busy() && !anyway) {
        CloseHeld told_on{card};

        notify(told_on);

        return false;
    }

    (void)take_out(*pane, card);

    if (pane == active()) activate(*pane);

    point_arrows();
    tell_shown();

    return true;
}

// Puts `made` in the place of `card` among the cards of its pane, just before it, and lets `card`
// go: the pane shows `made` when it showed `card` (`Pane::take`). The active pane stays as it is.
// False for a card in no pane.
bool Workspace::replace(Card& card, std::shared_ptr<Card> made) {
    Pane* pane = pane_of(card);

    if (pane == nullptr || made == nullptr) return false;

    pane->put(std::move(made), *pane->place_of(card));
    (void)pane->take(card);
    give_habits();
    point_arrows();
    tell_shown();

    return true;
}

// Moves `card` into the gap `slot` of the cards of `into` (0 before the first, the count after the
// last; none after the last) and shows it there, the pane made active; the pane it leaves may stay
// empty (`take_out`). Within its own pane it changes places only, the pane showing what it showed. A
// card in no pane, and a gap where it stands already, do nothing, and false says so.
bool Workspace::move(Card& card, Pane& into, std::optional<std::size_t> slot) {
    Pane* from = pane_of(card);

    if (from == nullptr) return false;

    const std::size_t at = *from->place_of(card);
    const std::size_t gap = std::min(slot.value_or(into.cards().size()), into.cards().size());

    if (from == &into) {
        if (gap == at || gap == at + 1) return false;

        Card* was = into.card();
        std::shared_ptr<Card> held = into.take(card);

        if (held == nullptr) return false;

        into.put(std::move(held), gap > at ? gap - 1 : gap);
        into.show(*was);
        tell_shown();

        return true;
    }

    std::shared_ptr<Card> held = take_out(*from, card);

    into.put(std::move(held), gap);
    into.show(card);
    activate(into);
    point_arrows();

    return true;
}

// Shows `card` in its pane, which becomes active.
void Workspace::pick(Card& card) {
    Pane* pane = pane_of(card);

    if (pane == nullptr) return;

    pane->show(card);
    activate(*pane);
    point_arrows();
}

// Shows in the active pane the card after its shown one (before it, when `back`), round the ends.
void Workspace::cycle(bool back) {
    Pane* pane = active();

    if (pane == nullptr || pane->card() == nullptr) return;

    const std::size_t many = pane->cards().size();
    const std::size_t at = *pane->place_of(*pane->card());

    pane->show(*pane->cards()[back ? (at + many - 1) % many : (at + 1) % many]);
    activate(*pane);
    point_arrows();
}

// Lays the panes out as the layout called `layout` says (another name does nothing), its cell
// `chosen` picked by the person (see `seated`): the panes there were keep their cards and sit in
// their cells in order; a new pane is empty; the cards of the panes past the layout's join the
// chosen cell's pane, after its own. The active pane stays active while it stays; when it goes,
// the pane its cards joined is, showing the card it showed.
void Workspace::lay(std::string_view layout, std::optional<std::size_t> chosen) {
    const Layout* found = layout_of(layout);

    if (found == nullptr || panes().empty()) return;

    const std::vector<Pane*> old = panes();
    Pane* was = active();
    Card* showing = was != nullptr ? was->card() : nullptr;
    const std::vector<Seat> seats = seated(old.size(), panes_of(found->shape), chosen);
    std::vector<std::shared_ptr<Pane>> made;
    Pane* taking = nullptr;

    for (const Seat& seat : seats) {
        if (!seat.pane) {
            auto pane = std::make_shared<Pane>();

            pane->hold(Deck{});
            made.push_back(std::move(pane));

            continue;
        }

        made.push_back(std::static_pointer_cast<Pane>(old[*seat.pane]->shared_from_this()));

        for (const std::size_t one : seat.joined) {
            const std::vector<std::shared_ptr<Card>> going = old[one]->cards();

            taking = made.back().get();

            for (const std::shared_ptr<Card>& card : going) taking->put(card, taking->cards().size());
        }
    }

    const bool stays = std::find_if(made.begin(), made.end(), [was](const std::shared_ptr<Pane>& one) { return one.get() == was; }) != made.end();

    for (Pane* one : old) (void)one->parent()->children().remove(*one);

    place(std::move(made), found->id, {});
    renumber();

    if (!stays && taking != nullptr && showing != nullptr) taking->show(*showing);

    Pane* lit = stays || taking == nullptr ? was : taking;

    if (lit == nullptr && !panes().empty()) lit = panes().front();

    if (lit != nullptr) activate(*lit);

    point_arrows();
}

// Every pane in the language spoken now (`Pane::reword`); when the focus was in the active pane,
// it goes into the pane's new view.
void Workspace::reword() {
    const tal::Document* in = document();
    Pane* now = active();
    bool held = false;

    for (const tal::Node* at = in != nullptr ? in->focused() : nullptr; at != nullptr && !held; at = at->parent()) held = at == now;

    for (Pane* pane : panes()) pane->reword();

    if (held) activate(*now);
}

// The panes in the order of the tree: what their numbers count.
std::vector<Pane*> Workspace::panes() const {
    std::vector<Pane*> made;

    for (tal::Node& child : children()) gather_panes(child, made);

    return made;
}

// The pane the commands act on: the one last made active (by a command, or by a press of the mouse
// in it), or else the one holding the focus, or else the first.
Pane* Workspace::active() const {
    const std::vector<Pane*> all = panes();

    if (all.empty()) return nullptr;

    const std::shared_ptr<tal::Node> held = active_.lock();

    if (const auto found = std::find(all.begin(), all.end(), dynamic_cast<Pane*>(held.get())); found != all.end()) return *found;

    if (const tal::Document* in = document(); in != nullptr && in->focused() != nullptr)
        for (const tal::Node* at = in->focused(); at != nullptr; at = at->parent())
            if (const auto found = std::find(all.begin(), all.end(), dynamic_cast<const Pane*>(at)); found != all.end()) return *found;

    return all.front();
}

// Makes `pane` the active one, shown so, with the focus in its view (or on "Open a card", when it
// has no card); a pane or a view just placed in the tree takes no focus until it is laid out, so
// the focus waits for that then. A focus left on "Open a card" of a pane that has just got a card
// is not in its view, and waits too.
void Workspace::activate(Pane& pane) {
    active_ = pane.weak_from_this();
    touch(pane);
    focusing_.reset();
    light(&pane);
    tell_shown();
    pane.focus_in();

    const tal::Document* in = document();
    const tal::Node* goal = pane.view() != nullptr ? static_cast<const tal::Node*>(pane.view()) : &pane;

    for (const tal::Node* at = in != nullptr ? in->focused() : nullptr; at != nullptr; at = at->parent())
        if (at == goal) return;

    focusing_ = pane.weak_from_this();
}

// Makes the pane numbered `number` (from 1) active; false for a number no pane has.
bool Workspace::focus(std::size_t number) {
    const std::vector<Pane*> all = panes();

    if (number == 0 || number > all.size()) return false;

    activate(*all[number - 1]);

    return true;
}

// Makes active the pane next to the active one on the side `side`: of the panes wholly beyond its
// edge there and beside it along that edge, the nearest, then the one sharing more of the edge,
// then the one whose middle lies nearer. False when there is none.
bool Workspace::focus(Side side) {
    Pane* from = active();

    if (from == nullptr) return false;

    const tal::Area here = located(*from);
    Pane* best = nullptr;
    long long best_gap = std::numeric_limits<long long>::max();
    long long best_shared = -1;
    long long best_off = std::numeric_limits<long long>::max();

    for (Pane* one : panes()) {
        if (one == from) continue;

        const tal::Area there = located(*one);
        const bool across = side == Side::left || side == Side::right;
        long long gap = 0;

        switch (side) {
            case Side::right: gap = there.at.x - (here.at.x + here.size.wide); break;
            case Side::left: gap = here.at.x - (there.at.x + there.size.wide); break;
            case Side::down: gap = there.at.y - (here.at.y + here.size.high); break;
            case Side::up: gap = here.at.y - (there.at.y + there.size.high); break;
        }

        if (gap < 0) continue;

        const long long from_low = across ? here.at.y : here.at.x;
        const long long from_high = from_low + (across ? here.size.high : here.size.wide);
        const long long low = across ? there.at.y : there.at.x;
        const long long high = low + (across ? there.size.high : there.size.wide);
        const long long shared = std::min(from_high, high) - std::max(from_low, low);

        if (shared <= 0) continue;

        const long long off = std::llabs((low + high) - (from_low + from_high));

        if (gap < best_gap || (gap == best_gap && (shared > best_shared || (shared == best_shared && off < best_off)))) {
            best = one;
            best_gap = gap;
            best_shared = shared;
            best_off = off;
        }
    }

    if (best == nullptr) return false;

    activate(*best);

    return true;
}

// Makes active the pane after the active one in order (before it, when `back`), round the ends.
void Workspace::activate_next(bool back) {
    const std::vector<Pane*> all = panes();
    Pane* from = active();

    if (all.empty() || from == nullptr) return;

    const auto at = static_cast<std::size_t>(std::find(all.begin(), all.end(), from) - all.begin());
    const std::size_t many = all.size();

    activate(*all[back ? (at + many - 1) % many : (at + 1) % many]);
}

// The panes, those active lately first (the latest first), then the others in order.
std::vector<Pane*> Workspace::recent() const {
    const std::vector<Pane*> all = panes();
    std::vector<Pane*> made;

    for (const std::weak_ptr<tal::Node>& one : recent_)
        if (auto* pane = dynamic_cast<Pane*>(one.lock().get()); pane != nullptr && std::find(all.begin(), all.end(), pane) != all.end()) made.push_back(pane);

    for (Pane* one : all)
        if (std::find(made.begin(), made.end(), one) == made.end()) made.push_back(one);

    return made;
}

// The pane holding `one`, or none.
Pane* Workspace::pane_of(const Card& one) const {
    for (Pane* pane : panes())
        if (pane->place_of(one)) return pane;

    return nullptr;
}

// Points every card that points at another (`Card::pointed`: one that follows a folder card, a tree
// that leads one) at the number of the pane holding that one, and at nothing when no pane does.
void Workspace::point_arrows() {
    for (Card* one : cards()) {
        const Card* to = one->pointed();
        const Pane* pane = to != nullptr ? pane_of(*to) : nullptr;

        one->set_arrow(pane != nullptr ? std::optional<std::size_t>{pane->number()} : std::nullopt);
    }
}

// Begins the choice `one` of a pane: every pane is veiled with what choosing it does, until a pane
// is chosen (`choose_pane`) or the choice is given up (`give_up_choice`). The choice opens a card (its `kind`
// `open`: of `entry` of `files`, a `folder` or not, from the card `card`) or moves the card `card`.
void Workspace::choose(Choice one) {
    choice_ = std::move(one);
    veil();
    tell_shown();
}

// The kind of the choice under way, or none.
std::optional<Choice::Kind> Workspace::chosen_kind() const { return choice_ ? std::optional<Choice::Kind>{choice_->kind} : std::nullopt; }

// Ends the choice under way with `pane` chosen (`anew` when "+" on its strip was: a new card there
// in any case): a card carried or to move goes to it, after its cards; then the choice is told on
// (`PaneChosen`), for the one that opens a card. False when no choice is under way.
bool Workspace::choose_pane(Pane& pane, bool anew) {
    if (!choice_) return false;

    PaneChosen told_on{std::move(*choice_), pane, anew};

    give_up_choice();

    if (const std::shared_ptr<Card> card = told_on.choice.card.lock(); card != nullptr && told_on.choice.kind != Choice::Kind::open) (void)move(*card, pane, std::nullopt);

    notify(told_on);

    return true;
}

// Ends the choice under way with nothing chosen.
void Workspace::give_up_choice() {
    if (!choice_) return;

    choice_.reset();
    veil();
    tell_shown();
}

// The workspace as the layout keeps it: its version (`layout_version`), the layout, pane after pane
// its lasting cards' records (not those that cannot come back, `Card::lasting`) and the place among
// them of the card it shows (the first when that one does not last), the number of the active pane,
// and the parts of the splits, each split's after those of the split holding it.
tal::json::Value Workspace::saved() const {
    tal::json::Value made = tal::json::Value::object();
    tal::json::Value decks = tal::json::Value::array();
    tal::json::Value parts = tal::json::Value::array();
    const std::vector<Pane*> all = panes();
    const auto at = std::find(all.begin(), all.end(), active());

    for (const Pane* pane : all) {
        tal::json::Value deck = tal::json::Value::object();
        tal::json::Value records = tal::json::Value::array();

        std::int64_t shown = 0;

        for (const std::shared_ptr<Card>& one : pane->cards()) {
            if (!one->lasting()) continue;

            if (one.get() == pane->card()) shown = static_cast<std::int64_t>(records.size());

            records.push(one->saved());
        }

        deck.put("cards", std::move(records));
        deck.put("shown", shown);
        decks.push(std::move(deck));
    }

    std::vector<tal::Split*> found;

    for (tal::Node& child : children()) gather_splits(child, found);

    for (tal::Split* split : found)
        for (const tal::Node& child : split->children()) parts.push(split->part(child));

    made.put("version", layout_version);
    made.put("layout", layout_);
    made.put("panes", std::move(decks));
    made.put("active", static_cast<std::int64_t>(at == all.end() ? 1 : at - all.begin() + 1));
    made.put("parts", std::move(parts));

    return made;
}

// Holds `panes` laid out as the layout called `layout` (which there is) says, in place of what it
// held, listening to what is dropped on each; `parts` gives the parts of the splits, in the order
// `saved` keeps them, when there are as many as the splits have children.
void Workspace::place(std::vector<std::shared_ptr<Pane>> panes, const std::string& layout, const std::vector<double>& parts) {
    for (const std::shared_ptr<Pane>& one : panes) one->set_hints(hints_);

    const Layout& found = *layout_of(layout);
    std::vector<std::shared_ptr<tal::Node>> nodes(panes.begin(), panes.end());

    heard_.clear();
    children().clear();
    (void)children().add(built(found.shape, nodes));
    layout_ = layout;

    std::vector<tal::Split*> held;

    for (tal::Node& child : children()) gather_splits(child, held);

    std::size_t many = 0;

    for (tal::Split* split : held) many += split->children().size();

    if (many == parts.size()) {
        std::size_t next = 0;

        for (tal::Split* split : held)
            for (tal::Node& child : split->children()) {
                const double part = parts[next++];

                split->set_part(child, part > 0 ? part : 1);
            }
    }

    for (const std::shared_ptr<Pane>& one : panes) listen_to(*one);
}

// Listens to `pane`: what is dropped on it, its strip picking, closing, asking for, lifting and
// landing cards and asking for the menu of one (told on as `CardMenuAsked`), entries carried from
// it landing, files asked to be opened, filters given, options asked to be changed, operations of
// the queue asked about, changes of properties asked to be saved and saved, a link given for an
// item, their files asked to be checked, their checks looked up, their releases and their reports
// asked for, the card or the trash of a side of a comparison asked for, their values asked for,
// places of a tree opened and pinned, licences and places of the network and the window "Go to"
// asked for, and "Open a card" (told on as `FileOpenAsked`, `Filtered`, `OptionAsked`, `TaskAsked`,
// `SaveAsked`, `LinkGiven`, `SaveEnded`, `CheckAsked`, `ChecksAsked`, `ReleasesAsked`,
// `ReportAsked`, `SideShowAsked`, `SideTrashAsked`, `ValuesAsked`, `TreeOpened`, `TreePinned`,
// `AboutAsked`, `PlaceAsked`, `GoAsked`, `CardAsked` and `OpenAsked` of the workspace), and logins
// and places forgotten asked for and what goes to the journal (`FinishAsked`, `LoginAsked`,
// `PlaceForgetAsked`, `Journaled`, `RevertAsked`, `ReturnAsked`), tags of a book asked to be
// written (`TaggingAsked`), entries of the trash asked to be
// given back and the trash asked to be emptied (`RestoreAsked`, `TrashEmptyAsked`), entries of an
// archive asked to be unpacked (`UnpackAsked`), the password of an archive asked for
// (`PasswordAsked`), a card that follows asking for one of another kind (`RefitAsked`), and the
// line of a sending changed, given or asking for the window of the folders or of a password
// (`SendingChanged`, `SendingGiven`, `TargetBrowseAsked`, `LockAsked`), that of a renaming
// (`RenamingChanged`, `RenamingGiven`), and the rights of an administrator asked for a card's own
// writing (`RightsAsked`); these all as they are (`relay`).
void Workspace::listen_to(Pane& pane) {
    tal::Hooks& hooks = heard_[&pane];

    hooks.add(pane.on<tal::Dropped>([this, &pane](tal::Dropped& what) { take_drop(pane, what); }));
    hooks.add(pane.on<CardPicked>([this](CardPicked& what) { pick(what.card); }));
    hooks.add(pane.on<CloseAsked>([this](CloseAsked& what) { (void)close(what.card); }));
    hooks.add(pane.on<CardLifted>([this](CardLifted& what) { lift(what.card); }));
    hooks.add(pane.on<CardLanded>([this](CardLanded&) { land(); }));
    hooks.add(pane.on<EntriesLanded>([this](EntriesLanded& what) {
        clear_aims();
        notify(what);
    }));
    relay<CardMenuAsked, FileOpenAsked, Filtered, OptionAsked, TaskAsked, SaveAsked, LinkGiven, SaveEnded, CheckAsked, ChecksAsked, ReleasesAsked, ReportAsked, SideShowAsked,
          SideTrashAsked, ValuesAsked, TreeOpened, TreePinned, AboutAsked, PlaceAsked, GoAsked, LoginAsked, PlaceForgetAsked, ReturnAsked, RefitAsked, Journaled, TaggingAsked, RevertAsked,
          FinishAsked, CardAsked, OpenAsked, RestoreAsked, TrashEmptyAsked, UnpackAsked, PasswordAsked, SendingChanged, SendingGiven, TargetBrowseAsked, LockAsked,
          RenamingChanged, RenamingGiven, RightsAsked>(hooks, pane);
}

// Tells on, as the workspace's own, each event of the kinds `E` the pane `pane` tells, kept by
// `hooks`.
template <typename... E>
void Workspace::relay(tal::Hooks& hooks, Pane& pane) {
    (hooks.add(pane.on<E>([this](E& what) { notify(what); })), ...);
}

// Numbers the panes in order and points the cards that follow others at their panes.
void Workspace::renumber() {
    const std::vector<Pane*> all = panes();

    for (std::size_t at = 0; at < all.size(); ++at) all[at]->set_number(at + 1);

    point_arrows();
}

// What was dropped on `onto`: a card carried to its strip goes into the gap aimed at; one carried
// to its view goes to the end of its cards, unless it is the pane's own. Entries are copied or
// moved (`Delivered`) into the folder of the row they fell on when that row is lit (`landing`;
// nothing when it is not), into the folder of a card not shown they fell on on the strip when it
// takes them, else into the pane's folder when the pane takes them; dropped with Alt held, they are
// linked there instead (`Delivered::linking`).
void Workspace::take_drop(Pane& onto, const tal::Dropped& what) {
    const bool receiving = onto.receiving();
    const std::optional<Pane::Aim> aim = onto.aimed();

    onto.set_receiving(false);
    onto.aim(std::nullopt);

    if (const auto* carried = dynamic_cast<const CardCarried*>(what.carried.get())) {
        const std::shared_ptr<Card> card = carried->card.lock();

        if (card == nullptr) return;

        if (aim) {
            if (aim->slot) (void)move(*card, onto, aim->slot);
        } else if (pane_of(*card) != &onto) {
            (void)move(*card, onto, std::nullopt);
        }

        return;
    }

    const auto* entries = dynamic_cast<const EntriesCarried*>(what.carried.get());

    if (entries == nullptr || entries->entries.empty()) return;

    if (const std::optional<std::size_t> card = strip_landing(onto, *entries, over_)) {
        Delivered delivered{entries->files, entries->entries, dynamic_cast<const FolderCard&>(*onto.cards()[*card]).folder(), over_, what.mods.alt};

        notify(delivered);

        return;
    }

    auto* view = dynamic_cast<FolderView*>(onto.view());

    if (std::optional<Landing> landed = landing(onto, *entries, over_)) {
        const auto* tree = dynamic_cast<const TreeView*>(onto.view());

        if ((view != nullptr ? view->aimed() : tree->aimed()) != landed->row) return;

        Delivered delivered{entries->files, entries->entries, std::move(landed->folder), over_, what.mods.alt};

        notify(delivered);

        return;
    }

    if (!receiving || !receives(onto, *entries)) return;

    Delivered delivered{entries->files, entries->entries, view->folder().folder(), over_, what.mods.alt};

    notify(delivered);
}

// A card lifted off its pane's strip: the panes are chosen meanwhile (a pane chosen by the keys
// takes the card at the end of its own), and its pane shows it carried; told on as `CardLifted`.
void Workspace::lift(Card& card) {
    choose(Choice{Choice::Kind::card, false, card.weak_from_this()});

    if (Pane* pane = pane_of(card)) pane->set_holding(&card);

    CardLifted told_on{card};

    notify(told_on);
}

// The card carried landed, or was given up: the choice ends, and no pane holds or aims anymore;
// told on as `CardLanded`.
void Workspace::land() {
    for (Pane* one : panes()) one->set_holding(nullptr);

    clear_aims();
    give_up_choice();

    CardLanded told_on;

    notify(told_on);
}

// What is carried is over something besides the panes, or landed: no pane takes entries or aims
// a card, no row of a folder view is lit, no wait goes on.
void Workspace::clear_aims() {
    end_spring();

    for (Pane* one : panes()) {
        one->set_receiving(false);
        one->aim(std::nullopt);
        one->set_leaning(std::nullopt);

        if (auto* view = dynamic_cast<FolderView*>(one->view())) view->aim(std::nullopt);
    }
}

// The lines an empty pane shows under "Open a card", for every pane now and later.
void Workspace::set_hints(std::vector<std::string> lines) {
    hints_ = std::move(lines);

    for (Pane* one : panes()) one->set_hints(hints_);
}

// The card on the strip of `pane` under `screen`, a spot of the screen, when it is not the one
// shown and is a folder card (not this computer) of the same files as `entries` whose folder takes
// them; none elsewhere.
std::optional<std::size_t> Workspace::strip_landing(const Pane& pane, const EntriesCarried& entries, tal::Spot screen) const {
    const std::optional<std::size_t> card = pane.card_at(screen);

    if (!card || card == shown_place(pane)) return std::nullopt;

    const auto* folder = dynamic_cast<const FolderCard*>(pane.cards()[*card].get());

    if (folder == nullptr || folder->computer() || folder->files().shared() != entries.files.shared() || !takes(folder->folder(), entries)) return std::nullopt;

    return card;
}

// Where the card `pane` shows stands on its strip; none for a pane without cards.
std::optional<std::size_t> Workspace::shown_place(const Pane& pane) {
    const Card* shown = pane.card();

    return shown != nullptr ? pane.place_of(*shown) : std::nullopt;
}

// Entries carried over `landed`, a row of a folder view of `pane` that takes them (or none): a wait
// over the same row goes on, one over another row begins, its row filling from the left a tenth
// of the way every 100 ms (`tick`); anything else gives it up.
void Workspace::follow_spring(Pane* pane, const std::optional<Landing>& landed) {
    if (pane == nullptr || !landed || dynamic_cast<FolderView*>(pane->view()) == nullptr) {
        end_spring();

        return;
    }

    if (spring_ && !spring_->card && spring_->pane.lock().get() == pane && spring_->row == landed->row) return;

    begin_spring(*pane);

    if (spring_) spring_->row = landed->row;
}

// Entries carried over the card `card` on the strip of `pane`, one not shown whose folder takes
// them: a wait over the same card goes on, one over another begins, the card filling from the left
// as a row does (`tick`), and once it ends the pane shows it.
void Workspace::follow_card_spring(Pane& pane, std::size_t card) {
    if (spring_ && spring_->card == card && spring_->pane.lock().get() == &pane) return;

    begin_spring(pane);

    if (spring_) spring_->card = card;
}

// A wait over something of `pane` begins, the one there was given up; none without a document to
// time it.
void Workspace::begin_spring(Pane& pane) {
    end_spring();

    tal::Document* in = document();

    if (in == nullptr) return;

    spring_.emplace();
    spring_->pane = pane.weak_from_this();
    spring_->timer = in->after(spring_step, [this](tal::Timer& self) { tick(self); });
}

// The wait given up: a card filling on a strip is filled no more.
void Workspace::end_spring() {
    if (spring_ && spring_->card)
        if (auto* pane = dynamic_cast<Pane*>(spring_->pane.lock().get())) pane->set_spring(std::nullopt);

    spring_.reset();
}

// A step of the wait: the row or the card fills further, and the words by the pointer say it is
// about to open (`tal::Document::follow_shift` tells the load where it is again); after the last
// step the view goes into the row's folder (`FolderCard::pick`), or the pane shows the card, and
// what is carried is over what lies there then. A row or a card no longer under the load ends the
// wait.
void Workspace::tick(tal::Timer& self) {
    const std::shared_ptr<tal::Node> held = spring_ ? spring_->pane.lock() : nullptr;
    auto* pane = dynamic_cast<Pane*>(held.get());
    auto* view = pane != nullptr ? dynamic_cast<FolderView*>(pane->view()) : nullptr;
    const bool card = spring_ && spring_->card;

    if (pane == nullptr || (card && *spring_->card >= pane->cards().size()) || (!card && (view == nullptr || view->aimed() != spring_->row))) {
        end_spring();

        return;
    }

    if (++spring_->ticks < spring_steps) {
        const double done = static_cast<double>(spring_->ticks) / spring_steps;

        if (card) pane->set_spring(Pane::Spring{*spring_->card, done});
        else view->set_spring(done);

        self.restart(spring_step);

        if (tal::Document* in = document()) in->follow_shift();

        return;
    }

    if (card) {
        Card& shown = *pane->cards()[*spring_->card];

        end_spring();
        pane->show(shown);
        point_arrows();
    } else {
        const std::size_t row = spring_->row;

        end_spring();
        view->folder().pick(row);
    }

    if (tal::Document* in = document()) in->follow_shift();
}

// Takes `card` out of `pane` and gives it; when that leaves the pane empty, the pane remembers the
// folder a folder card showed (not this computer).
std::shared_ptr<Card> Workspace::take_out(Pane& pane, Card& card) {
    std::shared_ptr<Card> made = pane.take(card);

    if (pane.cards().empty())
        if (const auto* folder = dynamic_cast<const FolderCard*>(made.get()); folder != nullptr && !folder->computer()) pane.set_last_folder(folder->folder());

    return made;
}

// Shows `pane` as the active one and every other pane as not. Where the room is too short for the
// panes side by side, the others give up their place to it: in every split, the children not
// holding it yield (`tal::Share::yields`).
void Workspace::light(const Pane* pane) {
    for (Pane* one : panes()) one->set_active(one == pane);

    std::vector<tal::Split*> held;

    for (tal::Node& child : children()) gather_splits(child, held);

    for (tal::Split* split : held)
        for (tal::Node& one : split->children()) {
            bool holds = false;

            for (const tal::Node* at = pane; at != nullptr && !holds; at = at->parent()) holds = at == &one;

            one.set_share(tal::Share{1, 0, holds ? 0 : 1});
        }
}

// Whether `pane` takes `entries`: it shows a folder of the same files (not this computer) that
// takes them (`takes`) and that the queue does not work on (`FolderCard::encloses`), or the
// system's trash, which takes what is not in it already, to throw it away; the trash of a library
// takes nothing.
bool Workspace::receives(Pane& pane, const EntriesCarried& entries) const {
    const auto* view = dynamic_cast<const FolderView*>(pane.view());

    if (view == nullptr || view->folder().computer() || view->folder().files().shared() != entries.files.shared()) return false;

    if (view->folder().in_library_trash()) return false;

    if (view->folder().in_trash())
        return trash_ != nullptr && std::any_of(entries.entries.begin(), entries.entries.end(), [this](const tal::fs::Entry& one) { return !trash_->held_at(one.where); });

    return takes(view->folder().folder(), entries) && !view->folder().encloses(view->folder().folder());
}

// The row of a folder (or "..") under `screen`, a spot of the screen in `pane`, in a view of a
// folder of the same files as `entries`: the folder they would go into there
// (`FolderCard::destination`) and whether it takes them (`takes`, not into what the queue works on,
// `FolderCard::encloses`); in a tree of the same files, the folder of the row
// (`PlacesTree::place`); none elsewhere.
std::optional<Workspace::Landing> Workspace::landing(Pane& pane, const EntriesCarried& entries, tal::Spot screen) const {
    if (const auto* tree = dynamic_cast<const TreeView*>(pane.view())) {
        if (tree->tree_card().files().shared() != entries.files.shared()) return std::nullopt;

        const std::optional<std::size_t> row = tree->row_at(screen);
        const std::optional<tal::Path> folder = row ? tree->tree_card().places().place(*row) : std::nullopt;

        if (!folder) return std::nullopt;

        return Landing{*row, *folder, takes(*folder, entries)};
    }

    const auto* view = dynamic_cast<const FolderView*>(pane.view());

    if (view == nullptr || view->folder().files().shared() != entries.files.shared()) return std::nullopt;

    const std::optional<std::size_t> row = view->row_at(screen);

    if (!row) return std::nullopt;

    std::optional<tal::Path> folder = view->folder().destination(*row);

    if (!folder) return std::nullopt;

    const bool fits = takes(*folder, entries) && !view->folder().encloses(*folder);

    return Landing{*row, std::move(*folder), fits};
}

// Puts `pane` first among the panes active lately.
void Workspace::touch(Pane& pane) {
    std::erase_if(recent_, [&pane](const std::weak_ptr<tal::Node>& one) {
        const std::shared_ptr<tal::Node> held = one.lock();

        return held == nullptr || held.get() == &pane;
    });

    recent_.insert(recent_.begin(), pane.weak_from_this());
}

// Where `one` stands, counted from the workspace's corner.
tal::Area Workspace::located(const tal::Node& one) const {
    tal::Area made = one.area();

    for (const tal::Node* at = one.parent(); at != nullptr && at != this; at = at->parent())
        made.at = tal::Spot{made.at.x + at->area().at.x, made.at.y + at->area().at.y};

    return made;
}

// The veils of the choice under way on the panes, or none: opening an entry, the active pane keeps
// a folder in its card ("here") and a file in a new card there, the others take a new card; a card
// carried, or one to be moved, moves to a pane, or is there already.
void Workspace::veil() {
    const Pane* now = active();

    for (Pane* pane : panes()) {
        if (!choice_) {
            pane->set_target(std::nullopt);

            continue;
        }

        if (choice_->kind == Choice::Kind::open) {
            pane->set_target(pane == now ? Target{choice_->folder ? said::choose::here() : said::choose::new_card(), true} : Target{said::choose::new_card(), false});

            continue;
        }

        const std::shared_ptr<Card> card = choice_->card.lock();
        const bool own = card != nullptr && pane->place_of(*card);

        pane->set_target(Target{own ? said::choose::already() : said::choose::move_here(), own});
    }
}

// Tells `Shown`.
void Workspace::tell_shown() {
    Shown made;

    notify(made);
}

}
