#include "folderparts.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "tal/text.hpp"

#include "options.hpp"
#include "said.hpp"

namespace twa {

// A table of the rows of `owner`'s card. The table of a folder view, in the class "folder" too: a
// click marks rows as the card says (`FolderCard::click_row`: that one alone, with Ctrl one more or
// one less, with Shift a run), which needs the keys held and the row current before the click,
// taken on the way down to the table; a click below the last row marks none. The right button
// makes the row under it current (for the menu that follows) and, when it is not marked, the only
// one marked (`FolderCard::mark_alone`); the left one, pressed on a row
// and moved more than a cell away, carries the entries of that row as the card says
// (`FolderCard::lift`). The row that entries carried over it would go into (`aim`) shows in the
// state `drag` alone, till the rows change.
FolderView::Grid::Grid(FolderView& owner) : Table(std::make_shared<Signed>(owner), std::vector<tal::Heading>{}), owner_(owner) {
    add_class("folder");

    held_.add(owner.folder().rows()->on<tal::Changes>([this](tal::Changes&) { aim(std::nullopt); }));

    held_.add(on<tal::MouseEvent>(
        [this](tal::MouseEvent& what) {
            if (what.press == tal::Press::click) {
                mods_ = what.mods;
                anchor_ = *current;

                if (what.button == tal::MouseButton::left && !row_at(what.screen) && below(what.screen)) owner_.folder().select_all(false);

                return;
            }

            if (what.press == tal::Press::down) {
                pressed_.reset();

                const std::optional<std::size_t> row = row_at(what.screen);

                if (!row) return;

                if (what.button == tal::MouseButton::right) {
                    current = *row;

                    if (!owner_.folder().marked(*row)) owner_.folder().mark_alone(*row);
                }

                if (what.button == tal::MouseButton::left) pressed_ = Hold{what.screen, *row};

                return;
            }

            if (what.press == tal::Press::up) {
                pressed_.reset();

                return;
            }

            if (what.press != tal::Press::move || !pressed_ || what.button != tal::MouseButton::left) return;

            if (std::abs(what.screen.x - pressed_->at.x) <= 1 && std::abs(what.screen.y - pressed_->at.y) <= 1) return;

            const std::size_t row = pressed_->row;

            pressed_.reset();
            what.take();
            owner_.lift(row);
        },
        tal::Phase::capture));
}

// Carries `carried` from the table.
void FolderView::Grid::carry(std::shared_ptr<tal::Carried> carried) { start_carrying(std::move(carried)); }

// Shows `row` as the one entries carried over it would be dropped into (none for no row).
void FolderView::Grid::aim(std::optional<std::size_t> row) {
    if (row == aim_) return;

    const std::optional<std::size_t> was = aim_;

    aim_ = row;
    spring_ = 0;

    if (was) repaint_rows(*was, 1);

    if (aim_) repaint_rows(*aim_, 1);
}

// The row aimed at, or none.
std::optional<std::size_t> FolderView::Grid::aimed() const { return aim_; }

// The row of the model under `screen`, a spot of the screen; none above the rows, below the
// last one, or beside the table.
std::optional<std::size_t> FolderView::Grid::row_at(tal::Spot screen) const {
    const std::optional<tal::Spot> here = local(screen);
    const tal::Sides in = inset();

    if (!here || here->x < in.left || here->x >= area().size.wide - in.right) return std::nullopt;

    const int y = here->y - in.top - above();

    if (y < 0 || y >= static_cast<int>(window())) return std::nullopt;

    const std::size_t row = top() + static_cast<std::size_t>(y);

    return row < extent() ? std::optional<std::size_t>{row} : std::nullopt;
}

// Whether `screen`, a spot of the screen, lies in the table below its last row.
bool FolderView::Grid::below(tal::Spot screen) const {
    const std::optional<tal::Spot> here = local(screen);
    const tal::Sides in = inset();

    if (!here || here->x < in.left || here->x >= area().size.wide - in.right) return false;

    const int y = here->y - in.top - above();

    return y >= 0 && y < static_cast<int>(window()) && top() + static_cast<std::size_t>(y) >= extent();
}

// Where the rows stand on the screen; none while the table is not placed.
std::optional<tal::Area> FolderView::Grid::rows_area() const {
    const std::optional<tal::Spot> origin = local(tal::Spot{0, 0});

    if (!origin) return std::nullopt;

    const tal::Sides in = inset();

    return tal::Area{{in.left - origin->x, in.top + above() - origin->y}, {area().size.wide - in.left - in.right, static_cast<int>(window())}};
}

// Which way the view moves under something carried at `screen`, a spot of the screen, as a list
// does (`tal::List`): down on the last row shown with rows below it, up on the first with rows
// above; none elsewhere.
std::optional<bool> FolderView::Grid::leaning_at(tal::Spot screen) const {
    const std::optional<std::size_t> row = row_at(screen);

    if (!row) return std::nullopt;

    if (*row == top() && top() > 0) return false;

    if (*row + 1 == top() + window() && top() + window() < extent()) return true;

    return std::nullopt;
}

// How much of the wait over the row aimed at has passed, 0 to 1, shown as that much of the row from
// the left in the part "spring".
void FolderView::Grid::set_spring(double done) {
    if (done == spring_) return;

    spring_ = done;

    if (aim_) repaint_rows(*aim_, 1);
}

// A click on `row`: the card hears of it with the keys held and the row current before.
void FolderView::Grid::click_row(std::size_t row, int x) {
    tal::Table::click_row(row, x);
    owner_.folder().click_row(row, mods_, anchor_);
}

// The row `row` on `onto`; the row aimed at shows only as such (the state `drag`), whatever
// else it is, and, while the wait over it goes (`set_spring`), filled from the left that far.
void FolderView::Grid::draw_row(tal::Canvas& onto, std::size_t row, tal::States states) const {
    if (aim_ == row) {
        tal::States lit;

        lit.set(tal::State::disabled, states.has(tal::State::disabled));
        lit.set(tal::State::drag, true);
        states = lit;
        onto.fill(tal::Area{{0, 0}, onto.size()}, look({}, states));
    }

    tal::Table::draw_row(onto, row, states);

    if (aim_ != row || spring_ <= 0) return;

    const int filled = static_cast<int>(std::lround(onto.size().wide * std::min(spring_, 1.0)));

    onto.shade(tal::Area{{0, 0}, {filled, 1}}, look("spring", states));
}

// The rows of `owner`'s card as its table shows them: in a plain folder (`signed_kinds`) first a
// column of the sign of each entry's kind (`FolderCard::kind_at`: the glyph "kind.<kind>", in the
// part "kind-<kind>" unless the row is marked or aimed at, whose look it takes), then the card's
// columns; elsewhere the card's columns alone. It tells what the card's rows tell.
FolderView::Signed::Signed(FolderView& owner) : owner_(owner) {
    told_ = owner.folder().rows()->on<tal::Changes>([this](tal::Changes& what) { tell(tal::Changes{what.kind, what.from, what.count}); });
}

// As many as the card's.
std::size_t FolderView::Signed::rows() const { return owner_.folder().rows()->rows(); }

// The sign of the kind in the first column of a plain folder, the card's columns after it.
tal::Entry FolderView::Signed::entry(std::size_t row, std::size_t column) const {
    const std::shared_ptr<tal::Model> card = owner_.folder().rows();

    if (!owner_.signed_kinds()) return card->entry(row, column);

    if (column > 0) return card->entry(row, column - 1);

    const std::optional<std::string> sign = owner_.folder().sign_at(row);

    if (!sign) return tal::Entry{};

    const std::string& name = *sign;
    const bool plain = !owner_.folder().marked(row) && owner_.aimed() != row;

    return tal::Entry{std::string{owner_.glyph("kind." + name)}, plain ? "kind-" + name : std::string{}, {}, tal::Elide::none, false};
}

// The path of the card of `owner`. The path of the folder shown, at the left of the row of state,
// in the class "crumbs": its root and the names down to it, " › " between them (in the part
// "hint"), the first ones given up for "…" where they do not all fit. A click on a piece goes to
// its folder (`FolderCard::go`); one beside them does nothing.
FolderView::Crumbs::Crumbs(FolderView& owner) : owner_(owner) {
    set_classes({"crumbs"});

    hooks_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

        const std::optional<tal::Spot> here = local(what.screen);

        if (!here) return;

        for (const Span& one : spans(area().size.wide))
            if (here->x >= one.from && here->x < one.to) {
                what.take();
                owner_.folder().go(pieces_[one.piece].second);

                return;
            }
    }));
}

// Shows the path of `folder`, this computer for an empty one.
void FolderView::Crumbs::set(const tal::Path& folder) {
    std::vector<std::pair<std::string, tal::Path>> made;

    if (folder.empty()) {
        made.emplace_back(said::folder::computer(), tal::Path{});
    } else {
        tal::Path at = folder;

        while (!at.root() && !at.parent().empty() && !at.parent().same(at)) {
            made.emplace_back(std::string{at.name()}, at);
            at = at.parent();
        }

        made.emplace_back(at.text(), at);
        std::reverse(made.begin(), made.end());
    }

    if (made == pieces_) return;

    pieces_ = std::move(made);
    repaint();
}

// One row, as wide as it is given.
tal::Size FolderView::Crumbs::measure(tal::Limits room) const { return tal::Size{room.least.wide, 1}; }

// The pieces from one column in, the separators and "…" in the part "hint".
void FolderView::Crumbs::paint(tal::Canvas& onto) const {
    const std::vector<Span> laid = spans(onto.size().wide);
    const tal::Look hint = look("hint");
    int x = 1;

    if (!laid.empty() && laid.front().piece != 0) x += onto.put({x, 0}, "… › ", hint);

    for (std::size_t at = 0; at < laid.size(); ++at) {
        x = laid[at].from;
        x += onto.put({x, 0}, pieces_[laid[at].piece].first, look("folder"));

        if (at + 1 < laid.size()) x += onto.put({x, 0}, " › ", hint);
    }
}

// Where the pieces that fit in `wide` columns lie: the last ones, the first ones given up (and
// "… › " before them) while all do not fit; the last always.
std::vector<FolderView::Crumbs::Span> FolderView::Crumbs::spans(int wide) const {
    const auto width = [this](const std::string& text) { return tal::text::width(text, rendering()); };
    std::size_t first = 0;

    while (first + 1 < pieces_.size()) {
        int needed = 1 + (first == 0 ? 0 : width("… › "));

        for (std::size_t at = first; at < pieces_.size(); ++at) needed += width(pieces_[at].first) + (at + 1 < pieces_.size() ? 3 : 0);

        if (needed <= wide) break;

        ++first;
    }

    std::vector<Span> made;
    int x = 1 + (first == 0 ? 0 : width("… › "));

    for (std::size_t at = first; at < pieces_.size(); ++at) {
        const int length = width(pieces_[at].first);

        made.push_back(Span{at, x, x + length});
        x += length + 3;
    }

    return made;
}

// The counts of the card of `owner`. The counts of a library under the table, in the class "tally":
// the entries in place, to be moved, to be decided and unknown, each its sign and its words (the
// one the rows are sifted by in the state `current`), and while the recognition goes, how far it
// is, under them; nothing outside a library. A click on a count shows only those entries
// (`FolderCard::sift`), again all of them.
FolderView::Tally::Tally(FolderView& owner) : owner_(owner) {
    set_classes({"tally"});

    hooks_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

        const std::optional<tal::Spot> here = local(what.screen);

        if (!here || here->y != 0) return;

        for (const Span& one : spans())
            if (here->x >= one.from && here->x < one.to) {
                what.take();
                owner_.folder().sift(one.standing);

                return;
            }
    }));
}

// The counts changed, or the recognition began or ended: laid out and painted again.
void FolderView::Tally::show_tally() { relayout(); }

// A row of the counts, and one of how far the recognition or the asking of the sources is while
// it goes, or that the sources are silent; none outside a library.
tal::Size FolderView::Tally::measure(tal::Limits room) const {
    const Recognition* known = owner_.folder().recognition();

    if (known == nullptr) return tal::Size{0, 0};

    return tal::Size{room.least.wide, under(*known).empty() ? 1 : 2};
}

// The counts a cell in, three cells apart, the one sifted by lit; how far the recognition is
// under them, in the part "hint".
void FolderView::Tally::paint(tal::Canvas& onto) const {
    const Recognition* known = owner_.folder().recognition();

    if (known == nullptr) return;

    const std::optional<Standing> sifted = owner_.folder().sifted();

    for (const Span& one : spans()) {
        tal::States states;

        states.set(tal::State::current, sifted == one.standing);
        (void)onto.put({one.from, 0}, said_of(one.standing, known->counted(one.standing)), look("count", states));
    }

    if (const std::string told = under(*known); !told.empty()) (void)onto.put({0, 1}, told, look("hint"));
}

// What the row under the counts says of `known`: how far the disk is read, or how far the
// sources are asked and how many each answered, or that they are silent; nothing else.
std::string FolderView::Tally::under(const Recognition& known) {
    if (known.running()) return said::shelf::recognizing(std::to_string(known.done()), std::to_string(known.total()));

    if (known.silent()) return said::shelf::silent();

    if (!known.asking() || known.inquiry() == nullptr) return {};

    std::string each;

    for (const std::shared_ptr<Source>& one : known.inquiry()->sources())
        each += (each.empty() ? "" : " · ") + source_named(one->id()) + " " + std::to_string(known.inquiry()->asked(one->id()));

    return said::shelf::asking(std::to_string(known.asked()), std::to_string(known.to_ask()), each);
}

// The sign and the words of the count of `many` entries that stand as `one`.
std::string FolderView::Tally::said_of(Standing one, std::size_t many) {
    const std::string count = std::to_string(many);
    std::string words;

    switch (one) {
        case Standing::placed: words = said::shelf::placed(count); break;
        case Standing::moving: words = said::shelf::moving(count); break;
        case Standing::deciding: words = said::shelf::deciding(count); break;
        case Standing::unknown: words = said::shelf::unknown(count); break;
        case Standing::waiting: break;
    }

    return std::string{standing_sign(one)} + " " + words;
}

// Where the counts lie in the row: a cell in, three cells apart.
std::vector<FolderView::Tally::Span> FolderView::Tally::spans() const {
    const Recognition* known = owner_.folder().recognition();
    std::vector<Span> made;
    int x = 1;

    if (known == nullptr) return made;

    for (const Standing one : tallied) {
        const int wide = tal::text::width(said_of(one, known->counted(one)), rendering());

        made.push_back(Span{one, x, x + wide});
        x += wide + 3;
    }

    return made;
}

}
