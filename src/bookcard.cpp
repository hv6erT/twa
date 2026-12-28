#include "bookcard.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <set>
#include <utility>

#include "tal/layout.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "evidence.hpp"
#include "item.hpp"
#include "options.hpp"
#include "said.hpp"

// The card of a book of a library: what the disk says of it, its cover, its editions at the
// sources, its parts or its formats, how its files lie, and what their tags say otherwise than it
// is named, which it writes on demand.

namespace twa {

namespace {

// The largest cover read for the picture of the card.
constexpr std::size_t cover_bytes = std::size_t{8} << 20;

// How many editions are listed at most.
constexpr std::size_t most_editions = 9;

// `length` as "m:ss", or "h:mm:ss" from an hour on, the seconds rounded.
std::string clocked(std::optional<std::chrono::milliseconds> length) {
    if (!length) return {};

    const long long all = (length->count() + 500) / 1000;
    char made[32];

    if (all >= 3600) (void)std::snprintf(made, sizeof made, "%lld:%02lld:%02lld", all / 3600, all / 60 % 60, all % 60);
    else (void)std::snprintf(made, sizeof made, "%lld:%02lld", all / 60, all % 60);

    return made;
}

// The number of the part `one` two digits wide, its disc before it when `discs` ("2-01"); blank
// without a number.
std::string numbered(const Track& one, bool discs) {
    if (!one.number) return "  ";

    char made[32];

    if (discs) (void)std::snprintf(made, sizeof made, "%d-%02d", one.disc.value_or(1), *one.number);
    else (void)std::snprintf(made, sizeof made, "%02d", *one.number);

    return made;
}

// What the standing `one` of a book means.
std::string standing_word(Standing one) {
    switch (one) {
        case Standing::placed: return said::item::placed();
        case Standing::moving: return said::item::moving();
        case Standing::deciding: return said::item::deciding();
        default: return said::item::unknown();
    }
}

// The edition `one` in a line, its `share` of certainty after it: "Potop · czyta Anna Nowak · 41:12
// · 2008 · Biblioteka Narodowa · 97%"; its author where he is not `author`, that of the book.
std::string edition_said(const BookEdition& one, double share, const std::string& author) {
    std::string made = one.title;
    std::string readers;
    const auto add = [&made](const std::string& text) {
        if (!text.empty()) made += " · " + text;
    };

    for (const std::string& reader : one.readers) readers += (readers.empty() ? "" : ", ") + reader;

    if (author_key(one.author) != author_key(author)) add(one.author);

    add(readers.empty() ? one.publisher : said::books::read_by(readers));
    add(one.length ? clock_of(*one.length) : std::string{});

    if (const std::optional<int> year = one.year ? one.year : one.first_year) add(std::to_string(*year));

    add(source_named(one.source));

    return made + " · " + std::to_string(std::lround(share * 100.0)) + "%";
}

}

// A card of a book on `files`, asking `sources` (those of books); it shows nothing until it follows
// a folder card.
BookCard::BookCard(tal::Port<tal::fs::Files> files, std::vector<std::shared_ptr<Source>> sources) : files_(std::move(files)) { consult(std::move(sources)); }

// Stops the look-ups, and the gathering of the tags to write, before the rest goes.
BookCard::~BookCard() {
    looks_.cancel();
    writes_.cancel();
}

// A card of a book out of its record in a layout: its id and the card it follows.
std::shared_ptr<BookCard> BookCard::restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record) {
    auto made = std::make_shared<BookCard>(std::move(files));

    made->take_id(record);
    made->take_followed(record);

    return made;
}

// The sign of the book in the strip of its pane.
std::string BookCard::sign() const { return "≡"; }

// "Book" with the arrow to the pane followed; else "Book: " and its title.
std::string BookCard::title() const {
    if (!source_id().empty() || known_.name.title.empty()) return arrowed(said::books::title());

    return said::books::title() + ": " + known_.name.title;
}

// The card as the layout keeps it: its kind and id and the card followed.
tal::json::Value BookCard::saved() const {
    tal::json::Value made = recorded();

    put_followed(made);

    return made;
}

// A view of the card for a pane.
std::shared_ptr<View> BookCard::viewed() { return std::make_shared<BookView>(std::static_pointer_cast<BookCard>(shared_from_this())); }

// Asks `sources` from now on, in their order; the book shown is asked again.
void BookCard::consult(std::vector<std::shared_ptr<Source>> sources) {
    const bool same = sources == sources_;

    sources_ = std::move(sources);

    if (same) return;

    inquiry_.reset();

    if (stage_ == Stage::ready) looks_.run(ask_sources(generation_));
}

// The card of a book fits a folder of a library of books.
bool BookCard::fitting(const FolderCard& source) const { return source.books(); }

// Shows the book of `entry`: read in the background (`read`); nothing for no entry.
void BookCard::show(std::optional<tal::fs::Entry> entry) {
    ++generation_;
    looks_.cancel();
    entry_ = entry;
    found_ = BookFound{};
    known_ = Recognized{};
    heard_ = BooksHeard{};
    judged_ = BookJudged{};
    asking_ = false;
    changes_ = BookChanges{};
    cover_.clear();
    cover_name_.clear();
    ++pictured_;
    stage_ = entry ? Stage::reading : Stage::none;
    tell_restated();
    tell_retitled();

    if (entry) looks_.run(read(std::move(*entry), generation_));
}

// Tells the views to show the card anew.
void BookCard::tell_restated() {
    Restated made;

    tell(made);
}

// The book of `entry` read, a folder or a file that is one book of a library of books
// (`book_there`); nothing for anything else, a folder of an author among them. Then its cover
// (`read_cover`) and its editions (`ask_sources`). Nothing once another entry is shown
// (`generation`).
tal::Task<void> BookCard::read(tal::fs::Entry entry, std::uint64_t generation) {
    const bool folder = entry.type == tal::fs::Type::folder || (entry.type == tal::fs::Type::link && entry.reach == tal::fs::Type::folder);
    std::optional<std::pair<tal::Path, Shelf>> shelf;
    std::optional<BookThere> there;

    if (folder || spoken(entry.where.name()) || ebook(entry.where.name())) {
        try {
            const tal::Path place = folder ? entry.where : entry.where.parent();

            shelf = co_await shelf_of(files_, place);

            if (shelf && shelf->second.found == Found::library && of_books(shelf->second.library.holding)) there = co_await book_there(files_, shelf->first, shelf->second.library, entry, this_year(tal::Port<tal::Clock>{}));
        } catch (const tal::Trouble&) {
        }
    }

    if (generation != generation_) co_return;

    if (!there) {
        stage_ = Stage::none;
        tell_restated();

        co_return;
    }

    if (inquiry_ != nullptr && !root_.same(shelf->first)) inquiry_.reset();

    root_ = shelf->first;
    library_ = shelf->second.library;
    found_ = std::move(there->found);
    known_ = std::move(there->known);
    changes_ = known_.book && !known_.artist.empty() && !known_.name.title.empty() ? book_changes(known_.book->tags, book_of(known_)) : BookChanges{};
    stage_ = Stage::ready;
    tell_restated();
    tell_retitled();

    co_await read_cover(generation);

    if (generation == generation_) co_await ask_sources(generation);
}

// Writes the tags of the recordings of the book, or the packages of its EPUB files, that say it
// otherwise than it is named (`changes`): gathered in the background (`gather_tags`), then asked of
// the queue. Nothing without such, nor while they are being written.
void BookCard::write() {
    if (stage_ != Stage::ready || writing_ != Writing::none || changes_.files == 0) return;

    std::vector<std::pair<tal::Path, std::string>> inside;

    for (const auto& [from, to] : known_.inside) inside.emplace_back(joined_under(root_, from), to);

    writing_ = Writing::gathering;
    trouble_.clear();
    tell_restated();
    writes_.run(gather_tags(std::move(inside), book_of(known_), root_));
}

// The steps that make the files `inside` of the book of the library at `root` say `as`
// (`book_tagging`), told to be done (`TaggingAsked`).
tal::Task<void> BookCard::gather_tags(std::vector<std::pair<tal::Path, std::string>> inside, Book as, tal::Path root) {
    const tal::Port<tal::Clock> clock;
    std::vector<Operation::Trace> steps = co_await book_tagging(files_, std::move(inside), std::move(as), this_year(clock));
    std::set<std::string> taken;

    keep_packages(steps, root, clock, taken);
    writing_ = Writing::going;
    tell_restated();

    TaggingAsked asked{*this, std::move(steps)};

    tell(asked);
    outcomes_.run(take_tagged(asked.outcome));
}

// Waits for the outcome of the tags asked to be written, whatever the card shows meanwhile: written
// or not, the book shown is read anew; not even begun, the card says why.
tal::Task<void> BookCard::take_tagged(tal::Pending<TaggingOutcome> outcome) {
    tal::Task<TaggingOutcome> answered = outcome.task();
    const TaggingOutcome got = co_await std::move(answered);

    writing_ = Writing::none;
    trouble_ = got.trouble;

    if (entry_ && got.begun) show(entry_);
    else tell_restated();
}

// Reads the book shown again, as the disk has it now; one being written is read once that ends
// (`take_tagged`).
void BookCard::relook() {
    if (entry_ && writing_ == Writing::none) show(entry_);
}

// Whether `file` is of the entry shown.
bool BookCard::showing(const tal::Path& file) const { return entry_ && (file.same(entry_->where) || file.within(entry_->where)); }

// The cover of the book: the picture that lies with it ("cover" first), else the one its first file
// holds (`cover_within`).
tal::Task<void> BookCard::read_cover(std::uint64_t generation) {
    std::optional<tal::Bytes> picture;
    std::string name;
    const tal::fs::Entry* beside = nullptr;

    for (const tal::fs::Entry& one : found_.rest) {
        const std::string ending = tal::text::lowered(one.where.extension());

        if (one.type != tal::fs::Type::file || one.size > cover_bytes || (ending != "jpg" && ending != "jpeg" && ending != "png")) continue;

        if (beside == nullptr || tal::text::lowered(one.where.stem()) == "cover") beside = &one;
    }

    if (beside != nullptr) {
        const tal::Path where = beside->where;

        name = std::string{where.name()};

        try {
            picture = co_await files_->read(where);
        } catch (const tal::Trouble&) {
        }
    } else {
        std::optional<tal::Path> holder;

        if (!found_.parts.empty()) holder = found_.parts.front().where;

        for (const tal::fs::Entry& one : found_.formats)
            if (!holder && tal::text::lowered(one.where.extension()) == "epub") holder = one.where;

        if (holder) picture = co_await cover_within(files_, *holder);
    }

    if (generation != generation_) co_return;

    if (picture && picture->size() <= cover_bytes) cover_ = std::move(*picture);

    cover_name_ = std::move(name);
    ++pictured_;
    tell_restated();
}

// The editions of the book from the sources, weighed by what the disk says of it
// (`editions_judged`). Nothing without sources or a title, nor once another book is shown.
tal::Task<void> BookCard::ask_sources(std::uint64_t generation) {
    if (inquiry_ == nullptr && !sources_.empty()) inquiry_ = std::make_shared<Inquiry>(files_, root_, sources_);

    const std::shared_ptr<Inquiry> asking = inquiry_;

    if (asking == nullptr || known_.name.title.empty()) co_return;

    asking_ = true;
    tell_restated();

    const Book book = book_of(known_);
    const BookAsked asked{library_.holding, book.author, book.title};
    BooksHeard heard;

    try {
        heard = co_await asking->books(asked);
        co_await asking->keep();
    } catch (const tal::Trouble&) {
    }

    if (generation != generation_) co_return;

    asking_ = false;
    heard_ = std::move(heard);
    judged_ = editions_judged(BookClues{library_.holding, book.author, book.title, book.narrator, known_.duration, book.year}, heard_.editions);
    tell_restated();
}

// The lines of the card, given whole.
class BookView::Lines : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override { return column == 0 ? rows_.at(row) : tal::Entry{}; }

    // Holds `made` in place of the lines there were.
    void set(std::vector<tal::Entry> made) {
        rows_ = std::move(made);
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

    // The text of the line `row`.
    [[nodiscard]] const std::string& text(std::size_t row) const { return rows_.at(row).text; }

private:
    std::vector<tal::Entry> rows_;
};

// The view of the card, laid out and dressed as that of an album (the class "album"): the cover,
// beside it the author with the title and the year, the chips of what the book is, how it stands
// and what the sources say; under them the lines (its series and narrator, its editions, what its
// tags are to say otherwise, its parts or its formats, its files where the layout wants them, its
// cover), then, when its tags are to say something otherwise, how they are written and the button
// that writes them, as Ctrl+S does.
BookView::BookView(std::shared_ptr<BookCard> card) : View(card), lines_(std::make_shared<Lines>()) {
    add_class("album");

    tal::Column& column = children().add<tal::Column>();
    tal::Row& head = column.children().add<tal::Row>(1);

    picture_ = &head.children().add<HeadPicture>();

    tal::Column& told = head.children().add<tal::Column>();

    told.set_share(tal::Share{1, 10});

    tal::Row& named = told.children().add<tal::Row>(1);

    title_ = &named.children().add<tal::Label>();
    title_->add_class("title");
    year_ = &named.children().add<tal::Label>();
    year_->add_class("hint");
    year_->elide = tal::Elide::end;
    year_->set_share(tal::Share{1, 0});
    chips_ = &told.children().add<ChipFlow>();
    standing_ = &told.children().add<tal::Label>();
    standing_->add_class("hint");
    standing_->wrap = true;
    sheet_ = &column.children().add<tal::Table>(lines_, std::vector<tal::Heading>{{std::string{}, tal::Share{1, 30}, tal::Edge::start}});
    sheet_->heading = false;
    sheet_->set_share(tal::Share{1, 0});
    hint_ = &column.children().add<tal::Label>();
    hint_->add_class("hint");
    hint_->wrap = true;
    answers_ = &column.children().add<tal::Row>(2);
    save_ = std::make_shared<tal::Action>(said::books::write_tags());

    hooks_.add(save_->on<tal::Run>([this](tal::Run&) { book().write(); }));
    hooks_.add(on<tal::Arranged>([this](tal::Arranged&) { retired_.clear(); }));
    hooks_.add(sheet_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != *tal::Key::from_string("Ctrl+S")) return;

        what.take();
        book().write();
    }));
    hooks_.add(card->on<Restated>([this](Restated&) { show(); }));
    show();
}

// The focus goes to the lines.
void BookView::focus_in() { sheet_->focus(); }

// The card shown.
BookCard& BookView::book() const { return static_cast<BookCard&>(card()); }

// The texts of the lines, in order.
std::vector<std::string> BookView::lines() const {
    std::vector<std::string> made;

    for (std::size_t at = 0; at < lines_->rows(); ++at) made.push_back(lines_->text(at));

    return made;
}

// Shows the head, the lines and the cover as the card stands.
void BookView::show() {
    const BookCard& card = book();
    const bool recorded = card.holding() == Holding::audiobooks;
    std::vector<tal::Entry> made;
    std::vector<SheetChip> chips;
    std::string title;
    std::string year;
    std::string standing;
    const auto line = [&made](std::string text, std::string part = {}) { made.push_back(tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}); };

    if (card.stage() == BookCard::Stage::none) {
        standing = said::books::none();
    } else if (card.stage() == BookCard::Stage::reading) {
        standing = said::books::reading();
    } else {
        const Recognized& known = card.known();
        const BookFound& found = card.found();
        const Book its = book_of(known);

        title = its.author.empty() ? its.title : its.author + " · " + its.title;

        if (its.year) year = "(" + std::to_string(*its.year) + ")";

        if (!known.format.empty()) chips.push_back(SheetChip{known.format});

        if (recorded) chips.push_back(SheetChip{said::intake::parts_chip(found.parts.size(), std::to_string(found.parts.size()))});

        if (!known.length.empty()) chips.push_back(SheetChip{known.length});

        standing = std::string{standing_sign(known.standing)} + " " + standing_word(known.standing);

        if (card.asking()) {
            standing += " · " + said::search::asking_all();
        } else {
            for (const auto& [source, many] : card.heard().answered) standing += " · " + said::search::answered(source_named(source), std::to_string(many));

            for (const std::string& source : card.heard().silent) standing += " · " + said::search::silent(source_named(source));
        }

        if (!its.series.empty()) line(said::books::series_line(its.volume.empty() ? its.series : said::intake::series_said(its.series, its.volume)));

        if (recorded) line(its.narrator.empty() ? said::review::lacks_narrator() : said::books::read_by(its.narrator), its.narrator.empty() ? "hint" : "");

        if (!card.heard().editions.empty()) {
            std::vector<std::size_t> order;

            for (std::size_t at = 0; at < card.heard().editions.size(); ++at) order.push_back(at);

            std::stable_sort(order.begin(), order.end(), [&card](std::size_t one, std::size_t other) { return card.judged().certainties[one] > card.judged().certainties[other]; });
            line("── " + said::search::releases() + " ──", "group");

            for (std::size_t at = 0; at < order.size() && at < most_editions; ++at) line("  " + edition_said(card.heard().editions[order[at]], card.judged().certainties[order[at]], its.author));
        }

        const BookChanges& changes = card.changes();

        if (!changes.fields.empty()) {
            line("── " + (recorded ? said::books::tags_group() : said::books::package_group()) + " ──", "group");

            for (const ChangeSaid& row : changes_said(changes)) line("  " + row.text);
        }

        if (changes.sealed > 0) line("  " + said::books::sealed(changes.sealed, std::to_string(changes.sealed)), "hint");

        if (recorded) {
            const bool discs = std::any_of(found.parts.begin(), found.parts.end(), [](const Track& one) { return one.disc.value_or(1) > 1; });

            line("── " + said::books::parts() + " ──", "group");

            for (const Track& one : found.parts) line(numbered(one, discs) + "  " + (one.title.empty() ? std::string{one.where.stem()} : one.title) + "  " + clocked(one.length));
        } else {
            line("── " + said::books::formats() + " ──", "group");

            for (const tal::fs::Entry& one : found.formats) line("  " + std::string{one.where.name()} + "  " + tal::text::size(one.size));
        }

        line(said::album::files_group(), "group");

        bool moving = false;

        for (const auto& [from, to] : known.inside)
            if (from != to) {
                line("  " + said::album::file(to, from));
                moving = true;
            }

        if (!moving) line("  " + said::album::in_place(), "hint");

        line("  " + (!card.cover_name().empty() ? said::books::cover_there(card.cover_name()) : card.cover().empty() ? said::album::cover_none() : said::album::cover_embedded()), "hint");
    }

    std::string hint;
    const std::size_t files = card.changes().files;

    while (!answers_->children().empty()) retired_.push_back(answers_->children().remove(*answers_->children().begin()));

    if (card.writing() == BookCard::Writing::gathering) hint = said::books::gathering();
    else if (card.writing() == BookCard::Writing::going) hint = said::books::writing();
    else if (!card.trouble().empty()) hint = said::album::failed(card.trouble());
    else if (files > 0) hint = recorded ? said::books::save_tags(files, std::to_string(files)) : said::books::save_package(files, std::to_string(files));

    if (files > 0 && card.writing() == BookCard::Writing::none) {
        save_->set_text(recorded ? said::books::write_tags() : said::books::write_package());
        (void)answers_->children().add<tal::Button>(save_);
    }

    hint_->text = hint;
    title_->text = title;
    year_->text = year;
    chips_->set(chips);
    standing_->text = standing;
    lines_->set(std::move(made));
    picture_->vacant = recorded ? Cover::square : Cover::poster;
    picture_->set_loading(card.stage() == BookCard::Stage::reading);

    if (card.pictured() != pictured_) {
        pictured_ = card.pictured();

        if (card.cover().empty()) picture_->clear();
        else picture_->hold(card.cover());
    }
}

}
