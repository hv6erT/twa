#include "properties.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

#include "tal/document.hpp"
#include "tal/trouble.hpp"

#include "folder.hpp"
#include "itemforms.hpp"
#include "said.hpp"

// The card of media properties: what a film (or any file) and its media are, as a sheet of
// sections (`sheet_of`), with a filter and switches that narrow what is in sight (`sieved`). It
// follows a folder card as the Info does, or shows one entry alone. The filter, the switches and
// whether the filter is pinned are the card's, kept with the layout; a filter not pinned goes when
// the card shows another entry.
namespace twa {

namespace {

// The signs of the switches of the line of the filter: only what changes, only what was changed,
// no empty values, the filter pinned.
constexpr std::array<std::string_view, 4> signs{"✎", "●", "∅", "⊕"};

// A flag of `record` under `name`; false without one.
bool flag_of(const tal::json::Value& record, std::string_view name) {
    const tal::json::Value* one = record.kind() == tal::json::Kind::object ? record.find(name) : nullptr;

    return one != nullptr && one->kind() == tal::json::Kind::boolean && one->boolean();
}

// A text of `record` under `name`; empty without one.
std::string text_of(const tal::json::Value& record, std::string_view name) {
    const tal::json::Value* one = record.kind() == tal::json::Kind::object ? record.find(name) : nullptr;

    return one != nullptr && one->kind() == tal::json::Kind::string ? one->string() : std::string{};
}

}

// A card of the properties of `entry`, as `files` gives them; without one it shows nothing until
// it follows a folder card or is restored.
PropertiesCard::PropertiesCard(tal::Port<tal::fs::Files> files, std::optional<tal::fs::Entry> entry) : files_(std::move(files)) {
    if (entry) held(std::move(entry));
}

// Stops the reading before the rest goes.
PropertiesCard::~PropertiesCard() { looks_.cancel(); }

// A card out of its record in a layout: its id, the card it follows, its filter, switches and pin,
// and the entry it showed, looked up again.
std::shared_ptr<PropertiesCard> PropertiesCard::restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record) {
    auto made = std::make_shared<PropertiesCard>(std::move(files));

    made->named_from(record);
    made->followed_from(record);
    made->filter_ = PropertyFilter{text_of(record, "filter")};
    made->sieving_ = Sieving{flag_of(record, "editable"), flag_of(record, "changed"), flag_of(record, "filled")};
    made->pinned_ = flag_of(record, "pinned");

    if (const std::string path = text_of(record, "path"); !path.empty())
        if (const std::optional<tal::Path> where = tal::Path::restored(path)) made->looks_.run(made->looked(*where, made->generation_));

    return made;
}

// "Media properties" with the arrow to the pane followed; while nothing is followed, with the name
// of the entry shown.
std::string PropertiesCard::title() const {
    if (!source_id().empty() || !entry_) return arrowed(said::sheet::title());

    return said::sheet::title() + ": " + std::string{entry_->where.name()};
}

// The card as the layout keeps it: its kind and id, the entry, the card followed, the filter, the
// switches and the pin.
tal::json::Value PropertiesCard::saved() const {
    tal::json::Value made = recorded();

    if (entry_) made.put("path", std::string{entry_->where.stored()});

    made.put("filter", filter_.text());
    made.put("editable", sieving_.editable);
    made.put("changed", sieving_.changed);
    made.put("filled", sieving_.filled);
    made.put("pinned", pinned_);
    followed_into(made);

    return made;
}

// A view of the card for a pane.
std::shared_ptr<View> PropertiesCard::viewed() { return std::make_shared<PropertiesView>(std::static_pointer_cast<PropertiesCard>(shared_from_this())); }

// What of the sheet is in sight, as the filter and the switches leave it (`sieved`).
SievedSheet PropertiesCard::sifted() const { return sieved(sheet_, filter_, sieving_, changed_); }

// Narrows the sheet by `one` (`Moved`).
void PropertiesCard::filter(PropertyFilter one) {
    filter_ = std::move(one);

    Moved made;

    told(made);
}

// Narrows the sheet by the switches `how` (`Moved`).
void PropertiesCard::sieving(Sieving how) {
    sieving_ = how;

    Moved made;

    told(made);
}

// Pins the filter, so that it stays when the card shows another entry, or unpins it (`Moved`).
void PropertiesCard::pin(bool on) {
    pinned_ = on;

    Moved made;

    told(made);
}

// The rows in sight as lines of text, "name: value", each group under its title; that nothing is
// shown without any.
std::vector<std::string> PropertiesCard::lines() const {
    std::vector<std::string> made;

    for (const SievedSection& section : sifted().sections)
        for (const SievedGroup& group : section.groups) {
            made.push_back(group.title);

            for (const SievedRow& one : group.rows) made.push_back(one.row.label + ": " + one.row.value);
        }

    if (made.empty()) made.push_back(said::preview::nothing());

    return made;
}

// Asks to go back to the list the card follows (`ReturnAsked`).
void PropertiesCard::back() {
    ReturnAsked made{*this};

    told(made);
}

// Shows `entry`, the one under the cursor of the card followed.
void PropertiesCard::shown(std::optional<tal::fs::Entry> entry) { held(std::move(entry)); }

// Holds `entry` as the one shown: the filter goes unless it is pinned, the title follows, and what
// it is gets read (`read`); the same entry shown again keeps what was read of it meanwhile.
void PropertiesCard::held(std::optional<tal::fs::Entry> entry) {
    const bool same = entry && entry_ && entry->where.same(entry_->where);

    if (!same) {
        described_.reset();
        item_.reset();

        if (!poster_picture_.empty()) {
            poster_picture_.clear();
            ++pictured_;
        }

        if (!pinned_) filter_ = PropertyFilter{};
    }

    entry_ = std::move(entry);
    reading_ = entry_.has_value();
    ++generation_;
    retitled();
    sheeted();

    if (entry_) looks_.run(read(*entry_, generation_));
}

// Shows the entry at `where`, looked up, as long as nothing else was shown meanwhile
// (`generation`); one no longer there shows nothing.
tal::Task<void> PropertiesCard::looked(tal::Path where, std::uint64_t generation) {
    std::optional<tal::fs::Entry> found;

    try {
        tal::Task<tal::fs::Entry> looking = files_->look(where);

        found = co_await std::move(looking);
    } catch (const tal::Trouble&) {
    }

    if (generation != generation_) co_return;

    held(std::move(found));
}

// Reads what `entry` is (`tal::meta::described`; not for a folder) and, as an item of a library,
// its item with its poster (`item_read`), as long as nothing else is shown meanwhile
// (`generation`); what cannot be read is nothing. The sheet follows each.
tal::Task<void> PropertiesCard::read(tal::fs::Entry entry, std::uint64_t generation) {
    if (entry.type != tal::fs::Type::folder) {
        std::optional<tal::meta::Description> found;

        try {
            tal::Task<tal::meta::Description> describing = tal::meta::described(entry.where, files_);

            found = co_await std::move(describing);
        } catch (const tal::Trouble&) {
        }

        if (generation != generation_) co_return;

        described_ = std::move(found);
        sheeted();
    }

    tal::Task<Itemized> itemizing = item_read(files_, entry);
    Itemized found = co_await std::move(itemizing);

    if (generation != generation_) co_return;

    item_ = std::move(found.item);

    if (found.poster != poster_picture_) {
        poster_picture_ = std::move(found.poster);
        ++pictured_;
    }

    reading_ = false;
    sheeted();
}

// Makes the sheet anew from what is known of the entry (`sheet_of`), with the numbers of its item
// and its state as the recognition of the folder card followed has them (`Moved`).
void PropertiesCard::sheeted() {
    if (!entry_) {
        sheet_ = PropertySheet{};
    } else {
        const FolderCard* from = source();
        const Recognition* known = from != nullptr ? from->recognition() : nullptr;
        SheetSource one{*entry_, described_ ? &*described_ : nullptr, item_ ? &*item_ : nullptr, {}, {}};

        if (item_) {
            one.identities = item_identities(*item_, known);
            one.standing = item_standing(*item_, known);
        }

        sheet_ = sheet_of(one);
    }

    Moved made;

    told(made);
}

// The lines of the table of a view: the head of each section in sight, the title of each group,
// and its rows (the name, the value and the aside, with where the filter found its terms, and a
// sign of what changes: ✎ a text, ⇄ a flag); a line that nothing fits the filter when nothing does.
class PropertiesView::Rows : public tal::Model {
public:
    enum class Kind { section, group, row, nothing };

    struct Line {
        Kind kind = Kind::row;
        std::size_t section = 0;
        std::string text;
        SievedRow row;
    };

    // Shows what of `sheet` is in sight; `narrowed` when a filter or a switch narrows it.
    void set(const SievedSheet& sheet, bool narrowed) {
        lines_.clear();

        for (std::size_t at = 0; at < sheet.sections.size(); ++at) {
            const SievedSection& section = sheet.sections[at];

            if (section.groups.empty()) continue;

            lines_.push_back(Line{Kind::section, at, section.name, {}});

            for (const SievedGroup& group : section.groups) {
                lines_.push_back(Line{Kind::group, at, group.title, {}});

                for (const SievedRow& one : group.rows) lines_.push_back(Line{Kind::row, at, {}, one});
            }
        }

        if (lines_.empty() && narrowed) lines_.push_back(Line{Kind::nothing, 0, said::sheet::nothing(), {}});

        told(tal::Changes{tal::Changes::Kind::reset});
    }

    // The line `row`, or none past the end.
    [[nodiscard]] const Line* at(std::size_t row) const { return row < lines_.size() ? &lines_[row] : nullptr; }

    // The line of the head of the section `section`, or none when it is not in sight.
    [[nodiscard]] std::optional<std::size_t> head_of(std::size_t section) const {
        for (std::size_t row = 0; row < lines_.size(); ++row)
            if (lines_[row].kind == Kind::section && lines_[row].section == section) return row;

        return std::nullopt;
    }

    // The line of the row of `key`, or none.
    [[nodiscard]] std::optional<std::size_t> row_of(const std::string& key) const {
        for (std::size_t row = 0; row < lines_.size(); ++row)
            if (lines_[row].kind == Kind::row && lines_[row].row.row.key == key) return row;

        return std::nullopt;
    }

    [[nodiscard]] std::size_t rows() const override { return lines_.size(); }

    // The text of the line `row` in the column `column`.
    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const Line* one = at(row);

        if (one == nullptr) return {};

        switch (one->kind) {
            case Kind::section: return column == 0 ? tal::Entry{"── " + one->text + " ──", "group", {}, tal::Elide::end, true} : tal::Entry{};
            case Kind::group: return column == 0 ? tal::Entry{"  " + one->text, "own", {}, tal::Elide::end, true} : tal::Entry{};
            case Kind::nothing: return column == 0 ? tal::Entry{one->text, "hint", {}, tal::Elide::end, true} : tal::Entry{};
            case Kind::row: break;
        }

        const SievedRow& shown = one->row;

        switch (column) {
            case 0: return tal::Entry{shown.row.label, "hint", shown.label_marks, tal::Elide::end, false};
            case 1: return tal::Entry{shown.row.value.empty() ? std::string{"—"} : shown.row.value, {}, shown.value_marks, tal::Elide::end, false};
            case 2: return tal::Entry{shown.row.aside, "hint", shown.aside_marks, tal::Elide::end, false};
            default: return tal::Entry{shown.row.kind == RowKind::text ? "✎" : shown.row.kind == RowKind::flag ? "⇄" : "", "own", {}, tal::Elide::none, false};
        }
    }

private:
    std::vector<Line> lines_;
};

// The list of the sections of a view: each by its name, with how many of its rows are in sight
// (of how many it has, while something narrows them).
class PropertiesView::Parts : public tal::Model {
public:
    // Lists the sections of `sheet`; `narrowed` when a filter or a switch narrows it.
    void set(const SievedSheet& sheet, bool narrowed) {
        sections_ = sheet.sections;
        narrowed_ = narrowed;
        told(tal::Changes{tal::Changes::Kind::reset});
    }

    [[nodiscard]] std::size_t rows() const override { return sections_.size(); }

    // The name of the section `row`, or how many of its rows are in sight.
    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        if (row >= sections_.size()) return {};

        const SievedSection& one = sections_[row];

        if (column == 0) return tal::Entry{one.name, one.hits == 0 ? "hint" : std::string{}, {}, tal::Elide::end, false};

        return tal::Entry{narrowed_ ? std::to_string(one.hits) + "/" + std::to_string(one.total) : std::to_string(one.total), "hint", {}, tal::Elide::none, false};
    }

private:
    std::vector<SievedSection> sections_;
    bool narrowed_ = false;
};

// A view of a card of media properties, in the class "properties-view": the head (the poster of
// an item, the title, the line of the year, the original title and the director, the chips of what
// the file holds, the state in its library); the line of the filter (class "filter": the field, the
// switches `signs`, how many rows are in sight of how many); the sections listed at the left with
// their counts and the rows at the right; how to use it under them. A letter typed in the field
// narrows the rows at once; Enter or Tab goes to the rows, ↑ and ↓ move their cursor, Esc clears
// the filter (in an empty field, goes to the rows). In the rows Tab and Shift+Tab go from section
// to section; Esc clears the filter, and with none asks to go back to the list followed. A click on
// a switch turns it, on a section goes there.
PropertiesView::PropertiesView(std::shared_ptr<PropertiesCard> card) : View(card), rows_(std::make_shared<Rows>()), parts_(std::make_shared<Parts>()) {
    add_class("properties-view");

    tal::Column& column = children().add<tal::Column>();

    column.share(tal::Share{1, 0});

    tal::Row& head = column.children().add<tal::Row>(1);

    poster_ = &head.children().add<PosterPicture>();

    head_ = &head.children().add<tal::Column>();
    head_->share(tal::Share{1, 10});
    title_ = &head_->children().add<tal::Label>();
    title_->add_class("title");
    title_->elide = tal::Elide::end;
    line_ = &head_->children().add<tal::Label>();
    line_->add_class("hint");
    line_->elide = tal::Elide::end;
    chips_ = &head_->children().add<tal::Label>();
    chips_->wrap = true;
    standing_ = &head_->children().add<tal::Label>();
    standing_->add_class("hint");
    standing_->wrap = true;

    tal::Row& filter = column.children().add<tal::Row>(1);

    filter.add_class("filter");
    (void)filter.children().add<tal::Label>(said::filter::sign());
    field_ = &filter.children().add<tal::Field>(card->filter().text());
    field_->share(tal::Share{1, 8});

    for (std::size_t which = 0; which < signs.size(); ++which) {
        FilterSwitch& made = filter.children().add<FilterSwitch>(std::string{signs[which]});

        switches_.push_back(&made);
        hooks_.add(made.on<Switched>([this, which](Switched&) { switched(which); }));
    }

    count_ = &filter.children().add<tal::Label>();
    count_->add_class("count");

    tal::Row& body = column.children().add<tal::Row>(1);

    body.share(tal::Share{1, 3});
    sections_ = &body.children().add<tal::Table>(parts_, std::vector<tal::Heading>{{std::string{}, tal::Share{1, 10}, tal::Edge::start}, {std::string{}, tal::Share{0, 7}, tal::Edge::end}});
    sections_->heading = false;
    sections_->share(tal::Share{1, 18, 1});
    table_ = &body.children().add<tal::Table>(rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{0, 20}, tal::Edge::start},
                                                                             {std::string{}, tal::Share{3, 12}, tal::Edge::start},
                                                                             {std::string{}, tal::Share{2, 8}, tal::Edge::start},
                                                                             {std::string{}, tal::Share{0, 2}, tal::Edge::end}});
    table_->heading = false;
    table_->share(tal::Share{6, 30});

    tal::Label& hint = column.children().add<tal::Label>(said::sheet::hint());

    hint.add_class("hint");
    hint.wrap = true;

    hooks_.add(card->on<Moved>([this](Moved&) { reshown(); }));
    hooks_.add(field_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(field_->text) && *field_->text != properties().filter().text()) properties().filter(PropertyFilter{*field_->text});
    }));
    hooks_.add(field_->on<tal::Arranged>([this](tal::Arranged&) {
        if (std::exchange(focusing_, false) && field_->focusable()) field_->focus();
    }));
    hooks_.add(field_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const tal::Code code = what.key.mods() == tal::Mods{} ? what.key.code() : tal::Code::none;

        if (code == tal::Code::enter || code == tal::Code::tab) {
            what.take();
            table_->focus();
        } else if (code == tal::Code::escape) {
            what.take();

            if (field_->text->empty()) table_->focus();
            else field_->text = std::string{};
        } else if ((code == tal::Code::up || code == tal::Code::down) && rows_->rows() != 0) {
            what.take();
            table_->current = code == tal::Code::up ? (*table_->current == 0 ? 0 : *table_->current - 1) : std::min(*table_->current + 1, rows_->rows() - 1);
        }
    }));
    hooks_.add(table_->on<tal::KeyEvent>([this](tal::KeyEvent& what) { keyed(what); }));
    hooks_.add(table_->on<tal::Changed>([this](tal::Changed& what) {
        if (!what.of(table_->current)) return;

        if (const Rows::Line* one = rows_->at(*table_->current); one != nullptr && one->kind != Rows::Kind::nothing) sections_->current = one->section;
    }));
    hooks_.add(sections_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        reached(what.row);
    }));
    reshown();
}

// The card shown.
PropertiesCard& PropertiesView::properties() const { return static_cast<PropertiesCard&>(card()); }

// The focus goes to the rows.
void PropertiesView::focus_in() { table_->focus(); }

// Ctrl+F: the focus goes to the field of the filter, once it is laid out.
void PropertiesView::filtering() {
    if (field_->focusable()) field_->focus();
    else focusing_ = true;
}

// The table of the rows.
tal::Table& PropertiesView::table() const { return *table_; }

// The list of the sections.
tal::Table& PropertiesView::sections() const { return *sections_; }

// How many rows are in sight of how many, as the line of the filter says it.
std::string PropertiesView::count() const { return *count_->text; }

// The lines of the head, in order: the title, the line under it, the chips, the state.
std::vector<std::string> PropertiesView::head() const { return {*title_->text, *line_->text, *chips_->text, *standing_->text}; }

// The lines of the table, the columns of a row parted by " | ".
std::vector<std::string> PropertiesView::lines() const {
    std::vector<std::string> made;

    for (std::size_t row = 0; row < rows_->rows(); ++row) {
        std::string line = rows_->entry(row, 0).text;

        for (std::size_t column = 1; column < 4; ++column)
            if (const std::string text = rows_->entry(row, column).text; !text.empty()) line += " | " + text;

        made.push_back(std::move(line));
    }

    return made;
}

// Shows the card anew: the head, the poster when it changed, the field (when the card's filter is
// another), the switches lit as the card's are, the count, the sections and the rows; the cursor
// stays on the row it stood on when that is still in sight, else where it stood.
void PropertiesView::reshown() {
    const PropertiesCard& card = properties();
    const PropertySheet& sheet = card.sheet();
    const SievedSheet sifted = card.sifted();
    const Sieving& how = card.sieving();
    const bool narrowed = !card.filter().empty() || how.editable || how.changed || how.filled;
    const std::size_t at = *table_->current;
    const Rows::Line* before = rows_->at(at);
    const std::string key = before != nullptr && before->kind == Rows::Kind::row ? before->row.row.key : std::string{};
    std::string chips;

    for (const std::string& one : sheet.head.chips) chips += (chips.empty() ? "" : "  │  ") + one;

    title_->text = card.reading() && sheet.head.title.empty() ? said::sheet::reading() : sheet.head.title;
    line_->text = sheet.head.line;
    chips_->text = chips;
    standing_->text = sheet.head.standing;
    headed(*line_, line_kept_, 1, !sheet.head.line.empty());
    headed(*standing_, standing_kept_, head_->children().size(), !sheet.head.standing.empty());

    if (*field_->text != card.filter().text()) field_->text = card.filter().text();

    const std::array<bool, 4> on{how.editable, how.changed, how.filled, card.pinned()};

    for (std::size_t which = 0; which < switches_.size(); ++which) {
        if (on[which]) switches_[which]->add_class("on");
        else switches_[which]->drop_class("on");
    }

    count_->text = said::sheet::shown(std::to_string(sifted.shown), std::to_string(sifted.total));
    parts_->set(sifted, narrowed);
    rows_->set(sifted, narrowed);

    if (rows_->rows() != 0) {
        const std::optional<std::size_t> kept = key.empty() ? std::nullopt : rows_->row_of(key);

        table_->current = kept.value_or(std::min(at, rows_->rows() - 1));
    }

    if (card.pictured() == pictured_) return;

    pictured_ = card.pictured();

    if (card.poster_picture().empty()) poster_->clear();
    else poster_->hold(card.poster_picture());
}

// Puts the line `one` of the head in it at `at` when `on`, else takes it out, `kept` holding it
// meanwhile: a line with nothing to say takes no room.
void PropertiesView::headed(tal::Label& one, std::shared_ptr<tal::Node>& kept, std::size_t at, bool on) {
    if (on == (kept == nullptr)) return;

    if (on) (void)head_->children().insert(std::min(at, head_->children().size()), std::exchange(kept, nullptr));
    else kept = head_->children().remove(one);
}

// Turns the switch `which` (as `signs` orders them).
void PropertiesView::switched(std::size_t which) {
    PropertiesCard& card = properties();
    Sieving how = card.sieving();

    switch (which) {
        case 0: how.editable = !how.editable; break;
        case 1: how.changed = !how.changed; break;
        case 2: how.filled = !how.filled; break;
        default: card.pin(!card.pinned()); return;
    }

    card.sieving(how);
}

// Moves the cursor to the head of the next section in sight (`forward`) or of the one before.
void PropertiesView::stepped(bool forward) {
    const Rows::Line* now = rows_->at(*table_->current);
    const std::size_t count = parts_->rows();

    if (now == nullptr || count == 0) return;

    for (std::size_t step = 1; step < count; ++step) {
        const std::size_t section = forward ? (now->section + step) % count : (now->section + count - step) % count;

        if (const std::optional<std::size_t> row = rows_->head_of(section)) {
            table_->current = *row;

            return;
        }
    }
}

// Moves the cursor to the head of the section `section` and the focus to the rows; a section
// with nothing in sight keeps the cursor where it is.
void PropertiesView::reached(std::size_t section) {
    if (const std::optional<std::size_t> row = rows_->head_of(section)) table_->current = *row;

    table_->focus();
}

// The keys of the rows: Tab and Shift+Tab go from section to section; Esc clears the filter, and
// without one asks to go back to the list followed.
void PropertiesView::keyed(tal::KeyEvent& what) {
    const tal::Code code = what.key.code();

    if (code == tal::Code::tab && (what.key.mods() == tal::Mods{} || what.key.mods() == tal::Mods{.shift = true})) {
        what.take();
        stepped(what.key.mods() == tal::Mods{});
    } else if (code == tal::Code::escape && what.key.mods() == tal::Mods{}) {
        what.take();

        if (!properties().filter().empty()) properties().filter(PropertyFilter{});
        else properties().back();
    }
}

}
