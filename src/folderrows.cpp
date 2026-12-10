#include "folderrows.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "tal/text.hpp"

#include "info.hpp"
#include "said.hpp"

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

}

// Whether `one` is a folder or a link to one.
bool foldered(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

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
    told(tal::Changes{tal::Changes::Kind::reset});
}

// Shows the rows as `one` recognizes them, in the columns of a library (the state first), or as
// plain entries without it.
void FolderCard::Rows::recognized(std::shared_ptr<const Recognition> one) { recognition_ = std::move(one); }

// Every row told changed, as the recognition went on.
void FolderCard::Rows::retold() {
    if (!rows_.empty()) told(tal::Changes{tal::Changes::Kind::changed, 0, rows_.size()});
}

// The name of the row `row`, as the column of names shows it; on this computer a drive and a folder
// go by their paths, two folders of one name being told apart.
std::string FolderCard::Rows::named(std::size_t row) const {
    const Row& one = rows_[row];

    if (one.volume) return one.volume->where.text();

    if (one.place && !one.place->where.empty()) return one.place->where.text();

    return entry(row, recognition_ != nullptr && !one.place ? 1 : 0).text;
}

// The entries cut to the clipboard, as the system compares their paths (`compared`); every row
// is told changed when they change.
void FolderCard::Rows::cut(std::set<std::string> paths) {
    if (paths == cut_) return;

    cut_ = std::move(paths);

    if (!rows_.empty()) told(tal::Changes{tal::Changes::Kind::changed, 0, rows_.size()});
}

// Puts the row of a folder still to be named (`Row::pending`, empty) at `at`, the one there was
// taken away first; none takes it away. The views hear the row come and go.
void FolderCard::Rows::pend(std::optional<std::size_t> at) {
    if (pending_) {
        const std::size_t was = *pending_;

        pending_.reset();
        rows_.erase(rows_.begin() + static_cast<std::ptrdiff_t>(was));
        told(tal::Changes{tal::Changes::Kind::removed, was, 1});
    }

    if (!at) return;

    const std::size_t row = std::min(*at, rows_.size());
    Row made;

    made.entry.type = tal::fs::Type::folder;
    made.pending = true;
    rows_.insert(rows_.begin() + static_cast<std::ptrdiff_t>(row), std::move(made));
    pending_ = row;
    told(tal::Changes{tal::Changes::Kind::inserted, row, 1});
}

// The row `row`.
const FolderCard::Rows::Row& FolderCard::Rows::at(std::size_t row) const { return rows_[row]; }

// How many rows there are.
std::size_t FolderCard::Rows::rows() const { return rows_.size(); }

// The text of the row `row` in the column `column`. The rows of a folder card: the way up (".."),
// on a root to this computer, then the entries in the card's order. The columns are the name
// (folders in the part "folder", entries cut to the clipboard in the part "cut", what the card's
// filter finds marked "hit"), then those the card shows (`Columns`): the size ("<DIR>" for a
// folder; in units, or in bytes with the digits grouped when `bytes`), the day of the last change,
// the day of birth (nothing where the system keeps none) and the attributes (the rights as
// rwxr-xr-x where the system gives them, else R, H and S for read-only, hidden and system, "-" for
// each not set). A row of a volume (in the view of this computer) has the place, the label, the
// free room, the size and the fill. Every view of the card shows these same rows.
tal::Entry FolderCard::Rows::entry(std::size_t row, std::size_t column) const {
    const Row& one = rows_[row];
    const bool folder = one.up || foldered(one.entry);

    if (one.place) return placed(*one.place, column);

    if (one.pending) return tal::Entry{std::string{}, column == (recognition_ != nullptr ? 1U : 0U) ? "folder" : "", {}, tal::Elide::none, false};

    if (recognition_ != nullptr && !one.volume) {
        if (column == 0) {
            const Recognized* known = one.up ? nullptr : recognition_->of(one.entry.where.name());

            const std::string twinned = known != nullptr && !known->twin.empty() ? std::string{twin_sign} : std::string{};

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

            const std::string name = one.up ? said::folder::up() : std::string{one.entry.where.name()};

            return tal::Entry{name, gone ? "cut" : folder ? "folder" : "", one.up ? std::vector<tal::Mark>{} : filter_.found(name).value_or(std::vector<tal::Mark>{}),
                              tal::Elide::end, false};
        }
        default: break;
    }

    switch (column_at(column)) {
        case Column::size: {
            const std::string size = bytes_ ? tal::text::number(static_cast<double>(one.entry.size), 0) : tal::text::size(one.entry.size);

            return tal::Entry{folder ? said::folder::dir() : size, {}, {}, tal::Elide::none, false};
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

// The text of the place of the network `one` in the column `column` of this computer: a
// heading in the part "group"; a share as it is written, connected or remembered, the latter
// with what Enter does; a server, with what Enter does; the row that adds a place.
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
    }

    return tal::Entry{};
}

// What the column `column` (from 1, after the name) of the rows shows, of those shown.
FolderCard::Rows::Column FolderCard::Rows::column_at(std::size_t column) const {
    std::vector<Column> shown;

    if (columns_.size) shown.push_back(Column::size);

    if (columns_.modified) shown.push_back(Column::modified);

    if (columns_.created) shown.push_back(Column::created);

    if (columns_.attributes) shown.push_back(Column::attributes);

    return column - 1 < shown.size() ? shown[column - 1] : Column::attributes;
}

// The title, the year and the length the recognition gives `one` in the column `column` of a
// library; a title to be decided with "?". In a library of music the title of an album is its
// artist and title, the length its tracks (an artist's, its albums), and the formats follow. In one
// of memories the title is when it was taken (a folder's, the days), then the length of a recording
// (a folder's, how many memories it holds) and the format, without the year.
tal::Entry FolderCard::Rows::shelved(const Row& one, std::size_t column) const {
    const Recognized* known = one.up ? nullptr : recognition_->of(one.entry.where.name());

    if (known == nullptr || known->name.title.empty()) return tal::Entry{};

    const Named& name = known->name;
    std::string text;

    const bool music = recognition_->library().holding == Holding::music;
    const bool memories = recognition_->library().holding == Holding::memories;
    const std::string title = music && known->albums == 0 && !known->artist.empty() ? known->artist + " – " + name.title : name.title;

    if (column == 2) text = known->standing == Standing::deciding ? said::shelf::undecided(title) : title;
    else if (memories && column == 3) text = known->length;
    else if (memories && column == 4) text = known->format;
    else if (column == 3 && name.year) text = std::to_string(*name.year) + (name.last_year ? "–" + std::to_string(*name.last_year) : std::string{});
    else if (column == 4) text = known->length;
    else if (column == 5) text = known->format;

    return tal::Entry{std::move(text), column == 2 ? "" : "hint", {}, column == 2 ? tal::Elide::end : tal::Elide::none, false};
}

}
