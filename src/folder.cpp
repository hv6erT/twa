#include "folder.hpp"

#include <algorithm>
#include <array>
#include <compare>
#include <string_view>
#include <utility>

#include "tal/layout.hpp"
#include "tal/model.hpp"
#include "tal/trouble.hpp"
#include "tal/views.hpp"

#include "said.hpp"

namespace twa {

using namespace std::chrono_literals;

namespace {

// The frames of the spinner of a slow read, one every tenth of a second.
constexpr std::array<std::string_view, 10> spinning{"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};

// Whether `one` is a folder or a link to one.
bool foldered(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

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

// The rows of a folder in a view: the way up (".."), which a root has not, then the entries in the
// order of the view. The columns are the name (folders in the part "folder"), the size ("<DIR>" for
// a folder) and the day of the last change.
class FolderView::Rows : public tal::Model {
public:
    struct Row {
        tal::fs::Entry entry;
        bool up = false;
    };

    // Shows `made` in place of what it showed.
    void reset(std::vector<Row> made) {
        rows_ = std::move(made);
        told(tal::Changes{tal::Changes::Kind::reset});
    }

    // The row `row`.
    [[nodiscard]] const Row& at(std::size_t row) const { return rows_[row]; }

    // How many rows there are.
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    // The text of the row `row` in the column `column`.
    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const Row& one = rows_[row];
        const bool folder = one.up || foldered(one.entry);

        switch (column) {
            case 0: return tal::Entry{one.up ? said::folder::up() : std::string{one.entry.where.name()}, folder ? "folder" : "", {}, tal::Elide::end, false};
            case 1: return tal::Entry{folder ? said::folder::dir() : tal::text::size(one.entry.size), {}, {}, tal::Elide::none, false};
            default: return tal::Entry{one.up ? std::string{} : tal::text::date(one.entry.modified, tal::text::Style::date), {}, {}, tal::Elide::none, false};
        }
    }

private:
    std::vector<Row> rows_;
};

// The table of a folder view, in the class "folder" too: a click with Ctrl or Shift held marks rows
// as the view says (`FolderView::clicked`), which needs the keys held and the row current before
// the click, taken on the way down to the table.
class FolderView::Grid : public tal::Table {
public:
    // A table of `model` in `headings`, for `owner`.
    Grid(std::shared_ptr<tal::Model> model, std::vector<tal::Heading> headings, FolderView& owner) : Table(std::move(model), std::move(headings)), owner_(owner) {
        add_class("folder");

        held_.add(on<tal::MouseEvent>(
            [this](tal::MouseEvent& what) {
                if (what.press != tal::Press::click) return;

                mods_ = what.mods;
                anchor_ = *current;
            },
            tal::Phase::capture));
    }

protected:
    // A click on `row`: the view hears of it with the keys held and the row current before.
    void clicked(std::size_t row, int x) override {
        tal::Table::clicked(row, x);
        owner_.clicked(row, mods_, anchor_);
    }

private:
    FolderView& owner_;
    tal::Mods mods_;
    std::size_t anchor_ = 0;
    tal::Hooks held_;
};

// A view of `folder` through `files`, in the class "folder-view": a table of its entries in the
// order `sorting` says over a row of state, the cursor on `cursor` once read when it names an
// entry. Enter or a double click on a folder (or "..") goes there; a click on a column's title
// sorts by it, again the other way; letters typed within a second of each other move the cursor to
// the next name starting with them. The folder is read in a task: a read that takes over 150 ms
// shows a spinner and the button "Stop", and a read that fails leaves the view where it was with
// the trouble in the row of state. The folder shown is watched, and read again when it changes, the
// cursor and the marks kept by name.
FolderView::FolderView(tal::Port<tal::fs::Files> files, tal::Path folder, Sorting sorting, std::optional<std::string> cursor)
    : files_(std::move(files)),
      folder_(folder),
      wanted_(folder),
      sorting_(sorting),
      rows_(std::make_shared<Rows>()),
      stopping_(std::make_shared<tal::Action>(said::folder::stop())) {
    classes({"view", "folder-view"});

    tal::Column& column = children().add<tal::Column>();

    column.share(tal::Share{1, 0});
    table_ = &column.children().add<Grid>(rows_, std::vector<tal::Heading>{}, *this);
    table_->share(tal::Share{1, 0});
    bar_ = &column.children().add<tal::Row>(1);
    status_ = &bar_->children().add<tal::Label>();
    status_->share(tal::Share{1, 0});
    status_->elide = tal::Elide::end;
    status_->add_class("status");

    hooks_.add(table_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        picked(what.row);
    }));

    hooks_.add(table_->on<tal::Sorted>([this](tal::Sorted& what) {
        what.take();

        const Order by = what.column == 1 ? Order::size : what.column == 2 ? Order::modified : Order::name;

        sort(Sorting{by, by == sorting_.by && !sorting_.down});
    }));

    hooks_.add(otherwise<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const char32_t letter = what.key.letter();
        const tal::Mods mods = what.key.mods();

        if (letter == 0 || letter == U' ' || mods.ctrl || mods.alt) return;

        what.take();
        searched(letter);
    }));

    hooks_.add(stopping_->on<tal::Run>([this](tal::Run&) { stop(); }));

    headed();
    started(std::move(folder), std::move(cursor), Way::stay, false);
}

// Stops the read and the watch before the rest goes.
FolderView::~FolderView() {
    reads_.cancel();
    watches_.cancel();
}

// A view out of its record in a layout (`saved`): the folder, the order and the entry the cursor
// stood on. A record that is not such throws `Trouble` of kind `malformed`.
std::shared_ptr<FolderView> FolderView::restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record) {
    const tal::json::Value* path = record.kind() == tal::json::Kind::object ? record.find("path") : nullptr;

    if (path == nullptr || path->kind() != tal::json::Kind::string || path->string().empty())
        throw tal::Trouble{tal::Kind::malformed, "A folder view without a path."};

    Sorting sorting;

    if (const tal::json::Value* by = record.find("sort"); by != nullptr && by->kind() == tal::json::Kind::string) {
        if (by->string() == "size") sorting.by = Order::size;
        else if (by->string() == "modified") sorting.by = Order::modified;
    }

    if (const tal::json::Value* down = record.find("down"); down != nullptr && down->kind() == tal::json::Kind::boolean) sorting.down = down->boolean();

    std::optional<std::string> cursor;

    if (const tal::json::Value* at = record.find("cursor"); at != nullptr && at->kind() == tal::json::Kind::string) cursor = at->string();

    return std::make_shared<FolderView>(std::move(files), tal::Path::restored(path->string()), sorting, std::move(cursor));
}

// The name of the folder shown, or the whole path of a root.
std::string FolderView::title() const { return folder_.root() || folder_.name().empty() ? folder_.text() : std::string{folder_.name()}; }

// The view as the layout keeps it: its kind, the folder, the order and the entry under the cursor.
tal::json::Value FolderView::saved() const {
    tal::json::Value made = tal::json::Value::object();

    made.put("kind", kind());
    made.put("path", std::string{folder_.stored()});
    made.put("sort", order_name(sorting_.by));
    made.put("down", sorting_.down);

    if (const std::optional<tal::fs::Entry> at = current()) made.put("cursor", std::string{at->where.name()});

    return made;
}

// Another view of the same folder in the same order, the cursor on the same entry.
std::shared_ptr<View> FolderView::twin() const {
    const std::optional<tal::fs::Entry> at = current();

    return std::make_shared<FolderView>(files_, folder_, sorting_, at ? std::optional<std::string>{std::string{at->where.name()}} : std::nullopt);
}

// The focus goes to the table.
void FolderView::focus_in() { table_->focus(); }

// The names of the rows in order, ".." among them: what the view shows.
std::vector<std::string> FolderView::names() const {
    std::vector<std::string> made;

    for (std::size_t row = 0; row < rows_->rows(); ++row) made.push_back(rows_->entry(row, 0).text);

    return made;
}

// The entry under the cursor; none on "..", or in an empty view.
std::optional<tal::fs::Entry> FolderView::current() const {
    if (rows_->rows() == 0) return std::nullopt;

    const Rows::Row& one = rows_->at(std::min(*table_->current, rows_->rows() - 1));

    if (one.up) return std::nullopt;

    return one.entry;
}

// The marked entries in the order of the rows.
std::vector<tal::fs::Entry> FolderView::marked() const {
    std::vector<std::size_t> rows = table_->marks();
    std::vector<tal::fs::Entry> made;

    std::sort(rows.begin(), rows.end());

    for (std::size_t row : rows)
        if (row < rows_->rows() && !rows_->at(row).up) made.push_back(rows_->at(row).entry);

    return made;
}

// Shows the folder `to`, the cursor on its first row; the folder shown before goes into the
// history.
void FolderView::go(tal::Path to) { started(std::move(to), std::nullopt, Way::go, false); }

// Shows the folder above, the cursor on the folder left; nothing at a root (which would only read
// the root again).
void FolderView::up() {
    if (folder_.root() || folder_.parent().empty() || folder_.parent().same(folder_)) return;

    started(folder_.parent(), std::string{folder_.name()}, Way::go, false);
}

// Shows the folder before in the history, the cursor where it stood there.
void FolderView::back() {
    if (back_.empty()) return;

    started(back_.back().folder, back_.back().cursor, Way::back, false);
}

// Shows the folder after in the history, the cursor where it stood there.
void FolderView::forward() {
    if (forward_.empty()) return;

    started(forward_.back().folder, forward_.back().cursor, Way::forward, false);
}

// Reads the folder shown again, the cursor and the marks kept by name.
void FolderView::refresh() { started(folder_, std::nullopt, Way::stay, true); }

// Gives up the read under way: the view stays as it was.
void FolderView::stop() {
    if (!reading_) return;

    ++generation_;
    reads_.cancel();
    reading_ = false;
    spinner_ = tal::Timer{};

    if (stop_ != nullptr) {
        (void)bar_->children().remove(*stop_);
        stop_ = nullptr;
    }

    told();
}

// Orders the rows as `how` says, the cursor and the marks kept.
void FolderView::sort(Sorting how) {
    sorting_ = how;
    headed();
    shown(entries_, std::nullopt, true);
}

// Puts the cursor on the entry named `name`, when there is one.
void FolderView::point(std::string_view name) {
    if (const std::optional<std::size_t> row = row_of(name)) table_->current = *row;
}

// Marks the entry under the cursor, or unmarks a marked one, and moves the cursor down; ".." is
// never marked.
void FolderView::toggle() {
    const std::size_t many = rows_->rows();

    if (many == 0) return;

    const std::size_t row = std::min(*table_->current, many - 1);

    if (!rows_->at(row).up) table_->mark(row, !table_->marked(row));

    table_->current = std::min(row + 1, many - 1);
    told();
}

// Marks the entry under the cursor and moves the cursor up (`upward`) or down.
void FolderView::stepped(bool upward) {
    const std::size_t many = rows_->rows();

    if (many == 0) return;

    const std::size_t row = std::min(*table_->current, many - 1);

    if (!rows_->at(row).up) table_->mark(row, true);

    table_->current = upward ? (row == 0 ? 0 : row - 1) : std::min(row + 1, many - 1);
    told();
}

// Marks every entry (`on`), or none.
void FolderView::select_all(bool on) {
    for (std::size_t row = 0; row < rows_->rows(); ++row)
        if (!rows_->at(row).up) table_->mark(row, on);

    told();
}

// Begins reading `to`, giving up any read under way: the spinner after 150 ms, then the rows. The
// history moves as `way` says once the read succeeds; `keep` keeps the cursor and marks by name.
void FolderView::started(tal::Path to, std::optional<std::string> cursor, Way way, bool keep) {
    ++generation_;
    reads_.cancel();
    wanted_ = to;
    reading_ = true;
    spin_ = 0;
    spinner_ = tal::Timer{};

    if (tal::Document* in = document()) {
        spinner_ = in->after(150ms, [this](tal::Timer& again) {
            spun();
            again.again(100ms);
        });
    }

    reads_.run(read(std::move(to), generation_, std::move(cursor), way, keep));
}

// Reads `to` and shows it, unless another read began meanwhile (`generation`); a read that fails
// leaves the view as it was, the trouble in the row of state.
tal::Task<void> FolderView::read(tal::Path to, std::uint64_t generation, std::optional<std::string> cursor, Way way, bool keep) {
    std::vector<tal::fs::Entry> entries;
    std::string failed;

    try {
        entries = co_await files_->list(to);
    } catch (const tal::Trouble& one) {
        failed = one.what();
    }

    if (generation != generation_) co_return;

    reading_ = false;
    spinner_ = tal::Timer{};

    if (stop_ != nullptr) {
        (void)bar_->children().remove(*stop_);
        stop_ = nullptr;
    }

    if (!failed.empty()) {
        trouble_ = said::folder::unreadable(to.text(), failed);
        status_->text = trouble_;

        co_return;
    }

    trouble_.clear();

    const bool moved = !to.same(folder_);
    const std::optional<tal::fs::Entry> was = current();
    const Visit left{folder_, was ? std::optional<std::string>{std::string{was->where.name()}} : std::nullopt};

    switch (way) {
        case Way::go:
            if (moved) {
                back_.push_back(left);
                forward_.clear();
            }

            break;
        case Way::back:
            forward_.push_back(left);
            back_.pop_back();
            break;
        case Way::forward:
            back_.push_back(left);
            forward_.pop_back();
            break;
        case Way::stay: break;
    }

    const bool unwatched = watching_ == 0 || moved;

    folder_ = to;
    entries_ = std::move(entries);
    shown(entries_, std::move(cursor), keep);

    if (moved) retitled();

    if (unwatched) {
        ++watching_;
        watches_.cancel();

        tal::fs::Watch watch = files_->watch(folder_);

        if (watch.held()) watches_.run(watched(std::move(watch), watching_));
    }
}

// Reads the folder again whenever it changes, while it is the one watched (`generation`).
tal::Task<void> FolderView::watched(tal::fs::Watch watch, std::uint64_t generation) {
    while (true) {
        const std::vector<tal::fs::Change> changes = co_await watch.next();

        if (generation != watching_ || changes.empty()) co_return;

        if (!reading_) refresh();
    }
}

// Shows `entries` in the order of the view: folders first, then files, each by the order's key and
// then by name, as people sort names (case aside, numbers by value); the way up first. With `keep`
// the cursor and the marks stay on the names they were on; else the cursor goes to `cursor` when it
// names an entry, or to the first row.
void FolderView::shown(std::vector<tal::fs::Entry> entries, std::optional<std::string> cursor, bool keep) {
    std::vector<std::string> marked_names;
    std::optional<std::string> at;

    if (keep) {
        for (const tal::fs::Entry& one : marked()) marked_names.emplace_back(one.where.name());

        if (const std::optional<tal::fs::Entry> here = current()) at = std::string{here->where.name()};
        else if (rows_->rows() != 0) at = said::folder::up();
    }

    if (cursor) at = cursor;

    const tal::text::Collation collation;
    const Sorting how = sorting_;

    std::stable_sort(entries.begin(), entries.end(), [&](const tal::fs::Entry& one, const tal::fs::Entry& two) {
        const bool first = foldered(one);
        const bool second = foldered(two);

        if (first != second) return first;

        std::strong_ordering order = std::strong_ordering::equal;

        if (how.by == Order::size && !first) order = one.size <=> two.size;
        else if (how.by == Order::modified) order = one.modified <=> two.modified;

        if (order == std::strong_ordering::equal) order = collation.compare(one.where.name(), two.where.name());

        return how.down ? order > 0 : order < 0;
    });

    std::vector<Rows::Row> made;

    if (!folder_.root() && !folder_.parent().empty() && !folder_.parent().same(folder_)) {
        tal::fs::Entry up;

        up.where = folder_.parent();
        up.type = tal::fs::Type::folder;
        made.push_back(Rows::Row{std::move(up), true});
    }

    for (tal::fs::Entry& one : entries) made.push_back(Rows::Row{std::move(one), false});

    rows_->reset(std::move(made));
    table_->unmark();

    for (const std::string& name : marked_names)
        if (const std::optional<std::size_t> row = row_of(name)) table_->mark(*row, true);

    const std::optional<std::size_t> row = at ? row_of(*at) : std::nullopt;

    table_->current = row.value_or(0);
    told();
}

// A click on `row` with `mods` held, `anchor` the row current before it: with Ctrl the entry is
// marked or unmarked, with Shift every entry from `anchor` to `row` is marked.
void FolderView::clicked(std::size_t row, tal::Mods mods, std::size_t anchor) {
    if (row >= rows_->rows()) return;

    if (mods.ctrl) {
        if (!rows_->at(row).up) table_->mark(row, !table_->marked(row));
    } else if (mods.shift) {
        for (std::size_t one = std::min(anchor, row); one <= std::max(anchor, row) && one < rows_->rows(); ++one)
            if (!rows_->at(one).up) table_->mark(one, true);
    } else {
        return;
    }

    told();
}

// Enter or a double click on `row`: into a folder, or up from "..".
void FolderView::picked(std::size_t row) {
    if (row >= rows_->rows()) return;

    const Rows::Row& one = rows_->at(row);

    if (one.up) {
        up();

        return;
    }

    if (foldered(one.entry)) go(one.entry.where);
}

// A letter typed: with the letters typed before it within a second, the start of a name to find,
// from the cursor on, round the end; the cursor goes to the first name that starts so (case aside).
void FolderView::searched(char32_t letter) {
    const tal::Document* in = document();
    const auto now = in != nullptr ? in->now() : std::chrono::steady_clock::time_point{};

    if (now - typed_at_ > 1s) typed_.clear();

    tal::text::encoded(typed_, letter);
    typed_at_ = now;

    const std::size_t many = rows_->rows();
    const std::string wanted = tal::text::folded(typed_);

    for (std::size_t step = 0; step < many; ++step) {
        const std::size_t row = (std::min(*table_->current, many - 1) + step) % many;

        if (rows_->at(row).up) continue;

        if (tal::text::folded(rows_->at(row).entry.where.name()).rfind(wanted, 0) == 0) {
            table_->current = row;

            return;
        }
    }
}

// The spinner's next frame in the row of state, with the folder being read and the button "Stop".
void FolderView::spun() {
    if (!reading_) return;

    const std::string_view frame = spinning[spin_ % spinning.size()];

    ++spin_;
    status_->text = std::string{frame} + " " + said::folder::reading(wanted_.text());

    if (stop_ == nullptr) stop_ = &bar_->children().add<tal::Button>(stopping_);
}

// The row of state: how many entries the folder holds, or how many are marked and their size.
void FolderView::told() {
    if (reading_ && stop_ != nullptr) return;

    std::uint64_t many = 0;

    for (std::size_t row = 0; row < rows_->rows(); ++row)
        if (!rows_->at(row).up) ++many;

    const std::vector<tal::fs::Entry> chosen = marked();

    if (chosen.empty()) {
        status_->text = said::folder::summary(many, std::to_string(many));

        return;
    }

    std::uint64_t bytes = 0;

    for (const tal::fs::Entry& one : chosen)
        if (!foldered(one)) bytes += one.size;

    status_->text = said::folder::marked(chosen.size(), std::to_string(chosen.size()), tal::text::size(bytes));
}

// The titles of the columns, the one the rows are sorted by with an arrow of the way.
void FolderView::headed() {
    const auto titled = [this](std::string title, Order by) { return sorting_.by == by ? title + (sorting_.down ? " ↓" : " ↑") : title; };

    table_->columns = std::vector<tal::Heading>{
        tal::Heading{titled(said::folder::name(), Order::name), tal::Share{1, 8}, tal::Edge::start},
        tal::Heading{titled(said::folder::size(), Order::size), tal::Share{0, 10}, tal::Edge::end},
        tal::Heading{titled(said::folder::modified(), Order::modified), tal::Share{0, 12}, tal::Edge::end},
    };
}

// The row of the entry named `name` (".." for the way up); none when no row has it.
std::optional<std::size_t> FolderView::row_of(std::string_view name) const {
    for (std::size_t row = 0; row < rows_->rows(); ++row) {
        const Rows::Row& one = rows_->at(row);

        if (one.up ? name == said::folder::up() : one.entry.where.name() == name) return row;
    }

    return std::nullopt;
}

}
