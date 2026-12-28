#include "folder.hpp"

#include <algorithm>
#include <chrono>
#include <compare>
#include <deque>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

#include "tal/crypto.hpp"
#include "tal/trouble.hpp"

#include "archiving.hpp"
#include "carried.hpp"
#include "comics.hpp"
#include "comicshelf.hpp"
#include "evidence.hpp"
#include "facts.hpp"
#include "folderrows.hpp"
#include "item.hpp"
#include "said.hpp"
#include "shelving.hpp"
#include "trashledger.hpp"

namespace twa {

namespace {

// Whether `one` and `other` are the same volumes, each as the system tells it.
bool same_volumes(const std::vector<tal::fs::Volume>& one, const std::vector<tal::fs::Volume>& other) {
    const auto same = [](const tal::fs::Volume& was, const tal::fs::Volume& now) {
        return was.where.text() == now.where.text() && was.source == now.source && was.label == now.label && was.format == now.format && was.remote == now.remote &&
               was.removable == now.removable && was.total == now.total && was.free == now.free && was.ejectable == now.ejectable;
    };

    return std::equal(one.begin(), one.end(), other.begin(), other.end(), same);
}

// Where `one` leads: a link to the place its target names (a relative target counted from the
// link's own folder, ".." taken as the folder above by name, as the operations compare paths);
// anything else, and a link whose target is not known (a junction), to itself.
tal::Path reached(const tal::fs::Entry& one) {
    if (!one.target) return one.where;

    std::vector<std::string> names;
    tal::Path rest = *one.target;

    while (!rest.empty() && !rest.root()) {
        names.emplace_back(rest.name());
        rest = rest.parent();
    }

    tal::Path made = one.target->absolute() ? rest : one.where.parent();

    for (auto name = names.rbegin(); name != names.rend(); ++name) made = *name == ".." ? made.parent() : made / *name;

    return made;
}

// Where `one` of a trash was, as the column of its origin says it: the folder it lay in; in the
// trash of the library at `root`, under the library's name ("Filmy/Heat (1995)"), or "—" for what
// its ledger does not know (`restorable`).
std::string origin_said(const tal::fs::Binned& one, const std::optional<tal::Path>& root) {
    const tal::Path folder = one.trashed.from.parent();

    if (!root) return folder.text();

    if (!restorable(one)) return "—";

    if (!folder.within(*root)) return folder.text();

    const std::string name{root->name()};

    return folder.same(*root) ? name : name + "/" + under(*root, folder);
}

// Whether `one` of a library's trash lies there longer than `days` days by the calendar, as the
// library's options count them (`aged_in_trash`); never for `days` nought.
bool past_days(const tal::fs::Binned& one, int days) {
    if (days <= 0) return false;

    const auto today = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());

    return today - std::chrono::floor<std::chrono::days>(one.thrown) > std::chrono::days{days};
}

// The path `one` on `files` with its links followed, or as it is where the system will not tell.
tal::Task<tal::Path> resolved(tal::Port<tal::fs::Files> files, tal::Path one) {
    try {
        tal::Task<tal::Path> asking = files->canonical(one);

        co_return co_await std::move(asking);
    } catch (const tal::Trouble&) {
    }

    co_return one;
}

}

// The place of the system's trash among the folders of a card: no path of a disk, as this computer
// is the empty one.
tal::Path trash_place() {
    static const tal::Path made = tal::Path::restored("::trash");

    return made;
}

// A card of `folder` through `files`: its entries in the order `sorting` says, the cursor on
// `cursor` once read when it names an entry, the marks, and the history of the folders shown. The
// folder is read in a task; a read that fails leaves the card where it was, with the trouble. The
// folder shown is watched, and read again when it changes, the cursor and the marks kept by name.
// The card tells `Moved` when the cursor moves (or the rows change under it), `Remarked` when the
// marks change, `Restated` when a read begins or ends or the order changes, `Retitled` when it
// shows another folder, `Filtered` when it is given a filter. It shows only what its filter admits
// (`filter`); the filter's text goes when the card shows another folder.
FolderCard::FolderCard(tal::Port<tal::fs::Files> files, tal::Path folder, Sorting sorting, std::optional<std::string> cursor)
    : files_(std::move(files)), folder_(folder), wanted_(folder), sorting_(sorting), rows_(std::make_shared<Rows>()), reach_(std::make_shared<FolderReach>(files_)), shelf_(files_, entries_) {
    hear_parts();
    hear_weights();
    start_reading(std::move(folder), std::move(cursor), Way::stay, false);
}

// Stops the reads and the watch before the rest goes.
FolderCard::~FolderCard() {
    weighs_.cancel();
    reads_.cancel();
    recalls_.cancel();
    remembers_.cancel();
    measures_.cancel();
    rooms_.cancel();
    watches_.cancel();

    if (naming_) {
        NamingEnded told_on;

        tell(told_on);
    }
}

// A card out of its record in a layout (`saved`): its id, the folder (an empty one for this
// computer), the order and the entry the cursor stood on. A record that is not such throws
// `Trouble` of kind `malformed`.
std::shared_ptr<FolderCard> FolderCard::restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record) {
    const tal::json::Value* path = record.kind() == tal::json::Kind::object ? record.find("path") : nullptr;

    if (path == nullptr || path->kind() != tal::json::Kind::string) throw tal::Trouble{tal::Kind::malformed, "A folder card without a path."};

    Sorting sorting;

    if (const tal::json::Value* by = record.find("sort"); by != nullptr && by->kind() == tal::json::Kind::string) sorting.by = order_named(by->string()).value_or(Order::name);

    if (const tal::json::Value* down = record.find("down"); down != nullptr && down->kind() == tal::json::Kind::boolean) sorting.down = down->boolean();

    std::optional<std::string> cursor;

    if (const tal::json::Value* at = record.find("cursor"); at != nullptr && at->kind() == tal::json::Kind::string) cursor = at->string();

    auto made = std::make_shared<FolderCard>(std::move(files), tal::Path::restored(path->string()), sorting, std::move(cursor));

    made->take_id(record);

    return made;
}

// Takes the habits of the folders from `kept` and keeps them there: a folder shown anew takes its
// order, an order chosen goes there for its folder, and so do columns chosen for it
// (`set_columns`). This computer shows the places of the network kept in `places` too, and the
// folders visited most of `visits`, where each folder gone into counts as a visit. A folder read is
// shown from `recall` while it is read long (`show_recalled`), and one on the network kept there
// once read whole (`remember_folder`); a read already going (the card's first) is recalled from
// now. The system's trash is shown from `trash` (`in_trash`), and this computer shows how much it
// holds; both follow it as it changes (`take_trash`).
void FolderCard::remember(std::shared_ptr<Habits> kept, std::shared_ptr<Places> places, std::shared_ptr<Visits> visits, std::shared_ptr<ListingRecall> recall,
                          std::shared_ptr<SystemTrash> trash) {
    habits_ = std::move(kept);
    reach_->set_places(std::move(places));
    visits_ = std::move(visits);

    if (trash != trash_) {
        trash_ = std::move(trash);
        trash_heard_ = trash_ != nullptr ? trash_->on<tal::Changes>([this](tal::Changes&) { take_trash(); }) : tal::Hook{};

        if (trash_ != nullptr) take_trash();
    }

    recall_ = std::move(recall);

    if (recall_ != nullptr && recall_->kept() && reading_ && !wanted_.empty() && !recalled_ && recall_tried_ != generation_) {
        recall_tried_ = generation_;
        recalls_.run(show_recalled(wanted_, generation_, wanted_cursor_));
    }
}

// When the list shown came from the memory (`recalled`), the time it was read.
std::optional<std::chrono::system_clock::time_point> FolderCard::recalled_taken() const { return recalled_ ? std::optional{recalled_->taken} : std::nullopt; }

// The name of the entry under the cursor, if any.
std::optional<std::string> FolderCard::cursor_name() const {
    const std::optional<tal::fs::Entry> under = current();

    return under ? std::optional<std::string>{std::string{under->where.name()}} : std::nullopt;
}

// Holds `all` as the favourites, which this computer shows (in their order) and anew.
void FolderCard::set_favourites(std::vector<tal::Path> all) {
    if (std::equal(all.begin(), all.end(), favourites_.begin(), favourites_.end(), [](const tal::Path& one, const tal::Path& other) { return one.same(other); })) return;

    favourites_ = std::move(all);

    if (computer()) show(listed(), std::nullopt, true);
}

// Forgets the folder of the row `row` among the folders visited most of this computer (not on the
// disk): it leaves the list until it is visited often again. Says whether it was one.
bool FolderCard::forget(std::size_t row) {
    const std::optional<Place> one = place(row);

    if (!one || one->kind != Place::Kind::frequent || visits_ == nullptr) return false;

    visits_->forget(one->where);
    show(listed(), std::nullopt, true);

    return true;
}

// The name of the folder shown (the memory's too, `shown_folder`), the whole path of a root,
// "This computer", "Trash" or for the trash of a library "Trash: <library>".
std::string FolderCard::title() const {
    const tal::Path& shown = shown_folder();

    if (sending_ && sending_->viewing && !shown.same(sending_->home)) {
        const tal::Path& home = sending_->home;

        return said::sending::viewing(home.root() || home.name().empty() ? home.text() : std::string{home.name()}, shown.root() || shown.name().empty() ? shown.text() : std::string{shown.name()});
    }

    if (shown.empty()) return said::folder::computer();

    if (shown == trash_place()) return said::folder::trash();

    if (const std::optional<tal::Path> root = library_of_trash(shown)) return said::folder::library_trash(std::string{root->name()});

    return shown.root() || shown.name().empty() ? shown.text() : std::string{shown.name()};
}

// The card as the layout keeps it: its kind and id, the folder, the order and the entry under the
// cursor.
tal::json::Value FolderCard::saved() const {
    tal::json::Value made = recorded();

    made.put("path", std::string{folder_.stored()});
    made.put("sort", order_name(sorting_.by));
    made.put("down", sorting_.down);

    if (const std::optional<tal::fs::Entry> at = current()) made.put("cursor", std::string{at->where.name()});

    return made;
}

// A view of the card for a pane.
std::shared_ptr<View> FolderCard::viewed() { return std::make_shared<FolderView>(std::static_pointer_cast<FolderCard>(shared_from_this())); }

// The rows, for the tables of the views.
std::shared_ptr<tal::Model> FolderCard::rows() const { return rows_; }

// The kind of the entry of `row` for its sign (`file_kind`), the way up its own; none for a volume,
// a place of the network or a row past the end.
std::optional<FileKind> FolderCard::kind_at(std::size_t row) const {
    if (row >= rows_->rows()) return std::nullopt;

    const Rows::Row& one = rows_->at(row);

    if (one.volume || one.place) return std::nullopt;

    return one.up ? FileKind::up : file_kind(one.entry);
}

// The name of the sign of the row `row` (the glyph "kind.<name>"): the kind of an entry, a drive
// for a volume ("eject" for one that can be ejected), the sign of a folder of this computer,
// "folder" for a favourite or a folder visited most, "network" for a share or a server, "add" for
// adding a place; none for a heading.
std::optional<std::string> FolderCard::sign_at(std::size_t row) const {
    if (row >= rows_->rows()) return std::nullopt;

    const Rows::Row& one = rows_->at(row);

    if (one.volume) return std::string{one.volume->ejectable ? "eject" : "drive"};

    if (one.place) {
        switch (one.place->kind) {
            case Place::Kind::missing:
            case Place::Kind::heading: return std::nullopt;
            case Place::Kind::share:
            case Place::Kind::server: return std::string{"network"};
            case Place::Kind::adding: return std::string{"add"};
            case Place::Kind::known:
            case Place::Kind::trash: return one.place->sign;
            case Place::Kind::favourite:
            case Place::Kind::frequent: return std::string{"folder"};
        }

        return std::nullopt;
    }

    const std::optional<FileKind> kind = kind_at(row);

    return kind ? std::optional<std::string>{std::string{kind_name(*kind)}} : std::nullopt;
}

// The names of the rows in order, ".." among them (and the places of volumes): what the views show.
std::vector<std::string> FolderCard::names() const {
    std::vector<std::string> made;

    for (std::size_t row = 0; row < rows_->rows(); ++row) made.push_back(rows_->named(row));

    return made;
}

// Puts the cursor on `row` (a view's table moved it), telling `Moved`; a row past the last stands
// for the last, and one of a comic the series misses for the next one the cursor goes to (`gap`).
// Nothing while the rows are being replaced, when the tables follow the old ones.
void FolderCard::set_cursor(std::size_t row) {
    if (settling_ || rows_->rows() == 0) return;

    row = std::min(row, rows_->rows() - 1);

    if (row == cursor_) return;

    if (gap(row)) {
        const bool down = row > cursor_;
        std::size_t to = row;

        while (gap(to) && (down ? to + 1 < rows_->rows() : to > 0)) to = down ? to + 1 : to - 1;

        cursor_ = gap(to) ? cursor_ : to;
        tell_moved();

        return;
    }

    cursor_ = row;
    tell_moved();
}

// The entry under the cursor; none on ".." or a volume, or in an empty card.
std::optional<tal::fs::Entry> FolderCard::current() const {
    if (rows_->rows() == 0) return std::nullopt;

    const Rows::Row& one = rows_->at(std::min(cursor_, rows_->rows() - 1));

    if (one.up || one.volume || one.pending) return std::nullopt;

    if (one.place && (one.place->kind == Place::Kind::heading || one.place->kind == Place::Kind::missing || one.place->kind == Place::Kind::adding)) return std::nullopt;

    return one.entry;
}

// Asks the views to edit the name of the entry under the cursor on the spot (`NamingBegun`), the
// cursor before its extension (`name_cursor`); nothing on the way up, on this computer, in the
// trash, in an archive of a format that is not written or while a name is given already. Says
// whether it began.
bool FolderCard::rename() {
    const std::optional<tal::fs::Entry> entry = current();

    if (naming_ || !changeable() || !entry || entry->where.name().empty()) return false;

    const std::string name{entry->where.name()};

    naming_ = Naming{entry->where, std::min(cursor_, rows_->rows() - 1)};

    NamingBegun told_on{name, name_cursor(name, keep_folder_cards(*entry)), {}};

    tell(told_on);

    return true;
}

// A row for a new folder under the way up, still to be named, its name edited on the spot
// (`NamingBegun`): empty, with the name it gets so as the hint (`fresh_folder`); the marks below
// move along. Nothing on this computer, in the trash, in an archive of a format that is not written
// or while a name is given already. Says whether it began.
bool FolderCard::make_folder() { return begin_making(false); }

// Shift+F4: a row for a new empty file under the way up, named on the spot as a new folder is
// (`fresh_file` the name it gets so); nothing in an archive, nor where no folder can be made. Says
// whether it began.
bool FolderCard::make_file() { return !in_archive() && begin_making(true); }

// The row of a new folder, or of a new empty file when `file`, to be named on the spot.
bool FolderCard::begin_making(bool file) {
    if (naming_ || !changeable()) return false;

    const std::size_t row = rows_->rows() > 0 && rows_->at(0).up ? 1 : 0;

    std::set<std::size_t> moved_marks;

    for (const std::size_t one : marks_) moved_marks.insert(one >= row ? one + 1 : one);

    marks_ = std::move(moved_marks);
    naming_ = Naming{std::nullopt, row};
    naming_->fresh = file ? fresh_file(taken()) : fresh_folder(taken());
    naming_->back = cursor_;
    naming_->file = file;
    rows_->pend(row, file ? tal::fs::Type::file : tal::fs::Type::folder);
    cursor_ = row;

    NamingBegun told_on{std::string{}, 0, naming_->fresh};

    tell(told_on);

    return true;
}

// The name typed so far: why it cannot be given (`Naming::flaw`, nothing for an empty name of a
// new folder, which gets its own), told as `NamingChanged` when that changes.
void FolderCard::take_typed(const std::string& text) {
    if (!naming_) return;

    std::string flaw = text.empty() && !naming_->from ? std::string{} : naming_flaw(text, taken());

    if (flaw == naming_->flaw) return;

    naming_->flaw = std::move(flaw);

    NamingChanged told_on;

    tell(told_on);
}

// The name entered, by Enter or as the focus left (`left`). A good one is asked to be given
// (`NameEntered`: the new folder's own name for an empty one); the name it had already ends the
// naming. A flawed one waits for a better one, or ends the naming with nothing done once the focus
// left.
void FolderCard::take_entered(const std::string& text, bool left) {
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

    const std::string fresh = naming_->file ? fresh_file(taken()) : fresh_folder(taken());

    naming_->asked = true;

    NameEntered told_on{naming_->from, folder_ / (text.empty() ? fresh : text), naming_->file};

    names_.run(take_named(told_on.outcome));
    tell(told_on);
}

// Waits for the outcome of the name entered: given, the naming ends (the folder is read again by
// who gave it); withdrawn, it is given up; refused, why stands as the flaw (`NamingChanged`) for a
// better one, or, the focus gone, the naming ends. A naming that ends first lets the wait go
// (`end_naming`).
tal::Task<void> FolderCard::take_named(tal::Pending<NameOutcome> outcome) {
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

// The naming is given up: the row of a new folder goes, the cursor back where it stood, and the
// name stays as it was.
void FolderCard::abandon() { end_naming(true); }

// Ends the naming: the row of a new folder goes (the cursor back where it stood before it came,
// with `back`), the views hear `NamingEnded`, and a read of the folder that came meanwhile shows
// now.
void FolderCard::end_naming(bool back) {
    if (!naming_) return;

    const bool made = !naming_->from;
    const std::size_t row = naming_->row;
    const std::size_t was = naming_->back;

    naming_.reset();
    names_.cancel();

    if (made) {
        std::set<std::size_t> moved_marks;

        for (const std::size_t one : marks_) moved_marks.insert(one > row ? one - 1 : one);

        marks_ = std::move(moved_marks);
        rows_->pend(std::nullopt);

        if (back && was < rows_->rows()) {
            cursor_ = was;
            tell_moved();
        }
    }

    NamingEnded told_on;

    tell(told_on);

    if (!stale_) return;

    stale_ = false;
    show(listed(), std::exchange(stale_cursor_, std::nullopt), true);
}

// The names of the folder but the one renamed: those a name given may not take.
std::vector<std::string> FolderCard::taken() const {
    std::vector<std::string> made;

    for (const tal::fs::Entry& one : entries_)
        if (!naming_ || !naming_->from || !one.where.same(*naming_->from)) made.emplace_back(one.where.name());

    return made;
}

// What a card that follows this one shows: the entry under the cursor (`current`), the folder
// itself on "..", as it was looked up after its last read (none until then); none on a volume, or
// in an empty card (only this computer can be one: any folder has "..").
std::optional<tal::fs::Entry> FolderCard::subject() const {
    if (rows_->rows() == 0) return std::nullopt;

    const Rows::Row& one = rows_->at(std::min(cursor_, rows_->rows() - 1));

    if (one.volume) return std::nullopt;

    if (one.up) return here_;

    return one.entry;
}

// Whether `row` is marked.
bool FolderCard::marked(std::size_t row) const { return marks_.contains(row); }

// The marked rows in order.
std::vector<std::size_t> FolderCard::marks() const { return {marks_.begin(), marks_.end()}; }

// The marked entries in the order of the rows.
std::vector<tal::fs::Entry> FolderCard::marked() const {
    std::vector<tal::fs::Entry> made;

    for (std::size_t row : marks_)
        if (markable(row)) made.push_back(rows_->at(row).entry);

    return made;
}

// The entry at `where` no longer marked, where it is.
void FolderCard::unmark(const tal::Path& where) {
    const auto at = std::find_if(marks_.begin(), marks_.end(), [this, &where](std::size_t row) { return row < rows_->rows() && rows_->at(row).entry.where.same(where); });

    if (at == marks_.end()) return;

    marks_.erase(at);
    tell_remarked();
}

// How many entries the card shows (".." and the places of the network of this computer aside).
std::size_t FolderCard::count() const {
    std::size_t many = 0;

    for (std::size_t row = 0; row < rows_->rows(); ++row)
        if (!rows_->at(row).up && !rows_->at(row).place) ++many;

    return many;
}

// How many rows of this computer stand for places of the kind `kind` (favourites, folders visited
// most…).
std::size_t FolderCard::placed(Place::Kind kind) const {
    std::size_t many = 0;

    for (std::size_t row = 0; row < rows_->rows(); ++row)
        if (rows_->at(row).place && rows_->at(row).place->kind == kind) ++many;

    return many;
}

// How many entries the folder holds, those the filter hides too (volumes, in this computer).
std::size_t FolderCard::total() const {
    if (computer()) return volumes_.size();

    return static_cast<std::size_t>(std::count_if(entries_.begin(), entries_.end(), [this](const tal::fs::Entry& one) { return seen(one); }));
}

// Shows the entries as `how` says from now on: hidden ones or not, folders first or among the
// files, the columns, the sizes in units or in bytes; the cursor and the marks stay on what stays
// shown, and the views take the new columns (`Restated`). This computer showing the system's
// folders again looks them up anew.
void FolderCard::set_listing(Listing how) {
    if (how == listing_) return;

    const bool known = computer() && how.system_folders && !listing_.system_folders;

    listing_ = how;

    if (known) refresh();
    else show(listed(), std::nullopt, true);

    tell_restated();
}

// The sources a library of films shown asks of what its disk does not settle, in their order; none
// asks nothing.
void FolderCard::consult(std::vector<std::shared_ptr<Source>> sources) { shelf_.consult(std::move(sources)); }

// "Ask the sources again": what the library shown is not certain of, asked anew past the answers
// kept.
void FolderCard::ask_again() { shelf_.ask_again(); }

// The columns the folder shown has: its own when they were chosen for it (`Habits`), else the
// options'; the trash's are its own: where an entry was, when it was thrown away and its size; a
// search's the folder of each entry (in depth), its size and the day of the change, or in place of
// these the line its content was found in; while sending entries somewhere by the line of the card
// (`Sending`), what becomes of each (after the folder of each, in depth, unless they are packed,
// their folders being in what is said) in place of all others; while two folders are compared, what
// each difference is here and there and where it goes; while renaming, the new name of each
// (in a narrow card in place of the name itself); and an archive's: the size, what it
// takes packed, the day of the change and why a member cannot be unpacked.
Columns FolderCard::columns() const {
    if (comparison_ != nullptr) {
        Columns made{false, false};

        made.compared = !narrow_;
        made.compared_narrow = narrow_;

        return made;
    }

    if (sending_ && !sending_->viewing && sending_->what != Sent::compare) {
        Columns made{false, false, false, false, delve_.has_value() && filter_.how().deep && !sending_->packing};

        made.outcome = true;

        return made;
    }

    if (renaming_) {
        Columns made{false, false, false, false, delve_.has_value() && filter_.how().deep && !narrow_};

        made.outcome = !narrow_;
        made.renamed = narrow_;

        return made;
    }

    if (in_trash()) return Columns{true, false, false, false, true, true};

    if (delve_) {
        const bool content = filter_.searches_contents();

        return Columns{!content, !content, false, false, filter_.how().deep, false, false, false, content};
    }

    if (in_archive()) return Columns{true, true, false, false, false, false, true, true};

    const std::optional<Columns> own = habits_ != nullptr ? habits_->columns(folder_) : std::nullopt;

    return own.value_or(listing_.columns);
}

// Whether the folder shown has columns of its own.
bool FolderCard::columned() const { return in_folder() && habits_ != nullptr && habits_->columns(folder_).has_value(); }

// Gives the folder shown the columns `own`, kept for it, or none (`own` empty): the options' again.
// The cursor and the marks stay, and the views take the new columns (`Restated`).
void FolderCard::set_columns(std::optional<Columns> own) {
    if (!in_folder() || habits_ == nullptr) return;

    habits_->keep(folder_, own);
    show(listed(), std::nullopt, true);
    tell_restated();
}

// Whether `one` is shown as the card shows entries: a hidden or system one only when it shows them.
bool FolderCard::seen(const tal::fs::Entry& one) const { return listing_.hidden || (!one.attributes.hidden && !one.attributes.system); }

// Shows only the entries `one` admits, the cursor and the marks kept on those still shown (a hidden
// entry loses its mark, so that nothing unseen is acted on); tells `Filtered` with its options.
// With its text or conditions in depth (`Filtering::deep`), or with a condition of content, in a
// folder of a disk, a search shows what it finds instead: the whole tree below, or the folder
// alone, 300 ms after the last change (`start_delving`); else a search goes.
void FolderCard::filter(Filter one) {
    filter_ = std::move(one);

    if (filter_.sound() && in_folder() && ((filter_.how().deep && !filter_.empty()) || filter_.searches_contents())) start_delving(std::chrono::milliseconds{300});
    else stop_delving();

    show(listed(), std::nullopt, true);

    Filtered told_on{filter_.how()};

    tell(told_on);
}

// Shows the folder `to`, the cursor on its first row; the folder shown before goes into the
// history.
void FolderCard::go(tal::Path to) { start_reading(std::move(to), std::nullopt, Way::go, false); }

// Shows the folder `entry` lies in, the cursor on it.
void FolderCard::go_to(const tal::Path& entry) { start_reading(entry.parent(), std::string{entry.name()}, Way::go, false); }

// Shows the folder above, the cursor on the folder left; from a root, this computer, the cursor on
// that root's volume; from the trash, this computer, the cursor on the trash; from the trash of a
// library, its root; nothing in this computer.
void FolderCard::up() {
    if (computer()) return;

    if (in_system_trash()) {
        start_reading(tal::Path{}, trash_place().text(), Way::go, false);

        return;
    }

    if (const std::optional<tal::Path> root = library_of_trash(folder_)) {
        start_reading(*root, std::nullopt, Way::go, false);

        return;
    }

    if (folder_.root() || folder_.parent().empty() || folder_.parent().same(folder_)) {
        start_reading(tal::Path{}, folder_.text(), Way::go, false);

        return;
    }

    start_reading(folder_.parent(), std::string{folder_.name()}, Way::go, false);
}

// Shows the folder before in the history, the cursor where it stood there.
void FolderCard::back() { travel(-1); }

// Shows the folder after in the history, the cursor where it stood there.
void FolderCard::forward() { travel(1); }

// Shows the folder `steps` back (negative) or forward (positive) in the history, the cursor where
// it stood there; the folders passed over stay in the history on the other side. A step past either
// end does nothing.
void FolderCard::travel(std::ptrdiff_t steps) {
    const auto many = static_cast<std::size_t>(steps < 0 ? -steps : steps);
    const std::vector<Visit>& side = steps < 0 ? back_ : forward_;

    if (steps == 0 || many > side.size()) return;

    const Visit& target = side[side.size() - many];

    start_reading(target.folder, target.cursor, Way::travel, false, steps);
}

// The folders behind in the history, the nearest first.
std::vector<tal::Path> FolderCard::behind() const {
    std::vector<tal::Path> made;

    for (auto at = back_.rbegin(); at != back_.rend(); ++at) made.push_back(at->folder);

    return made;
}

// The folders ahead in the history, the nearest first.
std::vector<tal::Path> FolderCard::ahead() const {
    std::vector<tal::Path> made;

    for (auto at = forward_.rbegin(); at != forward_.rend(); ++at) made.push_back(at->folder);

    return made;
}

// Reads the folder shown again, the marks kept by name, and the cursor too, or on the entry named
// `cursor` when it is given (one just made or renamed); none given while such a read of the folder
// is under way keeps the cursor that one was for.
void FolderCard::refresh(std::optional<std::string> cursor) {
    if (!cursor && reading_ && wanted_.same(folder_)) cursor = wanted_cursor_;

    start_reading(folder_, std::move(cursor), Way::stay, true);
}

// The folder `from` went to `to`, moved by twa: a card in it or below goes to the same place under
// `to` with no step in its history, the cursor and the marks kept by name; the visits of its
// history there go along.
void FolderCard::relocate(const tal::Path& from, const tal::Path& to) {
    for (std::vector<Visit>* visits : {&back_, &forward_})
        for (Visit& one : *visits)
            if (one.folder.within(from)) one.folder = rebased(one.folder, from, to);

    if (folder_.within(from)) start_reading(rebased(folder_, from, to), std::nullopt, Way::stay, true);
}

// "Refresh": the folder read again, and in a library what it holds recognized anew from the disk,
// past what was seen of it (`Recognition::start`); a search in depth shown searches anew, and two
// folders compared are compared anew.
void FolderCard::reread() {
    shelf_.mark_again();
    refresh();
    compare_again();

    if (delve_) start_delving(std::chrono::milliseconds{0});
}

// How many entries the recognition of a library reads at once, on this computer and on the
// network, from now on.
void FolderCard::set_reads(Reads how) { shelf_.set_reads(how); }

// In this computer, while no read goes on, reads the volumes again in the background, quietly
// (`measure_volumes`): what the system says of the room on them changes with no change to watch.
void FolderCard::measure() {
    if (!computer() || reading_) return;

    measures_.cancel();
    measures_.run(measure_volumes(generation_));
}

// The room left on the volume of `folder`, once read (`room`), and that volume (`volume_chosen`),
// when it is still the folder shown (`generation`); no room when the system does not tell it (no
// size of the volume).
tal::Task<void> FolderCard::read_room(tal::Path folder, std::uint64_t generation) {
    std::optional<std::uint64_t> free;
    std::optional<tal::fs::Volume> found;

    try {
        found = co_await files_->volume(folder);

        if (found->total > 0) free = found->free;
    } catch (const tal::Trouble&) {
    }

    if (generation != generation_) co_return;

    volume_ = std::move(found);

    if (free == room_) co_return;

    room_ = free;
    tell_restated();
}

// Shows the volumes the system gives now, when they are not those shown (one come or gone, the
// room on one changed), the cursor and the marks kept by name; nothing while the read fails, or
// once another read began (`generation`).
tal::Task<void> FolderCard::measure_volumes(std::uint64_t generation) {
    std::vector<tal::fs::Volume> volumes;
    bool failed = false;

    try {
        volumes = co_await files_->volumes();
    } catch (const tal::Trouble&) {
        failed = true;
    }

    if (failed || generation != generation_ || reading_ || !computer() || same_volumes(volumes, volumes_)) co_return;

    volumes_ = std::move(volumes);
    show(listed(), std::nullopt, true);
    tell_restated();
}

// Gives up the read under way: the card stays as it was, or, past the first entries of a folder
// listed a part at a time, with those that came and a word that the list is short. A search in
// depth stops too, what it found staying.
void FolderCard::stop() {
    if (comparison_ != nullptr) comparison_->stop();

    if (delve_ && delve_->going) {
        ++delving_;
        delves_.cancel();
        delve_->going = false;
        delve_->at = tal::Path{};
        show(listed(), std::nullopt, true);
        tell_restated();
    }

    if (!reading_ && !listing_more_) return;

    if (listing_more_) trouble_ = said::folder::short_list(folder_.text());

    ++generation_;
    reads_.cancel();
    reading_ = false;
    listing_more_ = false;
    drop_recall();
    tell_restated();
}

// Searches the tree below the folder shown by the card's filter (`delved`) after `pause` without
// a change, anew: what an earlier search found stays shown (as the filter now admits it) until
// this one begins.
void FolderCard::start_delving(std::chrono::milliseconds pause) {
    ++delving_;
    delves_.cancel();

    if (!delve_) delve_ = Delve{};

    delve_->going = true;
    delves_.run(delved(filter_, folder_, delving_, pause));
    tell_restated();
}

// Gives up the search in depth and what it found: the card shows its folder again.
void FolderCard::stop_delving() {
    ++delving_;
    delves_.cancel();

    if (delve_) {
        delve_.reset();
        tell_restated();
    }
}

// The tree below `from` (in depth, `Filtering::deep`; else `from` alone) searched by `by`
// (`Filter::keeps`; files by their content too, `hit_in`, binary ones only for a mask), folder by
// folder, the nearest first, once `pause` has passed and unless another search began meanwhile
// (`generation`): what it finds shown as it comes, at most every 200 ms, with the line its content
// was found in, and the folders read and those that could not be counted (`Delve`). Hidden and
// system entries count only when the card shows them; the `.twa` of libraries and links to folders
// are not gone into.
tal::Task<void> FolderCard::delved(Filter by, tal::Path from, std::uint64_t generation, std::chrono::milliseconds pause) {
    constexpr std::chrono::milliseconds showing{200};

    if (pause.count() > 0) co_await tal::after(pause);

    if (generation != delving_ || !delve_) co_return;

    *delve_ = Delve{{}, {}, 0, 0, from, true};

    const bool deep = by.how().deep;
    const bool binaries = by.how().matching == Matching::mask && !by.text().empty();

    std::deque<tal::Path> waiting{from};
    auto shown_at = std::chrono::steady_clock::now();

    while (!waiting.empty()) {
        const tal::Path folder = std::move(waiting.front());
        std::vector<tal::fs::Entry> found;
        bool failed = false;

        waiting.pop_front();
        delve_->at = folder;

        try {
            const tal::fs::Listing listing = files_->listing(folder);

            for (;;) {
                std::vector<tal::fs::Entry> portion = co_await listing.next();

                if (generation != delving_) co_return;

                if (portion.empty()) break;

                for (tal::fs::Entry& one : portion) {
                    if (!seen(one)) continue;

                    if (deep && one.type == tal::fs::Type::folder && one.where.name() != den) waiting.push_back(one.where);

                    if (by.keeps(one) && !(by.searches_contents() && one.type == tal::fs::Type::folder)) found.push_back(std::move(one));
                }
            }
        } catch (const tal::Trouble&) {
            failed = true;
        }

        if (generation != delving_ || !delve_) co_return;

        if (failed) ++delve_->unreadable;
        else ++delve_->folders;

        // The content of each file kept so far is read, the files with no find let go.
        if (by.searches_contents()) {
            std::vector<tal::fs::Entry> held;

            for (tal::fs::Entry& one : found) {
                tal::Task<std::optional<Hit>> reading = hit_in(files_, one, by, binaries);
                std::optional<Hit> hit = co_await std::move(reading);

                if (generation != delving_ || !delve_) co_return;

                if (!hit) continue;

                delve_->hits[one.where.text()] = std::move(*hit);
                held.push_back(std::move(one));
            }

            found = std::move(held);
        }

        delve_->found.insert(delve_->found.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));

        if (std::chrono::steady_clock::now() - shown_at < showing) continue;

        shown_at = std::chrono::steady_clock::now();
        show(listed(), std::nullopt, true);
        tell_restated();
    }

    delve_->going = false;
    delve_->at = tal::Path{};
    show(listed(), std::nullopt, true);
    tell_restated();
}

// How much the files a search in depth found and the card shows hold together; nothing without one.
std::uint64_t FolderCard::found_size() const {
    std::uint64_t made = 0;

    if (!delve_) return made;

    for (std::size_t row = 0; row < rows_->rows(); ++row)
        if (const Rows::Row& one = rows_->at(row); !one.up && !keep_folder_cards(one.entry)) made += one.entry.size;

    return made;
}

// What a search in depth found no longer holds `gone` nor what lies in it: moved, thrown away or
// erased (by the queue, `Screen::follow_found`).
void FolderCard::forget_found(const tal::Path& gone) {
    if (!delve_) return;

    const auto before = delve_->found.size();

    std::erase_if(delve_->found, [&gone](const tal::fs::Entry& one) { return one.where.same(gone) || one.where.within(gone); });

    if (delve_->found.size() != before) show(listed(), std::nullopt, true);
}

// The memory shown (`show_recalled`) taken away, the folder read last shown again with the cursor
// where it was; the memory not yet shown no longer awaited.
void FolderCard::drop_recall() {
    recalls_.cancel();

    if (!recalled_) return;

    std::optional<std::string> back = std::move(recalled_->before_cursor);
    const bool elsewhere = !recalled_->folder.same(folder_);

    recalled_.reset();
    show(entries_, std::move(back), false);

    if (elsewhere) tell_retitled();
}

// The order each column of the card sorts by, as it shows them (`column_orders`): those of its
// library when the folder is in one.
std::vector<Order> FolderCard::sortable() const {
    if (comparison_ != nullptr) return {};

    return column_orders(recognition() != nullptr ? std::optional<Holding>{recognition()->library().holding} : std::nullopt, columns());
}

// Takes `how` as the usual order, that of the options, which the path bar does not tell.
void FolderCard::set_usual(Sorting how) {
    if (usual_ == how) return;

    usual_ = how;
    tell_restated();
}

// Orders the rows as `how` says, the cursor and the marks kept, and keeps the order for the folder
// (`remember`); the volumes of this computer keep the order the system gives them.
void FolderCard::sort(Sorting how) {
    if (computer()) return;

    sorting_ = how;

    if (habits_ != nullptr) habits_->keep(folder_, how);

    show(listed(), std::nullopt, true);
    tell_restated();
}

// Puts the cursor on the entry named `name`, when there is one.
void FolderCard::point(std::string_view name) {
    if (const std::optional<std::size_t> row = row_of(name)) set_cursor(*row);
}

// Marks the entry under the cursor, or unmarks a marked one, and moves the cursor down; ".." is
// never marked.
void FolderCard::toggle() {
    const std::size_t many = rows_->rows();

    if (many == 0) return;

    const std::size_t row = std::min(cursor_, many - 1);

    if (markable(row)) {
        if (!marks_.erase(row)) marks_.insert(row);

        tell_remarked();
    }

    set_cursor(row + 1);
}

// Marks the entry under the cursor and moves the cursor up (`upward`) or down.
void FolderCard::mark_and_step(bool upward) {
    const std::size_t many = rows_->rows();

    if (many == 0) return;

    const std::size_t row = std::min(cursor_, many - 1);

    if (markable(row) && marks_.insert(row).second) tell_remarked();

    set_cursor(upward ? (row == 0 ? 0 : row - 1) : row + 1);
}

// Marks every entry (`on`), or none.
void FolderCard::select_all(bool on) {
    marks_.clear();

    if (on)
        for (std::size_t row = 0; row < rows_->rows(); ++row)
            if (markable(row)) marks_.insert(row);

    tell_remarked();
}

// Marks every entry shown that is not marked and unmarks those that are; ".." is never marked.
void FolderCard::invert_marks() {
    for (std::size_t row = 0; row < rows_->rows(); ++row)
        if (markable(row) && !marks_.erase(row)) marks_.insert(row);

    tell_remarked();
}

// Alt+S: weighs the folders shown (those the filter lets through), or the marked ones when folders
// are marked, one after another, each "weighing…" until it is (`Weights::weigh`); sorted by size,
// the rows take their order once all are weighed. Only folders of a disk or of the network weigh:
// an archive tells what its folders hold at once, the trash keeps what its folders held.
void FolderCard::weigh_folders() {
    if (!in_folder() || recalled_) return;

    const auto weighable = [](const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder; };
    const std::vector<tal::fs::Entry> chosen = marked();
    const bool marked_folders = std::any_of(chosen.begin(), chosen.end(), weighable);
    std::vector<tal::Path> folders;

    for (std::size_t row = 0; row < rows_->rows(); ++row) {
        const Rows::Row& one = rows_->at(row);

        if (one.up || one.volume || one.place || one.pending || !weighable(one.entry) || (marked_folders && !marks_.contains(row))) continue;

        folders.push_back(one.entry.where);
    }

    weighs_.cancel();
    queued_.clear();

    for (const tal::Path& one : folders) queued_.insert(compared(one));

    weighs_.run(weigh_each(std::move(folders)));
    reweigh_rows();
    tell_restated();
}

// The volume Eject (Alt+X) takes: in this computer the volume of the row under the cursor, in a
// folder of a disk the volume it lies on, once read; none elsewhere.
std::optional<tal::fs::Volume> FolderCard::volume_chosen() const {
    if (computer()) {
        if (rows_->rows() == 0) return std::nullopt;

        return rows_->at(std::min(cursor_, rows_->rows() - 1)).volume.unboxed();
    }

    return in_folder() && !recalled_ ? volume_ : std::nullopt;
}

// Before `volume` is ejected: a card that shows something on it (a folder, an archive, the folder
// it goes to) goes to this computer, the cursor on the volume, and lets go of its watch and of the
// work it does there at once, so that nothing of twa holds the volume. False for a card elsewhere.
bool FolderCard::leave(const tal::Path& volume) {
    if (!folder_.within(volume) && !wanted_.within(volume)) return false;

    weighs_.cancel();
    rooms_.cancel();
    remembers_.cancel();
    ++watching_;
    watches_.cancel();
    start_reading(tal::Path{}, volume.text(), Way::go, false);

    return true;
}

// Where the marked entries are, else the row under the cursor: an entry, a drive or a place of this
// computer, or on ".." the folder shown; an entry of the trash where it was. Nothing on the way up
// out of the trash, nor in a list from the memory.
std::vector<tal::Path> FolderCard::places_chosen() const {
    if (recalled_ || rows_->rows() == 0) return {};

    const auto origin = [this](const tal::fs::Entry& one) {
        const tal::fs::Binned* binned = binned_of(one);

        return binned != nullptr && restorable(*binned) ? binned->trashed.from : one.where;
    };
    std::vector<tal::Path> made;

    for (const tal::fs::Entry& one : marked()) made.push_back(origin(one));

    if (!made.empty()) return made;

    const Rows::Row& one = rows_->at(std::min(cursor_, rows_->rows() - 1));

    if (one.volume) return {one.volume->where};

    if (one.place) return one.place->where.empty() ? std::vector<tal::Path>{} : std::vector<tal::Path>{one.place->where};

    if (one.up) return in_trash() ? std::vector<tal::Path>{} : std::vector<tal::Path>{folder_};

    if (one.pending) return {};

    return {origin(one.entry)};
}

// How much the folder `one` holds: none when it was not weighed (or is no folder), an empty value
// while it waits to be weighed or is. A folder of an archive is weighed at once from what the
// archive tells of its members; those of the trash and the drives of this computer are not.
std::optional<std::optional<std::uint64_t>> FolderCard::weight(const tal::fs::Entry& one) const {
    if (one.type != tal::fs::Type::folder || computer() || in_trash()) return std::nullopt;

    if (archive_) {
        const std::string head = std::string{inner_of(*archive_, one.where).stored()} + "/";
        std::uint64_t made = 0;

        for (const tal::archive::Member& member : archive_->members())
            if (member.name.stored().starts_with(head)) made += member.size;

        return std::optional<std::uint64_t>{made};
    }

    if (queued_.contains(compared(one.where))) return std::optional<std::uint64_t>{};

    return weights_->weight(one.where);
}

// Weighs folders with `kept`, which the cards share: what one weighs, the others show.
void FolderCard::set_weights(std::shared_ptr<Weights> kept) {
    if (kept == nullptr || kept == weights_) return;

    weighs_.cancel();
    queued_.clear();
    weights_ = std::move(kept);
    hear_weights();
    reweigh_rows();
}

// A click on `row` with `mods` held, `anchor` the row current before it: with Ctrl the entry is
// marked or unmarked, with Shift every entry from `anchor` to `row` is marked; a plain click marks
// that entry alone (`mark_alone`).
void FolderCard::click_row(std::size_t row, tal::Mods mods, std::size_t anchor) {
    if (row >= rows_->rows()) return;

    if (mods.ctrl) {
        if (markable(row) && !marks_.erase(row)) marks_.insert(row);
    } else if (mods.shift) {
        for (std::size_t one = std::min(anchor, row); one <= std::max(anchor, row) && one < rows_->rows(); ++one)
            if (markable(one)) marks_.insert(one);
    } else {
        mark_alone(row);

        return;
    }

    tell_remarked();
}

// Marks the entry of `row` alone, so that what is done next is plainly done to it; the way up, a
// volume or a row past the end leaves nothing marked.
void FolderCard::mark_alone(std::size_t row) {
    marks_.clear();

    if (row < rows_->rows() && markable(row)) marks_.insert(row);

    tell_remarked();
}

// The entries of `row` carried away with the mouse: all the marked ones when it is marked, else its
// own, which becomes the only one marked (`mark_alone`), but none the queue works on (`occupies`);
// nothing from the way up or a volume. They show carried (`Rows::set_carried`) until they land
// (`tell_landed`).
std::vector<tal::fs::Entry> FolderCard::lift(std::size_t row) {
    if (!markable(row) || comparison_ != nullptr) return {};

    if (!marked(row)) mark_alone(row);

    std::vector<tal::fs::Entry> made = marked();
    std::set<std::string> away;

    std::erase_if(made, [this](const tal::fs::Entry& one) { return occupies(one.where); });

    if (made.empty()) return {};

    for (const tal::fs::Entry& one : made) away.insert(compared(one.where));

    rows_->set_carried(std::move(away));

    return made;
}

// Enter or a double click on `row`: into a folder, a volume or the trash, or up from ".."; into a
// share of the network (`reach`); a server, or the row that adds a place, asks for the window of a
// place (`PlaceAsked`, with the server); a heading does nothing. An entry of the trash asks to be
// given back where it was (`RestoreAsked`). An archive the readers read opens as a folder; one in
// an archive is unpacked aside first (`enter_aside`). Any other entry is told on as
// `FileOpenAsked`, for the screen to open.
void FolderCard::pick(std::size_t row) {
    if (row >= rows_->rows()) return;

    const Rows::Row& one = rows_->at(row);

    if (one.place) {
        if (one.place->kind == Place::Kind::share) {
            reach(one.place->share);
        } else if (one.place->kind == Place::Kind::known || one.place->kind == Place::Kind::favourite || one.place->kind == Place::Kind::frequent ||
                   one.place->kind == Place::Kind::trash) {
            go(one.place->where);
        } else if (one.place->kind != Place::Kind::heading && one.place->kind != Place::Kind::missing) {
            PlaceAsked asked{one.place->kind == Place::Kind::server ? std::optional<tal::fs::Share>{one.place->share} : std::nullopt};

            tell(asked);
        }

        return;
    }

    if (one.up) {
        up();

        return;
    }

    if (one.binned) {
        RestoreAsked asked{files_, {*one.binned}};

        tell(asked);

        return;
    }

    if (keep_folder_cards(one.entry)) {
        go(one.entry.where);

        return;
    }

    if (one.entry.type == tal::fs::Type::file && archive_named(one.entry.where)) {
        if (within_archive(one.entry.where)) asides_.run(enter_aside(one.entry.where));
        else go(one.entry.where);

        return;
    }

    FileOpenAsked asked{files_, one.entry};

    tell(asked);
}

// The folders this computer knows (desktop, documents, downloads, music, pictures, videos) that
// are there, as places with the names twa gives them and their signs.
tal::Task<std::vector<Place>> FolderCard::known_read() const {
    struct Wanted {
        tal::fs::Known which;
        std::string name;
        std::string sign;
    };

    const std::vector<Wanted> wanted{{tal::fs::Known::desktop, said::computer::desktop(), "desktop"},       {tal::fs::Known::documents, said::computer::documents(), "documents"},
                                     {tal::fs::Known::downloads, said::computer::downloads(), "downloads"}, {tal::fs::Known::music, said::computer::music(), "music"},
                                     {tal::fs::Known::pictures, said::computer::pictures(), "image"},       {tal::fs::Known::videos, said::computer::videos(), "film"}};
    std::vector<Place> made;

    for (const Wanted& one : wanted) {
        try {
            tal::Task<std::optional<tal::Path>> asking = files_->known(one.which);
            const std::optional<tal::Path> where = co_await std::move(asking);

            if (!where || where->empty()) continue;

            tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(*where);
            const std::optional<tal::fs::Entry> entry = co_await std::move(looking);

            if (!entry || !keep_folder_cards(*entry)) continue;

            Place place{Place::Kind::known, one.name};

            place.where = *where;
            place.sign = one.sign;
            made.push_back(std::move(place));
        } catch (const tal::Trouble&) {
        }
    }

    co_return made;
}

// The places of this computer before its volumes (none elsewhere): the folders it knows with the
// system's trash (how much it holds once read), the favourites, the folders visited most (as many
// as the listing says, none that stands above or is a volume), each group under its heading, a
// group with nothing leaving its heading out; then the heading of the volumes.
std::vector<Place> FolderCard::computed() const {
    std::vector<Place> made;

    if (!computer()) return made;

    const auto group = [&made](std::string heading, std::vector<Place> places) {
        if (places.empty()) return;

        made.push_back(Place{Place::Kind::heading, std::move(heading)});

        for (Place& one : places) made.push_back(std::move(one));
    };
    std::vector<tal::Path> apart;

    if (listing_.system_folders) {
        std::vector<Place> system = known_;

        if (trash_ != nullptr) {
            Place bin{Place::Kind::trash, said::computer::trash()};

            bin.where = trash_place();
            bin.sign = "trash";
            bin.note = trash_->known() ? tal::text::size(trash_->size()) : std::string{};
            system.push_back(std::move(bin));
        }

        group(said::computer::folders(), std::move(system));

        for (const Place& one : known_) apart.push_back(one.where);
    }

    std::vector<Place> favourite;

    for (const tal::Path& one : favourites_) {
        Place made_one{Place::Kind::favourite, one.root() || one.name().empty() ? one.text() : std::string{one.name()}};

        made_one.where = one;
        favourite.push_back(std::move(made_one));
        apart.push_back(one);
    }

    group(said::computer::favourites(), std::move(favourite));

    for (const tal::fs::Volume& one : volumes_) apart.push_back(one.where);

    if (listing_.frequent && visits_ != nullptr) {
        std::vector<Place> often;

        for (const tal::Path& one : visits_->top(static_cast<std::size_t>(std::max(listing_.frequent_count, 0)), std::chrono::system_clock::now(), apart)) {
            Place made_one{Place::Kind::frequent, one.root() || one.name().empty() ? one.text() : std::string{one.name()}};

            made_one.where = one;
            often.push_back(std::move(made_one));
        }

        group(said::computer::frequent(), std::move(often));
    }

    made.push_back(Place{Place::Kind::heading, said::folder::drives()});

    return made;
}

// The place of the network of `row` of this computer, or none.
std::optional<Place> FolderCard::place(std::size_t row) const { return row < rows_->rows() ? rows_->at(row).place.unboxed() : std::nullopt; }

// Goes into the share `one`, reached with the login the system holds or, when the server refuses
// it, through the system's window asking for one (`Reaching::Stage::connecting` meanwhile); a
// share that does not go shows why (`failed`), the card staying where it was. The place is kept
// among those of this computer once it went.
void FolderCard::reach(tal::fs::Share one) { reach_->reach(std::move(one)); }

// Asks for the window "Go to" (`GoAsked`).
void FolderCard::ask_go_to() {
    GoAsked asked;

    tell(asked);
}

// Asks to be closed (`CloseAsked`).
void FolderCard::close() {
    CloseAsked asked{*this};

    tell(asked);
}

// Tries again what did not go: the share that failed, or the folder unavailable.
void FolderCard::retry() {
    if (reaching().stage == Reaching::Stage::failed) reach(reaching().share);
    else if (reaching().stage == Reaching::Stage::offline) refresh();
}

// Connects to the share that failed with another login: asked in twa's window, or the system's,
// as the options say (`login`).
void FolderCard::relogin() { reach_->relogin(); }

// The login typed in twa's window for the share asked about: `user` (with its domain, as
// "DOMAIN\user") and `password`, remembered by the system when `remember`; twa connects with it
// and forgets the password at once, then goes into the share, or tells why it was refused
// (`LoginAnswered`), asking still.
void FolderCard::log_in(std::string user, std::string password, bool remember) { reach_->log_in(std::move(user), std::move(password), remember); }

// Gives up a share being connected to, asked a login for, or one that failed: the card shows what
// it showed.
void FolderCard::give_up_reach() { reach_->give_up(); }

// The entries cut to the clipboard, `paths`: their rows show so (the part "cut") in whatever
// folder the card shows.
void FolderCard::cut(const std::vector<tal::Path>& paths) {
    std::set<std::string> kept;

    for (const tal::Path& one : paths) kept.insert(compared(one));

    rows_->cut(std::move(kept));
}

// The entries the queue works on, `taken`, each with the stage of its operation: their rows and the
// rows of what is in them show so (`occupied_at`), the library recognizes none of them
// (`FolderShelf::set_occupied`), and the entries of the rows no longer worked on are looked at
// again and recognized (`take_freed`), the cursor left where it is.
void FolderCard::set_occupied(std::vector<Occupied> taken) {
    std::vector<tal::Path> freed;
    std::vector<bool> were(rows_->rows());

    for (std::size_t at = 0; at < were.size(); ++at) were[at] = rows_->occupied_at(at).has_value();

    const bool worked_on = occupies(folder_);

    shelf_.set_occupied(taken);
    rows_->set_occupied(std::move(taken));

    // Two folders compared are not synchronized while the queue works on them (`givable`).
    if (comparison_ != nullptr) {
        if (worked_on != occupies(folder_)) tell_sending();

        return;
    }

    for (std::size_t at = 0; at < were.size(); ++at)
        if (were[at] && !rows_->occupied_at(at)) freed.push_back(rows_->at(at).entry.where);

    if (!freed.empty() && !reading_ && watching_ != 0) watches_.run(take_freed(std::move(freed), watching_));
}

// The entries `freed`, which the queue no longer works on, looked at again as they ended
// (`restate_entries`), then, in a library, recognized: the recognition goes on with them
// (`Recognition::start`).
tal::Task<void> FolderCard::take_freed(std::vector<tal::Path> freed, std::uint64_t generation) {
    co_await restate_entries(std::move(freed), generation);

    if (generation == watching_ && !reading_ && recognition() != nullptr) shelf_.shelve(folder_);
}

// The stage of the operation that works on the entry of `row` or on a folder it lies in, or none.
std::optional<Stage> FolderCard::occupied_at(std::size_t row) const { return rows_->occupied_at(row); }

// Whether the queue works on `one`, on something in it, or on what holds it: then nothing else may
// change it (`Operations::occupies`).
bool FolderCard::occupies(const tal::Path& one) const { return rows_->occupies(one); }

// Whether `one` is an entry the queue works on, or lies in one: then nothing may go into it.
bool FolderCard::encloses(const tal::Path& one) const { return rows_->encloses(one); }

// The entries carried off the card landed, or the carrying was given up: they are no longer shown
// carried, and `EntriesLanded` is told.
void FolderCard::tell_landed() {
    rows_->set_carried({});

    EntriesLanded told_on;

    tell(told_on);
}

// Entries carried over the card on the strip of its pane go into its folder: one of the same files
// (not this computer) that they may go into (`EntriesCarried::fit`).
Welcome FolderCard::welcome(const tal::Carried& load) const {
    const auto* entries = dynamic_cast<const EntriesCarried*>(&load);

    if (entries == nullptr || entries->entries.empty() || computer() || files_.shared() != entries->files.shared() || !entries->fit(folder_)) return Welcome{};

    return welcome_into(folder_);
}

// Whether the folder shown takes entries carried over its view: one of the same files (not this
// computer) that they may go into and that the queue does not work on (`encloses`), or the system's
// trash, which takes what is not in it already, to throw it away; the trash of a library takes
// nothing.
bool FolderCard::takes(const EntriesCarried& load) const {
    if (load.entries.empty() || computer() || files_.shared() != load.files.shared() || in_library_trash()) return false;

    if (in_trash()) return trash_ != nullptr && std::any_of(load.entries.begin(), load.entries.end(), [this](const tal::fs::Entry& one) { return !trash_->held_at(one.where); });

    return load.fit(folder_) && !encloses(folder_);
}

// Entries dropped on the card on the strip go into its folder.
void FolderCard::receive(const tal::Carried& load, tal::Spot screen, tal::Mods mods) {
    if (const auto* entries = dynamic_cast<const EntriesCarried*>(&load)) deliver(*entries, folder_, screen, mods);
}

// Tells that `load` was dropped into `into` (`Delivered`), to be copied or moved there, or, dropped
// with Alt held, linked.
void FolderCard::deliver(const EntriesCarried& load, tal::Path into, tal::Spot screen, tal::Mods mods) {
    Delivered made{load, std::move(into), screen, mods.alt};

    tell(made);
}

// The folder that entries dropped on `row` go into: where a folder or a link to one leads
// (`reached`), so the folder above for ".."; none for ".." on a root, which leads to this
// computer, for another row, a row past the end, this computer, the trash or an archive of a
// format that is not written.
std::optional<tal::Path> FolderCard::destination(std::size_t row) const {
    if (!changeable() || row >= rows_->rows()) return std::nullopt;

    const Rows::Row& one = rows_->at(row);

    if (one.up && one.entry.where.empty()) return std::nullopt;

    return keep_folder_cards(one.entry) ? std::optional<tal::Path>{reached(one.entry)} : std::nullopt;
}

// The cursor to the first name, from the cursor on and round the end, that starts with `start`
// (case aside); the way up is passed over.
void FolderCard::search(std::string_view start) {
    const std::size_t many = rows_->rows();
    const std::string wanted = tal::text::folded(start);

    for (std::size_t step = 0; step < many; ++step) {
        const std::size_t row = (std::min(cursor_, many - 1) + step) % many;

        if (rows_->at(row).up) continue;

        const Rows::Row& one = rows_->at(row);
        const std::string shown = one.binned ? std::string{one.binned->trashed.from.name()} : rows_->named(row);

        if (tal::text::folded(shown).rfind(wanted, 0) == 0) {
            set_cursor(row);

            return;
        }
    }
}

// Begins reading `to`, giving up any read under way, and tells `Restated`. The history moves as
// `way` says (by `steps` for a travel) once the read succeeds; `keep` keeps the cursor and marks by
// name.
void FolderCard::start_reading(tal::Path to, std::optional<std::string> cursor, Way way, bool keep, std::ptrdiff_t steps) {
    if (naming_ && !to.same(folder_)) abandon();

    if (!to.same(folder_)) {
        weighs_.cancel();
        queued_.clear();
    }

    ++generation_;
    reads_.cancel();
    recalls_.cancel();
    shelf_.leave();
    reach_->leave();
    leaving_ = Visit{shown_folder(), cursor_name()};
    wanted_ = to;
    wanted_cursor_ = cursor;
    reading_ = true;
    reread_ = false;
    restating_.clear();
    listing_more_ = false;
    tell_restated();

    if (recall_ != nullptr && recall_->kept() && !to.empty() && to != trash_place()) {
        recall_tried_ = generation_;
        recalls_.run(show_recalled(to, generation_, cursor));
    }

    reads_.run(read(std::move(to), generation_, std::move(cursor), way, keep, steps));
}

// What the memory keeps of `to` shown in place of what is shown, when `to` has not been read 150 ms
// after its read began (`generation`) and the memory has it: the entries as they were, the cursor
// on `cursor` or where it was then, nothing to mark or act on (`recalled`), till the read ends.
tal::Task<void> FolderCard::show_recalled(tal::Path to, std::uint64_t generation, std::optional<std::string> cursor) {
    constexpr std::chrono::milliseconds patience{150};
    const auto began = std::chrono::steady_clock::now();

    tal::Task<std::optional<Recalled>> reading = recall_->recalled(to);
    std::optional<Recalled> found = co_await std::move(reading);
    const auto spent = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began);

    if (spent < patience) co_await tal::after(patience - spent);

    if (generation != generation_ || !reading_ || !found || found->entries.empty() || naming_) co_return;

    std::optional<std::string> before = recalled_ ? recalled_->before_cursor : cursor_name();

    recalled_ = Recalling{to, std::move(found->entries), found->taken, std::move(before)};
    marks_.clear();
    show(listed(), cursor ? cursor : found->cursor, false);
    tell_restated();

    if (!to.same(folder_)) tell_retitled();
}

// Keeps what `folder` holds in the memory when it lies on the network and is still the folder shown
// (`generation`), with the name under the cursor and the time; nothing for a folder of this
// computer, which reads at once.
tal::Task<void> FolderCard::remember_folder(tal::Path folder, std::uint64_t generation) {
    bool remote = false;

    try {
        tal::Task<tal::fs::Volume> asking = files_->volume(folder);

        remote = (co_await std::move(asking)).remote;
    } catch (const tal::Trouble&) {
    }

    if (!remote || generation != generation_ || recall_ == nullptr) co_return;

    tal::Task<void> keeping = recall_->remember(folder, Recalled{entries_, std::chrono::system_clock::now(), cursor_name()});

    co_await std::move(keeping);
}

// Reads `to` (the volumes and the places of the network, for this computer, an empty path; what the
// system's trash holds, as it was read last, for `trash_place`; what the trash of a library holds
// with its ledger and its days, `held_aside`) and shows it, unless another read began meanwhile
// (`generation`); a read that fails leaves the card as it was, with the trouble, but one that fails
// as the network does not answer (`broken`) shows `to` unavailable, empty and unwatched
// (`Reaching::Stage::offline`) until a read of it goes. Once the first entries are shown, the entry
// of `to` itself is looked up (`subject` on ".."), and `Situated` told when it is of another folder
// than before; a read of the same folder only brings it up to date.
tal::Task<void> FolderCard::read(tal::Path to, std::uint64_t generation, std::optional<std::string> cursor, Way way, bool keep, std::ptrdiff_t steps) {
    std::vector<tal::fs::Entry> entries;
    std::vector<tal::fs::Volume> volumes;
    std::vector<tal::fs::Connection> connections;
    std::vector<tal::fs::Binned> binned;
    std::optional<tal::archive::Archive> archive;
    tal::fs::Listing listing;
    std::string failed;
    tal::Kind kind = tal::Kind::other;
    const bool real = !to.empty() && to != trash_place();
    const std::optional<tal::Path> owner = library_of_trash(to);
    int days = 0;

    std::vector<Place> known;

    try {
        if (to.empty()) {
            volumes = co_await files_->volumes();

            if (listing_.system_folders) known = co_await known_read();
        } else if (!real) {
            if (trash_ != nullptr) {
                tal::Task<void> waiting = trash_->wait_known();

                co_await std::move(waiting);
                binned = trash_->held();
            }

            for (const tal::fs::Binned& one : binned) entries.push_back(one.entry);
        } else if (owner) {
            tal::Task<std::vector<tal::fs::Binned>> holding = held_aside(files_, *owner);

            binned = co_await std::move(holding);

            tal::Task<Shelf> shelving = shelf_at(files_, *owner);

            days = (co_await std::move(shelving)).library.trash_days;

            for (const tal::fs::Binned& one : binned) entries.push_back(one.entry);
        } else {
            listing = files_->listing(to);
            entries = co_await listing.next();

            if (archive_named(to) || within_archive(to)) archive = co_await archive_of(files_, to);
        }
    } catch (const tal::Trouble& one) {
        failed = one.what();
        kind = one.kind();
    }

    if (to.empty() && failed.empty()) {
        try {
            connections = co_await files_->connections();
        } catch (const tal::Trouble&) {
        }
    }

    if (generation != generation_) co_return;

    reading_ = false;

    const bool offline = !failed.empty() && kind == tal::Kind::broken && !to.empty();

    if (!failed.empty() && !offline) {
        if (kind == tal::Kind::missing && visits_ != nullptr) visits_->forget(to);

        const std::optional<tal::Path> locked = kind == tal::Kind::denied && real ? archive_along(to) : std::nullopt;

        drop_recall();

        if (locked && decryptable(*locked)) {
            PasswordAsked asked{files_, *locked};

            tell_restated();
            tell(asked);
            asides_.run(enter_unlocked(asked.key, *locked, std::move(to)));

            co_return;
        }

        trouble_ = said::folder::unreadable(to.text(), locked ? said::archive::undecryptable() : failed);
        tell_restated();

        co_return;
    }

    // Past the memory shown, the cursor stays on the name it is on now and the folder left is the
    // one shown when the read began.
    recalls_.cancel();

    const bool from_memory = recalled_.has_value();

    if (from_memory) {
        if (const std::optional<std::string> under = cursor_name(); under && !offline) cursor = under;

        recalled_.reset();
    }

    trouble_.clear();

    const bool was_offline = reaching().stage == Reaching::Stage::offline;

    reach_->set_reaching(offline ? Reaching{Reaching::Stage::offline, to.text(), {}, kind, failed} : Reaching{});
    places_.clear();

    if (to.empty()) list_places(connections);

    const bool moved_away = !to.same(folder_);
    const std::optional<tal::fs::Entry> was = from_memory ? std::nullopt : current();

    if (moved_away && !offline && visits_ != nullptr && listing_.frequent && real && !to.root()) visits_->visit(to, std::chrono::system_clock::now());

    if (to.empty()) known_ = std::move(known);

    const Visit left = from_memory ? leaving_ : Visit{folder_, was ? std::optional<std::string>{std::string{was->where.name()}} : std::nullopt};

    keep_history(way, moved_away, left, steps);

    const bool unwatched = watching_ == 0 || moved_away || was_offline;

    if (moved_away) {
        filter_ = Filter{{}, filter_.how()};
        stop_delving();
    }

    if (moved_away || fresh_) {
        const std::optional<Sorting> kept = habits_ != nullptr ? habits_->sorting(to) : std::nullopt;
        const bool binned_order = sorting_.by == Order::origin || sorting_.by == Order::thrown;

        // The trash shows the newest first unless an order was chosen for it; its orders mean
        // nothing elsewhere.
        if (kept) sorting_ = *kept;
        else if ((!real || owner) && !to.empty()) sorting_ = Sorting{Order::thrown, true};
        else if (binned_order) sorting_ = usual_;
    }

    fresh_ = false;
    folder_ = to;
    entries_ = std::move(entries);
    binned_ = std::move(binned);
    aged_days_ = days;
    archive_ = std::move(archive);

    // The key to the archive shown is held while the card stays in it, and let go once it leaves.
    if (!archive_) {
        key_ = tal::fs::Archives::Key{};
        key_place_ = tal::Path{};
    } else if (!key_place_.same(archive_->where())) {
        key_ = archive_key(files_, archive_->where());
        key_place_ = archive_->where();
    }

    binned_at_.clear();

    for (std::size_t at = 0; at < binned_.size(); ++at) binned_at_.emplace(compared(binned_[at].trashed.kept), at);

    if (moved_away) here_.reset();

    volumes_ = std::move(volumes);

    if (moved_away || !real || offline) {
        room_.reset();
        volume_.reset();
    }

    show(listed(), std::move(cursor), keep);
    tell_restated();

    if (moved_away) tell_retitled();

    // Sending by the line of the card: shown the target, the card follows it, the target following
    // the card; back home, the marks come back; gone elsewhere, the sending ends.
    if (returning_) come_home();
    else if (moved_away && sending_ && sending_->viewing) send_to(folder_.text());
    else if (moved_away && sending_) end_sending();

    if (moved_away) {
        end_renaming();
        coming_marks_.clear();
    } else if (renaming_) {
        rename_anew();
    }

    rooms_.cancel();

    if (real && !offline) rooms_.run(read_room(to, generation));

    if (real && !offline) {
        tal::Task<void> situating = situate(to, generation);

        co_await std::move(situating);

        if (generation != generation_) co_return;
    }

    if (!entries_.empty() && listing.held()) {
        listing_more_ = true;
        tell_restated();

        const bool whole = co_await list_rest(listing, generation);

        if (generation != generation_) co_return;

        listing_more_ = false;
        tell_restated();

        if (!whole) co_return;
    }

    keep_watch(unwatched, offline, generation);
    read_again_later();
}

// What the watch heard while the folder was read: a change of what stands reads it once more, and
// otherwise the entries whose content changed are looked at again (`restate_entries`).
void FolderCard::read_again_later() {
    if (std::exchange(reread_, false)) {
        refresh();

        return;
    }

    if (!restating_.empty() && watching_ != 0) watches_.run(restate_entries(std::exchange(restating_, {}), watching_));
}

// The places of the network shown on this computer, under their heading, of the connections
// `connections` and the places kept, "Add a place" last.
void FolderCard::list_places(const std::vector<tal::fs::Connection>& connections) {
    places_.push_back(Place{Place::Kind::heading, said::folder::network()});

    for (Place& one : networked(connections, reach_->places().get())) places_.push_back(std::move(one));

    places_.push_back(Place{Place::Kind::adding, said::folder::place_add()});
}

// Keeps the folder left, `left`, in the history as the card went (`way`): going elsewhere it goes
// behind, the folders ahead forgotten; travelling `steps` through the history (back when below 0)
// it goes to the other side with the folders passed on the way.
void FolderCard::keep_history(Way way, bool moved_away, Visit left, std::ptrdiff_t steps) {
    switch (way) {
        case Way::go:
            if (moved_away) {
                back_.push_back(std::move(left));
                forward_.clear();
            }

            break;
        case Way::travel: {
            std::vector<Visit>& from = steps < 0 ? back_ : forward_;
            std::vector<Visit>& onto = steps < 0 ? forward_ : back_;

            onto.push_back(std::move(left));

            for (std::ptrdiff_t one = 1; one < (steps < 0 ? -steps : steps); ++one) {
                onto.push_back(from.back());
                from.pop_back();
            }

            from.pop_back();
            break;
        }
        case Way::stay: break;
    }
}

// Looks up the entry of the folder `to` shown (`subject` on ".."), unless another read began
// meanwhile (`generation`), and tells `Situated` when it is of another folder than before.
tal::Task<void> FolderCard::situate(tal::Path to, std::uint64_t generation) {
    std::optional<tal::fs::Entry> here;

    try {
        here = co_await files_->look(to);
    } catch (const tal::Trouble&) {
    }

    if (generation != generation_) co_return;

    const bool other = here && (!here_ || !here_->where.same(here->where));

    here_ = std::move(here);

    if (other) {
        Situated made;

        tell(made);
    }
}

// Once the folder is read (`generation`): a folder `unwatched` till now is watched (not this
// computer nor the system's trash, which follows `SystemTrash`, not when `offline`; the trash of a
// library is), the shelf follows it (not in a trash),
// and what it holds is remembered for the next start when the memory keeps folders.
void FolderCard::keep_watch(bool unwatched, bool offline, std::uint64_t generation) {
    if (unwatched) {
        ++watching_;
        watches_.cancel();
    }

    if (unwatched && (in_folder() || in_archive() || in_library_trash()) && !offline) watches_.run(watch(folder_, watching_));

    if (!offline && !in_trash() && !in_archive()) shelf_.shelve(folder_);

    if (!offline && in_folder() && recall_ != nullptr && recall_->kept()) {
        remembers_.cancel();
        remembers_.run(remember_folder(folder_, generation));
    }
}

// Reads the rest of the folder from `listing` after its first portion, the entries shown as they
// come, at most every `showing` and at the end; says whether it was read to the end. A listing
// broken off shows why, the entries that came staying shown (a list known to be short). Nothing
// once another read began (`generation`).
tal::Task<bool> FolderCard::list_rest(tal::fs::Listing listing, std::uint64_t generation) {
    constexpr std::chrono::milliseconds showing{200};
    auto shown_at = std::chrono::steady_clock::now();
    bool waiting = false;

    while (true) {
        std::vector<tal::fs::Entry> portion;
        std::string broke;

        try {
            portion = co_await listing.next();
        } catch (const tal::Trouble& one) {
            broke = one.what();
        }

        if (generation != generation_) co_return false;

        if (!broke.empty() || portion.empty()) {
            if (waiting) show(listed(), std::nullopt, true);

            if (!broke.empty()) trouble_ = said::folder::unreadable(folder_.text(), broke);

            co_return broke.empty();
        }

        entries_.insert(entries_.end(), std::make_move_iterator(portion.begin()), std::make_move_iterator(portion.end()));
        waiting = true;

        if (std::chrono::steady_clock::now() - shown_at < showing) continue;

        show(listed(), std::nullopt, true);
        tell_restated();
        shown_at = std::chrono::steady_clock::now();
        waiting = false;
    }
}

// What the trash tells of `one`, an entry of the trash shown; none for any other.
const tal::fs::Binned* FolderCard::binned_of(const tal::fs::Entry& one) const {
    if (binned_.empty()) return nullptr;

    const auto found = binned_at_.find(compared(one.where));

    return found == binned_at_.end() ? nullptr : &binned_[found->second];
}

// The entries of the trash marked, as the trash tells of them; the one under the cursor when none
// is marked. None outside the trash.
std::vector<tal::fs::Binned> FolderCard::binned_marked() const {
    std::vector<tal::fs::Binned> made;

    for (const std::size_t row : marks_)
        if (row < rows_->rows() && rows_->at(row).binned) made.push_back(*rows_->at(row).binned);

    if (made.empty() && rows_->rows() != 0) {
        const Rows::Row& under = rows_->at(std::min(cursor_, rows_->rows() - 1));

        if (under.binned) made.push_back(*under.binned);
    }

    return made;
}

// Whether the folder shown is the trash of a library (`library_trash`).
bool FolderCard::in_library_trash() const { return library_of_trash(folder_).has_value(); }

// How many entries of the trash of a library shown lie there past its days (`past_days`); none
// elsewhere.
std::size_t FolderCard::aged_count() const {
    if (!in_library_trash()) return 0;

    return static_cast<std::size_t>(std::count_if(binned_.begin(), binned_.end(), [this](const tal::fs::Binned& one) { return past_days(one, aged_days_); }));
}

// How much the trash shown holds, all its entries together; nothing outside the trash.
std::uint64_t FolderCard::binned_size() const {
    std::uint64_t made = 0;

    for (const tal::fs::Binned& one : binned_) made += one.entry.size;

    return made;
}

// "Restore": the entries of the trash marked (or the one under the cursor) asked to be given back
// where they were (`RestoreAsked`); nothing outside the trash or with none.
void FolderCard::restore_chosen() {
    std::vector<tal::fs::Binned> chosen = binned_marked();

    if (chosen.empty()) return;

    RestoreAsked asked{files_, std::move(chosen)};

    tell(asked);
}

// In an archive, the marked entries (or the one under the cursor, or all when the cursor is on
// "..") asked to be unpacked somewhere (`UnpackAsked`).
void FolderCard::ask_unpacking() {
    if (!in_archive()) return;

    std::vector<tal::fs::Entry> chosen = marked();

    if (chosen.empty()) {
        if (const std::optional<tal::fs::Entry> under = current(); under && !under->where.empty() && !(cursor_ < rows_->rows() && rows_->at(cursor_).up)) chosen.push_back(*under);
    }

    if (chosen.empty()) {
        for (std::size_t row = 0; row < rows_->rows(); ++row)
            if (!rows_->at(row).up && !rows_->at(row).place) chosen.push_back(rows_->at(row).entry);
    }

    if (chosen.empty()) return;

    UnpackAsked asked{files_, std::move(chosen)};

    tell(asked);
}

// The member of the archive shown that `one` is, or none (outside an archive, or for an entry it
// does not hold).
const tal::archive::Member* FolderCard::member_of(const tal::fs::Entry& one) const {
    if (!archive_) return nullptr;

    const std::optional<std::size_t> found = archive_->found(inner_of(*archive_, one.where));

    return found ? &archive_->members()[*found] : nullptr;
}

// The members of the archive shown under the folder shown, its folders' with all they hold.
std::vector<const tal::archive::Member*> FolderCard::members_below() const {
    std::vector<const tal::archive::Member*> made;

    if (!archive_) return made;

    const tal::Path inner = inner_of(*archive_, folder_);
    const std::string head = inner.empty() ? std::string{} : std::string{inner.stored()} + "/";

    for (const tal::archive::Member& one : archive_->members())
        if (one.name.stored().starts_with(head)) made.push_back(&one);

    return made;
}

// What the folder of the archive shown holds unpacked, its folders with all they hold.
std::uint64_t FolderCard::unpacked_size() const {
    std::uint64_t made = 0;

    for (const tal::archive::Member* one : members_below()) made += one->size;

    return made;
}

// What the folder of the archive shown takes packed, when the archive tells it of every file (0
// otherwise).
std::uint64_t FolderCard::packed_size() const {
    std::uint64_t made = 0;

    for (const tal::archive::Member* one : members_below()) {
        if (one->type == tal::fs::Type::file && one->size > 0 && one->packed == 0) return 0;

        made += one->packed;
    }

    return made;
}

// How many members of the folder of the archive shown cannot be unpacked, its folders with all
// they hold.
std::size_t FolderCard::refused_count() const {
    const std::vector<const tal::archive::Member*> below = members_below();

    return static_cast<std::size_t>(std::count_if(below.begin(), below.end(), [](const tal::archive::Member* one) { return one->refusal != tal::archive::Refusal::none; }));
}

// The archive `one`, which lies in an archive, unpacked into twa's folder aside and opened there as
// a folder; one locked by a password the readers can take asks for it first (`PasswordAsked`), and
// one that cannot be unpacked says why in the card.
tal::Task<void> FolderCard::enter_aside(tal::Path one) {
    std::string failed;
    tal::Path unpacked;

    try {
        const std::optional<tal::archive::Archive> archive = co_await archive_of(files_, one);
        const std::optional<std::size_t> at = archive ? archive->found(inner_of(*archive, one)) : std::nullopt;

        if (at && archive->members()[*at].refusal == tal::archive::Refusal::encrypted && decryptable(archive->where())) {
            PasswordAsked asked{files_, archive->where()};

            tell(asked);

            tal::Task<bool> unlocking = keep_key(asked.key, archive->where());

            if (co_await std::move(unlocking)) asides_.run(enter_aside(one));

            co_return;
        }

        unpacked = co_await unpacked_aside(files_, one);
    } catch (const tal::Trouble& why) {
        failed = why.what();
    }

    if (!failed.empty()) {
        trouble_ = said::folder::unreadable(one.text(), failed);
        tell_restated();

        co_return;
    }

    go(unpacked);
}

// Waits for the key of `archive` asked for (`PasswordAsked`), which the card holds while it stays
// in the archive; whether one came.
tal::Task<bool> FolderCard::keep_key(tal::Pending<std::optional<tal::fs::Archives::Key>> given, tal::Path archive) {
    tal::Task<std::optional<tal::fs::Archives::Key>> answered = given.task();
    std::optional<tal::fs::Archives::Key> key = co_await std::move(answered);

    if (!key) co_return false;

    key_ = std::move(*key);
    key_place_ = std::move(archive);

    co_return true;
}

// Enters `to` once the key of `archive`, which holds it, comes (`keep_key`).
tal::Task<void> FolderCard::enter_unlocked(tal::Pending<std::optional<tal::fs::Archives::Key>> given, tal::Path archive, tal::Path to) {
    tal::Task<bool> unlocking = keep_key(std::move(given), std::move(archive));

    if (co_await std::move(unlocking)) go(std::move(to));
}

// The archive `archive`, which this card shows, unlocked elsewhere by `key`: the card holds the key
// while it stays there and reads the folder again, its members no longer refused.
void FolderCard::hold_key(tal::fs::Archives::Key key, tal::Path archive) {
    if (!archive_ || !archive_->where().same(archive)) return;

    key_ = std::move(key);
    key_place_ = std::move(archive);
    refresh(cursor_name());
}

// "Empty the trash" asked for (`TrashEmptyAsked`), in the trash; in the trash of a library, with
// what it holds.
void FolderCard::ask_emptying() {
    if (!in_trash()) return;

    TrashEmptyAsked asked = in_library_trash() ? TrashEmptyAsked{files_, binned_} : TrashEmptyAsked{files_};

    tell(asked);
}

// The system's trash read anew: shown again in the trash, the cursor and the marks kept by name
// (unless a read goes on, which shows it anyway); this computer shows how much it holds now.
void FolderCard::take_trash() {
    if (reading_) return;

    if (in_system_trash()) refresh();
    else if (computer()) show(listed(), std::nullopt, true);
}

// "Erase for good": what lay in the library's trash past its days goes for good.
void FolderCard::erase_aged() { shelf_.erase_aged(); }

// "Later": the card no longer says what lies in the library's trash, and no card asks again of
// this library until twa starts anew.
void FolderCard::spare_aged() { shelf_.spare_aged(); }

// The libraries whose trash no card asks about any more in this run, `roots`, shared with the other
// cards.
void FolderCard::spare(std::shared_ptr<std::set<std::string>> roots) { shelf_.spare(std::move(roots)); }

// The libraries whose log of a coming in or a tidying an operation of the queue holds now, `roots`,
// shared with the other cards (`FolderShelf::hold`).
void FolderCard::hold(std::shared_ptr<const std::set<std::string>> roots) { shelf_.hold(std::move(roots)); }

// "Finish": asks the queue to carry out the rest of the tidying or the coming in that stopped
// (`FinishAsked`).
void FolderCard::resume() { shelf_.resume(); }

// "Undo": asks the queue to take back what the tidying or the coming in that stopped did
// (`FinishAsked`).
void FolderCard::take_back() { shelf_.take_back(); }

// "Later": the card no longer says that the tidying stopped; it stays in the library for later.
void FolderCard::postpone() { shelf_.postpone(); }

// Whether the folder shown is in a library of music.
bool FolderCard::music() const { return recognition() != nullptr && recognition()->library().holding == Holding::music; }

// Whether the folder shown is in a library of books.
bool FolderCard::books() const { return recognition() != nullptr && of_books(recognition()->library().holding); }

// Whether the folder shown is in a library of comics.
bool FolderCard::comics() const { return recognition() != nullptr && recognition()->library().holding == Holding::comics; }

// What the weights tell (`Reweighed`) shows in the rows and in the foot.
void FolderCard::hear_weights() {
    weights_heard_ = weights_->on<Reweighed>([this](Reweighed&) {
        reweigh_rows();
        tell_restated();
    });
}

// Weighs `folders` one after another; the rows show each weight as it comes, and sorted by size
// take their order at the end.
tal::Task<void> FolderCard::weigh_each(std::vector<tal::Path> folders) {
    for (const tal::Path& one : folders) {
        tal::Task<std::uint64_t> weighing = weights_->weigh(files_, one);

        (void)co_await std::move(weighing);
        queued_.erase(compared(one));
        reweigh_rows();
        tell_restated();
    }

    if (sorting_.by == Order::size && !folders.empty()) {
        show(listed(), std::nullopt, true);
        tell_restated();
    }
}

// Every row of a folder shows what it holds as it is known now (`weight`).
void FolderCard::reweigh_rows() {
    for (std::size_t row = 0; row < rows_->rows(); ++row) {
        const Rows::Row& one = rows_->at(row);

        if (!one.up && !one.volume && !one.place && !one.pending) rows_->reweigh(row, weight(one.entry));
    }
}

// Hears the parts of the card: the library of the folder shown (`FolderShelf`) has its rows shown
// anew, told changed or the folder read again (`Reshelved`), and the share reached
// (`FolderReach`) has the card go into it (`Reached`); what either tells of itself (`Restated`,
// `FinishAsked`, `LoginAnswered`) the card tells on, and a login wanted as `LoginAsked`.
void FolderCard::hear_parts() {
    parts_.add(shelf_.on<Reshelved>([this](Reshelved& one) {
        switch (one.what) {
            case Reshelved::What::rows: show(listed(), std::nullopt, true); break;
            case Reshelved::What::retold:
                if (shelf_order(sorting_.by) || (recognition() != nullptr && recognition()->library().holding == Holding::comics && !recognition()->running())) show(listed(), std::nullopt, true);
                else rows_->tell_all_changed();

                break;
            case Reshelved::What::folder: refresh(); break;
        }
    }));
    parts_.add(shelf_.on<Restated>([this](Restated& one) { tell(one); }));
    parts_.add(shelf_.on<FinishAsked>([this](FinishAsked& one) { tell(one); }));
    parts_.add(reach_->on<ReachBegun>([this](ReachBegun&) {
        ++generation_;
        reads_.cancel();
        shelf_.leave();
        reading_ = false;
        drop_recall();
    }));
    parts_.add(reach_->on<Restated>([this](Restated& one) { tell(one); }));
    parts_.add(reach_->on<LoginAnswered>([this](LoginAnswered& one) { tell(one); }));
    parts_.add(reach_->on<LoginWanted>([this](LoginWanted& one) {
        LoginAsked asked{reach_, weak_from_this(), one.share, one.system};

        tell(asked);
    }));
    parts_.add(reach_->on<Reached>([this](Reached& one) { start_reading(one.path, std::nullopt, Way::go, false); }));
}

// Watches `folder` (in the background: on a share that takes long) while it is the one watched
// (`generation`); a folder that cannot be watched is not. What changes in what twa keeps in the
// folder (`den`) is passed over, but not its coming or going. A change of the content of its
// entries alone (a file growing as it is copied in) looks at those entries again
// (`restate_entries`), the folder not read and its library not recognized anew; an entry made,
// taken away or renamed reads the folder again. Every such change takes away what was weighed of
// the entry and of the folders it lies in (`Weights::forget`). What comes while the folder is read
// waits for the end of the read (`read_again_later`). In an archive, any change of the archive's
// file reads it again.
tal::Task<void> FolderCard::watch(tal::Path folder, std::uint64_t generation) {
    tal::fs::Watch watch;

    try {
        tal::Task<tal::fs::Watch> watching = files_->watch(folder);

        watch = co_await std::move(watching);
    } catch (const tal::Trouble&) {
        co_return;
    }

    if (!watch.held() || generation != watching_) co_return;

    while (true) {
        const std::vector<tal::fs::Change> changes = co_await watch.next();

        if (generation != watching_ || changes.empty()) co_return;

        // An archive is watched through the folder it lies in: any change of its file reads it
        // again, the cursor on the name a change of it waits for (`expect`) when there is one.
        if (archive_) {
            const tal::Path file = archive_->where();

            if (std::any_of(changes.begin(), changes.end(), [&file](const tal::fs::Change& one) { return one.where.same(file) || one.was.same(file); })) {
                if (reading_) reread_ = true;
                else refresh(std::exchange(expected_, std::nullopt));
            }

            continue;
        }

        const tal::Path own = folder / den;
        std::vector<tal::Path> touched;
        bool standing = false;

        const auto inside = [&own](const tal::Path& one) { return one.empty() || (one.within(own) && !one.same(own)); };

        for (const tal::fs::Change& one : changes) {
            const bool content = one.kind == tal::fs::Change::Kind::modified;

            if ((inside(one.where) && inside(one.was)) || (content && (one.where.same(folder) || one.where.same(own)))) continue;

            weights_->forget(one.where);
            weights_->forget(one.was);

            if (one.kind == tal::fs::Change::Kind::modified && one.where.parent().same(folder)) touched.push_back(one.where);
            else standing = true;
        }

        if (reading_) {
            reread_ = reread_ || standing;
            restating_.insert(restating_.end(), touched.begin(), touched.end());
        } else if (standing) {
            refresh();
        } else if (!touched.empty()) {
            co_await restate_entries(std::move(touched), generation);
        }
    }
}

// The entries `touched` of the folder watched (`generation`), whose content changed, looked at
// again: each takes its place in the card's entries and its row as it stands now (its size, its
// days). One gone is passed over: its going is heard as such.
tal::Task<void> FolderCard::restate_entries(std::vector<tal::Path> touched, std::uint64_t generation) {
    for (const tal::Path& one : touched) {
        std::optional<tal::fs::Entry> now;

        try {
            now = co_await files_->look(one);
        } catch (const tal::Trouble&) {
        }

        if (generation != watching_ || reading_) co_return;

        if (!now) continue;

        for (tal::fs::Entry& kept : entries_)
            if (kept.where.same(one)) kept = *now;

        (void)rows_->restate(*now);
    }
}

// `entries` in the order of the card: folders first (as the options say), then files, each by the
// order's key and then by name, as people sort names (case aside, numbers by value); by what the
// recognition of a library gives (`shelf_text`, `shown_key`), by the day of birth or, for folders,
// by what they hold once weighed (`weight`), those without one last either way. In the trash an
// entry goes by the name it had, and may go by where it was or when it was thrown away; what a
// search in depth found may go by the folder it lies in.
std::vector<tal::fs::Entry> FolderCard::in_order(std::vector<tal::fs::Entry> entries) const {
    const tal::text::Collation collation;
    const Sorting how = sorting_;
    const bool folders_first = listing_.folders_first;
    const Recognition* known = shelf_order(how.by) ? recognition() : nullptr;
    const bool found_deep = delve_.has_value();

    std::vector<std::pair<std::string, std::size_t>> keyed;
    std::vector<std::string> shelved;
    std::vector<const tal::fs::Binned*> binned(entries.size(), nullptr);
    std::vector<std::optional<std::uint64_t>> weighed(entries.size());

    keyed.reserve(entries.size());

    for (std::size_t index = 0; index < entries.size(); ++index) {
        binned[index] = binned_of(entries[index]);

        if (how.by == Order::size) weighed[index] = weight(entries[index]).value_or(std::nullopt);

        keyed.emplace_back(collation.key(binned[index] != nullptr ? binned[index]->trashed.from.name() : entries[index].where.name()), index);
    }

    if (known != nullptr) {
        shelved.reserve(entries.size());

        for (const tal::fs::Entry& one : entries) {
            const Recognized* got = known->of(one.where.name());

            shelved.push_back(got != nullptr && !got->name.title.empty() ? shown_key(shelf_text(*got, known->library().holding, how.by), collation) : std::string{});
        }
    }

    std::stable_sort(keyed.begin(), keyed.end(), [&](const std::pair<std::string, std::size_t>& left, const std::pair<std::string, std::size_t>& right) {
        const tal::fs::Entry& one = entries[left.second];
        const tal::fs::Entry& two = entries[right.second];
        const bool first = keep_folder_cards(one);
        const bool second = keep_folder_cards(two);

        if (first != second && folders_first) return first;

        if (how.by == Order::created && one.created.has_value() != two.created.has_value()) return one.created.has_value();

        if (how.by == Order::size && first && second && weighed[left.second].has_value() != weighed[right.second].has_value()) return weighed[left.second].has_value();

        if (known != nullptr && shelved[left.second].empty() != shelved[right.second].empty()) return shelved[right.second].empty();

        std::strong_ordering order = std::strong_ordering::equal;

        if (how.by == Order::size && !first && !second) order = one.size <=> two.size;
        else if (how.by == Order::size && first && second && weighed[left.second]) order = *weighed[left.second] <=> *weighed[right.second];
        else if (how.by == Order::size && first != second) order = first ? std::strong_ordering::less : std::strong_ordering::greater;
        else if (how.by == Order::modified) order = one.modified <=> two.modified;
        else if (how.by == Order::created && one.created && two.created) order = *one.created <=> *two.created;
        else if (how.by == Order::thrown && binned[left.second] != nullptr && binned[right.second] != nullptr) order = binned[left.second]->thrown <=> binned[right.second]->thrown;
        else if (how.by == Order::origin && binned[left.second] != nullptr && binned[right.second] != nullptr)
            order = collation.key(binned[left.second]->trashed.from.parent().text()) <=> collation.key(binned[right.second]->trashed.from.parent().text());
        else if (how.by == Order::origin && found_deep) order = collation.key(one.where.parent().text()) <=> collation.key(two.where.parent().text());
        else if (known != nullptr) order = shelved[left.second] <=> shelved[right.second];

        if (order == std::strong_ordering::equal) order = left.first <=> right.first;

        return how.down ? order > 0 : order < 0;
    });

    std::vector<tal::fs::Entry> made;

    made.reserve(entries.size());

    for (const auto& [key, index] : keyed) made.push_back(std::move(entries[index]));

    return made;
}

// Lays the rows of the card over `entries`, in their order: on this computer its places
// (`computed`), its volumes in the system's order and the places of the network; elsewhere the way
// up; then the entries the filter and the shelf admit, those of the trash with what it tells of
// them (where they were, `origin_said`; in the trash of a library, whether they lie there past its
// days, `past_days`; found by a search, the folder each lies in under the card's and the line its
// content was found in).
void FolderCard::lay_rows(std::vector<tal::fs::Entry> entries) {
    std::vector<Rows::Row> made;
    const std::optional<tal::Path> owner = library_of_trash(folder_);

    if (comparison_ != nullptr) {
        lay_differences();

        return;
    }

    for (Place& one : computed()) {
        tal::fs::Entry entry;

        if (one.kind != Place::Kind::heading) {
            entry.where = one.where;
            entry.type = tal::fs::Type::folder;
        }

        made.push_back(Rows::Row{.entry = std::move(entry), .place = std::move(one)});
    }

    for (const tal::fs::Volume& one : volumes_) {
        tal::fs::Entry place;

        place.where = one.where;
        place.type = tal::fs::Type::folder;
        made.push_back(Rows::Row{.entry = std::move(place), .volume = one});
    }

    for (const Place& one : places_) made.push_back(Rows::Row{.entry = {}, .place = one});

    if (!computer()) {
        const bool topmost = folder_.root() || folder_.parent().empty() || folder_.parent().same(folder_);
        tal::fs::Entry up;

        up.where = topmost ? tal::Path{} : folder_.parent();
        up.type = tal::fs::Type::folder;
        made.push_back(Rows::Row{.entry = std::move(up), .up = true});
    }

    std::map<std::string, std::size_t> sent;

    if (sending_ && !sending_->viewing)
        for (std::size_t at = 0; at < sending_->entries.size() && at < outcomes_.size(); ++at) sent.emplace(compared(sending_->entries[at].where), at);

    if (renaming_)
        for (std::size_t at = 0; at < renaming_->entries.size() && at < outcomes_.size(); ++at) sent.emplace(compared(renaming_->entries[at].where), at);

    if (filter_.empty()) made.reserve(made.size() + entries.size());

    for (tal::fs::Entry& one : entries) {
        if (!seen(one) || !filter_.admits(one)) continue;

        const tal::fs::Binned* binned = binned_of(one);
        const tal::archive::Member* member = member_of(one);

        made.push_back(Rows::Row{.entry = std::move(one)});

        if (binned != nullptr) made.back().binned = *binned;

        if (member != nullptr) made.back().member = *member;

        made.back().weight = weight(made.back().entry);

        if (const Boxed<tal::fs::Binned>& held = made.back().binned) {
            made.back().origin = origin_said(*held, owner);
            made.back().aged = owner && past_days(*held, aged_days_);
        } else if (delve_) {
            if (!made.back().entry.where.parent().same(folder_)) made.back().origin = under(folder_, made.back().entry.where.parent());

            if (const auto hit = delve_->hits.find(made.back().entry.where.text()); hit != delve_->hits.end()) made.back().hit = hit->second;
        }

        if (sent.empty()) continue;

        if (const auto going = sent.find(compared(made.back().entry.where)); going != sent.end()) {
            Outcome outcome = outcomes_[going->second];

            if (narrow_ && !renaming_) outcome.said = outcome.brief;

            made.back().outcome = std::move(outcome);
        }
    }

    if (shows_gaps()) Rows::add_gaps(made, *recognition(), sorting_.down);

    settling_ = true;
    rows_->take_recognition(recognition() == nullptr ? nullptr : shelf_.shared());
    rows_->recall(recalled_.has_value());
    rows_->reset(std::move(made), filter_, columns(), listing_.bytes);
    settling_ = false;
}

// Whether the row `row` stands for comics a series misses (`Rows::add_gaps`): the cursor passes it
// by, and it counts for nothing.
bool FolderCard::gap(std::size_t row) const { return row < rows_->rows() && rows_->at(row).place && rows_->at(row).place->kind == Place::Kind::missing; }

// Whether the folder shown is one of a library of comics that shows what its series misses
// (`Rows::add_gaps`): once all in it is recognized, in the order of names or numbers, unless the
// rows are filtered, sent or renamed.
bool FolderCard::shows_gaps() const {
    if (recognition() == nullptr || recognition()->library().holding != Holding::comics || recognition()->running() || folder_.same(recognition()->root())) return false;

    return (sorting_.by == Order::name || sorting_.by == Order::series) && filter_.empty() && !delve_ && !sending_ && !renaming_;
}

// Lays the rows of the card over the differences of the folders compared, with what is alike in
// both when it shows (`Sending::alike`), in the order of their places.
void FolderCard::lay_differences() {
    const Differences& differing = comparison_->differences();
    const Differences& alike = comparison_->alike();
    Differences all = differing;
    std::vector<Rows::Row> made;

    if (sending_->alike) {
        all.resize(differing.size() + alike.size());
        std::merge(differing.begin(), differing.end(), alike.begin(), alike.end(), all.begin(), [](const std::shared_ptr<Difference>& one, const std::shared_ptr<Difference>& two) { return one->order < two->order; });
    }

    made.reserve(all.size());

    for (std::shared_ptr<Difference>& one : all) {
        Rows::Row row;

        row.entry = one->here ? *one->here : *one->there;
        row.difference = std::move(one);
        made.push_back(std::move(row));
    }

    settling_ = true;
    rows_->take_recognition(nullptr);
    rows_->recall(false);
    rows_->reset(std::move(made), Filter{}, columns(), listing_.bytes);
    settling_ = false;
}

// The row of the nearest of the names `below` the cursor that is still shown, else of the nearest
// of those `above` it; none when none is.
std::optional<std::size_t> FolderCard::row_near(const std::vector<std::string>& below, const std::vector<std::string>& above) const {
    std::unordered_map<std::string, std::size_t> rows;

    for (std::size_t one = 0; one < rows_->rows(); ++one) rows.try_emplace(rows_->named(one), one);

    for (const std::vector<std::string>* side : {&below, &above}) {
        const auto found = std::find_if(side->begin(), side->end(), [&rows](const std::string& name) { return rows.contains(name); });

        if (found != side->end()) return rows.at(*found);
    }

    return std::nullopt;
}

// Shows the entries of `entries` the filter admits in the order of the card (`in_order`,
// `lay_rows`). With `keep` the cursor and the marks stay on the names they were on, when they are
// still shown; a cursor whose entry went (deleted, moved away) goes to the nearest entry still
// shown that was below it, else to the nearest that was above it (`row_near`); else the cursor
// goes to `cursor` when it names an entry, or to the first row. With a filter, a cursor that would
// stand on ".." or on nothing goes to the first entry, when one is shown. The views hear
// `Remarked` and `Moved` once the rows are in. While a name is given on the spot the rows wait as
// they are, and these show when the naming ends (`end_naming`).
void FolderCard::show(std::vector<tal::fs::Entry> entries, std::optional<std::string> cursor, bool keep) {
    if (naming_) {
        stale_ = true;

        if (cursor) stale_cursor_ = std::move(cursor);

        return;
    }

    std::vector<std::string> marked_names;
    std::optional<std::string> at;
    std::vector<std::string> below;
    std::vector<std::string> above;

    if (keep) {
        for (const std::size_t row : marks_)
            if (markable(row)) marked_names.push_back(rows_->named(row));

        if (rows_->rows() != 0) {
            const std::size_t now = std::min(cursor_, rows_->rows() - 1);

            at = rows_->named(now);

            for (std::size_t row = now + 1; row < rows_->rows(); ++row)
                if (!gap(row)) below.push_back(rows_->named(row));

            for (std::size_t row = now; row > 0; --row)
                if (!gap(row - 1)) above.push_back(rows_->named(row - 1));
        }
    }

    if (cursor) at = cursor;

    lay_rows(comparison_ != nullptr ? std::vector<tal::fs::Entry>{} : in_order(std::move(entries)));
    marks_.clear();

    if (!marked_names.empty() || !coming_marks_.empty()) {
        std::unordered_map<std::string, std::size_t> places;

        for (std::size_t one = 0; one < rows_->rows(); ++one) places.try_emplace(rows_->named(one), one);

        const auto mark = [this, &places](const std::string& name) {
            const auto found = places.find(name);

            if (found != places.end()) marks_.insert(found->second);

            return found != places.end();
        };

        for (const std::string& name : marked_names) (void)mark(name);

        // The marks of entries renamed come back on their new names as these show.
        std::erase_if(coming_marks_, mark);
    }

    std::optional<std::size_t> row = at ? row_of(*at) : std::nullopt;

    if (!row) row = row_near(below, above);

    if (!row && computer() && rows_->rows() > 1) row = 1;

    if (!filter_.empty() && (!row || rows_->at(*row).up))
        for (std::size_t one = 0; one < rows_->rows(); ++one)
            if (!rows_->at(one).up) {
                row = one;

                break;
            }

    cursor_ = row.value_or(0);
    tell_remarked();
    tell_moved();
}

// Begins sending `one` by the line of the card (`Sending`): from the folder shown, which the card
// comes back to after showing the target, with the entries marked now; an entry of a trash goes by
// the name it had, and one of an archive says why it cannot be unpacked, when it cannot. The target
// is read at once (`send_to`). One begun before ends first, its line with it. Two folders are
// compared whole, the filter taken away.
void FolderCard::begin_sending(Sending one) {
    if (naming_) end_naming(true);

    end_sending();
    end_renaming();

    if (one.what == Sent::compare && !filter_.empty()) filter(Filter{{}, filter_.how()});

    one.home = folder_;
    one.home_cursor = cursor_name();
    one.viewing = false;

    if (in_trash() && one.names.empty())
        for (const tal::fs::Entry& entry : one.entries) {
            const tal::fs::Binned* held = binned_of(entry);

            one.names.emplace_back(held != nullptr ? std::string{held->trashed.from.name()} : std::string{entry.where.name()});
        }

    if (in_archive() && one.what == Sent::unpack)
        for (const tal::fs::Entry& entry : one.entries) {
            const tal::archive::Member* member = member_of(entry);

            one.refused.push_back(member != nullptr && member->refusal != tal::archive::Refusal::none ? refusal_said(member->refusal) : std::string{});
        }

    home_marks_.clear();

    for (const tal::fs::Entry& entry : marked()) home_marks_.emplace_back(entry.where.name());

    const std::string target = one.target;

    sending_ = std::move(one);
    send_to(target);
}

// Sends to `target` as given (typed, `typed`, after a pause, else at once; `aim`); an archive
// packed goes to that folder under the name it has.
void FolderCard::send_to(std::string target, bool typed) {
    if (!sending_) return;

    if (sending_->packing) sending_->packing = retyped(*sending_->packing, typed_into(*sending_->packing, tal::Path{target}, sending_->home));

    aim(std::move(target), typed);
}

// The archive packed called `typed`, a path in it leading to another folder, which is then read
// after a pause, and an ending of a format choosing that format.
void FolderCard::name_archive(std::string typed) {
    if (!sending_ || !sending_->packing || sending_->packing->typed == typed) return;

    sending_->packing = retyped(*sending_->packing, std::move(typed));

    std::string target = folder_typed(*sending_->packing, sending_->home).text();

    if (target == sending_->target) foresee();
    else aim(std::move(target), true);
}

// The archive packed in `format`.
void FolderCard::choose_format(tal::archive::Format format) {
    if (!sending_ || !sending_->packing || sending_->packing->format == format) return;

    sending_->packing = reformatted(*sending_->packing, format);
    foresee();
}

// Takes `target` as where the sending goes: what it holds read anew (`read_target`, after a pause
// when `typed`), what becomes of each entry foreseen meanwhile as not known yet.
void FolderCard::aim(std::string target, bool typed) {
    drop_comparison();
    sending_->target = std::move(target);
    sending_->typed = typed;
    sending_->there = Sending::There::reading;
    sending_->held.clear();
    target_room_.reset();
    targets_.cancel();
    ++targeting_;
    foresee();

    if (sending_->target.empty()) return;

    if (sending_->what == Sent::compare) targets_.run(read_compared(tal::Path{sending_->target}, targeting_, typed));
    else targets_.run(read_target(tal::Path{sending_->target}, targeting_, typed));
}

// Looks at the folder `to` the card's is to be compared with (`generation`), typed after a pause as
// a target is (`read_target`): one that is no folder, lies in an archive or a trash, is the card's
// own or lies in it or around it (links followed) cannot be compared; any other is, at once
// (`FolderComparison::start`), in the way the line chose.
tal::Task<void> FolderCard::read_compared(tal::Path to, std::uint64_t generation, bool typed) {
    if (typed) co_await tal::after(std::chrono::milliseconds{200});

    if (generation != targeting_) co_return;

    const tal::Path home = folder_;
    Sending::There there = Sending::There::missing;

    try {
        tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(to);
        const std::optional<tal::fs::Entry> found = co_await std::move(looking);

        if (within_archive(to) || library_of_trash(to)) {
            there = Sending::There::unfit;
        } else if (found && !keep_folder_cards(*found)) {
            there = archive_named(to) ? Sending::There::unfit : Sending::There::file;
        } else if (found) {
            tal::Task<std::tuple<tal::Path, tal::Path>> resolving = tal::all(resolved(files_, home), resolved(files_, to));
            const std::tuple<tal::Path, tal::Path> real = co_await std::move(resolving);

            there = std::get<0>(real).same(std::get<1>(real))                                                    ? Sending::There::itself
                    : std::get<0>(real).within(std::get<1>(real)) || std::get<1>(real).within(std::get<0>(real)) ? Sending::There::nested
                                                                                                                 : Sending::There::folder;
        }
    } catch (const tal::Trouble&) {
        there = Sending::There::unreadable;
    }

    if (generation != targeting_ || !sending_) co_return;

    sending_->there = there;

    if (there == Sending::There::folder) {
        marks_.clear();
        comparison_ = std::make_unique<FolderComparison>(files_, home, to);
        comparison_heard_ = comparison_->on<ComparisonChanged>([this](ComparisonChanged&) { hear_comparison(); });
        comparison_->set_direction(sending_->direction);
        comparison_->set_likeness(sending_->likeness);
        compare_again();
    }

    foresee();
}

// The comparison went on, or a course in it changed: the rows, the line and the foot follow.
void FolderCard::hear_comparison() {
    show({}, std::nullopt, true);
    tell_sending();
    tell_restated();
}

// The folders are compared no more.
void FolderCard::drop_comparison() {
    comparison_heard_ = tal::Hook{};
    comparison_.reset();
}

// Compares the folders anew, when two are compared.
void FolderCard::compare_again() {
    if (comparison_ != nullptr) comparison_->start();
}

// The difference under the cursor while two folders are compared, or none.
const Difference* FolderCard::difference() const { return comparison_ != nullptr && cursor_ < rows_->rows() ? rows_->at(cursor_).difference.get() : nullptr; }

// Where the difference in `row` may go (`courses_of`); nowhere while the folders are compared no
// more.
std::vector<Course> FolderCard::courses(std::size_t row) const {
    if (comparison_ == nullptr || row >= rows_->rows()) return {};

    return courses_of(rows_->at(row).difference->found);
}

// The difference in `row` goes as `one` says, with all those marked when it is marked.
void FolderCard::set_course(std::size_t row, Course one) {
    if (comparison_ == nullptr || row >= rows_->rows()) return;

    std::set<std::string> places{rows_->at(row).difference->place};

    if (marked(row))
        for (const std::size_t other : marks_) places.insert(rows_->at(other).difference->place);

    comparison_->set_courses(places, one);
}

// The difference in `row` goes the next way it may, round and round (`set_course`).
void FolderCard::turn_course(std::size_t row) {
    const std::vector<Course> open = courses(row);

    if (open.empty()) return;

    const auto now = std::find(open.begin(), open.end(), rows_->at(row).difference->course);

    set_course(row, now == open.end() || now + 1 == open.end() ? open.front() : *(now + 1));
}

// The folders are synchronized in the direction `one`, the courses chosen before forgotten.
void FolderCard::set_direction(Direction one) {
    if (!sending_ || sending_->direction == one) return;

    sending_->direction = one;

    if (comparison_ != nullptr) comparison_->set_direction(one);
    else tell_sending();
}

// The files of the folders are compared by `one`, anew.
void FolderCard::set_likeness(Likeness one) {
    if (!sending_ || sending_->likeness == one) return;

    sending_->likeness = one;

    if (comparison_ != nullptr) comparison_->set_likeness(one);
    else tell_sending();
}

// What is alike in both folders shows among the differences (`on`) or not.
void FolderCard::show_alike(bool on) {
    if (!sending_ || sending_->alike == on) return;

    sending_->alike = on;

    if (comparison_ != nullptr) hear_comparison();
    else tell_sending();
}

// Reads the target `to` of the sending (`generation`): whether it is a folder (what it holds and
// the room on its volume), a file, nothing, or cannot be read; typed, after a pause, so that a
// share is not read at every letter. A newer target makes it give up.
tal::Task<void> FolderCard::read_target(tal::Path to, std::uint64_t generation, bool typed) {
    if (typed) co_await tal::after(std::chrono::milliseconds{200});

    if (generation != targeting_) co_return;

    Sending::There there = Sending::There::missing;
    std::vector<tal::fs::Entry> held;
    std::optional<std::uint64_t> room;

    try {
        tal::Task<std::optional<tal::fs::Entry>> looking = files_->look(to);
        const std::optional<tal::fs::Entry> found = co_await std::move(looking);

        if (found && found->type != tal::fs::Type::folder && !(found->type == tal::fs::Type::link && found->reach == tal::fs::Type::folder)) {
            there = Sending::There::file;
        } else if (found) {
            tal::Task<std::vector<tal::fs::Entry>> listing = files_->list(to);

            held = co_await std::move(listing);
            there = Sending::There::folder;

            try {
                tal::Task<tal::fs::Volume> asking = files_->volume(to);
                const tal::fs::Volume volume = co_await std::move(asking);

                if (volume.total > 0) room = volume.free;
            } catch (const tal::Trouble&) {
            }
        }
    } catch (const tal::Trouble&) {
        there = Sending::There::unreadable;
    }

    if (generation != targeting_ || !sending_) co_return;

    sending_->there = there;
    sending_->held = std::move(held);
    target_room_ = room;
    foresee();
}

// What becomes of each entry sent, foreseen anew (`foreseen`) and shown in the rows, the line
// hearing of it (`SendingChanged`).
void FolderCard::foresee() {
    if (!sending_) return;

    outcomes_ = foreseen(*sending_);

    if (!sending_->viewing) show(listed(), std::nullopt, true);

    tell_sending();
    tell_restated();
}

// "When already there" chosen as `how`.
void FolderCard::set_clashing(Clashing how) {
    if (!sending_ || sending_->clashing == how) return;

    sending_->clashing = how;
    foresee();
}

// The row of the options of the line open (`open`) or closed.
void FolderCard::open_sending_options(bool open) {
    if (!sending_ || sending_->options == open) return;

    sending_->options = open;
    tell_sending();
}

// Shows the target in the card (`on`), when it is a folder, or the folder sending began in again,
// the cursor where it was and the marks back (`come_home`).
void FolderCard::view_target(bool on) {
    if (!sending_ || sending_->viewing == on) return;

    if (on) {
        if (sending_->there != Sending::There::folder) return;

        sending_->viewing = true;
        go(tal::Path{sending_->target});
        tell_sending();

        return;
    }

    sending_->viewing = false;
    returning_ = sending_->home;

    if (sending_->home_cursor) go_to(sending_->home / *sending_->home_cursor);
    else go(sending_->home);

    tell_sending();
}

// Back from the target in the folder sending began in, when the read led there: the marks it had
// come back, and what becomes of each entry is shown again.
void FolderCard::come_home() {
    const tal::Path home = *std::exchange(returning_, std::nullopt);

    if (!folder_.same(home)) {
        end_sending();

        return;
    }

    for (const std::string& name : home_marks_)
        if (const std::optional<std::size_t> row = row_of(name); row && markable(*row)) marks_.insert(*row);

    foresee();
    tell_remarked();
}

// Whether the sending may go: nothing foreseen keeps it (`blocked`), nor the name of the archive
// (`packing_flaw`). Two folders may be synchronized once they are compared whole, something goes
// somewhere and the queue does not work on them.
bool FolderCard::givable() const {
    if (sending_ && sending_->what == Sent::compare)
        return comparison_ != nullptr && !comparison_->going() && !comparison_->stopped() && comparison_->trouble().empty() && !occupies(folder_) && summed_up(comparison_->differences()).steps() > 0;

    return sending_ && !blocked(outcomes_) && packing_flaw(*sending_).empty();
}

// Enter on the line: the sending given (`SendingGiven`) and ended, unless something keeps it from
// going (`givable`); a packing encrypted by `lock` when there is one, the copy told wiped after.
// Folders compared stay so while they are synchronized.
void FolderCard::give_sending(std::optional<tal::archive::Lock> lock) {
    if (givable() && sending_->what == Sent::compare) {
        SendingGiven told_on{*sending_};

        tell(told_on);
    } else if (givable()) {
        SendingGiven told_on{*sending_, lock};

        end_sending();
        tell(told_on);

        if (told_on.lock) tal::crypto::wipe(told_on.lock->password);
    }

    if (lock) tal::crypto::wipe(lock->password);
}

// "Pack with a password…" (Alt+P) on the line: the window of the password asked for (`LockAsked`),
// which gives the packing its lock (`give_sending`); nothing while the packing may not go or its
// format knows no encryption (`lockable`).
void FolderCard::ask_lock() {
    if (!givable() || !lockable(*sending_)) return;

    LockAsked asked{std::static_pointer_cast<FolderCard>(shared_from_this())};

    tell(asked);
}

// Ends the sending: the line closes and the rows lose what would become of them; a card showing the
// target goes back to the folder sending began in.
void FolderCard::end_sending() {
    if (!sending_) return;

    const bool viewing = sending_->viewing;
    const bool comparing = comparison_ != nullptr;
    const tal::Path home = sending_->home;
    const std::optional<std::string> cursor = sending_->home_cursor;

    drop_comparison();
    sending_.reset();
    outcomes_.clear();
    target_room_.reset();
    targets_.cancel();
    ++targeting_;

    if (viewing) {
        returning_ = home;

        if (cursor) go_to(home / *cursor);
        else go(home);

        tell_retitled();
    } else if (comparing) {
        marks_.clear();
        coming_marks_ = std::exchange(home_marks_, {});
        show(listed(), cursor, false);
    } else {
        show(listed(), std::nullopt, true);
    }

    tell_sending();
    tell_restated();
}

// "Browse…" (F3) on the line: the window of the folders asked for (`TargetBrowseAsked`), open at
// the target.
void FolderCard::browse_target() {
    if (!sending_) return;

    TargetBrowseAsked asked{std::static_pointer_cast<FolderCard>(shared_from_this()), tal::Path{sending_->target}};

    tell(asked);
}

// Whether the card is narrow (`on`): what becomes of an entry sent then said in a word.
void FolderCard::set_narrow(bool on) {
    if (narrow_ == on) return;

    narrow_ = on;

    if (renaming_ || (sending_ && !sending_->viewing)) show(listed(), std::nullopt, true);
}

// Begins renaming the entries marked now by the line of the card (`Renaming`): the card shows the
// new name of each, as the rules give them. The names of other folders some of them lie in (found
// in depth) are read first (`read_neighbours`), as those may not be taken either. A name given on
// the spot, a sending or a renaming begun before ends.
void FolderCard::begin_renaming(Renaming one) {
    if (naming_) end_naming(true);

    end_sending();
    end_renaming();

    one.entries = marked();

    if (one.entries.empty()) return;

    std::vector<tal::Path> others;

    for (const tal::fs::Entry& entry : one.entries)
        if (const tal::Path folder = entry.where.parent(); !folder.same(folder_) && std::none_of(others.begin(), others.end(), [&folder](const tal::Path& known) { return known.same(folder); })) others.push_back(folder);

    one.reading = !others.empty();
    one.archived = in_archive();
    one.facts.assign(one.entries.size(), std::nullopt);
    renaming_ = std::move(one);
    targets_.cancel();
    ++targeting_;

    if (renaming_->reading) targets_.run(read_neighbours(std::move(others), targeting_));

    rename_anew();
}

// Reads the names in `folders` for the renaming begun (`generation`); one that cannot be read has
// none known, and the renaming itself meets what stands there.
tal::Task<void> FolderCard::read_neighbours(std::vector<tal::Path> folders, std::uint64_t generation) {
    std::map<std::string, std::vector<std::string>> held;

    for (const tal::Path& folder : folders) {
        try {
            tal::Task<std::vector<tal::fs::Entry>> listing = files_->list(folder);

            for (const tal::fs::Entry& one : co_await std::move(listing)) held[folder.text()].emplace_back(one.where.name());
        } catch (const tal::Trouble&) {
        }
    }

    if (generation != targeting_ || !renaming_) co_return;

    renaming_->held = std::move(held);
    renaming_->reading = false;
    rename_anew();
}

// The new names worked out again (`twa::new_names`), with what the folder holds now, and shown in
// the rows, the line hearing of it (`RenamingChanged`).
void FolderCard::rename_anew() {
    if (!renaming_) return;

    std::vector<std::string>& here = renaming_->held[folder_.text()];

    here.clear();

    for (const tal::fs::Entry& one : entries_) here.emplace_back(one.where.name());

    new_names_ = twa::new_names(*renaming_);
    outcomes_ = renaming_outcomes(new_names_);
    show(listed(), std::nullopt, true);
    tell_renaming();
    tell_restated();
}

// The entries renamed by `rules` from now on.
void FolderCard::set_rename_rules(RenameRules rules) {
    if (!renaming_ || renaming_->rules == rules) return;

    renaming_->rules = std::move(rules);
    read_facts();
    rename_anew();
}

// Reads what the mask asks of each entry renamed (`facts_of`), as many at once as the card reads of
// a library, unless it is read or being read already; the resolution of films, for which the films
// themselves are read, only once the mask asks for it. The new names come as the entries are read.
void FolderCard::read_facts() {
    if (!renaming_ || !renaming_fault(*renaming_).empty()) return;

    const std::set<Fact> wanted = facts_wanted(renaming_->rules);
    const bool pictures = wanted.contains(Fact::resolution);

    if (wanted.empty() || (facts_begun_ && (facts_pictured_ || !pictures))) return;

    // The films read without their picture are read again; so is what was under way.
    facts_.cancel();

    for (std::size_t at = 0; at < renaming_->entries.size(); ++at)
        if (video(renaming_->entries[at].where.name())) renaming_->facts[at].reset();

    facts_begun_ = true;
    facts_pictured_ = pictures;

    const auto waiting = std::make_shared<std::deque<std::size_t>>();

    for (std::size_t at = 0; at < renaming_->entries.size(); ++at)
        if (!renaming_->facts[at]) waiting->push_back(at);

    const auto series = std::make_shared<SeriesRead>();
    const bool remote = volume_ && volume_->remote;
    const int many = std::max(1, remote ? shelf_.at_once().network : shelf_.at_once().local);

    for (int reader = 0; reader < many && static_cast<std::size_t>(reader) < waiting->size(); ++reader) facts_.run(read_facts_of(waiting, series, pictures));
}

// One of the readers of `read_facts`: takes the entries `waiting` one after another, showing the
// names at most every 100 ms and once none is left.
tal::Task<void> FolderCard::read_facts_of(std::shared_ptr<std::deque<std::size_t>> waiting, std::shared_ptr<SeriesRead> series, bool pictures) {
    constexpr std::chrono::milliseconds showing{100};
    const int now = this_year(tal::Port<tal::Clock>{});

    while (!waiting->empty() && renaming_) {
        const std::size_t at = waiting->front();

        waiting->pop_front();

        tal::Task<Facts> reading = facts_of(files_, renaming_->entries[at], pictures, now, series);
        Facts found = co_await std::move(reading);

        if (!renaming_) co_return;

        renaming_->facts[at] = std::move(found);

        const bool whole = std::all_of(renaming_->facts.begin(), renaming_->facts.end(), [](const std::optional<Facts>& one) { return one.has_value(); });
        const auto moment = std::chrono::steady_clock::now();

        if (!whole && moment - facts_shown_ < showing) continue;

        facts_shown_ = moment;
        rename_anew();
    }
}

// The rows of the rules of the renaming open (`open`) or closed.
void FolderCard::open_rename_rules(bool open) {
    if (!renaming_ || renaming_->ruled == open) return;

    renaming_->ruled = open;
    tell_renaming();
}

// Enter on the line: the renaming given (`RenamingGiven`) and ended, unless something keeps it from
// going (`renamable`).
void FolderCard::give_renaming() {
    if (!renaming_ || !renamable(*renaming_, new_names_)) return;

    if (const std::optional<tal::fs::Entry> at = current()) renaming_->under = at->where;

    RenamingGiven told_on{*renaming_, new_names_};

    end_renaming();
    tell(told_on);
}

// Ends the renaming: the line closes and the rows lose the new names.
void FolderCard::end_renaming() {
    if (!renaming_) return;

    facts_.cancel();
    facts_begun_ = false;
    facts_pictured_ = false;
    renaming_.reset();
    new_names_.clear();
    outcomes_.clear();
    targets_.cancel();
    ++targeting_;
    show(listed(), std::nullopt, true);
    tell_renaming();
    tell_restated();
}

// The entries of `names` have their new names: the folder is read (or searched) again, the marks
// following each, and the cursor the one it stood on when they were given (`cursor_was`).
void FolderCard::take_renamed(const std::vector<RenameStep>& names, const tal::Path& cursor_was) {
    const auto shown = [this](const tal::Path& one) { return delve_ ? under(folder_, one) : std::string{one.name()}; };
    std::optional<std::string> cursor;

    coming_marks_.clear();

    for (const RenameStep& one : names) {
        coming_marks_.push_back(shown(one.to));

        if (one.from.same(cursor_was)) cursor = shown(one.to);
    }

    refresh(cursor);

    if (delve_) start_delving(std::chrono::milliseconds{0});
}

// Tells `RenamingChanged`.
void FolderCard::tell_renaming() const {
    RenamingChanged made;

    tell(made);
}

// Tells `SendingChanged`.
void FolderCard::tell_sending() const {
    SendingChanged made;

    tell(made);
}

// Tells `Restated`.
void FolderCard::tell_restated() const {
    Restated made;

    tell(made);
}

// Tells `Remarked`.
void FolderCard::tell_remarked() const {
    Remarked made;

    tell(made);
}

// Tells `Moved`.
void FolderCard::tell_moved() const {
    Moved made;

    tell(made);
}

// The row of the entry named `name` (".." for the way up, the place for a volume); none when no row
// has it.
std::optional<std::size_t> FolderCard::row_of(std::string_view name) const {
    for (std::size_t row = 0; row < rows_->rows(); ++row)
        if (rows_->named(row) == name) return row;

    return std::nullopt;
}

// Whether `row` is an entry that may be marked or carried: not the way up, a volume or a place of
// this computer, nor any while the list shown is the memory's (`recalled`).
bool FolderCard::markable(std::size_t row) const { return !recalled_ && row < rows_->rows() && !rows_->at(row).up && !rows_->at(row).volume && !rows_->at(row).place && !rows_->at(row).pending; }

}
