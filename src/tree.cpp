#include "tree.hpp"

#include <algorithm>
#include <utility>

#include "tal/controls.hpp"
#include "tal/key.hpp"
#include "tal/surface.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "carried.hpp"
#include "folderrows.hpp"
#include "said.hpp"

namespace twa {

// The places of a tree card: the favourites, the known folders (`hold_known`) and then the pinned
// ones `favourites`, under a heading (none without favourites), then the folders of `folders`,
// whose changes it tells on in its own rows.
PlacesTree::PlacesTree(std::shared_ptr<FolderTree> folders, std::vector<tal::Path> favourites) : folders_(std::move(folders)), favourites_(std::move(favourites)) {
    list_favourites();
    heard_ = folders_->on<tal::Changes>([this](tal::Changes& what) {
        if (what.kind == tal::Changes::Kind::reset) {
            tell(tal::Changes{tal::Changes::Kind::reset});

            return;
        }

        tell(tal::Changes{what.kind, what.from + first(), what.count});
    });
}

// The rows: the heading and the favourites, then the folders.
std::size_t PlacesTree::rows() const { return first() + folders_->rows(); }

// The row the folders begin at: after the heading and the favourites, when there are any.
std::size_t PlacesTree::first() const { return listed_.empty() ? 0 : listed_.size() + 1; }

// The text of a row: the heading of the favourites (the part "volume"), a favourite by its name
// (a known folder by the name it is known by, a root by its whole path), or a row of the folders.
tal::Entry PlacesTree::entry(std::size_t row, std::size_t column) const {
    if (row >= first()) return folders_->entry(row - first(), column);

    tal::Entry made;

    made.elide = tal::Elide::end;

    if (row == 0) {
        made.text = said::tree::favourites();
        made.part = "volume";
    } else {
        made.text = listed_[row - 1].second;
    }

    return made;
}

// How deep a row lies: the heading at the top, the favourites under it, the folders as they lie.
int PlacesTree::depth(std::size_t row) const {
    if (row >= first()) return folders_->depth(row - first());

    return row == 0 ? 0 : 1;
}

// The heading is open, a favourite holds nothing, a folder is as it is.
tal::Branch PlacesTree::branch(std::size_t row) const {
    if (row >= first()) return folders_->branch(row - first());

    return row == 0 ? tal::Branch::open : tal::Branch::leaf;
}

// Opens or closes a row of the folders; the heading and the favourites stay as they are.
void PlacesTree::open(std::size_t row, bool on) {
    if (row >= first()) folders_->open(row - first(), on);
}

// The folder of a row: a favourite, or a folder of the tree; none for the heading and for this
// computer.
std::optional<tal::Path> PlacesTree::place(std::size_t row) const {
    if (row >= rows() || (row == 0 && !listed_.empty())) return std::nullopt;

    if (row < first()) return listed_[row - 1].first;

    const tal::Path& where = folders_->line(row - first()).where;

    return where.empty() ? std::nullopt : std::optional<tal::Path>{where};
}

// Holds `given` as the pinned favourites, the rows told anew.
void PlacesTree::set_favourites(std::vector<tal::Path> given) {
    favourites_ = std::move(given);
    list_favourites();
    tell(tal::Changes{tal::Changes::Kind::reset});
}

// Holds `given` as the known folders, each with the name it is shown by, the rows told anew.
void PlacesTree::hold_known(std::vector<std::pair<tal::Path, std::string>> given) {
    known_ = std::move(given);
    list_favourites();
    tell(tal::Changes{tal::Changes::Kind::reset});
}

// Whether `folder` is one of the known folders, which stay among the favourites.
bool PlacesTree::knows(const tal::Path& folder) const {
    return std::ranges::any_of(known_, [&folder](const auto& one) { return one.first.same(folder); });
}

// Lists the favourites: the known folders, then the pinned ones that are not among them, by name
// (a root by its whole path).
void PlacesTree::list_favourites() {
    listed_ = known_;

    for (const tal::Path& one : favourites_)
        if (!knows(one)) listed_.emplace_back(one, one.name().empty() ? one.text() : std::string{one.name()});
}

// The row the letters `typed` jump to from the row `from`: among the favourites the first that
// begins with them, among the folders as `FolderTree::jumped` finds it; none when no row does.
std::optional<std::size_t> PlacesTree::jumped(std::size_t from, std::string_view typed) const {
    if (from >= first()) {
        const std::optional<std::size_t> found = folders_->jumped(from - first(), typed);

        return found ? std::optional<std::size_t>{*found + first()} : std::nullopt;
    }

    const std::string sought = tal::text::lowered(typed);

    for (std::size_t row = 1; row < first(); ++row)
        if (tal::text::lowered(entry(row, 0).text).starts_with(sought)) return row;

    return std::nullopt;
}

// A card of the places of `files`: the favourites `favourites`, then this computer, its volumes,
// folders and network, hidden ones as `hidden` says. The folder of the row under the cursor is
// shown by the folder card it leads (`lead`); Enter asks to open it (`TreeOpened`), or opens a
// place of the network not reached, Ctrl+D to pin it among the favourites or take it off
// (`TreePinned`); the folders shown weigh (`weigh`) in `Weights`, which the cards share. A share
// that wants a login asks for it (`LoginAsked`, with the tree's `FolderReach`).
TreeCard::TreeCard(tal::Port<tal::fs::Files> files, std::vector<tal::Path> favourites, bool hidden)
    : files_(files), folders_(std::make_shared<FolderTree>(files, std::vector<PaneFolder>{}, Browsing::folder, hidden)),
      places_(std::make_shared<PlacesTree>(folders_, std::move(favourites))) {
    asking_ = folders_->reach()->on<LoginWanted>([this](LoginWanted& what) {
        LoginAsked asked{folders_->reach(), weak_from_this(), what.share, what.system};

        tell(asked);
    });
    weights_heard_ = weights_->on<Reweighed>([this](Reweighed&) {
        Restated made;

        tell(made);
    });
    reads_.run(folders_->rebuild());
    reads_.run(look_up_known());
}

// Its work ends with it.
TreeCard::~TreeCard() {
    weighs_.cancel();
    looks_.cancel();
    reads_.cancel();

    if (naming_) {
        NamingEnded told_on;

        tell(told_on);
    }
}

// A tree card out of its record in a layout: its id and the folder card it led, which it leads
// again once the screen finds it.
std::shared_ptr<TreeCard> TreeCard::restored(tal::Port<tal::fs::Files> files, std::vector<tal::Path> favourites, bool hidden, const tal::json::Value& record) {
    auto made = std::make_shared<TreeCard>(std::move(files), std::move(favourites), hidden);

    made->take_id(record);

    if (record.kind() == tal::json::Kind::object)
        if (const tal::json::Value* led = record.find("leads"); led != nullptr && led->kind() == tal::json::Kind::string) made->follower_id_ = led->string();

    return made;
}

// "Tree", with the arrow to the pane of the folder card it leads, as in "Tree → 2".
std::string TreeCard::title() const { return arrowed(said::tree::title()); }

// The card as the layout keeps it: its kind and id, and the folder card it leads.
tal::json::Value TreeCard::saved() const {
    tal::json::Value made = recorded();

    if (!follower_id_.empty()) made.put("leads", follower_id_);

    return made;
}

// A view of the card for a pane.
std::shared_ptr<View> TreeCard::viewed() { return std::make_shared<TreeView>(std::static_pointer_cast<TreeCard>(shared_from_this())); }

// Puts the cursor on `row`: the folder card led shows its folder, and the entry of the folder is
// looked up for the commands on files; a look still under way for another row counts no more.
void TreeCard::set_current(std::size_t row) {
    current_ = row;
    entry_.reset();
    ++generation_;

    const std::optional<tal::Path> where = place();

    if (!where) return;

    if (FolderCard* led = follower(); led != nullptr && !led->folder().same(*where)) led->go(*where);

    looks_.run(look_up(*where, generation_));
}

// The folder under the cursor, or none.
std::optional<tal::Path> TreeCard::place() const { return places_->place(current_); }

// The place of the network under the cursor (the network itself, a server or a share, reached or
// not), or none.
std::optional<Place> TreeCard::network_place() const {
    if (current_ < places_->first() || current_ >= places_->rows()) return std::nullopt;

    return folders_->line(current_ - places_->first()).place;
}

// The volume under the cursor (its own row, not a folder on it), or none.
std::optional<tal::fs::Volume> TreeCard::volume() const {
    if (current_ < places_->first() || current_ >= places_->rows()) return std::nullopt;

    return folders_->line(current_ - places_->first()).volume;
}

// Before `volume` is ejected: its row closes, the watches of the folders below it with it, and a
// cursor on something on it goes to that row, not followed (the folder card led leaves the volume
// by itself) and not looked up, so that nothing of twa holds the volume.
void TreeCard::leave(const tal::Path& volume) {
    const std::optional<std::size_t> found = folders_->row_of(volume);

    if (!found) return;

    const std::optional<tal::Path> where = place();
    const bool among = current_ >= places_->first();
    const bool on = where && where->within(volume);

    if (on) {
        entry_.reset();
        ++generation_;
        looks_.cancel();
    }

    weighs_.cancel();
    folders_->open(*found, false);
    keep_cursor(on ? std::optional<tal::Path>{volume} : where, on || among);
}

// Reads the tree again as it stood: the volumes come and go.
void TreeCard::reread() { reads_.run(folders_->reread()); }

// Holds `given` as the favourites, the cursor kept on its folder among the folders (or on the
// favourite it stood on, when that one stays), the views told (`Restated`).
void TreeCard::set_favourites(std::vector<tal::Path> given) {
    const std::optional<tal::Path> was = place();
    const bool among = current_ >= places_->first();

    places_->set_favourites(std::move(given));
    keep_cursor(was, among);
}

// Puts the cursor back on the folder `was` after the favourites changed: among the folders when it
// stood there (`among`), else on its favourite while that one stays, else where it was; the views
// are told (`Restated`).
void TreeCard::keep_cursor(const std::optional<tal::Path>& was, bool among) {
    std::optional<std::size_t> row;

    if (was && among)
        if (const std::optional<std::size_t> found = folders_->row_of(*was)) row = *found + places_->first();

    for (std::size_t at = 1; !row && was && at < places_->first(); ++at)
        if (places_->place(at) == was) row = at;

    current_ = row.value_or(std::min(current_, places_->rows() == 0 ? 0 : places_->rows() - 1));

    Restated made;

    tell(made);
}

// Leads `follower`: it shows the folder under the cursor from now on; the record keeps its id.
void TreeCard::lead(FolderCard& follower) {
    follower_ = follower.weak_from_this();
    follower_id_ = follower.id();
}

// The folder card led, while it lives.
FolderCard* TreeCard::follower() const { return dynamic_cast<FolderCard*>(follower_.lock().get()); }

// Opens the folders down to `folder`, whose row becomes current.
void TreeCard::reveal(tal::Path folder) { reads_.run(open_down_to(std::move(folder))); }

// Asks the views to edit the name of the folder under the cursor on the spot (`NamingBegun`), the
// cursor at its end; nothing on a favourite, this computer, a volume, a place of the network or
// while a name is given already. Says whether it began.
bool TreeCard::rename() {
    if (naming_ || current_ < places_->first() || current_ >= places_->rows()) return false;

    const FolderTree::Line& one = folders_->line(current_ - places_->first());

    if (one.where.empty() || one.volume || one.place || one.pending || one.where.name().empty() || one.where.parent().empty()) return false;

    const std::string name{one.where.name()};

    naming_ = Naming{one.where, current_};
    naming_in_ = one.where.parent();

    NamingBegun told_on{name, name.size(), {}};

    tell(told_on);

    return true;
}

// A row for a new folder first under the folder under the cursor, opened, still to be named, its
// name edited on the spot (`NamingBegun`): empty, with the name it gets so as the hint. Nothing
// where the cursor stands on no folder of the tree or while a name is given already. Says whether
// it began.
bool TreeCard::make_folder() {
    const std::optional<tal::Path> into = place();

    if (naming_ || !into || current_ < places_->first() || current_ >= places_->rows()) return false;

    const std::size_t under = current_ - places_->first();

    folders_->open(under, true);
    naming_in_ = *into;

    const std::optional<std::size_t> row = folders_->pend(under);

    if (!row) return false;

    naming_ = Naming{std::nullopt, places_->first() + *row};
    naming_->fresh = fresh_folder(taken());
    naming_->back = current_;

    NamingBegun told_on{std::string{}, 0, naming_->fresh};

    tell(told_on);

    return true;
}

// The name typed so far: why it cannot be given (`Naming::flaw`, nothing for an empty name of a
// new folder), told as `NamingChanged` when that changes.
void TreeCard::take_typed(const std::string& text) {
    if (!naming_) return;

    std::string flaw = text.empty() && !naming_->from ? std::string{} : naming_flaw(text, taken());

    if (flaw == naming_->flaw) return;

    naming_->flaw = std::move(flaw);

    NamingChanged told_on;

    tell(told_on);
}

// The name entered, by Enter or as the focus left (`left`), as `FolderCard::take_entered` takes it.
void TreeCard::take_entered(const std::string& text, bool left) {
    if (!naming_) return;

    // The name entered is asked to be given: whether it is comes first.
    if (naming_->asked) {
        naming_->left = naming_->left || left;

        return;
    }

    take_typed(text);
    naming_->left = left;

    if (!naming_->flaw.empty()) {
        if (left) abandon();

        return;
    }

    if (naming_->from && text == naming_->from->name()) {
        abandon();

        return;
    }

    naming_->asked = true;

    NameEntered told_on{naming_->from, naming_in_ / (text.empty() ? fresh_folder(taken()) : text)};

    names_.run(take_named(told_on.outcome));
    tell(told_on);
}

// Waits for the outcome of the name entered: given, the naming ends; withdrawn, it is given up;
// refused, why stands as the flaw (`NamingChanged`) for a better one, or, the focus gone, the
// naming ends. A naming that ends first lets the wait go (`end_naming`).
tal::Task<void> TreeCard::take_named(tal::Pending<NameOutcome> outcome) {
    tal::Task<NameOutcome> answered = outcome.task();
    const NameOutcome got = co_await std::move(answered);

    if (got.end != NameOutcome::End::refused || naming_->left) {
        end_naming(got.end != NameOutcome::End::given);

        co_return;
    }

    naming_->asked = false;
    naming_->flaw = got.why;

    NamingChanged told_on;

    tell(told_on);
}

// The naming is given up: the row of a new folder goes, the cursor back on the folder it was to
// be made in, and the name stays as it was.
void TreeCard::abandon() { end_naming(true); }

// Ends the naming: the row of a new folder goes (the cursor back where it stood before it came,
// with `back`, the views told `Restated`) and the views hear `NamingEnded`.
void TreeCard::end_naming(bool back) {
    if (!naming_) return;

    const bool made = !naming_->from;
    const std::size_t was = naming_->back;

    naming_.reset();
    names_.cancel();

    if (made) (void)folders_->pend(std::nullopt);

    NamingEnded told_on;

    tell(told_on);

    if (!made || !back || was >= places_->rows()) return;

    set_current(was);

    Restated again;

    tell(again);
}

// The names of the folders the tree shows in the folder named in, but the one renamed.
std::vector<std::string> TreeCard::taken() const {
    std::vector<std::string> made;
    const std::optional<std::size_t> row = folders_->row_of(naming_in_);

    if (!row) return made;

    for (std::string& one : folders_->names_under(*row))
        if (!naming_ || !naming_->from || one != naming_->from->name()) made.push_back(std::move(one));

    return made;
}

// Enter: asks to open the folder under the cursor (`TreeOpened`); a place of the network not
// reached opens or closes instead.
void TreeCard::open() {
    if (const std::optional<tal::Path> where = place()) {
        TreeOpened made{*where};

        tell(made);

        return;
    }

    if (current_ < places_->first() || current_ >= places_->rows()) return;

    const FolderTree::Line& one = folders_->line(current_ - places_->first());

    if (one.place && one.where.empty() && one.branch != tal::Branch::leaf) places_->open(current_, one.branch == tal::Branch::closed);
}

// Ctrl+D: asks to pin the folder under the cursor among the favourites, or take it off
// (`TreePinned`); a known folder stays among them as it is.
void TreeCard::pin() {
    if (const std::optional<tal::Path> where = place(); where && !places_->knows(*where)) {
        TreePinned made{*where};

        tell(made);
    }
}

// Shows hidden and system folders, or not (`shown`); the tree is read again as it stood.
void TreeCard::hide(bool shown) {
    folders_->show_hidden(shown);
    reads_.run(folders_->reread());
}

// "Folder sizes" (Alt+S): weighs every folder shown, one after another, each "weighing…" until it
// is.
void TreeCard::weigh() {
    std::vector<tal::Path> folders;

    queued_.clear();

    for (std::size_t row = places_->first(); row < places_->rows(); ++row) {
        const std::optional<tal::Path> where = places_->place(row);

        if (!where || folders_->line(row - places_->first()).volume) continue;

        queued_.insert(compared(*where));
        folders.push_back(*where);
    }

    weighs_.cancel();
    weighs_.run(weigh_each(std::move(folders)));

    Restated made;

    tell(made);
}

// Weighs folders with `kept`, which the folder cards share: what one weighs, the others show.
void TreeCard::set_weights(std::shared_ptr<Weights> kept) {
    if (kept == nullptr || kept == weights_) return;

    weights_ = std::move(kept);
    weights_heard_ = weights_->on<Reweighed>([this](Reweighed&) {
        Restated made;

        tell(made);
    });

    Restated made;

    tell(made);
}

// How much the folder `folder` holds: none when it was not weighed, an empty value while it waits
// to be weighed or is.
std::optional<std::optional<std::uint64_t>> TreeCard::weight(const tal::Path& folder) const {
    if (queued_.contains(compared(folder))) return std::optional<std::uint64_t>{};

    return weights_->weight(folder);
}

// Looks up the desktop, the documents and the downloads, and shows those that are there first
// among the favourites, by the names they are known by, the system's trash after them.
tal::Task<void> TreeCard::look_up_known() {
    using tal::fs::Known;

    std::vector<std::pair<tal::Path, std::string>> found;

    for (const auto& [which, name] : {std::pair{Known::desktop, said::tree::desktop()}, std::pair{Known::documents, said::tree::documents()},
                                      std::pair{Known::downloads, said::tree::downloads()}}) {
        std::optional<tal::Path> where;

        try {
            tal::Task<std::optional<tal::Path>> looking = files_->known(which);

            where = co_await std::move(looking);
        } catch (const tal::Trouble&) {
        }

        if (where) found.emplace_back(*where, name);
    }

    found.emplace_back(trash_place(), said::tree::trash());

    const std::optional<tal::Path> was = place();
    const bool among = current_ >= places_->first();

    places_->hold_known(std::move(found));
    keep_cursor(was, among);
}

// Opens the folders down to `folder` and puts the cursor on its row.
tal::Task<void> TreeCard::open_down_to(tal::Path folder) {
    tal::Task<void> reading = folders_->rebuild();

    co_await std::move(reading);

    tal::Task<std::optional<std::size_t>> opening = folders_->reveal(std::move(folder));
    const std::optional<std::size_t> row = co_await std::move(opening);

    if (row) set_current(*row + places_->first());

    Restated made;

    tell(made);
}

// Looks up the entry of `folder`, as long as the cursor stayed (`generation`).
tal::Task<void> TreeCard::look_up(tal::Path folder, std::size_t generation) {
    std::optional<tal::fs::Entry> found;

    try {
        tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(folder);

        found = co_await std::move(looking);
    } catch (const tal::Trouble&) {
    }

    if (generation == generation_) entry_ = std::move(found);
}

// Weighs `folders` one after another (`Weights::weigh`); the rows show each weight as it comes.
tal::Task<void> TreeCard::weigh_each(std::vector<tal::Path> folders) {
    for (const tal::Path& one : folders) {
        tal::Task<std::uint64_t> weighing = weights_->weigh(files_, one);

        (void)co_await std::move(weighing);
        queued_.erase(compared(one));

        Restated made;

        tell(made);
    }
}

// The rows of the places of `card`, with the lines of the branches; a folder weighed ends with what
// it holds (the part "free"), or "weighing…" while it is weighed.
PlacesView::PlacesView(std::shared_ptr<TreeCard> card) : Tree(card->places_held()), card_(card) {
    add_class("folders");
    branches = true;
}

// Shows `row` as the one entries carried over it would be dropped into (none for no row).
void PlacesView::aim(std::optional<std::size_t> row) {
    if (row == aim_) return;

    const std::optional<std::size_t> was = aim_;

    aim_ = row;

    if (was) repaint_rows(*was, 1);

    if (aim_) repaint_rows(*aim_, 1);
}

// The weights came: the rows are drawn again.
void PlacesView::show_weights() { repaint(); }

// The row as a tree draws it, then from the right end the weight of a folder weighed; the row aimed
// at shows only as such (the state `drag`).
void PlacesView::draw_row(tal::Canvas& onto, std::size_t row, tal::States states) const {
    if (aim_ == row) {
        tal::States lit;

        lit.set(tal::State::drag, true);
        states = lit;
        onto.fill(tal::Area{{0, 0}, onto.size()}, look({}, states));
    }

    Tree::draw_row(onto, row, states);

    const std::shared_ptr<TreeCard> card = card_.lock();
    const std::optional<tal::Path> where = card != nullptr ? card->places().place(row) : std::nullopt;

    if (!where) return;

    const std::optional<std::optional<std::uint64_t>> weight = card->weight(*where);

    if (!weight) return;

    const std::string said = *weight ? tal::text::size(**weight) : said::tree::weighing();
    const int wide = tal::text::width(said, rendering());

    (void)onto.put({onto.size().wide - wide - 1, 0}, said, look("free", states));
}

// A view of a tree card, in the class "tree-view": its places with the lines of their branches, the
// letters typed to jump beside the hints of the keys. The cursor leads the card (`current`); Enter
// opens, → ← open and close, letters jump to a row of the level that begins with them (Backspace
// takes one back, Esc forgets them), Alt+. shows or hides hidden folders, Ctrl+D pins. A row aimed
// at while entries are carried is lit (the state `select`).
TreeView::TreeView(std::shared_ptr<TreeCard> card) : View(card) {
    add_class("tree-view");

    tal::Column& column = children().add<tal::Column>();

    column.set_share(tal::Share{1, 0});
    list_ = &column.children().add<PlacesView>(card);
    list_->set_share(tal::Share{1, 0});
    list_->current = card->current();
    jump_ = &column.children().add<tal::Label>();
    jump_->add_class("hint");
    column.children().add<tal::Label>(said::tree::hint_open()).add_class("hint");
    column.children().add<tal::Label>(said::tree::hint_files()).add_class("hint");
    column.children().add<tal::Label>(said::tree::hint_more()).add_class("hint");

    hooks_.add(list_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(list_->current)) tree_card().set_current(*list_->current);
    }));
    hooks_.add(list_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        tree_card().open();
    }));
    hooks_.add(list_->on<tal::KeyEvent>([this](tal::KeyEvent& what) { answer_key(what); }));
    hooks_.add(card->on<Restated>([this](Restated&) {
        if (*list_->current != tree_card().current()) list_->current = tree_card().current();

        list_->show_weights();
    }));
    hooks_.add(card->on<NamingBegun>([this](NamingBegun& what) { begin_naming(what); }));
    hooks_.add(card->on<NamingChanged>([this](NamingChanged&) { show_flaw(); }));
    hooks_.add(card->on<NamingEnded>([this](NamingEnded&) {
        typing_ = tal::Hook{};
        list_->unedit();
    }));
    hooks_.add(list_->on<tal::Entered>([this](tal::Entered& what) {
        what.take();
        tree_card().take_entered(what.text, what.left);
    }));
    hooks_.add(list_->on<tal::Abandoned>([this](tal::Abandoned& what) {
        what.take();
        tree_card().abandon();
    }));
}

// The card began giving a name on the spot: the row's name is edited in the tree as `what` says,
// each change of the text going to the card (`TreeCard::take_typed`), Enter or the focus leaving to
// `TreeCard::take_entered`, Esc to `TreeCard::abandon`.
void TreeView::begin_naming(const NamingBegun& what) {
    const std::optional<Naming>& naming = tree_card().naming();

    if (!naming || naming->row >= list_->extent()) return;

    list_->edit(naming->row, 0, what.text, what.cursor, what.hint);

    tal::Field* field = list_->editor();

    if (field == nullptr) return;

    typing_ = field->on<tal::Changed>([this, field](tal::Changed& changed) {
        if (changed.of(field->text)) tree_card().take_typed(*field->text);
    });
}

// The field of the name in the look of a wrong one (class "wrong") while the card finds a flaw in
// it.
void TreeView::show_flaw() {
    tal::Field* field = list_->editor();
    const std::optional<Naming>& naming = tree_card().naming();

    if (field == nullptr) return;

    if (naming && !naming->flaw.empty()) field->add_class("wrong");
    else field->drop_class("wrong");
}

// The card shown.
TreeCard& TreeView::tree_card() const { return static_cast<TreeCard&>(card()); }

// The focus goes to the places.
void TreeView::focus_in() { list_->focus(); }

// The keys of the places before their own: Ctrl+D pins, Alt+. shows or hides hidden folders; a
// letter typed adds to those typed and jumps (`PlacesTree::jumped`), the part "warn" when no row
// begins with them; Backspace takes the last letter back, Esc forgets them; any other key forgets
// them too and goes on to the places. While a name is edited the keys are the field's.
void TreeView::answer_key(tal::KeyEvent& what) {
    if (list_->editor() != nullptr) return;

    const tal::Mods mods = what.key.mods();
    TreeCard& card = tree_card();

    if (what.key == tal::Key{U'd', tal::Mods{.ctrl = true}}) {
        what.take();
        card.pin();

        return;
    }

    if (what.key == tal::Key{U'.', tal::Mods{.alt = true}}) {
        what.take();
        typed_.clear();
        card.hide(!card.places().folders().hidden());
    } else if (!typed_.empty() && mods == tal::Mods{} && what.key.code() == tal::Code::escape) {
        what.take();
        typed_.clear();
    } else if (!typed_.empty() && mods == tal::Mods{} && what.key.code() == tal::Code::backspace) {
        what.take();

        std::size_t at = typed_.size() - 1;

        while (at > 0 && (static_cast<unsigned char>(typed_[at]) & 0xC0U) == 0x80U) --at;

        typed_.erase(at);
    } else if (const char32_t letter = mods == tal::Mods{} || mods == tal::Mods{.shift = true} ? what.key.letter() : 0; letter > U' ') {
        what.take();
        tal::text::append_utf8(typed_, letter);
    } else {
        typed_.clear();
        jump_->text = std::string{};

        return;
    }

    const std::optional<std::size_t> row = typed_.empty() ? std::nullopt : card.places().jumped(*list_->current, typed_);

    if (row) list_->current = *row;

    jump_->text = typed_.empty() ? std::string{} : said::browse::jump(typed_);

    if (!typed_.empty() && !row) jump_->add_class("warn");
    else jump_->drop_class("warn");
}

// Tells that `load` was dropped into `into`, a folder of the tree (`Delivered`), to be copied or
// moved there, or, dropped with Alt held, linked.
void TreeCard::deliver(const EntriesCarried& load, tal::Path into, tal::Spot screen, tal::Mods mods) {
    Delivered made{load, std::move(into), screen, mods.alt};

    tell(made);
}

// Entries carried over a row go into its folder when they may (`EntriesCarried::fit`).
Welcome TreeView::welcome(const tal::Carried& load, tal::Spot screen) const {
    const auto* entries = dynamic_cast<const EntriesCarried*>(&load);

    if (entries == nullptr || entries->entries.empty()) return Welcome{};

    const std::optional<tal::Path> into = under(*entries, screen);

    if (!into || !entries->fit(*into)) return Welcome{};

    Welcome made = welcome_into(*into);

    made.row = row_at(screen);

    return made;
}

// Entries dropped on a row go into its folder.
void TreeView::receive(const tal::Carried& load, tal::Spot screen, tal::Mods mods) {
    const auto* entries = dynamic_cast<const EntriesCarried*>(&load);

    if (entries == nullptr) return;

    if (std::optional<tal::Path> into = under(*entries, screen)) tree_card().deliver(*entries, std::move(*into), screen, mods);
}

// The folder of the row under `screen` (`PlacesTree::place`), in a tree of the same files as
// `load`; none elsewhere.
std::optional<tal::Path> TreeView::under(const EntriesCarried& load, tal::Spot screen) const {
    if (tree_card().files().shared() != load.files.shared()) return std::nullopt;

    const std::optional<std::size_t> row = row_at(screen);

    return row ? tree_card().places().place(*row) : std::nullopt;
}

}
