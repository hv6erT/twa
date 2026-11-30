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

// The switches of the line of the filter, as they are said: only what changes, only what was
// changed, no empty values, the filter pinned.
std::array<std::string, 4> switch_texts() { return {said::sheet::switches::editable(), said::sheet::switches::changed(), said::sheet::switches::filled(), said::sheet::switches::pinned()}; }

// Where the sign `sign` stands in `text`, as marks of the part `part`.
std::vector<tal::Mark> signed_marks(const std::string& text, std::string_view sign, std::string_view part) {
    std::vector<tal::Mark> made;

    for (std::size_t at = text.find(sign); at != std::string::npos; at = text.find(sign, at + sign.size())) made.push_back(tal::Mark{at, at + sign.size(), std::string{part}, {}});

    return made;
}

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
            one.placed = item_placed(*item_, known);
        }

        sheet_ = sheet_of(one);
    }

    Moved made;

    told(made);
}

// The lines of the table of a view. With nothing narrowing the sheet, the groups of the section
// shown, each under its title; narrowed, the groups of every section with rows in sight, each
// titled "Section › Group", and last the groups folded for having none. A row shows its name, its
// value with a sign of what changes after it (✎ a text, ⇄ a flag, in the part "sign") and its
// aside, with where the filter found its terms; a line says so when nothing fits the filter.
class PropertiesView::Rows : public tal::Model {
public:
    enum class Kind { group, row, folded, nothing };

    struct Line {
        Kind kind = Kind::row;
        std::size_t section = 0;
        std::string text;
        SievedRow row;
    };

    // Shows what of `sheet` is in sight: when `narrowed`, every section; else the section numbered
    // `section`.
    void set(const SievedSheet& sheet, bool narrowed, std::size_t section) {
        lines_.clear();

        std::string folded;

        for (std::size_t at = 0; at < sheet.sections.size(); ++at) {
            if (!narrowed && at != section) continue;

            const SievedSection& one = sheet.sections[at];

            for (const SievedGroup& group : one.groups) {
                lines_.push_back(Line{Kind::group, at, narrowed ? one.name + " › " + group.title : group.title, {}});

                for (const SievedRow& row : group.rows) lines_.push_back(Line{Kind::row, at, {}, row});
            }

            if (!narrowed) continue;

            for (const FoldedGroup& gone : one.folded)
                folded += (folded.empty() ? "" : ", ") + said::sheet::folded_group(gone.title, std::to_string(gone.total));
        }

        if (narrowed && lines_.empty()) lines_.push_back(Line{Kind::nothing, 0, said::sheet::nothing(), {}});
        else if (narrowed && !folded.empty()) lines_.push_back(Line{Kind::folded, 0, said::sheet::folded(folded), {}});

        told(tal::Changes{tal::Changes::Kind::reset});
    }

    // The line `row`, or none past the end.
    [[nodiscard]] const Line* at(std::size_t row) const { return row < lines_.size() ? &lines_[row] : nullptr; }

    // The first line of the section `section`, or none when it has none in sight.
    [[nodiscard]] std::optional<std::size_t> first_of(std::size_t section) const {
        for (std::size_t row = 0; row < lines_.size(); ++row)
            if ((lines_[row].kind == Kind::group || lines_[row].kind == Kind::row) && lines_[row].section == section) return row;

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
            case Kind::group: return column == 0 ? tal::Entry{one->text, "group", {}, tal::Elide::end, true} : tal::Entry{};
            case Kind::folded:
            case Kind::nothing: return column == 0 ? tal::Entry{one->text, "hint", {}, tal::Elide::end, true} : tal::Entry{};
            case Kind::row: break;
        }

        const SievedRow& shown = one->row;

        switch (column) {
            case 0: return tal::Entry{shown.row.label, "hint", shown.label_marks, tal::Elide::end, false};
            case 1: {
                const std::string_view sign = shown.row.kind == RowKind::text ? "✎" : shown.row.kind == RowKind::flag ? "⇄" : "";
                std::string text = shown.row.value.empty() ? std::string{"—"} : shown.row.value;
                std::vector<tal::Mark> marks = shown.row.value.empty() ? std::vector<tal::Mark>{} : shown.value_marks;

                if (!sign.empty()) {
                    marks.push_back(tal::Mark{text.size() + 1, text.size() + 1 + sign.size(), "sign", {}});
                    text += " " + std::string{sign};
                }

                return tal::Entry{std::move(text), {}, std::move(marks), tal::Elide::end, false};
            }
            default: return tal::Entry{shown.row.aside, "hint", shown.aside_marks, tal::Elide::end, false};
        }
    }

private:
    std::vector<Line> lines_;
};

// The list of the sections of a view: each by its name, with how many rows it has (how many of
// them are in sight, while something narrows them).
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

        if (column == 0) return tal::Entry{one.name, narrowed_ && one.hits == 0 ? "hint" : std::string{}, {}, tal::Elide::end, false};

        return tal::Entry{narrowed_ ? std::to_string(one.hits) + "/" + std::to_string(one.total) : std::to_string(one.total), "hint", {}, tal::Elide::none, false};
    }

private:
    std::vector<SievedSection> sections_;
    bool narrowed_ = false;
};

// A row of chips, in the class "chips": each chip a label of the class "chip" ("chip lit" for one
// that stands out), with a space on both sides; they go on side by side a cell apart, and one that
// does not fit goes whole to the next line.
ChipFlow::ChipFlow() { add_class("chips"); }

// Shows `chips` in place of those there were.
void ChipFlow::set(const std::vector<SheetChip>& chips) {
    gone_.clear();

    while (!children().empty()) gone_.push_back(children().remove(*children().begin()));

    for (const SheetChip& one : chips) {
        tal::Label& made = children().add<tal::Label>(" " + one.text + " ");

        made.add_class("chip");

        if (one.lit) made.add_class("lit");
    }
}

// The texts of the chips, without their spaces.
std::vector<std::string> ChipFlow::texts() const {
    std::vector<std::string> made;

    for (const tal::Node& one : children()) {
        const std::string& text = *static_cast<const tal::Label&>(one).text;

        made.push_back(text.size() >= 2 ? text.substr(1, text.size() - 2) : text);
    }

    return made;
}

// As wide as the room allows and as high as the lines of chips that takes.
tal::Size ChipFlow::measure(tal::Limits room) const {
    const std::vector<tal::Area> places = spread(room.most.wide);
    int high = 0;
    int wide = 0;

    for (const tal::Area& one : places) {
        high = std::max(high, one.at.y + one.size.high);
        wide = std::max(wide, one.at.x + one.size.wide);
    }

    return tal::Size{wide, high};
}

// Each chip in its place (`spread`).
void ChipFlow::arrange(tal::Area inside) {
    const std::vector<tal::Area> places = spread(inside.size.wide);
    std::size_t at = 0;

    for (tal::Node& one : children()) {
        const tal::Area& place = places[at++];

        one.placed(tal::Area{{inside.at.x + place.at.x, inside.at.y + place.at.y}, place.size});
    }
}

// Where the chips go in a line `wide` cells wide: one after another a cell apart, a chip that
// does not fit after the one before it at the start of the next line; one wider than the line
// cut to it.
std::vector<tal::Area> ChipFlow::spread(int wide) const {
    std::vector<tal::Area> made;
    int x = 0;
    int y = 0;

    for (tal::Node& one : children()) {
        const int length = std::min(one.measured(tal::Limits{{0, 0}, {std::max(wide, 1), 1}}).wide, std::max(wide, 1));

        if (x > 0 && x + length > wide) {
            x = 0;
            ++y;
        }

        made.push_back(tal::Area{{x, y}, {length, 1}});
        x += length + 1;
    }

    return made;
}

// A view of a card of media properties, in the class "properties-view", as the design of the card
// lays it out. The head: the poster of an item; the title (class "title") with the year, original
// title and director after it; the chips of what the file holds (`ChipFlow`); the state in the
// library, ✓ in the part "ok". The line of the filter (class "filter"): its name, the field with
// a hint, the switches with their words, at the right what is in sight. Under it the sections at
// the left (a table of the class "parts", with how to use the card under it) and at the right the
// rows (`Rows`): of the section chosen, or of every section while a filter or a switch narrows
// them. A line at the bottom (class "bar") says what the signs mean.
//
// A letter typed in the field narrows the rows at once; Enter or Tab goes to the rows, ↑ and ↓ move
// their cursor, Esc clears the filter (in an empty field, goes to the rows). In the rows Tab and
// Shift+Tab go from section to section; Esc clears the filter, and with none asks to go back to the
// list followed. A click on a switch turns it, on a section shows it.
PropertiesView::PropertiesView(std::shared_ptr<PropertiesCard> card) : View(card), rows_(std::make_shared<Rows>()), parts_(std::make_shared<Parts>()) {
    add_class("properties-view");

    tal::Column& column = children().add<tal::Column>();

    column.share(tal::Share{1, 0});

    tal::Row& head = column.children().add<tal::Row>(1);

    poster_ = &head.children().add<PosterPicture>();
    head_ = &head.children().add<tal::Column>();
    head_->share(tal::Share{1, 10});

    tal::Row& named_row = head_->children().add<tal::Row>(1);

    title_ = &named_row.children().add<tal::Label>();
    title_->add_class("title");
    line_ = &named_row.children().add<tal::Label>();
    line_->add_class("hint");
    line_->elide = tal::Elide::end;
    line_->share(tal::Share{1, 0});
    chips_ = &head_->children().add<ChipFlow>();
    standing_ = &head_->children().add<tal::Label>();
    standing_->add_class("hint");
    standing_->wrap = true;

    tal::Row& filter = column.children().add<tal::Row>(1);

    filter.add_class("filter");
    (void)filter.children().add<tal::Label>(said::sheet::filter());
    field_ = &filter.children().add<tal::Field>(card->filter().text());
    field_->hint = said::sheet::filter_hint();
    field_->share(tal::Share{1, 16});

    const std::array<std::string, 4> texts = switch_texts();

    for (std::size_t which = 0; which < texts.size(); ++which) {
        FilterSwitch& made = filter.children().add<FilterSwitch>(texts[which]);

        made.share(tal::Share{0, 0, static_cast<int>(which + 1)});
        switches_.push_back(&made);
        hooks_.add(made.on<Switched>([this, which](Switched&) { switched(which); }));
    }

    count_ = &filter.children().add<tal::Label>();
    count_->add_class("count");
    count_->justify = tal::Edge::end;
    count_->share(tal::Share{0, 0, 5});

    tal::Row& body = column.children().add<tal::Row>(1);

    body.share(tal::Share{1, 3});

    tal::Column& side = body.children().add<tal::Column>(1);

    side.share(tal::Share{1, 18, 1});
    sections_ = &side.children().add<tal::Table>(parts_, std::vector<tal::Heading>{{std::string{}, tal::Share{1, 10}, tal::Edge::start}, {std::string{}, tal::Share{0, 7}, tal::Edge::end}});
    sections_->add_class("parts");
    sections_->heading = false;
    sections_->share(tal::Share{1, 3});

    tal::Label& keys = side.children().add<tal::Label>(said::sheet::keys());

    keys.add_class("hint");
    keys.wrap = true;
    table_ = &body.children().add<tal::Table>(rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{2, 14}, tal::Edge::start},
                                                                             {std::string{}, tal::Share{3, 14}, tal::Edge::start},
                                                                             {std::string{}, tal::Share{3, 10, 1}, tal::Edge::start}});
    table_->heading = false;
    table_->share(tal::Share{6, 30});

    tal::Label& bar = column.children().add<tal::Label>(said::sheet::bar());

    bar.add_class("bar");
    bar.elide = tal::Elide::end;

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
        if (!what.of(table_->current) || !narrowed()) return;

        if (const Rows::Line* one = rows_->at(*table_->current); one != nullptr && (one->kind == Rows::Kind::group || one->kind == Rows::Kind::row)) {
            reshowing_ = true;
            sections_->current = one->section;
            reshowing_ = false;
        }
    }));
    hooks_.add(sections_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        reached(what.row, true);
    }));
    hooks_.add(sections_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(sections_->current) && !reshowing_) reached(*sections_->current, false);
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

// What is in sight, as the line of the filter says it at its right.
std::string PropertiesView::count() const { return *count_->text; }

// The lines of the head, in order: the title, the line after it, the chips (" │ " between them),
// the state.
std::vector<std::string> PropertiesView::head() const {
    std::string chips;

    for (const std::string& one : chips_->texts()) chips += (chips.empty() ? "" : " │ ") + one;

    return {*title_->text, *line_->text, chips, *standing_->text};
}

// The lines of the table, the columns of a row parted by " | ".
std::vector<std::string> PropertiesView::lines() const {
    std::vector<std::string> made;

    for (std::size_t row = 0; row < rows_->rows(); ++row) {
        std::string line = rows_->entry(row, 0).text;

        for (std::size_t column = 1; column < 3; ++column)
            if (const std::string text = rows_->entry(row, column).text; !text.empty()) line += " | " + text;

        made.push_back(std::move(line));
    }

    return made;
}

// Whether a filter or a switch narrows the sheet.
bool PropertiesView::narrowed() const {
    const Sieving& how = properties().sieving();

    return !properties().filter().empty() || how.editable || how.changed || how.filled;
}

// Shows the card anew: the head (the poster when it changed), the field (when the card's filter
// is another), the switches lit as the card's are, what is in sight, the sections and the rows; the
// cursor stays on the row it stood on when that is still in sight, else where it stood (on the
// first row of a group rather than on its title), and the list marks the section of that row. The
// section shown stays while the sheet has it.
void PropertiesView::reshown() {
    reshowing_ = true;

    const PropertiesCard& card = properties();
    const PropertySheet& sheet = card.sheet();
    const SievedSheet sifted = card.sifted();
    const Sieving& how = card.sieving();
    const bool narrow = narrowed();
    const std::size_t at = *table_->current;
    const Rows::Line* before = rows_->at(at);
    const std::string key = before != nullptr && before->kind == Rows::Kind::row ? before->row.row.key : std::string{};

    if (section_ >= sheet.sections.size()) section_ = 0;

    title_->text = card.reading() && sheet.head.title.empty() ? said::sheet::reading() : sheet.head.title;
    line_->text = sheet.head.line;
    chips_->set(sheet.head.chips);
    standing_shown(sheet.head.standing);

    if (*field_->text != card.filter().text()) field_->text = card.filter().text();

    const std::array<bool, 4> on{how.editable, how.changed, how.filled, card.pinned()};

    for (std::size_t which = 0; which < switches_.size(); ++which) {
        if (on[which]) switches_[which]->add_class("on");
        else switches_[which]->drop_class("on");
    }

    if (narrow) {
        count_->text = said::sheet::shown(std::to_string(sifted.shown), std::to_string(sifted.total));
    } else if (section_ < sifted.sections.size()) {
        const SievedSection& one = sifted.sections[section_];

        count_->text = said::sheet::section(one.name) + " · " + said::sheet::parameters(one.total, std::to_string(one.total));
    } else {
        count_->text = std::string{};
    }

    parts_->set(sifted, narrow);
    rows_->set(sifted, narrow, section_);

    if (rows_->rows() != 0) {
        const std::optional<std::size_t> kept = key.empty() ? std::nullopt : rows_->row_of(key);
        std::size_t row = kept.value_or(std::min(at, rows_->rows() - 1));
        const Rows::Line* now = rows_->at(row);

        if (now->kind == Rows::Kind::group && rows_->at(row + 1) != nullptr && rows_->at(row + 1)->kind == Rows::Kind::row) ++row;

        table_->current = row;
    }

    const Rows::Line* now = rows_->at(*table_->current);

    if (!narrow) sections_->current = section_;
    else if (now != nullptr && (now->kind == Rows::Kind::group || now->kind == Rows::Kind::row)) sections_->current = now->section;

    reshowing_ = false;

    if (card.pictured() == pictured_) return;

    pictured_ = card.pictured();

    if (card.poster_picture().empty()) poster_->clear();
    else poster_->hold(card.poster_picture());
}

// The state under the chips: `said`, each ✓ in it in the part "ok"; with nothing to say, no line at
// all (kept in `standing_kept_` meanwhile).
void PropertiesView::standing_shown(const std::string& said) {
    standing_->text = said;
    standing_->marks = signed_marks(said, "✓", "ok");

    const bool in = standing_kept_ == nullptr;

    if (said.empty() == !in) return;

    if (said.empty()) standing_kept_ = head_->children().remove(*standing_);
    else (void)head_->children().add(std::exchange(standing_kept_, nullptr));
}

// Turns the switch `which` (in the order of `switch_texts`).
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

// The next section (`forward`) or the one before: shown in place of the one shown, the cursor at
// its top; while the sheet is narrowed, the cursor goes to the first line of the next section in
// sight.
void PropertiesView::stepped(bool forward) {
    const std::size_t count = parts_->rows();

    if (count == 0) return;

    if (!narrowed()) {
        section_ = forward ? (section_ + 1) % count : (section_ + count - 1) % count;
        table_->current = 0;
        reshown();

        return;
    }

    const Rows::Line* now = rows_->at(*table_->current);
    const std::size_t from = now != nullptr && now->kind != Rows::Kind::nothing && now->kind != Rows::Kind::folded ? now->section : 0;

    for (std::size_t step = 1; step < count; ++step) {
        const std::size_t section = forward ? (from + step) % count : (from + count - step) % count;

        if (const std::optional<std::size_t> row = rows_->first_of(section)) {
            table_->current = *row;

            return;
        }
    }
}

// The section `section` shown, the cursor at its top (while the sheet is narrowed, the cursor at
// its first line, when it has any in sight); the focus goes to the rows when `focusing`.
void PropertiesView::reached(std::size_t section, bool focusing) {
    if (!narrowed()) {
        if (section != section_) {
            section_ = section;
            table_->current = 0;
            reshown();
        }
    } else if (const std::optional<std::size_t> row = rows_->first_of(section)) {
        table_->current = *row;
    }

    if (focusing) table_->focus();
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
