#include "tiles.hpp"

#include <algorithm>
#include <utility>
#include <vector>

#include "tal/document.hpp"
#include "tal/key.hpp"
#include "tal/layouts.hpp"
#include "tal/text.hpp"

#include "panewords.hpp"
#include "said.hpp"

namespace twa {

namespace {

// The cells between two tiles across.
constexpr int gap = 1;

// The inside of a thumbnail of a skin, and of the drawing of a layout.
constexpr tal::Size thumbnail{20, 6};
constexpr tal::Size drawing{20, 5};

// The classes of the nodes a thumbnail stands for, each with those above it, as a sheet matches
// them: the screen, a pane, its table, a window asking, its label and button, the bar at the foot
// and a shortcut on it.
const std::vector<std::vector<std::string>> screen_line{{"window", "screen"}};
const std::vector<std::vector<std::string>> pane_line{{"pane"}, {"workspace"}, {"window", "screen"}};
const std::vector<std::vector<std::string>> table_line{{"table"}, {"pane"}, {"workspace"}, {"window", "screen"}};
const std::vector<std::vector<std::string>> dialog_line{{"window", "dialog"}};
const std::vector<std::vector<std::string>> label_line{{"label"}, {"window", "dialog"}};
const std::vector<std::vector<std::string>> button_line{{"button"}, {"window", "dialog"}};
const std::vector<std::vector<std::string>> bar_line{{"bar"}, {"window", "screen"}};
const std::vector<std::vector<std::string>> shortcut_line{{"shortcut"}, {"bar"}, {"window", "screen"}};

// `text` cut to `room` columns, ending in "…" when it is cut.
std::string fitted(const std::string& text, int room, const tal::text::Rendering& rendering) {
    if (tal::text::width(text, rendering) <= room) return text;

    std::string made;

    for (std::size_t at = 0; at < text.size();) {
        const std::size_t from = at;

        if (!tal::text::decoded(text, at)) break;

        const std::string longer = made + text.substr(from, at - from);

        if (tal::text::width(longer, rendering) + 1 > room) break;

        made = longer;
    }

    return made + "…";
}

}

// Tiles in rows as many as fit across, in the class "tiles": each a frame (the part "tile") around
// an inside of `inside` that a kind of tiles draws, its caption under it (the part "caption", the
// part "faded" for one that is not marked when the kind says so, cut with "…" to leave room for a
// tag after it, the part "tag"), and in the top edge its number (the part "number") when the kind
// numbers them. The tile under the cursor (`at`) is in the state `current` (with `focus` while the
// tiles have the focus) and framed twin; one the kind marks is in the state `mark`. The rows that
// do not all fit scroll, a row of tiles a row of the view (a `tal::Scroll` beside them shows
// where): the wheel moves the view only, a cursor moved brings its row into it. The arrows move the
// cursor (← at the start of a row is left to what holds the tiles), Enter, Space or a click (which
// moves it there first) choose its tile: `TileChosen`. Tiles made `reorderable` let a tile be
// carried with the mouse to another place: pressed and moved, the tiles show as they would stand
// (the one carried in the state `drag`, which marks where it lands), Esc puts it back, and the
// release tells `tal::Reordered` with where it was and where it goes, which becomes the cursor's.
// The tiles move nothing themselves: the kind changes what it shows.
Tiles::Tiles(tal::Size inside) : inside_(inside) {
    add_class("tiles");
    set_focusable(true);

    hooks_.add(on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        const std::size_t many = count();
        const std::size_t row = across();

        if (lifting_ && what.key == tal::Key{tal::Code::escape}) {
            what.take();
            lifting_.reset();
            landing_.reset();
            set_state(tal::State::drag, false);
            repaint();

            return;
        }

        if (what.key.mods() != tal::Mods{} || many == 0) return;

        const std::size_t now = std::min(*at, many - 1);

        switch (what.key.code()) {
            case tal::Code::left: {
                if (now % row == 0) return;

                at = now - 1;

                break;
            }
            case tal::Code::right: at = std::min(now + 1, many - 1); break;
            case tal::Code::up: at = now < row ? now : now - row; break;
            case tal::Code::down: at = now + row < many ? now + row : now; break;
            case tal::Code::enter: {
                TileChosen told{now};

                notify(told);

                break;
            }
            default: {
                if (what.key != *tal::Key::from_string("Space")) return;

                TileChosen told{now};

                notify(told);
            }
        }

        what.take();
    }));

    hooks_.add(on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(at)) follow_cursor();
    }));

    hooks_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press == tal::Press::wheel) {
            if (what.axis != tal::Axis::vertical) return;

            const std::size_t was = top_;
            const long long made = static_cast<long long>(top_) - what.steps;

            set_top(made < 0 ? 0 : static_cast<std::size_t>(made));

            if (top_ != was) what.take();

            return;
        }

        if (carry(what)) return;

        if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

        if (dropped_) {
            dropped_ = false;
            what.take();

            return;
        }

        const std::optional<std::size_t> which = under(what.screen);

        if (!which) return;

        what.take();
        at = *which;

        TileChosen told{*which};

        notify(told);
    }));
}

// Carries a tile with the left button, the tiles `reorderable`: the press lifts the tile under it,
// a move lands it on the place nearest, the release tells `tal::Reordered` where it went (and the
// click after it is no choice); whether `what` was taken so.
bool Tiles::carry(const tal::MouseEvent& what) {
    if (!*reorderable || what.button != tal::MouseButton::left) return false;

    if (what.press == tal::Press::down) {
        dropped_ = false;
        lifting_ = under(what.screen);
        landing_.reset();

        if (lifting_) capture();

        return false;
    }

    if (!lifting_) return false;

    if (what.press == tal::Press::move) {
        const std::size_t place = nearest(what.screen);

        if (place != landing_.value_or(*lifting_)) {
            landing_ = place;
            set_state(tal::State::drag, true);
            repaint();
        }

        return true;
    }

    if (what.press != tal::Press::up) return false;

    const std::size_t from = *lifting_;
    const std::optional<std::size_t> to = landing_;

    lifting_.reset();
    landing_.reset();
    set_state(tal::State::drag, false);
    repaint();

    if (!to || *to == from || std::max(from, *to) >= count()) return false;

    dropped_ = true;
    at = *to;

    tal::Reordered told{from, *to};

    notify(told);

    return true;
}

// The place of a tile nearest to `screen`, a spot of the screen: the tile under it, else the one of
// its row and column, the last one past the end.
std::size_t Tiles::nearest(tal::Spot screen) const {
    const std::size_t many = count();

    if (many == 0) return 0;

    if (const std::optional<std::size_t> which = under(screen)) return *which;

    const std::optional<tal::Spot> here = local(screen);

    if (!here) return landing_.value_or(lifting_.value_or(0));

    const std::size_t row = across();
    const int wide = inside_.wide + 2 + gap;
    const int high = inside_.high + 3;
    const std::size_t column = std::min<std::size_t>(static_cast<std::size_t>(std::max(here->x, 0) / wide), row - 1);
    const std::size_t line = static_cast<std::size_t>(std::max(here->y, 0) / high) + top_;

    return std::min(line * row + column, many - 1);
}

// Which tile stands at the place `place` while one is carried: the one carried at the place it
// lands on, the others moved over by one between; each at its own place otherwise.
std::size_t Tiles::standing(std::size_t place) const {
    if (!lifting_ || !landing_ || *lifting_ == *landing_) return place;

    const std::size_t from = *lifting_;
    const std::size_t to = *landing_;

    if (place == to) return from;

    if (from < to && place >= from && place < to) return place + 1;

    if (to < from && place > to && place <= from) return place - 1;

    return place;
}

// How many tiles stand in a row as the tiles are laid out.
std::size_t Tiles::across() const { return across_in(area().size.wide); }

// The tile under `screen`, a spot of the screen, frame and caption included; none between them.
std::optional<std::size_t> Tiles::under(tal::Spot screen) const {
    const std::optional<tal::Spot> here = local(screen);

    if (!here) return std::nullopt;

    for (std::size_t which = 0; which < count(); ++which) {
        const tal::Area box = tile(which);

        if (here->x >= box.at.x && here->x < box.at.x + box.size.wide && here->y >= box.at.y && here->y <= box.at.y + box.size.high) return which;
    }

    return std::nullopt;
}

// The frame of the tile `which`, counted from the corner of the tiles, the rows scrolled.
tal::Area Tiles::tile(std::size_t which) const {
    const std::size_t row = across();
    const int wide = inside_.wide + 2;
    const int high = inside_.high + 2;
    const auto column = static_cast<int>(which % row);
    const int line = static_cast<int>(which / row) - static_cast<int>(top_);

    return tal::Area{{column * (wide + gap), line * (high + 1)}, {wide, high}};
}

// Paints the tiles again, after what they show changed.
void Tiles::refresh() { repaint(); }

// As many tiles across as `room` allows (at least one, at most all), in as many rows as they need.
tal::Size Tiles::measure(tal::Limits room) const {
    const std::size_t many = count();

    if (many == 0) return tal::Size{0, 0};

    const std::size_t row = std::min(across_in(room.most.wide), many);
    const auto columns = static_cast<int>(row);
    const auto rows = static_cast<int>((many + row - 1) / row);

    return tal::Size{columns * (inside_.wide + 2) + (columns - 1) * gap, rows * (inside_.high + 3)};
}

// Every tile that shows, where it stands (`standing`, while one is carried): its frame, its number
// (of its place), what the kind draws inside and its caption.
void Tiles::paint(tal::Canvas& onto) const {
    const tal::Document* in = document();
    const bool unicode = in == nullptr || display().unicode;

    for (std::size_t place = 0; place < count(); ++place) {
        const tal::Area box = tile(place);

        if (box.at.y < 0) continue;

        if (box.at.y >= area().size.high) break;

        const std::size_t which = standing(place);
        const bool lifted = lifting_ && landing_ && which == *lifting_;
        const bool on = lifting_ && landing_ ? lifted : which == *at;
        tal::States states;

        states.set(tal::State::current, on);
        states.set(tal::State::focus, on && focused());
        states.set(tal::State::mark, marked(which));
        states.set(tal::State::drag, lifted);

        const tal::Lines lines = in != nullptr ? in->sheet().lines(on ? tal::Border::twin : tal::Border::thin, unicode) : tal::StyleSheet{}.lines(tal::Border::thin, false);

        onto.frame(box, lines, look("tile", states));

        if (numbered()) (void)onto.put({box.at.x + 1, box.at.y}, " " + std::to_string(place + 1) + " ", look("number", states));

        tal::Canvas inside = onto.within(tal::Area{{box.at.x + 1, box.at.y + 1}, inside_});

        draw_tile(inside, which, states);

        const tal::Look caption_look = look(on || marked(which) || !faded() ? "caption" : "faded", states);
        tal::Canvas line = onto.within(tal::Area{{box.at.x, box.at.y + box.size.high}, {box.size.wide, 1}});

        line.fill(tal::Area{{0, 0}, {box.size.wide, 1}}, caption_look);

        const std::string more = tag(which);
        const int room = box.size.wide - 2 - (more.empty() ? 0 : tal::text::width(more, rendering()) + 1);
        const int taken = line.put({1, 0}, fitted(caption(which), room, rendering()), caption_look);

        if (!more.empty()) (void)line.put({2 + taken, 0}, more, look("tag", states));
    }
}

// No tag after the caption, unless the kind gives one.
std::string Tiles::tag(std::size_t which) const {
    (void)which;

    return {};
}

// The tiles are not numbered, unless the kind numbers them.
bool Tiles::numbered() const { return false; }

// Every caption as it is, unless the kind fades those it does not mark.
bool Tiles::faded() const { return false; }

// How many tiles fit across `wide` cells, at least one.
std::size_t Tiles::across_in(int wide) const {
    const int one = inside_.wide + 2 + gap;

    return static_cast<std::size_t>(std::max((wide + gap) / one, 1));
}

// How many rows of tiles there are.
std::size_t Tiles::extent() const {
    const std::size_t row = across();

    return (count() + row - 1) / row;
}

// How many rows of tiles show whole, one at least.
std::size_t Tiles::window() const { return window_; }

// The first row of tiles shown.
std::size_t Tiles::top() const { return top_; }

// Shows the rows of tiles from `row` on, as far as the last row lets the view stay full; only a
// paint, and the tiles tell `Scrolled`.
void Tiles::set_top(std::size_t row) {
    const std::size_t many = extent();
    const std::size_t made = std::min(row, many > window_ ? many - window_ : 0);

    if (made == top_) return;

    top_ = made;
    repaint();
    tell_scrolled();
}

// Takes how many rows of tiles show whole in the new size, keeps the view inside the rows and the
// cursor's row in the view, and tells `Scrolled` when the window or the view moved.
void Tiles::arrange(tal::Area inside) {
    const std::size_t was = window_;
    const std::size_t from = top_;
    const std::size_t many = (count() + across_in(inside.size.wide) - 1) / across_in(inside.size.wide);

    window_ = static_cast<std::size_t>(std::max(inside.size.high / (inside_.high + 3), 1));
    top_ = std::min(top_, many > window_ ? many - window_ : 0);

    const std::size_t row = *at / across_in(inside.size.wide);

    if (row < top_) top_ = row;

    if (row >= top_ + window_) top_ = row - window_ + 1;

    if (window_ != was || top_ != from) tell_scrolled();
}

// The cursor moved: its row comes into the view, the view moving as little as it can.
void Tiles::follow_cursor() {
    if (count() == 0) return;

    const std::size_t row = *at / across();

    if (row < top_) set_top(row);
    else if (row >= top_ + window_) set_top(row - window_ + 1);
}

// Tells the bar beside the tiles that the rows, the window or the view moved.
void Tiles::tell_scrolled() {
    tal::Scrolled one;

    notify(one);
}

// The skins of `options` as tiles, in the class "skins": each a thumbnail of twa's screen in its
// own colors (two panes, the active one with a folder, the cursor and a mark, the other with a
// folder and a window asking with two buttons; the bar at the foot with two shortcuts), the
// sheet's lines, its name after the mark of the skin chosen or of the others, and where it comes
// from as its tag ("MC"). The cursor starts on the skin shown.
SkinTiles::SkinTiles(const Options& options) : Tiles(thumbnail), options_(options) {
    add_class("skins");

    const std::vector<Skin>& all = options_.skins().all();
    const std::string& shown = options_.shown_skin().name;

    for (std::size_t which = 0; which < all.size(); ++which)
        if (all[which].name == shown) at = which;
}

// How many skins there are.
std::size_t SkinTiles::count() const { return options_.skins().all().size(); }

// The thumbnail of the skin `which`, styled by its sheet at the colors of the terminal.
void SkinTiles::draw_tile(tal::Canvas& inside, std::size_t which, tal::States states) const {
    (void)states;

    const tal::StyleSheet& sheet = options_.skins().all()[which].sheet;
    const tal::Colors level = display().colors;
    const bool unicode = display().unicode;
    const auto styled = [&sheet, level](const std::vector<std::vector<std::string>>& line, tal::States in, std::string_view part) {
        return sheet.style(tal::Selection{line, in, part}, level).look;
    };
    const tal::States current{tal::State::current};
    const tal::States focus{tal::State::focus};
    const tal::States mark{tal::State::mark};
    const tal::Area left{{0, 0}, {9, 5}};
    const tal::Area right{{9, 0}, {11, 5}};
    const int wide = thumbnail.wide;

    inside.fill(tal::Area{{0, 0}, thumbnail}, styled(screen_line, {}, {}));
    inside.frame(left, sheet.lines(tal::Border::twin, unicode), styled(pane_line, current, {}));
    inside.frame(right, sheet.lines(tal::Border::thin, unicode), styled(pane_line, {}, {}));
    (void)inside.put({1, 0}, "1", styled(pane_line, current, "heading"));

    const auto row = [&inside](tal::Spot place, int wide_of, const std::string& text, const tal::Look& look_of) {
        inside.fill(tal::Area{place, {wide_of, 1}}, look_of);
        (void)inside.within(tal::Area{place, {wide_of, 1}}).put({0, 0}, text, look_of);
    };

    row({1, 1}, 7, "▤ " + said::options::sample::folder(), styled(table_line, {}, "folder"));
    row({1, 2}, 7, said::options::sample::file(), styled(table_line, focus, {}));
    row({1, 3}, 7, said::options::sample::marked(), styled(table_line, mark, {}));
    row({10, 1}, 9, "▤ " + said::options::sample::folder(), styled(table_line, {}, "folder"));

    const tal::Look window = styled(dialog_line, {}, {});

    row({10, 2}, 9, " " + said::options::sample::question(), styled(label_line, {}, {}));
    const tal::Area buttons{{10, 3}, {9, 1}};
    tal::Canvas held = inside.within(buttons);

    inside.fill(buttons, window);

    const int yes = held.put({1, 0}, said::options::sample::yes(), styled(button_line, focus, {}));

    (void)held.put({1 + yes + 1, 0}, said::options::sample::no(), styled(button_line, {}, {}));

    inside.fill(tal::Area{{0, 5}, {wide, 1}}, styled(bar_line, {}, {}));

    int x = inside.put({0, 5}, "F1", styled(shortcut_line, {}, "key"));

    x += inside.put({x, 5}, said::options::sample::help(), styled(shortcut_line, {}, {}));
    x += 1;
    x += inside.put({x, 5}, "F8", styled(shortcut_line, {}, "key"));
    (void)inside.put({x, 5}, said::options::sample::options(), styled(shortcut_line, {}, {}));
}

// The skin's name after the glyph "options.picked" when it is the one chosen, "options.unpicked"
// otherwise.
std::string SkinTiles::caption(std::size_t which) const {
    const std::string& name = options_.skins().all()[which].name;

    return std::string{glyph(name == options_.skins().named(options_.skin()).name ? "options.picked" : "options.unpicked")} + " " + name;
}

// Where the skin comes from: "MC" for one of Midnight Commander, what its file says for another.
std::string SkinTiles::tag(std::size_t which) const {
    const std::string& from = options_.skins().all()[which].from;

    return from == "MC" ? said::options::from_mc() : from;
}

// Whether the skin is the one chosen.
bool SkinTiles::marked(std::size_t which) const { return options_.skins().all()[which].name == options_.skins().named(options_.skin()).name; }

// The layouts of `options` as tiles in their order, in the class "layouts": each a drawing of its
// panes (the part "cell", or "off" with a light shade while the window of layouts does not offer
// it), its number in the order, and its name after the mark of one offered or not, faded then.
LayoutTiles::LayoutTiles(const Options& options) : Tiles(drawing), options_(options) { add_class("layouts"); }

// How many layouts there are.
std::size_t LayoutTiles::count() const { return options_.layouts().size(); }

// The panes of the layout `which`, each a cell short of the line to the next one.
void LayoutTiles::draw_tile(tal::Canvas& inside, std::size_t which, tal::States states) const {
    const LayoutOption one = options_.layouts()[which];
    const tal::Area room{{0, 0}, drawing};
    const tal::Look look_of = look(one.shown ? "cell" : "off", states);

    for (const tal::Area& area : tal::workspace::cells(tal::workspace::layout_of(one.id)->shape, room)) {
        const int right = area.at.x + area.size.wide < drawing.wide ? 1 : 0;
        const int below = area.at.y + area.size.high < drawing.high ? 1 : 0;
        const tal::Area cell{area.at, {std::max(area.size.wide - right, 1), std::max(area.size.high - below, 1)}};

        inside.fill(cell, look_of);

        if (one.shown) continue;

        std::string shade;

        for (int x = 0; x < cell.size.wide; ++x) shade += "░";

        for (int y = 0; y < cell.size.high; ++y) (void)inside.put({cell.at.x, cell.at.y + y}, shade, look_of);
    }
}

// The layout's name after the glyph "options.on" when the window of layouts offers it,
// "options.off" when not.
std::string LayoutTiles::caption(std::size_t which) const {
    const LayoutOption one = options_.layouts()[which];

    return std::string{glyph(one.shown ? "options.on" : "options.off")} + " " + named_layout(one.id);
}

// Whether the window of layouts offers the layout.
bool LayoutTiles::marked(std::size_t which) const { return options_.layouts()[which].shown; }

// The layouts are numbered in their order.
bool LayoutTiles::numbered() const { return true; }

// A layout not offered has its caption faded.
bool LayoutTiles::faded() const { return true; }

}
