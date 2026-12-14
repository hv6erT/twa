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

// The wait over a row of a folder before the view goes into it, in steps.
constexpr std::chrono::milliseconds spring_step{100};
constexpr int spring_steps = 8;

// The name of `folder` as the foot of a view says it: its own name, the whole path for a root.
std::string named(const tal::Path& folder) {
    const std::string_view name = folder.name();

    return name.empty() ? folder.text() : std::string{name};
}

// The panes under `from` in the order of the tree: a split's children one after another, each
// pane once.
void gathered(tal::Node& from, std::vector<Pane*>& into) {
    if (auto* pane = dynamic_cast<Pane*>(&from)) {
        into.push_back(pane);

        return;
    }

    if (dynamic_cast<tal::Split*>(&from) == nullptr) return;

    for (tal::Node& child : from.children()) gathered(child, into);
}

// The splits under `from`, each before those inside it.
void splits(tal::Node& from, std::vector<tal::Split*>& into) {
    auto* split = dynamic_cast<tal::Split*>(&from);

    if (split == nullptr) return;

    into.push_back(split);

    for (tal::Node& child : from.children()) splits(child, into);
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
// taken by it: dropped on its strip it goes into the gap there; dropped on another pane's view it
// goes to the end of that pane's cards; a pane its last card leaves stays empty. Entries carried
// over the row of a folder (or "..") in a view of the same files are taken to be copied or moved
// into that folder when it takes them (`Delivered`), the row lit meanwhile; carried elsewhere over
// a pane that shows another folder of the same files, into that folder, the pane lit meanwhile and
// the foot of its view saying where they would go. A row of a folder that takes them, under them
// for 800 ms, filling meanwhile, opens (`sprung`); a list under them at its first or last row moves,
// its pane showing which way (`Pane::leaning`). A pane's strip picks and closes its cards; "+" on it
// is told on as `CardAsked`, "Open a card" of an empty pane as `OpenAsked`, a card lifted off a
// strip and landed as `CardLifted` and `CardLanded`, entries carried off a card landing as
// `EntriesLanded`. A focus that waits for a pane to be laid out (`activate`) goes in once the
// workspace is. The workspace tells `Shown` whenever which card a pane shows, the active pane, the
// cards or the choice change.
Workspace::Workspace() {
    classes({"workspace"});
    share(tal::Share{1, roomy});

    hooks_.add(on<tal::MouseEvent>(
        [this](tal::MouseEvent& what) {
            if (what.press != tal::Press::down) return;

            for (tal::Node* at = &what.target(); at != nullptr && at != this; at = at->parent())
                if (auto* pane = dynamic_cast<Pane*>(at)) {
                    if (choice_) {
                        what.take();
                        (void)chosen(*pane, pane->adding_at(what.screen));

                        return;
                    }

                    active_ = pane->weak_from_this();
                    touched(*pane);
                    lit(pane);
                    told();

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

        Pane* pane = nullptr;

        for (tal::Node* at = &what.target(); at != nullptr && at != this; at = at->parent())
            if ((pane = dynamic_cast<Pane*>(at)) != nullptr) break;

        bool taken = false;
        bool entries = false;
        std::optional<Pane::Aim> aim;
        std::optional<Landing> lit;
        std::optional<std::string> offer;

        if (pane != nullptr) {
            if (const auto* load = dynamic_cast<const CardCarried*>(what.carried.get())) {
                const std::shared_ptr<Card> card = load->card.lock();

                taken = card != nullptr;

                if (taken) aim = pane->aim_at(what.screen, *card);
            } else if (const auto* carried = dynamic_cast<const EntriesCarried*>(what.carried.get()); carried != nullptr && !carried->entries.empty()) {
                const std::string many = std::to_string(carried->entries.size());

                if (std::optional<Landing> landed = landing(*pane, *carried, what.screen)) {
                    taken = landed->fits;

                    if (taken) {
                        offer = said::folder::drop(many, named(landed->folder));
                        lit = std::move(landed);
                    }
                } else if (receives(*pane, *carried)) {
                    entries = taken = true;

                    if (const auto* view = dynamic_cast<const FolderView*>(pane->view())) offer = said::folder::drop(many, named(view->folder().folder()));
                }
            }
        }

        sprung(pane, lit);

        if (spring_ && spring_->ticks > 0) offer = said::folder::spring(named(spring_->folder));

        for (Pane* one : panes()) {
            const std::optional<std::size_t> row = one == pane && lit ? std::optional<std::size_t>{lit->row} : std::nullopt;

            one->receiving(one == pane && entries);
            one->aim(one == pane ? aim : std::nullopt);

            if (auto* view = dynamic_cast<FolderView*>(one->view())) {
                view->aim(row);
                view->offered(one == pane ? offer : std::nullopt);
                one->leaning(one == pane ? view->leaning_at(what.screen) : std::nullopt);
            } else {
                one->leaning(std::nullopt);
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
    placed(std::move(made), found->id, parts);
    remembered();
    lit(active());
    renumbered();
    told();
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
    remembered();
    into.show(made);
    activate(into);
    arrowed();

    return made;
}

// Keeps the memory of the lists of folders on the network in the folder `place` of `files` from
// now on; the folder cards reading take it at once (`FolderCard::remember`).
void Workspace::recall_in(tal::Port<tal::fs::Files> files, tal::Path place) {
    recall_->kept_in(std::move(files), std::move(place));
    remembered();
}

// Gives every folder card the habits of the folders (`habits`: the orders and the columns chosen by
// hand in them), which it takes on as it shows a folder and keeps its own in, the places of the
// network kept (`places`), which this computer shows and a share gone into joins, the visits of the
// folders (`visits`), which this computer shows the most of, the memory of the lists of folders on
// the network (`recall`) and the favourites; every tree gets those places too, for its network.
void Workspace::remembered() {
    for (Card* one : cards())
        if (auto* folder = dynamic_cast<FolderCard*>(one)) {
            folder->remember(habits_, places_, visits_, recall_);
            folder->favourites(favourites_);
        } else if (auto* tree = dynamic_cast<TreeCard*>(one)) {
            tree->network(places_);
        }
}

// Forgets every visit of the folders: the folder cards of this computer show none visited most.
void Workspace::unvisited() {
    visits_->clear();

    for (Card* one : cards())
        if (auto* folder = dynamic_cast<FolderCard*>(one); folder != nullptr && folder->computer()) folder->refresh();
}

// Holds `all` as the favourites, which every folder card of this computer shows.
void Workspace::favourites(std::vector<tal::Path> all) {
    favourites_ = std::move(all);

    for (Card* one : cards())
        if (auto* folder = dynamic_cast<FolderCard*>(one)) folder->favourites(favourites_);
}

// Closes `card`: its pane shows the card before it (after it, for the first), or nothing when it
// was the pane's only one (`taken`). A busy card (`Card::busy`) stays, told on as `CloseHeld`,
// unless `anyway`. False for a card in no pane, and for one that stays.
bool Workspace::close(Card& card, bool anyway) {
    Pane* pane = pane_of(card);

    if (pane == nullptr) return false;

    if (card.busy() && !anyway) {
        CloseHeld told_on{card};

        notified(told_on);

        return false;
    }

    (void)taken(*pane, card);

    if (pane == active()) activate(*pane);

    arrowed();
    told();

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
    remembered();
    arrowed();
    told();

    return true;
}

// Moves `card` into the gap `slot` of the cards of `into` (0 before the first, the count after the
// last; none after the last) and shows it there, the pane made active; the pane it leaves may stay
// empty (`taken`). Within its own pane it changes places only, the pane showing what it showed. A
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
        told();

        return true;
    }

    std::shared_ptr<Card> held = taken(*from, card);

    into.put(std::move(held), gap);
    into.show(card);
    activate(into);
    arrowed();

    return true;
}

// Shows `card` in its pane, which becomes active.
void Workspace::pick(Card& card) {
    Pane* pane = pane_of(card);

    if (pane == nullptr) return;

    pane->show(card);
    activate(*pane);
    arrowed();
}

// Shows in the active pane the card after its shown one (before it, when `back`), round the ends.
void Workspace::cycle(bool back) {
    Pane* pane = active();

    if (pane == nullptr || pane->card() == nullptr) return;

    const std::size_t many = pane->cards().size();
    const std::size_t at = *pane->place_of(*pane->card());

    pane->show(*pane->cards()[back ? (at + many - 1) % many : (at + 1) % many]);
    activate(*pane);
    arrowed();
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

    placed(std::move(made), found->id, {});
    renumbered();

    if (!stays && taking != nullptr && showing != nullptr) taking->show(*showing);

    Pane* lit = stays || taking == nullptr ? was : taking;

    if (lit == nullptr && !panes().empty()) lit = panes().front();

    if (lit != nullptr) activate(*lit);

    arrowed();
}

// Every pane in the language spoken now (`Pane::respoken`); when the focus was in the active pane,
// it goes into the pane's new view.
void Workspace::respoken() {
    const tal::Document* in = document();
    Pane* now = active();
    bool held = false;

    for (const tal::Node* at = in != nullptr ? in->focused() : nullptr; at != nullptr && !held; at = at->parent()) held = at == now;

    for (Pane* pane : panes()) pane->respoken();

    if (held) activate(*now);
}

// The panes in the order of the tree: what their numbers count.
std::vector<Pane*> Workspace::panes() const {
    std::vector<Pane*> made;

    for (tal::Node& child : children()) gathered(child, made);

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
    touched(pane);
    focusing_.reset();
    lit(&pane);
    told();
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
void Workspace::next(bool back) {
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
void Workspace::arrowed() {
    for (Card* one : cards()) {
        const Card* to = one->pointed();
        const Pane* pane = to != nullptr ? pane_of(*to) : nullptr;

        one->arrow(pane != nullptr ? std::optional<std::size_t>{pane->number()} : std::nullopt);
    }
}

// Begins the choice `one` of a pane: every pane is veiled with what choosing it does, until a pane
// is chosen (`chosen`) or the choice is given up (`unchosen`). The choice opens a card (its `kind`
// `open`: of `entry` of `files`, a `folder` or not, from the card `card`) or moves the card `card`.
void Workspace::choose(Choice one) {
    choice_ = std::move(one);
    targeted();
    told();
}

// The kind of the choice under way, or none.
std::optional<Choice::Kind> Workspace::chosen_kind() const { return choice_ ? std::optional<Choice::Kind>{choice_->kind} : std::nullopt; }

// Ends the choice under way with `pane` chosen (`anew` when "+" on its strip was: a new card there
// in any case): a card carried or to move goes to it, after its cards; then the choice is told on
// (`PaneChosen`), for the one that opens a card. False when no choice is under way.
bool Workspace::chosen(Pane& pane, bool anew) {
    if (!choice_) return false;

    PaneChosen told_on{std::move(*choice_), pane, anew};

    unchosen();

    if (const std::shared_ptr<Card> card = told_on.choice.card.lock(); card != nullptr && told_on.choice.kind != Choice::Kind::open) (void)move(*card, pane, std::nullopt);

    notified(told_on);

    return true;
}

// Ends the choice under way with nothing chosen.
void Workspace::unchosen() {
    if (!choice_) return;

    choice_.reset();
    targeted();
    told();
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

    for (tal::Node& child : children()) splits(child, found);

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
void Workspace::placed(std::vector<std::shared_ptr<Pane>> panes, const std::string& layout, const std::vector<double>& parts) {
    for (const std::shared_ptr<Pane>& one : panes) one->hints(hints_);

    const Layout& found = *layout_of(layout);
    std::vector<std::shared_ptr<tal::Node>> nodes(panes.begin(), panes.end());

    heard_.clear();
    children().clear();
    (void)children().add(built(found.shape, nodes));
    layout_ = layout;

    std::vector<tal::Split*> held;

    for (tal::Node& child : children()) splits(child, held);

    std::size_t many = 0;

    for (tal::Split* split : held) many += split->children().size();

    if (many == parts.size()) {
        std::size_t next = 0;

        for (tal::Split* split : held)
            for (tal::Node& child : split->children()) {
                const double part = parts[next++];

                split->part(child, part > 0 ? part : 1);
            }
    }

    for (const std::shared_ptr<Pane>& one : panes) heard(*one);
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
// `PlaceForgetAsked`, `Journaled`, `RevertAsked`, `ReturnAsked`), and a card that follows asking
// for one of another kind (`RefitAsked`).
void Workspace::heard(Pane& pane) {
    tal::Hooks& hooks = heard_[&pane];

    hooks.add(pane.on<tal::Dropped>([this, &pane](tal::Dropped& what) { dropped(pane, what); }));
    hooks.add(pane.on<CardPicked>([this](CardPicked& what) { pick(what.card); }));
    hooks.add(pane.on<CloseAsked>([this](CloseAsked& what) { (void)close(what.card); }));
    hooks.add(pane.on<CardLifted>([this](CardLifted& what) { lifted(what.card); }));
    hooks.add(pane.on<CardLanded>([this](CardLanded&) { landed(); }));
    hooks.add(pane.on<CardMenuAsked>([this](CardMenuAsked& what) {
        CardMenuAsked told_on{what.card, what.at};

        notified(told_on);
    }));
    hooks.add(pane.on<EntriesLanded>([this](EntriesLanded&) {
        bypassed();

        EntriesLanded told_on;

        notified(told_on);
    }));
    hooks.add(pane.on<FileOpenAsked>([this](FileOpenAsked& what) {
        FileOpenAsked asked{what.files, what.entry};

        notified(asked);
    }));
    hooks.add(pane.on<Filtered>([this](Filtered& what) {
        Filtered told_on{what.how};

        notified(told_on);
    }));
    hooks.add(pane.on<OptionAsked>([this](OptionAsked& what) {
        OptionAsked told_on{what.what, what.id};

        notified(told_on);
    }));
    hooks.add(pane.on<TaskAsked>([this](TaskAsked& what) {
        TaskAsked told_on{what.what, what.operation, what.at};

        notified(told_on);
    }));
    hooks.add(pane.on<SaveAsked>([this](SaveAsked& what) {
        SaveAsked told_on{what.card, what.changes};

        notified(told_on);
    }));
    hooks.add(pane.on<LinkGiven>([this](LinkGiven& what) {
        LinkGiven told_on{what.card, what.where, what.typed};

        notified(told_on);
    }));
    hooks.add(pane.on<SaveEnded>([this](SaveEnded& what) {
        SaveEnded told_on{what.card, what.done};

        notified(told_on);
    }));
    hooks.add(pane.on<CheckAsked>([this](CheckAsked& what) {
        CheckAsked told_on{what.card};

        notified(told_on);
    }));
    hooks.add(pane.on<ChecksAsked>([this](ChecksAsked& what) {
        ChecksAsked told_on{what.card};

        notified(told_on);
    }));
    hooks.add(pane.on<ReleasesAsked>([this](ReleasesAsked& what) {
        ReleasesAsked told_on{what.card, what.again};

        notified(told_on);
    }));
    hooks.add(pane.on<ReportAsked>([this](ReportAsked& what) {
        ReportAsked told_on{what.card, what.at};

        notified(told_on);
    }));
    hooks.add(pane.on<SideShowAsked>([this](SideShowAsked& what) {
        SideShowAsked told_on{what.card, what.entry};

        notified(told_on);
    }));
    hooks.add(pane.on<SideTrashAsked>([this](SideTrashAsked& what) {
        SideTrashAsked told_on{what.card, what.entry};

        notified(told_on);
    }));
    hooks.add(pane.on<ValuesAsked>([this](ValuesAsked& what) {
        ValuesAsked told_on{what.card, what.key};

        notified(told_on);
    }));
    hooks.add(pane.on<TreeOpened>([this](TreeOpened& what) {
        TreeOpened told_on{what.where};

        notified(told_on);
    }));
    hooks.add(pane.on<TreePinned>([this](TreePinned& what) {
        TreePinned told_on{what.where};

        notified(told_on);
    }));
    hooks.add(pane.on<AboutAsked>([this](AboutAsked& what) {
        AboutAsked told_on = what.what == AboutAsked::What::licence ? AboutAsked{what.licence} : AboutAsked{what.settings};

        notified(told_on);
    }));
    hooks.add(pane.on<PlaceAsked>([this](PlaceAsked& what) {
        PlaceAsked told_on{what.server};

        notified(told_on);
    }));
    hooks.add(pane.on<GoAsked>([this](GoAsked&) {
        GoAsked told_on;

        notified(told_on);
    }));
    hooks.add(pane.on<LoginAsked>([this](LoginAsked& what) {
        LoginAsked told_on{what.reach, what.card, what.share, what.system};

        notified(told_on);
    }));
    hooks.add(pane.on<PlaceForgetAsked>([this](PlaceForgetAsked& what) {
        PlaceForgetAsked told_on{what.share};

        notified(told_on);
    }));
    hooks.add(pane.on<ReturnAsked>([this](ReturnAsked& what) {
        ReturnAsked told_on{what.card};

        notified(told_on);
    }));
    hooks.add(pane.on<RefitAsked>([this](RefitAsked& what) {
        RefitAsked told_on{what.card};

        notified(told_on);
    }));
    hooks.add(pane.on<Journaled>([this](Journaled& what) {
        Journaled told_on{what.act, what.traces};

        notified(told_on);
    }));
    hooks.add(pane.on<RevertAsked>([this](RevertAsked& what) {
        RevertAsked told_on{what.card, what.numbers};

        notified(told_on);
    }));
    hooks.add(pane.on<FinishAsked>([this](FinishAsked& what) {
        FinishAsked told_on{what.files, what.root, what.log, what.forward};

        notified(told_on);
    }));
    hooks.add(pane.on<CardAsked>([this](CardAsked& what) {
        CardAsked asked{what.pane};

        notified(asked);
    }));
    hooks.add(pane.on<OpenAsked>([this](OpenAsked& what) {
        OpenAsked asked{what.pane};

        notified(asked);
    }));
}

// Numbers the panes in order and points the cards that follow others at their panes.
void Workspace::renumbered() {
    const std::vector<Pane*> all = panes();

    for (std::size_t at = 0; at < all.size(); ++at) all[at]->number(at + 1);

    arrowed();
}

// What was dropped on `onto`: a card carried to its strip goes into the gap aimed at; one carried
// to its view goes to the end of its cards, unless it is the pane's own. Entries are copied or
// moved (`Delivered`) into the folder of the row they fell on when that row is lit (`landing`;
// nothing when it is not), else into the pane's folder when the pane takes them.
void Workspace::dropped(Pane& onto, const tal::Dropped& what) {
    const bool receiving = onto.receiving();
    const std::optional<Pane::Aim> aim = onto.aimed();

    onto.receiving(false);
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

    auto* view = dynamic_cast<FolderView*>(onto.view());

    if (std::optional<Landing> landed = landing(onto, *entries, over_)) {
        const auto* tree = dynamic_cast<const TreeView*>(onto.view());

        if ((view != nullptr ? view->aimed() : tree->aimed()) != landed->row) return;

        Delivered delivered{entries->files, entries->entries, std::move(landed->folder), over_};

        notified(delivered);

        return;
    }

    if (!receiving || !receives(onto, *entries)) return;

    Delivered delivered{entries->files, entries->entries, view->folder().folder(), over_};

    notified(delivered);
}

// A card lifted off its pane's strip: the panes are chosen meanwhile (a pane chosen by the keys
// takes the card at the end of its own), and its pane shows it carried; told on as `CardLifted`.
void Workspace::lifted(Card& card) {
    choose(Choice{Choice::Kind::card, false, card.weak_from_this()});

    if (Pane* pane = pane_of(card)) pane->holding(&card);

    CardLifted told_on{card};

    notified(told_on);
}

// The card carried landed, or was given up: the choice ends, and no pane holds or aims anymore;
// told on as `CardLanded`.
void Workspace::landed() {
    for (Pane* one : panes()) one->holding(nullptr);

    bypassed();
    unchosen();

    CardLanded told_on;

    notified(told_on);
}

// What is carried is over something besides the panes, or landed: no pane takes entries or aims
// a card, no row of a folder view is lit.
void Workspace::bypassed() {
    spring_.reset();

    for (Pane* one : panes()) {
        one->receiving(false);
        one->aim(std::nullopt);
        one->leaning(std::nullopt);

        if (auto* view = dynamic_cast<FolderView*>(one->view())) {
            view->aim(std::nullopt);
            view->offered(std::nullopt);
        }
    }
}

// The lines an empty pane shows under "Open a card", for every pane now and later.
void Workspace::hints(std::vector<std::string> lines) {
    hints_ = std::move(lines);

    for (Pane* one : panes()) one->hints(hints_);
}

// Entries carried over `landed`, a row of a folder view of `pane` that takes them (or none): a wait
// over the same row goes on, one over another row begins, its row filling from the left a tenth
// of the way every 100 ms (`ticked`); anything else gives it up.
void Workspace::sprung(Pane* pane, const std::optional<Landing>& landed) {
    if (pane == nullptr || !landed || dynamic_cast<FolderView*>(pane->view()) == nullptr) {
        spring_.reset();

        return;
    }

    if (spring_ && spring_->pane.lock().get() == pane && spring_->row == landed->row) return;

    tal::Document* in = document();

    spring_.reset();

    if (in == nullptr) return;

    spring_.emplace();
    spring_->pane = pane->weak_from_this();
    spring_->row = landed->row;
    spring_->folder = landed->folder;
    spring_->timer = in->after(spring_step, [this](tal::Timer& self) { ticked(self); });
}

// A step of the wait over a row: the row fills further and the foot of its view says the folder
// is about to open; after the last step the view goes into it (`FolderCard::picked`), and once its
// rows change the load is over them (`FolderView`). A row no longer aimed at ends the wait.
void Workspace::ticked(tal::Timer& self) {
    const std::shared_ptr<tal::Node> held = spring_ ? spring_->pane.lock() : nullptr;
    auto* pane = dynamic_cast<Pane*>(held.get());
    auto* view = pane != nullptr ? dynamic_cast<FolderView*>(pane->view()) : nullptr;

    if (view == nullptr || view->aimed() != spring_->row) {
        spring_.reset();

        return;
    }

    if (++spring_->ticks < spring_steps) {
        view->spring(static_cast<double>(spring_->ticks) / spring_steps);
        view->offered(said::folder::spring(named(spring_->folder)));
        self.again(spring_step);

        return;
    }

    const std::size_t row = spring_->row;

    spring_.reset();
    view->offered(std::nullopt);
    view->folder().picked(row);
}

// Takes `card` out of `pane` and gives it; when that leaves the pane empty, the pane remembers the
// folder a folder card showed (not this computer).
std::shared_ptr<Card> Workspace::taken(Pane& pane, Card& card) {
    std::shared_ptr<Card> made = pane.take(card);

    if (pane.cards().empty())
        if (const auto* folder = dynamic_cast<const FolderCard*>(made.get()); folder != nullptr && !folder->computer()) pane.last_folder(folder->folder());

    return made;
}

// Shows `pane` as the active one and every other pane as not. Where the room is too short for the
// panes side by side, the others give up their place to it: in every split, the children not
// holding it yield (`tal::Share::yields`).
void Workspace::lit(const Pane* pane) {
    for (Pane* one : panes()) one->active(one == pane);

    std::vector<tal::Split*> held;

    for (tal::Node& child : children()) splits(child, held);

    for (tal::Split* split : held)
        for (tal::Node& one : split->children()) {
            bool holds = false;

            for (const tal::Node* at = pane; at != nullptr && !holds; at = at->parent()) holds = at == &one;

            one.share(tal::Share{1, 0, holds ? 0 : 1});
        }
}

// Whether `pane` takes `entries`: it shows a folder of the same files (not this computer) that
// takes them (`takes`).
bool Workspace::receives(Pane& pane, const EntriesCarried& entries) const {
    const auto* view = dynamic_cast<const FolderView*>(pane.view());

    if (view == nullptr || view->folder().computer() || view->folder().files().shared() != entries.files.shared()) return false;

    return takes(view->folder().folder(), entries);
}

// The row of a folder (or "..") under `screen`, a spot of the screen in `pane`, in a view of a
// folder of the same files as `entries`: the folder they would go into there
// (`FolderCard::destination`) and whether it takes them (`takes`); in a tree of the same files, the
// folder of the row (`PlacesTree::place`); none elsewhere.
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

    const bool fits = takes(*folder, entries);

    return Landing{*row, std::move(*folder), fits};
}

// Puts `pane` first among the panes active lately.
void Workspace::touched(Pane& pane) {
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
void Workspace::targeted() {
    const Pane* now = active();

    for (Pane* pane : panes()) {
        if (!choice_) {
            pane->target(std::nullopt);

            continue;
        }

        if (choice_->kind == Choice::Kind::open) {
            pane->target(pane == now ? Target{choice_->folder ? said::choose::here() : said::choose::new_card(), true} : Target{said::choose::new_card(), false});

            continue;
        }

        const std::shared_ptr<Card> card = choice_->card.lock();
        const bool own = card != nullptr && pane->place_of(*card);

        pane->target(Target{own ? said::choose::already() : said::choose::move_here(), own});
    }
}

// Tells `Shown`.
void Workspace::told() {
    Shown made;

    notified(made);
}

}
