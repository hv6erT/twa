#include "comiccard.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <utility>

#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "comics.hpp"
#include "comicfiles.hpp"
#include "countrynames.hpp"
#include "evidence.hpp"
#include "exchanging.hpp"
#include "folder.hpp"
#include "item.hpp"
#include "options.hpp"
#include "said.hpp"

// The card of a comic of a library, or of the folder of a series of them: its cover (the first
// page), what its file says and what the sources know, and of a series what it misses.

namespace twa {

namespace {

// How many series of the sources are listed at most, and how many missing volumes.
constexpr std::size_t most_editions = 9;
constexpr std::size_t most_missing = 20;

// The share of certainty a series of the sources is listed from.
constexpr double least_share = 0.01;

// What the standing `one` of a comic means.
std::string standing_word(Standing one) {
    switch (one) {
        case Standing::placed: return said::item::placed();
        case Standing::moving: return said::item::moving();
        case Standing::deciding: return said::item::deciding();
        case Standing::waiting:
        case Standing::unknown: break;
    }

    return said::item::unknown();
}

// The series `one` in a line, its `share` of certainty after it: "Naruto · Masashi Kishimoto · 1999
// · AniList · 97%".
std::string series_line(const ComicEdition& one, double share) {
    std::string made = one.title;
    const auto add = [&made](const std::string& text) {
        if (!text.empty()) made += " · " + text;
    };

    add(people_joined(!one.people.writers.empty() ? one.people.writers : !one.people.artists.empty() ? one.people.artists : one.people.authors));
    add(!one.publisher.empty() ? one.publisher : one.country.empty() ? std::string{} : country_named(one.country));
    add(one.began ? std::to_string(*one.began) : std::string{});
    add(source_named(one.source));

    return made + " · " + std::to_string(std::lround(share * 100.0)) + "%";
}

// `text` with spaces after it up to `wide` columns.
std::string padded_to(std::string text, int wide) {
    const int much = wide - tal::text::width(text);

    return much > 0 ? text + std::string(static_cast<std::size_t>(much), ' ') : text;
}

}

// A card of a comic on `files`, asking `sources` (those of comics); it shows nothing until it
// follows a folder card.
ComicCard::ComicCard(tal::Port<tal::fs::Files> files, std::vector<std::shared_ptr<Source>> sources) : files_(std::move(files)) { consult(std::move(sources)); }

// Stops the look-ups before the rest goes.
ComicCard::~ComicCard() { looks_.cancel(); }

// A card of a comic out of its record in a layout: its id and the card it follows.
std::shared_ptr<ComicCard> ComicCard::restored(tal::Port<tal::fs::Files> files, const tal::json::Value& record) {
    auto made = std::make_shared<ComicCard>(std::move(files));

    made->take_id(record);
    made->take_followed(record);

    return made;
}

// The sign of the comic in the strip of its pane.
std::string ComicCard::sign() const { return "≡"; }

// "Comic" with the arrow to the pane followed; else "Comic: " and what it is.
std::string ComicCard::title() const {
    if (!source_id().empty() || stage_ != Stage::ready) return arrowed(said::comics::card());

    return said::comics::card() + ": " + comics_titled(there_.known);
}

// The card as the layout keeps it: its kind and id and the card followed.
tal::json::Value ComicCard::saved() const {
    tal::json::Value made = recorded();

    put_followed(made);

    return made;
}

// A view of the card for a pane.
std::shared_ptr<View> ComicCard::viewed() { return std::make_shared<ComicView>(std::static_pointer_cast<ComicCard>(shared_from_this())); }

// Asks `sources` from now on, in their order; the comic shown is asked again.
void ComicCard::consult(std::vector<std::shared_ptr<Source>> sources) {
    const bool same = sources == sources_;

    sources_ = std::move(sources);

    if (same) return;

    inquiry_.reset();

    if (stage_ == Stage::ready) looks_.run(ask_sources(generation_));
}

// The card of a comic fits a folder of a library of comics.
bool ComicCard::fitting(const FolderCard& source) const { return source.comics(); }

// The series of the sources the comic is most likely of; null when none is likely.
const ComicEdition* ComicCard::best() const { return judged_.verdict == Verdict::none || judged_.best >= heard_.editions.size() ? nullptr : &heard_.editions[judged_.best]; }

// Whether the card shows one comic, not the folder of a series.
bool ComicCard::single() const { return stage_ == Stage::ready && there_.known.comics && there_.known.now == there_.known.comics->all.front().from; }

// Whether a description can be written into the comic shown, or into it once it is a CBZ.
bool ComicCard::writable() const { return single() && !there_.known.comics->all.front().sealed && !there_.known.comics->all.front().broken; }

// What the file of the comic shown says of it, as it was read.
ComicTold ComicCard::told() const { return there_.told.value_or(ComicTold{}); }

// The volume the likeliest series has for the comic shown; null when it has none.
const ComicVolume* ComicCard::volume() const {
    const ComicEdition* one = best();

    return one != nullptr && single() ? volume_of(*one, named_) : nullptr;
}

// What the file of the comic shown is to say once it is written: what it is named, what the person
// typed, and what the file does not say as the series it is certainly of does (`comic_described`).
ComicTold ComicCard::described() const {
    const std::vector<const ComicEdition*> known = judged_.verdict == Verdict::certain ? same_series(heard_.editions, judged_, judged_.best) : std::vector<const ComicEdition*>{};
    ComicTold made = comic_described(named_, told(), library_.server, known, false);

    for (const auto& [field, text] : typed_) {
        switch (field) {
            case ComicField::title: made.title = text; break;
            case ComicField::writer: made.writer = text; break;
            case ComicField::artist: made.artist = text; break;
            case ComicField::translator: made.translator = text; break;
            case ComicField::publisher: made.publisher = text; break;
            case ComicField::language: made.language = text; break;
            case ComicField::reading: made.reading = text; break;
            case ComicField::year: made.year = text.empty() ? std::nullopt : std::optional<int>{std::stoi(text)}; break;
            case ComicField::series:
            case ComicField::number:
            case ComicField::volume:
            case ComicField::format: break;
        }
    }

    return made;
}

// Takes `text`, typed for the field `field` of the comic shown, until it is written: the number as
// it is typed everywhere ("3", "#12", "SP1"); false, nothing taken, for a series left empty, a
// number that is none and a year that is no year.
bool ComicCard::type(ComicField field, std::string text) {
    text = tal::text::trimmed(text);

    if (!writable() || writing_ != Writing::none) return false;

    if (field == ComicField::series) {
        if (text.empty()) return false;

        named_.series = std::move(text);
    } else if (field == ComicField::number) {
        if (!take_number(named_, text)) return false;
    } else {
        const bool year = text.size() == 4 && std::all_of(text.begin(), text.end(), [](char one) { return one >= '0' && one <= '9'; });

        if (field == ComicField::year && !text.empty() && !year) return false;

        if (field == ComicField::title) named_.title = text;

        typed_[field] = std::move(text);
    }

    trouble_.clear();
    tell_restated();

    return true;
}

// Writes what the comics shown are to say (`gather`): one CBZ at once, an archive of another kind,
// which is to be a CBZ first, and the files of a series once the person says so (`answer`).
void ComicCard::write() {
    if (stage_ != Stage::ready || !entry_ || writing_ != Writing::none || (single() && !writable())) return;

    writing_ = Writing::gathering;
    trouble_.clear();
    tell_restated();
    writes_.run(gather(generation_));
}

// The answer to what `write` asked: the steps gathered told to be done when `going`, else let go.
void ComicCard::answer(bool going) {
    if (writing_ != Writing::asking) return;

    if (going) {
        ask_written();

        return;
    }

    steps_.clear();
    writing_ = Writing::none;
    tell_restated();
}

// Tells the steps gathered to be done (`TaggingAsked`).
void ComicCard::ask_written() {
    writing_ = Writing::going;
    tell_restated();

    TaggingAsked asked{*this, std::exchange(steps_, {})};

    tell(asked);
    outcomes_.run(take_tagged(asked.outcome));
}

// Gathers the steps that make the comics shown say what they are to say, each written anew in its
// place (`bind_comic`): of a series every file is read for what it says; one that is no CBZ becomes
// one alone, or in a library that turns them into those. Then they are told to be done, or asked
// about first.
tal::Task<void> ComicCard::gather(std::uint64_t generation) {
    const tal::Port<tal::Clock> clock;
    const bool one = single();
    const std::vector<const ComicEdition*> known = judged_.verdict == Verdict::certain ? same_series(heard_.editions, judged_, judged_.best) : std::vector<const ComicEdition*>{};
    std::vector<ShelvedVolume> all;
    std::set<std::string> taken;
    std::vector<Operation::Trace> made;
    bool turned = false;

    if (one) {
        all = there_.known.comics->all;
    } else {
        try {
            const int now = this_year(clock);
            std::vector<tal::fs::Entry> read;
            std::vector<std::string> above;
            ComicsFound found = co_await comics_read(files_, *entry_, std::move(above), now, read);
            const Recognized read_so = co_await comics_recognized(files_, root_, *entry_, std::move(found), std::make_shared<SeriesFolders>(), library_.convert, now);

            if (read_so.comics) all = read_so.comics->all;
        } catch (const tal::Trouble&) {
        }
    }

    if (generation != generation_) co_return;

    for (const ShelvedVolume& volume : all) {
        const bool cbz = volume.format == "CBZ";

        if (volume.sealed || volume.broken || volume.scans || (!cbz && !one && !volume.cbz)) continue;

        const ComicTold said = volume.told.value_or(ComicTold{});
        ComicBinding binding;

        binding.says = comic_changes(said, one ? described() : comic_described(volume.comic, said, library_.server, known, false));

        if (cbz && binding.says.empty()) continue;

        const tal::Path from = joined_under(root_, volume.from);
        tal::Path to = from;

        for (int number = 1; to.same(from) && !cbz; ++number) {
            const tal::Path free = from.parent() / (std::string{from.stem()} + (number > 1 ? " (" + std::to_string(number) + ")" : std::string{}) + ".cbz");
            const bool there = co_await stands(files_, free);

            if (!there && taken.insert(free.text()).second) to = free;
        }

        turned = turned || !cbz;
        binding.kept = free_aside(root_, from.name(), clock, taken);

        if (cbz) binding.fresh = free_aside(root_, "rewritten-" + std::string{from.name()}, clock, taken);

        Operation::Trace step{Operation::Deed::bound, from, to, binding.kept, {}, {}};

        step.after.comic = std::move(binding);
        made.push_back(std::move(step));
    }

    if (generation != generation_) co_return;

    steps_ = std::move(made);

    if (steps_.empty()) {
        writing_ = Writing::none;
        trouble_ = said::comics::described_already();
        tell_restated();
    } else if (one && !turned) {
        ask_written();
    } else {
        writing_ = Writing::asking;
        tell_restated();
    }
}

// Waits for the outcome of what was asked to be written, whatever the card shows meanwhile: written
// or not, the comics shown are read anew, one that became a CBZ under its new name; not even begun,
// what was typed stays. The card says why it was not.
tal::Task<void> ComicCard::take_tagged(tal::Pending<TaggingOutcome> outcome) {
    tal::Task<TaggingOutcome> answered = outcome.task();
    const TaggingOutcome got = co_await std::move(answered);

    writing_ = Writing::none;

    if (entry_ && got.begun) show(entry_);

    trouble_ = got.trouble;
    tell_restated();
}

// Reads the comics shown again, as the disk has them now; those being written are read once that
// ends (`take_tagged`).
void ComicCard::relook() {
    if (entry_ && writing_ != Writing::going) show(entry_);
}

// Whether `file` is of the entry shown.
bool ComicCard::showing(const tal::Path& file) const { return entry_ && (file.same(entry_->where) || file.within(entry_->where)); }

// Shows the comic of `entry`: read in the background (`read`); nothing for no entry.
void ComicCard::show(std::optional<tal::fs::Entry> entry) {
    ++generation_;
    looks_.cancel();
    writes_.cancel();
    entry_ = entry;
    named_ = Comic{};
    typed_.clear();
    steps_.clear();
    trouble_.clear();

    if (writing_ != Writing::going) writing_ = Writing::none;

    there_ = ComicThere{};
    heard_ = ComicsHeard{};
    judged_ = ComicsJudged{};
    asking_ = false;
    cover_.clear();
    ++pictured_;
    stage_ = entry ? Stage::reading : Stage::none;
    tell_restated();
    tell_retitled();

    if (entry) looks_.run(read(std::move(*entry), generation_));
}

// Tells the views to show the card anew.
void ComicCard::tell_restated() {
    Restated made;

    tell(made);
}

// The comic of `entry` read, a file or the folder of a series of a library of comics
// (`comic_there`); nothing for anything else. Then its cover, the first page of its first file, and
// what the sources know (`ask_sources`). Nothing once another entry is shown (`generation`).
tal::Task<void> ComicCard::read(tal::fs::Entry entry, std::uint64_t generation) {
    const bool folder = entry.type == tal::fs::Type::folder || (entry.type == tal::fs::Type::link && entry.reach == tal::fs::Type::folder);
    std::optional<std::pair<tal::Path, Shelf>> shelf;
    std::optional<ComicThere> there;

    if (folder || comic(entry.where.name())) {
        try {
            const tal::Path place = folder ? entry.where : entry.where.parent();

            shelf = co_await shelf_of(files_, place);

            if (shelf && shelf->second.found == Found::library && shelf->second.library.holding == Holding::comics) there = co_await comic_there(files_, shelf->first, entry, shelf->second.library.convert, this_year(tal::Port<tal::Clock>{}));
        } catch (const tal::Trouble&) {
        }
    }

    if (generation != generation_) co_return;

    if (!there || there->known.albums > 0) {
        stage_ = Stage::none;
        tell_restated();

        co_return;
    }

    if (inquiry_ != nullptr && !root_.same(shelf->first)) inquiry_.reset();

    root_ = shelf->first;
    library_ = shelf->second.library;
    named_ = there->known.comics->all.front().comic;
    there_ = std::move(*there);
    stage_ = Stage::ready;
    tell_restated();
    tell_retitled();

    tal::Bytes cover = co_await comic_cover(files_, there_.first);

    if (generation != generation_) co_return;

    cover_ = std::move(cover);
    ++pictured_;
    tell_restated();
    co_await ask_sources(generation);
}

// What the sources know of the series, weighed by what the disk says of it (`comics_judged`).
// Nothing without sources or a name, nor once another comic is shown.
tal::Task<void> ComicCard::ask_sources(std::uint64_t generation) {
    if (inquiry_ == nullptr && !sources_.empty()) inquiry_ = std::make_shared<Inquiry>(files_, root_, sources_);

    const std::shared_ptr<Inquiry> asking = inquiry_;
    const ComicClues clues = comic_clues(there_.known);

    if (asking == nullptr || clues.series.empty()) co_return;

    asking_ = true;
    tell_restated();

    ComicsHeard heard;

    try {
        heard = co_await asking->comics(clues.series);
        co_await asking->keep();
    } catch (const tal::Trouble&) {
    }

    if (generation != generation_) co_return;

    asking_ = false;
    heard_ = std::move(heard);
    judged_ = comics_judged(clues, heard_.editions);
    tell_restated();
}

// The lines of the card, given whole.
class ComicView::Lines : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override { return column == 0 ? rows_.at(row) : tal::Entry{}; }

    // Holds `made` in place of the lines there were, `fields` the fields some of them are of.
    void set(std::vector<tal::Entry> made, std::map<std::size_t, ComicField> fields) {
        rows_ = std::move(made);
        fields_ = std::move(fields);
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

    // The text of the line `row`.
    [[nodiscard]] const std::string& text(std::size_t row) const { return rows_.at(row).text; }

    // The field the line `row` is of, that can be typed; none for the others.
    [[nodiscard]] std::optional<ComicField> field(std::size_t row) const {
        const auto found = fields_.find(row);

        return found != fields_.end() ? std::optional<ComicField>{found->second} : std::nullopt;
    }

private:
    std::vector<tal::Entry> rows_;
    std::map<std::size_t, ComicField> fields_;
};

// The lines of the card as a table, one of them typed in from the column `from` on, past the name
// of its field.
class ComicView::Sheet : public tal::Table {
public:
    using Table::Table;

    int from = 0;

protected:
    [[nodiscard]] tal::Area cell(std::size_t row, std::size_t column, int wide) const override {
        tal::Area made = Table::cell(row, column, wide);
        const int past = std::min(from, made.size.wide);

        made.at.x += past;
        made.size.wide -= past;

        return made;
    }
};

// The view of the card, laid out and dressed as that of an album (the class "album"): the cover,
// beside it the title with the year, the chips of what the comic is, how it stands and what the
// sources say; under them the lines, then what can be done and the buttons that do it. Enter on a
// field with a pencil types it, on the direction it is read in turns it; Ctrl+S writes what the
// file is to say.
ComicView::ComicView(std::shared_ptr<ComicCard> card) : View(card), lines_(std::make_shared<Lines>()) {
    add_class("album");

    tal::Column& column = children().add<tal::Column>();
    tal::Row& head = column.children().add<tal::Row>(1);

    picture_ = &head.children().add<HeadPicture>();
    picture_->vacant = Cover::poster;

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
    sheet_ = &column.children().add<Sheet>(lines_, std::vector<tal::Heading>{{std::string{}, tal::Share{1, 30}, tal::Edge::start}});
    sheet_->heading = false;
    sheet_->set_share(tal::Share{1, 0});
    hint_ = &column.children().add<tal::Label>();
    hint_->add_class("hint");
    hint_->wrap = true;
    answers_ = &column.children().add<tal::Row>(2);
    save_ = std::make_shared<tal::Action>(said::comics::write());
    leave_ = std::make_shared<tal::Action>(said::comics::leave());

    hooks_.add(save_->on<tal::Run>([this](tal::Run&) {
        if (comic_card().writing() == ComicCard::Writing::asking) comic_card().answer(true);
        else comic_card().write();
    }));
    hooks_.add(leave_->on<tal::Run>([this](tal::Run&) { comic_card().answer(false); }));
    hooks_.add(on<tal::Arranged>([this](tal::Arranged&) { retired_.clear(); }));
    hooks_.add(sheet_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const bool saving = what.key == *tal::Key::from_string("Ctrl+S");
        const bool leaving = what.key == tal::Key{tal::Code::escape} && comic_card().writing() == ComicCard::Writing::asking;

        if (!saving && !leaving) return;

        what.take();

        if (leaving) comic_card().answer(false);
        else if (sheet_->edited()) return;
        else save_->run();
    }));
    hooks_.add(sheet_->on<tal::Picked>([this](tal::Picked&) { edit_line(); }));
    hooks_.add(sheet_->on<tal::Entered>([this](tal::Entered& what) {
        what.take();
        take_entered(what.text);
    }));
    hooks_.add(sheet_->on<tal::Abandoned>([this](tal::Abandoned& what) {
        what.take();
        editing_.reset();
        show();
    }));
    hooks_.add(card->on<Restated>([this](Restated&) {
        if (!editing_) show();
    }));
    show();
}

// The focus goes to the lines.
void ComicView::focus_in() { sheet_->focus(); }

// The table of the lines.
tal::Table& ComicView::sheet() const { return *sheet_; }

// The card shown.
ComicCard& ComicView::comic_card() const { return static_cast<ComicCard&>(card()); }

// The texts of the lines, in order.
std::vector<std::string> ComicView::lines() const {
    std::vector<std::string> made;

    for (std::size_t at = 0; at < lines_->rows(); ++at) made.push_back(lines_->text(at));

    return made;
}

// The field of the line under the cursor typed in its place, when it has a pencil; the direction it
// is read in turned at once.
void ComicView::edit_line() {
    ComicCard& card = comic_card();
    const std::size_t row = *sheet_->current;
    const std::optional<ComicField> field = lines_->field(row);

    if (!field || card.writing() != ComicCard::Writing::none) return;

    const ComicTold as = card.described();

    if (*field == ComicField::reading) {
        const std::string next = as.reading.empty() || as.reading == "Unknown" ? "YesAndRightToLeft" : as.reading == "YesAndRightToLeft" ? "No" : "";

        (void)card.type(*field, next);

        return;
    }

    std::string text = *field == ComicField::number ? number_said(card.named()) : *field == ComicField::series ? card.named().series : told_in(as, *field);
    const std::size_t end = text.size();

    const std::string pencil{" ✎"};
    const std::string& line = lines_->text(row);
    const std::size_t named = line.find(pencil);
    const std::size_t value = named == std::string::npos ? 0 : line.find_first_not_of(' ', named + pencil.size());

    editing_ = field;
    sheet_->from = tal::text::width(std::string_view{line}.substr(0, value));
    sheet_->edit(row, 0, std::move(text), end, comic_field_said(*field));
    show_answers();
}

// What was typed in the line edited taken by the card (`ComicCard::type`); what it does not take
// stays to be put right.
void ComicView::take_entered(const std::string& text) {
    if (!editing_) return;

    if (!comic_card().type(*editing_, text)) {
        hint_->text = said::comics::untaken(comic_field_said(*editing_));

        return;
    }

    editing_.reset();
    sheet_->unedit();
    show();
}

// Under the lines: how the field edited is taken; what is being written, asked about or went wrong;
// or that Ctrl+S writes, with its button, where something is to be written.
void ComicView::show_answers() {
    const ComicCard& card = comic_card();
    const bool ready = card.stage() == ComicCard::Stage::ready;
    const std::size_t changes = card.writable() ? comic_changes(card.told(), card.described()).size() : 0;
    const bool turning = ready && card.single() && card.there().known.comics->all.front().format != "CBZ";
    const bool offered = ready && card.writing() == ComicCard::Writing::none && (card.single() ? card.writable() && (changes > 0 || turning) : true);
    std::string hint;

    while (!answers_->children().empty()) retired_.push_back(answers_->children().remove(*answers_->children().begin()));

    if (editing_) hint = said::comics::typing(comic_field_said(*editing_));
    else if (card.writing() == ComicCard::Writing::gathering) hint = said::books::gathering();
    else if (card.writing() == ComicCard::Writing::going) hint = said::comics::writing();
    else if (card.writing() == ComicCard::Writing::asking) hint = turning ? said::comics::ask_turn(card.there().known.format) : said::comics::ask_series(card.gathered(), std::to_string(card.gathered()));
    else if (!card.trouble().empty()) hint = card.trouble();
    else if (ready && card.single() && !card.writable()) hint = said::comics::unwritten();
    else if (offered) hint = card.single() ? said::comics::keys_card() : said::comics::keys_series();

    if (card.writing() == ComicCard::Writing::asking) {
        save_->set_text(turning ? said::comics::turn_and_write() : said::comics::write());
        (void)answers_->children().add<tal::Button>(leave_);
        (void)answers_->children().add<tal::Button>(save_);
    } else if (offered && !editing_) {
        save_->set_text(said::comics::write());
        (void)answers_->children().add<tal::Button>(save_);
    }

    hint_->text = hint;
}

// Shows the head, the lines and the cover as the card stands. Of one comic the lines tell each
// field as its file says it, as it is to say it once written, and how the source likeliest knows it
// where that is another thing; of a
// series who made it, its volumes, those it misses with their titles and up to which one the source
// knows it. Then the series the sources offer, with the pages of theirs, and where the file goes
// when it is out of its place.
void ComicView::show() {
    const ComicCard& card = comic_card();
    std::vector<tal::Entry> made;
    std::vector<SheetChip> chips;
    std::string title;
    std::string year;
    std::string standing;
    std::map<std::size_t, ComicField> fielded;
    const auto line = [&made](std::string text, std::string part = {}) { made.push_back(tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}); };

    if (card.stage() == ComicCard::Stage::none) {
        standing = said::comics::card_none();
    } else if (card.stage() == ComicCard::Stage::reading) {
        standing = said::comics::card_reading();
    } else {
        const ComicThere& there = card.there();
        const Recognized& known = there.known;
        const std::vector<Comic> all = comics_of(known);
        const bool single = card.single();
        const Comic& first = all.front();
        const ComicEdition* best = card.best();
        const ComicVolume* volume = card.volume();
        const ComicPeople people = volume != nullptr && !volume->people.empty() ? volume->people : best != nullptr ? best->people : ComicPeople{};
        const std::string numbers = numbers_said(all);

        title = single && !first.title.empty() ? first.title : first.series;

        if (single && first.year) year = "(" + std::to_string(*first.year) + ")";

        if (!known.format.empty()) chips.push_back(SheetChip{known.format});

        if (single && there.pages.count > 0) chips.push_back(SheetChip{said::comics::pages(there.pages.count, std::to_string(there.pages.count))});
        else if (!single && !known.length.empty()) chips.push_back(SheetChip{known.length});

        if (there.pages.wide > 0) chips.push_back(SheetChip{std::to_string(there.pages.wide) + " × " + std::to_string(there.pages.high)});

        if (known.comics->all.front().broken) chips.push_back(SheetChip{said::comics::broken(), false, true});

        standing = std::string{standing_sign(known.standing)} + " " + standing_word(known.standing);

        if (card.asking()) {
            standing += " · " + said::search::asking_all();
        } else {
            for (const auto& [source, many] : card.heard().answered) standing += " · " + said::search::answered(source_named(source), std::to_string(many));

            for (const std::string& source : card.heard().silent) standing += " · " + said::search::silent(source_named(source));
        }

        line(first.series + (numbers.empty() ? std::string{} : " · " + numbers));

        if (single) {
            struct Field {
                ComicField field;
                std::string theirs;
            };
            const ComicTold told = card.told();
            const ComicTold as = card.writable() ? card.described() : told;
            const std::vector<std::string>& writers = people.writers.empty() ? people.authors : people.writers;
            const std::vector<Field> fields{
                {ComicField::title, volume != nullptr ? volume->title : std::string{}},
                {ComicField::series, best != nullptr ? best->title : std::string{}},
                {ComicField::number, volume != nullptr ? volume->number : std::string{}},
                {ComicField::year, volume != nullptr && volume->year ? std::to_string(*volume->year) : std::string{}},
                {ComicField::writer, people_joined(writers)},
                {ComicField::artist, people_joined(people.artists)},
                {ComicField::translator, people_joined(people.translators)},
                {ComicField::publisher, volume != nullptr && !volume->publisher.empty() ? volume->publisher : best != nullptr ? best->publisher : std::string{}},
                {ComicField::language, best != nullptr ? best->language : std::string{}},
                {ComicField::reading, {}},
            };
            const std::string pencil = card.writable() ? " ✎" : "";
            int wide = 0;

            for (const Field& one : fields) wide = std::max(wide, tal::text::width(comic_field_said(one.field) + pencil));

            // The number stands in the volume where the server wants it there.
            const auto valued = [](const ComicTold& from, ComicField field) { return field == ComicField::number && from.number.empty() ? from.volume : field_value_said(field, told_in(from, field)); };

            line("── " + (card.writable() ? said::comics::now_and_then() : said::comics::in_file()) + " ──", "group");

            if (!there.told) line("  " + said::comics::no_info(), "hint");

            for (const Field& one : fields) {
                const std::string mine = valued(told, one.field);
                const std::string then = valued(as, one.field);
                const bool moved = one.field == ComicField::number && mine == then && told.number != as.number;

                if (!card.writable() && mine.empty() && one.theirs.empty()) continue;

                std::string text = "  " + padded_to(comic_field_said(one.field) + pencil, wide + 2) + (mine.empty() ? "—" : mine);

                if (moved) text += "  → " + (as.number.empty() ? said::comics::as_volume(then) : said::comics::as_number(then));
                else if (then != mine) text += "  → " + (then.empty() ? "—" : then);

                if (!one.theirs.empty() && one.theirs != then) text += "  · " + said::comics::at_source(one.theirs);

                line(std::move(text));

                if (card.writable()) fielded.emplace(made.size() - 1, one.field);
            }
        } else {
            const ComicGaps gaps = comic_gaps(all);

            for (const auto& [word, names] : {std::pair{said::comics::writer_row(), &people.writers}, std::pair{said::comics::artist_row(), &people.artists}, std::pair{said::comics::authors_row(), &people.authors}})
                if (!names->empty()) line(word + ": " + people_joined(*names));

            if (const std::optional<int> last = best != nullptr ? last_volume(*best) : std::nullopt) line(said::comics::known_up_to(std::to_string(*last)), "hint");

            for (const std::string& one : unevenness_said(ComicGaps{{}, {}, gaps.repeated})) line(one, "hint");

            if (!gaps.volumes.empty() || !gaps.issues.empty()) line("── " + said::comics::missing_group() + " ──", "group");

            std::size_t listed = 0;

            for (const ComicForm form : {ComicForm::volume, ComicForm::issue})
                for (const auto& [from, to] : form == ComicForm::volume ? gaps.volumes : gaps.issues)
                    for (int number = from; number <= to && listed <= most_missing; ++number) {
                        if (listed++ == most_missing) {
                            line("  …", "hint");

                            break;
                        }

                        Comic wanted;

                        wanted.form = form;
                        wanted.number = std::to_string(number);

                        const ComicVolume* its = best != nullptr ? volume_of(*best, wanted) : nullptr;

                        line("  " + number_said(wanted) + (its == nullptr || its->title.empty() ? std::string{} : " · " + its->title));
                    }
        }

        std::vector<std::size_t> order;

        // Those that round to nothing are of other series.
        for (std::size_t at = 0; at < card.heard().editions.size(); ++at)
            if (card.judged().certainties[at] >= least_share) order.push_back(at);

        if (!order.empty()) {
            std::stable_sort(order.begin(), order.end(), [&card](std::size_t one, std::size_t other) { return card.judged().certainties[one] > card.judged().certainties[other]; });
            line("── " + said::search::releases() + " ──", "group");

            for (std::size_t at = 0; at < order.size() && at < most_editions; ++at) {
                const ComicEdition& one = card.heard().editions[order[at]];

                line("  " + series_line(one, card.judged().certainties[order[at]]));

                if (!one.address.empty()) line("    " + one.address, "hint");
            }
        }

        if (single && known.standing == Standing::moving) {
            line(said::album::files_group(), "group");

            for (const auto& [from, to] : known.inside)
                if (from != to) line("  " + said::album::file(to, from));
        }
    }

    title_->text = title;
    year_->text = year;
    chips_->set(chips);
    standing_->text = standing;
    lines_->set(std::move(made), std::move(fielded));
    show_answers();
    picture_->set_loading(card.stage() == ComicCard::Stage::reading);

    if (card.pictured() != pictured_) {
        pictured_ = card.pictured();

        if (card.cover().empty()) picture_->clear();
        else picture_->hold(card.cover());
    }
}

}
