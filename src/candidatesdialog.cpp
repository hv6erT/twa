#include "twa/candidatesdialog.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/bytes.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/image.hpp"
#include "talcite/mark.hpp"
#include "talcite/promise.hpp"
#include "talcite/root.hpp"
#include "talcite/row.hpp"
#include "talcite/shape.hpp"
#include "talcite/span.hpp"
#include "talcite/table.hpp"
#include "talcite/timer.hpp"
#include "talcite/viewer.hpp"
#include "twa/lang.hpp"
#include "twa/source.hpp"

#include "dialogs.hpp"
#include "pictures.hpp"
#include "reviewrows.hpp"

// The window for choosing a candidate, of the plan and of the card. At the top the search field,
// which takes a title or a link; below it, side by side, the list and the card of what stands under
// the cursor. The list holds the candidates (title, year, and the confidence in four dots of its
// color) and, under a heading of their own, the window's other ways out (`Offer`). The card holds
// the poster in a fixed frame, the facts beside it (title, original title, year and running time,
// direction, genres, the confidence in words, the source with its address) and the whole
// description below them, in a page of its own that scrolls; on an offer the card says what it
// does. A line of hints, or of what the window has to say, stands under both.
//
// Details and posters are fetched at the last moment, so that a walk down the list does not load
// the network: only for the candidate under the cursor, only once the cursor has rested on it
// (`resting`), and at most one of each at a time. What arrived stays in the window until it
// closes, also when the cursor has moved on in the meantime, so a return shows it at once. While
// a poster is on its way, its frame stands where it will be, so nothing moves when it comes.
//
// A link in the search field shows the one thing it points at (`shelf::followed`), as certain as a
// person's word, also from a source the person's list leaves out; a link to a series where a film
// is looked for (or the other way round) is taken, and the card says so. Pasting a link searches at
// once.
//
// The window only chooses: `answer()` hands back the chosen candidate with the list it was chosen
// from (a new list after a search), or "None of them", or the offer taken; nothing means Cancel.
// With the chosen candidate go its details and its poster when the window has them, so what the
// person saw is what is written, and nothing is fetched twice.
// The window grows with the screen, up to a size where the description usually fits whole.
namespace twa::ui {

namespace {

constexpr int yearly = 6;

// How long the cursor has to rest on a candidate before its details and poster are asked for.
constexpr std::chrono::milliseconds resting{300};

// The room for the list and the card side by side: at least so many rows, at most so many rows
// and columns. Past those the description usually fits whole and a larger window would only be
// emptier.
constexpr int lowest = 9;
constexpr int tallest = 23;
constexpr int widest = 100;

// The confidence levels in the order of their dots, the full one first.
constexpr std::array<shelf::Confidence, 5> levels{shelf::Confidence::full, shelf::Confidence::high, shelf::Confidence::medium,
                                                 shelf::Confidence::low, shelf::Confidence::minimal};

// The candidate's key in the window's memory of details and posters, the same shape as in the
// matching cache.
std::string keyed(const shelf::Candidate& one) { return one.source + ":" + one.id; }

// Hands the error a promise ended with to `told`, as the exception it is; one that is no
// `std::exception` stands as a plain runtime error.
template <typename Telling>
void faulted(const std::exception_ptr& why, Telling told) {
    try {
        std::rethrow_exception(why);
    } catch (const std::exception& one) {
        told(one);
    } catch (...) {
        told(std::runtime_error{"An unknown error."});
    }
}

// The list's width in a room of `wide` columns: two fifths, within reason.
int listed_wide(int wide) { return std::clamp(wide * 2 / 5 - 1, 24, 38); }

// The poster's height in a room of `high` rows for the list and the card: seven rows on an 80×24
// screen, growing with the room up to twelve.
int poster_high(int high) { return std::clamp(7 + (high - 13) / 2, 7, 12); }

// The height of one cell over its width on this screen: what the terminal says, else the usual 2.
double cell_shape(const talcite::ui::Node& one) {
    const talcite::ui::Root* top = one.root();

    if (top == nullptr || top->cell().wide <= 0 || top->cell().high <= 0) return 2.0;

    return static_cast<double>(top->cell().high) / top->cell().wide;
}

// The dots of a confidence level: four, as many full as the level is high, from the skin's glyphs.
std::string dotted(shelf::Confidence level, const talcite::ui::Skin& skin) {
    const auto full = static_cast<std::size_t>(levels.size() - 1 - static_cast<std::size_t>(std::find(levels.begin(), levels.end(), level) - levels.begin()));

    std::string made;

    for (std::size_t at = 0; at < levels.size() - 1; ++at)
        made += talcite::utf8::encode(skin.glyph(at < full ? "twa.confidence.dot.full" : "twa.confidence.dot.empty"));

    return made;
}

// The texts of a list joined with commas, at most `most` of them.
std::string listed_of(const std::vector<std::string>& these, std::size_t most) {
    std::string made;

    for (std::size_t at = 0; at < these.size() && at < most; ++at) made += (made.empty() ? "" : ", ") + these[at];

    return made;
}

// The address without what everybody knows of it: the scheme and "www.".
std::string shortened(std::string address) {
    for (const std::string_view head : {"https://", "http://", "www."})
        if (address.starts_with(head)) address.erase(0, head.size());

    return address;
}

// A line of the card's facts: its role, its text and, when its end stands for an address, from
// which byte it does and which address that is.
struct Fact {
    // The line in the role, with the link from byte `from` to its end when `address` is given.
    Fact(std::string role, std::string text, std::string address = {}, std::size_t from = 0)
        : role(std::move(role)), text(std::move(text)), address(std::move(address)), from(from) {}

    std::string role;
    std::string text;
    std::string address;
    std::size_t from = 0;
};

// Adds a button with the text and the hot key of the candidates.KEY entry of the language file.
std::shared_ptr<talcite::ui::Button> buttoned_as(talcite::ui::Form& form, const Lang& said, const char* key) {
    const std::shared_ptr<talcite::ui::Button> made = form.buttons().add(said.get("candidates", key, "text"));

    std::size_t at = 0;

    const std::string& letter = said.get("candidates", key, "key");

    if (!letter.empty()) made->keys().add(talcite::ui::Key{talcite::utf8::decode(letter, at)});

    return made;
}

// A thin upright line between the list and the card.
class Rule final : public talcite::ui::Node {
public:
    // No children.
    [[nodiscard]] int capacity() const override { return 0; }

    // One column, all the rows there are.
    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override { return {std::min(1, room.wide), room.high}; }

protected:
    // The line in the frame's color.
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override {
        talcite::View made{seen.size};

        made.clear({{0, 0}, seen.size});

        const char32_t line = skin().lines(talcite::ui::Border::thin).upright;

        for (int y = 0; y < given.high; ++y) made.put({-seen.at.x, y - seen.at.y}, line, skin().style("twa.frame"));

        return made;
    }
};

// The poster's place on the card: a fixed size, the picture in its middle once it has come, and
// until then a thin frame with a word in it ("poster …" on the way, "no poster"). Nothing at all
// (no size) where the card has no picture: on an offer, or without an image decoder.
class Placard final : public talcite::ui::Node {
public:
    // The place with its picture.
    Placard() {
        picture_ = std::make_shared<talcite::ui::Image>();
        picture_->role("twa.image");

        children().add(picture_);
    }

    // The picture only.
    [[nodiscard]] int capacity() const override { return 1; }

    // The size set for the place, within the room.
    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override {
        return {std::min(size_.wide, room.wide), std::min(size_.high, room.high)};
    }

    // Sets the size of the place; zero takes it away.
    void sized(talcite::ui::Size given) { size_ = given; }

    // The size of the place.
    [[nodiscard]] talcite::ui::Size size() const { return size_; }

    // Shows the picture.
    void shown(talcite::Figure figure) {
        picture_->hold(std::move(figure));

        said_.clear();
    }

    // Shows the frame with the words in it, line by line, instead of a picture.
    void waiting(std::vector<std::string> lines) {
        picture_->clear();

        said_ = std::move(lines);
    }

    // Whether a picture stands in the place.
    [[nodiscard]] bool pictured() const { return picture_->held(); }

protected:
    // The picture centered in the place, or the frame with its words centered in it.
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override {
        talcite::View made{seen.size};

        made.clear({{0, 0}, seen.size});

        if (picture_->held()) {
            const talcite::ui::Size wants = picture_->wants(given);
            const talcite::ui::Area where{{(given.wide - wants.wide) / 2, (given.high - wants.high) / 2}, wants};
            const talcite::ui::Area part = talcite::ui::Area::crossed(seen, where);

            made.draw(picture_->render(where, part - where.at), part.at - seen.at);

            return made;
        }

        (void)picture_->render({{0, 0}, {0, 0}}, {{0, 0}, {0, 0}});

        if (given.wide < 2 || given.high < 2) return made;

        const talcite::ui::Skin& how = skin();
        const talcite::Style look = how.style("twa.candidates.frame");
        const talcite::ui::Lines lines = how.lines(talcite::ui::Border::thin);
        const auto put = [&](int x, int y, char32_t one) { made.put({x - seen.at.x, y - seen.at.y}, one, look); };

        for (int x = 1; x < given.wide - 1; ++x) {
            put(x, 0, lines.across);
            put(x, given.high - 1, lines.across);
        }

        for (int y = 1; y < given.high - 1; ++y) {
            put(0, y, lines.upright);
            put(given.wide - 1, y, lines.upright);
        }

        put(0, 0, lines.upper_left);
        put(given.wide - 1, 0, lines.upper_right);
        put(0, given.high - 1, lines.lower_left);
        put(given.wide - 1, given.high - 1, lines.lower_right);

        const int top = (given.high - static_cast<int>(said_.size())) / 2;

        for (std::size_t at = 0; at < said_.size(); ++at) {
            const int wide = talcite::measured(said_[at]).wide;

            made.put({std::max((given.wide - wide) / 2, 1) - seen.at.x, top + static_cast<int>(at) - seen.at.y}, said_[at], look);
        }

        return made;
    }

private:
    std::shared_ptr<talcite::ui::Image> picture_;
    std::vector<std::string> said_;
    talcite::ui::Size size_;
};

// The words of the frame, wrapped to lines no wider than `wide`.
std::vector<std::string> framed(const std::string& text, int wide) {
    std::vector<std::string> made;
    std::string line;

    std::size_t at = 0;

    while (at < text.size()) {
        const std::size_t end = text.find(' ', at);
        const std::string word = text.substr(at, end == std::string::npos ? std::string::npos : end - at);

        if (!line.empty() && talcite::measured(line + " " + word).wide > wide) {
            made.push_back(line);
            line.clear();
        }

        line += (line.empty() ? "" : " ") + word;

        if (end == std::string::npos) break;

        at = end + 1;
    }

    if (!line.empty()) made.push_back(line);

    return made;
}

// The text laid out in lines of at most `wide` cells, word by word, the paragraphs kept; a word
// longer than a line is cut where the line ends.
std::string worded(std::string_view text, int wide) {
    std::string made;

    const auto cut = [wide](std::string_view word, std::string& into, int& filled) {
        std::size_t at = 0;

        while (at < word.size()) {
            const std::size_t next = talcite::cluster_after(word, at);
            const std::string_view letter = word.substr(at, next - at);
            const int much = talcite::measured(letter).wide;

            if (filled > 0 && filled + much > wide) {
                into += '\n';
                filled = 0;
            }

            into += letter;
            filled += much;
            at = next;
        }
    };

    std::size_t from = 0;

    while (from <= text.size()) {
        const std::size_t end = text.find('\n', from);
        const std::string_view paragraph = text.substr(from, end == std::string_view::npos ? std::string_view::npos : end - from);

        int filled = 0;
        std::size_t at = 0;

        while (at < paragraph.size()) {
            const std::size_t space = paragraph.find(' ', at);
            const std::string_view word = paragraph.substr(at, space == std::string_view::npos ? std::string_view::npos : space - at);
            const int much = talcite::measured(word).wide;

            if (!word.empty()) {
                if (filled > 0 && filled + 1 + much > wide) {
                    made += '\n';
                    filled = 0;
                } else if (filled > 0) {
                    made += ' ';
                    ++filled;
                }

                if (much > wide)
                    cut(word, made, filled);
                else {
                    made += word;
                    filled += much;
                }
            }

            if (space == std::string_view::npos) break;

            at = space + 1;
        }

        if (end == std::string_view::npos) break;

        made += '\n';
        from = end + 1;
    }

    return made;
}

// The description: a page of text laid out word by word for the width it gets (the page itself
// would break the lines anywhere, as a file viewer must), whose page keys can also come from the
// list beside it. The column at the right edge stays for the scrollbar.
class Story final : public talcite::ui::Viewer {
public:
    // A page with a scrollbar when the text is longer than the window.
    Story() : talcite::ui::Viewer(talcite::ui::ScrollShape{.scrollbar = true, .needed = true}) {}

    // Sets the text; the same text leaves the page where it was scrolled to.
    void told(std::string text) {
        if (text == text_ && laid_ >= 0) return;

        text_ = std::move(text);
        laid_ = -1;
    }

    // Scrolls as the key would with the page in the focus: PageUp and PageDown a window's height.
    bool paged(talcite::ui::KeyEvent& what) { return handle(what); }

protected:
    // Lays the text out again for a new width, then draws the page.
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override {
        const int wide = std::max(given.wide - 1, 1);

        if (wide != laid_) {
            laid_ = wide;

            hold(talcite::bytes(text_.empty() ? std::string{" "} : worded(text_, wide)));
        }

        return talcite::ui::Viewer::paint(given, seen);
    }

private:
    std::string text_;
    int laid_ = -1;
};

// The list: a table whose PageUp and PageDown scroll the description beside it rather than the
// list, which shows all its rows anyway (`story`).
class Listing final : public talcite::ui::Table {
public:
    // A table without a heading, with a scrollbar.
    Listing() : talcite::ui::Table(talcite::ui::TableShape{.heading = false, .scrollbar = true}) {}

    // The page the page keys go to.
    void story(std::weak_ptr<Story> given) { story_ = std::move(given); }

    // The skin the list is drawn in, for the rows, which carry glyphs of the skin.
    [[nodiscard]] const talcite::ui::Skin& worn() const { return skin(); }

protected:
    // PageUp and PageDown without modifiers to the description; the rest as in any table.
    bool handle(talcite::ui::KeyEvent& what) override {
        const talcite::ui::Code code = what.key().code();

        if ((code == talcite::ui::Code::pageup || code == talcite::ui::Code::pagedown) && what.key().mods() == talcite::ui::Mods{})
            if (const std::shared_ptr<Story> page = story_.lock()) return page->paged(what);

        return talcite::ui::Table::handle(what);
    }

private:
    std::weak_ptr<Story> story_;
};

// Whoever lays the card out for the height it gets.
class Carding {
public:
    virtual void laid(int high) = 0;

protected:
    ~Carding() = default;
};

// The card: a column that has its content laid out anew whenever its height changes, before it
// draws it. How many facts stand beside the poster, and how large the poster is, depend on the
// height, which only the layout knows.
class Card final : public talcite::ui::Column {
public:
    // A card laid out by `owner`.
    explicit Card(Carding& owner) : owner_(owner) {}

protected:
    // Lays the content out for a new height, then draws it.
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override {
        if (given.high != high_) {
            high_ = given.high;

            owner_.laid(high_);
        }

        return talcite::ui::Column::paint(given, seen);
    }

private:
    Carding& owner_;
    int high_ = -1;
};

}

struct CandidatesDialog::Held final : Carding {
    // A line of the list: a heading, a candidate, the empty line before the offers, the offers'
    // heading, an offer.
    struct Line {
        enum class Kind : std::uint8_t { heading, candidate, gap, aside, offer };

        Kind kind = Kind::heading;
        std::size_t at = 0;
    };

    // A poster that came: the picture for the card, and the file as it came, already checked as a
    // picture, for whoever takes the candidate.
    struct Pictured {
        talcite::Figure figure;
        talcite::Bytes bytes;
    };

    shelf::Identity wanted;
    shelf::Search search;
    std::vector<shelf::Ranked> candidates;
    std::vector<Offer> offers;

    // The list came from a link: its one candidate is as certain as the person's word.
    bool pointed = false;

    std::shared_ptr<talcite::ui::Field> title;
    std::shared_ptr<talcite::ui::Field> year;
    std::shared_ptr<Listing> table;
    std::shared_ptr<Placard> placard;
    std::shared_ptr<talcite::ui::Column> facts;
    std::shared_ptr<Story> story;
    std::shared_ptr<talcite::ui::Span> status;
    std::shared_ptr<talcite::ui::Button> pick;

    std::vector<Line> lines;

    // What the window has to say in the line of hints, until the cursor moves.
    std::optional<std::string> message;

    talcite::Seam<talcite::ImageProvider> images;
    std::map<std::string, std::optional<Pictured>> posters;
    std::optional<std::string> posting;
    std::optional<talcite::Promise<void>> picturing;

    std::map<std::string, shelf::Candidate> details;
    std::map<std::string, std::string> refusals;
    std::optional<std::string> fetching;
    std::optional<talcite::Promise<void>> detailing;
    std::optional<talcite::Promise<void>> seeking;

    // Whether the cursor has rested where it stands (`resting`), and the wait for it.
    bool rested = true;
    talcite::ui::Timer waiting;

    // The first focus inside the window goes to the list, since that is what it is opened for.
    bool opening = true;

    // The line the cursor stood on before, to tell which way it went past a heading.
    std::optional<std::size_t> last;

    std::optional<Answer> answer;

    // Alive while the window is: an answer from the pool that reaches the loop after the window
    // closed finds it expired and touches nothing.
    std::shared_ptr<int> life = std::make_shared<int>(0);

    // What stands in the window under the list and the card, for their height (what stands above
    // them the column has taken from the room already).
    std::vector<std::weak_ptr<talcite::ui::Node>> below;

    // The height the card got in the last layout; nothing before the first.
    int high = 0;

    // The lines of the list: the heading, the candidates, and the offers under a heading of their
    // own.
    void lined() {
        lines.clear();
        lines.push_back(Line{Line::Kind::heading, 0});

        for (std::size_t at = 0; at < candidates.size(); ++at) lines.push_back(Line{Line::Kind::candidate, at});

        if (offers.empty()) return;

        lines.push_back(Line{Line::Kind::gap, 0});
        lines.push_back(Line{Line::Kind::aside, 0});

        for (std::size_t at = 0; at < offers.size(); ++at) lines.push_back(Line{Line::Kind::offer, at});
    }

    // Whether the cursor may stand on a line.
    [[nodiscard]] bool standing(std::size_t row) const {
        return row < lines.size() && (lines[row].kind == Line::Kind::candidate || lines[row].kind == Line::Kind::offer);
    }

    // Whether the list holds films and series together, as a search for both kinds gives them: then
    // every candidate's row says which it is.
    [[nodiscard]] bool mixed() const {
        bool films = false;
        bool shows = false;

        for (const shelf::Ranked& one : candidates) {
            films = films || one.candidate.card.identity.kind == shelf::Kind::movie;
            shows = shows || one.candidate.card.identity.kind == shelf::Kind::series;
        }

        return films && shows;
    }

    // The columns of the list: the title, the kind when the list is mixed (`mixed`), as wide as the
    // longer of the two words, the year and the dots.
    void columned() {
        const Lang& said = Lang::instance();

        std::vector<talcite::ui::TableColumn> made{talcite::ui::TableColumn{{}, 0, talcite::ui::Justify::left}};

        if (mixed())
            made.push_back(talcite::ui::TableColumn{
                {}, std::max(talcite::width(said.get("kind", "movie")), talcite::width(said.get("kind", "series"))), talcite::ui::Justify::left});

        made.push_back(talcite::ui::TableColumn{{}, 4, talcite::ui::Justify::right});
        made.push_back(talcite::ui::TableColumn{{}, 4, talcite::ui::Justify::left});

        table->columns(std::move(made));
    }

    // The confidence of a candidate as the window shows it: full for one a link pointed at.
    [[nodiscard]] shelf::Confidence level_of(const shelf::Ranked& one) const {
        return pointed ? shelf::Confidence::full : shelf::confidence(one);
    }

    // The row of a line, in the skin of the window.
    [[nodiscard]] talcite::ui::TableRow row_of(const Line& one, const talcite::ui::Skin& skin) const {
        const Lang& said = Lang::instance();

        switch (one.kind) {
            case Line::Kind::heading:
                return {talcite::ui::TableCell{pointed ? said.get("candidates", "pointed")
                                                       : filled(said.get("candidates", "found"), {std::to_string(candidates.size())}),
                                               "twa.candidates.heading", true}};
            case Line::Kind::gap: return {talcite::ui::TableCell{" ", {}, true}};
            case Line::Kind::aside: return {talcite::ui::TableCell{said.get("candidates", "aside"), "twa.candidates.aside", true}};
            case Line::Kind::offer:
                return {talcite::ui::TableCell{" " + offers[one.at].text, "twa.candidates.offer", true, talcite::ui::Elide::right}};
            case Line::Kind::candidate: break;
        }

        const shelf::Ranked& ranked = candidates[one.at];
        const shelf::Identity& identity = ranked.candidate.card.identity;
        const shelf::Confidence level = level_of(ranked);

        talcite::ui::TableRow made{talcite::ui::TableCell{" " + identity.title, {}, false, talcite::ui::Elide::right}};

        if (mixed()) made.push_back(talcite::ui::TableCell{said.get("kind", shelf::nature(identity.kind).name), "twa.candidates.year"});

        made.push_back(talcite::ui::TableCell{identity.years.from ? std::to_string(*identity.years.from) : std::string{}, "twa.candidates.year"});
        made.push_back(talcite::ui::TableCell{dotted(level, skin), std::string{"twa.confidence."} + confident(level) + ".dots"});

        return made;
    }

    // The index of the candidate under the cursor, or nothing.
    [[nodiscard]] std::optional<std::size_t> current() const {
        const std::optional<std::size_t> at = table->which();

        if (!at || *at >= lines.size() || lines[*at].kind != Line::Kind::candidate) return std::nullopt;

        return lines[*at].at;
    }

    // Whether the cursor stands on the candidate of this key (`keyed`).
    [[nodiscard]] bool under(const std::string& key) const {
        const std::optional<std::size_t> now = current();

        return now && keyed(candidates[*now].candidate) == key;
    }

    // The index of the offer under the cursor, or nothing.
    [[nodiscard]] std::optional<std::size_t> offered() const {
        const std::optional<std::size_t> at = table->which();

        if (!at || *at >= lines.size() || lines[*at].kind != Line::Kind::offer) return std::nullopt;

        return lines[*at].at;
    }

    // The candidate under the cursor as far as the window knows it: with its details once they
    // came.
    [[nodiscard]] const shelf::Candidate* known(std::size_t at) const {
        const shelf::Candidate& one = candidates[at].candidate;

        if (const auto found = details.find(keyed(one)); found != details.end()) return &found->second;

        return &one;
    }

    // Fills the list again, on opening and after a search; the cursor goes to the first candidate,
    // or to the first offer when there is none.
    void listed() {
        lined();
        columned();

        const std::vector<Line> all = lines;

        table->source(
            [this](std::size_t from, std::size_t most) {
                std::vector<talcite::ui::TableRow> made;

                for (std::size_t at = from; at < lines.size() && made.size() < most; ++at) made.push_back(row_of(lines[at], table->worn()));

                return made;
            },
            all.size());

        for (std::size_t row = 0; row < all.size(); ++row)
            if (standing(row)) {
                table->which(row);

                break;
            }

        // The heading stays in view: before the first frame the table does not know its height
        // and would scroll the cursor's row to its top.
        table->first(0);

        last = table->which();

        pick->enabled(current().has_value() || offered().has_value());
    }

    // The page holds the text; the same text leaves it where the person scrolled it.
    void storied(const std::string& text) { story->told(text); }

    // The line of hints: what the window has to say, else the keys of what has the focus.
    void hinted() {
        const Lang& said = Lang::instance();

        if (message) {
            status->text(*message);

            return;
        }

        if (story->focused())
            status->text(said.get("candidates", "reading"));
        else if (offered())
            status->text(said.get("candidates", "offering"));
        else
            status->text(said.get("candidates", "keys"));
    }

    // The size of the poster's place for a card in a room of `high` rows, by the screen's cells:
    // 2:3 for a film or series, square for an album's cover.
    [[nodiscard]] talcite::ui::Size placed(int high, bool album) const {
        if (!images.bound()) return {};

        const double shape = cell_shape(*table);
        const int poster = poster_high(high);
        const int wide = std::max(static_cast<int>(poster * shape * 2.0 / 3.0 + 0.5), 4);

        return album ? talcite::ui::Size{wide, std::max(static_cast<int>(wide / shape + 0.5), 2)} : talcite::ui::Size{wide, poster};
    }

    // The facts of the card: each a line in its role, and the end of a line that stands for an
    // address a link to it (`twa.link`), so that a click opens the source's page.
    void facted(const std::vector<Fact>& these) {
        facts->children().clear();

        for (const Fact& one : these) {
            const auto line = std::make_shared<talcite::ui::Span>(one.text.empty() ? std::string{" "} : one.text);

            if (!one.role.empty()) line->role(one.role);

            if (!one.address.empty() && one.from < one.text.size())
                line->marks().add(talcite::ui::Mark{0, one.from, one.text.size(), "twa.link", one.address});

            facts->children().add(line);
        }

        if (!facts->children().empty()) dynamic_cast<talcite::ui::Span&>(*facts->children()[0]).wrapped(true);
    }

    // The card of what stands under the cursor: an offer says what it does; a candidate shows its
    // poster (or its frame), its facts and its description, as much as the window knows of it so
    // far. The room's height decides how many facts there are room for beside the poster.
    void carded(int high) {
        const Lang& said = Lang::instance();

        if (const std::optional<std::size_t> at = offered()) {
            placard->sized({});
            facted({{"twa.candidates.title", offers[*at].text}});
            storied(offers[*at].about);

            return;
        }

        const std::optional<std::size_t> at = current();

        if (!at) {
            placard->sized({});
            facted({});
            storied(candidates.empty() ? said.get("candidates", "empty") : std::string{});

            return;
        }

        const shelf::Candidate& one = *known(*at);
        const shelf::Card& card = one.card;
        const shelf::Identity& identity = card.identity;
        const bool album = identity.kind == shelf::Kind::album;
        const std::string key = keyed(candidates[*at].candidate);

        placard->sized(placed(high, album));

        if (placard->size().wide > 0) {
            const std::string word = said.get("candidates", "frame", album ? "cover" : "poster");
            const int inside = placard->size().wide - 2;

            if (const auto found = posters.find(key); found != posters.end()) {
                if (found->second)
                    placard->shown(found->second->figure);
                else
                    placard->waiting(framed(said.get("candidates", "frame", album ? "coverless" : "posterless"), inside));
            } else if (!shelf::picturable(search, one)) {
                placard->waiting(framed(said.get("candidates", "frame", album ? "coverless" : "posterless"), inside));
            } else {
                std::vector<std::string> lines = framed(word, inside);

                lines.push_back("…");

                placard->waiting(std::move(lines));
            }
        }

        const bool rich = poster_high(high) >= 9;

        std::vector<Fact> these{{"twa.candidates.title", identity.title}};

        std::vector<std::string> facts_line;

        if (album && !identity.by.empty()) facts_line.push_back(identity.by);

        if (const std::string* original = card.description.get<std::string>(shelf::Trait::original); original != nullptr && *original != identity.title)
            facts_line.push_back(*original);

        if (identity.years.from) {
            std::string years = std::to_string(*identity.years.from);

            if (identity.years.to && *identity.years.to != *identity.years.from) years += "–" + std::to_string(*identity.years.to);

            facts_line.push_back(years);
        }

        // A film or a series says which it is, and a series how many episodes its source counts.
        if (identity.kind == shelf::Kind::movie || identity.kind == shelf::Kind::series)
            facts_line.push_back(said.get("kind", shelf::nature(identity.kind).name));

        if (identity.kind == shelf::Kind::series && !one.seasons.empty()) {
            int episodes = 0;

            for (const auto& [season, count] : one.seasons) episodes += count;

            facts_line.push_back(filled(said.counted(static_cast<std::uint64_t>(episodes), "candidates", "episodes"), {std::to_string(episodes)}));
        }

        if (const auto* runtime = card.description.get<std::chrono::minutes>(shelf::Trait::runtime))
            facts_line.push_back(filled(said.get("candidates", "minutes"), {std::to_string(runtime->count())}));

        std::string joined;

        for (const std::string& part : facts_line) joined += (joined.empty() ? "" : " · ") + part;

        if (!joined.empty()) these.emplace_back("twa.candidates.facts", joined);

        if (const auto* directors = card.description.get<std::vector<std::string>>(shelf::Trait::director); directors != nullptr && !directors->empty())
            these.emplace_back(std::string{}, filled(said.get("candidates", "directed"), {listed_of(*directors, 3)}));

        if (rich)
            if (const auto* cast = card.description.get<std::vector<shelf::Actor>>(shelf::Trait::cast); cast != nullptr && !cast->empty()) {
                std::vector<std::string> names;

                for (const shelf::Actor& each : *cast) names.push_back(each.name);

                these.emplace_back(std::string{}, listed_of(names, 3));
            }

        if (album)
            if (const auto* label = card.description.get<std::vector<std::string>>(shelf::Trait::label); label != nullptr && !label->empty())
                these.emplace_back("twa.candidates.facts", listed_of(*label, 2));

        if (const auto* genres = card.description.get<std::vector<std::string>>(shelf::Trait::genre); genres != nullptr && !genres->empty())
            these.emplace_back("twa.candidates.facts", listed_of(*genres, 4));

        if (rich)
            if (const auto* country = card.description.get<std::vector<std::string>>(shelf::Trait::country); country != nullptr && !country->empty())
                these.emplace_back("twa.candidates.facts", listed_of(*country, 3));

        these.emplace_back(std::string{}, std::string{});

        // A link to a series where a film is looked for, or the other way round: taken, and said.
        const bool screen = identity.kind == shelf::Kind::movie || identity.kind == shelf::Kind::series;
        const bool looked = wanted.kind == shelf::Kind::movie || wanted.kind == shelf::Kind::series;

        if (screen && looked && identity.kind != wanted.kind)
            these.emplace_back("twa.candidates.warning", said.get("candidates", "unlike", identity.kind == shelf::Kind::series ? "series" : "movie"));

        const shelf::Confidence level = level_of(candidates[*at]);
        const std::string word = said.get("plan", "confidence", confident(level));

        // From a link the dots would only repeat that the person pointed at it.
        these.emplace_back(std::string{"twa.candidates.sure."} + confident(level),
                           pointed ? filled(said.get("candidates", "linked_sure"), {word})
                                   : filled(said.get("candidates", "sure"), {word}) + " " + dotted(level, table->worn()));

        const std::vector<shelf::Origin> whence = shelf::origins(search, one);

        // The source and the address of its entry, which the line shows without the scheme and
        // leads to in full.
        if (!whence.empty()) {
            const std::string named = said.get("sources", whence.front().source);
            const std::string& address = whence.front().address;

            if (address.empty()) these.emplace_back("twa.hint", named);
            else these.emplace_back("twa.hint", named + "  " + shortened(address), address, named.size() + 2);
        }

        facted(these);

        std::string text;

        if (const std::string* plot = card.description.get<std::string>(shelf::Trait::plot); plot != nullptr && !plot->empty())
            text = *plot;
        else if (const std::string* outline = card.description.get<std::string>(shelf::Trait::outline); outline != nullptr && !outline->empty())
            text = *outline;

        if (const auto refused = refusals.find(key); refused != refusals.end())
            text += (text.empty() ? "" : "\n\n") + refused->second;
        else if (!details.contains(key) && text.empty() && !search.sources.empty())
            text = said.get("candidates", "fetching");

        storied(text);
    }

    // The card of what stands under the cursor, in the height the card got (before the first frame,
    // the least it gets), and the line of hints.
    void shown() {
        carded(high > 0 ? high : lowest);
        hinted();
    }

    // The card got a new height in the layout: the poster's size and the facts beside it follow.
    void laid(int given) override {
        high = given;

        carded(high);
    }

    // The details and the poster of the candidate under the cursor, once the cursor rests on it and
    // when the window does not have them yet, each only while nothing of its kind is on its way.
    // What comes goes to the window's memory, and onto the card when the cursor is still there;
    // then the asking goes on, for wherever the cursor rests by then. An asking that was cancelled
    // leaves nothing behind; it is not repeated at once, so the asking goes on only when the cursor
    // rests elsewhere, and the next rest on that candidate asks again.
    void asked() {
        if (!rested) return;

        const std::optional<std::size_t> at = current();

        if (!at) return;

        const shelf::Candidate& one = candidates[*at].candidate;
        const std::string key = keyed(one);

        if (!fetching && !details.contains(key) && !refusals.contains(key) && !search.sources.empty()) {
            fetching = key;

            detailing.emplace(shelf::detailed(search, one)
                                  .outcome()
                                  .here()
                                  .then([this, alive = std::weak_ptr<int>{life}, key](talcite::Outcome<shelf::Candidate> got) {
                                      if (alive.expired()) return;

                                      fetching.reset();

                                      if (got.cancelled()) {
                                          if (!under(key)) asked();

                                          return;
                                      }

                                      if (got.ok())
                                          details[key] = std::move(got).value();
                                      else
                                          faulted(got.error(), [this, &key](const std::exception& why) {
                                              refusals[key] = troubled(why, Lang::instance());
                                          });

                                      shown();
                                      asked();
                                  }));
        }

        const shelf::Candidate& now = *known(*at);

        if (placard->size().wide == 0 || posting || posters.contains(key) || !shelf::picturable(search, now)) return;

        posting = key;

        const talcite::Seam<talcite::ImageProvider> decoder = images;

        picturing.emplace(shelf::posted(search, now)
                              .then([decoder](talcite::Bytes got) {
                                  (void)shelf::proven(got, decoder);

                                  talcite::Figure figure = talcite::figured(got, decoder);

                                  return Pictured{std::move(figure), std::move(got)};
                              })
                              .outcome()
                              .here()
                              .then([this, alive = std::weak_ptr<int>{life}, key](talcite::Outcome<Pictured> got) {
                                  if (alive.expired()) return;

                                  posting.reset();

                                  if (got.cancelled()) {
                                      if (!under(key)) asked();

                                      return;
                                  }

                                  if (got.ok()) {
                                      posters[key] = std::move(got).value();
                                  } else {
                                      posters[key] = std::nullopt;

                                      // Trouble with the source, a TLS handshake with a reason
                                      // included, is said as for the details, while the cursor
                                      // stands there; a file that came but is no picture leaves
                                      // only the frame to say it.
                                      faulted(got.error(), [this, &key](const std::exception& why) {
                                          if (under(key) && (dynamic_cast<const shelf::SourceTrouble*>(&why) != nullptr ||
                                                             shelf::insecure(why) != nullptr))
                                              message = troubled(why, Lang::instance());
                                      });
                                  }

                                  shown();
                                  asked();
                              }));
    }

    // The cursor moved: past a heading it goes on to the nearest candidate or offer in the
    // direction it came from (and the other way when there is none), the card follows at once with
    // what the window knows, and the asking waits for the cursor to rest (`resting`).
    void moved() {
        if (const std::optional<std::size_t> at = table->which(); at && !standing(*at)) {
            const bool down = !last || *at >= *last;

            // The nearest line to stand on the way the cursor went, else the nearest the other way.
            const auto nearest = [this, at](bool forth) -> std::optional<std::size_t> {
                for (std::size_t step = 1; step <= lines.size(); ++step) {
                    if (!forth && step > *at) break;

                    const std::size_t row = forth ? *at + step : *at - step;

                    if (standing(row)) return row;
                }

                return std::nullopt;
            };

            if (const std::optional<std::size_t> to = nearest(down) ? nearest(down) : nearest(!down)) table->which(*to);
        }

        last = table->which();
        message.reset();
        pick->enabled(current().has_value() || offered().has_value());

        shown();

        rested = false;
        waiting.stop();

        talcite::ui::Root* top = table->root();

        if (top == nullptr) {
            rested = true;
            asked();

            return;
        }

        waiting = top->schedule().after(resting, [this, alive = std::weak_ptr<int>{life}] {
            if (alive.expired()) return;

            rested = true;
            asked();
        });
    }

    // A new list in the window, from a search or a link: the cursor on its first candidate, and
    // the asking at once, as on opening.
    void refilled(std::vector<shelf::Ranked> found, bool from_link) {
        candidates = std::move(found);

        // What a link pointed at comes with its details already (`shelf::followed`); an earlier
        // refusal of them, or of the poster, is over, so the poster is asked for again.
        if (from_link)
            for (const shelf::Ranked& one : candidates) {
                const std::string key = keyed(one.candidate);

                details[key] = one.candidate;
                refusals.erase(key);

                if (const auto failed = posters.find(key); failed != posters.end() && !failed->second) posters.erase(failed);
            }

        pointed = from_link;
        year->enabled(!from_link);
        listed();
        rested = true;
        waiting.stop();

        shown();
        asked();
    }

    // A search: a link shows what it points at; anything else is a title, with the year from its
    // field and the kind (and the performer) from what was searched for at the start. A year that
    // is not a number stops the search with a sentence; an empty one means no year. A new search
    // ends the one before it, also when it stops at the year; one that was cancelled ends with
    // nothing said.
    void sought() {
        const Lang& said = Lang::instance();
        const std::string text = title->text();

        seeking.reset();

        message = said.get("candidates", "searching");

        if (shelf::linkish(text)) {
            hinted();

            seeking.emplace(shelf::followed(search, text, wanted.kind)
                                .outcome()
                                .here()
                                .then([this, alive = std::weak_ptr<int>{life}](talcite::Outcome<std::optional<std::vector<shelf::Ranked>>> got) {
                                    if (alive.expired()) return;

                                    const Lang& words = Lang::instance();

                                    if (got.cancelled()) {
                                        message.reset();
                                        shown();

                                        return;
                                    }

                                    if (!got.ok()) {
                                        faulted(got.error(), [this](const std::exception& why) { message = troubled(why, Lang::instance()); });
                                        shown();

                                        return;
                                    }

                                    std::optional<std::vector<shelf::Ranked>> found = std::move(got).value();

                                    if (!found) {
                                        message = words.get("candidates", "unlinked");
                                    } else if (found->empty()) {
                                        message = words.get("candidates", "unknown");
                                    } else {
                                        const std::string source = found->front().candidate.source;

                                        refilled(std::move(*found), true);

                                        message = filled(words.get("candidates", "linked"), {words.get("sources", source)});
                                    }

                                    shown();
                                }));

            return;
        }

        shelf::Identity asking;

        asking.kind = wanted.kind;
        asking.by = wanted.by;
        asking.title = text;

        if (const std::string& typed = year->text(); !typed.empty()) {
            int number = 0;

            const auto [end, why] = std::from_chars(typed.data(), typed.data() + typed.size(), number);

            if (why != std::errc{} || end != typed.data() + typed.size()) {
                message = said.get("candidates", "badyear");
                hinted();

                return;
            }

            asking.years.from = number;
        }

        hinted();

        seeking.emplace(shelf::sought(search, asking)
                            .outcome()
                            .here()
                            .then([this, alive = std::weak_ptr<int>{life}](talcite::Outcome<std::vector<shelf::Ranked>> got) {
                                if (alive.expired()) return;

                                message.reset();

                                if (got.ok()) {
                                    refilled(std::move(got).value(), false);

                                    return;
                                }

                                if (!got.cancelled())
                                    faulted(got.error(), [this](const std::exception& why) { message = troubled(why, Lang::instance()); });

                                shown();
                            }));
    }
};

// Builds the window for choosing among `candidates` for `wanted`, with the `offers` under them. The
// search field is there only when the program has sources, a poster's place only with an image
// decoder too, and the None button only without offers.
CandidatesDialog::CandidatesDialog(shelf::Identity wanted, std::vector<shelf::Ranked> candidates, shelf::Search search,
                                   talcite::Seam<talcite::ImageProvider> images, std::vector<Offer> offers)
    : Hooked<talcite::ui::Form>(filled(Lang::instance().get("candidates", "title"), {entitled(wanted)})),
      kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.wanted = wanted;
    kept.search = std::move(search);
    kept.candidates = std::move(candidates);
    kept.offers = std::move(offers);
    kept.images = kept.search.sources.empty() ? talcite::Seam<talcite::ImageProvider>{} : std::move(images);

    // An empty list of sources means nobody is asked, so there is nothing to search with, links
    // included.
    const bool searchable = !kept.search.sources.empty();

    // The search field takes what the row leaves after the year.
    if (searchable) {
        kept.title = std::make_shared<talcite::ui::Field>(1, wanted.title);
        kept.year = std::make_shared<talcite::ui::Field>(yearly, wanted.years.from ? std::to_string(*wanted.years.from) : std::string{});

        const auto label = std::make_shared<talcite::ui::Span>(said.get("candidates", "year"));
        const int beside = talcite::measured(said.get("candidates", "year")).wide + yearly + 2;

        const auto stretched = std::make_shared<talcite::ui::Box>([beside](talcite::ui::Size room) {
            return talcite::ui::Size{std::max(room.wide - beside, 8), 1};
        });

        stretched->children().add(kept.title);

        const auto row = std::make_shared<talcite::ui::Row>(1);

        row->children().add(std::make_shared<talcite::ui::Span>(said.get("candidates", "wanted")));
        row->children().add(stretched);
        row->children().add(label);
        row->children().add(kept.year);

        body()->children().add(row);
        body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    }

    kept.table = std::make_shared<Listing>();

    kept.placard = std::make_shared<Placard>();
    kept.facts = std::make_shared<talcite::ui::Column>();

    kept.story = std::make_shared<Story>();
    kept.story->role("twa.normal");

    kept.table->story(kept.story);

    const Held* mine = &kept;

    // The list and the card side by side, as tall as the room leaves after what stands under them,
    // within reason, and as wide as the screen allows up to `widest`.
    const auto both = std::make_shared<talcite::ui::Box>([mine](talcite::ui::Size room) {
        int under = 0;

        for (const std::weak_ptr<talcite::ui::Node>& one : mine->below)
            if (const std::shared_ptr<talcite::ui::Node> node = one.lock()) under += node->wants(room).high;

        return talcite::ui::Size{std::min(room.wide, widest), std::clamp(room.high - under, lowest, tallest)};
    });

    const auto listing = std::make_shared<talcite::ui::Box>([](talcite::ui::Size room) {
        return talcite::ui::Size{listed_wide(room.wide), room.high};
    });

    listing->children().add(kept.table);

    const auto top = std::make_shared<talcite::ui::Row>(2);

    top->children().add(kept.placard);
    top->children().add(kept.facts);

    const auto card = std::make_shared<Card>(kept);

    card->children().add(top);
    card->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));
    card->children().add(kept.story);

    const auto sides = std::make_shared<talcite::ui::Row>(1);

    sides->children().add(listing);
    sides->children().add(std::make_shared<Rule>());
    sides->children().add(card);

    both->children().add(sides);
    body()->children().add(both);

    const auto apart = std::make_shared<talcite::ui::Span>(std::string{" "});

    body()->children().add(apart);
    kept.below.push_back(apart);

    kept.status = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.status->role("twa.hint");
    kept.status->wrapped(true);
    body()->children().add(kept.status);
    kept.below.push_back(kept.status);

    kept.pick = buttoned_as(*this, said, "pick");

    std::shared_ptr<talcite::ui::Button> none;

    if (kept.offers.empty()) none = buttoned_as(*this, said, "none");

    std::shared_ptr<talcite::ui::Button> seek;

    if (searchable) seek = buttoned_as(*this, said, "search");

    const auto cancel = buttons().add(said.get("dialog", "cancel", "text"));

    if (std::size_t at = 0; !said.get("dialog", "cancel", "key").empty())
        cancel->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("dialog", "cancel", "key"), at)});

    kept.pick->primary(true);

    kept.listed();

    keep(kept.table->on<talcite::ui::ScrollEvent>([this](talcite::ui::ScrollEvent&) {
        kept_->moved();

        return false;
    }));

    // The first focus inside the window goes to the list, since that is what it is opened for; then
    // the hint follows the focus, as the page has keys of its own.
    keep(on<talcite::ui::FocusEvent>([this](talcite::ui::FocusEvent&) {
        Held& held = *kept_;

        if (held.opening) {
            talcite::ui::Root* top = root();
            talcite::ui::Node* now = top != nullptr ? top->focused_node() : nullptr;

            if (now != nullptr && now != this) {
                held.opening = false;

                if (now != held.table.get()) held.table->focus();
            }
        }

        held.hinted();

        return false;
    }));

    const auto picked = [this] {
        Held& held = *kept_;

        if (const std::optional<std::size_t> offer = held.offered()) {
            Answer made;

            made.kind = Answer::Kind::offered;
            made.candidates = held.candidates;
            made.chosen = *offer;

            held.answer = std::move(made);

            const auto keeping = shared_from_this();

            close();

            return;
        }

        const std::optional<std::size_t> at = held.current();

        if (!at) return;

        Answer made;

        made.kind = Answer::Kind::picked;
        made.candidates = held.candidates;
        made.chosen = *at;

        const std::string key = keyed(held.candidates[*at].candidate);

        if (const auto found = held.details.find(key); found != held.details.end()) made.detail = found->second;

        if (const auto found = held.posters.find(key); found != held.posters.end() && found->second)
            made.poster = found->second->bytes;

        held.answer = std::move(made);

        const auto keeping = shared_from_this();

        close();
    };

    keep(kept.table->on<talcite::ui::KeyEvent>([picked](talcite::ui::KeyEvent& what) {
        if (what.key().code() != talcite::ui::Code::enter) return false;

        picked();

        return true;
    }));

    keep(kept.pick->on<talcite::ui::PickEvent>([picked](talcite::ui::PickEvent&) {
        picked();

        return true;
    }));

    if (none)
        keep(none->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            Answer made;

            made.kind = Answer::Kind::none;
            made.candidates = kept_->candidates;

            kept_->answer = std::move(made);

            const auto keeping = shared_from_this();

            close();

            return true;
        }));

    if (seek)
        keep(seek->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            kept_->sought();

            return true;
        }));

    // Enter in a search field searches; the fields are in the window only when there are sources.
    keep(on<talcite::ui::SubmitEvent>([this](talcite::ui::SubmitEvent&) {
        if (kept_->title) kept_->sought();

        return true;
    }));

    // A link pasted into the search field searches at once: there is nothing to add to it.
    if (kept.title)
        keep(kept.title->on<talcite::ui::PasteEvent>([this](talcite::ui::PasteEvent&) {
            if (shelf::linkish(kept_->title->text())) kept_->sought();

            return false;
        }));

    keep(cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto keeping = shared_from_this();

        close();

        return true;
    }));

    keep(escapable(*this));
    keep(helpful(*this, "candidates"));

    // The card of the first candidate at once, and its details and poster without waiting: the
    // cursor stands on it from the start.
    kept.shown();
    kept.asked();
}

CandidatesDialog::~CandidatesDialog() = default;

// The user's choice, or nothing when the window was cancelled.
std::optional<CandidatesDialog::Answer> CandidatesDialog::answer() const { return kept_->answer; }

}
