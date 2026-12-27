#include "comiccard.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "tal/layout.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "comics.hpp"
#include "countrynames.hpp"
#include "evidence.hpp"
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

// Shows the comic of `entry`: read in the background (`read`); nothing for no entry.
void ComicCard::show(std::optional<tal::fs::Entry> entry) {
    ++generation_;
    looks_.cancel();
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

            if (shelf && shelf->second.found == Found::library && shelf->second.library.holding == Holding::comics) there = co_await comic_there(files_, shelf->first, entry, this_year(tal::Port<tal::Clock>{}));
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
// beside it the title with the year, the chips of what the comic is, how it stands and what the
// sources say; under them the lines.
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
    sheet_ = &column.children().add<tal::Table>(lines_, std::vector<tal::Heading>{{std::string{}, tal::Share{1, 30}, tal::Edge::start}});
    sheet_->heading = false;
    sheet_->set_share(tal::Share{1, 0});
    hooks_.add(card->on<Restated>([this](Restated&) { show(); }));
    show();
}

// The focus goes to the lines.
void ComicView::focus_in() { sheet_->focus(); }

// The card shown.
ComicCard& ComicView::comic_card() const { return static_cast<ComicCard&>(card()); }

// The texts of the lines, in order.
std::vector<std::string> ComicView::lines() const {
    std::vector<std::string> made;

    for (std::size_t at = 0; at < lines_->rows(); ++at) made.push_back(lines_->text(at));

    return made;
}

// Shows the head, the lines and the cover as the card stands. Of one comic the lines tell each
// field as its file says it and, where the source likeliest knows it otherwise, as that does; of a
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
    const auto line = [&made](std::string text, std::string part = {}) { made.push_back(tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}); };

    if (card.stage() == ComicCard::Stage::none) {
        standing = said::comics::card_none();
    } else if (card.stage() == ComicCard::Stage::reading) {
        standing = said::comics::card_reading();
    } else {
        const ComicThere& there = card.there();
        const Recognized& known = there.known;
        const std::vector<Comic> all = comics_of(known);
        const bool single = there.told.has_value() || known.now == known.comics->all.front().from;
        const Comic& first = all.front();
        const ComicEdition* best = card.best();
        const ComicVolume* volume = best != nullptr && single ? volume_of(*best, first) : nullptr;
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
                std::string word;
                std::string mine;
                std::string theirs;
            };
            const ComicTold told = there.told.value_or(ComicTold{});
            const std::vector<std::string>& writers = people.writers.empty() ? people.authors : people.writers;
            const std::vector<Field> fields{
                {said::comics::title_field(), told.title, volume != nullptr ? volume->title : std::string{}},
                {said::comics::series_field(), told.series, best != nullptr ? best->title : std::string{}},
                {said::comics::number_field(), told.number.empty() ? told.volume : told.number, volume != nullptr ? volume->number : std::string{}},
                {said::comics::writer_row(), told.writer, people_joined(writers)},
                {said::comics::artist_row(), told.artist, people_joined(people.artists)},
                {said::comics::translator_row(), {}, people_joined(people.translators)},
                {said::comics::publisher_row(), told.publisher, volume != nullptr && !volume->publisher.empty() ? volume->publisher : best != nullptr ? best->publisher : std::string{}},
                {said::comics::year_field(), told.year ? std::to_string(*told.year) : std::string{}, volume != nullptr && volume->year ? std::to_string(*volume->year) : std::string{}},
                {said::comics::language_row(), told.language, best != nullptr ? best->language : std::string{}},
            };
            int wide = 0;

            for (const Field& one : fields) wide = std::max(wide, tal::text::width(one.word));

            line("── " + (best != nullptr ? said::comics::both() : said::comics::in_file()) + " ──", "group");

            if (!there.told) line("  " + said::comics::no_info(), "hint");

            for (const Field& one : fields) {
                if (one.mine.empty() && one.theirs.empty()) continue;

                line("  " + padded_to(one.word, wide + 2) + (one.mine.empty() ? "—" : one.mine) + (one.theirs.empty() || one.theirs == one.mine ? std::string{} : "  → " + one.theirs));
            }

            if (told.manga || (best != nullptr && best->manga && best->country == "JP")) line("  " + said::comics::read_right(), "hint");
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
    lines_->set(std::move(made));
    picture_->set_loading(card.stage() == ComicCard::Stage::reading);

    if (card.pictured() != pictured_) {
        pictured_ = card.pictured();

        if (card.cover().empty()) picture_->clear();
        else picture_->hold(card.cover());
    }
}

}
