#include "folderrows.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

#include "tal/text.hpp"

#include "archiving.hpp"
#include "comics.hpp"
#include "comicshelf.hpp"
#include "info.hpp"
#include "said.hpp"
#include "synctext.hpp"

namespace twa {

namespace {

// The cells of the fill of a volume in the view of this computer.
constexpr int fill_cells = 10;

// How full `one` is, in `fill_cells` cells: ▰ for what is used, ▱ for what is free; nothing for a
// volume whose size is not known.
std::string filled(const tal::fs::Volume& one) {
    if (one.total == 0) return {};

    const double used = 1.0 - static_cast<double>(one.free) / static_cast<double>(one.total);
    const int full = std::clamp(static_cast<int>(std::lround(used * fill_cells)), 0, fill_cells);
    std::string made;

    for (int cell = 0; cell < fill_cells; ++cell) made += cell < full ? "▰" : "▱";

    return made;
}

// How full `one` is in per cents, rounded, with the sign of a per cent; nothing without a size.
std::string used_said(const tal::fs::Volume& one) {
    if (one.total == 0) return {};

    const double used = 1.0 - static_cast<double>(one.free) / static_cast<double>(one.total);

    return std::to_string(std::clamp(static_cast<int>(std::lround(used * 100)), 0, 100)) + "%";
}

// The attributes of `one` as a column shows them: its rights as rwxr-xr-x where the system gives
// them, else R, H and S for read-only, hidden and system, "-" for each not set.
std::string attributed(const tal::fs::Entry& one) {
    std::string made;

    if (one.rights) return rights_text(*one.rights);

    made += one.attributes.readonly ? 'R' : '-';
    made += one.attributes.hidden ? 'H' : '-';
    made += one.attributes.system ? 'S' : '-';

    return made;
}

// The part of what is said of an entry in the tone `one`.
std::string_view toned(Tone one) {
    switch (one) {
        case Tone::plain: break;
        case Tone::fresh: return "fresh";
        case Tone::warn: return "clash";
        case Tone::bad: return "bad";
        case Tone::pending: return "hint";
    }

    return {};
}

}

// Whether `one` is a folder or a link to one.
bool keep_folder_cards(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// A path as the system compares it: as it stands, on Windows regardless of letter case.
std::string compared(const tal::Path& one) {
#ifdef _WIN32
    return tal::text::folded(one.stored());
#else
    return std::string{one.stored()};
#endif
}

// Shows `made` in place of what it showed, the names marked where `filter` finds its text, in
// the columns `columns`, the sizes in bytes when `bytes`.
void FolderCard::Rows::reset(std::vector<Row> made, Filter filter, Columns columns, bool bytes) {
    rows_ = std::move(made);
    pending_.reset();
    filter_ = std::move(filter);
    columns_ = columns;
    bytes_ = bytes;
    mark_occupied();
    tell(tal::Changes{tal::Changes::Kind::reset});
}

// Shows the rows as `one` recognizes them, in the columns of a library (the state first), or as
// plain entries without it.
void FolderCard::Rows::take_recognition(std::shared_ptr<const Recognition> one) { recognition_ = std::move(one); }

// Every row told changed, as the recognition went on.
void FolderCard::Rows::tell_all_changed() {
    if (!rows_.empty()) tell(tal::Changes{tal::Changes::Kind::changed, 0, rows_.size()});
}

// The name of the row `row`, as the column of names shows it; on this computer a drive and a folder
// go by their paths, two folders of one name being told apart, in the trash an entry by the name
// the trash keeps it under, two thrown away of one name being told apart, and what a search in
// depth found below the folder, or a comparison of two folders, by its place under it ("A/x.mkv").
std::string FolderCard::Rows::named(std::size_t row) const {
    const Row& one = rows_[row];

    if (one.volume) return one.volume->where.text();

    if (one.place && one.place->kind == Place::Kind::missing) return {};

    if (one.place && !one.place->where.empty()) return one.place->where.text();

    if (one.binned) return std::string{one.entry.where.name()};

    if (one.difference != nullptr) return one.difference->place;

    if (!one.origin.empty()) return one.origin + "/" + std::string{one.entry.where.name()};

    if (one.outcome) return std::string{one.entry.where.name()};

    return entry(row, recognition_ != nullptr && !one.place ? 1 : 0).text;
}

// The entries cut to the clipboard, as the system compares their paths (`compared`); every row
// is told changed when they change.
void FolderCard::Rows::cut(std::set<std::string> paths) {
    if (paths == cut_) return;

    cut_ = std::move(paths);

    if (!rows_.empty()) tell(tal::Changes{tal::Changes::Kind::changed, 0, rows_.size()});
}

// The entries carried away with the mouse, as the system compares their paths (`compared`), shown
// in the part "source" while they are; every row is told changed when they change.
void FolderCard::Rows::set_carried(std::set<std::string> paths) {
    if (paths == carried_) return;

    carried_ = std::move(paths);

    if (!rows_.empty()) tell(tal::Changes{tal::Changes::Kind::changed, 0, rows_.size()});
}

// The entries the queue works on, `taken`, each with the stage of its operation: the rows of those
// and of what is in them show so (`occupied_at`), and every row is told changed when they change.
void FolderCard::Rows::set_occupied(std::vector<Occupied> taken) {
    if (taken == occupied_) return;

    occupied_ = std::move(taken);
    mark_occupied();

    if (!rows_.empty()) tell(tal::Changes{tal::Changes::Kind::changed, 0, rows_.size()});
}

// The stage of the operation that works on the entry of the row `row` or on a folder it lies in,
// or none: no operation does, or the row is no entry.
std::optional<Stage> FolderCard::Rows::occupied_at(std::size_t row) const { return row < occupied_rows_.size() ? occupied_rows_[row] : std::nullopt; }

// Whether the queue works on `one`, on something in it, or on what holds it: then nothing else
// may change it.
bool FolderCard::Rows::occupies(const tal::Path& one) const {
    return std::any_of(occupied_.begin(), occupied_.end(), [&one](const Occupied& taken) { return taken.where.within(one) || one.within(taken.where); });
}

// Whether `one` is an entry the queue works on, or lies in one: then nothing may go into it.
bool FolderCard::Rows::encloses(const tal::Path& one) const {
    return std::any_of(occupied_.begin(), occupied_.end(), [&one](const Occupied& taken) { return one.within(taken.where); });
}

// The row `row` shows `weight` as what its folder holds (`Row::weight`), told changed when that
// changes.
void FolderCard::Rows::reweigh(std::size_t row, std::optional<std::optional<std::uint64_t>> weight) {
    if (row >= rows_.size() || rows_[row].weight == weight) return;

    rows_[row].weight = weight;
    tell(tal::Changes{tal::Changes::Kind::changed, row, 1});
}

// The row of the entry at the place of `one` takes `one` as it stands now (its size, its days),
// told changed; whether there was such a row.
bool FolderCard::Rows::restate(const tal::fs::Entry& one) {
    const std::string place = compared(one.where);

    for (std::size_t at = 0; at < rows_.size(); ++at) {
        Row& row = rows_[at];

        if (row.up || row.volume || row.place || row.pending || compared(row.entry.where) != place) continue;

        row.entry = one;
        tell(tal::Changes{tal::Changes::Kind::changed, at, 1});

        return true;
    }

    return false;
}

// Adds to the rows `made` of the folder of a series of comics, as `known` recognizes them, those
// the series misses, a run of them one row, each after the comic before it (`down`: before it, the
// rows going down by number).
void FolderCard::Rows::add_gaps(std::vector<Row>& made, const Recognition& known, bool down) {
    std::vector<std::pair<std::size_t, Comic>> held;

    for (std::size_t row = 0; row < made.size(); ++row) {
        if (made[row].up || made[row].place) continue;

        const Recognized* said = known.of(made[row].entry.where.name());

        if (said == nullptr || !said->comics || said->comics->all.size() != 1 || said->comics->all.front().guessed) continue;

        held.emplace_back(row, said->comics->all.front().comic);
    }

    if (held.empty()) return;

    const std::string series = series_key(held.front().second.series);
    std::vector<Comic> all;

    for (const auto& [row, one] : held) {
        if (series_key(one.series) != series) return;

        all.push_back(one);
    }

    const ComicGaps gaps = comic_gaps(all);
    std::vector<std::pair<std::size_t, Row>> rows;

    for (const ComicForm form : {ComicForm::volume, ComicForm::issue})
        for (const auto& [from, to] : form == ComicForm::volume ? gaps.volumes : gaps.issues) {
            // The nearest comic before the run, or the first one after it, by its number.
            std::optional<std::size_t> before;
            std::optional<std::size_t> after;

            for (const auto& [row, one] : held) {
                if (one.form != form) continue;

                if (std::atoi(one.number.c_str()) < from) before = down ? std::min(before.value_or(row), row) : std::max(before.value_or(row), row);
                else after = down ? std::max(after.value_or(row), row) : std::min(after.value_or(row), row);
            }

            const std::size_t at = down ? (before ? *before : *after + 1) : (before ? *before + 1 : *after);

            rows.emplace_back(at, Row{.entry = {}, .place = Place{Place::Kind::missing, gap_said(form, from, to), {}, false, {}, {}, gap_numbers(form, from, to)}});
        }

    std::stable_sort(rows.begin(), rows.end(), [](const auto& one, const auto& other) { return one.first < other.first; });

    // Laid from the last, so that the places of those before stay.
    for (std::size_t at = rows.size(); at > 0; --at) made.insert(made.begin() + static_cast<std::ptrdiff_t>(rows[at - 1].first), std::move(rows[at - 1].second));
}

// Notes for every row of an entry the stage of the operation that works on it or on a folder it
// lies in (the first such operation), for `occupied_at`.
void FolderCard::Rows::mark_occupied() {
    occupied_rows_.assign(rows_.size(), std::nullopt);

    if (occupied_.empty()) return;

    for (std::size_t at = 0; at < rows_.size(); ++at) {
        const Row& row = rows_[at];

        if (row.up || row.volume || row.place || row.pending) continue;

        const auto found = std::find_if(occupied_.begin(), occupied_.end(), [&row](const Occupied& taken) { return row.entry.where.within(taken.where); });

        if (found != occupied_.end()) occupied_rows_[at] = found->stage;
    }
}

// Puts the row of a folder (or a file, as `type` says) still to be named (`Row::pending`, empty) at
// `at`, the one there was taken away first; none takes it away. The views hear the row come and go.
void FolderCard::Rows::pend(std::optional<std::size_t> at, tal::fs::Type type) {
    if (pending_) {
        const std::size_t was = *pending_;

        pending_.reset();
        rows_.erase(rows_.begin() + static_cast<std::ptrdiff_t>(was));
        mark_occupied();
        tell(tal::Changes{tal::Changes::Kind::removed, was, 1});
    }

    if (!at) return;

    const std::size_t row = std::min(*at, rows_.size());
    Row made;

    made.entry.type = type;
    made.pending = true;
    rows_.insert(rows_.begin() + static_cast<std::ptrdiff_t>(row), std::move(made));
    pending_ = row;
    mark_occupied();
    tell(tal::Changes{tal::Changes::Kind::inserted, row, 1});
}

// The row `row`.
const FolderCard::Rows::Row& FolderCard::Rows::at(std::size_t row) const { return rows_[row]; }

// How many rows there are.
std::size_t FolderCard::Rows::rows() const { return rows_.size(); }

// The cell `column` of the row `row` (`entry_as_read`), every one in the part "recalled" while
// the rows are the memory's.
tal::Entry FolderCard::Rows::entry(std::size_t row, std::size_t column) const {
    tal::Entry made = entry_as_read(row, column);

    if (recalled_) made.part = "recalled";

    return made;
}

// The text of the row `row` in the column `column`. The rows of a folder card: the way up (".."),
// on a root to this computer, then the entries in the card's order. The columns are the name
// (folders in the part "folder", entries cut to the clipboard and members of an archive that cannot
// be unpacked in the part "cut", entries carried away with the mouse in the part "source", what the
// card's filter finds marked "hit"; an entry of the trash by the name it had, one of a library's
// trash past its days in the part "warn"), then those the card shows (`Columns`): where an entry of
// the trash was (in the part "hint", as the card says it) and when it was thrown away (past the
// days in the part "warn"), what becomes of an entry sent somewhere by the line of the card
// ("clash" when it is already there, "bad" when it cannot go, "hint" while it is not known or when
// it is passed over) or the new name of one renamed ("fresh" when it is another, "hint" when it is
// not, "bad" when it is wrong; in a narrow card in place of the name), the size (for a folder what
// it holds once weighed, "weighing…" while it is, else "<DIR>"; all that a folder of the trash
// holds; in units, or in bytes with the digits grouped when `bytes`), what a member of an archive
// takes packed (when the archive tells it), the day of the last change, the day of birth (nothing
// where the system keeps none), the attributes (the rights as rwxr-xr-x where the system gives
// them, else R, H and S for read-only, hidden and system, "-" for each not set) and why a member of
// an archive cannot be unpacked (in the part "hint"). A row of a volume (in the view of this
// computer) has the place, the label, the free room, the size and the fill. Every view of the card
// shows these same rows.
tal::Entry FolderCard::Rows::entry_as_read(std::size_t row, std::size_t column) const {
    const Row& one = rows_[row];
    const bool folder = one.up || keep_folder_cards(one.entry);

    if (one.place && one.place->kind == Place::Kind::missing) return tal::Entry{column == 1 ? one.place->text : column == 3 ? one.place->note : std::string{}, "hint", {}, column == 1 ? tal::Elide::end : tal::Elide::none, false};

    if (one.place) return placed(*one.place, column);

    if (one.difference != nullptr) return differing(*one.difference, column);

    if (one.pending) return tal::Entry{std::string{}, column == (recognition_ != nullptr ? 1U : 0U) ? "folder" : "", {}, tal::Elide::none, false};

    if (recognition_ != nullptr && !one.volume) {
        if (column == 0) {
            const Recognized* known = one.up ? nullptr : recognition_->of(one.entry.where.name());

            const std::string twinned = known != nullptr && !known->twin.empty() ? std::string{twin_sign} : std::string{};

            if (known != nullptr && known->standing == Standing::placed && folder && known->comics && known->albums == 0 && !comic_gaps(comics_of(*known)).empty()) return tal::Entry{"!", "state", {}, tal::Elide::none, false};

            return tal::Entry{known != nullptr ? std::string{standing_sign(known->standing)} + twinned : std::string{}, "state", {}, tal::Elide::none, false};
        }

        if (column >= 2) return shelved(one, column);

        --column;
    }

    if (one.volume) {
        const bool known = one.volume->total != 0;

        switch (column) {
            case 0: {
                const std::string where = one.volume->where.text();

                if (one.volume->label.empty()) return tal::Entry{where, "folder", {}, tal::Elide::end, false};

                return tal::Entry{where + " " + one.volume->label, {}, {tal::Mark{0, where.size(), "folder", {}}}, tal::Elide::end, false};
            }
            case 1: return tal::Entry{known ? filled(*one.volume) + " " + used_said(*one.volume) : std::string{}, "fill", {}, tal::Elide::end, false};
            case 2: return tal::Entry{known ? tal::text::size(one.volume->free) : std::string{}, {}, {}, tal::Elide::none, false};
            case 3: return tal::Entry{known ? tal::text::size(one.volume->total) : std::string{}, {}, {}, tal::Elide::none, false};
            default: return tal::Entry{};
        }
    }

    switch (column) {
        case 0: {
            const bool gone = !one.up && cut_.contains(compared(one.entry.where));
            const bool away = !one.up && carried_.contains(compared(one.entry.where));
            const bool occupied = occupied_at(row).has_value();

            const std::string name = one.up ? said::folder::up() : one.binned ? std::string{one.binned->trashed.from.name()} : std::string{one.entry.where.name()};

            const bool refused = one.member && one.member->refusal != tal::archive::Refusal::none;

            if (columns_.renamed && one.outcome) return tal::Entry{one.outcome->said, std::string{toned(one.outcome->tone)}, {}, tal::Elide::end, false};

            return tal::Entry{name, occupied ? "occupied" : away ? "source" : gone || refused ? "cut" : one.aged ? "warn" : folder ? "folder" : "", one.up ? std::vector<tal::Mark>{} : filter_.found(name).value_or(std::vector<tal::Mark>{}),
                              tal::Elide::end, false};
        }
        default: break;
    }

    switch (column_at(column)) {
        case Column::origin: return tal::Entry{one.origin, "hint", {}, tal::Elide::middle, false};
        case Column::hit: return one.hit ? tal::Entry{one.hit->line, {}, one.hit->marks, tal::Elide::end, false} : tal::Entry{};
        case Column::outcome: {
            if (!one.outcome) return tal::Entry{};

            return tal::Entry{one.outcome->said, std::string{toned(one.outcome->tone)}, {}, tal::Elide::end, false};
        }
        case Column::thrown: return tal::Entry{one.binned ? tal::text::date(one.binned->thrown, tal::text::Style::stamp) : std::string{}, one.aged ? "warn" : "", {}, tal::Elide::none, false};
        case Column::size: {
            const auto sized = [this](std::uint64_t bytes) { return bytes_ ? tal::text::number(static_cast<double>(bytes), 0) : tal::text::size(bytes); };

            if (!folder || one.binned) return tal::Entry{sized(one.entry.size), {}, {}, tal::Elide::none, false};

            if (!one.weight) return tal::Entry{said::folder::dir(), {}, {}, tal::Elide::none, false};

            return tal::Entry{*one.weight ? sized(**one.weight) : said::tree::weighing(), {}, {}, tal::Elide::none, false};
        }
        case Column::packed: {
            const bool known = !folder && one.member && one.member->packed > 0;
            const std::string packed = known ? (bytes_ ? tal::text::number(static_cast<double>(one.member->packed), 0) : tal::text::size(one.member->packed)) : std::string{};

            return tal::Entry{packed, {}, {}, tal::Elide::none, false};
        }
        case Column::note: {
            const bool refused = one.member && one.member->refusal != tal::archive::Refusal::none;

            return tal::Entry{refused ? "⊘ " + refusal_said(one.member->refusal) : std::string{}, "hint", {}, tal::Elide::end, false};
        }
        case Column::modified: return tal::Entry{one.up ? std::string{} : tal::text::date(one.entry.modified, tal::text::Style::date), {}, {}, tal::Elide::none, false};
        case Column::created: {
            const bool known = !one.up && one.entry.created.has_value();

            return tal::Entry{known ? tal::text::date(*one.entry.created, tal::text::Style::date) : std::string{}, {}, {}, tal::Elide::none, false};
        }
        case Column::attributes: return tal::Entry{one.up ? std::string{} : attributed(one.entry), {}, {}, tal::Elide::none, false};
    }

    return tal::Entry{};
}

// The difference `one` of two folders in the column `column`: its place (a folder in the part
// "folder"), then what it is here (when it was changed and how big it is), the sign of where it
// goes and what it is there; in a narrow card the sign and what it is there in words.
tal::Entry FolderCard::Rows::differing(const Difference& one, std::size_t column) const {
    const auto cell = [](std::string text, std::string part, tal::Elide elide) { return tal::Entry{std::move(text), std::move(part), {}, elide, false}; };
    const tal::fs::Entry& shown = one.here ? *one.here : *one.there;

    if (column == 0) return cell(place_text(one), keep_folder_cards(shown) ? "folder" : "", tal::Elide::middle);

    if (column == (columns_.compared_narrow ? 1U : 3U)) return cell(course_sign(one), std::string{course_part(one)}, tal::Elide::none);

    if (columns_.compared_narrow) return cell(there_text(one), std::string{course_part(one)}, tal::Elide::end);

    SideText side = side_text(one, column < 3 ? FolderSide::here : FolderSide::there);

    return cell(column == 1 || column == 4 ? std::move(side.when) : std::move(side.size), std::move(side.part), tal::Elide::none);
}

// The text of the place of the network `one` in the column `column` of this computer: a
// heading in the part "group"; a share as it is written, connected or remembered, the latter
// with what Enter does; a server, with what Enter does; the row that adds a place; a folder by its
// path, and the trash by how much it holds.
tal::Entry FolderCard::Rows::placed(const Place& one, std::size_t column) {
    const auto plain = [](std::string text, std::string part = {}) { return tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}; };

    switch (one.kind) {
        case Place::Kind::heading: return column == 0 ? plain(one.text, "group") : tal::Entry{};
        case Place::Kind::adding: return column == 0 ? plain(one.text, "folder") : tal::Entry{};
        case Place::Kind::server:
            if (column == 0) return plain(one.text, "folder");
            if (column == 1) return plain(said::folder::server() + " · " + said::folder::lists(), "hint");

            return tal::Entry{};
        case Place::Kind::share:
            if (column == 0) return plain(one.text, "folder");
            if (column == 1) return plain(one.connected ? said::folder::connected() : said::folder::remembered() + " · " + said::folder::connects(), "hint");

            return tal::Entry{};
        case Place::Kind::known:
        case Place::Kind::favourite:
        case Place::Kind::frequent:
            if (column == 0) return plain(one.text, "folder");
            if (column == 1) return plain(one.where.text(), "hint");

            return tal::Entry{};
        case Place::Kind::trash:
            if (column == 0) return plain(one.text, "folder");
            if (column == 1) return plain(one.note, "hint");

            return tal::Entry{};
        case Place::Kind::missing: break;
    }

    return tal::Entry{};
}

// What the column `column` (from 1, after the name) of the rows shows, of those shown.
FolderCard::Rows::Column FolderCard::Rows::column_at(std::size_t column) const {
    std::vector<Column> shown;

    if (columns_.origin) shown.push_back(Column::origin);

    if (columns_.hit) shown.push_back(Column::hit);

    if (columns_.outcome) shown.push_back(Column::outcome);

    if (columns_.thrown) shown.push_back(Column::thrown);

    if (columns_.size) shown.push_back(Column::size);

    if (columns_.packed) shown.push_back(Column::packed);

    if (columns_.modified) shown.push_back(Column::modified);

    if (columns_.created) shown.push_back(Column::created);

    if (columns_.attributes) shown.push_back(Column::attributes);

    if (columns_.note) shown.push_back(Column::note);

    return column - 1 < shown.size() ? shown[column - 1] : Column::attributes;
}

// What the recognition gives `one` in the column `column` of a library (`shelf_text`); a title to
// be decided with "?".
tal::Entry FolderCard::Rows::shelved(const Row& one, std::size_t column) const {
    const Recognized* known = one.up ? nullptr : recognition_->of(one.entry.where.name());

    if (known == nullptr || known->name.title.empty()) return tal::Entry{};

    const Holding holding = recognition_->library().holding;
    const std::vector<Order> orders = column_orders(holding, {});
    const Order by = column < orders.size() ? orders[column] : Order::name;

    if (!shelf_order(by)) return tal::Entry{};

    std::string text = shelf_text(*known, holding, by);

    if (by == Order::title && known->standing == Standing::deciding) text = said::shelf::undecided(text);

    return tal::Entry{std::move(text), column == 2 ? "" : "hint", {}, column == 2 || (holding == Holding::comics && by == Order::extent) ? tal::Elide::end : tal::Elide::none, false};
}

// The order each column of a card sorts by, as it shows them: in a library (`library`) the state
// and the name by the name, then what the recognition gives (the title, the year and the length of
// films; the artist and album, the year, the tracks and the formats of music; when memories were
// taken, what they hold and their formats; the author and title, the series, who reads it or the
// year, the length or the files and the formats of books; the series and title, the number, the
// year, the volumes or the pages and the formats of comics); elsewhere the sign and the name by the
// name, then the size, the day of change and the day of birth as shown (`shown`); the attributes do
// not sort.
std::vector<Order> column_orders(std::optional<Holding> library, const Columns& shown) {
    if (library == Holding::films) return {Order::name, Order::name, Order::title, Order::year, Order::extent};

    if (library == Holding::music) return {Order::name, Order::name, Order::title, Order::year, Order::extent, Order::format};

    if (library == Holding::memories) return {Order::name, Order::name, Order::title, Order::extent, Order::format};

    if (library == Holding::audiobooks) return {Order::name, Order::name, Order::title, Order::series, Order::narrator, Order::extent, Order::format};

    if (library == Holding::ebooks) return {Order::name, Order::name, Order::title, Order::series, Order::year, Order::extent, Order::format};

    if (library == Holding::comics) return {Order::name, Order::name, Order::title, Order::series, Order::year, Order::extent, Order::format};

    std::vector<Order> made{Order::name, Order::name};

    if (shown.origin) made.push_back(Order::origin);

    if (shown.thrown) made.push_back(Order::thrown);

    if (shown.size) made.push_back(Order::size);

    if (shown.modified) made.push_back(Order::modified);

    if (shown.created) made.push_back(Order::created);

    return made;
}

// The order of the column after the first that sorts by `now` among `orders` (`column_orders`),
// passing those that sort as it does; after the last, the first; the first when none sorts by `now`.
Order order_after(const std::vector<Order>& orders, Order now) {
    const auto at = std::find(orders.begin(), orders.end(), now);

    if (at == orders.end()) return orders.empty() ? now : orders.front();

    const auto next = std::find_if(at, orders.end(), [now](Order one) { return one != now; });

    return next != orders.end() ? *next : orders.front();
}

// The title of the column that sorts by `by`, in a library of `library` or among files.
std::string order_title(Order by, std::optional<Holding> library) {
    switch (by) {
        case Order::name: return said::folder::name();
        case Order::size: return said::folder::size();
        case Order::modified: return said::folder::modified();
        case Order::created: return said::folder::created();
        case Order::title: return library == Holding::comics ? said::comics::column() : library && of_books(*library) ? said::shelf::book() : library == Holding::music ? said::shelf::album() : library == Holding::memories ? said::shelf::taken() : said::shelf::title();
        case Order::year: return said::shelf::year();
        case Order::extent: return library == Holding::comics ? said::comics::extent() : library == Holding::ebooks ? said::shelf::files() : library == Holding::music ? said::shelf::count() : library == Holding::memories ? said::shelf::extent() : said::shelf::length();
        case Order::format: return said::shelf::format();
        case Order::origin: return said::folder::origin();
        case Order::thrown: return said::folder::thrown();
        case Order::series: return library == Holding::comics ? said::comics::number() : said::shelf::series();
        case Order::narrator: return said::shelf::narrator();
    }

    return said::folder::name();
}

// What the recognition `known` gives in a library of `holding` for the order `by`: the title (of an
// album of music its artist and title; of memories when they were taken), the year (a run of years
// as "1989–2013"), the length or the count (`length`) and the formats; of a book its author and
// title, its series with the volume and who reads it; of a comic its number, and of one lying loose
// in the library its series before its title, of a series of them what it misses; nothing for an
// order of the disk.
std::string shelf_text(const Recognized& known, Holding holding, Order by) {
    const Named& name = known.name;

    if (known.comics && known.albums == 0) {
        const std::vector<Comic> all = comics_of(known);
        const bool alone = all.size() == 1 && known.now == known.comics->all.front().from;

        if (by == Order::title && alone && !all.front().title.empty() && known.now.find('/') == std::string::npos) return all.front().series + " – " + all.front().title;

        if (by == Order::series) return alone ? number_said(all.front()) : std::string{};

        if (by == Order::extent && !alone)
            if (const std::string missing = gaps_said(comic_gaps(all)); !missing.empty()) return known.length + " · " + missing;
    }

    switch (by) {
        case Order::title: return (holding == Holding::music || of_books(holding)) && known.albums == 0 && !known.artist.empty() ? known.artist + " – " + name.title : name.title;
        case Order::year:
            if (!name.year) return {};

            return std::to_string(*name.year) + (name.last_year ? "–" + std::to_string(*name.last_year) : std::string{});
        case Order::extent: return known.length;
        case Order::format: return known.format;
        case Order::series: return known.book ? known.book->series + (known.book->volume.empty() ? "" : " " + known.book->volume) : std::string{};
        case Order::narrator: return known.book ? known.book->narrator : std::string{};
        case Order::name:
        case Order::size:
        case Order::modified:
        case Order::created:
        case Order::origin:
        case Order::thrown: break;
    }

    return {};
}

// The key by which the text `shown` of a column sorts, its keys compared as bytes: a clock ("1:58",
// "58:00", "1:02:03") before any other text, the clocks by their value with the groups aligned from
// the right; another text as `collation` orders it (numbers by value, "9 tracks" before "12
// tracks"). An empty text has an empty key.
std::string shown_key(std::string_view shown, const tal::text::Collation& collation) {
    if (shown.empty()) return {};

    const bool clock = std::isdigit(static_cast<unsigned char>(shown.front())) != 0 && std::isdigit(static_cast<unsigned char>(shown.back())) != 0 &&
                       std::all_of(shown.begin(), shown.end(), [](char one) { return one == ':' || std::isdigit(static_cast<unsigned char>(one)) != 0; }) &&
                       shown.find("::") == std::string_view::npos && shown.find(':') != std::string_view::npos;

    if (!clock) return "\x02" + collation.key(shown);

    std::vector<std::string> groups;

    for (std::size_t from = 0; from <= shown.size();) {
        const std::size_t to = std::min(shown.find(':', from), shown.size());
        std::string group{shown.substr(from, to - from)};

        group.erase(0, std::min(group.find_first_not_of('0'), group.size()));
        groups.push_back(std::string(group.size() < 12 ? 12 - group.size() : 0, '0') + group);
        from = to + 1;
    }

    std::string made = "\x01";

    for (std::size_t pad = groups.size(); pad < 4; ++pad) made += std::string(12, '0');

    for (const std::string& group : groups) made += group;

    return made;
}

}
