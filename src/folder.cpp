#include "folder.hpp"

#include <algorithm>
#include <cmath>
#include <array>
#include <cstdlib>
#include <compare>
#include <string_view>
#include <utility>

#include "tal/crypto.hpp"
#include "tal/layout.hpp"
#include "tal/trouble.hpp"
#include "tal/views.hpp"

#include "carried.hpp"
#include "info.hpp"
#include "options.hpp"
#include "said.hpp"
#include "shelving.hpp"

namespace twa {

using namespace std::chrono_literals;

namespace {

// How often the view of this computer reads the volumes again.
constexpr auto measuring = 2s;

// The frames of the spinner of a slow read, one every tenth of a second.
constexpr std::array<std::string_view, 10> spinning{"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};

// The cells of the fill of a volume in the view of this computer.
constexpr int fill_cells = 10;

// Whether `one` and `other` are the same volumes, each as the system tells it.
bool same_volumes(const std::vector<tal::fs::Volume>& one, const std::vector<tal::fs::Volume>& other) {
    const auto same = [](const tal::fs::Volume& was, const tal::fs::Volume& now) {
        return was.where.text() == now.where.text() && was.source == now.source && was.label == now.label && was.format == now.format && was.remote == now.remote &&
               was.removable == now.removable && was.total == now.total && was.free == now.free;
    };

    return std::equal(one.begin(), one.end(), other.begin(), other.end(), same);
}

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

// A column that takes the focus, so that the keys come to the view of a notice without answers.
class Notice : public tal::Column {
public:
    Notice() : tal::Column(1) { focusable(true); }
};

// Whether `one` and `other` are the same share of the same server, in any case of letters.
bool same_share(const tal::fs::Share& one, const tal::fs::Share& other) {
    const auto lowered = [](std::string text) {
        for (char& letter : text)
            if (letter >= 'A' && letter <= 'Z') letter = static_cast<char>(letter - 'A' + 'a');

        return text;
    };

    return lowered(one.server) == lowered(other.server) && lowered(one.name) == lowered(other.name);
}

// Takes the children of `one` out of it, kept alive in what comes back: one of them may be
// telling an event that led here, so they go only at the next change.
std::vector<std::shared_ptr<tal::Node>> emptied(tal::Node& one) {
    std::vector<std::shared_ptr<tal::Node>> made;

    while (!one.children().empty()) made.push_back(one.children().remove(*one.children().begin()));

    return made;
}

// The signs of the switches of the filter's options: a mask, an expression, case, marks,
// inverted, folders stay.
constexpr std::array<std::string_view, 6> signs{"*?", ".*", "Aa", "ąa", "!", "▤"};

// Whether `one` is a folder or a link to one.
bool foldered(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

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

// A path as the system compares it: as it stands, on Windows regardless of letter case.
std::string compared(const tal::Path& one) {
#ifdef _WIN32
    return tal::text::folded(one.stored());
#else
    return std::string{one.stored()};
#endif
}

// The name of an order in the layout's record.
std::string_view order_name(Order one) {
    switch (one) {
        case Order::size: return "size";
        case Order::modified: return "modified";
        case Order::name: break;
    }

    return "name";
}

}

// The rows of a folder card: the way up (".."), on a root to this computer, then the entries in the
// card's order. The columns are the name (folders in the part "folder", entries cut to the
// clipboard in the part "cut", what the card's filter finds marked "hit"), then those the card
// shows (`Columns`): the size ("<DIR>" for a folder; in units, or in bytes with the digits grouped
// when `bytes`), the day of the last change, the day of birth (nothing where the system keeps
// none) and the attributes (the rights as rwxr-xr-x where the system gives them, else R, H and S
// for read-only, hidden and system, "-" for each not set). A row of a volume (in the view of this
// computer) has the place, the label, the free room, the size and the fill. Every view of the card
// shows these same rows.
class FolderCard::Rows : public tal::Model {
public:
    struct Row {
        tal::fs::Entry entry;
        bool up = false;
        std::optional<tal::fs::Volume> volume;
        std::optional<Place> place{};
    };

    // Shows `made` in place of what it showed, the names marked where `filter` finds its text, in
    // the columns `columns`, the sizes in bytes when `bytes`.
    void reset(std::vector<Row> made, Filter filter, Columns columns, bool bytes) {
        rows_ = std::move(made);
        filter_ = std::move(filter);
        columns_ = columns;
        bytes_ = bytes;
        told(tal::Changes{tal::Changes::Kind::reset});
    }

    // Shows the rows as `one` recognizes them, in the columns of a library (the state first), or as
    // plain entries without it.
    void recognized(std::shared_ptr<const Recognition> one) { recognition_ = std::move(one); }

    // Every row told changed, as the recognition went on.
    void retold() {
        if (!rows_.empty()) told(tal::Changes{tal::Changes::Kind::changed, 0, rows_.size()});
    }

    // The name of the row `row`, as the column of names shows it.
    [[nodiscard]] std::string named(std::size_t row) const { return entry(row, recognition_ != nullptr && !rows_[row].place && !rows_[row].volume ? 1 : 0).text; }

    // The entries cut to the clipboard, as the system compares their paths (`compared`); every row
    // is told changed when they change.
    void cut(std::set<std::string> paths) {
        if (paths == cut_) return;

        cut_ = std::move(paths);

        if (!rows_.empty()) told(tal::Changes{tal::Changes::Kind::changed, 0, rows_.size()});
    }

    // The row `row`.
    [[nodiscard]] const Row& at(std::size_t row) const { return rows_[row]; }

    // How many rows there are.
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    // The text of the row `row` in the column `column`.
    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const Row& one = rows_[row];
        const bool folder = one.up || foldered(one.entry);

        if (one.place) return placed(*one.place, column);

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
                case 0: return tal::Entry{one.volume->where.text(), "folder", {}, tal::Elide::end, false};
                case 1: return tal::Entry{one.volume->label, {}, {}, tal::Elide::end, false};
                case 2: return tal::Entry{known ? tal::text::size(one.volume->free) : std::string{}, {}, {}, tal::Elide::none, false};
                case 3: return tal::Entry{known ? tal::text::size(one.volume->total) : std::string{}, {}, {}, tal::Elide::none, false};
                default: return tal::Entry{filled(*one.volume), "fill", {}, tal::Elide::none, false};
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

private:
    enum class Column { size, modified, created, attributes };

    // The text of the place of the network `one` in the column `column` of this computer: a
    // heading in the part "group"; a share as it is written, connected or remembered, the latter
    // with what Enter does; a server, with what Enter does; the row that adds a place.
    [[nodiscard]] static tal::Entry placed(const Place& one, std::size_t column) {
        const auto plain = [](std::string text, std::string part = {}) { return tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}; };

        switch (one.kind) {
            case Place::Kind::heading: return column == 0 ? plain(one.text, "group") : tal::Entry{};
            case Place::Kind::adding: return column == 0 ? plain(one.text, "folder") : tal::Entry{};
            case Place::Kind::server:
                if (column == 0) return plain(one.text, "folder");
                if (column == 1) return plain(said::folder::server());
                if (column == 4) return plain(said::folder::lists(), "hint");

                return tal::Entry{};
            case Place::Kind::share:
                if (column == 0) return plain(one.text, "folder");
                if (column == 1) return plain(one.connected ? said::folder::connected() : said::folder::remembered());
                if (column == 4 && !one.connected) return plain(said::folder::connects(), "hint");

                return tal::Entry{};
        }

        return tal::Entry{};
    }

    // What the column `column` (from 1, after the name) of the rows shows, of those shown.
    [[nodiscard]] Column column_at(std::size_t column) const {
        std::vector<Column> shown;

        if (columns_.size) shown.push_back(Column::size);

        if (columns_.modified) shown.push_back(Column::modified);

        if (columns_.created) shown.push_back(Column::created);

        if (columns_.attributes) shown.push_back(Column::attributes);

        return column - 1 < shown.size() ? shown[column - 1] : Column::attributes;
    }

    // The title, the year and the length the recognition gives `one` in the column `column` of a
    // library; a title to be decided with "?". In a library of music the title of an album is its
    // artist and title, the length its tracks (an artist's, its albums), and the formats follow.
    [[nodiscard]] tal::Entry shelved(const Row& one, std::size_t column) const {
        const Recognized* known = one.up ? nullptr : recognition_->of(one.entry.where.name());

        if (known == nullptr || known->name.title.empty()) return tal::Entry{};

        const Named& name = known->name;
        std::string text;

        const bool music = recognition_->library().holding == Holding::music;
        const std::string title = music && known->albums == 0 && !known->artist.empty() ? known->artist + " – " + name.title : name.title;

        if (column == 2) text = known->standing == Standing::deciding ? said::shelf::undecided(title) : title;
        else if (column == 3 && name.year) text = std::to_string(*name.year) + (name.last_year ? "–" + std::to_string(*name.last_year) : std::string{});
        else if (column == 4) text = known->length;
        else if (column == 5) text = known->format;

        return tal::Entry{std::move(text), column == 2 ? "" : "hint", {}, column == 2 ? tal::Elide::end : tal::Elide::none, false};
    }

    std::vector<Row> rows_;
    std::shared_ptr<const Recognition> recognition_;
    Columns columns_;
    bool bytes_ = false;
    std::set<std::string> cut_;
    Filter filter_;
};

// A card of `folder` through `files`: its entries in the order `sorting` says, the cursor on
// `cursor` once read when it names an entry, the marks, and the history of the folders shown. The
// folder is read in a task; a read that fails leaves the card where it was, with the trouble. The
// folder shown is watched, and read again when it changes, the cursor and the marks kept by name.
// The card tells `Moved` when the cursor moves (or the rows change under it), `Remarked` when the
// marks change, `Restated` when a read begins or ends or the order changes, `Retitled` when it
// shows another folder, `Filtered` when it is given a filter. It shows only what its filter admits
// (`filter`); the filter's text goes when the card shows another folder.
FolderCard::FolderCard(tal::Port<tal::fs::Files> files, tal::Path folder, Sorting sorting, std::optional<std::string> cursor)
    : files_(std::move(files)), folder_(folder), wanted_(folder), sorting_(sorting), rows_(std::make_shared<Rows>()) {
    started(std::move(folder), std::move(cursor), Way::stay, false);
}

// Stops the reads and the watch before the rest goes.
FolderCard::~FolderCard() {
    reads_.cancel();
    measures_.cancel();
    watches_.cancel();
}

// The habit of `folder` kept, or none.
const Habits::Habit* Habits::of(const tal::Path& folder) const {
    for (const Habit& one : kept_)
        if (one.folder.same(folder)) return &one;

    return nullptr;
}

// The habit of `folder`, made first among the folders kept (a new one when there was none); the one
// kept longest ago goes once there are more than `most`.
Habits::Habit& Habits::taken(const tal::Path& folder) {
    Habit made{folder};

    if (const Habit* was = of(folder)) made = *was;

    std::erase_if(kept_, [&folder](const Habit& one) { return one.folder.same(folder); });
    kept_.insert(kept_.begin(), std::move(made));

    if (kept_.size() > most) kept_.resize(most);

    return kept_.front();
}

// The order last chosen by hand in `folder`, when one was.
std::optional<Sorting> Habits::sorting(const tal::Path& folder) const {
    const Habit* one = of(folder);

    return one != nullptr ? one->sorting : std::nullopt;
}

// The columns chosen by hand in `folder`, when they were (else the options' stand there).
std::optional<Columns> Habits::columns(const tal::Path& folder) const {
    const Habit* one = of(folder);

    return one != nullptr ? one->columns : std::nullopt;
}

// Keeps `how` as the order of `folder`, the folder first among those kept.
void Habits::keep(const tal::Path& folder, Sorting how) { taken(folder).sorting = how; }

// Keeps `shown` as the columns of `folder`, the folder first among those kept; none gives the
// folder back to the options' columns, and a folder with nothing of its own left is forgotten.
void Habits::keep(const tal::Path& folder, std::optional<Columns> shown) {
    if (!shown && of(folder) == nullptr) return;

    Habit& one = taken(folder);

    one.columns = shown;

    if (!one.sorting && !one.columns) kept_.erase(kept_.begin());
}

// The habits kept, as the state keeps them, the newest first: each folder with its order and way
// when it has them, and its columns ("size", "modified", "created", "attributes") when it has its
// own.
tal::json::Value Habits::saved() const {
    tal::json::Value made = tal::json::Value::array();

    for (const Habit& habit : kept_) {
        tal::json::Value one = tal::json::Value::object();

        one.put("path", std::string{habit.folder.stored()});

        if (habit.sorting) {
            one.put("sort", std::string{order_name(habit.sorting->by)});
            one.put("down", habit.sorting->down);
        }

        if (habit.columns) {
            tal::json::Value columns = tal::json::Value::array();

            for (const auto& [name, on] : {std::pair{"size", habit.columns->size}, std::pair{"modified", habit.columns->modified}, std::pair{"created", habit.columns->created},
                                           std::pair{"attributes", habit.columns->attributes}})
                if (on) columns.push(std::string{name});

            one.put("columns", std::move(columns));
        }

        made.push(std::move(one));
    }

    return made;
}

// Takes the habits kept from `record` (`saved`), in place of those there were; what is not such a
// record is passed over, and so is a column of a name twa does not know.
void Habits::read(const tal::json::Value& record) {
    kept_.clear();

    if (record.kind() != tal::json::Kind::array) return;

    for (std::size_t at = 0; at < record.size() && kept_.size() < most; ++at) {
        const tal::json::Value& one = record.at(at);
        const tal::json::Value* path = one.kind() == tal::json::Kind::object ? one.find("path") : nullptr;

        if (path == nullptr || path->kind() != tal::json::Kind::string) continue;

        Habit made{tal::Path::restored(path->string())};

        if (const tal::json::Value* by = one.find("sort"); by != nullptr && by->kind() == tal::json::Kind::string) {
            Sorting how;

            if (by->string() == "size") how.by = Order::size;
            else if (by->string() == "modified") how.by = Order::modified;

            if (const tal::json::Value* down = one.find("down"); down != nullptr && down->kind() == tal::json::Kind::boolean) how.down = down->boolean();

            made.sorting = how;
        }

        if (const tal::json::Value* columns = one.find("columns"); columns != nullptr && columns->kind() == tal::json::Kind::array) {
            Columns shown{false, false, false, false};

            for (std::size_t name = 0; name < columns->size(); ++name) {
                const tal::json::Value& column = columns->at(name);

                if (column.kind() != tal::json::Kind::string) continue;

                shown.size = shown.size || column.string() == "size";
                shown.modified = shown.modified || column.string() == "modified";
                shown.created = shown.created || column.string() == "created";
                shown.attributes = shown.attributes || column.string() == "attributes";
            }

            made.columns = shown;
        }

        if (made.sorting || made.columns) kept_.push_back(std::move(made));
    }
}

// Keeps the place of the network `one` (a share, or a server alone), without the rest of its
// path, unless the same server and share are kept already, in any case of letters; whether it was
// kept.
bool Places::add(tal::fs::Share one) {
    one.rest.clear();

    if (std::any_of(kept_.begin(), kept_.end(), [&one](const tal::fs::Share& kept) { return same_share(kept, one); })) return false;

    kept_.push_back(std::move(one));

    return true;
}

// Forgets the place `one`; whether it was kept.
bool Places::remove(const tal::fs::Share& one) {
    const auto found = std::find_if(kept_.begin(), kept_.end(), [&one](const tal::fs::Share& kept) { return same_share(kept, one); });

    if (found == kept_.end()) return false;

    kept_.erase(found);

    return true;
}

// Whether the place `one` is kept.
bool Places::holds(const tal::fs::Share& one) const {
    return std::any_of(kept_.begin(), kept_.end(), [&one](const tal::fs::Share& kept) { return same_share(kept, one); });
}

// The places as they are kept with the state: their addresses, as the system writes them.
tal::json::Value Places::saved() const {
    tal::json::Value made = tal::json::Value::array();

    for (const tal::fs::Share& one : kept_) made.push(tal::fs::written(one));

    return made;
}

// Takes the places kept from `record` (`saved`), in place of those there were; what is not the
// address of a share or a server is passed over.
void Places::read(const tal::json::Value& record) {
    kept_.clear();

    if (record.kind() != tal::json::Kind::array) return;

    for (std::size_t at = 0; at < record.size(); ++at)
        if (record.at(at).kind() == tal::json::Kind::string)
            if (std::optional<tal::fs::Share> one = tal::fs::addressed(record.at(at).string())) (void)add(std::move(*one));
}

// A card out of its record in a layout (`saved`): its id, the folder (an empty one for this
// computer), the order and the entry the cursor stood on. A record that is not such throws
// `Trouble` of kind `malformed`.
std::shared_ptr<FolderCard> FolderCard::restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record) {
    const tal::json::Value* path = record.kind() == tal::json::Kind::object ? record.find("path") : nullptr;

    if (path == nullptr || path->kind() != tal::json::Kind::string) throw tal::Trouble{tal::Kind::malformed, "A folder card without a path."};

    Sorting sorting;

    if (const tal::json::Value* by = record.find("sort"); by != nullptr && by->kind() == tal::json::Kind::string) {
        if (by->string() == "size") sorting.by = Order::size;
        else if (by->string() == "modified") sorting.by = Order::modified;
    }

    if (const tal::json::Value* down = record.find("down"); down != nullptr && down->kind() == tal::json::Kind::boolean) sorting.down = down->boolean();

    std::optional<std::string> cursor;

    if (const tal::json::Value* at = record.find("cursor"); at != nullptr && at->kind() == tal::json::Kind::string) cursor = at->string();

    auto made = std::make_shared<FolderCard>(std::move(files), tal::Path::restored(path->string()), sorting, std::move(cursor));

    made->named_from(record);

    return made;
}

// Takes the habits of the folders from `kept` and keeps them there: a folder shown anew takes its
// order, an order chosen goes there for its folder, and so do columns chosen for it (`columns`).
// This computer shows the places of the network kept in `places` too.
void FolderCard::remember(std::shared_ptr<Habits> kept, std::shared_ptr<Places> places) {
    habits_ = std::move(kept);
    kept_places_ = std::move(places);
}

// The name of the folder shown, the whole path of a root, or "This computer".
std::string FolderCard::title() const {
    if (computer()) return said::folder::computer();

    return folder_.root() || folder_.name().empty() ? folder_.text() : std::string{folder_.name()};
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

// The names of the rows in order, ".." among them (and the places of volumes): what the views show.
std::vector<std::string> FolderCard::names() const {
    std::vector<std::string> made;

    for (std::size_t row = 0; row < rows_->rows(); ++row) made.push_back(rows_->named(row));

    return made;
}

// Puts the cursor on `row` (a view's table moved it), telling `Moved`; a row past the last stands
// for the last. Nothing while the rows are being replaced, when the tables follow the old ones.
void FolderCard::cursor(std::size_t row) {
    if (settling_ || rows_->rows() == 0) return;

    row = std::min(row, rows_->rows() - 1);

    if (row == cursor_) return;

    cursor_ = row;
    moved();
}

// The entry under the cursor; none on ".." or a volume, or in an empty card.
std::optional<tal::fs::Entry> FolderCard::current() const {
    if (rows_->rows() == 0) return std::nullopt;

    const Rows::Row& one = rows_->at(std::min(cursor_, rows_->rows() - 1));

    if (one.up || one.volume) return std::nullopt;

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

// How many entries the card shows (".." and the places of the network of this computer aside).
std::size_t FolderCard::count() const {
    std::size_t many = 0;

    for (std::size_t row = 0; row < rows_->rows(); ++row)
        if (!rows_->at(row).up && !rows_->at(row).place) ++many;

    return many;
}

// How many entries the folder holds, those the filter hides too (volumes, in this computer).
std::size_t FolderCard::total() const {
    if (computer()) return volumes_.size();

    return static_cast<std::size_t>(std::count_if(entries_.begin(), entries_.end(), [this](const tal::fs::Entry& one) { return seen(one); }));
}

// Shows the entries as `how` says from now on: hidden ones or not, folders first or among the
// files, the columns, the sizes in units or in bytes; the cursor and the marks stay on what stays
// shown, and the views take the new columns (`Restated`).
void FolderCard::listing(Listing how) {
    if (how == listing_) return;

    listing_ = how;
    shown(entries_, std::nullopt, true);
    restated();
}

// The sources a library of films shown asks of what its disk does not settle, in their order; none
// asks nothing.
void FolderCard::consult(std::vector<std::shared_ptr<Source>> sources) {
    if (sources == sources_) return;

    sources_ = std::move(sources);

    if (recognition_ != nullptr) recognition_->consult(sources_);
}

// "Ask the sources again": what the library shown is not certain of, asked anew past the answers
// kept.
void FolderCard::ask_again() {
    if (recognition_ != nullptr) recognition_->ask_again();
}

// The columns the folder shown has: its own when they were chosen for it (`Habits`), else the
// options'.
Columns FolderCard::columns() const {
    const std::optional<Columns> own = habits_ != nullptr ? habits_->columns(folder_) : std::nullopt;

    return own.value_or(listing_.columns);
}

// Whether the folder shown has columns of its own.
bool FolderCard::columned() const { return habits_ != nullptr && habits_->columns(folder_).has_value(); }

// Gives the folder shown the columns `own`, kept for it, or none (`own` empty): the options' again.
// The cursor and the marks stay, and the views take the new columns (`Restated`).
void FolderCard::columns(std::optional<Columns> own) {
    if (computer() || habits_ == nullptr) return;

    habits_->keep(folder_, own);
    shown(entries_, std::nullopt, true);
    restated();
}

// Whether `one` is shown as the card shows entries: a hidden or system one only when it shows them.
bool FolderCard::seen(const tal::fs::Entry& one) const { return listing_.hidden || (!one.attributes.hidden && !one.attributes.system); }

// Shows only the entries `one` admits, the cursor and the marks kept on those still shown (a hidden
// entry loses its mark, so that nothing unseen is acted on); tells `Filtered` with its options.
void FolderCard::filter(Filter one) {
    filter_ = std::move(one);
    shown(entries_, std::nullopt, true);

    Filtered told_on{filter_.how()};

    told(told_on);
}

// Shows the folder `to`, the cursor on its first row; the folder shown before goes into the
// history.
void FolderCard::go(tal::Path to) { started(std::move(to), std::nullopt, Way::go, false); }

// Shows the folder above, the cursor on the folder left; from a root, this computer, the cursor on
// that root's volume; nothing in this computer.
void FolderCard::up() {
    if (computer()) return;

    if (folder_.root() || folder_.parent().empty() || folder_.parent().same(folder_)) {
        started(tal::Path{}, folder_.text(), Way::go, false);

        return;
    }

    started(folder_.parent(), std::string{folder_.name()}, Way::go, false);
}

// Shows the folder before in the history, the cursor where it stood there.
void FolderCard::back() { went(-1); }

// Shows the folder after in the history, the cursor where it stood there.
void FolderCard::forward() { went(1); }

// Shows the folder `steps` back (negative) or forward (positive) in the history, the cursor where
// it stood there; the folders passed over stay in the history on the other side. A step past either
// end does nothing.
void FolderCard::went(std::ptrdiff_t steps) {
    const auto many = static_cast<std::size_t>(steps < 0 ? -steps : steps);
    const std::vector<Visit>& side = steps < 0 ? back_ : forward_;

    if (steps == 0 || many > side.size()) return;

    const Visit& target = side[side.size() - many];

    started(target.folder, target.cursor, Way::travel, false, steps);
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
// `cursor` when it is given (one just made or renamed).
void FolderCard::refresh(std::optional<std::string> cursor) { started(folder_, std::move(cursor), Way::stay, true); }

// "Refresh": the folder read again, and in a library what it holds recognized anew from the disk,
// past what was seen of it (`Recognition::start`).
void FolderCard::reread() {
    again_ = true;
    refresh();
}

// How many entries the recognition of a library reads at once, on this computer and on the
// network, from now on.
void FolderCard::reading(Reads how) {
    at_once_ = how;

    if (recognition_ != nullptr) recognition_->reads(how);
}

// In this computer, while no read goes on, reads the volumes again in the background, quietly
// (`measured`): what the system says of the room on them changes with no change to watch.
void FolderCard::measure() {
    if (!computer() || reading_) return;

    measures_.cancel();
    measures_.run(measured(generation_));
}

// Shows the volumes the system gives now, when they are not those shown (one come or gone, the
// room on one changed), the cursor and the marks kept by name; nothing while the read fails, or
// once another read began (`generation`).
tal::Task<void> FolderCard::measured(std::uint64_t generation) {
    std::vector<tal::fs::Volume> volumes;
    bool failed = false;

    try {
        volumes = co_await files_->volumes();
    } catch (const tal::Trouble&) {
        failed = true;
    }

    if (failed || generation != generation_ || reading_ || !computer() || same_volumes(volumes, volumes_)) co_return;

    volumes_ = std::move(volumes);
    shown(entries_, std::nullopt, true);
    restated();
}

// Gives up the read under way: the card stays as it was, or, past the first entries of a folder
// listed a part at a time, with those that came and a word that the list is short.
void FolderCard::stop() {
    if (!reading_ && !listing_more_) return;

    if (listing_more_) trouble_ = said::folder::short_list(folder_.text());

    ++generation_;
    reads_.cancel();
    reading_ = false;
    listing_more_ = false;
    restated();
}

// Orders the rows as `how` says, the cursor and the marks kept, and keeps the order for the folder
// (`remember`); the volumes of this computer keep the order the system gives them.
void FolderCard::sort(Sorting how) {
    if (computer()) return;

    sorting_ = how;

    if (habits_ != nullptr) habits_->keep(folder_, how);

    shown(entries_, std::nullopt, true);
    restated();
}

// Puts the cursor on the entry named `name`, when there is one.
void FolderCard::point(std::string_view name) {
    if (const std::optional<std::size_t> row = row_of(name)) cursor(*row);
}

// Marks the entry under the cursor, or unmarks a marked one, and moves the cursor down; ".." is
// never marked.
void FolderCard::toggle() {
    const std::size_t many = rows_->rows();

    if (many == 0) return;

    const std::size_t row = std::min(cursor_, many - 1);

    if (markable(row)) {
        if (!marks_.erase(row)) marks_.insert(row);

        remarked();
    }

    cursor(row + 1);
}

// Marks the entry under the cursor and moves the cursor up (`upward`) or down.
void FolderCard::stepped(bool upward) {
    const std::size_t many = rows_->rows();

    if (many == 0) return;

    const std::size_t row = std::min(cursor_, many - 1);

    if (markable(row) && marks_.insert(row).second) remarked();

    cursor(upward ? (row == 0 ? 0 : row - 1) : row + 1);
}

// Marks every entry (`on`), or none.
void FolderCard::select_all(bool on) {
    marks_.clear();

    if (on)
        for (std::size_t row = 0; row < rows_->rows(); ++row)
            if (markable(row)) marks_.insert(row);

    remarked();
}

// A click on `row` with `mods` held, `anchor` the row current before it: with Ctrl the entry is
// marked or unmarked, with Shift every entry from `anchor` to `row` is marked.
void FolderCard::clicked(std::size_t row, tal::Mods mods, std::size_t anchor) {
    if (row >= rows_->rows()) return;

    if (mods.ctrl) {
        if (markable(row) && !marks_.erase(row)) marks_.insert(row);
    } else if (mods.shift) {
        for (std::size_t one = std::min(anchor, row); one <= std::max(anchor, row) && one < rows_->rows(); ++one)
            if (markable(one)) marks_.insert(one);
    } else {
        return;
    }

    remarked();
}

// The entries of `row` carried away with the mouse: all the marked ones when it is marked, else its
// own; nothing from the way up or a volume.
std::vector<tal::fs::Entry> FolderCard::lifted(std::size_t row) const {
    if (!markable(row)) return {};

    return marked(row) ? marked() : std::vector<tal::fs::Entry>{rows_->at(row).entry};
}

// Enter or a double click on `row`: into a folder or a volume, or up from ".."; into a share of
// the network (`reach`); a server, or the row that adds a place, asks for the window of a place
// (`PlaceAsked`, with the server); a heading does nothing. Any other entry is told on as
// `FileOpenAsked`, for the screen to open.
void FolderCard::picked(std::size_t row) {
    if (row >= rows_->rows()) return;

    const Rows::Row& one = rows_->at(row);

    if (one.place) {
        if (one.place->kind == Place::Kind::share) {
            reach(one.place->share);
        } else if (one.place->kind != Place::Kind::heading) {
            PlaceAsked asked{one.place->kind == Place::Kind::server ? std::optional<tal::fs::Share>{one.place->share} : std::nullopt};

            told(asked);
        }

        return;
    }

    if (one.up) {
        up();

        return;
    }

    if (foldered(one.entry)) {
        go(one.entry.where);

        return;
    }

    FileOpenAsked asked{files_, one.entry};

    told(asked);
}

// The place of the network of `row` of this computer, or none.
std::optional<Place> FolderCard::place(std::size_t row) const { return row < rows_->rows() ? rows_->at(row).place : std::nullopt; }

// Goes into the share `one`, reached with the login the system holds or, when the server refuses
// it, through the system's window asking for one (`Reaching::Stage::connecting` meanwhile); a
// share that does not go shows why (`failed`), the card staying where it was. The place is kept
// among those of this computer once it went.
void FolderCard::reach(tal::fs::Share one) {
    ++generation_;
    reads_.cancel();
    reaches_.cancel();
    reading_ = false;
    reaching_ = Reaching{Reaching::Stage::none, tal::fs::written(one), one};
    reaches_.run(joined(std::move(one), false, generation_));
}

// Asks for the window "Go to" (`GoAsked`).
void FolderCard::going() {
    GoAsked asked;

    told(asked);
}

// Asks to be closed (`CloseAsked`).
void FolderCard::close() {
    CloseAsked asked{*this};

    told(asked);
}

// Tries again what did not go: the share that failed, or the folder unavailable.
void FolderCard::retry() {
    if (reaching_.stage == Reaching::Stage::failed) reach(reaching_.share);
    else if (reaching_.stage == Reaching::Stage::offline) refresh();
}

// Connects to the share that failed with another login: asked in twa's window, or the system's,
// as the options say (`login`).
void FolderCard::relogin() {
    if (reaching_.stage != Reaching::Stage::failed) return;

    ++generation_;
    asked_login(true);
}

// Asks for a login of the share being reached (`again`: another one than the system holds): twa's
// window is asked for (`LoginAsked`), or the system's, as the options say (`login`).
void FolderCard::asked_login(bool again) {
    if (login_ == Login::twa) {
        reaching_.stage = Reaching::Stage::asking;
        restated();

        LoginAsked asked{*this, reaching_.share, false};

        told(asked);

        return;
    }

    reaching_.stage = Reaching::Stage::connecting;
    restated();
    reaches_.run(joined(reaching_.share, again, generation_));
}

// The login typed in twa's window for the share asked about: `user` (with its domain, as
// "DOMAIN\user") and `password`, remembered by the system when `remember`; twa connects with it
// and forgets the password at once, then goes into the share, or tells why it was refused
// (`LoginAnswered`), asking still.
void FolderCard::log_in(std::string user, std::string password, bool remember) {
    if (reaching_.stage != Reaching::Stage::asking) {
        tal::crypto::wiped(password);

        return;
    }

    ++generation_;
    reaching_.stage = Reaching::Stage::connecting;
    restated();
    reaches_.run(logging_in(reaching_.share, std::move(user), std::move(password), remember, generation_));
}

// Gives up a share being connected to, asked a login for, or one that failed: the card shows what
// it showed.
void FolderCard::unreached() {
    if (reaching_.stage != Reaching::Stage::connecting && reaching_.stage != Reaching::Stage::asking && reaching_.stage != Reaching::Stage::failed) return;

    ++generation_;
    reaches_.cancel();
    reaching_ = Reaching{};
    restated();
}

// Reaches `one` with the login held, unless `again`; where that is refused, or with `again`, asks
// for a login in twa's window (`asked_login`) or connects through the system's; a system with no
// window for another login (gio on Linux) lets the screen ask in a console (`LoginAsked`, of the
// system). Then goes into it, keeping the place, or shows why not; nothing once another read or
// reach began (`generation`).
tal::Task<void> FolderCard::joined(tal::fs::Share one, bool again, std::uint64_t generation) {
    std::optional<tal::Path> path;
    tal::Kind kind = tal::Kind::other;
    std::string why;

    if (!again) {
        try {
            path = co_await files_->reach(one);
        } catch (const tal::Trouble& trouble) {
            kind = trouble.kind();
            why = trouble.what();
        }
    }

    if (generation != generation_) co_return;

    if (!path && !again && kind == tal::Kind::denied && login_ == Login::twa) {
        asked_login(false);

        co_return;
    }

    if (!path && (again || kind == tal::Kind::denied)) {
        reaching_.stage = Reaching::Stage::connecting;
        restated();

        try {
            path = co_await files_->connect(one, again);
        } catch (const tal::Trouble& trouble) {
            kind = trouble.kind();
            why = trouble.what();
        }

        if (generation != generation_) co_return;

        if (!path && again && kind == tal::Kind::unsupported) {
            reaching_.stage = Reaching::Stage::asking;
            restated();

            LoginAsked asked{*this, one, true};

            told(asked);

            co_return;
        }
    }

    if (!path) {
        reaching_ = Reaching{Reaching::Stage::failed, tal::fs::written(one), one, kind, why};
        restated();

        co_return;
    }

    if (kept_places_ != nullptr) (void)kept_places_->add(one);

    reaching_ = Reaching{};
    started(*path, std::nullopt, Way::go, false);
}

// Connects to `one` as `user` with `password` (remembered by the system when `remember`), which is
// wiped once given; then goes into it, keeping the place, or asks still, telling why the server
// refused (`LoginAnswered`). Nothing once another read or reach began (`generation`).
tal::Task<void> FolderCard::logging_in(tal::fs::Share one, std::string user, std::string password, bool remember, std::uint64_t generation) {
    std::optional<tal::Path> path;
    std::string why;

    try {
        path = co_await files_->connect(one, std::move(user), std::move(password), remember);
    } catch (const tal::Trouble& trouble) {
        why = trouble.kind() == tal::Kind::denied ? said::network::denied() : std::string{trouble.what()};
    }

    tal::crypto::wiped(password);

    if (generation != generation_) co_return;

    if (!path) {
        reaching_.stage = Reaching::Stage::asking;
        restated();

        LoginAnswered refused{why.empty() ? said::network::denied() : why};

        told(refused);

        co_return;
    }

    if (kept_places_ != nullptr) (void)kept_places_->add(one);

    reaching_ = Reaching{};

    LoginAnswered went;

    told(went);
    started(*path, std::nullopt, Way::go, false);
}

// The places of the network of this computer under the heading "Network": the shares the system is
// connected to or remembers (`connections`), then those kept and the servers kept, not among them,
// then the row that adds a place.
std::vector<Place> FolderCard::networked(const std::vector<tal::fs::Connection>& connections) const {
    std::vector<Place> made{Place{Place::Kind::heading, said::folder::network()}};
    std::vector<tal::fs::Share> listed;

    for (const tal::fs::Connection& one : connections) {
        made.push_back(Place{Place::Kind::share, tal::fs::written(one.share), one.share, one.connected});
        listed.push_back(one.share);
    }

    if (kept_places_ != nullptr)
        for (const tal::fs::Share& one : kept_places_->all()) {
            if (std::any_of(listed.begin(), listed.end(), [&one](const tal::fs::Share& there) { return same_share(there, one); })) continue;

            const bool server = one.name.empty();

            made.push_back(Place{server ? Place::Kind::server : Place::Kind::share, server ? one.server : tal::fs::written(one), one, false});
        }

    made.push_back(Place{Place::Kind::adding, said::folder::place_add()});

    return made;
}

// The entries cut to the clipboard, `paths`: their rows show so (the part "cut") in whatever
// folder the card shows.
void FolderCard::cut(const std::vector<tal::Path>& paths) {
    std::set<std::string> kept;

    for (const tal::Path& one : paths) kept.insert(compared(one));

    rows_->cut(std::move(kept));
}

// The entries carried off the card landed, or the carrying was given up: tells `EntriesLanded`.
void FolderCard::landed() const {
    EntriesLanded told_on;

    told(told_on);
}

// The folder that entries dropped on `row` go into: where a folder or a link to one leads
// (`reached`), so the folder above for ".."; none for ".." on a root, which leads to this
// computer, for another row, a row past the end or this computer.
std::optional<tal::Path> FolderCard::destination(std::size_t row) const {
    if (computer() || row >= rows_->rows()) return std::nullopt;

    const Rows::Row& one = rows_->at(row);

    if (one.up && one.entry.where.empty()) return std::nullopt;

    return foldered(one.entry) ? std::optional<tal::Path>{reached(one.entry)} : std::nullopt;
}

// The cursor to the first name, from the cursor on and round the end, that starts with `start`
// (case aside); the way up is passed over.
void FolderCard::searched(std::string_view start) {
    const std::size_t many = rows_->rows();
    const std::string wanted = tal::text::folded(start);

    for (std::size_t step = 0; step < many; ++step) {
        const std::size_t row = (std::min(cursor_, many - 1) + step) % many;

        if (rows_->at(row).up) continue;

        if (tal::text::folded(rows_->named(row)).rfind(wanted, 0) == 0) {
            cursor(row);

            return;
        }
    }
}

// Begins reading `to`, giving up any read under way, and tells `Restated`. The history moves as
// `way` says (by `steps` for a travel) once the read succeeds; `keep` keeps the cursor and marks by
// name.
void FolderCard::started(tal::Path to, std::optional<std::string> cursor, Way way, bool keep, std::ptrdiff_t steps) {
    ++generation_;
    reads_.cancel();

    if (reaching_.stage != Reaching::Stage::offline) reaching_ = Reaching{};

    wanted_ = to;
    reading_ = true;
    listing_more_ = false;
    restated();
    reads_.run(read(std::move(to), generation_, std::move(cursor), way, keep, steps));
}

// Reads `to` (the volumes and the places of the network, for this computer, an empty path) and
// shows it, unless another read began meanwhile (`generation`); a read that fails leaves the card
// as it was, with the trouble, but one that fails as the network does not answer (`broken`) shows
// `to` unavailable, empty and unwatched (`Reaching::Stage::offline`) until a read of it goes.
tal::Task<void> FolderCard::read(tal::Path to, std::uint64_t generation, std::optional<std::string> cursor, Way way, bool keep, std::ptrdiff_t steps) {
    std::vector<tal::fs::Entry> entries;
    std::vector<tal::fs::Volume> volumes;
    std::vector<tal::fs::Connection> connections;
    tal::fs::Listing listing;
    std::string failed;
    tal::Kind kind = tal::Kind::other;

    try {
        if (to.empty()) {
            volumes = co_await files_->volumes();
        } else {
            listing = files_->listing(to);
            entries = co_await listing.next();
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
        trouble_ = said::folder::unreadable(to.text(), failed);
        restated();

        co_return;
    }

    trouble_.clear();

    const bool was_offline = reaching_.stage == Reaching::Stage::offline;

    reaching_ = offline ? Reaching{Reaching::Stage::offline, to.text(), {}, kind, failed} : Reaching{};
    places_ = to.empty() ? networked(connections) : std::vector<Place>{};

    const bool moved_away = !to.same(folder_);
    const std::optional<tal::fs::Entry> was = current();
    const Visit left{folder_, was ? std::optional<std::string>{std::string{was->where.name()}} : std::nullopt};

    switch (way) {
        case Way::go:
            if (moved_away) {
                back_.push_back(left);
                forward_.clear();
            }

            break;
        case Way::travel: {
            std::vector<Visit>& from = steps < 0 ? back_ : forward_;
            std::vector<Visit>& onto = steps < 0 ? forward_ : back_;

            onto.push_back(left);

            for (std::ptrdiff_t one = 1; one < (steps < 0 ? -steps : steps); ++one) {
                onto.push_back(from.back());
                from.pop_back();
            }

            from.pop_back();
            break;
        }
        case Way::stay: break;
    }

    const bool unwatched = watching_ == 0 || moved_away || was_offline;

    if (moved_away) filter_ = Filter{{}, filter_.how()};

    if ((moved_away || fresh_) && habits_ != nullptr)
        if (const std::optional<Sorting> kept = habits_->sorting(to)) sorting_ = *kept;

    fresh_ = false;
    folder_ = to;
    entries_ = std::move(entries);
    volumes_ = std::move(volumes);
    shown(entries_, std::move(cursor), keep);
    restated();

    if (moved_away) retitled();

    if (!entries_.empty() && listing.held()) {
        listing_more_ = true;
        restated();

        const bool whole = co_await listed_rest(listing, generation);

        if (generation != generation_) co_return;

        listing_more_ = false;
        restated();

        if (!whole) co_return;
    }

    if (unwatched) {
        ++watching_;
        watches_.cancel();
    }

    if (unwatched && !computer() && !offline) {
        tal::fs::Watch watch = files_->watch(folder_);

        if (watch.held()) watches_.run(watched(std::move(watch), watching_));
    }

    if (!offline) shelves_.run(shelved(folder_, generation_));
}

// Reads the rest of the folder from `listing` after its first portion, the entries shown as they
// come, at most every `showing` and at the end; says whether it was read to the end. A listing
// broken off shows why, the entries that came staying shown (a list known to be short). Nothing
// once another read began (`generation`).
tal::Task<bool> FolderCard::listed_rest(tal::fs::Listing listing, std::uint64_t generation) {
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
            if (waiting) shown(entries_, std::nullopt, true);

            if (!broke.empty()) trouble_ = said::folder::unreadable(folder_.text(), broke);

            co_return broke.empty();
        }

        entries_.insert(entries_.end(), std::make_move_iterator(portion.begin()), std::make_move_iterator(portion.end()));
        waiting = true;

        if (std::chrono::steady_clock::now() - shown_at < showing) continue;

        shown(entries_, std::nullopt, true);
        restated();
        shown_at = std::chrono::steady_clock::now();
        waiting = false;
    }
}

// Finds whether `folder` lies in a library (what was found kept, `shelf`) and, when it does,
// recognizes its entries in the background (`Recognition`, the one there was for the same library
// going on; the sources asked in a library of films only), the card showing the columns of a
// library and telling `Tallied` as the recognition goes; else shows plain entries again. Nothing
// once another read began (`generation`).
tal::Task<void> FolderCard::shelved(tal::Path folder, std::uint64_t generation) {
    std::optional<std::pair<tal::Path, Shelf>> found;

    if (!folder.empty()) {
        try {
            found = co_await shelf_of(files_, folder);
        } catch (const tal::Trouble&) {
        }
    }

    if (generation != generation_) co_return;

    shelf_ = found ? found->second.found : Found::none;

    const bool library = found && found->second.found == Found::library;

    if (!library) {
        again_ = false;

        if (recognition_ == nullptr) co_return;

        recognition_.reset();
        recognizing_ = tal::Hook{};
        sift_.reset();
        shown(entries_, std::nullopt, true);
        restated();
        tallied();

        co_return;
    }

    if (recognition_ == nullptr || !recognition_->root().same(found->first)) {
        recognition_ = std::make_shared<Recognition>(files_, found->first, found->second.library);
        recognition_->reads(at_once_);
        recognizing_ = recognition_->on<Recognizing>([this](Recognizing&) { recognized(); });
        sift_.reset();

        if (found->second.library.holding == Holding::films) recognition_->consult(sources_);
    }

    recognition_->start(folder_, entries_, std::exchange(again_, false));
    shown(entries_, std::nullopt, true);
    restated();

    if (postponed_ || resuming_) co_return;

    const tal::Path root = recognition_->root();
    std::optional<TidyLog> log = co_await pending_tidy(files_, root);

    if (generation != generation_ || recognition_ == nullptr || !recognition_->root().same(root)) co_return;

    interrupted_ = log ? std::make_shared<TidyLog>(std::move(*log)) : nullptr;
    restated();

    const int days = found->second.library.trash_days;

    if (interrupted_ != nullptr || spared_->contains(root.text()) || days <= 0) {
        if (aged_) {
            aged_.reset();
            restated();
        }

        co_return;
    }

    Aged aged = co_await aged_in_trash(files_, root, days);

    if (generation != generation_ || recognition_ == nullptr || !recognition_->root().same(root)) co_return;

    aged_ = aged.entries.empty() ? std::nullopt : std::optional<Aged>{std::move(aged)};
    restated();
}

// "Erase for good": what lay in the library's trash past its days goes for good (`erased_aged`).
void FolderCard::erase_aged() {
    if (!aged_ || erasing_) return;

    erasing_ = true;
    restated();
    resumes_.run(erased_aged(*aged_));
}

// "Later": the card no longer says what lies in the library's trash, and no card asks again of
// this library until twa starts anew.
void FolderCard::spare_aged() {
    if (!aged_ || erasing_ || recognition_ == nullptr) return;

    spared_->insert(recognition_->root().text());
    aged_.reset();
    restated();
}

// The libraries whose trash no card asks about any more in this run, `roots`, shared with the other
// cards.
void FolderCard::spare(std::shared_ptr<std::set<std::string>> roots) {
    if (roots != nullptr) spared_ = std::move(roots);
}

// Erases `aged` for good (`trash_emptied`), then the card says nothing more of it.
tal::Task<void> FolderCard::erased_aged(Aged aged) {
    (void)co_await trash_emptied(files_, std::move(aged));

    erasing_ = false;
    aged_.reset();
    restated();
}

// "Finish": carries out the rest of the tidying that stopped (`carried_out`), told to the journal
// (`Tidied`) once done.
void FolderCard::resume() {
    if (interrupted_ == nullptr || resuming_) return;

    resuming_ = true;
    restated();
    resumes_.run(resumed(true));
}

// "Undo": takes back what the tidying that stopped did (`taken_back`).
void FolderCard::take_back() {
    if (interrupted_ == nullptr || resuming_) return;

    resuming_ = true;
    restated();
    resumes_.run(resumed(false));
}

// "Later": the card no longer says that the tidying stopped; it stays in the library for later.
void FolderCard::postpone() {
    if (interrupted_ == nullptr || resuming_) return;

    interrupted_.reset();
    postponed_ = true;
    restated();
}

// Finishes the tidying that stopped (`forward`), or takes it back; then the card reads its folder
// again. One that stops again says so anew.
tal::Task<void> FolderCard::resumed(bool forward) {
    const std::shared_ptr<TidyLog> log = interrupted_;
    const tal::Path root = recognition_ != nullptr ? recognition_->root() : folder_;
    std::vector<Operation::Trace> traces;
    bool went = true;

    try {
        if (forward) traces = co_await carried_out(files_, root, log);
        else co_await taken_back(files_, root, log);
    } catch (const tal::Trouble&) {
        went = false;
    }

    resuming_ = false;

    if (went) {
        interrupted_.reset();

        if (forward) {
            Tidied tidied{std::move(traces), log->shelving};

            told(tidied);
        }
    }

    restated();
    refresh();
}

// The recognition went on: every row shows anew, the rows sifted by a state sifted again, and the
// card tells `Tallied`.
void FolderCard::recognized() {
    if (sift_) shown(entries_, std::nullopt, true);
    else rows_->retold();

    tallied();
}

// Shows only the entries that stand as `one` (a click on a count of the library), or all again
// for none or the same once more; the card tells `Tallied`.
void FolderCard::sift(std::optional<Standing> one) {
    if (recognition_ == nullptr) return;

    sift_ = one == sift_ ? std::nullopt : one;
    shown(entries_, std::nullopt, true);
    tallied();
}

// Gives up the recognition in the background, or asking the sources; what waits stays waiting, what
// the sources answered stays.
void FolderCard::unrecognized() {
    if (recognition_ != nullptr) recognition_->stop();
}

// Tells `Tallied`.
void FolderCard::tallied() const {
    Tallied made;

    told(made);
}

// Reads the folder again whenever it changes, while it is the one watched (`generation`).
tal::Task<void> FolderCard::watched(tal::fs::Watch watch, std::uint64_t generation) {
    while (true) {
        const std::vector<tal::fs::Change> changes = co_await watch.next();

        if (generation != watching_ || changes.empty()) co_return;

        if (!reading_) refresh();
    }
}

// Shows the entries of `entries` the filter admits in the order of the card: folders first, then
// files, each by the order's key and then by name, as people sort names (case aside, numbers by
// value); the way up first. With `keep` the cursor and the marks stay on the names they were on,
// when they are still shown; else the cursor goes to `cursor` when it names an entry, or to the
// first row. With a filter, a cursor that would stand on ".." or on nothing goes to the first
// entry, when one is shown. This computer shows its volumes in the system's
// order. The views hear `Remarked` and `Moved` once the rows are in.
void FolderCard::shown(std::vector<tal::fs::Entry> entries, std::optional<std::string> cursor, bool keep) {
    std::vector<std::string> marked_names;
    std::optional<std::string> at;

    if (keep) {
        for (const tal::fs::Entry& one : marked()) marked_names.emplace_back(one.where.name());

        if (rows_->rows() != 0) at = rows_->named(std::min(cursor_, rows_->rows() - 1));
    }

    if (cursor) at = cursor;

    const tal::text::Collation collation;
    const Sorting how = sorting_;
    const bool folders_first = listing_.folders_first;

    std::vector<std::pair<std::string, std::size_t>> keyed;

    keyed.reserve(entries.size());

    for (std::size_t index = 0; index < entries.size(); ++index) keyed.emplace_back(collation.key(entries[index].where.name()), index);

    std::stable_sort(keyed.begin(), keyed.end(), [&](const std::pair<std::string, std::size_t>& left, const std::pair<std::string, std::size_t>& right) {
        const tal::fs::Entry& one = entries[left.second];
        const tal::fs::Entry& two = entries[right.second];
        const bool first = foldered(one);
        const bool second = foldered(two);

        if (first != second && folders_first) return first;

        std::strong_ordering order = std::strong_ordering::equal;

        if (how.by == Order::size && !first && !second) order = one.size <=> two.size;
        else if (how.by == Order::size && first != second) order = first ? std::strong_ordering::less : std::strong_ordering::greater;
        else if (how.by == Order::modified) order = one.modified <=> two.modified;

        if (order == std::strong_ordering::equal) order = left.first <=> right.first;

        return how.down ? order > 0 : order < 0;
    });

    std::vector<tal::fs::Entry> sorted;

    sorted.reserve(entries.size());

    for (const auto& [key, index] : keyed) sorted.push_back(std::move(entries[index]));

    entries = std::move(sorted);

    std::vector<Rows::Row> made;

    if (computer()) made.push_back(Rows::Row{{}, false, std::nullopt, Place{Place::Kind::heading, said::folder::drives()}});

    for (const tal::fs::Volume& one : volumes_) {
        tal::fs::Entry place;

        place.where = one.where;
        place.type = tal::fs::Type::folder;
        made.push_back(Rows::Row{std::move(place), false, one});
    }

    for (const Place& one : places_) made.push_back(Rows::Row{{}, false, std::nullopt, one});

    if (!computer()) {
        const bool topmost = folder_.root() || folder_.parent().empty() || folder_.parent().same(folder_);
        tal::fs::Entry up;

        up.where = topmost ? tal::Path{} : folder_.parent();
        up.type = tal::fs::Type::folder;
        made.push_back(Rows::Row{std::move(up), true, std::nullopt});
    }

    for (tal::fs::Entry& one : entries) {
        if (!seen(one) || !filter_.admits(one)) continue;

        if (sift_ && recognition_ != nullptr) {
            const Recognized* known = recognition_->of(one.where.name());

            if (known == nullptr || known->standing != *sift_) continue;
        }

        made.push_back(Rows::Row{std::move(one), false, std::nullopt});
    }

    settling_ = true;
    rows_->recognized(recognition_);
    rows_->reset(std::move(made), filter_, columns(), listing_.bytes);
    settling_ = false;
    marks_.clear();

    for (const std::string& name : marked_names)
        if (const std::optional<std::size_t> row = row_of(name)) marks_.insert(*row);

    std::optional<std::size_t> row = at ? row_of(*at) : std::nullopt;

    if (!row && computer() && rows_->rows() > 1) row = 1;

    if (!filter_.empty() && (!row || rows_->at(*row).up))
        for (std::size_t one = 0; one < rows_->rows(); ++one)
            if (!rows_->at(one).up) {
                row = one;

                break;
            }

    cursor_ = row.value_or(0);
    remarked();
    moved();
}

// Tells `Restated`.
void FolderCard::restated() const {
    Restated made;

    told(made);
}

// Tells `Remarked`.
void FolderCard::remarked() const {
    Remarked made;

    told(made);
}

// Tells `Moved`.
void FolderCard::moved() const {
    Moved made;

    told(made);
}

// The row of the entry named `name` (".." for the way up, the place for a volume); none when no row
// has it.
std::optional<std::size_t> FolderCard::row_of(std::string_view name) const {
    for (std::size_t row = 0; row < rows_->rows(); ++row)
        if (rows_->named(row) == name) return row;

    return std::nullopt;
}

// Whether `row` is an entry that may be marked or carried: not the way up, a volume or a place of
// this computer.
bool FolderCard::markable(std::size_t row) const { return row < rows_->rows() && !rows_->at(row).up && !rows_->at(row).volume && !rows_->at(row).place; }

// The table of a folder view, in the class "folder" too: a click with Ctrl or Shift held marks rows
// as the card says (`FolderCard::clicked`), which needs the keys held and the row current before
// the click, taken on the way down to the table. The right button makes the row under it current
// (for the menu that follows); the left one, pressed on a row and moved more than a cell away,
// carries the entries of that row as the card says (`FolderCard::lifted`). The row that entries
// carried over it would go into (`aim`) shows in the state `drag` alone, till the rows change.
class FolderView::Grid : public tal::Table {
public:
    // A table of the rows of `owner`'s card.
    explicit Grid(FolderView& owner) : Table(owner.folder().rows(), std::vector<tal::Heading>{}), owner_(owner) {
        add_class("folder");

        held_.add(owner.folder().rows()->on<tal::Changes>([this](tal::Changes&) { aim(std::nullopt); }));

        held_.add(on<tal::MouseEvent>(
            [this](tal::MouseEvent& what) {
                if (what.press == tal::Press::click) {
                    mods_ = what.mods;
                    anchor_ = *current;

                    return;
                }

                if (what.press == tal::Press::down) {
                    pressed_.reset();

                    const std::optional<std::size_t> row = row_at(what.screen);

                    if (!row) return;

                    if (what.button == tal::MouseButton::right) current = *row;

                    if (what.button == tal::MouseButton::left) pressed_ = Hold{what.screen, *row};

                    return;
                }

                if (what.press == tal::Press::up) {
                    pressed_.reset();

                    return;
                }

                if (what.press != tal::Press::move || !pressed_ || what.button != tal::MouseButton::left) return;

                if (std::abs(what.screen.x - pressed_->at.x) <= 1 && std::abs(what.screen.y - pressed_->at.y) <= 1) return;

                const std::size_t row = pressed_->row;

                pressed_.reset();
                what.take();
                owner_.lifted(row);
            },
            tal::Phase::capture));
    }

    // Carries `carried` from the table.
    void carry(std::shared_ptr<tal::Carried> carried) { dragged(std::move(carried)); }

    // Shows `row` as the one entries carried over it would be dropped into (none for no row).
    void aim(std::optional<std::size_t> row) {
        if (row == aim_) return;

        const std::optional<std::size_t> was = aim_;

        aim_ = row;

        if (was) redrawn(*was, 1);

        if (aim_) redrawn(*aim_, 1);
    }

    // The row aimed at, or none.
    [[nodiscard]] std::optional<std::size_t> aimed() const { return aim_; }

    // The row of the model under `screen`, a spot of the screen; none above the rows, below the
    // last one, or beside the table.
    [[nodiscard]] std::optional<std::size_t> row_at(tal::Spot screen) const {
        const std::optional<tal::Spot> here = local(screen);
        const tal::Sides in = inset();

        if (!here || here->x < in.left || here->x >= area().size.wide - in.right) return std::nullopt;

        const int y = here->y - in.top - above();

        if (y < 0 || y >= static_cast<int>(window())) return std::nullopt;

        const std::size_t row = top() + static_cast<std::size_t>(y);

        return row < extent() ? std::optional<std::size_t>{row} : std::nullopt;
    }

protected:
    // A click on `row`: the card hears of it with the keys held and the row current before.
    void clicked(std::size_t row, int x) override {
        tal::Table::clicked(row, x);
        owner_.folder().clicked(row, mods_, anchor_);
    }

    // The row `row` on `onto`; the row aimed at shows only as such (the state `drag`), whatever
    // else it is.
    void drawn(tal::Canvas& onto, std::size_t row, tal::States states) const override {
        if (aim_ == row) {
            tal::States lit;

            lit.set(tal::State::disabled, states.has(tal::State::disabled));
            lit.set(tal::State::drag, true);
            states = lit;
            onto.fill(tal::Area{{0, 0}, onto.size()}, look({}, states));
        }

        tal::Table::drawn(onto, row, states);
    }

private:
    struct Hold {
        tal::Spot at;
        std::size_t row = 0;
    };

    FolderView& owner_;
    tal::Mods mods_;
    std::size_t anchor_ = 0;
    std::optional<Hold> pressed_;
    std::optional<std::size_t> aim_;
    tal::Hooks held_;
};

// The path of the folder shown, at the left of the row of state, in the class "crumbs": its root
// and the names down to it, " › " between them (in the part "hint"), the first ones given up for
// "…" where they do not all fit. A click on a piece goes to its folder (`FolderCard::go`); one
// beside them does nothing.
class FolderView::Crumbs : public tal::Node {
public:
    // The path of the card of `owner`.
    explicit Crumbs(FolderView& owner) : owner_(owner) {
        classes({"crumbs"});

        hooks_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
            if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

            const std::optional<tal::Spot> here = local(what.screen);

            if (!here) return;

            for (const Span& one : spans(area().size.wide))
                if (here->x >= one.from && here->x < one.to) {
                    what.take();
                    owner_.folder().go(pieces_[one.piece].second);

                    return;
                }
        }));
    }

    // Shows the path of `folder`, this computer for an empty one.
    void set(const tal::Path& folder) {
        std::vector<std::pair<std::string, tal::Path>> made;

        if (folder.empty()) {
            made.emplace_back(said::folder::computer(), tal::Path{});
        } else {
            tal::Path at = folder;

            while (!at.root() && !at.parent().empty() && !at.parent().same(at)) {
                made.emplace_back(std::string{at.name()}, at);
                at = at.parent();
            }

            made.emplace_back(at.text(), at);
            std::reverse(made.begin(), made.end());
        }

        if (made == pieces_) return;

        pieces_ = std::move(made);
        repaint();
    }

protected:
    // One row, as wide as it is given.
    [[nodiscard]] tal::Size measure(tal::Limits room) const override { return tal::Size{room.least.wide, 1}; }

    // The pieces from one column in, the separators and "…" in the part "hint".
    void paint(tal::Canvas& onto) const override {
        const std::vector<Span> laid = spans(onto.size().wide);
        const tal::Look hint = look("hint");
        int x = 1;

        if (!laid.empty() && laid.front().piece != 0) x += onto.put({x, 0}, "… › ", hint);

        for (std::size_t at = 0; at < laid.size(); ++at) {
            x = laid[at].from;
            x += onto.put({x, 0}, pieces_[laid[at].piece].first, look("folder"));

            if (at + 1 < laid.size()) x += onto.put({x, 0}, " › ", hint);
        }
    }

private:
    struct Span {
        std::size_t piece = 0;
        int from = 0;
        int to = 0;
    };

    // Where the pieces that fit in `wide` columns lie: the last ones, the first ones given up (and
    // "… › " before them) while all do not fit; the last always.
    [[nodiscard]] std::vector<Span> spans(int wide) const {
        const auto width = [this](const std::string& text) { return tal::text::width(text, rendering()); };
        std::size_t first = 0;

        while (first + 1 < pieces_.size()) {
            int needed = 1 + (first == 0 ? 0 : width("… › "));

            for (std::size_t at = first; at < pieces_.size(); ++at) needed += width(pieces_[at].first) + (at + 1 < pieces_.size() ? 3 : 0);

            if (needed <= wide) break;

            ++first;
        }

        std::vector<Span> made;
        int x = 1 + (first == 0 ? 0 : width("… › "));

        for (std::size_t at = first; at < pieces_.size(); ++at) {
            const int length = width(pieces_[at].first);

            made.push_back(Span{at, x, x + length});
            x += length + 3;
        }

        return made;
    }

    FolderView& owner_;
    std::vector<std::pair<std::string, tal::Path>> pieces_;
    tal::Hooks hooks_;
};

// The counts of a library under the table, in the class "tally": the entries in place, to be
// moved, to be decided and unknown, each its sign and its words (the one the rows are sifted by in
// the state `current`), and while the recognition goes, how far it is, under them; nothing outside
// a library. A click on a count shows only those entries (`FolderCard::sift`), again all of them.
class FolderView::Tally : public tal::Node {
public:
    // The counts of the card of `owner`.
    explicit Tally(FolderView& owner) : owner_(owner) {
        classes({"tally"});

        hooks_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
            if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

            const std::optional<tal::Spot> here = local(what.screen);

            if (!here || here->y != 0) return;

            for (const Span& one : spans())
                if (here->x >= one.from && here->x < one.to) {
                    what.take();
                    owner_.folder().sift(one.standing);

                    return;
                }
        }));
    }

    // The counts changed, or the recognition began or ended: laid out and painted again.
    void retold() { relayout(); }

protected:
    // A row of the counts, and one of how far the recognition or the asking of the sources is while
    // it goes, or that the sources are silent; none outside a library.
    [[nodiscard]] tal::Size measure(tal::Limits room) const override {
        const Recognition* known = owner_.folder().recognition();

        if (known == nullptr) return tal::Size{0, 0};

        return tal::Size{room.least.wide, under(*known).empty() ? 1 : 2};
    }

    // The counts a cell in, three cells apart, the one sifted by lit; how far the recognition is
    // under them, in the part "hint".
    void paint(tal::Canvas& onto) const override {
        const Recognition* known = owner_.folder().recognition();

        if (known == nullptr) return;

        const std::optional<Standing> sifted = owner_.folder().sifted();

        for (const Span& one : spans()) {
            tal::States states;

            states.set(tal::State::current, sifted == one.standing);
            (void)onto.put({one.from, 0}, said_of(one.standing, known->counted(one.standing)), look("count", states));
        }

        if (const std::string told = under(*known); !told.empty()) (void)onto.put({0, 1}, told, look("hint"));
    }

private:
    struct Span {
        Standing standing = Standing::placed;
        int from = 0;
        int to = 0;
    };

    // What the row under the counts says of `known`: how far the disk is read, or how far the
    // sources are asked and how many each answered, or that they are silent; nothing else.
    [[nodiscard]] static std::string under(const Recognition& known) {
        if (known.running()) return said::shelf::recognizing(std::to_string(known.done()), std::to_string(known.total()));

        if (known.silent()) return said::shelf::silent();

        if (!known.asking() || known.inquiry() == nullptr) return {};

        std::string each;

        for (const std::shared_ptr<Source>& one : known.inquiry()->sources())
            each += (each.empty() ? "" : " · ") + source_named(one->id()) + " " + std::to_string(known.inquiry()->asked(one->id()));

        return said::shelf::asking(std::to_string(known.asked()), std::to_string(known.to_ask()), each);
    }

    // The sign and the words of the count of `many` entries that stand as `one`.
    [[nodiscard]] static std::string said_of(Standing one, std::size_t many) {
        const std::string count = std::to_string(many);
        std::string words;

        switch (one) {
            case Standing::placed: words = said::shelf::placed(count); break;
            case Standing::moving: words = said::shelf::moving(count); break;
            case Standing::deciding: words = said::shelf::deciding(count); break;
            case Standing::unknown: words = said::shelf::unknown(count); break;
            case Standing::waiting: break;
        }

        return std::string{standing_sign(one)} + " " + words;
    }

    // Where the counts lie in the row: a cell in, three cells apart.
    [[nodiscard]] std::vector<Span> spans() const {
        const Recognition* known = owner_.folder().recognition();
        std::vector<Span> made;
        int x = 1;

        if (known == nullptr) return made;

        for (const Standing one : tallied) {
            const int wide = tal::text::width(said_of(one, known->counted(one)), rendering());

            made.push_back(Span{one, x, x + wide});
            x += wide + 3;
        }

        return made;
    }

    FolderView& owner_;
    tal::Hooks hooks_;
};

// A view of a folder card, in the class "folder-view": a table of its rows over a row of state, the
// path of the folder (`Crumbs`) at its left and how many entries there are at its right; what the
// card says of the network in place of the table
// (`noticed`), where Esc gives up a share being connected to or one that failed; in a library the
// counts under the table (`Tally`), where Esc stops the recognition while it goes. The cursor and
// the marks are the card's, so every view of the card shows the same; the table moving its cursor
// moves the card's. Enter or a double click on a folder (or "..") goes there; a click on a column's
// title sorts by it, again the other way (not in this computer, whose columns are those of
// volumes); letters typed within a second of each other move the cursor to the next name starting
// with them. A read that takes over 150 ms shows a spinner and the button "Stop" in the row of
// state, and a read that fails the trouble there.
FolderView::FolderView(std::shared_ptr<FolderCard> card) : View(card), stopping_(std::make_shared<tal::Action>(said::folder::stop())) {
    add_class("folder-view");

    column_ = &children().add<tal::Column>();
    column_->share(tal::Share{1, 0});
    banner_ = &column_->children().add<tal::Column>();
    banner_->add_class("banner");
    table_ = &column_->children().add<Grid>(*this);
    table_->share(tal::Share{1, 0});
    tally_ = &column_->children().add<Tally>(*this);
    bar_ = &column_->children().add<tal::Row>(1);
    crumbs_ = &bar_->children().add<Crumbs>(*this);
    crumbs_->share(tal::Share{1, 0});
    status_ = &bar_->children().add<tal::Label>();
    status_->elide = tal::Elide::end;
    status_->add_class("status");

    hooks_.add(on<tal::Arranged>([this](tal::Arranged&) {
        retired_ = Retired{};

        if (!refocus_) return;

        refocus_ = false;
        focus_in();
    }));

    hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != tal::Key{tal::Code::escape}) return;

        if (noticing_ && *noticing_ != Reaching::Stage::offline) {
            what.take();
            folder().unreached();
        } else if (!noticing_ && folder().recognition() != nullptr && (folder().recognition()->running() || folder().recognition()->asking())) {
            what.take();
            folder().unrecognized();
        }
    }));

    hooks_.add(table_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        folder().picked(what.row);
    }));

    hooks_.add(table_->on<tal::Sorted>([this](tal::Sorted& what) {
        what.take();

        if (folder().computer()) return;

        const std::vector<Order> orders = sortable();

        if (what.column >= orders.size()) return;

        const Order by = orders[what.column];
        const Sorting now = folder().sorting();

        folder().sort(Sorting{by, by == now.by && !now.down});
    }));

    hooks_.add(otherwise<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const char32_t letter = what.key.letter();
        const tal::Mods mods = what.key.mods();

        if (what.key == tal::Key{tal::Code::escape} && !folder().filter().empty()) {
            what.take();
            folder().filter(Filter{{}, folder().filter().how()});

            return;
        }

        if (letter == 0 || letter == U' ' || mods.ctrl || mods.alt) return;

        what.take();
        searched(letter);
    }));

    hooks_.add(stopping_->on<tal::Run>([this](tal::Run&) { folder().stop(); }));

    hooks_.add(table_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(table_->current)) folder().cursor(*table_->current);
    }));

    hooks_.add(card->on<Retitled>([this](Retitled&) {
        if (line_ != nullptr) closed(true);
    }));
    hooks_.add(card->on<Moved>([this](Moved&) { synced(); }));
    hooks_.add(card->on<Remarked>([this](Remarked&) { marked(); }));
    hooks_.add(card->on<Restated>([this](Restated&) { stated(); }));
    hooks_.add(card->on<Tallied>([this](Tallied&) { tally_->retold(); }));

    headed();
    marked();
    synced();
    stated();
}

// The card shown.
FolderCard& FolderView::folder() const { return static_cast<FolderCard&>(card()); }

// A switch of the line of the filter shown as `sign`, in the class "switch": the sign between two
// spaces, a capsule lit by the sheet when on (class "on"). It takes no focus, which stays in the
// field; a click tells `Switched`.
FilterSwitch::FilterSwitch(std::string sign) : sign_(std::move(sign)) {
    classes({"switch"});

    hooks_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

        what.take();

        Switched made;

        notified(made);
    }));
}

// The sign between two spaces.
tal::Size FilterSwitch::measure(tal::Limits room) const {
    (void)room;

    return tal::Size{tal::text::width(sign_, rendering()) + 2, 1};
}

// The sign between two spaces, in its look.
void FilterSwitch::paint(tal::Canvas& onto) const { (void)onto.put({0, 0}, " " + sign_ + " ", look()); }

// Opens the line of the filter (class "filter") over the row of state, or goes back to it: the sign
// "⌕", the field with the card's filter, how many entries it lets through of how many (class
// "count"), and the switches of its options (`FilterSwitch`), lit when on: "*?" a mask, ".*" an
// expression, "Aa" case, "ąa" marks, "!" inverted, "▤" folders stay. The options are the card's
// filter's, or `how` when it has none. Each letter typed filters at once (`applied`); the keys
// `keys` (in the order of the switches), or a click, switch an option; ↑ and ↓ move the cursor;
// Enter closes the line, the filter staying; Esc takes the filter away as well. The focus goes to
// the field once it is laid out.
void FolderView::filtering(Filtering how, FilterKeys keys) {
    keys_ = keys;

    if (line_ != nullptr) {
        field_->focus();

        return;
    }

    how_ = folder().filter().empty() ? how : folder().filter().how();
    line_ = &static_cast<tal::Row&>(column_->children().insert(1, std::make_shared<tal::Row>(1)));
    line_->add_class("filter");
    (void)line_->children().add<tal::Label>(said::filter::sign());
    field_ = &line_->children().add<tal::Field>(folder().filter().text());
    field_->share(tal::Share{1, 8});
    count_ = &line_->children().add<tal::Label>();
    count_->add_class("count");
    switches_.clear();

    for (std::size_t which = 0; which < signs.size(); ++which) {
        FilterSwitch& made = line_->children().add<FilterSwitch>(std::string{signs[which]});

        switches_.push_back(&made);
        line_hooks_.add(made.on<Switched>([this, which](Switched&) { toggled(which); }));
    }

    line_hooks_.add(field_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(field_->text)) applied();
    }));
    line_hooks_.add(field_->on<tal::Arranged>([this](tal::Arranged&) {
        if (std::exchange(focusing_, false)) field_->focus();
    }));
    line_hooks_.add(line_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const tal::Mods mods = what.key.mods();
        const std::size_t many = folder().rows()->rows();

        if (what.key == tal::Key{tal::Code::enter} || what.key == tal::Key{tal::Code::escape}) {
            what.take();
            closed(what.key.code() == tal::Code::enter);

            return;
        }

        if (mods == tal::Mods{} && (what.key.code() == tal::Code::up || what.key.code() == tal::Code::down) && many != 0) {
            what.take();
            folder().cursor(what.key.code() == tal::Code::up ? (folder().cursor() == 0 ? 0 : folder().cursor() - 1) : std::min(folder().cursor() + 1, many - 1));

            return;
        }

        for (std::size_t which = 0; which < keys_.size(); ++which)
            if (keys_[which] && tal::alike(*keys_[which], what.key)) {
                what.take();
                toggled(which);

                return;
            }
    }));

    switched();
    told();
    focusing_ = true;
}

// The filter as the field and the options give it, for the card at once; an expression that does
// not compile turns the field red (class "wrong") and says why in the row of state, the card
// keeping the filter it had.
void FolderView::applied() {
    Filter made{*field_->text, how_};

    if (const auto fault = made.fault()) {
        field_->add_class("wrong");
        status_->text = fault_said(*fault);

        return;
    }

    field_->drop_class("wrong");
    folder().filter(std::move(made));
}

// Closes the line of the filter, the filter staying when `keep`, else taken away; the focus goes
// to the table.
void FolderView::closed(bool keep) {
    if (!keep) folder().filter(Filter{{}, how_});

    line_hooks_ = tal::Hooks{};
    switches_.clear();
    field_ = nullptr;
    count_ = nullptr;
    (void)column_->children().remove(*std::exchange(line_, nullptr));
    told();
    table_->focus();
}

// Switches the option `which` (as `signs` orders them): a mask and an expression each turn the
// other off, and both off is plain text. The filter follows at once.
void FolderView::toggled(std::size_t which) {
    switch (which) {
        case 0: how_.matching = how_.matching == Matching::mask ? Matching::text : Matching::mask; break;
        case 1: how_.matching = how_.matching == Matching::pattern ? Matching::text : Matching::pattern; break;
        case 2: how_.cased = !how_.cased; break;
        case 3: how_.unmarked = !how_.unmarked; break;
        case 4: how_.inverted = !how_.inverted; break;
        default: how_.folders = !how_.folders; break;
    }

    switched();
    applied();

    if (field_ != nullptr) field_->focus();
}

// The switches lit as the options are.
void FolderView::switched() {
    const std::array<bool, 6> on{how_.matching == Matching::mask, how_.matching == Matching::pattern, how_.cased, how_.unmarked, how_.inverted, how_.folders};

    for (std::size_t which = 0; which < switches_.size(); ++which) {
        if (on[which]) {
            switches_[which]->add_class("on");
        } else {
            switches_[which]->drop_class("on");
        }
    }
}

// The focus goes to the table, or to the first answer of a notice (to the notice, without one).
void FolderView::focus_in() {
    if (!noticing_) {
        table_->focus();

        return;
    }

    for (tal::Node& one : notice_->children())
        if (auto* row = dynamic_cast<tal::Row*>(&one); row != nullptr && !row->children().empty()) {
            (*row->children().begin()).focus();

            return;
        }

    notice_->focus();
}

// The table of the rows.
tal::Table& FolderView::table() const { return *table_; }

// The text of the row of state.
const std::string& FolderView::status() const { return *status_->text; }

// The row of the card under `screen`, a spot of the screen; none off the rows.
std::optional<std::size_t> FolderView::row_at(tal::Spot screen) const { return table_->row_at(screen); }

// Whether `screen`, a spot of the screen, lies on the titles of the columns of a folder that may
// choose its columns (not this computer, not a library of films).
bool FolderView::headed_at(tal::Spot screen) const {
    const std::optional<tal::Spot> here = table_->local(screen);

    if (!here || !*table_->heading || folder().computer() || folder().recognition() != nullptr) return false;

    return here->y == 0 && here->x >= 0 && here->x < table_->area().size.wide;
}

// Shows `row` lit as the folder entries carried over it would go into (green); none for no row.
void FolderView::aim(std::optional<std::size_t> row) { table_->aim(row); }

// The row lit as where carried entries would go, or none.
std::optional<std::size_t> FolderView::aimed() const { return table_->aimed(); }

// The entries of `row` carried away with the mouse, as the card gives them; the card hears when
// the carrying ends (`FolderCard::landed`).
void FolderView::lifted(std::size_t row) {
    std::vector<tal::fs::Entry> chosen = folder().lifted(row);

    if (chosen.empty()) return;

    table_->carry(std::make_shared<EntriesCarried>(folder().files(), std::move(chosen), std::static_pointer_cast<FolderCard>(folder().shared_from_this())));
}

// A letter typed: with the letters typed before it within a second, the start of a name the card
// puts the cursor on.
void FolderView::searched(char32_t letter) {
    const tal::Document* in = document();
    const auto now = in != nullptr ? in->now() : std::chrono::steady_clock::time_point{};

    if (now - typed_at_ > 1s) typed_.clear();

    tal::text::encoded(typed_, letter);
    typed_at_ = now;
    folder().searched(typed_);
}

// The table's cursor where the card's is.
void FolderView::synced() {
    if (*table_->current != folder().cursor()) table_->current = folder().cursor();
}

// The table's marks as the card's, and the row of state.
void FolderView::marked() {
    table_->unmark();

    for (std::size_t row : folder().marks()) table_->mark(row, true);

    told();
}

// The read, the trouble and the order of the card shown: a read under way shows the spinner after
// 150 ms (once the view is in a document), one ended takes the spinner and the button away; in
// this computer the volumes are measured again every two seconds (`FolderCard::measure`); the
// titles of the columns show the order; what the card says of the network shows (`noticed`).
void FolderView::stated() {
    headed();
    noticed();
    bannered();
    crumbs_->set(folder().folder());

    if (folder().reading() || folder().listing_more()) {
        if (!spinner_.waiting()) {
            spin_ = 0;

            if (tal::Document* in = document()) {
                spinner_ = in->after(150ms, [this](tal::Timer& again) {
                    spun();
                    again.again(100ms);
                });
            }
        }

        return;
    }

    spinner_ = tal::Timer{};

    if (!folder().computer()) {
        measuring_ = tal::Timer{};
    } else if (!measuring_.waiting()) {
        if (tal::Document* in = document()) {
            measuring_ = in->after(measuring, [this](tal::Timer& again) {
                folder().measure();
                again.again(measuring);
            });
        }
    }

    if (stop_ != nullptr) {
        (void)bar_->children().remove(*stop_);
        stop_ = nullptr;
    }

    if (!folder().trouble().empty()) {
        status_->text = folder().trouble();

        return;
    }

    told();
}

// What the card says of a share or a folder of the network, in place of the table (in the class
// "notice"): connecting, with what the system's window asks and that Esc gives it up; failed, with
// why and "Try again", "Another login" and "Back"; unavailable, with why, that the card comes back
// by itself (the folder read again every 10 s while it is shown) and "Connect again", "This
// computer" and "Close". The focus, when it was in the view, goes to the first answer (or the
// notice) and back to the table after, once they are laid out.
void FolderView::noticed() {
    const Reaching& now = folder().reaching();
    const std::optional<Reaching::Stage> stage = now.stage == Reaching::Stage::none ? std::nullopt : std::optional<Reaching::Stage>{now.stage};

    if (stage == noticing_ && stage != Reaching::Stage::failed) return;

    const tal::Document* in = document();
    bool focused = refocus_;

    for (const tal::Node* at = in != nullptr ? in->focused() : nullptr; at != nullptr && !focused; at = at->parent()) focused = at == this;

    retrying_ = tal::Timer{};
    notice_hooks_ = tal::Hooks{};
    if (notice_ == nullptr) {
        notice_ = std::make_shared<Notice>();
        notice_->add_class("notice");
        notice_->share(tal::Share{1, 0});
    }

    retired(std::move(answers_), emptied(*notice_));
    answers_.clear();

    if (!stage) {
        if (noticing_) {
            (void)column_->children().remove(*notice_);
            (void)column_->children().insert(2, std::move(parked_));
        }

        noticing_ = std::nullopt;
        refocus_ = focused;

        return;
    }

    if (!noticing_) parked_ = column_->children().remove(*table_);

    if (!noticing_) (void)column_->children().insert(2, notice_);

    noticing_ = stage;

    const auto line = [this](std::string text, std::string_view part = {}) {
        tal::Label& made = notice_->children().add<tal::Label>(std::move(text));

        made.wrap = true;

        if (!part.empty()) made.add_class(std::string{part});
    };
    const auto answer = [this](std::string text) {
        answers_.push_back(std::make_shared<tal::Action>(std::move(text)));

        return answers_.back();
    };
    const std::string where = now.address;
    std::vector<std::shared_ptr<tal::Action>> offered;

    switch (*stage) {
        case Reaching::Stage::none: break;
        case Reaching::Stage::asking:
            line(said::network::connecting(where), "heading");
            line(said::network::asks_twa());
            line(said::network::stops(), "hint");
            break;
        case Reaching::Stage::connecting:
            line(said::network::connecting(where), "heading");
            line(said::network::asks());
            line(said::network::stops(), "hint");
            break;
        case Reaching::Stage::failed: {
            line(said::network::unconnected(where), "heading");

            switch (now.kind) {
                case tal::Kind::denied: line(said::network::denied()); break;
                case tal::Kind::missing: line(said::network::missing()); break;
                case tal::Kind::broken: line(said::network::broken()); break;
                case tal::Kind::refused: line(said::network::refused()); break;
                case tal::Kind::unsupported: line(said::network::unsupported()); break;
                default: line(now.why); break;
            }

            offered = {answer(said::network::retry()), answer(said::network::relogin()), answer(said::network::back())};
            notice_hooks_.add(offered[0]->on<tal::Run>([this](tal::Run&) { folder().retry(); }));
            notice_hooks_.add(offered[1]->on<tal::Run>([this](tal::Run&) { folder().relogin(); }));
            notice_hooks_.add(offered[2]->on<tal::Run>([this](tal::Run&) { folder().unreached(); }));
            break;
        }
        case Reaching::Stage::offline:
            line(said::network::unavailable(where), "heading");
            line(said::network::offline());
            offered = {answer(said::network::reconnect()), answer(said::folder::computer()), answer(said::network::close())};
            notice_hooks_.add(offered[0]->on<tal::Run>([this](tal::Run&) { folder().retry(); }));
            notice_hooks_.add(offered[1]->on<tal::Run>([this](tal::Run&) { folder().go(tal::Path{}); }));
            notice_hooks_.add(offered[2]->on<tal::Run>([this](tal::Run&) {
                folder().close();
            }));

            if (tal::Document* document_in = document())
                retrying_ = document_in->after(10s, [this](tal::Timer& again) {
                    if (!folder().reading()) folder().retry();

                    again.again(10s);
                });

            break;
    }

    if (!offered.empty()) {
        tal::Row& row = notice_->children().add<tal::Row>(2);

        for (const std::shared_ptr<tal::Action>& one : offered) (void)row.children().add<tal::Button>(one);
    }

    refocus_ = focused;
}

// Keeps `answers` and `nodes`, taken out of a notice or the banner, until the view is laid out
// again: an event that led to their going may still be told by one of them.
void FolderView::retired(std::vector<std::shared_ptr<tal::Action>> answers, std::vector<std::shared_ptr<tal::Node>> nodes) {
    for (std::shared_ptr<tal::Action>& one : answers) retired_.answers.push_back(std::move(one));

    for (std::shared_ptr<tal::Node>& one : nodes) retired_.nodes.push_back(std::move(one));
}

// Over the table, while things lie in the library's trash past its days (`FolderCard::aged`): how
// many, how long and how large, that what goes cannot come back, and "Erase for good" and
// "Later"; while they are erased, that alone. Nothing otherwise.
template <typename L>
void FolderView::aged_bannered(const L& line) {
    const std::optional<Aged>& aged = folder().aged();

    if (!aged) return;

    if (folder().erasing()) {
        line(said::aged::erasing(), "hint");

        return;
    }

    const std::size_t many = aged->entries.size();
    line("!  " + said::aged::said(said::aged::count(many, std::to_string(many)), std::to_string(aged->days), tal::text::size(aged->bytes)), "heading");
    line("   " + said::aged::hint());

    offers_ = {std::make_shared<tal::Action>(said::aged::erase()), std::make_shared<tal::Action>(said::aged::later())};
    banner_hooks_.add(offers_[0]->on<tal::Run>([this](tal::Run&) { folder().erase_aged(); }));
    banner_hooks_.add(offers_[1]->on<tal::Run>([this](tal::Run&) { folder().spare_aged(); }));

    tal::Row& row = banner_->children().add<tal::Row>(4);

    (void)row.children().add<tal::Node>().share(tal::Share{1, 0});

    for (const std::shared_ptr<tal::Action>& one : offers_) (void)row.children().add<tal::Button>(one);
}

// Over the table, while a tidying of the library, or a coming in, stopped short
// (`FolderCard::interrupted`): when and after how many steps, why, that the files are whole, and
// "Finish N", "Undo N" and "Later"; while it is being finished or taken back, that alone. Nothing
// otherwise.
void FolderView::bannered() {
    const TidyLog* log = folder().interrupted();

    banner_hooks_ = tal::Hooks{};
    retired(std::move(offers_), emptied(*banner_));
    offers_.clear();

    const auto line = [this](std::string text, std::string_view part = {}) {
        tal::Label& made = banner_->children().add<tal::Label>(std::move(text));

        made.wrap = true;

        if (!part.empty()) made.add_class(std::string{part});
    };

    if (log == nullptr) {
        aged_bannered(line);

        return;
    }

    if (folder().resuming()) {
        line(log->shelving ? said::incoming::resuming() : said::tidy::resuming(), "hint");

        return;
    }

    const std::size_t done = log->done();
    const std::size_t rest = log->steps.size() - done;

    const std::string when = tal::text::date(log->when, tal::text::Style::stamp);
    const std::string all = std::to_string(log->steps.size());

    if (log->shelving) line("!  " + said::incoming::interrupted(when, std::to_string(done), all, log->trouble), "heading");
    else line("!  " + said::tidy::interrupted(when, std::to_string(done), all, log->trouble), "heading");
    line("   " + said::tidy::whole());

    offers_ = {std::make_shared<tal::Action>(said::tidy::finish(std::to_string(rest))), std::make_shared<tal::Action>(said::tidy::take_back(std::to_string(done))),
               std::make_shared<tal::Action>(said::tidy::later())};
    banner_hooks_.add(offers_[0]->on<tal::Run>([this](tal::Run&) { folder().resume(); }));
    banner_hooks_.add(offers_[1]->on<tal::Run>([this](tal::Run&) { folder().take_back(); }));
    banner_hooks_.add(offers_[2]->on<tal::Run>([this](tal::Run&) { folder().postpone(); }));

    tal::Row& row = banner_->children().add<tal::Row>(4);

    (void)row.children().add<tal::Node>().share(tal::Share{1, 0});

    for (const std::shared_ptr<tal::Action>& one : offers_) (void)row.children().add<tal::Button>(one);
}

// The spinner's next frame in the row of state, with the folder being read (past its first entries,
// with how many came) and the button "Stop".
void FolderView::spun() {
    if (!folder().reading() && !folder().listing_more()) return;

    const std::string_view frame = spinning[spin_ % spinning.size()];
    const std::size_t many = folder().count();

    ++spin_;
    status_->text = std::string{frame} + " " +
                    (folder().reading() ? said::folder::reading(folder().wanted().text()) : said::folder::listing_more(many, folder().wanted().text(), std::to_string(many)));

    if (stop_ == nullptr) stop_ = &bar_->children().add<tal::Button>(stopping_);
}

// The row of state: how many entries the folder holds (volumes, in this computer), with a filter
// how many of how many it shows, or how many are marked and their size.
void FolderView::told() {
    if ((folder().reading() || folder().listing_more()) && stop_ != nullptr) return;

    const std::size_t many = folder().count();
    const std::vector<tal::fs::Entry> chosen = folder().marked();

    if (folder().computer()) {
        status_->text = said::folder::volumes(many, std::to_string(many));

        return;
    }

    if (count_ != nullptr) count_->text = said::folder::counted(std::to_string(many), std::to_string(folder().total()));

    if (chosen.empty()) {
        status_->text = folder().filter().empty() || line_ != nullptr ? said::folder::summary(many, std::to_string(many))
                                                                      : said::folder::filtered(folder().filter().text(), std::to_string(many), std::to_string(folder().total()));

        return;
    }

    std::uint64_t bytes = 0;

    for (const tal::fs::Entry& one : chosen)
        if (!foldered(one)) bytes += one.size;

    status_->text = said::folder::marked(chosen.size(), std::to_string(chosen.size()), tal::text::size(bytes));
}

// The titles of the columns, the one the rows are sorted by with an arrow of the way; in this
// computer, those of volumes; in a library of films, the state, the name and what the recognition
// gives (the title, the year, the length). In a narrow pane the columns give up their place from
// the right, the name keeping 16 at least: attributes, created, modified, then size (used, size,
// then label; the length, the year, then the title).
void FolderView::headed() {
    if (folder().computer()) {
        table_->columns = std::vector<tal::Heading>{
            tal::Heading{said::folder::volume(), tal::Share{1, 8}, tal::Edge::start},
            tal::Heading{said::folder::label(), tal::Share{1, 8, 1}, tal::Edge::start},
            tal::Heading{said::folder::free(), tal::Share{0, 10}, tal::Edge::end},
            tal::Heading{said::folder::size(), tal::Share{0, 10, 2}, tal::Edge::end},
            tal::Heading{said::folder::used(), tal::Share{0, 14, 3}, tal::Edge::start},
        };

        return;
    }

    const Sorting sorting = folder().sorting();
    const Columns shown = folder().columns();
    const auto titled = [sorting](std::string title, Order by) { return sorting.by == by ? title + (sorting.down ? " ↓" : " ↑") : title; };

    if (folder().recognition() != nullptr && folder().recognition()->library().holding == Holding::music) {
        table_->columns = std::vector<tal::Heading>{
            tal::Heading{said::shelf::state(), tal::Share{0, 2}, tal::Edge::start},
            tal::Heading{titled(said::folder::name(), Order::name), tal::Share{1, 16}, tal::Edge::start},
            tal::Heading{said::shelf::album(), tal::Share{1, 20, 1}, tal::Edge::start},
            tal::Heading{said::shelf::year(), tal::Share{0, 6, 2}, tal::Edge::start},
            tal::Heading{said::shelf::count(), tal::Share{0, 11, 3}, tal::Edge::end},
            tal::Heading{said::shelf::format(), tal::Share{0, 9, 4}, tal::Edge::start},
        };

        return;
    }

    if (folder().recognition() != nullptr) {
        table_->columns = std::vector<tal::Heading>{
            tal::Heading{said::shelf::state(), tal::Share{0, 2}, tal::Edge::start},
            tal::Heading{titled(said::folder::name(), Order::name), tal::Share{1, 16}, tal::Edge::start},
            tal::Heading{said::shelf::title(), tal::Share{1, 16, 1}, tal::Edge::start},
            tal::Heading{said::shelf::year(), tal::Share{0, 9, 2}, tal::Edge::start},
            tal::Heading{said::shelf::length(), tal::Share{0, 8, 3}, tal::Edge::end},
        };

        return;
    }

    std::vector<tal::Heading> made{tal::Heading{titled(said::folder::name(), Order::name), tal::Share{1, 16}, tal::Edge::start}};

    if (shown.size) made.push_back(tal::Heading{titled(said::folder::size(), Order::size), tal::Share{0, folder().listing().bytes ? 15 : 10, 1}, tal::Edge::end});

    if (shown.modified) made.push_back(tal::Heading{titled(said::folder::modified(), Order::modified), tal::Share{0, 12, 2}, tal::Edge::end});

    if (shown.created) made.push_back(tal::Heading{said::folder::created(), tal::Share{0, 12, 3}, tal::Edge::end});

    if (shown.attributes) made.push_back(tal::Heading{said::folder::attributes(), tal::Share{0, 10, 4}, tal::Edge::start});

    table_->columns = std::move(made);
}

// The order each column of the table sorts by when its title is clicked, as the card shows its
// columns: the name, then the size and the day of change when shown; those after them (the day of
// birth, the attributes) do not sort. In a library the state and the name sort by the name, and
// what the recognition gives does not sort.
std::vector<Order> FolderView::sortable() const {
    if (folder().recognition() != nullptr) return {Order::name, Order::name};

    const Columns shown = folder().columns();
    std::vector<Order> made{Order::name};

    if (shown.size) made.push_back(Order::size);

    if (shown.modified) made.push_back(Order::modified);

    return made;
}

}
