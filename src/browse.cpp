#include "browse.hpp"

#include <algorithm>
#include <memory>
#include <cmath>
#include <string_view>
#include <utility>

#include "tal/controls.hpp"
#include "tal/layout.hpp"
#include "tal/surface.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "card.hpp"
#include "forms.hpp"
#include "said.hpp"

namespace twa {

namespace {

// How many cells the fill of a volume takes.
constexpr int fill_wide = 10;

// `one` `many` times over.
std::string repeated(std::string_view one, int many) {
    std::string made;

    for (int at = 0; at < many; ++at) made += one;

    return made;
}

}

// The folders of `files` as a tree under this computer: its volumes below it, then the network,
// each folder read when it is first opened (`open`) and watched while it is open, so that what is
// made, renamed or removed in it shows at once; `panes` are the folders the panes show, with their
// numbers. The network holds the places of this computer, as a folder card shows them; a share is
// reached as it opens, through the tree's own `FolderReach`, whose login a holder of the tree asks
// for (`LoginWanted`). To choose a program (`Browsing::program`) a folder shows its files too,
// after its folders. Hidden and system ones show only when `hidden` says so.
FolderTree::FolderTree(tal::Port<tal::fs::Files> files, std::vector<PaneFolder> panes, Browsing choosing, bool hidden)
    : files_(std::move(files)), panes_(std::move(panes)), choosing_(choosing), hidden_(hidden), reach_(std::make_shared<FolderReach>(files_)) {
    heard_.add(reach_->on<Restated>([this](Restated&) { show_reach(); }));
    heard_.add(reach_->on<Reached>([this](Reached& what) { take_reached(what.path); }));
}

// The text of a row: "This computer" for the root; the place of a volume, with its label after it
// when it has one; a place of the network as a folder card names it (the network and a server in
// the part "volume"), with what is said of it after it; the name of a folder, or of a file (the
// part "file").
tal::Entry FolderTree::entry(std::size_t row, std::size_t column) const {
    (void)column;

    const Line& one = lines_.at(row);
    tal::Entry made;

    made.elide = tal::Elide::end;

    if (one.pending) {
        made.text = std::string{};
    } else if (one.place) {
        made.text = one.place->text + (one.note.empty() ? std::string{} : "  " + one.note);
        made.part = one.place->kind == Place::Kind::share ? "" : "volume";
    } else if (one.where.empty()) {
        made.text = said::folder::computer();
        made.part = "volume";
    } else if (one.volume) {
        made.text = one.where.text() + (one.volume->label.empty() ? std::string{} : "  " + one.volume->label);
        made.part = "volume";
    } else {
        made.text = std::string{one.where.name()};
        made.part = one.file ? "file" : "";
    }

    return made;
}

// How deep a row lies: 0 for this computer, 1 for a volume.
int FolderTree::depth(std::size_t row) const { return lines_.at(row).depth; }

// Whether a row is closed, open or holds no folders.
tal::Branch FolderTree::branch(std::size_t row) const { return lines_.at(row).branch; }

// Opens a closed row (`on`), its folders (the volumes and the network, under this computer) shown
// once they are read: the places of the network under it, the shares of a server under that, and
// a share not reached yet is reached first (`reach_share`); closes an open one, its rows below it
// taken away, a share being reached given up. Rows of no other branch do nothing.
void FolderTree::open(std::size_t row, bool on) {
    if (row >= lines_.size()) return;

    Line& one = lines_[row];

    if (on) {
        if (one.branch != tal::Branch::closed) return;

        if (one.place && one.place->kind == Place::Kind::share && one.where.empty()) {
            reach_share(row);

            return;
        }

        one.branch = tal::Branch::open;
        one.filled = false;
        tell(tal::Changes{tal::Changes::Kind::changed, row, 1});

        if (one.place && one.where.empty()) reads_.run(list_network(*one.place));
        else reads_.run(list_under(one.where));

        return;
    }

    if (one.branch != tal::Branch::open) return;

    if (reaching_ && reaching_row() == row) {
        reaching_.reset();
        one.note.clear();
        reach_->give_up();
    }

    std::size_t end = row + 1;

    while (end < lines_.size() && lines_[end].depth > one.depth) ++end;

    one.branch = tal::Branch::closed;
    watches_.erase(one.where.text());
    tell(tal::Changes{tal::Changes::Kind::changed, row, 1});
    remove_rows(row + 1, end);
}

// The numbers of the panes that show the folder of a row (this computer for the root); none for
// a place of the network not reached.
std::vector<std::size_t> FolderTree::panes_at(std::size_t row) const {
    std::vector<std::size_t> made;

    if (lines_.at(row).place && lines_.at(row).where.empty()) return made;

    for (const PaneFolder& one : panes_)
        if (one.folder.same(lines_.at(row).where)) made.push_back(one.number);

    return made;
}

// Makes the rows anew: this computer, open, its volumes read below it.
tal::Task<void> FolderTree::rebuild() {
    watches_.clear();
    lines_.clear();
    lines_.push_back(Line{tal::Path{}, 0, tal::Branch::open, false, std::nullopt});
    tell(tal::Changes{tal::Changes::Kind::reset});

    co_await list_under(tal::Path{});
}

// Makes the rows anew (`rebuild`), the folders open before open again, each read on the way, so that
// the tree stands as it stood with what it shows now; so do the network and its servers, when
// they were open (not the shares, which are reached anew only when opened).
tal::Task<void> FolderTree::reread() {
    std::vector<tal::Path> opened;
    std::vector<Place> places;

    for (const Line& one : lines_) {
        if (one.branch != tal::Branch::open) continue;

        if (one.place && one.place->kind != Place::Kind::share) places.push_back(*one.place);
        else if (!one.place && !one.where.empty()) opened.push_back(one.where);
    }

    co_await rebuild();

    for (const tal::Path& one : opened) {
        const std::optional<std::size_t> row = co_await reveal(one);

        if (!row || !lines_[*row].where.same(one) || lines_[*row].branch != tal::Branch::closed) continue;

        lines_[*row].branch = tal::Branch::open;
        lines_[*row].filled = false;
        tell(tal::Changes{tal::Changes::Kind::changed, *row, 1});

        co_await list_under(one);
    }

    for (const Place& one : places) {
        const std::optional<std::size_t> row = row_of(one);

        if (!row || lines_[*row].branch != tal::Branch::closed) continue;

        lines_[*row].branch = tal::Branch::open;
        lines_[*row].filled = false;
        tell(tal::Changes{tal::Changes::Kind::changed, *row, 1});

        co_await list_network(one);
    }
}

// Opens the rows down to `folder` (this computer, for an empty path), each read on the way, and
// gives the row of `folder`; when a folder on the way is not there, the row of the last one there
// is. Of the rows below one that hold `folder`, the deepest leads on (a volume inside another one
// is the one that holds it).
tal::Task<std::optional<std::size_t>> FolderTree::reveal(tal::Path folder) {
    std::optional<std::size_t> at = row_of(tal::Path{});

    while (at && !lines_[*at].where.same(folder)) {
        const tal::Path here = lines_[*at].where;

        if (lines_[*at].branch == tal::Branch::closed) {
            lines_[*at].branch = tal::Branch::open;
            lines_[*at].filled = false;
            tell(tal::Changes{tal::Changes::Kind::changed, *at, 1});

            co_await list_under(here);
        }

        const std::optional<std::size_t> now = row_of(here);

        if (!now) co_return std::nullopt;

        std::optional<std::size_t> next;

        for (std::size_t row = *now + 1; row < lines_.size() && lines_[row].depth > lines_[*now].depth; ++row)
            if (!lines_[row].where.empty() && folder.within(lines_[row].where) && (!next || lines_[row].where.text().size() > lines_[*next].where.text().size())) next = row;

        if (!next) co_return now;

        at = next;
    }

    co_return at;
}

// Makes a folder in `folder` named "New folder", or "New folder (2)" and on when that is taken, and
// reads `folder` again, open, so that the new one shows; gives its path. A folder that cannot be
// listed or made throws `Trouble`.
tal::Task<tal::Path> FolderTree::create_folder(tal::Path folder) {
    tal::Task<std::vector<tal::fs::Entry>> listing = files_->list(folder);
    const std::vector<tal::fs::Entry> all = co_await std::move(listing);
    const auto taken = [&all](const std::string& name) { return std::any_of(all.begin(), all.end(), [&name](const tal::fs::Entry& one) { return one.where.name() == name; }); };
    std::string name = said::browse::new_folder();

    for (int count = 2; taken(name); ++count) name = said::browse::numbered(said::browse::new_folder(), std::to_string(count));

    const tal::Path made = folder / name;
    tal::Task<void> making = files_->make(made);

    co_await std::move(making);

    if (const std::optional<std::size_t> row = row_of(folder)) {
        std::size_t end = *row + 1;

        while (end < lines_.size() && lines_[end].depth > lines_[*row].depth) ++end;

        for (std::size_t at = *row + 1; at < end; ++at) watches_.erase(lines_[at].where.text());

        watches_.erase(lines_[*row].where.text());
        lines_.erase(lines_.begin() + static_cast<std::ptrdiff_t>(*row + 1), lines_.begin() + static_cast<std::ptrdiff_t>(end));
        lines_[*row].branch = tal::Branch::open;
        lines_[*row].filled = false;
        tell(tal::Changes{tal::Changes::Kind::reset});

        co_await list_under(folder);
    }

    co_return made;
}

// Puts the row of a folder still to be named (`Line::pending`, empty) first under the row
// `under`, a level deeper, the one there was taken away first; none takes it away. Gives its row.
std::optional<std::size_t> FolderTree::pend(std::optional<std::size_t> under) {
    for (std::size_t row = 0; row < lines_.size(); ++row)
        if (lines_[row].pending) {
            if (under && *under > row) --*under;

            lines_.erase(lines_.begin() + static_cast<std::ptrdiff_t>(row));
            tell(tal::Changes{tal::Changes::Kind::removed, row, 1});

            break;
        }

    if (!under || *under >= lines_.size()) return std::nullopt;

    Line made;

    made.depth = lines_[*under].depth + 1;
    made.branch = tal::Branch::leaf;
    made.filled = true;
    made.pending = true;
    lines_.insert(lines_.begin() + static_cast<std::ptrdiff_t>(*under + 1), std::move(made));
    tell(tal::Changes{tal::Changes::Kind::inserted, *under + 1, 1});

    return *under + 1;
}

// The names of the rows right under the row `row` (the folders it holds, as far as they were
// read), not the one still to be named.
std::vector<std::string> FolderTree::names_under(std::size_t row) const {
    std::vector<std::string> made;

    if (row >= lines_.size()) return made;

    for (std::size_t at = row + 1; at < lines_.size() && lines_[at].depth > lines_[row].depth; ++at)
        if (lines_[at].depth == lines_[row].depth + 1 && !lines_[at].pending) made.emplace_back(lines_[at].where.name());

    return made;
}

// Shows hidden and system folders and files from now on, or not (`shown`); the rows read already
// stay as they are until they are read again.
void FolderTree::show_hidden(bool shown) { hidden_ = shown; }

// The row the letters `typed` jump to from the row `from`: the first at its level, under the same
// row, whose text begins with them, case aside; none when no row does.
std::optional<std::size_t> FolderTree::jumped(std::size_t from, std::string_view typed) const {
    if (from >= lines_.size() || typed.empty()) return std::nullopt;

    const int depth = lines_[from].depth;
    std::size_t first = from;

    while (first > 0 && lines_[first - 1].depth >= depth) --first;

    const std::string sought = tal::text::lowered(typed);

    for (std::size_t row = first; row < lines_.size() && lines_[row].depth >= depth; ++row)
        if (lines_[row].depth == depth && tal::text::lowered(entry(row, 0).text).starts_with(sought)) return row;

    return std::nullopt;
}

// The row of `folder` (this computer, for an empty path), or none.
std::optional<std::size_t> FolderTree::row_of(const tal::Path& folder) const {
    for (std::size_t row = 0; row < lines_.size(); ++row)
        if (!lines_[row].pending && lines_[row].where.same(folder)) return row;

    return std::nullopt;
}

// The row of the place of the network `one`: the network itself, or the first server or share of
// the same address; none when the tree does not show it.
std::optional<std::size_t> FolderTree::row_of(const Place& one) const {
    for (std::size_t row = 0; row < lines_.size(); ++row) {
        const std::optional<Place>& there = lines_[row].place;

        if (there && there->kind == one.kind && (one.kind == Place::Kind::heading || same_share(there->share, one.share))) return row;
    }

    return std::nullopt;
}

// Gives the network the places kept in `kept` (`Places`), which it shows with those of the system
// and a share reached joins.
void FolderTree::set_places(std::shared_ptr<Places> kept) {
    kept_ = kept;
    reach_->set_places(std::move(kept));
}

// The places kept changed: the network, when it is open, is read again.
void FolderTree::reread_network() {
    const std::optional<std::size_t> row = row_of(Place{Place::Kind::heading, {}});

    if (!row || lines_[*row].branch != tal::Branch::open) return;

    open(*row, false);
    open(*row, true);
}

// What lies under `folder`: under this computer (an empty path) the volumes in the system's order
// and then the network, under a folder its folders in order of their names (and its files after
// them when a program is chosen), hidden and system ones only when they are shown. Throws `Trouble`
// for a folder that cannot be read.
tal::Task<std::vector<FolderTree::Line>> FolderTree::children(tal::Path folder) const {
    std::vector<Line> found;

    if (folder.empty()) {
        tal::Task<std::vector<tal::fs::Volume>> reading = files_->volumes();
        std::vector<tal::fs::Volume> all = co_await std::move(reading);

        for (tal::fs::Volume& one : all) found.push_back(Line{one.where, 0, tal::Branch::closed, false, std::move(one)});

        found.push_back(Line{tal::Path{}, 0, tal::Branch::closed, false, std::nullopt, false, Place{Place::Kind::heading, said::folder::network()}});

        co_return found;
    }

    tal::Task<std::vector<tal::fs::Entry>> listing = files_->list(folder);
    const std::vector<tal::fs::Entry> all = co_await std::move(listing);

    for (const tal::fs::Entry& one : all) {
        if (!hidden_ && (one.attributes.hidden || one.attributes.system)) continue;

        const bool filed = one.type == tal::fs::Type::file || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::file);

        if (one.type == tal::fs::Type::folder) found.push_back(Line{one.where, 0, tal::Branch::closed, false, std::nullopt, false});
        else if (filed && choosing_ == Browsing::program) found.push_back(Line{one.where, 0, tal::Branch::leaf, true, std::nullopt, true});
    }

    std::sort(found.begin(), found.end(), [](const Line& one, const Line& other) { return std::pair{one.file, one.where.name()} < std::pair{other.file, other.where.name()}; });

    co_return found;
}

// Reads what lies under `folder` (`children`) and puts it under its row, when the row is still open
// and empty; a folder is watched from then on (`watch`). A row with nothing under it (or one that
// cannot be read) holds nothing.
tal::Task<void> FolderTree::list_under(tal::Path folder) {
    std::vector<Line> found;

    try {
        tal::Task<std::vector<Line>> reading = children(folder);

        found = co_await std::move(reading);
    } catch (const tal::Trouble&) {
    }

    const std::optional<std::size_t> row = row_of(folder);

    if (!row || lines_[*row].branch != tal::Branch::open || lines_[*row].filled) co_return;

    watch(folder);
    fill(*row, std::move(found));
}

// Reads what lies under the place of the network `under` and puts it under its row, when the row
// is still open and empty: under the network the places of this computer (`network_of`), under a
// server its shares (`Files::shares`), each closed until it opens. A server that cannot tell them
// closes again, saying why in its row.
tal::Task<void> FolderTree::list_network(Place under) {
    std::vector<Line> found;
    std::string trouble;

    if (under.kind == Place::Kind::heading) {
        tal::Task<std::vector<Place>> reading = network_of(files_, kept_);
        std::vector<Place> all = co_await std::move(reading);

        for (Place& one : all) found.push_back(Line{tal::Path{}, 0, tal::Branch::closed, false, std::nullopt, false, std::move(one)});
    } else {
        std::vector<std::string> names;

        try {
            tal::Task<std::vector<std::string>> listing = files_->shares(under.share);

            names = co_await std::move(listing);
        } catch (const tal::Trouble& why) {
            trouble = why.what();
        }

        for (std::string& name : names) {
            tal::fs::Share one{under.share.server, std::move(name), {}, under.share.user};
            std::string text = tal::fs::written(one);

            found.push_back(Line{tal::Path{}, 0, tal::Branch::closed, false, std::nullopt, false, Place{Place::Kind::share, std::move(text), std::move(one), false}});
        }
    }

    const std::optional<std::size_t> row = row_of(under);

    if (!row || lines_[*row].branch != tal::Branch::open || lines_[*row].filled) co_return;

    lines_[*row].note = trouble;

    if (!trouble.empty()) {
        lines_[*row].branch = tal::Branch::closed;
        tell(tal::Changes{tal::Changes::Kind::changed, *row, 1});

        co_return;
    }

    fill(*row, std::move(found));
}

// Puts `found` under the open row `row`, one level deeper, the row filled; a row with nothing under
// it holds nothing.
void FolderTree::fill(std::size_t row, std::vector<Line> found) {
    lines_[row].filled = true;

    if (found.empty()) {
        lines_[row].branch = tal::Branch::leaf;
        tell(tal::Changes{tal::Changes::Kind::changed, row, 1});

        return;
    }

    for (Line& one : found) one.depth = lines_[row].depth + 1;

    const std::size_t many = found.size();

    lines_.insert(lines_.begin() + static_cast<std::ptrdiff_t>(row + 1), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
    tell(tal::Changes{tal::Changes::Kind::inserted, row + 1, many});
}

// Opens the row of a share not reached yet, `row`, "connecting…" after it, and reaches the share
// (`FolderReach::reach`), whose folders come under it once it is reached (`take_reached`); a share being
// reached before closes, given up.
void FolderTree::reach_share(std::size_t row) {
    if (const std::optional<std::size_t> was = reaching_row(); was && *was != row) {
        lines_[*was].branch = tal::Branch::closed;
        lines_[*was].note.clear();
        tell(tal::Changes{tal::Changes::Kind::changed, *was, 1});
    }

    Line& one = lines_[row];
    const tal::fs::Share share = one.place->share;

    one.branch = tal::Branch::open;
    one.filled = false;
    one.note = said::tree::reaching();
    reaching_ = share;
    tell(tal::Changes{tal::Changes::Kind::changed, row, 1});
    reach_->reach(share);
}

// The row of the share being reached: open and not reached, of its address; none when there is no
// such row.
std::optional<std::size_t> FolderTree::reaching_row() const {
    if (!reaching_) return std::nullopt;

    for (std::size_t row = 0; row < lines_.size(); ++row) {
        const Line& one = lines_[row];

        if (one.place && one.place->kind == Place::Kind::share && one.where.empty() && one.branch == tal::Branch::open &&
            same_share(one.place->share, *reaching_))
            return row;
    }

    return std::nullopt;
}

// The stage of the share being reached changed: one that did not go closes, saying why in its row
// (`trouble_of`), one given up closes, and one still asked for or connected to says "connecting…".
void FolderTree::show_reach() {
    const std::optional<std::size_t> row = reaching_row();

    if (!row) return;

    const Reaching& now = reach_->reaching();
    Line& one = lines_[*row];

    if (now.stage == Reaching::Stage::failed || now.stage == Reaching::Stage::none) {
        one.branch = tal::Branch::closed;
        one.note = now.stage == Reaching::Stage::failed ? trouble_of(now) : std::string{};
        reaching_.reset();
    } else {
        one.note = said::tree::reaching();
    }

    tell(tal::Changes{tal::Changes::Kind::changed, *row, 1});
}

// The share being reached went: its row holds `path`, the folder it was reached at, whose folders
// come under it as those of any folder (`list_under`).
void FolderTree::take_reached(const tal::Path& path) {
    const std::optional<std::size_t> row = reaching_row();

    reaching_.reset();

    if (!row) return;

    lines_[*row].where = path;
    lines_[*row].note.clear();
    tell(tal::Changes{tal::Changes::Kind::changed, *row, 1});
    reads_.run(list_under(path));
}

// Watches the folder of an open row, unless it is watched already or is this computer, so that
// what changes in it shows in the tree (`watch_folder`); the watch ends when the row closes or goes.
void FolderTree::watch(const tal::Path& folder) {
    if (folder.empty() || watches_.contains(folder.text())) return;

    auto scope = std::make_unique<tal::Scope>();

    scope->run(watch_folder(folder));
    watches_.emplace(folder.text(), std::move(scope));
}

// Watches `folder` (in the background: on a share that takes long) and reads it again whenever it
// changes, until its watch ends; a folder that cannot be watched is not.
tal::Task<void> FolderTree::watch_folder(tal::Path folder) {
    tal::fs::Watch watch;

    try {
        tal::Task<tal::fs::Watch> watching = files_->watch(folder);

        watch = co_await std::move(watching);
    } catch (const tal::Trouble&) {
        co_return;
    }

    if (!watch.held()) co_return;

    while (true) {
        const std::vector<tal::fs::Change> changes = co_await watch.next();

        if (changes.empty()) co_return;

        tal::Task<void> reading = refresh(folder);

        co_await std::move(reading);
    }
}

// Brings the rows under the open row of `folder` in line with what lies there now: rows of what
// is gone leave with all below them, what is new comes in at its place in the order, and the rest
// stay as they are, open or closed. A folder that cannot be read keeps its rows.
tal::Task<void> FolderTree::refresh(tal::Path folder) {
    std::vector<Line> found;

    try {
        tal::Task<std::vector<Line>> reading = children(folder);

        found = co_await std::move(reading);
    } catch (const tal::Trouble&) {
        co_return;
    }

    const std::optional<std::size_t> row = row_of(folder);

    if (!row || lines_[*row].branch == tal::Branch::closed || !lines_[*row].filled) co_return;

    const int depth = lines_[*row].depth;
    const auto order = [](const Line& one) { return std::pair{one.file, one.where.name()}; };
    const auto present = [&found](const tal::Path& where) { return std::any_of(found.begin(), found.end(), [&where](const Line& one) { return one.where.same(where); }); };

    for (std::size_t at = *row + 1; at < lines_.size() && lines_[at].depth > depth;) {
        std::size_t end = at + 1;

        while (end < lines_.size() && lines_[end].depth > depth + 1) ++end;

        if (present(lines_[at].where)) {
            at = end;

            continue;
        }

        remove_rows(at, end);
    }

    for (Line& one : found) {
        std::size_t at = *row + 1;
        bool there = false;

        while (at < lines_.size() && lines_[at].depth > depth) {
            if (lines_[at].depth == depth + 1 && lines_[at].where.same(one.where)) there = true;

            if (there || (lines_[at].depth == depth + 1 && order(one) < order(lines_[at]))) break;

            ++at;
        }

        if (there) continue;

        one.depth = depth + 1;
        lines_.insert(lines_.begin() + static_cast<std::ptrdiff_t>(at), std::move(one));
        tell(tal::Changes{tal::Changes::Kind::inserted, at, 1});
    }

    const bool any = *row + 1 < lines_.size() && lines_[*row + 1].depth > depth;
    const tal::Branch now = any ? tal::Branch::open : tal::Branch::leaf;

    if (lines_[*row].branch != now) {
        lines_[*row].branch = now;
        tell(tal::Changes{tal::Changes::Kind::changed, *row, 1});
    }
}

// Takes the rows from `from` up to `end` away, the watches of their folders with them.
void FolderTree::remove_rows(std::size_t from, std::size_t end) {
    if (end <= from) return;

    for (std::size_t at = from; at < end; ++at) watches_.erase(lines_[at].where.text());

    lines_.erase(lines_.begin() + static_cast<std::ptrdiff_t>(from), lines_.begin() + static_cast<std::ptrdiff_t>(end));
    tell(tal::Changes{tal::Changes::Kind::removed, from, end - from});
}

// A tree of `model` in the class "tree", with the lines of its branches: a volume's row ends with
// how much of it is free (the part "free") and its fill (the parts "full" and "empty"), and a row
// of a folder a pane shows with the pane's number (the part "pane"), each in the states of the row.
// A double click on a row (current since its first click) opens or closes it, as Explorer does;
// Enter alone tells `Picked`.
FolderTreeView::FolderTreeView(std::shared_ptr<FolderTree> model) : Tree(model), folders_(std::move(model)) {
    add_class("folders");
    branches = true;

    heard_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        const std::optional<tal::Spot> here = local(what.screen);

        if (what.press != tal::Press::double_click || what.button != tal::MouseButton::left || !here) return;

        const int y = here->y - inset().top - above();

        if (y < 0 || static_cast<std::size_t>(y) >= window()) return;

        const std::size_t row = top() + static_cast<std::size_t>(y);

        if (row >= folders_->rows()) return;

        what.take();

        const tal::Branch branch = folders_->branch(row);

        if (branch != tal::Branch::leaf) folders_->open(row, branch == tal::Branch::closed);
    }));
}

// The row as a tree draws it, then from the right end the numbers of its panes and the fill and
// free room of a volume.
void FolderTreeView::draw_row(tal::Canvas& onto, std::size_t row, tal::States states) const {
    Tree::draw_row(onto, row, states);

    const tal::text::Rendering how = rendering();
    const FolderTree::Line& one = folders_->line(row);
    int x = onto.size().wide - 1;

    for (const std::size_t number : folders_->panes_at(row)) {
        const std::string said = " " + std::to_string(number) + " ";

        x -= tal::text::width(said, how);
        (void)onto.put({x, 0}, said, look("pane", states));
        x -= 1;
    }

    if (!one.volume || one.volume->total == 0) return;

    const double used = 1.0 - static_cast<double>(one.volume->free) / static_cast<double>(one.volume->total);
    const int full = std::clamp(static_cast<int>(std::lround(used * fill_wide)), 0, fill_wide);
    const std::string free = said::browse::free(tal::text::size(one.volume->free), tal::text::size(one.volume->total));

    x -= fill_wide;
    (void)onto.put({x, 0}, repeated("▰", full), look("full", states));
    (void)onto.put({x + full, 0}, repeated("▱", fill_wide - full), look("empty", states));

    x -= tal::text::width(free, how) + 2;
    (void)onto.put({x, 0}, free, look("free", states));
}

// The window that chooses a folder of `files`, in the class "browse": the tree of this computer,
// its volumes and folders (`FolderTree`) with its bar, the folders `panes` show marked with their
// numbers; under it the path of the row under the cursor ("This computer" for the root) with the
// letters typed to jump, a line of what went wrong and a line of the keys. The tree opens down to
// `start` (this computer, for an empty path), which becomes current. Hidden and system folders show
// as `hidden` says, and Alt+. shows or hides them (`take_key`), as do letters typed, which jump. "New
// folder" (Alt+N) makes a folder in the folder of the current row (`make_folder`). "Choose" or Enter closes
// the window and tells the path of the current row (empty for this computer, when `computer` lets
// it be chosen) as `BrowseChosen`; neither works where it cannot, and Enter on a place of the
// network not reached opens or closes it. A share that wants a login asks for it (`LoginAsked`,
// with the tree's `FolderReach` and no card). To choose a program (`Browsing::program`) the tree
// shows files too, only a file can be chosen, Enter on a folder opens or closes it, and there is no
// new folder.
BrowseForm::BrowseForm(tal::Port<tal::fs::Files> files, tal::Path start, std::vector<PaneFolder> panes, bool computer, Browsing choosing, bool hidden)
    : Form(choosing == Browsing::program ? said::browse::program_title() : said::browse::title()),
      folders_(std::make_shared<FolderTree>(std::move(files), std::move(panes), choosing, hidden)),
      computer_(computer),
      choosing_(choosing) {
    add_class("browse");

    tal::Row& row = body().children().add<tal::Row>();

    row.set_share(tal::Share{1, 0});
    tree_ = &row.children().add<FolderTreeView>(folders_);
    tree_->set_share(tal::Share{1, 0});
    (void)row.children().add<tal::Scroll>(*tree_);
    tal::Row& line = body().children().add<tal::Row>(2);

    where_ = &line.children().add<tal::Label>();
    where_->elide = tal::Elide::start;
    where_->set_share(tal::Share{1, 0});
    jump_ = &line.children().add<tal::Label>();
    jump_->add_class("hint");
    note_ = &body().children().add<tal::Label>();
    note_->elide = tal::Elide::end;
    (void)body().children().add<tal::Label>(choosing_ == Browsing::program ? said::browse::program_hint() : said::browse::hint()).add_class("hint");
    making_ = std::make_shared<tal::Action>(said::browse::new_folder(), std::nullopt, tal::Key{U'n', tal::Mods{.alt = true}});
    pick_ = std::make_shared<tal::Action>(said::browse::pick(), std::nullopt, tal::Key{tal::Code::enter});
    cancel_ = std::make_shared<tal::Action>(said::forms::cancel());

    if (choosing_ == Browsing::folder) answer(making_);

    answer(pick_);
    answer(cancel_);
    make_primary(*this, *pick_);

    heard_.add(making_->on<tal::Run>([this](tal::Run&) { reads_.run(make_folder(folders_->line(*tree_->current).where)); }));
    heard_.add(pick_->on<tal::Run>([this](tal::Run&) { choose(); }));
    heard_.add(cancel_->on<tal::Run>([this](tal::Run&) { close(); }));
    heard_.add(tree_->on<tal::Picked>([this](tal::Picked&) { choose(); }));
    heard_.add(tree_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(tree_->current)) show_path();
    }));
    heard_.add(folders_->on<tal::Changes>([this](tal::Changes&) { show_path(); }));
    heard_.add(tree_->on<tal::KeyEvent>([this](tal::KeyEvent& what) { take_key(what); }));
    heard_.add(folders_->reach()->on<LoginWanted>([this](LoginWanted& what) {
        LoginAsked asked{folders_->reach(), {}, what.share, what.system};

        notify(asked);
    }));

    reads_.run(open_down_to(std::move(start)));
}

// The focus goes to the tree once the window is shown.
void BrowseForm::focus_first() { standing_ = standing(*this, *tree_); }

// Most of the room: seven tenths across, all but four rows down.
tal::Size BrowseForm::measure(tal::Limits room) const {
    const int wide = std::max(64, room.most.wide * 7 / 10);
    const int high = std::max(12, room.most.high - 4);

    return tal::Size{std::clamp(wide, room.least.wide, std::max(room.most.wide, room.least.wide)), std::clamp(high, room.least.high, std::max(room.most.high, room.least.high))};
}

// Reads the volumes and opens the tree down to `start`, its row current; choosing a program, the
// folder `start` opens too, showing what it holds.
tal::Task<void> BrowseForm::open_down_to(tal::Path start) {
    co_await folders_->rebuild();

    const std::optional<std::size_t> row = co_await folders_->reveal(std::move(start));

    if (!row) co_return;

    tree_->current = *row;

    if (choosing_ == Browsing::program) folders_->open(*row, true);
}

// Reads the tree again as it stood (`FolderTree::reread`), the cursor back on `at`, or on the
// nearest folder above it still there.
tal::Task<void> BrowseForm::reread_tree(tal::Path at) {
    co_await folders_->reread();

    if (const std::optional<std::size_t> row = co_await folders_->reveal(std::move(at))) tree_->current = *row;
}

// Closes the window and tells the path of the current row, once (`BrowseChosen`); nothing without a
// row, or on this computer when it may not be chosen. Choosing a program, a folder's row opens or
// closes instead, and so does a place of the network not reached.
void BrowseForm::choose() {
    const std::size_t at = *tree_->current;

    if (at >= folders_->rows() || settled_) return;

    const FolderTree::Line& one = folders_->line(at);
    const bool unreached = one.place && one.where.empty();

    if (!unreached && !computer_ && one.where.empty()) return;

    if (unreached || (choosing_ == Browsing::program && !one.file)) {
        const tal::Branch branch = folders_->branch(at);

        if (branch != tal::Branch::leaf) folders_->open(at, branch == tal::Branch::closed);

        return;
    }

    const std::shared_ptr<tal::Node> kept = shared_from_this();
    BrowseChosen told{folders_->line(at).where};

    settled_ = true;
    close();
    notify(told);
}

// Makes a new folder in `folder` (`FolderTree::create_folder`), its row current; a folder that cannot be
// made is said under the tree.
tal::Task<void> BrowseForm::make_folder(tal::Path folder) {
    std::string trouble;
    tal::Path fresh;

    try {
        fresh = co_await folders_->create_folder(std::move(folder));
    } catch (const tal::Trouble& why) {
        trouble = why.what();
    }

    note_->text = trouble;

    if (!trouble.empty()) co_return;

    if (const std::optional<std::size_t> row = folders_->row_of(fresh)) tree_->current = *row;
}

// The keys of the tree before the tree's own: Alt+. shows or hides hidden folders, the tree read
// again as it stood (`reread_tree`); a letter typed adds to those typed and jumps to the first row
// at the level of the current one that begins with them (`FolderTree::jumped`), the part "warn"
// when none does; Backspace takes the last letter back, Esc forgets them; any other key forgets
// them too and goes on to the tree.
void BrowseForm::take_key(tal::KeyEvent& what) {
    const tal::Mods mods = what.key.mods();

    if (what.key == tal::Key{U'.', tal::Mods{.alt = true}}) {
        what.take();
        typed_.clear();
        folders_->show_hidden(!folders_->hidden());

        const std::size_t at = *tree_->current;

        reads_.run(reread_tree(at < folders_->rows() ? folders_->line(at).where : tal::Path{}));
    } else if (!typed_.empty() && mods == tal::Mods{} && what.key.code() == tal::Code::escape) {
        what.take();
        typed_.clear();
    } else if (!typed_.empty() && mods == tal::Mods{} && what.key.code() == tal::Code::backspace) {
        what.take();

        std::size_t at = typed_.size() - 1;

        while (at > 0 && (static_cast<unsigned char>(typed_[at]) & 0xC0U) == 0x80U) --at;

        typed_.erase(at);
    } else if (const char32_t letter = mods == tal::Mods{} || mods == tal::Mods{.shift = true} ? what.key.letter() : 0; letter >= U' ') {
        what.take();
        tal::text::append_utf8(typed_, letter);
    } else {
        typed_.clear();
        jump_->text = std::string{};

        return;
    }

    const std::optional<std::size_t> row = folders_->jumped(*tree_->current, typed_);

    if (row) tree_->current = *row;

    jump_->text = typed_.empty() ? std::string{} : said::browse::jump(typed_);

    if (!typed_.empty() && !row) jump_->add_class("warn");
    else jump_->drop_class("warn");
}

// The line of the current row's path (a place of the network not reached by its address), and
// what may be done there: no new folder on this computer, on a place not reached or when choosing a
// program, no choosing this computer when it may not be chosen, nor a place not reached, nor a
// folder when choosing a program.
void BrowseForm::show_path() {
    const std::size_t at = *tree_->current;
    const bool there = at < folders_->rows();
    const bool unreached = there && folders_->line(at).place && folders_->line(at).where.empty();
    const bool root = there && !unreached && folders_->line(at).where.empty();

    where_->text = !there ? std::string{} : unreached ? folders_->line(at).place->text : root ? said::folder::computer() : folders_->line(at).where.text();
    making_->enable(there && !root && !unreached && choosing_ == Browsing::folder);
    pick_->enable(there && !unreached && (computer_ || !root) && (choosing_ == Browsing::folder || folders_->line(at).file));
}

}
