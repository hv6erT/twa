#include "reportcard.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "said.hpp"

// The card of the full report (W5a): the report of the entries of a card of properties in the form
// of MediaInfo (`report_lines`) or as its JSON (`report_json`), filtered by words, its lines picked
// and copied, saved beside the file. It is not kept between runs of twa.
namespace twa {

namespace {

// The words of `filter`, folded, as the lines are matched by them.
std::vector<std::string> words_of(std::string_view filter) {
    std::vector<std::string> made;
    const std::string folded = tal::text::folded(filter);
    std::size_t at = 0;

    while (at < folded.size()) {
        const std::size_t end = folded.find(' ', at);
        const std::string one = folded.substr(at, end == std::string::npos ? std::string::npos : end - at);

        if (!one.empty()) made.push_back(one);

        at = end == std::string::npos ? folded.size() : end + 1;
    }

    return made;
}

// Whether `line` holds every one of `words` (folded).
bool holding(std::string_view line, const std::vector<std::string>& words) {
    const std::string folded = tal::text::folded(line);

    return std::all_of(words.begin(), words.end(), [&folded](const std::string& word) { return folded.find(word) != std::string::npos; });
}

}

// The report `reports` of `entries` on `files`, copied through `clipboard`, as text with the names
// of MediaInfo and no filter.
ReportCard::ReportCard(std::vector<Report> reports, std::vector<tal::fs::Entry> entries, tal::Port<tal::fs::Files> files, tal::Port<tal::Clipboard> clipboard)
    : reports_(std::move(reports)), entries_(std::move(entries)), files_(std::move(files)), clipboard_(std::move(clipboard)) {
    shown();
}

// "Full report · name" (of the first entry, with how many there are when several).
std::string ReportCard::title() const {
    const std::string name = entries_.empty() ? std::string{} : std::string{entries_.front().where.name()};

    return entries_.size() > 1 ? said::report::title_many(name, std::to_string(entries_.size())) : said::report::title(name);
}

// A view of the card for a pane.
std::shared_ptr<View> ReportCard::viewed() { return std::make_shared<ReportView>(std::static_pointer_cast<ReportCard>(shared_from_this())); }

// The report as JSON (`on`) or as text.
void ReportCard::json(bool on) {
    if (json_ == on) return;

    json_ = on;
    shown();
}

// The names of the fields in the language of twa (`on`) or as MediaInfo gives them.
void ReportCard::own(bool on) {
    if (own_ == on) return;

    own_ = on;
    shown();
}

// Only the lines that hold all of `words`; in the text with the heading of their section.
void ReportCard::filter(std::string words) {
    if (filter_ == words) return;

    filter_ = std::move(words);
    shown();
}

// Space on the line `line`: picked, or no longer; a heading or an empty line is not picked.
void ReportCard::pick(std::size_t line) {
    if (line >= lines_.size() || lines_[line].heading || lines_[line].text.empty()) return;

    if (!picked_.erase(line)) picked_.insert(line);

    settled(Outcome::none);
}

// What Ctrl+C copies: the lines picked, else every line shown, one under another.
std::string ReportCard::copied() const {
    std::string made;

    for (std::size_t at = 0; at < lines_.size(); ++at) {
        if (!picked_.empty() && !picked_.contains(at)) continue;

        made += (made.empty() ? "" : "\n") + lines_[at].text;
    }

    return made;
}

// Ctrl+C: what `copied` gives, to the clipboard; how it went is told (`outcome`).
void ReportCard::copy() {
    const std::size_t count = picked_.empty() ? lines_.size() : picked_.size();

    works_.run(copying(copied(), count));
}

// Where Ctrl+S saves: beside the entry, its name with .txt (or .json) after it; of several,
// mediainfo.txt (.json) in the folder of the first.
tal::Path ReportCard::destination() const {
    if (entries_.empty()) return {};

    const std::string extension = json_ ? ".json" : ".txt";

    if (entries_.size() == 1) return entries_.front().where.parent() / (std::string{entries_.front().where.name()} + extension);

    return entries_.front().where.parent() / ("mediainfo" + extension);
}

// Ctrl+S: the report saved where `destination` says, the whole of it whatever the filter or the
// picks; a file there already is asked about first, and the next Ctrl+S writes over it.
void ReportCard::save() {
    if (entries_.empty()) return;

    std::string text;

    if (json_) {
        text = report_json(reports_);
    } else {
        for (const ReportLine& line : report_lines(reports_, own_)) text += line.text + "\n";
    }

    works_.run(saving(destination(), std::move(text), outcome_ == Outcome::asking));
}

// Esc: the question of a save goes, else the picks, else the filter; else the card closes.
void ReportCard::back() {
    if (outcome_ == Outcome::asking) {
        settled(Outcome::none);
    } else if (!picked_.empty()) {
        picked_.clear();
        settled(Outcome::none);
    } else if (!filter_.empty()) {
        filter(std::string{});
    } else {
        CloseAsked made{*this};

        told(made);
    }
}

// The lines shown anew: of the text (the names as chosen) or of the JSON, narrowed by the filter
// to those that hold its words, each under the heading of its section (the JSON has none); the
// picks and what was said go.
void ReportCard::shown() {
    std::vector<ReportLine> all;

    if (json_) {
        const std::string text = report_json(reports_);
        std::size_t at = 0;

        while (at < text.size()) {
            const std::size_t end = text.find('\n', at);

            all.push_back(ReportLine{text.substr(at, end == std::string::npos ? std::string::npos : end - at), false, 0, 0});
            at = end == std::string::npos ? text.size() : end + 1;
        }
    } else {
        all = report_lines(reports_, own_);
    }

    const std::vector<std::string> words = words_of(filter_);

    lines_.clear();

    if (words.empty()) {
        lines_ = std::move(all);
    } else {
        const ReportLine* heading = nullptr;
        const ReportLine* last = nullptr;

        for (const ReportLine& line : all) {
            if (line.heading) heading = &line;

            if (line.heading || line.text.empty() || !holding(line.text, words)) continue;

            if (heading != nullptr && (last == nullptr || last->report != line.report || last->section != line.section)) {
                if (!lines_.empty()) lines_.push_back(ReportLine{{}, false, line.report, line.section});

                lines_.push_back(*heading);
            }

            lines_.push_back(line);
            last = &line;
        }
    }

    picked_.clear();
    settled(Outcome::none);
}

// What was done last, the views told (`Restated`).
void ReportCard::settled(Outcome outcome) {
    outcome_ = outcome;

    Restated made;

    told(made);
}

// Puts `text` (of `lines` lines) on the clipboard and says whether it went there.
tal::Task<void> ReportCard::copying(std::string text, std::size_t lines) {
    bool went = false;

    try {
        tal::Task<bool> giving = clipboard_->copy(std::move(text));

        went = co_await std::move(giving);
    } catch (const tal::Trouble&) {
    }

    counted_ = lines;
    settled(went ? Outcome::copied : Outcome::uncopied);
}

// Writes `text` to `where`, unless a file is there and the save is not to go `over` it, when it
// asks; says how it went.
tal::Task<void> ReportCard::saving(tal::Path where, std::string text, bool over) {
    if (!over) {
        bool there = false;

        try {
            tal::Task<tal::fs::Entry> looking = files_->look(where);

            (void)co_await std::move(looking);
            there = true;
        } catch (const tal::Trouble&) {
        }

        if (there) {
            settled(Outcome::asking);

            co_return;
        }
    }

    bool written = false;

    try {
        tal::Task<void> writing = files_->write(where, tal::bytes(text));

        co_await std::move(writing);
        written = true;
    } catch (const tal::Trouble&) {
    }

    settled(written ? Outcome::saved : Outcome::unsaved);
}

// The lines of the card: a mark of a line picked, then the line (a heading in the part "group").
class ReportView::Lines : public tal::Model {
public:
    // The lines of `card`.
    explicit Lines(const ReportCard& card) : card_(&card) {}

    [[nodiscard]] std::size_t rows() const override { return card_->lines().size(); }

    // The mark of the line `row` (column 0) or its text.
    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        if (row >= card_->lines().size()) return {};

        const ReportLine& line = card_->lines()[row];

        if (column == 0) return card_->picked().contains(row) ? tal::Entry{"•", "own", {}, tal::Elide::none, false} : tal::Entry{" ", {}, {}, tal::Elide::none, false};

        return tal::Entry{line.text, line.heading ? "group" : std::string{}, {}, tal::Elide::end, false};
    }

    // The lines changed.
    void reset() { told(tal::Changes{tal::Changes::Kind::reset}); }

private:
    const ReportCard* card_;
};

// The view of the report, in the class "report": the switches of its form (text or JSON) and of
// the names, the field of the filter, the lines, and under them what the keys do or what was done.
ReportView::ReportView(std::shared_ptr<ReportCard> card) : View(card), lines_(std::make_shared<Lines>(*card)) {
    add_class("report");

    tal::Column& column = children().add<tal::Column>();
    tal::Row& top = column.children().add<tal::Row>(2);

    form_ = std::make_shared<tal::Action>(std::string{});
    names_ = std::make_shared<tal::Action>(std::string{});
    (void)top.children().add<tal::Button>(form_);
    (void)top.children().add<tal::Button>(names_);
    field_ = &top.children().add<tal::Field>(card->filter());
    field_->hint = said::report::filter_hint();
    field_->share(tal::Share{1, 16});
    table_ = &column.children().add<tal::Table>(lines_, std::vector<tal::Heading>{{std::string{}, tal::Share{0, 2}, tal::Edge::start}, {std::string{}, tal::Share{1, 30}, tal::Edge::start}});
    table_->heading = false;
    table_->share(tal::Share{1, 0});
    hint_ = &column.children().add<tal::Label>();
    hint_->add_class("hint");
    hint_->wrap = true;
    shown();
    hooks_.add(form_->on<tal::Run>([this](tal::Run&) { report().json(!report().json()); }));
    hooks_.add(names_->on<tal::Run>([this](tal::Run&) { report().own(!report().own()); }));
    hooks_.add(card->on<Restated>([this](Restated&) { shown(); }));
    hooks_.add(field_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(field_->text) && *field_->text != report().filter()) report().filter(*field_->text);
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
        }
    }));
    hooks_.add(table_->on<tal::KeyEvent>([this](tal::KeyEvent& what) { keyed(what); }));
}

// The focus goes to the lines.
void ReportView::focus_in() { table_->focus(); }

// Ctrl+F: the focus goes to the field of the filter (once it is laid out, when it is not yet).
void ReportView::filtering() {
    if (field_->focusable()) field_->focus();
    else focusing_ = true;
}

// The card shown.
ReportCard& ReportView::report() const { return static_cast<ReportCard&>(card()); }

// The lines, the switches and the hint as the card stands: what was done last, else what the keys
// do.
void ReportView::shown() {
    const ReportCard& card = report();

    lines_->reset();
    form_->text(card.json() ? said::report::form_json() : said::report::form_text());
    names_->text(card.own() ? said::report::names_own() : said::report::names_mediainfo());
    names_->enable(!card.json());

    if (*field_->text != card.filter()) field_->text = card.filter();

    switch (card.outcome()) {
        case ReportCard::Outcome::copied: hint_->text = said::report::copied(card.counted(), std::to_string(card.counted())); break;
        case ReportCard::Outcome::uncopied: hint_->text = said::report::uncopied(); break;
        case ReportCard::Outcome::saved: hint_->text = said::report::saved(card.destination().text()); break;
        case ReportCard::Outcome::unsaved: hint_->text = said::report::unsaved(card.destination().text()); break;
        case ReportCard::Outcome::asking: hint_->text = said::report::overwrite(std::string{card.destination().name()}); break;
        case ReportCard::Outcome::none: hint_->text = said::report::hint(); break;
    }
}

// The keys of the lines: Tab the form, Shift+Tab the names, Space picks, Ctrl+C copies, Ctrl+S
// saves, Esc goes back (`ReportCard::back`).
void ReportView::keyed(tal::KeyEvent& what) {
    ReportCard& card = report();
    const tal::Code code = what.key.code();
    const bool plain = what.key.mods() == tal::Mods{};
    const bool ctrl = what.key.mods() == tal::Mods{.ctrl = true};

    if (plain && code == tal::Code::tab) {
        what.take();
        card.json(!card.json());
    } else if (what.key.mods() == tal::Mods{.shift = true} && code == tal::Code::tab) {
        what.take();

        if (!card.json()) card.own(!card.own());
    } else if (plain && what.key.letter() == U' ') {
        what.take();

        card.pick(*table_->current);
    } else if (ctrl && what.key.letter() == U'c') {
        what.take();
        card.copy();
    } else if (ctrl && what.key.letter() == U's') {
        what.take();
        card.save();
    } else if (plain && code == tal::Code::escape) {
        what.take();
        card.back();
    }
}

}
