#include "about.hpp"

#include <algorithm>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/capabilities.hpp"
#include "tal/document.hpp"
#include "tal/key.hpp"
#include "tal/style.hpp"
#include "tal/surface.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "hearing.hpp"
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

// A picture no larger than `wide` cells by `high`, whatever room it is given, so that the words
// beside it keep theirs: the logo of TMDB, the icon of twa. Where the terminal shows no pictures
// (no sixel and no kitty), a mosaic of blocks would not be read at that size, so the picture is
// its `letters` instead, in the middle of `bare` cells of the part "letters", framed in the part
// "edge" when `framed`.
class Picture : public tal::Image {
public:
    Picture(tal::Size room, std::string letters, tal::Size bare, bool framed) : room_(room), letters_(std::move(letters)), bare_(bare), framed_(framed) {}

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override {
        const tal::Size wanted = shown() ? room_ : bare_;

        return tal::Size{std::min(wanted.wide, room.most.wide), std::min(wanted.high, room.most.high)};
    }

    void paint(tal::Canvas& onto) const override {
        if (shown()) {
            tal::Image::paint(onto);

            return;
        }

        const tal::Size size = onto.size();
        const tal::Look ground = look("letters");

        onto.fill(tal::Area{{0, 0}, size}, ground);

        if (framed_ && size.wide >= 2 && size.high >= 2)
            onto.frame(tal::Area{{0, 0}, size}, tal::Lines{glyph("line.thin.upper.left"), glyph("line.thin.upper.right"), glyph("line.thin.lower.left"), glyph("line.thin.lower.right"),
                                                     glyph("line.thin.across"), glyph("line.thin.upright"), glyph("line.thin.left.joint"), glyph("line.thin.right.joint")},
                       look("edge"));

        (void)onto.put({std::max((size.wide - tal::text::width(letters_, rendering())) / 2, 0), (size.high - 1) / 2}, letters_, ground);
    }

private:
    // Whether the terminal shows the picture itself.
    [[nodiscard]] bool shown() const { return display().graphics != tal::Graphics::none; }

    tal::Size room_;
    std::string letters_;
    tal::Size bare_;
    bool framed_;
};

// A label with a thin line across its whole width (the part "rule"), under it (a heading of a part
// of the card) or over it (the line of the keys, which stands at the foot of all the room it is
// given). Given no room for the line, the words go without it.
class Ruled : public tal::Label {
public:
    Ruled(std::string said, bool over) : tal::Label(std::move(said)), over_(over) {}

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override {
        const tal::Size words = tal::Label::measure(tal::Limits{room.least, {room.most.wide, std::max(room.most.high - 1, 0)}});

        return tal::Size{room.most.wide, std::min(words.high + 1, std::max(room.most.high, 1))};
    }

    void paint(tal::Canvas& onto) const override {
        const tal::Size size = onto.size();

        if (size.high < 2) {
            tal::Label::paint(onto);

            return;
        }

        const int high = std::clamp(tal::Label::measure(tal::Limits{{0, 0}, {size.wide, size.high - 1}}).high, 1, size.high - 1);
        const int y = over_ ? size.high - high - 1 : high;
        tal::Canvas words = onto.within(tal::Area{{0, over_ ? y + 1 : 0}, {size.wide, high}});

        tal::Label::paint(words);

        const tal::Look line = look("rule");

        for (int x = 0; x < size.wide; ++x) (void)onto.put({x, y}, glyph("line.thin.across"), line);
    }

private:
    bool over_;
};

// The width of the keys of the card: "Settings", "Films"…
constexpr int key_wide = 16;

// A key of a line of the card (in the class "key"), always `key_wide` cells wide and the cell a table
// keeps between its columns, so that what the keys hold stands in one column with the lists.
class Caption : public tal::Label {
public:
    explicit Caption(std::string said) : tal::Label(std::move(said)) { add_class("key"); }

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override { return tal::Size{std::min(key_wide + 1, room.most.wide), 1}; }
};

// A name as wide as the logo of TMDB, for the notice of its source to stand where TMDB's does.
class Beside : public tal::Label {
public:
    explicit Beside(std::string said) : tal::Label(std::move(said)) {}

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override { return tal::Size{std::min(18, room.most.wide), 1}; }
};

// A list as high as its rows, no more and no less.
class Fitted : public tal::Table {
public:
    using tal::Table::Table;

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override { return tal::Size{room.most.wide, std::min(static_cast<int>(model().rows()), room.most.high)}; }
};

// What a licence is called, and the licence it is under: the two halves of its row.
std::pair<std::string, std::string> licence_row(Licence which) {
    switch (which) {
        case Licence::twa: return {said::about_card::twa(), said::about_card::gpl()};
        case Licence::tal: return {said::about_card::tal(), said::about_card::mit()};
        case Licence::pdfium: return {said::about_card::pdfium(), said::about_card::bsd()};
        case Licence::archives: return {said::about_card::archives(), said::about_card::bsd_zlib()};
        case Licence::chromaprint: return {said::about_card::chromaprint(), said::about_card::lgpl_mit()};
        case Licence::ffmpeg: return {said::about_card::ffmpeg(), said::about_card::lgpl()};
        case Licence::skins: return {said::about_card::skins(), said::about_card::gpl3()};
    }

    return {};
}

// A heading of a part of the card, in the class "heading", a line under it.
void add_heading(tal::Column& into, std::string text) { into.children().add<Ruled>(std::move(text), false).add_class("heading"); }

// The marks of the keys of a line of keys: the first word of each of its parts between " · ", in
// the part "key".
std::vector<tal::Mark> keys_marked(std::string_view line) {
    constexpr std::string_view between = " · ";
    std::vector<tal::Mark> made;

    for (std::size_t from = 0; from < line.size();) {
        const std::size_t end = std::min(line.find(between, from), line.size());
        const std::size_t space = std::min(line.find(' ', from), end);

        if (space > from) made.push_back(tal::Mark{from, space, "key", {}});

        from = end == line.size() ? end : end + between.size();
    }

    return made;
}

// A line of a key (`Caption`) and what it holds, in `into`.
void add_key_line(tal::Column& into, std::string key, std::string value) {
    tal::Row& row = into.children().add<tal::Row>();
    (void)row.children().add<Caption>(std::move(key));
    tal::Label& held = row.children().add<tal::Label>(std::move(value));

    held.elide = tal::Elide::end;
    held.set_share(tal::Share{1, 0});
}

}

// The whole text of the licence `which`: twa's (also the skins', under the same GPL), tal's,
// PDFium's and of what it holds in a copy built with it, libarchive's and of the libraries it is
// built with in a copy that reads archives through it, Chromaprint's and FFmpeg's (in fpcalc) in a
// copy built with their licences.
std::string_view licence_text(Licence which) {
    switch (which) {
        case Licence::tal: return licences::tal;
#ifdef TWA_PDFIUM
        case Licence::pdfium: return licences::pdfium;
#else
        case Licence::pdfium: return {};
#endif
#ifdef TWA_LIBARCHIVE
        case Licence::archives: return licences::libarchive;
#else
        case Licence::archives: return {};
#endif
#ifdef TWA_HEARING
        case Licence::chromaprint: return licences::chromaprint;
        case Licence::ffmpeg: return licences::ffmpeg;
#else
        case Licence::chromaprint:
        case Licence::ffmpeg: return {};
#endif
        case Licence::twa:
        case Licence::skins: return licences::twa;
    }

    return {};
}

// What the licence `which` covers, as the title of its card says it.
std::string licence_named(Licence which) { return licence_row(which).first; }

// The licences of what this copy is built of, in the order the card lists them: twa's, tal's,
// PDFium's only in a copy built with the renderer of PDF, libarchive's only in one that reads
// archives through it, Chromaprint's and FFmpeg's only when fpcalc lies beside the program
// (`hear_fpcalc`) and their texts are built in (`hearing_built`), the skins'.
std::vector<Licence> licences_built(bool heard) {
    std::vector<Licence> made{Licence::twa, Licence::tal};

#ifdef TWA_PDFIUM
    made.push_back(Licence::pdfium);
#endif

#ifdef TWA_LIBARCHIVE
    made.push_back(Licence::archives);
#endif

    if (heard && hearing_built()) {
        made.push_back(Licence::chromaprint);
        made.push_back(Licence::ffmpeg);
    }

    made.push_back(Licence::skins);

    return made;
}

// Whether the licences of Chromaprint and of FFmpeg are built into this copy.
bool hearing_built() {
#ifdef TWA_HEARING
    return true;
#else
    return false;
#endif
}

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

// The card of the program: who and what twa is, this copy (its version, system and settings, which
// Ctrl+C copies to be put into a report of a fault), the licences of what it is built of, and where
// the data of films and of music comes from.
AboutCard::AboutCard(tal::Port<tal::Clipboard> clipboard, tal::Path settings) : clipboard_(std::move(clipboard)), settings_(std::move(settings)) {}

// "About".
std::string AboutCard::title() const { return said::about_card::title(); }

// A view of the card for a pane.
std::shared_ptr<View> AboutCard::viewed() { return std::make_shared<AboutView>(std::static_pointer_cast<AboutCard>(shared_from_this())); }

// This copy as it goes into a report of a fault: the version and the system, then the settings.
std::string AboutCard::copy_text() const { return said::about_card::copy_system(TWA_VERSION, system_named()) + "\n" + said::about_card::copy_settings(settings_.text()); }

// Asks for the whole text of the licence `which` (`AboutAsked`).
void AboutCard::ask_licence(Licence which) {
    AboutAsked asked{which};

    tell(asked);
}

// Asks for the folder of the settings, the file of the settings under the cursor (`AboutAsked`).
void AboutCard::ask_settings() {
    AboutAsked asked{settings_};

    tell(asked);
}

// Copies this copy to the clipboard (`copy_text`); whether it went is said (`copied`).
void AboutCard::copy() { works_.run(copy_to_clipboard(copy_text())); }

// Puts `text` on the clipboard and keeps whether it went there, the views told (`Restated`).
tal::Task<void> AboutCard::copy_to_clipboard(std::string text) {
    bool went = false;

    try {
        tal::Task<bool> giving = clipboard_->copy(std::move(text));

        went = co_await std::move(giving);
    } catch (const tal::Trouble&) {
    }

    copied_ = went;

    Restated made;

    tell(made);
}

// The rows of a list of the card, given whole.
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
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// Two parts side by side, halves of the width with two cells between them, from `sided` cells on;
// narrower, the first over the second.
class AboutView::Sides : public tal::Node {
protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override {
        const bool beside = room.most.wide >= sided;
        const int half = (room.most.wide - 2) / 2;
        int high = 0;

        for (tal::Node& one : children()) {
            const int wanted = one.measured(tal::Limits{{0, 0}, {beside ? half : room.most.wide, room.most.high}}).high;

            high = beside ? std::max(high, wanted) : high + wanted + (high > 0 ? 1 : 0);
        }

        return tal::Size{room.most.wide, high};
    }

    void arrange(tal::Area inside) override {
        const bool beside = inside.size.wide >= sided;
        const int half = (inside.size.wide - 2) / 2;
        int at = 0;

        for (tal::Node& one : children()) {
            if (beside) {
                one.place(tal::Area{{inside.at.x + at, inside.at.y}, {at == 0 ? half : inside.size.wide - half - 2, inside.size.high}});
                at = half + 2;

                continue;
            }

            const int high = one.measured(tal::Limits{{0, 0}, {inside.size.wide, inside.size.high}}).high;

            one.place(tal::Area{{inside.at.x, inside.at.y + at}, {inside.size.wide, std::min(high, std::max(inside.size.high - at, 0))}});
            at += high + 1;
        }
    }
};

// The view of the card, in the class "about". At the head the icon of twa, its name ("twa" in the
// part "brand"), what it is and who made it, and its version (in the class "version"). Then, side
// by side from `sided` cells on, else one over the other: "This copy" (the version and the system,
// the settings and the page of the project, which Enter opens, and "Copy for a report of a fault",
// as Ctrl+C) and "Licences" (those of what this copy is built of, `licences_built`, each opened
// whole by Enter); last the sources of the data of films and of music, a line below them the logo
// of TMDB and the words TMDB asks for, under them the words IMDb asks for, and the line of the
// keys, which says too whether this copy went to the clipboard. The rows a list holds all do
// something, each with "›"; ↓ on the last row of a list and ↑ on the first go on to the next or
// the previous of the lists and the button.
AboutView::AboutView(std::shared_ptr<AboutCard> card) : View(card), place_rows_(std::make_shared<Rows>()), licence_rows_(std::make_shared<Rows>()), listed_(licences_built()) {
    add_class("about");

    tal::Column& column = children().add<tal::Column>(1);

    column.add_class("page");

    tal::Row& head = column.children().add<tal::Row>(2);

    icon_ = &head.children().add<Picture>(tal::Size{9, 4}, "twa", tal::Size{9, 4}, true);
    icon_->add_class("icon");
    icon_->hold(tal::bytes(pictures::twa));

    tal::Column& words = head.children().add<tal::Column>();
    tal::Label& name = words.children().add<tal::Label>(said::about_card::name());
    const std::string brand = "twa";

    name.add_class("name");

    if (said::about_card::name().starts_with(brand)) name.marks = std::vector<tal::Mark>{tal::Mark{0, brand.size(), "brand", {}}};

    words.children().add<tal::Label>(said::about_card::what());
    words.children().add<tal::Label>(said::about_card::author()).add_class("hint");
    words.set_share(tal::Share{1, 0});
    tal::Column& corner = head.children().add<tal::Column>();

    corner.children().add<tal::Label>(said::about_card::version(TWA_VERSION)).add_class("version");

    Sides& sides = column.children().add<Sides>();
    tal::Column& copy = sides.children().add<tal::Column>();
    tal::Column& licences = sides.children().add<tal::Column>();
    const std::vector<tal::Heading> columns{{std::string{}, tal::Share{0, key_wide}, tal::Edge::start}, {std::string{}, tal::Share{1, 10}, tal::Edge::start}, {std::string{}, tal::Share{0, 1}, tal::Edge::end}};

    add_heading(copy, said::about_card::copy());
    add_key_line(copy, said::about_card::version_key(), TWA_VERSION);
    add_key_line(copy, said::about_card::system_key(), system_named());
    places_ = &copy.children().add<Fitted>(place_rows_, columns);
    places_->heading = false;
    copy_ = std::make_shared<tal::Action>(said::about_card::copy_button());

    tal::Row& button = copy.children().add<tal::Row>(1);

    copying_ = &button.children().add<tal::Button>(copy_);
    button.children().add<tal::Label>(tal::to_string(*tal::Key::from_string("Ctrl+C"))).add_class("hint");
    add_heading(licences, said::about_card::licences());
    licences_ = &licences.children().add<Fitted>(licence_rows_, std::vector<tal::Heading>{columns[1], columns[2]});
    licences_->heading = false;

    tal::Column& data = column.children().add<tal::Column>();

    add_heading(data, said::about_card::data());
    add_key_line(data, said::about_card::films(), said::about_card::films_sources());
    add_key_line(data, said::about_card::music(), said::about_card::music_sources());
    add_key_line(data, said::about_card::books(), said::about_card::books_sources());
    add_key_line(data, said::about_card::comics(), said::about_card::comics_sources());

    tal::Row& tmdb = data.children().add<tal::Row>(2);

    tmdb.add_class("tmdb");
    logo_ = &tmdb.children().add<Picture>(tal::Size{18, 4}, "TMDB", tal::Size{18, 3}, false);

    tal::Label& notice = tmdb.children().add<tal::Label>(said::about_card::tmdb_notice());

    logo_->add_class("logo");
    logo_->hold(tal::bytes(pictures::tmdb));
    notice.wrap = true;
    notice.add_class("notice");
    notice.set_share(tal::Share{1, 0});

    // The words IMDb asks for beside what twa takes of its files, under its name where the logo of
    // TMDB stands, as IMDb gives them.
    tal::Row& imdb = data.children().add<tal::Row>(2);
    tal::Label& named = imdb.children().add<Beside>(said::sources::imdb());
    tal::Label& courtesy = imdb.children().add<tal::Label>(said::about_card::imdb_notice());

    imdb.add_class("imdb");
    named.add_class("named");
    courtesy.wrap = true;
    courtesy.add_class("notice");
    courtesy.set_share(tal::Share{1, 0});
    hint_ = &column.children().add<Ruled>(std::string{}, true);
    hint_->add_class("foot");
    hint_->set_share(tal::Share{1, 0});
    hint_->elide = tal::Elide::end;
    show();

    hooks_.add(card->on<Restated>([this](Restated&) { show(); }));
    looks_.run(hear_fpcalc());
    hooks_.add(places_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        if (what.row == 0) about_card().ask_settings();
        else if (tal::Document* at = document()) at->follow(std::string{project_site});
    }));
    hooks_.add(licences_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();

        if (what.row < listed_.size()) about_card().ask_licence(listed_[what.row]);
    }));
    hooks_.add(copy_->on<tal::Run>([this](tal::Run&) { about_card().copy(); }));

    for (tal::Node* one : {static_cast<tal::Node*>(places_), static_cast<tal::Node*>(copying_), static_cast<tal::Node*>(licences_)})
        hooks_.add(one->on<tal::KeyEvent>([this, one](tal::KeyEvent& what) { step_list(what, *one); }));

    hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != *tal::Key::from_string("Ctrl+C")) return;

        what.take();
        about_card().copy();
    }));
}

// The focus goes to the first list.
void AboutView::focus_in() { places_->focus(); }

// Whether fpcalc lies beside the program: then the licences of Chromaprint and of FFmpeg are
// listed too (`licences_built`).
tal::Task<void> AboutView::hear_fpcalc() {
    if (!hearing_built() || !co_await fpcalc_present()) co_return;

    listed_ = licences_built(true);
    show();
}

// The card shown.
AboutCard& AboutView::about_card() const { return static_cast<AboutCard&>(card()); }

// Shows the rows of the lists and the line of the keys as the card stands.
void AboutView::show() {
    const AboutCard& card = about_card();
    std::vector<std::vector<tal::Entry>> licences;

    place_rows_->set({{entry_of(said::about_card::settings_key(), "key"), entry_of(card.settings().parent().text(), "note"), entry_of("›", "go")},
                      {entry_of(said::about_card::site_key(), "key"), entry_of(said::about_card::site(), "note"), entry_of("›", "go")}});

    for (const Licence one : listed_) {
        const auto [named, under] = licence_row(one);
        tal::Entry entry = entry_of(named + " · " + under);

        entry.marks = {tal::Mark{named.size(), entry.text.size(), "note", {}}};
        licences.push_back({std::move(entry), entry_of("›", "go")});
    }

    licence_rows_->set(std::move(licences));

    if (const std::optional<bool> went = card.copied()) {
        hint_->text = *went ? said::about_card::copied() : said::about_card::uncopied();
        hint_->marks = std::vector<tal::Mark>{};
    } else {
        hint_->text = said::about_card::hint();
        hint_->marks = keys_marked(*hint_->text);
    }
}

// ↓ on the last row of a list (or on the button) and ↑ on the first row (or on the button) move
// the focus on to the next or the previous of the lists and the button, from `from`.
void AboutView::step_list(tal::KeyEvent& what, tal::Node& from) {
    if (what.key.mods() != tal::Mods{} || (what.key.code() != tal::Code::up && what.key.code() != tal::Code::down)) return;

    const bool down = what.key.code() == tal::Code::down;
    const std::vector<tal::Node*> order{places_, copying_, licences_};
    const auto at = static_cast<std::size_t>(std::find(order.begin(), order.end(), &from) - order.begin());

    if (auto* list = dynamic_cast<tal::Table*>(&from)) {
        const std::size_t rows = list->model().rows();

        if (down ? *list->current + 1 < rows : *list->current > 0) return;
    }

    if (down ? at + 1 >= order.size() : at == 0) return;

    what.take();

    tal::Node& to = *order[down ? at + 1 : at - 1];

    if (auto* list = dynamic_cast<tal::Table*>(&to)) list->current = down ? 0 : list->model().rows() - 1;

    to.focus();
}

// The card of the whole text of the licence `which`.
LicenceCard::LicenceCard(Licence which) : licence_(which) {}

// "Licence: twa", "Licence: PDFium"…
std::string LicenceCard::title() const { return said::about_card::licence_title(licence_named(licence_)); }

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
    table_->set_share(tal::Share{1, 0});
}

// The focus goes to the text.
void LicenceView::focus_in() { table_->focus(); }

}
