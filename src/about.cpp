#include "twa/about.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/following.hpp"
#include "talcite/mark.hpp"
#include "talcite/bytes.hpp"
#include "talcite/column.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/image.hpp"
#include "talcite/pixels.hpp"
#include "talcite/promise.hpp"
#include "talcite/skin.hpp"
#include "talcite/span.hpp"
#include "twa/event.hpp"
#include "twa/lang.hpp"
#include "twa/paths.hpp"

namespace twa::ui {

namespace {

// The TMDB logo sits next to the program (or in the user directory, for anyone who wants to replace
// it) and is read only when the window opens, so it is in memory only while the window is up.
const std::filesystem::path logo_file = std::filesystem::path{"images"} / "tmdb.png";

// The logo in the window is three rows tall, its width following the image's proportions: about
// forty-five cells, less than the TMDB sentence. With sextants the letters are legible at three
// rows; in a single terminal row the logo is left as a colored stroke.
constexpr int logo_tall = 3;

// The cells between two columns of the table of sources, and between two labels of the tabs.
constexpr int columns_gap = 2;
constexpr int labels_gap = 3;

// The cells kept free at both sides of the table and of the texts that wrap, so that nothing
// touches the frame, and how far the texts of a source stand in under its name when the window is
// too narrow for the columns.
constexpr int table_side = 1;
constexpr int texts_side = 2;
constexpr int stacked_indent = 2;

// One row of the table of sources: the source's identifier (its name is under `sources` in `Lang`,
// empty for a row that goes on the row above), what it gives (under about.<page>.<data>), the
// license it states, when it states one, and its address. The license and the address are the same
// in every language, so they stand here and not in the language files.
struct Credited {
    std::string_view source;
    std::string_view data;
    std::string_view license;
    std::string_view address;
};

// The sources of films and series, in the order of the settings' list. TMDB, AniList and IMDb give
// their data on their own terms, not under a license that can be named here, so their license cell
// stays empty.
constexpr std::array<Credited, 6> films{{{"tmdb", "tmdb", "", "themoviedb.org"},
                                         {"tvmaze", "tvmaze", "CC BY-SA", "tvmaze.com"},
                                         {"anilist", "anilist", "", "anilist.co"},
                                         {"imdb", "imdb", "", "imdb.com"},
                                         {"wikidata", "wikidata", "CC0", "wikidata.org"},
                                         {"wikipedia", "wikipedia", "CC BY-SA", "wikipedia.org"}}};

// The sources of music. MusicBrainz has two rows, since its data is CC0 and its genres are
// CC BY-NC-SA. ListenBrainz passes on the tags of MusicBrainz, so its genres are CC BY-NC-SA too.
// The Cover Art Archive states no license for the covers.
constexpr std::array<Credited, 6> music{{{"musicbrainz", "musicbrainz", "CC0", "musicbrainz.org"},
                                         {"", "genres", "CC BY-NC-SA", ""},
                                         {"coverart", "coverart", "", "coverartarchive.org"},
                                         {"listenbrainz", "listenbrainz", "CC BY-NC-SA", "listenbrainz.org"},
                                         {"wikidata", "wikidata", "CC0", "wikidata.org"},
                                         {"wikipedia", "wikipedia", "CC BY-SA", "wikipedia.org"}}};

// The four texts of one row of the table, in words.
struct Cells {
    std::string source;
    std::string data;
    std::string license;
    std::string address;
};

// The widths of the four columns: the widest text of each, over both tables and the heading row,
// so the columns stand in the same place on both tabs and nothing jumps when they change. `word` is
// the widest word of the data texts, the least the data column may shrink to.
struct Ruling {
    int source = 0;
    int data = 0;
    int license = 0;
    int address = 0;
    int word = 0;
};

// A text of a row and the area it is drawn in, in the row's own cells.
struct Placed {
    talcite::ui::Node* one = nullptr;
    talcite::ui::Area where;
};

// Gives the line the text, with every address in it a link (`twa.link`).
void told(talcite::ui::Span& one, std::string text) {
    one.text(std::move(text));
    one.marks().all(talcite::ui::addressed(one.text(), "twa.link"));
}

// A line of text, drawn in `role` when one is given, with its addresses as links.
std::shared_ptr<talcite::ui::Span> spanned(const std::string& text, const char* role = nullptr) {
    const auto made = std::make_shared<talcite::ui::Span>(std::string{});

    told(*made, text);

    if (role != nullptr) made->role(role);

    return made;
}

// A line of text centered in the window, drawn in `role` when one is given.
std::shared_ptr<talcite::ui::Span> centered(const std::string& text, const char* role = nullptr) {
    const auto made = spanned(text, role);

    made->justify(talcite::ui::Justify::center);

    return made;
}

// Draws `one` in the area `where` of a parent painted for `seen`, clipped to what is seen; the way
// `talcite::ui::Stack` draws its children.
void drawn(talcite::View& made, talcite::ui::Node& one, talcite::ui::Area where, talcite::ui::Area seen) {
    const talcite::ui::Area part = talcite::ui::Area::crossed(seen, where);

    made.draw(one.render(where, part - where.at), part.at - seen.at);
}

// One child with `side` free cells to its left and right: a text that wraps does so before the
// frame, not at it.
class Margined final : public talcite::ui::Node {
public:
    // The child and the free cells on each side.
    Margined(std::shared_ptr<talcite::ui::Node> one, int side) : side_(side) { children().add(std::move(one)); }

    // The child is the only one.
    [[nodiscard]] int capacity() const override { return 1; }

    // What the child wants in the room less the sides, with the sides.
    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override {
        const talcite::ui::Size asked = children().front()->wants({std::max(0, room.wide - 2 * side_), room.high});

        return {std::min(asked.wide + 2 * side_, room.wide), asked.high};
    }

protected:
    // The child between the sides.
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override {
        talcite::View made{seen.size};

        made.clear({{0, 0}, seen.size});

        drawn(made, *children().front(), {{side_, 0}, {std::max(0, given.wide - 2 * side_), given.high}}, seen);

        return made;
    }

private:
    int side_;
};

// A centered text that wraps when the window is narrower than it, drawn in `role`, with free cells
// on both sides.
std::shared_ptr<talcite::ui::Node> flowing(const std::string& text, const char* role) {
    const auto made = centered(text, role);

    made->wrapped(true);

    return std::make_shared<Margined>(made, texts_side);
}

// The texts of a row of the table from `Lang`: the source's name, what it gives on `page`, its
// license and its address.
Cells worded(std::string_view page, const Credited& one) {
    const Lang& said = Lang::instance();

    return {one.source.empty() ? std::string{} : said.get("sources", one.source), said.get("about", page, one.data),
            std::string{one.license}, std::string{one.address}};
}

// Widens the columns of `ruling` to the texts of `row`, and the least data column to its widest
// word.
void widened(Ruling& ruling, const Cells& row) {
    ruling.source = std::max(ruling.source, talcite::measured(row.source).wide);
    ruling.data = std::max(ruling.data, talcite::measured(row.data).wide);
    ruling.license = std::max(ruling.license, talcite::measured(row.license).wide);
    ruling.address = std::max(ruling.address, talcite::measured(row.address).wide);

    for (std::size_t from = 0; from < row.data.size();) {
        const std::size_t upto = std::min(row.data.find(' ', from), row.data.size());

        ruling.word = std::max(ruling.word, talcite::measured(std::string_view{row.data}.substr(from, upto - from)).wide);

        from = upto + 1;
    }
}

// A row of the table of sources: four texts in the four columns of the ruling. With room to spare
// the row stands in the middle, the same as every other row, since they all have the same ruling,
// and a cell stays free at both of its sides. In less room only the data column gives way, and its
// text wraps to more rows, down to its widest word; the other columns hold names, licenses and
// addresses, which do not break. In a window too narrow even for that, the columns give way to
// lines: the name, under it what the source gives, then its license and its address, so every text
// stays whole and the attribution is never cut. The row of column titles then has nothing to title
// and stays empty.
class Credit final : public talcite::ui::Node {
public:
    // The row with its texts and the ruling of the table; `heading` draws the column titles.
    Credit(const Cells& texts, Ruling ruling, bool heading) : ruling_(ruling), heading_(heading) {
        source_ = spanned(texts.source, heading ? "twa.hint" : "twa.about.source");
        data_ = spanned(texts.data, heading ? "twa.hint" : nullptr);
        license_ = spanned(texts.license, heading ? "twa.hint" : "twa.about.license");
        address_ = spanned(texts.address, heading ? "twa.hint" : "twa.about.address");

        // The address stands without its scheme, as sources write it of themselves, and leads to
        // the source's page.
        if (!heading && !texts.address.empty())
            address_->marks().add(talcite::ui::Mark{0, 0, texts.address.size(), "twa.link", "https://" + texts.address});

        data_->wrapped(true);

        children().add({source_, data_, license_, address_});
    }

    // The four texts are the only children.
    [[nodiscard]] int capacity() const override { return 4; }

    // As wide as the columns, at most the room, and as high as the texts laid out in it.
    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override {
        int high = 0;

        for (const Placed& one : placed(room.wide)) high = std::max(high, one.where.at.y + one.where.size.high);

        return {std::min(natural(), room.wide), std::min(high, room.high)};
    }

protected:
    // Each text in its area from `placed`.
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override {
        talcite::View made{seen.size};

        made.clear({{0, 0}, seen.size});

        for (const Placed& one : placed(given.wide)) drawn(made, *one.one, one.where, seen);

        return made;
    }

private:
    // The width of the whole row with every column as wide as its widest text, with the free cells
    // at its sides.
    [[nodiscard]] int natural() const {
        return ruling_.source + ruling_.data + ruling_.license + ruling_.address + 3 * columns_gap + 2 * table_side;
    }

    // The least width for the columns: the data column down to its widest word.
    [[nodiscard]] int least() const { return natural() - ruling_.data + std::min(ruling_.word, ruling_.data); }

    // Where each text goes in `wide` cells: in columns while they fit, otherwise in lines.
    [[nodiscard]] std::vector<Placed> placed(int wide) const {
        return wide >= least() ? columned(wide) : stacked(wide);
    }

    // The texts side by side, a gap apart: in the middle with the full data column, or past the
    // free cell with the data column narrowed to what is left.
    [[nodiscard]] std::vector<Placed> columned(int wide) const {
        const bool roomy = wide >= natural();
        const int data = roomy ? ruling_.data : wide - (natural() - ruling_.data);
        const int high = std::max(1, data_->wants({data, talcite::ui::plenty}).high);

        std::vector<Placed> made;

        int x = roomy ? (wide - natural()) / 2 + table_side : table_side;

        for (const auto& [one, column] : {std::pair{source_.get(), ruling_.source}, std::pair{data_.get(), data},
                                          std::pair{license_.get(), ruling_.license},
                                          std::pair{address_.get(), ruling_.address}}) {
            made.push_back({one, {{x, 0}, {column, one == data_.get() ? high : 1}}});

            x += column + columns_gap;
        }

        return made;
    }

    // The texts in lines: the name, under it and stood in what the source gives, wrapped, then the
    // license and the address side by side, or one under the other when they do not fit together.
    // Empty texts take no line. The row of titles takes none at all.
    [[nodiscard]] std::vector<Placed> stacked(int wide) const {
        std::vector<Placed> made;

        if (heading_) return made;

        const int full = std::max(1, wide - 2 * table_side);
        const int inner = std::max(1, full - stacked_indent);
        const int left = table_side + stacked_indent;

        int y = 0;

        if (!source_->text().empty()) made.push_back({source_.get(), {{table_side, y++}, {full, 1}}});

        const int high = std::max(1, data_->wants({inner, talcite::ui::plenty}).high);

        made.push_back({data_.get(), {{left, y}, {inner, high}}});

        y += high;

        const int license = talcite::measured(license_->text()).wide;
        const int address = talcite::measured(address_->text()).wide;

        if (license > 0 && address > 0 && license + columns_gap + address <= inner) {
            made.push_back({license_.get(), {{left, y}, {license, 1}}});
            made.push_back({address_.get(), {{left + license + columns_gap, y}, {address, 1}}});

            return made;
        }

        if (license > 0) made.push_back({license_.get(), {{left, y++}, {inner, 1}}});
        if (address > 0) made.push_back({address_.get(), {{left, y++}, {inner, 1}}});

        return made;
    }

    Ruling ruling_;
    bool heading_;
    std::shared_ptr<talcite::ui::Span> source_;
    std::shared_ptr<talcite::ui::Span> data_;
    std::shared_ptr<talcite::ui::Span> license_;
    std::shared_ptr<talcite::ui::Span> address_;
};

// The pages of the tabs. Only the page shown is a child, so only it is drawn and hit by the mouse;
// the others wait outside the tree. The size is that of the largest page, so the window keeps its
// size when the tab changes.
class Leaves final : public talcite::ui::Node {
public:
    // The pages, the first one shown.
    explicit Leaves(std::vector<std::shared_ptr<talcite::ui::Node>> pages) : pages_(std::move(pages)) {
        children().add(pages_.front());
    }

    // The page shown is the only child.
    [[nodiscard]] int capacity() const override { return 1; }

    // How many pages there are.
    [[nodiscard]] std::size_t many() const { return pages_.size(); }

    // The page shown, counted from zero.
    [[nodiscard]] std::size_t shown() const { return shown_; }

    // Shows the page `which`, counted from zero.
    void show(std::size_t which) {
        if (which == shown_ || which >= pages_.size()) return;

        children().clear();

        shown_ = which;

        children().add(pages_[shown_]);
    }

    // The width of the widest page and the height of the highest.
    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override {
        talcite::ui::Size made{0, 0};

        for (const std::shared_ptr<talcite::ui::Node>& one : pages_) {
            const talcite::ui::Size asked = one->wants(room);

            made = {std::max(made.wide, asked.wide), std::max(made.high, asked.high)};
        }

        return made;
    }

protected:
    // The page shown, in all the room, from the top.
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override {
        talcite::View made{seen.size};

        made.clear({{0, 0}, seen.size});

        drawn(made, *pages_[shown_], {{0, 0}, given}, seen);

        return made;
    }

private:
    std::vector<std::shared_ptr<talcite::ui::Node>> pages_;
    std::size_t shown_ = 0;
};

// The tabs above the pages: their names in a row, in the middle, and under them a thin line across
// the window with a thick stroke under the tab shown. The strip takes no focus: the arrows change
// the tab whatever has the focus (the window passes them on), and a click on a name shows its page.
// When the names do not fit side by side, even a cell apart, only the shown one stands, between the
// arrows of the skin (twa.about.left and twa.about.right), and a click on an arrow turns
// that way.
class Strip final : public talcite::ui::Node {
public:
    // The names of the tabs, one per page of `leaves`.
    Strip(std::vector<std::string> names, std::shared_ptr<Leaves> leaves) : names_(std::move(names)), leaves_(std::move(leaves)) {}

    // No children.
    [[nodiscard]] int capacity() const override { return 0; }

    // The names in one row, and the line under them.
    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override {
        return {std::min(labels_wide(labels_gap), room.wide), std::min(2, room.high)};
    }

    // Shows the page `by` tabs further, to the right for a positive `by`; past the last it comes
    // back to the first, and the other way round.
    void turn(int by) {
        const int much = static_cast<int>(leaves_->many());
        const int at = static_cast<int>(leaves_->shown());

        leaves_->show(static_cast<std::size_t>(((at + by) % much + much) % much));
    }

protected:
    // A click on a name, or under it, shows its page; in a narrow strip a click left of the shown
    // name turns left, right of it turns right.
    bool handle(talcite::ui::ClickEvent& what) override {
        const int x = local(what.where()).x;
        const int wide = area().size.wide;

        if (!fitting(wide)) {
            const auto [from, upto] = lone(wide);

            if (x < from) turn(-1);
            if (x >= upto) turn(1);

            return true;
        }

        const int gap = gapped(wide);

        int from = std::max(0, (wide - labels_wide(gap)) / 2);

        for (std::size_t at = 0; at < names_.size(); ++at) {
            const int label = talcite::measured(names_[at]).wide + 2;

            if (x >= from && x < from + label) {
                leaves_->show(at);

                return true;
            }

            from += label + gap;
        }

        return true;
    }

    // Each name with a cell on both sides, the one shown in its own role, and the line under them;
    // in a narrow strip the shown name alone, between the arrows.
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override {
        talcite::View made{seen.size};

        made.clear({{0, 0}, seen.size});

        const talcite::ui::Skin& how = skin();
        const talcite::Style frame = how.style("twa.frame");
        const talcite::Style current = how.style("twa.about.tab.current");
        const talcite::Style other = how.style("twa.about.tab");
        const char32_t thin = how.lines(talcite::ui::Border::thin).across;
        const char32_t thick = how.lines(talcite::ui::Border::thick).across;

        // The stroke under the label from `from` to `upto`, on the line under the names.
        const auto stroked = [&](int from, int upto) {
            if (given.high < 2) return;

            for (int x = 0; x < given.wide; ++x)
                made.put({x - seen.at.x, 1 - seen.at.y}, x >= from && x < upto ? thick : thin, x >= from && x < upto ? current : frame);
        };

        if (!fitting(given.wide)) {
            const auto [from, upto] = lone(given.wide);

            made.put({from - 2 - seen.at.x, -seen.at.y}, how.glyph("twa.about.left"), other);
            made.put({from - seen.at.x, -seen.at.y}, " " + names_[leaves_->shown()] + " ", current);
            made.put({upto + 1 - seen.at.x, -seen.at.y}, how.glyph("twa.about.right"), other);

            stroked(from, upto);

            return made;
        }

        const int gap = gapped(given.wide);

        int from = std::max(0, (given.wide - labels_wide(gap)) / 2);

        for (std::size_t at = 0; at < names_.size(); ++at) {
            const int label = talcite::measured(names_[at]).wide + 2;

            if (at == leaves_->shown()) stroked(from, from + label);

            made.put({from - seen.at.x, -seen.at.y}, " " + names_[at] + " ", at == leaves_->shown() ? current : other);

            from += label + gap;
        }

        return made;
    }

private:
    // The width of the names with their cells and `gap` cells between them.
    [[nodiscard]] int labels_wide(int gap) const {
        int made = 0;

        for (const std::string& one : names_) made += talcite::measured(one).wide + 2;

        return made + gap * static_cast<int>(names_.size() - 1);
    }

    // Whether the names stand side by side in `wide` cells, a cell apart at least.
    [[nodiscard]] bool fitting(int wide) const { return labels_wide(1) <= wide; }

    // The gap between the names in `wide` cells: `labels_gap`, or less down to one cell.
    [[nodiscard]] int gapped(int wide) const {
        const int much = static_cast<int>(names_.size()) - 1;

        if (much <= 0) return labels_gap;

        return std::clamp((wide - labels_wide(0)) / much, 1, labels_gap);
    }

    // Where the shown name stands alone in `wide` cells, with its cells: from and up to, the middle
    // of the strip.
    [[nodiscard]] std::pair<int, int> lone(int wide) const {
        const int label = talcite::measured(names_[leaves_->shown()]).wide + 2;
        const int from = std::max(2, (wide - label) / 2);

        return {from, from + label};
    }

    std::vector<std::string> names_;
    std::shared_ptr<Leaves> leaves_;
};

// The logo or its stand-in. Until the file arrives, and for good when it is missing, cannot be read
// or is not an image, the caption "TMDB" stands in its place: the attribution is always there, the
// logo whenever possible. The pool reads the file and also tries to decode its first frame, so that
// a broken file does not leave an empty space where the stand-in was. `talcite::ui::Image` draws
// the picture as well as the terminal allows, in black and white and without Unicode too.
class Logo : public talcite::ui::Box {
public:
    // Shows the stand-in at once and starts reading the logo in the background; without an image
    // provider the stand-in stays.
    explicit Logo(talcite::Seam<talcite::ImageProvider> images)
        : talcite::ui::Box([this](talcite::ui::Size room) { return wished(room); }),
          said_(centered(Lang::instance().get("about", "logo"))) {
        children().add(said_);

        if (!images.bound()) return;

        reading_.emplace(paths::fetched(logo_file)
                             .then([images](std::optional<talcite::Bytes> got) -> std::optional<talcite::Bytes> {
                                 // A missing file throws bad_optional_access, taking the same path as a
                                 // broken file.
                                 try {
                                     if (!images.decoded(got.value(), 1).held()) return std::nullopt;
                                 } catch (const std::exception&) {
                                     return std::nullopt;
                                 }

                                 return got;
                             })
                             .here()
                             .then([this, images](std::optional<talcite::Bytes> got) {
                                 if (got) shown(talcite::figured(std::move(*got), images));
                             })
                             .recover([](const std::exception&) {}));
    }

private:
    // The size the logo asks for: at most `logo_tall` rows once the image is in, otherwise the
    // stand-in's size.
    [[nodiscard]] talcite::ui::Size wished(talcite::ui::Size room) const {
        if (image_) return image_->wants({room.wide, std::min(logo_tall, room.high)});

        return said_->wants(room);
    }

    // Puts the decoded image in place of the stand-in.
    void shown(talcite::Figure figure) {
        image_ = std::make_shared<talcite::ui::Image>();
        image_->role("twa.image");
        image_->hold(std::move(figure));

        children().clear();
        children().add(image_);
    }

    std::shared_ptr<talcite::ui::Span> said_;
    std::shared_ptr<talcite::ui::Image> image_;
    std::optional<talcite::Promise<void>> reading_;
};

// A table of sources: the row of column titles and a row for each source of `credits`.
std::shared_ptr<talcite::ui::Column> tabled(std::string_view page, const std::array<Credited, 6>& credits, Ruling ruling,
                                            const Cells& titles) {
    const auto made = std::make_shared<talcite::ui::Column>();

    made->children().add(std::make_shared<Credit>(titles, ruling, true));

    for (const Credited& one : credits) made->children().add(std::make_shared<Credit>(worded(page, one), ruling, false));

    return made;
}

}

// What the window keeps while it stands: the tabs, the line that tells how to read the license and
// its button, the license once read, and the reading itself, which goes with the window.
struct About::Kept {
    std::shared_ptr<Strip> strip;
    std::shared_ptr<talcite::ui::Span> reading;
    std::shared_ptr<talcite::ui::Button> license;
    std::optional<talcite::Bytes> text;
    std::optional<talcite::Promise<void>> read;
};

// The About window in three tabs, which the arrows change. Program: the name and the version, one
// sentence on what the program is, the copyright and the license with its disclaimer of warranty,
// which GPL 3 (section 5d) requires in every interactive interface, and how to view the license,
// which its "Appropriate Legal Notices" also include: the License button shows LICENSE in the
// viewer. Films and series, and Music: a table of the sources with what each gives, the license it
// states and its address; under the films the TMDB logo (`Logo`) with the sentence its terms
// require, and the sentence IMDb requires, both in English, as they are worded. Wikidata and
// Wikipedia stand on both tabs, with what they give on each. OK, Enter on it and Esc close the
// window.
About::About(talcite::Seam<talcite::ImageProvider> images)
    : Hooked<talcite::ui::Form>(Lang::instance().get("about", "title")), kept_(std::make_unique<Kept>()) {
    const Lang& said = Lang::instance();

    const Cells titles{said.get("about", "columns", "source"), said.get("about", "columns", "data"),
                       said.get("about", "columns", "license"), said.get("about", "columns", "address")};

    Ruling ruling;

    widened(ruling, titles);

    for (const Credited& one : films) widened(ruling, worded("films", one));
    for (const Credited& one : music) widened(ruling, worded("music", one));

    // Program: the name stands out, the version and the hints are dimmed.
    const auto program = std::make_shared<talcite::ui::Column>();

    kept_->reading = centered(said.get("about", "reading"), "twa.hint");

    kept_->reading->wrapped(true);

    program->children().add({spanned(" "), centered(said.get("about", "name"), "twa.about.name"),
                             centered(filled(said.get("about", "version"), {TWA_VERSION}), "twa.hint"), spanned(" "),
                             flowing(said.get("about", "what"), nullptr), spanned(" "),
                             flowing(said.get("about", "copyright"), nullptr),
                             flowing(said.get("about", "license"), nullptr),
                             std::make_shared<Margined>(kept_->reading, texts_side), spanned(" "),
                             flowing(said.get("about", "pointer"), "twa.hint")});

    // Films and series: the table, then the logo and the two sentences the terms require. Each of
    // them stands on one line, because that is how the attribution requirements read; only a window
    // too narrow for that wraps them rather than cut them.
    const auto filmed = tabled("films", films, ruling, titles);
    const auto notice = centered(said.get("about", "notice"));
    const auto imdb = centered(said.get("about", "imdb"));

    notice->wrapped(true);
    imdb->wrapped(true);

    filmed->children().add({spanned(" "), std::make_shared<Logo>(std::move(images)), notice, imdb});

    // Music: the table, and why the covers stay in the user's own library.
    const auto played = tabled("music", music, ruling, titles);

    played->children().add({spanned(" "), flowing(said.get("about", "covers"), "twa.hint")});

    const auto leaves = std::make_shared<Leaves>(std::vector<std::shared_ptr<talcite::ui::Node>>{program, filmed, played});

    kept_->strip = std::make_shared<Strip>(
        std::vector<std::string>{said.get("about", "tabs", "program"), said.get("about", "tabs", "films"),
                                 said.get("about", "tabs", "music")},
        leaves);

    body()->children().add(
        {kept_->strip, spanned(" "), leaves, spanned(" "), flowing(said.get("about", "keys"), "twa.hint")});

    const auto ok = buttons().add(said.get("dialog", "ok", "text"));

    if (std::size_t at = 0; !said.get("dialog", "ok", "key").empty())
        ok->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("dialog", "ok", "key"), at)});

    ok->primary(true);

    kept_->license = buttons().add(said.get("about", "button", "text"));

    if (std::size_t at = 0; !said.get("about", "button", "key").empty())
        kept_->license->keys().add(talcite::ui::Key{talcite::utf8::decode(said.get("about", "button", "key"), at)});

    // The button waits for the text: until it is read, and for good when there is no LICENSE, it
    // does nothing, and then the line under the license on the Program tab gives its address.
    kept_->license->enabled(false);

    keep(ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    }));

    // The license goes to the viewer the way the output of a command does: whoever holds the
    // screens shows it, and the window stays on the panels underneath for when the viewer closes.
    keep(kept_->license->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        if (!kept_->text.has_value()) return true;

        OutputEvent shown{"LICENSE", *kept_->text};

        (void)trigger(shown);

        return true;
    }));

    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent& what) {
        const talcite::ui::Code code = what.key().code();
        const talcite::ui::Mods mods = what.mods();

        // A plain arrow changes the tab; with Shift, Ctrl or Alt it is not ours, as in the buttons.
        if ((code == talcite::ui::Code::left || code == talcite::ui::Code::right) && !mods.shift && !mods.ctrl && !mods.alt) {
            kept_->strip->turn(code == talcite::ui::Code::left ? -1 : 1);

            return true;
        }

        if (code != talcite::ui::Code::escape) return false;

        const auto held = shared_from_this();

        close();

        return true;
    }));

    // Like the logo, the license is read only when the window opens, on the pool, and goes with the
    // window.
    kept_->read.emplace(paths::license()
                            .here()
                            .then([this](std::optional<talcite::Bytes> got) {
                                if (!got.has_value()) {
                                    told(*kept_->reading, Lang::instance().get("about", "reached"));

                                    return;
                                }

                                kept_->text = std::move(*got);
                                kept_->license->enabled(true);
                            })
                            .recover([this](const std::exception&) {
                                told(*kept_->reading, Lang::instance().get("about", "reached"));
                            }));
}

// The reading of the license, if it still runs, is let go with the window.
About::~About() = default;

}
