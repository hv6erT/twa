#include "about.hpp"

#include <algorithm>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/controls.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/trouble.hpp"

#include "licences.hpp"
#include "pictures.hpp"
#include "said.hpp"

namespace twa {

namespace {

// An entry of `text` in the part `part`.
tal::Entry entry_of(std::string text, std::string part = {}) { return tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}; }

// The lines of `text`, without their ends.
std::vector<std::string> lines_of(std::string_view text) {
    std::vector<std::string> made;

    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string one{text.substr(0, end)};

        if (!one.empty() && one.back() == '\r') one.pop_back();

        made.push_back(std::move(one));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
    }

    return made;
}

// The logo of TMDB: a picture of 18 cells by 4 at most, whatever room it is given, so that the
// words beside it keep theirs.
class Logo : public tal::Image {
protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override { return tal::Size{std::min(18, room.most.wide), std::min(4, room.most.high)}; }
};

}

// The whole text of the licence `which`: twa's, or tal's.
std::string_view licence_text(Licence which) { return which == Licence::tal ? licences::tal : licences::twa; }

// The system and the processor twa was built for, as "Windows · x86-64".
std::string system_named() {
#if defined(_WIN32)
    std::string made = "Windows";
#elif defined(__APPLE__)
    std::string made = "macOS";
#elif defined(__linux__)
    std::string made = "Linux";
#elif defined(__FreeBSD__)
    std::string made = "FreeBSD";
#else
    std::string made = "?";
#endif

#if defined(__x86_64__) || defined(_M_X64)
    made += " · x86-64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    made += " · ARM64";
#elif defined(__i386__) || defined(_M_IX86)
    made += " · x86";
#endif

    return made;
}

// The card of the program: who and what twa is, its licence, what it is built of, this copy (its
// version, system and settings), which Ctrl+C copies to be put into a report of a fault, and where
// the data of films and of music comes from.
AboutCard::AboutCard(tal::Port<tal::Clipboard> clipboard, tal::Path settings) : clipboard_(std::move(clipboard)) {
    lines_ = {
        Line{said::about_card::licence(), {}, true},
        Line{said::about_card::gpl(), said::about_card::whole(), false, Licence::twa},
        Line{said::about_card::built(), {}, true},
        Line{said::about_card::tal(), said::about_card::whole(), false, Licence::tal},
        Line{said::about_card::pdfium(), said::about_card::pdfium_where()},
        Line{said::about_card::skins(), said::about_card::whole(), false, Licence::twa},
        Line{said::about_card::copy(), {}, true},
        Line{said::about_card::copy_system(TWA_VERSION, system_named()), {}, false, std::nullopt, true},
        Line{said::about_card::copy_settings(settings.text()), {}, false, std::nullopt, true},
        Line{said::about_card::data(), {}, true},
        Line{said::about_card::tmdb()},
        Line{said::about_card::wikidata()},
        Line{said::about_card::tvmaze()},
        Line{said::about_card::anilist()},
        Line{said::about_card::music(), {}, true},
        Line{said::about_card::musicbrainz()},
        Line{said::about_card::coverart()},
    };
}

// "About".
std::string AboutCard::title() const { return said::about_card::title(); }

// A view of the card for a pane.
std::shared_ptr<View> AboutCard::viewed() { return std::make_shared<AboutView>(std::static_pointer_cast<AboutCard>(shared_from_this())); }

// The lines of this copy, one under another, as they go into a report of a fault.
std::string AboutCard::copy_text() const {
    std::string made;

    for (const Line& one : lines_)
        if (one.copied) made += (made.empty() ? "" : "\n") + one.text;

    return made;
}

// Enter or a double click on `row`: a licence asks for its whole text (`LicenceAsked`); other
// rows do nothing.
void AboutCard::picked(std::size_t row) {
    if (row >= lines_.size() || !lines_[row].licence) return;

    LicenceAsked asked{*lines_[row].licence};

    told(asked);
}

// Copies this copy to the clipboard (`copy_text`); whether it went is said (`copied`).
void AboutCard::copy() { works_.run(copying(copy_text())); }

// Puts `text` on the clipboard and keeps whether it went there, the views told (`Restated`).
tal::Task<void> AboutCard::copying(std::string text) {
    bool went = false;

    try {
        tal::Task<bool> giving = clipboard_->copy(std::move(text));

        went = co_await std::move(giving);
    } catch (const tal::Trouble&) {
    }

    copied_ = went;

    Restated made;

    told(made);
}

// The rows of the card, given whole.
class AboutView::Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const std::vector<tal::Entry>& one = rows_.at(row);

        return column < one.size() ? one[column] : tal::Entry{};
    }

    // Holds `made` in place of the rows there were.
    void set(std::vector<std::vector<tal::Entry>> made) {
        rows_ = std::move(made);
        told(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// The view of the card, in the class "about": the name and the version, what twa is and who made
// it, then the lines (a heading in the part "group", a note beside a line in the part "hint"), the
// logo of TMDB with the words TMDB asks for beside it, and a hint of the keys, which says
// too whether this copy went to the clipboard. Enter or a double click on a licence opens it;
// Ctrl+C copies this copy.
AboutView::AboutView(std::shared_ptr<AboutCard> card) : View(card), rows_(std::make_shared<Rows>()) {
    add_class("about");

    tal::Column& column = children().add<tal::Column>();

    column.children().add<tal::Label>(said::about_card::name() + "  " + said::about_card::version(TWA_VERSION)).add_class("heading");
    column.children().add<tal::Label>(said::about_card::what());
    column.children().add<tal::Label>(said::about_card::author()).add_class("hint");
    table_ = &column.children().add<tal::Table>(rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{1, 30}, tal::Edge::start}, {std::string{}, tal::Share{1, 20}, tal::Edge::start}});
    table_->heading = false;
    table_->share(tal::Share{1, 0});
    tal::Row& tmdb = column.children().add<tal::Row>(2);
    logo_ = &tmdb.children().add<Logo>();

    tal::Label& notice = tmdb.children().add<tal::Label>(said::about_card::tmdb_notice());

    logo_->hold(tal::bytes(pictures::tmdb));
    notice.wrap = true;
    notice.share(tal::Share{1, 0});
    hint_ = &column.children().add<tal::Label>();
    hint_->add_class("hint");
    hint_->wrap = true;
    shown();

    hooks_.add(card->on<Restated>([this](Restated&) { shown(); }));
    hooks_.add(table_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        about_card().picked(what.row);
    }));
    hooks_.add(table_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != *tal::Key::from_string("Ctrl+C")) return;

        what.take();
        about_card().copy();
    }));
}

// The focus goes to the lines.
void AboutView::focus_in() { table_->focus(); }

// The card shown.
AboutCard& AboutView::about_card() const { return static_cast<AboutCard&>(card()); }

// Shows the lines of the card and the hint as it stands.
void AboutView::shown() {
    const AboutCard& card = about_card();
    std::vector<std::vector<tal::Entry>> made;

    for (const AboutCard::Line& one : card.lines()) made.push_back({entry_of(one.heading ? one.text : "  " + one.text, one.heading ? "group" : std::string{}), entry_of(one.note, "hint")});

    rows_->set(std::move(made));

    if (const std::optional<bool> went = card.copied()) hint_->text = *went ? said::about_card::copied() : said::about_card::uncopied();
    else hint_->text = said::about_card::hint();
}

// The card of the whole text of the licence `which`.
LicenceCard::LicenceCard(Licence which) : licence_(which) {}

// "Licence: twa" or "Licence: tal".
std::string LicenceCard::title() const { return said::about_card::licence_title(licence_ == Licence::tal ? "tal" : "twa"); }

// A view of the card for a pane.
std::shared_ptr<View> LicenceCard::viewed() { return std::make_shared<LicenceView>(std::static_pointer_cast<LicenceCard>(shared_from_this())); }

// The lines of a text, a row each.
class LicenceView::Lines : public tal::Model {
public:
    explicit Lines(std::string_view text) : lines_(lines_of(text)) {}

    [[nodiscard]] std::size_t rows() const override { return lines_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override { return column == 0 ? entry_of(lines_.at(row)) : tal::Entry{}; }

private:
    std::vector<std::string> lines_;
};

// The view of a licence, in the class "licence": its text a line a row, scrolled as a list.
LicenceView::LicenceView(std::shared_ptr<LicenceCard> card) : View(card) {
    add_class("licence");

    tal::Column& column = children().add<tal::Column>();

    table_ = &column.children().add<tal::Table>(std::make_shared<Lines>(licence_text(card->licence())), std::vector<tal::Heading>{{std::string{}, tal::Share{1, 20}, tal::Edge::start}});
    table_->heading = false;
    table_->share(tal::Share{1, 0});
}

// The focus goes to the text.
void LicenceView::focus_in() { table_->focus(); }

}
